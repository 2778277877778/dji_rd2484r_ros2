cmake_minimum_required(VERSION 3.20)
project(dji_rd2484r_transport LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(ament_cmake REQUIRED)
find_package(dji_rd2484r_core REQUIRED)

add_library(rd2484r_transport STATIC
  src/offline_transport.cpp
  src/hardware_transport.cpp
)
target_include_directories(rd2484r_transport PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>
)
target_compile_features(rd2484r_transport PUBLIC cxx_std_20)
target_link_libraries(rd2484r_transport PUBLIC rd2484r::rd2484r_core)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(rd2484r_transport PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(BUILD_TESTING)
  # Plain C++ test (no extra test dependency). Only the platform independent
  # offline replay transport is exercised here.
  add_executable(test_offline_transport test/test_offline_transport.cpp)
  target_link_libraries(test_offline_transport PRIVATE rd2484r_transport)
  target_compile_features(test_offline_transport PRIVATE cxx_std_20)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_offline_transport PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  add_test(NAME test_offline_transport COMMAND test_offline_transport)
endif()

install(TARGETS rd2484r_transport EXPORT rd2484r_transportTargets
  ARCHIVE DESTINATION lib
  LIBRARY DESTINATION lib
  RUNTIME DESTINATION bin
  INCLUDES DESTINATION include
)
install(DIRECTORY include/ DESTINATION include)

ament_export_targets(rd2484r_transportTargets NAMESPACE rd2484r:: HAS_LIBRARY_TARGET)
ament_export_include_directories(include)
ament_export_dependencies(dji_rd2484r_core)
ament_package()
