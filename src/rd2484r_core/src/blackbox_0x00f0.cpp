#include "rd2484r_core/blackbox_0x00f0.hpp"

#include <cmath>
#include <cstring>
#include <limits>

#include "rd2484r_core/coordinate.hpp"
#include "rd2484r_core/crc.hpp"
#include "rd2484r_core/dji_v2.hpp"

namespace rd2484r
{
namespace
{

std::uint16_t read_u16_le(const std::uint8_t * p)
{
  return static_cast<std::uint16_t>(p[0]) |
         static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[1]) << 8U);
}

std::uint32_t read_u32_le(const std::uint8_t * p)
{
  return static_cast<std::uint32_t>(p[0]) |
         static_cast<std::uint32_t>(static_cast<std::uint32_t>(p[1]) << 8U) |
         static_cast<std::uint32_t>(static_cast<std::uint32_t>(p[2]) << 16U) |
         static_cast<std::uint32_t>(static_cast<std::uint32_t>(p[3]) << 24U);
}

void write_u16_le(std::uint8_t * p, std::uint16_t value)
{
  p[0] = static_cast<std::uint8_t>(value & 0xFFU);
  p[1] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
}

void write_u32_le(std::uint8_t * p, std::uint32_t value)
{
  p[0] = static_cast<std::uint8_t>(value & 0xFFU);
  p[1] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
  p[2] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
  p[3] = static_cast<std::uint8_t>((value >> 24U) & 0xFFU);
}

bool has_blackbox_magic(const std::uint8_t * data, std::size_t size)
{
  return size >= 3 && data[0] == kBlackboxMagic0 && data[1] == kBlackboxMagic1 &&
         data[2] == kBlackboxMagic2;
}

}  // namespace

Result<BlackboxHeader> parse_blackbox_header(const std::uint8_t * data, std::size_t size)
{
  if (data == nullptr || size == 0) {
    return Result<BlackboxHeader>::failure(
      Error::make(ErrorCode::EmptyInput, "empty 0x00F0 payload"));
  }
  if (size < kBlackboxHeaderSize) {
    return Result<BlackboxHeader>::failure(
      Error::make(ErrorCode::Truncated, "0x00F0 payload shorter than 19-byte header", size));
  }
  if (!has_blackbox_magic(data, size)) {
    return Result<BlackboxHeader>::failure(
      Error::make(ErrorCode::BadMagic, "0x00F0 magic 03 10 07 not found", 0));
  }
  BlackboxHeader header;
  header.seq = read_u16_le(data + 3);
  header.timestamp_a_us = read_u32_le(data + 5);
  header.timestamp_b_us = read_u32_le(data + 9);
  header.record_bytes = read_u16_le(data + 13);
  header.ring_head = data[15];
  header.batch_count = data[16];
  header.record_checksum = data[17];
  header.header_checksum = data[18];
  if (header.record_bytes % kBlackboxRecordSize != 0) {
    return Result<BlackboxHeader>::failure(
      Error::make(
        ErrorCode::LengthMismatch,
        "0x00F0 record_bytes " + std::to_string(header.record_bytes) +
        " is not a multiple of 12",
        13));
  }
  header.record_count = header.record_bytes / kBlackboxRecordSize;
  return Result<BlackboxHeader>::success(header);
}

Result<BlackboxHeader> parse_blackbox_header(const std::vector<std::uint8_t> & bytes)
{
  return parse_blackbox_header(bytes.data(), bytes.size());
}

