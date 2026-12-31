#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "rd2484r_core/blackbox_0x00f0.hpp"
#include "rd2484r_core/coordinate.hpp"
#include "rd2484r_core/types.hpp"
#include "rd2484r_core/validator.hpp"
#include "test_helpers.hpp"

namespace
{

using namespace rd2484r;
using namespace rd2484r_test;

RadarPoint make_point(
  double range_m = 10.0, double elevation_rad = 0.1, double azimuth_rad = 0.5)
{
  RadarPoint p;
  p.range_m = range_m;
  p.elevation_rad = elevation_rad;
  p.azimuth_rad = normalize_azimuth_rad(azimuth_rad);
  const Cartesian xyz = spherical_to_flu(range_m, elevation_rad, p.azimuth_rad);
  p.x_m = xyz.x;
  p.y_m = xyz.y;
  p.z_m = xyz.z;
  p.has_cartesian = true;
  p.confidence = 0.75;
  p.has_confidence = true;
  p.intensity = 123.0;
  p.has_intensity = true;
  p.secondary_metric = 45.0;
  p.has_secondary_metric = true;
  p.label = Label::Ground;
  p.label_known = true;
  p.source_time_us = 1000;
  p.has_source_time = true;
  return p;
}

RadarFrame make_frame(std::vector<RadarPoint> points)
{
  RadarFrame frame;
  frame.source_kind = SourceKind::RecordedReal;
  frame.source_seq = 1;
  frame.timestamp_a_us = 1000;
  frame.timestamp_b_us = 2000;
  frame.has_header_timestamps = true;
  frame.points = std::move(points);
  return frame;
}

void expect_error_containing(const ValidationReport & report, const std::string & needle)
{
  EXPECT_FALSE(report.ok);
  EXPECT_FALSE(report.errors.empty());
  bool found = false;
  for (const auto & error : report.errors) {
    if (error.find(needle) != std::string::npos) {
      found = true;
      break;
    }
  }
  EXPECT_TRUE(found) << "no error containing \"" << needle << "\"";
}

ValidationConfig custom_config()
{
  ValidationConfig cfg;
  cfg.max_range_m = 10.0;
  cfg.min_range_m = 0.5;
  cfg.min_elevation_rad = -0.5;
  cfg.max_elevation_rad = 0.5;
  cfg.max_points_per_frame = 3;
  return cfg;
}

constexpr double kInf = std::numeric_limits<double>::infinity();

TEST(ValidatorTest, DefaultConfigValuesAndCustomConfigAccessor)
{
  RadarFrameValidator default_validator;
  const ValidationConfig & cfg = default_validator.config();
  EXPECT_DOUBLE_EQ(cfg.max_range_m, 65.535);
  EXPECT_DOUBLE_EQ(cfg.min_range_m, 0.0);
  EXPECT_DOUBLE_EQ(cfg.min_elevation_rad, -kPi / 2.0);
  EXPECT_DOUBLE_EQ(cfg.max_elevation_rad, kPi / 2.0);
  EXPECT_EQ(cfg.max_points_per_frame, 8192U);

  const ValidationConfig custom = custom_config();
  RadarFrameValidator custom_validator(custom);
  EXPECT_DOUBLE_EQ(custom_validator.config().max_range_m, 10.0);
  EXPECT_DOUBLE_EQ(custom_validator.config().min_range_m, 0.5);
  EXPECT_DOUBLE_EQ(custom_validator.config().min_elevation_rad, -0.5);
  EXPECT_DOUBLE_EQ(custom_validator.config().max_elevation_rad, 0.5);
  EXPECT_EQ(custom_validator.config().max_points_per_frame, 3U);
}

TEST(ValidatorTest, ValidFramesPassWithoutErrorsOrWarnings)
{
  const RadarFrameValidator validator;

  const auto single = validator.validate(make_frame({make_point()}));
  EXPECT_TRUE(single.ok);
  EXPECT_TRUE(single.errors.empty());
  EXPECT_TRUE(single.warnings.empty());

  // A mix of all supported labels and geometric cases passes.
  std::vector<RadarPoint> points;
  points.push_back(make_point(10.0, 0.1, 0.5));
  RadarPoint ground = make_point(5.0, -0.3, -2.0);
  ground.label = Label::Ground;
  points.push_back(ground);
  RadarPoint wire = make_point(7.0, 0.4, 3.0);
  wire.label = Label::Wire;
  points.push_back(wire);
  RadarPoint obstacle = make_point(12.0, 0.0, -kPi / 2.0);
  obstacle.label = Label::Obstacle;
  points.push_back(obstacle);
  RadarPoint unclassified = make_point(3.0, -0.2, kPi / 2.0);
  unclassified.label = Label::Unclassified;
  unclassified.label_known = false;
  points.push_back(unclassified);
  const auto mixed = validator.validate(make_frame(points));
  EXPECT_TRUE(mixed.ok);
  EXPECT_TRUE(mixed.errors.empty());
  EXPECT_TRUE(mixed.warnings.empty());
}

TEST(ValidatorTest, ValidOptionalFieldsAndBoundaryValuesPass)
{
  const RadarFrameValidator validator;

  // Confidence absent and NaN is the real-data / unknown convention.
  RadarPoint unknown = make_point();
  unknown.has_confidence = false;
  unknown.confidence = kNaN;
  EXPECT_TRUE(validator.validate(make_frame({unknown})).ok);

  // All optional metrics absent with NaN placeholders.
  RadarPoint bare = make_point();
  bare.has_cartesian = false;
  bare.x_m = bare.y_m = bare.z_m = kNaN;
  bare.has_confidence = false;
  bare.confidence = kNaN;
  bare.has_intensity = false;
  bare.intensity = kNaN;
  bare.has_secondary_metric = false;
  bare.secondary_metric = kNaN;
  bare.has_source_time = false;
  bare.source_time_us = 0;
  bare.label_known = false;
  const auto bare_report = validator.validate(make_frame({bare}));
  EXPECT_TRUE(bare_report.ok);
  EXPECT_TRUE(bare_report.errors.empty());

  // Confidence endpoints are inclusive.
  for (const double confidence : {0.0, 0.5, 1.0}) {
    RadarPoint p = make_point();
    p.has_confidence = true;
    p.confidence = confidence;
    EXPECT_TRUE(validator.validate(make_frame({p})).ok) << "confidence " << confidence;
  }
  // Range boundaries: min is exclusive (0.0), max is inclusive (65.535).
  for (const double range : {1e-9, 0.001, 1.5, 62.691, 65.535}) {
    RadarPoint p = make_point(range, 0.1, 0.5);
    const auto report = validator.validate(make_frame({p}));
    EXPECT_TRUE(report.ok) << "range " << range;
    EXPECT_TRUE(report.errors.empty());
  }
  // Elevation endpoints of the default [-pi/2, pi/2] range pass.
  for (const double el : {-kPi / 2.0, -0.5, 0.0, 0.5, kPi / 2.0}) {
    RadarPoint p = make_point(10.0, el, 0.5);
    const auto report = validator.validate(make_frame({p}));
    EXPECT_TRUE(report.ok) << "elevation " << el;
    EXPECT_TRUE(report.errors.empty());
  }
  // Azimuth bounds of [-pi, pi) pass, including -pi from normalization.
  for (const double az : {-kPi, -kPi / 2.0, -0.001, 0.0, 0.001, kPi / 2.0, kPi - 1e-9}) {
    RadarPoint p = make_point(10.0, 0.1, az);
    const auto report = validator.validate(make_frame({p}));
    EXPECT_TRUE(report.ok) << "azimuth " << az;
    EXPECT_TRUE(report.errors.empty());
  }
}

TEST(ValidatorTest, AllRealFixtureFramesPassDefaultValidation)
{
  const RadarFrameValidator validator;
  const auto & datagrams = real_fixture().datagrams;
  ASSERT_EQ(datagrams.size(), 60U);

  std::size_t total_points = 0;
  for (std::size_t i = 0; i < datagrams.size(); ++i) {
    const auto decoded = decode_radar_udp_datagram(datagrams[i]);
    ASSERT_EQ(decoded.kind, DatagramKind::Accepted) << "frame " << i;
    const auto report = validator.validate(decoded.frame);
    EXPECT_TRUE(report.ok) << "frame " << i << (report.errors.empty() ? "" : report.errors.front());
    EXPECT_TRUE(report.errors.empty()) << "frame " << i;
    EXPECT_TRUE(report.warnings.empty()) << "frame " << i;
    total_points += decoded.frame.points.size();
  }
  EXPECT_EQ(total_points, 15418U);
}

TEST(ValidatorTest, RejectsInvalidRangeAndNonFiniteRange)
{
  const RadarFrameValidator validator;

  for (const double range : {0.0, -1e-9, -0.001, -1.0, 65.5351, 65.536, 100.0}) {
    SCOPED_TRACE("range " + std::to_string(range));
    const auto report = validator.validate(make_frame({make_point(range, 0.1, 0.5)}));
    expect_error_containing(report, "range");
    expect_error_containing(report, "outside");
  }
  // Non-finite ranges are reported as such and skip the remaining checks.
  for (const double range : {kNaN, kInf, -kInf}) {
    RadarPoint p = make_point();
    p.range_m = range;
    p.azimuth_rad = 4.0;  // also invalid; range-not-finite short-circuits the point
    const auto report = validator.validate(make_frame({p}));
    expect_error_containing(report, "range is not finite");
    EXPECT_EQ(report.errors.size(), 1U);
  }

  // Custom bounds: 0.5 is the exclusive minimum and 10.0 the inclusive maximum.
  const RadarFrameValidator custom(custom_config());
  EXPECT_TRUE(custom.validate(make_frame({make_point(0.5001, 0.1, 0.5)})).ok);
  EXPECT_TRUE(custom.validate(make_frame({make_point(10.0, 0.1, 0.5)})).ok);
  expect_error_containing(custom.validate(make_frame({make_point(0.5, 0.1, 0.5)})), "range");
  expect_error_containing(custom.validate(make_frame({make_point(0.4999, 0.1, 0.5)})), "range");
  expect_error_containing(custom.validate(make_frame({make_point(10.0001, 0.1, 0.5)})), "range");
}

TEST(ValidatorTest, RejectsAzimuthOutOfRangeAndNonFinite)
{
  const RadarFrameValidator validator;
  for (const double az : {4.0, -4.0, kPi + 1e-3, -kPi - 1e-3, 10.0, -10.0}) {
    SCOPED_TRACE("azimuth " + std::to_string(az));
    RadarPoint p = make_point(10.0, 0.1, 0.5);
    p.azimuth_rad = az;
    p.has_cartesian = false;  // isolate the azimuth check
    const auto report = validator.validate(make_frame({p}));
    expect_error_containing(report, "azimuth");
  }
  for (const double az : {kNaN, kInf, -kInf}) {
    RadarPoint p = make_point();
    p.azimuth_rad = az;
    p.has_cartesian = false;
    const auto report = validator.validate(make_frame({p}));
    expect_error_containing(report, "azimuth is not finite in [-pi, pi)");
    EXPECT_EQ(report.errors.size(), 1U);
  }
}

TEST(ValidatorTest, RejectsElevationOutsideConfiguredRangeAndNonFinite)
{
  const RadarFrameValidator validator;
  for (const double el : {2.0, -2.0, kPi / 2.0 + 0.01, -kPi / 2.0 - 0.01, 10.0, -10.0}) {
    SCOPED_TRACE("elevation " + std::to_string(el));
    RadarPoint p = make_point(10.0, 0.1, 0.5);
    p.elevation_rad = el;
    p.has_cartesian = false;
    const auto report = validator.validate(make_frame({p}));
    expect_error_containing(report, "elevation");
  }
  for (const double el : {kNaN, kInf, -kInf}) {
    RadarPoint p = make_point();
    p.elevation_rad = el;
    p.has_cartesian = false;
    const auto report = validator.validate(make_frame({p}));
    expect_error_containing(report, "elevation");
    EXPECT_EQ(report.errors.size(), 1U);
  }

  // Custom elevation range [-0.5, 0.5] from the config.
  const RadarFrameValidator custom(custom_config());
  EXPECT_TRUE(custom.validate(make_frame({make_point(1.0, 0.5, 0.5)})).ok);
  EXPECT_TRUE(custom.validate(make_frame({make_point(1.0, -0.5, 0.5)})).ok);
  EXPECT_TRUE(custom.validate(make_frame({make_point(1.0, 0.0, 0.5)})).ok);
  expect_error_containing(custom.validate(make_frame({make_point(1.0, 0.5001, 0.5)})), "elevation");
  expect_error_containing(custom.validate(make_frame({make_point(1.0, -0.5001, 0.5)})), "elevation");
}

TEST(ValidatorTest, RejectsInconsistentOrNonFiniteCartesianCoordinates)
{
  const RadarFrameValidator validator;

  // Each single-axis perturbation beyond tolerance must be caught.
  for (int axis = 0; axis < 3; ++axis) {
    RadarPoint p = make_point(10.0, 0.3, 0.7);
    if (axis == 0) {
      p.x_m += 0.5;
    } else if (axis == 1) {
      p.y_m -= 0.5;
    } else {
      p.z_m += 0.5;
    }
    SCOPED_TRACE("axis " + std::to_string(axis));
    const auto report = validator.validate(make_frame({p}));
    expect_error_containing(report, "Cartesian xyz inconsistent");
    EXPECT_FALSE(report.ok);
  }
  // Swapping sin/cos for azimuth would produce this wrong x, which must fail.
  {
    RadarPoint p = make_point(10.0, 0.3, 0.7);
    const double wrong_x = p.range_m * std::cos(p.elevation_rad) * std::sin(p.azimuth_rad);
    const double wrong_y = p.range_m * std::cos(p.elevation_rad) * std::cos(p.azimuth_rad);
    p.x_m = wrong_x;
    p.y_m = wrong_y;
    p.z_m = p.range_m * std::sin(p.elevation_rad);
    expect_error_containing(validator.validate(make_frame({p})), "Cartesian xyz inconsistent");
  }
  // Tolerance is 2e-4 * max(1, range): at range 10 it is 0.002 m.
  {
    RadarPoint within = make_point(10.0, 0.3, 0.7);
    within.x_m += 0.001;
    EXPECT_TRUE(validator.validate(make_frame({within})).ok);
    RadarPoint outside = make_point(10.0, 0.3, 0.7);
    outside.x_m += 0.01;
    expect_error_containing(validator.validate(make_frame({outside})), "Cartesian");
  }
  // Non-finite Cartesian coordinates with has_cartesian=true are rejected.
  for (const double bad : {kNaN, kInf, -kInf}) {
    RadarPoint px = make_point();
    px.x_m = bad;
    expect_error_containing(validator.validate(make_frame({px})), "Cartesian coordinate is not finite");
    RadarPoint py = make_point();
    py.y_m = bad;
    expect_error_containing(validator.validate(make_frame({py})), "Cartesian coordinate is not finite");
    RadarPoint pz = make_point();
    pz.z_m = bad;
    expect_error_containing(validator.validate(make_frame({pz})), "Cartesian coordinate is not finite");
  }
  // With has_cartesian=false the stored xyz values are not consulted at all.
  {
    RadarPoint p = make_point();
    p.has_cartesian = false;
    p.x_m = kNaN;
    p.y_m = 1e9;
    p.z_m = -1e9;
    const auto report = validator.validate(make_frame({p}));
    EXPECT_TRUE(report.ok);
    EXPECT_TRUE(report.errors.empty());
  }
}

TEST(ValidatorTest, ConfidencePresenceAndRangeRules)
{
  const RadarFrameValidator validator;

  // Absent confidence must be non-finite; a finite value contradicts the flag.
  for (const double value : {0.0, 0.5, 1.0, -1.0, 2.0}) {
    RadarPoint p = make_point();
    p.has_confidence = false;
    p.confidence = value;
    SCOPED_TRACE("absent confidence value " + std::to_string(value));
    const auto report = validator.validate(make_frame({p}));
    expect_error_containing(report, "has_confidence=false but confidence is finite");
    EXPECT_EQ(report.errors.size(), 1U);
  }

  // Present confidence must be finite and inside [0, 1].
  for (const double value : {kNaN, kInf, -kInf, -0.001, -1.0, 1.001, 2.0}) {
    RadarPoint p = make_point();
    p.has_confidence = true;
    p.confidence = value;
    SCOPED_TRACE("present invalid confidence " + std::to_string(value));
    const auto report = validator.validate(make_frame({p}));
    expect_error_containing(report, "confidence present but outside [0, 1]");
    EXPECT_EQ(report.errors.size(), 1U);
  }
  for (const double value : {0.0, 0.25, 0.5, 1.0}) {
    RadarPoint p = make_point();
    p.has_confidence = true;
    p.confidence = value;
    const auto report = validator.validate(make_frame({p}));
    EXPECT_TRUE(report.ok) << "confidence " << value;
    EXPECT_TRUE(report.errors.empty());
  }
}

TEST(ValidatorTest, IntensitySecondaryMetricAndLabelRules)
{
  const RadarFrameValidator validator;

  for (const double bad : {kNaN, kInf, -kInf}) {
    RadarPoint pi = make_point();
    pi.has_intensity = true;
    pi.intensity = bad;
    expect_error_containing(validator.validate(make_frame({pi})), "has_intensity=true but intensity is not finite");

    RadarPoint pi_absent = make_point();
    pi_absent.has_intensity = false;
    pi_absent.intensity = bad;
    EXPECT_TRUE(validator.validate(make_frame({pi_absent})).ok);

    RadarPoint ps = make_point();
    ps.has_secondary_metric = true;
    ps.secondary_metric = bad;
    expect_error_containing(
      validator.validate(make_frame({ps})), "has_secondary_metric=true but value is not finite");

    RadarPoint ps_absent = make_point();
    ps_absent.has_secondary_metric = false;
    ps_absent.secondary_metric = bad;
    EXPECT_TRUE(validator.validate(make_frame({ps_absent})).ok);
  }

  // Enum bounds: Ground/Wire/Obstacle/Unclassified are valid; others are not.
  for (const std::uint8_t raw : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{3}}) {
    RadarPoint p = make_point();
    p.label = static_cast<Label>(raw);
    EXPECT_TRUE(validator.validate(make_frame({p})).ok) << "label " << static_cast<int>(raw);
  }
  for (const std::uint8_t raw : {std::uint8_t{4}, std::uint8_t{5}, std::uint8_t{255}}) {
    RadarPoint p = make_point();
    p.label = static_cast<Label>(raw);
    expect_error_containing(validator.validate(make_frame({p})), "label value is outside the supported enum");
  }
}

