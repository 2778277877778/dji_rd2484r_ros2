cmake_minimum_required(VERSION 3.20)
project(dji_rd2484r_tools)

find_package(ament_cmake REQUIRED)

# Scripts are installed as executables into lib/dji_rd2484r_tools so they can be
# launched with `ros2 run dji_rd2484r_tools data_inspector.py` / `... bag_analyzer.py`.
# data_inspector.py is pure Python (standard library only) and can also be run
# directly from the source tree, without sourcing a ROS 2 workspace.
install(PROGRAMS scripts/data_inspector.py scripts/bag_analyzer.py DESTINATION lib/${PROJECT_NAME})

ament_package()
