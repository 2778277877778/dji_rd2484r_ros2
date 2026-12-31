# A single radar scan. header.stamp is the ROS receipt/publication time; the
# source frame sequence is preserved in source_seq. See docs/protocol.md.

std_msgs/Header header

uint8 source_kind
bool simulated
uint32 source_seq
RadarDetection[] detections

# source_kind values
uint8 SOURCE_UNKNOWN = 0
uint8 SOURCE_SIMULATION = 1
uint8 SOURCE_RECORDED_REAL = 2
uint8 SOURCE_LIVE_READ_ONLY = 3
