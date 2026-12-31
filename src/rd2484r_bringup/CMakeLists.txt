cmake_minimum_required(VERSION 3.20)
project(dji_rd2484r_bringup NONE)

find_package(ament_cmake REQUIRED)

install(DIRECTORY launch config rviz
  DESTINATION share/${PROJECT_NAME}
)

install(FILES
  "${CMAKE_CURRENT_SOURCE_DIR}/../../test/data/qiaoen_real_0x00f0_frames.bin"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../test/data/qiaoen_real_0x00f0_expected.txt"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../test/data/LICENSE.qiaoen_RD2484R"
  DESTINATION share/${PROJECT_NAME}/data
)

ament_package()
