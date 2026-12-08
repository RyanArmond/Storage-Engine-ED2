#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <sstream>

namespace storage {

namespace {

void skip_whitespace(const std::string& str, size_t& idx) {
    while (idx < str.size() && std::isspace(static_cast<unsigned char>(str[idx])) != 0) {
        idx++;
    }
}

bool parse_hex4(const std::string& str, size_t& idx, uint32_t& out) {
    if (idx + 4 > str.size()) return false;
    uint32_t val = 0;
    for (int i = 0; i < 4; ++i) {
        char h = str[idx++];
        val <<= 4;
        if (h >= '0' && h <= '9') val |= static_cast<uint32_t>(h - '0');
        else if (h >= 'a' && h <= 'f') val |= static_cast<uint32_t>(h - 'a' + 10);
        else if (h >= 'A' && h <= 'F') val |= static_cast<uint32_t>(h - 'A' + 10);
        else return false;
    }
    out = val;
    return true;
}

void append_utf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | ((cp >> 6) & 0x1Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | ((cp >> 12) & 0x0Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | ((cp >> 18) & 0x07u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

bool parse_string(const std::string& str, size_t& idx, std::string& out) {
    if (idx >= str.size() || str[idx] != '"') return false;
    idx++; // Skip opening quote
    out.clear();

    while (idx < str.size()) {
        char c = str[idx++];
        if (c == '"') return true;

        if (c == '\\') {
            if (idx >= str.size()) return false;
            char esc = str[idx++];
            switch (esc) {
                case '"':  out.push_back('"');  break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/');  break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!parse_hex4(str, idx, cp)) return false;

                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        // UTF-16 surrogate pair
                        if (idx + 6 > str.size() || str[idx] != '\\' || str[idx + 1] != 'u') {
                            return false;
                        }
                        idx += 2;
                        uint32_t low = 0;
                        if (!parse_hex4(str, idx, low) || low < 0xDC00u || low > 0xDFFFu) {
                            return false;
                        }
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                    } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                        return false; // Unpaired low surrogate
                    }

                    append_utf8(out, cp);
                    break;
                }
                default:
                    return false;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

bool parse_value(const std::string& str, size_t& idx, JsonValue& val);

bool parse_object(const std::string& str, size_t& idx, JsonValue& val) {
    if (idx >= str.size() || str[idx] != '{') return false;
    idx++; // Skip '{'
    val.type = JsonType::Object;
    val.obj_val.clear();

    skip_whitespace(str, idx);
    if (idx < str.size() && str[idx] == '}') {
        idx++;
        return true;
    }

    while (idx < str.size()) {
        skip_whitespace(str, idx);
        std::string key;
        if (!parse_string(str, idx, key)) return false;

        skip_whitespace(str, idx);
        if (idx >= str.size() || str[idx] != ':') return false;
        idx++; // Skip ':'

        skip_whitespace(str, idx);
        JsonValue sub_val;
        if (!parse_value(str, idx, sub_val)) return false;

        val.obj_val[key] = std::move(sub_val);

        skip_whitespace(str, idx);
        if (idx < str.size() && str[idx] == ',') {
            idx++;
            continue;
        }
        if (idx < str.size() && str[idx] == '}') {
            idx++;
            return true;
        }
        return false;
    }
    return false;
}

bool parse_array(const std::string& str, size_t& idx, JsonValue& val) {
    if (idx >= str.size() || str[idx] != '[') return false;
    idx++; // Skip '['
    val.type = JsonType::Array;

    skip_whitespace(str, idx);
    if (idx < str.size() && str[idx] == ']') {
        idx++;
        return true;
    }

    while (idx < str.size()) {
        JsonValue elem;
        if (!parse_value(str, idx, elem)) return false;

        skip_whitespace(str, idx);
        if (idx < str.size() && str[idx] == ',') {
            idx++;
            continue;
        }
        if (idx < str.size() && str[idx] == ']') {
            idx++;
            return true;
        }
        return false;
    }
    return false;
}

bool parse_number(const std::string& str, size_t& idx, JsonValue& val) {
    val.type = JsonType::Number;
    val.num_val = 0;
    val.is_uint64 = false;

    size_t start = idx;
    bool negative = false;
    if (str[idx] == '-') {
        negative = true;
        idx++;
    }

    size_t digits_start = idx;
    while (idx < str.size() && std::isdigit(static_cast<unsigned char>(str[idx])) != 0) {
        idx++;
    }
    if (idx == digits_start) {
        return false; // '-' without digits
    }

    bool has_fraction_or_exp = false;
    if (idx < str.size() && str[idx] == '.') {
        has_fraction_or_exp = true;
        idx++;
        size_t frac_start = idx;
        while (idx < str.size() && std::isdigit(static_cast<unsigned char>(str[idx])) != 0) {
            idx++;
        }
        if (idx == frac_start) return false;
    }
    if (idx < str.size() && (str[idx] == 'e' || str[idx] == 'E')) {
        has_fraction_or_exp = true;
        idx++;
        if (idx < str.size() && (str[idx] == '+' || str[idx] == '-')) {
            idx++;
        }
        size_t exp_start = idx;
        while (idx < str.size() && std::isdigit(static_cast<unsigned char>(str[idx])) != 0) {
            idx++;
        }
        if (idx == exp_start) return false;
    }

    val.str_val = str.substr(start, idx - start);
    if (!negative && !has_fraction_or_exp) {
        uint64_t parsed = 0;
        const char* begin = val.str_val.data();
        const char* end = begin + val.str_val.size();
        auto res = std::from_chars(begin, end, parsed);
        if (res.ec == std::errc{} && res.ptr == end) {
            val.num_val = parsed;
            val.is_uint64 = true;
        }
    }
    return true;
}

bool parse_value(const std::string& str, size_t& idx, JsonValue& val) {
    skip_whitespace(str, idx);
    if (idx >= str.size()) return false;

    char c = str[idx];
    if (c == '"') {
        val.type = JsonType::String;
        return parse_string(str, idx, val.str_val);
    }
    if (c == '{') {
        return parse_object(str, idx, val);
    }
    if (c == '[') {
        return parse_array(str, idx, val);
    }
    if (c == 't' && str.compare(idx, 4, "true") == 0) {
        idx += 4;
        val.type = JsonType::Boolean;
        val.bool_val = true;
        return true;
    }
    if (c == 'f' && str.compare(idx, 5, "false") == 0) {
        idx += 5;
        val.type = JsonType::Boolean;
        val.bool_val = false;
        return true;
    }
    if (c == 'n' && str.compare(idx, 4, "null") == 0) {
        idx += 4;
        val.type = JsonType::Null;
        return true;
    }
    if (c == '-' || std::isdigit(static_cast<unsigned char>(c)) != 0) {
        return parse_number(str, idx, val);
    }

    return false;
}

} // namespace

std::optional<JsonValue> JsonParser::parse(const std::string& str) {
    size_t idx = 0;
    skip_whitespace(str, idx);
    JsonValue root;
    if (parse_value(str, idx, root)) {
        skip_whitespace(str, idx);
        if (idx == str.size()) {
            return root;
        }
    }
    return std::nullopt;
}

std::string JsonParser::escape_string(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
                    out += buf;
                } else {
                    out.push_back(c);
                }
                break;
        }
    }
    return out;
}

bool parse_workload_command(const std::string& line, WorkloadCommand& cmd, std::string& error_msg) {
    cmd = WorkloadCommand{};
    error_msg.clear();

    auto parsed = JsonParser::parse(line);
    if (!parsed || parsed->type != JsonType::Object) {
        error_msg = "Malformed JSON object";
        return false;
    }

    const auto& obj = *parsed;
    if (!obj.has("id") || obj["id"].type != JsonType::Number || !obj["id"].is_uint64) {
        error_msg = "Missing or invalid 'id' (expected uint64)";
        return false;
    }
    cmd.id = obj["id"].num_val;

    if (!obj.has("op") || obj["op"].type != JsonType::String) {
        error_msg = "Missing or invalid 'op' (expected string)";
        return false;
    }

    cmd.op = obj["op"].str_val;
    std::transform(cmd.op.begin(), cmd.op.end(), cmd.op.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });

    if (cmd.op == "verify") {
        return true;
    }

    if (cmd.op == "put" || cmd.op == "get" || cmd.op == "delete" || cmd.op == "del") {
        if (!obj.has("key") || obj["key"].type != JsonType::Number || !obj["key"].is_uint64) {
            error_msg = "Missing or invalid 'key' (expected uint64)";
            return false;
        }
        cmd.key = obj["key"].num_val;

        if (cmd.op == "put") {
            if (!obj.has("value") || obj["value"].type != JsonType::String) {
                error_msg = "Missing or invalid 'value' (expected string)";
                return false;
            }
            cmd.value = obj["value"].str_val;
        }
        return true;
    }

    error_msg = "Unknown operation: " + cmd.op;
    return false;
}

std::string format_response(uint64_t id, const std::string& status, const std::optional<std::string>& value) {
    std::ostringstream ss;
    ss << "{\"id\": " << id << ", \"status\": \"" << JsonParser::escape_string(status) << "\"";
    if (value.has_value()) {
        ss << ", \"value\": \"" << JsonParser::escape_string(*value) << "\"";
    }
    ss << "}";
    return ss.str();
}

std::string format_error_response(std::optional<uint64_t> id, const std::string& message) {
    std::ostringstream ss;
    ss << "{\"id\": ";
    if (id.has_value()) {
        ss << *id;
    } else {
        ss << "null";
    }
    ss << ", \"status\": \"error\", \"message\": \"" << JsonParser::escape_string(message) << "\"}";
    return ss.str();
}

} // namespace storage
