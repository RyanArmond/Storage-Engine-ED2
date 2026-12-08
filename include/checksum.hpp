#pragma once

#include <cstddef>
#include <cstdint>

namespace storage {

// Standard IEEE 802.3 CRC-32 checksum (polynomial 0xEDB88320).
class CRC32 {
public:
    static uint32_t calculate(const void* data, size_t length);
    static uint32_t update(uint32_t crc, const void* data, size_t length);
};

} // namespace storage
