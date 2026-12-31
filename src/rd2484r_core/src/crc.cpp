#include "rd2484r_core/crc.hpp"

namespace rd2484r
{

std::uint8_t crc8_dji(const std::uint8_t * data, std::size_t size, std::uint8_t init)
{
  std::uint8_t crc = init;
  for (std::size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = static_cast<std::uint8_t>((crc & 1U) ? ((crc >> 1U) ^ 0x8CU) : (crc >> 1U));
    }
  }
  return crc;
}

std::uint16_t crc16_dji(const std::uint8_t * data, std::size_t size, std::uint16_t init)
{
  std::uint16_t crc = init;
  for (std::size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = static_cast<std::uint16_t>((crc & 1U) ? ((crc >> 1U) ^ 0x8408U) : (crc >> 1U));
    }
  }
  return crc;
}

std::uint32_t crc32_ieee(const std::uint8_t * data, std::size_t size)
{
  std::uint32_t crc = 0xFFFFFFFFU;
  for (std::size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 1U) ? ((crc >> 1U) ^ 0xEDB88320U) : (crc >> 1U);
    }
  }
  return ~crc;
}

std::uint8_t sum8(const std::uint8_t * data, std::size_t size)
{
  std::uint32_t total = 0;
  for (std::size_t i = 0; i < size; ++i) {
    total += data[i];
  }
  return static_cast<std::uint8_t>(total & 0xFFU);
}

}  // namespace rd2484r