Result<RadarFrame> decode_blackbox_0x00f0(const std::uint8_t * data, std::size_t size)
{
  auto header_result = parse_blackbox_header(data, size);
  if (!header_result.ok()) {
    return Result<RadarFrame>::failure(header_result.error);
  }
  const BlackboxHeader & header = *header_result;
  const std::size_t declared = kBlackboxHeaderSize + header.record_bytes;
  if (declared != size) {
    return Result<RadarFrame>::failure(
      Error::make(
        ErrorCode::LengthMismatch,
        "0x00F0 declared length " + std::to_string(declared) + " != payload size " +
        std::to_string(size),
        13));
  }
  if (header.record_count > kBlackboxMaxRecords) {
    return Result<RadarFrame>::failure(
      Error::make(ErrorCode::TooManyPoints, "0x00F0 record count exceeds 5461", 13));
  }
  const std::uint8_t record_sum = sum8(data + kBlackboxHeaderSize, header.record_bytes);
  if (record_sum != header.record_checksum) {
    return Result<RadarFrame>::failure(
      Error::make(
        ErrorCode::ChecksumMismatch,
        "0x00F0 record sum8 mismatch (header " + std::to_string(header.record_checksum) +
        ", computed " + std::to_string(record_sum) + ")",
        17));
  }
  const std::uint8_t header_sum = sum8(data + 1, 17);
  if (header_sum != header.header_checksum) {
    return Result<RadarFrame>::failure(
      Error::make(
        ErrorCode::ChecksumMismatch,
        "0x00F0 header sum8 mismatch (header " + std::to_string(header.header_checksum) +
        ", computed " + std::to_string(header_sum) + ")",
        18));
  }

  RadarFrame frame;
  frame.source_kind = SourceKind::Unknown;
  frame.source_seq = header.seq;
  frame.timestamp_a_us = header.timestamp_a_us;
  frame.timestamp_b_us = header.timestamp_b_us;
  frame.has_header_timestamps = true;
  frame.ring_head = header.ring_head;
  frame.batch_count = header.batch_count;
  frame.points.reserve(header.record_count);

  for (std::size_t i = 0; i < header.record_count; ++i) {
    const std::size_t off = kBlackboxHeaderSize + i * kBlackboxRecordSize;
    const std::uint8_t * rec = data + off;
    const std::uint16_t c0 = read_u16_le(rec + 0);
    const std::uint16_t c1 = read_u16_le(rec + 2);
    const std::uint16_t c2 = read_u16_le(rec + 4);
    const std::uint16_t c3 = read_u16_le(rec + 6);
    const std::uint16_t c4 = read_u16_le(rec + 8);
    const std::uint16_t c5 = read_u16_le(rec + 10);

    // Raw azimuth is mrad.  At most 6283 fits in [0, 2*pi); larger values are
    // not representable by a single 16-bit record after the firmware scaling.
    if (c0 > 6283U) {
      return Result<RadarFrame>::failure(
        Error::make(
          ErrorCode::InvalidField,
          "0x00F0 record " + std::to_string(i) + " azimuth " + std::to_string(c0) +
          " mrad outside [0, 6283]",
          off));
    }
    const double az_unwrapped = static_cast<double>(c0) / 1000.0;
    const double el = static_cast<double>(c1) / 1000.0 - kStoredElevationOffsetRad;
    const double range_m = static_cast<double>(c2) / 1000.0;
    if (c2 == 0U) {
      return Result<RadarFrame>::failure(
        Error::make(
          ErrorCode::InvalidField,
          "0x00F0 record " + std::to_string(i) + " has zero slant range",
          off + 4));
    }
    if (!std::isfinite(el) || el < -kPi / 2.0 - 1e-6 || el > kPi / 2.0 + 1e-6) {
      return Result<RadarFrame>::failure(
        Error::make(
          ErrorCode::InvalidField,
          "0x00F0 record " + std::to_string(i) + " elevation " + std::to_string(el) +
          " rad outside [-pi/2, pi/2]",
          off + 2));
    }

    RadarPoint point;
    point.range_m = range_m;
    point.azimuth_rad = normalize_azimuth_rad(az_unwrapped);
    point.elevation_rad = el;
    const Cartesian xyz = spherical_to_flu(range_m, el, point.azimuth_rad);
    point.x_m = xyz.x;
    point.y_m = xyz.y;
    point.z_m = xyz.z;
    point.has_cartesian = true;

    // Uncalibrated native quantities.  Confidence is unknown, not zero.
    point.intensity = static_cast<double>(c3);
    point.has_intensity = true;
    point.secondary_metric = static_cast<double>(c4);
    point.has_secondary_metric = true;
    point.confidence = kNaN;
    point.has_confidence = false;
    point.label = Label::Unclassified;
    point.label_known = false;

    point.subtype = 0;
    point.source_id = 0;
    point.source_time_us = c5;
    point.has_source_time = true;
    frame.points.push_back(point);
  }
  return Result<RadarFrame>::success(std::move(frame));
}

Result<RadarFrame> decode_blackbox_0x00f0(const std::vector<std::uint8_t> & bytes)
{
  return decode_blackbox_0x00f0(bytes.data(), bytes.size());
}

