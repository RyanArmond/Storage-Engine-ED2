#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace storage {

enum class OpType : uint8_t {
    PUT = 0x01,
    DELETE = 0x02
};

// Binary record layout (18-byte Little-Endian header + variable payload):
// [0]     Magic (1B = 0xED)
// [1]     OpType (1B: 0x01 PUT | 0x02 DELETE)
// [2..5]  CRC32 (4B: over OpType + Key + ValSize + Payload)
// [6..13] Key (8B: uint64_t LE)
// [14..17] ValSize (4B: uint32_t LE, 0 for DELETE)
// [18..]  Payload (ValSize bytes)
constexpr uint8_t RECORD_MAGIC = 0xED;
constexpr size_t RECORD_HEADER_SIZE = 18;

struct Record {
    OpType type;
    uint64_t key;
    std::string value;

    std::vector<uint8_t> serialize() const;
    static std::vector<uint8_t> serialize(OpType type, uint64_t key, std::string_view value);
};

uint32_t compute_record_crc(uint8_t op_byte,
                            const uint8_t* key_le,
                            const uint8_t* val_size_le,
                            const void* payload,
                            uint32_t val_size);

void encode_uint32_le(uint8_t* dst, uint32_t val);
uint32_t decode_uint32_le(const uint8_t* src);
void encode_uint64_le(uint8_t* dst, uint64_t val);
uint64_t decode_uint64_le(const uint8_t* src);

} // namespace storage
