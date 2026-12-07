#include "record.hpp"
#include "checksum.hpp"

#include <cstring>
#include <limits>
#include <stdexcept>

namespace storage {

void encode_uint32_le(uint8_t* dst, uint32_t val) {
    dst[0] = static_cast<uint8_t>(val & 0xFFu);
    dst[1] = static_cast<uint8_t>((val >> 8) & 0xFFu);
    dst[2] = static_cast<uint8_t>((val >> 16) & 0xFFu);
    dst[3] = static_cast<uint8_t>((val >> 24) & 0xFFu);
}

uint32_t decode_uint32_le(const uint8_t* src) {
    return static_cast<uint32_t>(src[0]) |
           (static_cast<uint32_t>(src[1]) << 8) |
           (static_cast<uint32_t>(src[2]) << 16) |
           (static_cast<uint32_t>(src[3]) << 24);
}

void encode_uint64_le(uint8_t* dst, uint64_t val) {
    for (int i = 0; i < 8; ++i) {
        dst[i] = static_cast<uint8_t>((val >> (i * 8)) & 0xFFu);
    }
}

uint64_t decode_uint64_le(const uint8_t* src) {
    uint64_t val = 0;
    for (int i = 0; i < 8; ++i) {
        val |= (static_cast<uint64_t>(src[i]) << (i * 8));
    }
    return val;
}

uint32_t compute_record_crc(uint8_t op_byte,
                            const uint8_t* key_le,
                            const uint8_t* val_size_le,
                            const void* payload,
                            uint32_t val_size) {
    uint32_t crc = 0xFFFFFFFFu;
    crc = CRC32::update(crc, &op_byte, 1);
    crc = CRC32::update(crc, key_le, 8);
    crc = CRC32::update(crc, val_size_le, 4);
    if (val_size > 0) {
        crc = CRC32::update(crc, payload, val_size);
    }
    return crc ^ 0xFFFFFFFFu;
}

std::vector<uint8_t> Record::serialize() const {
    return serialize(type, key, value);
}

std::vector<uint8_t> Record::serialize(OpType type, uint64_t key, std::string_view value) {
    if (type != OpType::DELETE && value.size() > std::numeric_limits<uint32_t>::max()) {
        throw std::runtime_error("Value exceeds maximum supported size (4 GiB)");
    }

    uint8_t op_byte = static_cast<uint8_t>(type);
    uint32_t val_sz = (type == OpType::DELETE) ? 0u : static_cast<uint32_t>(value.size());

    uint8_t key_buf[8];
    uint8_t sz_buf[4];
    encode_uint64_le(key_buf, key);
    encode_uint32_le(sz_buf, val_sz);

    uint32_t checksum = compute_record_crc(op_byte, key_buf, sz_buf, value.data(), val_sz);

    std::vector<uint8_t> buffer(RECORD_HEADER_SIZE + val_sz);
    buffer[0] = RECORD_MAGIC;
    buffer[1] = op_byte;
    encode_uint32_le(&buffer[2], checksum);
    std::memcpy(&buffer[6], key_buf, 8);
    std::memcpy(&buffer[14], sz_buf, 4);
    if (val_sz > 0) {
        std::memcpy(&buffer[RECORD_HEADER_SIZE], value.data(), val_sz);
    }

    return buffer;
}

} // namespace storage