TEST(ValidatorTest, TooManyPointsUsesConfiguredLimitAndEmptyFrameWarns)
{
  const RadarFrameValidator validator;

  std::vector<RadarPoint> at_limit(8192U, make_point());
  const auto ok_report = validator.validate(make_frame(at_limit));
  EXPECT_TRUE(ok_report.ok);
  EXPECT_TRUE(ok_report.errors.empty());
  EXPECT_TRUE(ok_report.warnings.empty());

  std::vector<RadarPoint> over_limit(8193U, make_point());
  const auto over_report = validator.validate(make_frame(over_limit));
  EXPECT_FALSE(over_report.ok);
  ASSERT_EQ(over_report.errors.size(), 1U);
  EXPECT_NE(over_report.errors[0].find("8193"), std::string::npos);
  EXPECT_NE(over_report.errors[0].find("limit is 8192"), std::string::npos);
  EXPECT_TRUE(over_report.warnings.empty());

  // Custom limit of 3 points.
  const RadarFrameValidator custom(custom_config());
  EXPECT_TRUE(custom.validate(make_frame({make_point(), make_point(), make_point()})).ok);
  const auto custom_over = custom.validate(
    make_frame({make_point(), make_point(), make_point(), make_point()}));
  EXPECT_FALSE(custom_over.ok);
  ASSERT_EQ(custom_over.errors.size(), 1U);
  EXPECT_NE(custom_over.errors[0].find("limit is 3"), std::string::npos);

  // An empty frame is valid but carries a warning, including with a zero limit.
  for (const std::size_t limit : {std::size_t{8192}, std::size_t{3}, std::size_t{0}}) {
    ValidationConfig cfg = custom_config();
    cfg.max_points_per_frame = limit;
    const RadarFrameValidator empty_validator(cfg);
    const auto empty_report = empty_validator.validate(make_frame({}));
    EXPECT_TRUE(empty_report.ok) << "limit " << limit;
    EXPECT_TRUE(empty_report.errors.empty());
    ASSERT_EQ(empty_report.warnings.size(), 1U);
    EXPECT_NE(empty_report.warnings[0].find("zero detections"), std::string::npos);
  }
}

