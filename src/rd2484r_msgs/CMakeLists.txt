cmake_minimum_required(VERSION 3.20)
project(dji_rd2484r_msgs)

find_package(ament_cmake REQUIRED)
find_package(std_msgs REQUIRED)
find_package(rosidl_default_generators REQUIRED)

rosidl_generate_interfaces(${PROJECT_NAME}
  "msg/RadarDetection.msg"
  "msg/RadarDetectionArray.msg"
  "msg/RadarStatus.msg"
  DEPENDENCIES std_msgs
)

ament_export_dependencies(rosidl_default_runtime)
ament_package()