Result<std::vector<std::uint8_t>> build_blackbox_payload(
  std::uint16_t seq, std::uint32_t timestamp_a_us, std::uint32_t timestamp_b_us,
  const std::vector<RawBlackboxRecord> & records, std::uint8_t ring_head,
  std::uint8_t batch_count)
{
  if (records.size() > kBlackboxMaxRecords) {
    return Result<std::vector<std::uint8_t>>::failure(
      Error::make(ErrorCode::TooManyPoints, "too many records for 19+12N payload"));
  }
  const std::size_t record_bytes = records.size() * kBlackboxRecordSize;
  std::vector<std::uint8_t> out(kBlackboxHeaderSize + record_bytes, 0);
  out[0] = kBlackboxMagic0;
  out[1] = kBlackboxMagic1;
  out[2] = kBlackboxMagic2;
  write_u16_le(out.data() + 3, seq);
  write_u32_le(out.data() + 5, timestamp_a_us);
  write_u32_le(out.data() + 9, timestamp_b_us);
  write_u16_le(out.data() + 13, static_cast<std::uint16_t>(record_bytes));
  out[15] = ring_head;
  out[16] = batch_count != 0
    ? batch_count
    : static_cast<std::uint8_t>((records.size() + 4999U) / 5000U);
  for (std::size_t i = 0; i < records.size(); ++i) {
    std::uint8_t * rec = out.data() + kBlackboxHeaderSize + i * kBlackboxRecordSize;
    write_u16_le(rec + 0, records[i].azimuth_mrad);
    write_u16_le(rec + 2, records[i].elevation_unwrapped_mrad);
    write_u16_le(rec + 4, records[i].range_mm);
    write_u16_le(rec + 6, records[i].c3);
    write_u16_le(rec + 8, records[i].c4);
    write_u16_le(rec + 10, records[i].c5);
  }
  out[17] = sum8(out.data() + kBlackboxHeaderSize, record_bytes);
  out[18] = sum8(out.data() + 1, 17);
  return Result<std::vector<std::uint8_t>>::success(std::move(out));
}

DatagramDecodeResult decode_radar_udp_datagram(const std::uint8_t * data, std::size_t size)
{
  DatagramDecodeResult out;
  if (data == nullptr || size == 0) {
    out.kind = DatagramKind::Rejected;
    out.error = Error::make(ErrorCode::EmptyInput, "empty UDP datagram");
    return out;
  }
  if (data[0] == 0x55U) {
    auto v2 = parse_dji_v2_frame(data, size);
    if (!v2.ok()) {
      out.kind = DatagramKind::Rejected;
      out.error = v2.error;
      return out;
    }
    if (v2->msg_id != kMsgBlackboxV2) {
      out.kind = DatagramKind::IgnoredUnsupported;
      char buf[64];
      std::snprintf(buf, sizeof(buf), "unsupported DJI V2 msg_id 0x%04X", v2->msg_id);
      out.info = buf;
      return out;
    }
    auto decoded = decode_blackbox_0x00f0(v2->payload.data(), v2->payload.size());
    if (!decoded.ok()) {
      out.kind = DatagramKind::Rejected;
      out.error = decoded.error;
      return out;
    }
    out.kind = DatagramKind::Accepted;
    out.frame = std::move(*decoded);
    return out;
  }
  if (size >= 3 && data[0] == kBlackboxMagic0 && data[1] == kBlackboxMagic1 &&
    data[2] == kBlackboxMagic2)
  {
    auto decoded = decode_blackbox_0x00f0(data, size);
    if (!decoded.ok()) {
      out.kind = DatagramKind::Rejected;
      out.error = decoded.error;
      return out;
    }
    out.kind = DatagramKind::Accepted;
    out.frame = std::move(*decoded);
    return out;
  }
  out.kind = DatagramKind::Rejected;
  out.error = Error::make(
    ErrorCode::BadMagic,
    "datagram is neither a DJI V2 frame (0x55...) nor a raw 0x00F0 payload", 0);
  return out;
}

DatagramDecodeResult decode_radar_udp_datagram(const std::vector<std::uint8_t> & datagram)
{
  return decode_radar_udp_datagram(datagram.data(), datagram.size());
}

}  // namespace rd2484r