TEST(ValidatorTest, ManyInvalidPointsAreCappedAndAggregated)
{
  const RadarFrameValidator validator;

  // 30 invalid points produce 16 detailed errors plus one omission marker.
  std::vector<RadarPoint> points(30U, make_point());
  for (std::size_t i = 0; i < points.size(); ++i) {
    points[i].range_m = -static_cast<double>(i + 1U);
    points[i].has_cartesian = false;  // exactly one error per point
  }
  const auto report = validator.validate(make_frame(points));
  EXPECT_FALSE(report.ok);
  ASSERT_EQ(report.errors.size(), 17U);
  for (std::size_t i = 0; i < 16U; ++i) {
    const std::string prefix = "point " + std::to_string(i) + ": ";
    EXPECT_EQ(report.errors[i].rfind(prefix, 0), 0U) << "error " << i << ": " << report.errors[i];
  }
  EXPECT_NE(report.errors.back().find("further validation errors omitted"), std::string::npos);

  // A single point can accumulate several independent errors.
  RadarPoint bad = make_point(100.0, 2.0, 0.5);
  bad.azimuth_rad = 4.0;
  bad.x_m = 0.0;
  bad.y_m = 0.0;
  bad.z_m = 0.0;
  bad.has_cartesian = true;
  bad.has_confidence = true;
  bad.confidence = kNaN;
  bad.has_intensity = true;
  bad.intensity = kNaN;
  bad.has_secondary_metric = true;
  bad.secondary_metric = kNaN;
  bad.label = static_cast<Label>(9);
  const auto multi = validator.validate(make_frame({bad}));
  EXPECT_FALSE(multi.ok);
  EXPECT_EQ(multi.errors.size(), 8U);
  const char * needles[] = {
    "range", "azimuth", "elevation", "Cartesian xyz inconsistent",
    "confidence present but outside [0, 1]", "intensity is not finite",
    "secondary_metric", "label value is outside the supported enum"};
  for (const char * needle : needles) {
    bool found = false;
    for (const auto & error : multi.errors) {
      if (error.find(needle) != std::string::npos) {
        found = true;
        break;
      }
    }
    EXPECT_TRUE(found) << "missing error containing " << needle;
  }
}

