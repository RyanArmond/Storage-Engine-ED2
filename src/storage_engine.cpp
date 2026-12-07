#include "storage_engine.hpp"
#include "record.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace storage {

namespace fs = std::filesystem;

namespace {

struct ParsedRecord {
    OpType type;
    uint64_t key;
    uint32_t val_size;
};

void pwrite_all(int fd, const void* buf, size_t count, off_t offset) {
    const auto* ptr = static_cast<const uint8_t*>(buf);
    size_t written_total = 0;
    while (written_total < count) {
        ssize_t n = ::pwrite(fd, ptr + written_total, count - written_total, offset + written_total);
        if (n < 0) {
            if (errno == EINTR) continue;
            throw std::runtime_error("Disk write error: " + std::string(std::strerror(errno)));
        }
        if (n == 0) {
            throw std::runtime_error("Disk write returned 0 bytes (disk may be full)");
        }
        written_total += static_cast<size_t>(n);
    }
}

// Returns false if EOF is reached before reading 'count' bytes.
bool pread_exact(int fd, void* buf, size_t count, off_t offset) {
    auto* ptr = static_cast<uint8_t*>(buf);
    size_t read_total = 0;
    while (read_total < count) {
        ssize_t n = ::pread(fd, ptr + read_total, count - read_total, offset + read_total);
        if (n < 0) {
            if (errno == EINTR) continue;
            throw std::runtime_error("Disk read error: " + std::string(std::strerror(errno)));
        }
        if (n == 0) {
            return false;
        }
        read_total += static_cast<size_t>(n);
    }
    return true;
}

std::string format_hex_byte(uint8_t byte) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "0x%02X", byte);
    return buf;
}

// Reads and validates a single record at 'offset'. Used by both recover() and verify().
bool read_valid_record(int fd,
                       uint64_t offset,
                       uint64_t file_size,
                       std::vector<uint8_t>& payload_buf,
                       ParsedRecord& out,
                       std::string& error) {
    if (offset + RECORD_HEADER_SIZE > file_size) {
        error = "Truncated record header at offset " + std::to_string(offset);
        return false;
    }

    uint8_t header[RECORD_HEADER_SIZE];
    if (!pread_exact(fd, header, RECORD_HEADER_SIZE, static_cast<off_t>(offset))) {
        error = "Incomplete header read at offset " + std::to_string(offset);
        return false;
    }

    if (header[0] != RECORD_MAGIC) {
        error = "Invalid magic byte (" + format_hex_byte(header[0]) + ") at offset " + std::to_string(offset);
        return false;
    }

    uint8_t op_byte = header[1];
    if (op_byte != static_cast<uint8_t>(OpType::PUT) && op_byte != static_cast<uint8_t>(OpType::DELETE)) {
        error = "Invalid operation type (" + std::to_string(op_byte) + ") at offset " + std::to_string(offset);
        return false;
    }

    uint32_t stored_crc = decode_uint32_le(&header[2]);
    uint64_t key = decode_uint64_le(&header[6]);
    uint32_t val_size = decode_uint32_le(&header[14]);

    if (op_byte == static_cast<uint8_t>(OpType::DELETE) && val_size != 0) {
        error = "DELETE record with non-zero val_size at offset " + std::to_string(offset);
        return false;
    }

    if (offset + RECORD_HEADER_SIZE + val_size > file_size) {
        error = "Truncated payload for key " + std::to_string(key) + " at offset " + std::to_string(offset);
        return false;
    }

    if (val_size > payload_buf.size()) {
        payload_buf.resize(val_size);
    }
    if (val_size > 0 && !pread_exact(fd, payload_buf.data(), val_size, static_cast<off_t>(offset + RECORD_HEADER_SIZE))) {
        error = "Incomplete payload read at offset " + std::to_string(offset + RECORD_HEADER_SIZE);
        return false;
    }

    uint32_t calc_crc = compute_record_crc(op_byte, &header[6], &header[14], payload_buf.data(), val_size);
    if (calc_crc != stored_crc) {
        error = "CRC32 mismatch at offset " + std::to_string(offset);
        return false;
    }

    out = ParsedRecord{static_cast<OpType>(op_byte), key, val_size};
    return true;
}

uint64_t get_file_size(int fd) {
    struct stat st{};
    if (::fstat(fd, &st) < 0) {
        throw std::runtime_error("Failed to stat log file: " + std::string(std::strerror(errno)));
    }
    return static_cast<uint64_t>(st.st_size);
}

VerifyReport verify_log_file(const std::string& data_dir, bool build_active_stats) {
    VerifyReport report;

    if (!fs::exists(data_dir)) {
        report.is_healthy = false;
        report.errors.push_back("Data directory does not exist: " + data_dir);
        return report;
    }

    std::string log_path = (fs::path(data_dir) / "data.log").string();
    if (!fs::exists(log_path)) {
        report.is_healthy = false;
        report.errors.push_back("Log file data.log not found in: " + data_dir);
        return report;
    }

    int fd = ::open(log_path.c_str(), O_RDONLY);
    if (fd < 0) {
        report.is_healthy = false;
        report.errors.push_back("Unable to open log file: " + std::string(std::strerror(errno)));
        return report;
    }

    try {
        report.total_log_bytes = get_file_size(fd);
        uint64_t offset = 0;
        std::unordered_map<uint64_t, uint32_t> active_sizes;
        std::vector<uint8_t> payload_buf;

        while (offset < report.total_log_bytes) {
            ParsedRecord rec{};
            std::string error;
            if (!read_valid_record(fd, offset, report.total_log_bytes, payload_buf, rec, error)) {
                report.is_healthy = false;
                report.corrupted_records++;
                report.errors.push_back(error);
                break;
            }

            report.total_records++;
            if (rec.type == OpType::PUT) {
                report.put_records++;
                if (build_active_stats) {
                    active_sizes[rec.key] = rec.val_size;
                }
            } else {
                report.delete_records++;
                if (build_active_stats) {
                    active_sizes.erase(rec.key);
                }
            }

            offset += RECORD_HEADER_SIZE + rec.val_size;
        }

        if (build_active_stats) {
            report.active_keys = active_sizes.size();
            for (const auto& [_, sz] : active_sizes) {
                report.active_bytes += sz;
            }
        }
    } catch (const std::exception& e) {
        report.is_healthy = false;
        report.errors.push_back(e.what());
    }

    ::close(fd);
    return report;
}

} // namespace

