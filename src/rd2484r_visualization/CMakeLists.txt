cmake_minimum_required(VERSION 3.20)
project(rd2484r_visualization LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(CMAKE_COMPILER_IS_GNUCXX OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

find_package(ament_cmake REQUIRED)
find_package(rclcpp REQUIRED)
find_package(rd2484r_msgs REQUIRED)
find_package(rd2484r_core REQUIRED)
find_package(std_msgs REQUIRED)
find_package(visualization_msgs REQUIRED)
find_package(sensor_msgs REQUIRED)
find_package(geometry_msgs REQUIRED)
find_package(tf2 REQUIRED)
find_package(tf2_ros REQUIRED)
find_package(builtin_interfaces REQUIRED)

# ---------------------------------------------------------------------------
# marker_publisher: RadarDetectionArray + RadarStatus -> MarkerArray
# ---------------------------------------------------------------------------
add_executable(marker_publisher src/marker_publisher.cpp)
target_compile_features(marker_publisher PRIVATE cxx_std_20)
ament_target_dependencies(marker_publisher
  rclcpp
  rd2484r_msgs
  rd2484r_core
  std_msgs
  visualization_msgs
  geometry_msgs
  builtin_interfaces
)
# rd2484r_core exports the imported target rd2484r::rd2484r_core; link it
# explicitly so find_azimuth_gaps() resolves regardless of how
# ament_target_dependencies treats target-only exports.
target_link_libraries(marker_publisher PRIVATE rd2484r::rd2484r_core)

# ---------------------------------------------------------------------------
# pointcloud_publisher: finite has_cartesian detections -> sensor_msgs/PointCloud2
# ---------------------------------------------------------------------------
add_executable(pointcloud_publisher src/pointcloud_publisher.cpp)
target_compile_features(pointcloud_publisher PRIVATE cxx_std_20)
ament_target_dependencies(pointcloud_publisher
  rclcpp
  rd2484r_msgs
  std_msgs
  sensor_msgs
  geometry_msgs
  tf2
  tf2_ros
  builtin_interfaces
)

install(TARGETS
  marker_publisher
  pointcloud_publisher
  DESTINATION lib/${PROJECT_NAME}
)

ament_package()