TEST(ValidatorTest, SequenceTrackerFirstContiguousAndGaps)
{
  SequenceTracker tracker;
  SequenceUpdate u = tracker.update(100);
  EXPECT_TRUE(u.first);
  EXPECT_EQ(u.missing, 0U);
  EXPECT_FALSE(u.duplicate);
  EXPECT_FALSE(u.discontinuity);

  for (const std::uint16_t seq : {std::uint16_t{101}, std::uint16_t{102}}) {
    u = tracker.update(seq);
    EXPECT_FALSE(u.first);
    EXPECT_EQ(u.missing, 0U);
    EXPECT_FALSE(u.duplicate);
    EXPECT_FALSE(u.discontinuity);
  }
  // 103 and 104 are missing between 102 and 105.
  u = tracker.update(105);
  EXPECT_EQ(u.missing, 2U);
  EXPECT_FALSE(u.duplicate);
  EXPECT_FALSE(u.discontinuity);
  EXPECT_FALSE(u.first);

  u = tracker.update(106);
  EXPECT_EQ(u.missing, 0U);
  EXPECT_FALSE(u.discontinuity);

  // A three-frame gap after 106: 107, 108, 109 are missing.
  u = tracker.update(110);
  EXPECT_EQ(u.missing, 3U);
  EXPECT_FALSE(u.discontinuity);
}

