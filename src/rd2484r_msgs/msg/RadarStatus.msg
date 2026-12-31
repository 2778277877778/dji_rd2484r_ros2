# Driver / link health. Re-published periodically and on every accepted frame.

std_msgs/Header header

bool connected
bool data_valid
uint32 packet_count
uint32 dropped_packets
string status_message

uint8 source_kind
bool simulated
uint32 rejected_packets
uint32 ignored_packets
uint32 source_frame_seq
uint32 last_frame_points
uint32 observed_azimuth_bins
uint32 azimuth_bin_count
bool has_rate
float32 measured_rate_hz
uint32 data_age_ms
string last_error

# source_kind values
uint8 SOURCE_UNKNOWN = 0
uint8 SOURCE_SIMULATION = 1
uint8 SOURCE_RECORDED_REAL = 2
uint8 SOURCE_LIVE_READ_ONLY = 3