StorageEngine::StorageEngine() = default;

StorageEngine::~StorageEngine() {
    close();
}

void StorageEngine::init(const std::string& data_dir) {
    std::error_code ec;
    fs::create_directories(data_dir, ec);
    if (ec) {
        throw std::runtime_error("Failed to create data directory: " + ec.message());
    }

    std::string log_path = (fs::path(data_dir) / "data.log").string();
    int fd = ::open(log_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        throw std::runtime_error("Failed to initialize log file: " + std::string(std::strerror(errno)));
    }
    ::fdatasync(fd);
    ::close(fd);
}

void StorageEngine::open(const std::string& data_dir) {
    close();

    std::error_code ec;
    fs::create_directories(data_dir, ec);
    if (ec) {
        throw std::runtime_error("Failed to create data directory: " + ec.message());
    }

    data_dir_ = data_dir;
    log_file_path_ = (fs::path(data_dir) / "data.log").string();

    log_fd_ = ::open(log_file_path_.c_str(), O_RDWR | O_CREAT, 0644);
    if (log_fd_ < 0) {
        throw std::runtime_error("Failed to open log file: " + std::string(std::strerror(errno)));
    }

    recover();
}

void StorageEngine::sync() {
    if (log_fd_ >= 0 && !corrupted_ && ::fdatasync(log_fd_) < 0) {
        throw std::runtime_error("Failed to sync log file: " + std::string(std::strerror(errno)));
    }
}

VerifyReport StorageEngine::verify() {
    sync();
    VerifyReport report = verify_log_file(data_dir_, false);
    if (report.is_healthy) {
        report.active_keys = keydir_.size();
        for (const auto& [_, entry] : keydir_) {
            report.active_bytes += entry.val_size;
        }
    }
    return report;
}

void StorageEngine::close() {
    if (log_fd_ >= 0) {
        if (!corrupted_) {
            ::fdatasync(log_fd_);
        }
        ::close(log_fd_);
        log_fd_ = -1;
    }
    keydir_.clear();
    append_offset_ = 0;
    corrupted_ = false;
    corruption_error_.clear();
}

void StorageEngine::ensure_healthy() const {
    if (corrupted_) {
        throw std::runtime_error("Storage log is corrupted: " + corruption_error_);
    }
}

void StorageEngine::recover() {
    keydir_.clear();
    append_offset_ = 0;
    corrupted_ = false;
    corruption_error_.clear();

    uint64_t file_size = get_file_size(log_fd_);
    uint64_t offset = 0;
    std::vector<uint8_t> payload_buf;

    while (offset < file_size) {
        ParsedRecord rec{};
        std::string error;
        if (!read_valid_record(log_fd_, offset, file_size, payload_buf, rec, error)) {
            corrupted_ = true;
            corruption_error_ = error;
            break;
        }

        if (rec.type == OpType::PUT) {
            keydir_[rec.key] = KeyDirEntry{offset, offset + RECORD_HEADER_SIZE, rec.val_size};
        } else {
            keydir_.erase(rec.key);
        }

        offset += RECORD_HEADER_SIZE + rec.val_size;
    }

    append_offset_ = offset;
}

bool StorageEngine::put(uint64_t key, const std::string& value) {
    ensure_healthy();

    std::vector<uint8_t> buffer = Record::serialize(OpType::PUT, key, value);
    pwrite_all(log_fd_, buffer.data(), buffer.size(), static_cast<off_t>(append_offset_));

    keydir_[key] = KeyDirEntry{
        append_offset_,
        append_offset_ + RECORD_HEADER_SIZE,
        static_cast<uint32_t>(value.size())
    };
    append_offset_ += buffer.size();
    return true;
}

bool StorageEngine::get(uint64_t key, std::string& value) {
    ensure_healthy();

    auto it = keydir_.find(key);
    if (it == keydir_.end()) {
        return false;
    }

    const KeyDirEntry& entry = it->second;
    value.resize(entry.val_size);
    if (entry.val_size > 0 &&
        !pread_exact(log_fd_, value.data(), entry.val_size, static_cast<off_t>(entry.val_offset))) {
        throw std::runtime_error("Unexpected EOF reading value for key " + std::to_string(key));
    }
    return true;
}

bool StorageEngine::del(uint64_t key) {
    ensure_healthy();

    auto it = keydir_.find(key);
    if (it == keydir_.end()) {
        return false;
    }

    std::vector<uint8_t> buffer = Record::serialize(OpType::DELETE, key, "");
    pwrite_all(log_fd_, buffer.data(), buffer.size(), static_cast<off_t>(append_offset_));

    keydir_.erase(it);
    append_offset_ += buffer.size();
    return true;
}

VerifyReport StorageEngine::verify(const std::string& data_dir) {
    return verify_log_file(data_dir, true);
}

} // namespace storage