TEST(ValidatorTest, SequenceTrackerWrapAroundAndGapLimit)
{
  // 65534 -> 1 crosses the 16-bit wrap: delta 3, two frames missing (65535, 0).
  {
    SequenceTracker tracker;
    EXPECT_TRUE(tracker.update(65534).first);
    const SequenceUpdate u = tracker.update(1);
    EXPECT_EQ(u.missing, 2U);
    EXPECT_FALSE(u.duplicate);
    EXPECT_FALSE(u.discontinuity);
    EXPECT_FALSE(u.first);
    const SequenceUpdate next = tracker.update(3);
    EXPECT_EQ(next.missing, 1U);
    EXPECT_FALSE(next.discontinuity);
  }
  // Adjacent wrap 65535 -> 0 has no missing frames.
  {
    SequenceTracker tracker;
    EXPECT_TRUE(tracker.update(65535).first);
    const SequenceUpdate u = tracker.update(0);
    EXPECT_EQ(u.missing, 0U);
    EXPECT_FALSE(u.duplicate);
    EXPECT_FALSE(u.discontinuity);
    EXPECT_EQ(tracker.update(1).missing, 0U);
  }
  // Exactly 1000 missing frames is reported as a gap, not a discontinuity.
  {
    SequenceTracker tracker;
    tracker.update(10);
    const SequenceUpdate u = tracker.update(1011);  // delta 1001 -> 1000 missing
    EXPECT_EQ(u.missing, 1000U);
    EXPECT_FALSE(u.discontinuity);
    EXPECT_FALSE(u.duplicate);
  }
  // 1001 missing frames exceeds kMaxReasonableGap and is a discontinuity.
  {
    EXPECT_EQ(SequenceTracker::kMaxReasonableGap, 1000U);
    SequenceTracker tracker;
    tracker.update(10);
    const SequenceUpdate u = tracker.update(1012);  // delta 1002 -> 1001 missing
    EXPECT_EQ(u.missing, 0U);
    EXPECT_TRUE(u.discontinuity);
    EXPECT_FALSE(u.duplicate);
  }
  // The same boundary applies across the wrap: 65500 -> 1 gives 36 missing.
  {
    SequenceTracker tracker;
    tracker.update(65500);
    const SequenceUpdate u = tracker.update(1);  // delta 37
    EXPECT_EQ(u.missing, 36U);
    EXPECT_FALSE(u.discontinuity);
  }
  // Moving backwards by one looks like a 65535-frame jump -> discontinuity.
  {
    SequenceTracker tracker;
    tracker.update(0);
    const SequenceUpdate u = tracker.update(65535);
    EXPECT_EQ(u.missing, 0U);
    EXPECT_TRUE(u.discontinuity);
    EXPECT_FALSE(u.duplicate);
    // The tracker resynchronises to the new sequence.
    const SequenceUpdate next = tracker.update(0);
    EXPECT_EQ(next.missing, 0U);
    EXPECT_FALSE(next.discontinuity);
  }
}

