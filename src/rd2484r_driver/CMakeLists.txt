cmake_minimum_required(VERSION 3.20)
project(dji_rd2484r_driver LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(ament_cmake REQUIRED)
find_package(rclcpp REQUIRED)
find_package(std_msgs REQUIRED)
find_package(diagnostic_msgs REQUIRED)
find_package(dji_rd2484r_core REQUIRED)
find_package(dji_rd2484r_transport REQUIRED)
find_package(dji_rd2484r_msgs REQUIRED)

add_executable(radar_node src/radar_node.cpp)
target_include_directories(radar_node PRIVATE ${dji_rd2484r_transport_INCLUDE_DIRS})
target_link_libraries(radar_node PRIVATE
  rclcpp::rclcpp
  ${std_msgs_TARGETS}
  ${dji_rd2484r_msgs_TARGETS}
  rd2484r::rd2484r_core
  rd2484r::rd2484r_transport
)
target_compile_features(radar_node PRIVATE cxx_std_20)

add_executable(diagnostics_node src/diagnostics_node.cpp)
target_link_libraries(diagnostics_node PRIVATE
  rclcpp::rclcpp
  ${std_msgs_TARGETS}
  ${diagnostic_msgs_TARGETS}
  ${dji_rd2484r_msgs_TARGETS}
)
target_compile_features(diagnostics_node PRIVATE cxx_std_20)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(radar_node PRIVATE -Wall -Wextra -Wpedantic)
  target_compile_options(diagnostics_node PRIVATE -Wall -Wextra -Wpedantic)
endif()

install(TARGETS radar_node diagnostics_node
  RUNTIME DESTINATION lib/${PROJECT_NAME}
)

ament_package()
