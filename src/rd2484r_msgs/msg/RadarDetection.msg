# One detection from the RD2484R research pipeline.
#
# Geometry convention (rd2484r_link, REP-103-like FLU):
#   +x forward, +y left, +z up
#   azimuth   [rad] counter-clockwise from +x toward +y, normalised to [-pi, pi)
#   elevation [rad] from the horizontal plane, positive above it, [-pi/2, pi/2]
#   range     [m]   slant range
#
# Unavailable values MUST NOT be invented. Unavailable floats are NaN and the
# matching has_* flag is false. Consumers must check the has_* flags and
# label_known rather than interpreting default values as measurements.

std_msgs/Header header

# Geometry
float32 range
float32 azimuth
float32 elevation
float32 x
float32 y
float32 z
bool has_cartesian

# Detection quality / semantics
float32 confidence
bool has_confidence
float32 intensity
bool has_intensity
float32 secondary_metric
bool has_secondary_metric
uint8 label
bool label_known

# Provenance / raw identifiers
uint8 subtype
uint16 source_id
uint32 source_time_us
bool has_source_time
bool simulated

# label values
uint8 LABEL_UNCLASSIFIED = 0
uint8 LABEL_GROUND = 1
uint8 LABEL_WIRE = 2
uint8 LABEL_OBSTACLE = 3