TEST(ValidatorTest, SequenceTrackerDuplicateAndDiscontinuityResync)
{
  SequenceTracker tracker;
  EXPECT_TRUE(tracker.update(500).first);
  SequenceUpdate dup = tracker.update(500);
  EXPECT_TRUE(dup.duplicate);
  EXPECT_EQ(dup.missing, 0U);
  EXPECT_FALSE(dup.discontinuity);
  EXPECT_FALSE(dup.first);
  // A duplicate does not move the reference point.
  dup = tracker.update(500);
  EXPECT_TRUE(dup.duplicate);
  const SequenceUpdate next = tracker.update(505);
  EXPECT_EQ(next.missing, 4U);
  EXPECT_FALSE(next.duplicate);
  EXPECT_FALSE(next.discontinuity);

  SequenceTracker jump;
  EXPECT_TRUE(jump.update(0).first);
  SequenceUpdate u = jump.update(1002);  // 1001 missing
  EXPECT_TRUE(u.discontinuity);
  EXPECT_EQ(u.missing, 0U);
  EXPECT_FALSE(u.duplicate);
  // After resync, the next contiguous frame is clean.
  u = jump.update(1003);
  EXPECT_EQ(u.missing, 0U);
  EXPECT_FALSE(u.discontinuity);
  EXPECT_FALSE(u.duplicate);
  // A large jump in the other direction is also a discontinuity.
  u = jump.update(40000);
  EXPECT_TRUE(u.discontinuity);
  EXPECT_EQ(u.missing, 0U);

  SequenceTracker big;
  big.update(0);
  const SequenceUpdate big_jump = big.update(50000);
  EXPECT_TRUE(big_jump.discontinuity);
  EXPECT_EQ(big_jump.missing, 0U);
  // Independent tracker instances do not share state.
  SequenceTracker other;
  EXPECT_TRUE(other.update(1).first);
}

