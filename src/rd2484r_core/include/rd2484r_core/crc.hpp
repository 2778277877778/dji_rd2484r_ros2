#pragma once

#include <cstddef>
#include <cstdint>

namespace rd2484r
{

// CRC-8 used by DJI V1/V2 headers in the upstream research notes.
// Reflected polynomial 0x8C, initial value 0x77.
std::uint8_t crc8_dji(const std::uint8_t * data, std::size_t size, std::uint8_t init = 0x77);

// CRC-16 used by DJI V1/V2 trailers in the upstream research notes.
// Reflected polynomial 0x8408, initial value 0x3692.
std::uint16_t crc16_dji(const std::uint8_t * data, std::size_t size, std::uint16_t init = 0x3692);

// Standard IEEE 802.3 CRC-32 (same value as Python zlib.crc32).
std::uint32_t crc32_ieee(const std::uint8_t * data, std::size_t size);

// Low eight bits of the byte-wise sum, used by the 19-byte 0x00F0 header.
std::uint8_t sum8(const std::uint8_t * data, std::size_t size);

}  // namespace rd2484r