TEST(ValidatorTest, TimestampTrackerFirstAndNormalIntervals)
{
  SourceTimestampTracker tracker;
  TimestampUpdate u = tracker.update(100000);
  EXPECT_TRUE(u.first);
  EXPECT_FALSE(u.wrapped);
  EXPECT_FALSE(u.suspicious);
  EXPECT_DOUBLE_EQ(u.delta_s, 0.0);
  EXPECT_TRUE(u.warning.empty());

  u = tracker.update(200000);
  EXPECT_FALSE(u.first);
  EXPECT_FALSE(u.wrapped);
  EXPECT_FALSE(u.suspicious);
  EXPECT_NEAR(u.delta_s, 0.1, 1e-12);
  EXPECT_TRUE(u.warning.empty());

  u = tracker.update(250000);
  EXPECT_FALSE(u.first);
  EXPECT_FALSE(u.wrapped);
  EXPECT_FALSE(u.suspicious);
  EXPECT_NEAR(u.delta_s, 0.05, 1e-12);
  EXPECT_TRUE(u.warning.empty());

  // Exactly the maximum forward gap (5.0 s) is not yet suspicious.
  SourceTimestampTracker edge;
  EXPECT_TRUE(edge.update(0).first);
  const TimestampUpdate five = edge.update(5000000);
  EXPECT_FALSE(five.suspicious);
  EXPECT_FALSE(five.wrapped);
  EXPECT_DOUBLE_EQ(five.delta_s, 5.0);
  EXPECT_TRUE(five.warning.empty());
}

TEST(ValidatorTest, TimestampTrackerHandles32BitWrap)
{
  SourceTimestampTracker tracker;
  EXPECT_TRUE(tracker.update(0xFFFFFF00U).first);
  TimestampUpdate u = tracker.update(0x00000100U);
  EXPECT_FALSE(u.first);
  EXPECT_TRUE(u.wrapped);
  EXPECT_FALSE(u.suspicious);
  EXPECT_NEAR(u.delta_s, 0.000512, 1e-12);
  EXPECT_DOUBLE_EQ(u.delta_s, 0.000512);
  EXPECT_TRUE(u.warning.empty());

  // The next ordinary update after a wrap is not flagged.
  u = tracker.update(0x00000101U);
  EXPECT_FALSE(u.first);
  EXPECT_FALSE(u.wrapped);
  EXPECT_FALSE(u.suspicious);
  EXPECT_NEAR(u.delta_s, 1e-6, 1e-15);
  EXPECT_TRUE(u.warning.empty());

  // Largest value to zero: one microsecond across the wrap.
  SourceTimestampTracker max_to_zero;
  EXPECT_TRUE(max_to_zero.update(0xFFFFFFFFU).first);
  const TimestampUpdate wrap = max_to_zero.update(0U);
  EXPECT_TRUE(wrap.wrapped);
  EXPECT_FALSE(wrap.suspicious);
  EXPECT_NEAR(wrap.delta_s, 1e-6, 1e-15);
  EXPECT_TRUE(wrap.warning.empty());

  // A wider wrap interval: 0xFFFFFF00 -> 0x200 is 0x300 = 768 us.
  SourceTimestampTracker wider;
  EXPECT_TRUE(wider.update(0xFFFFFF00U).first);
  const TimestampUpdate wider_update = wider.update(0x00000200U);
  EXPECT_TRUE(wider_update.wrapped);
  EXPECT_FALSE(wider_update.suspicious);
  EXPECT_NEAR(wider_update.delta_s, 0.000768, 1e-12);
  EXPECT_TRUE(wider_update.warning.empty());
}

TEST(ValidatorTest, TimestampTrackerFlagsEqualOutOfOrderAndLargeJump)
{
  // Equal timestamps: stalled, suspicious, not wrapped.
  {
    SourceTimestampTracker tracker;
    EXPECT_TRUE(tracker.update(1000000).first);
    const TimestampUpdate u = tracker.update(1000000);
    EXPECT_FALSE(u.first);
    EXPECT_TRUE(u.suspicious);
    EXPECT_FALSE(u.wrapped);
    EXPECT_DOUBLE_EQ(u.delta_s, 0.0);
    EXPECT_FALSE(u.warning.empty());
    EXPECT_NE(u.warning.find("stalled or went backwards"), std::string::npos);
  }
  // Out-of-order timestamps: negative delta, suspicious, not wrapped.
  {
    SourceTimestampTracker tracker;
    EXPECT_TRUE(tracker.update(200000).first);
    const TimestampUpdate u = tracker.update(199000);
    EXPECT_TRUE(u.suspicious);
    EXPECT_FALSE(u.wrapped);
    EXPECT_NEAR(u.delta_s, -0.001, 1e-12);
    EXPECT_FALSE(u.warning.empty());
    EXPECT_NE(u.warning.find("backwards"), std::string::npos);
  }
  {
    SourceTimestampTracker tracker;
    EXPECT_TRUE(tracker.update(1000).first);
    const TimestampUpdate u = tracker.update(500);
    EXPECT_TRUE(u.suspicious);
    EXPECT_FALSE(u.wrapped);
    EXPECT_NEAR(u.delta_s, -0.0005, 1e-12);
    EXPECT_FALSE(u.warning.empty());
  }
  // Large forward jump (> 5.0 s default): suspicious but not wrapped.
  {
    SourceTimestampTracker tracker;
    EXPECT_TRUE(tracker.update(0).first);
    const TimestampUpdate u = tracker.update(5000001);
    EXPECT_TRUE(u.suspicious);
    EXPECT_FALSE(u.wrapped);
    EXPECT_NEAR(u.delta_s, 5.000001, 1e-12);
    EXPECT_FALSE(u.warning.empty());
    EXPECT_NE(u.warning.find("exceeds"), std::string::npos);
    // After a suspicious jump the reference still advances; the next small
    // delta is evaluated against the new timestamp.
    const TimestampUpdate next = tracker.update(5100001);
    EXPECT_FALSE(next.suspicious);
    EXPECT_NEAR(next.delta_s, 0.1, 1e-12);
    EXPECT_TRUE(next.warning.empty());
  }
  // Forward movement larger than half the 32-bit range is interpreted as a
  // backwards step across the wrap boundary: wrapped and suspicious.
  {
    SourceTimestampTracker tracker;
    EXPECT_TRUE(tracker.update(0).first);
    const TimestampUpdate u = tracker.update(0xFFFFFF00U);
    EXPECT_TRUE(u.wrapped);
    EXPECT_TRUE(u.suspicious);
    EXPECT_NEAR(u.delta_s, -0.000256, 1e-12);
    EXPECT_FALSE(u.warning.empty());
  }
  // A backwards step across the wrap boundary (0x100 -> 0xFFFFFF00) is wrapped
  // and suspicious: the wrapped delta is negative.
  {
    SourceTimestampTracker tracker;
    EXPECT_TRUE(tracker.update(0x00000100U).first);
    const TimestampUpdate u = tracker.update(0xFFFFFF00U);
    EXPECT_TRUE(u.wrapped);
    EXPECT_TRUE(u.suspicious);
    EXPECT_NEAR(u.delta_s, -0.000512, 1e-12);
    EXPECT_FALSE(u.warning.empty());
  }
  // Custom maximum forward gap (0.5 s): 0.4 s passes, 0.5 s exactly passes,
  // 0.6 s is suspicious.
  {
    SourceTimestampTracker tracker(0.5);
    EXPECT_TRUE(tracker.update(0).first);
    TimestampUpdate u = tracker.update(400000);
    EXPECT_FALSE(u.suspicious);
    EXPECT_NEAR(u.delta_s, 0.4, 1e-12);
    EXPECT_TRUE(u.warning.empty());
    u = tracker.update(900000);
    EXPECT_FALSE(u.suspicious);
    EXPECT_NEAR(u.delta_s, 0.5, 1e-12);
    EXPECT_TRUE(u.warning.empty());
    u = tracker.update(1500000);
    EXPECT_TRUE(u.suspicious);
    EXPECT_FALSE(u.wrapped);
    EXPECT_NEAR(u.delta_s, 0.6, 1e-12);
    EXPECT_FALSE(u.warning.empty());
    EXPECT_NE(u.warning.find("exceeds"), std::string::npos);
  }
}

}  // namespace
