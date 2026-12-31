cmake_minimum_required(VERSION 3.20)
project(dji_rd2484r_core LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(ament_cmake QUIET)

add_library(rd2484r_core STATIC
  src/crc.cpp
  src/coordinate.cpp
  src/dji_v2.cpp
  src/blackbox_0x00f0.cpp
  src/t40r_bridge.cpp
  src/validator.cpp
  src/simulator.cpp
)
target_include_directories(rd2484r_core PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>
)
target_compile_features(rd2484r_core PUBLIC cxx_std_20)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(rd2484r_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(BUILD_TESTING)
  include(CTest)
  find_package(GTest QUIET)
  if(NOT GTest_FOUND)
    include(FetchContent)
    FetchContent_Declare(googletest
      GIT_REPOSITORY https://github.com/google/googletest.git
      GIT_TAG v1.18.0
      GIT_SHALLOW TRUE
    )
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
  endif()
  add_executable(rd2484r_core_tests
    test/test_crc.cpp
    test/test_dji_v2.cpp
    test/test_blackbox.cpp
    test/test_t40r.cpp
    test/test_validator.cpp
    test/test_simulator.cpp
  )
  target_link_libraries(rd2484r_core_tests PRIVATE rd2484r_core GTest::gtest_main)
  target_compile_definitions(rd2484r_core_tests PRIVATE
    RD2484R_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../test/data")
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(rd2484r_core_tests PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  include(GoogleTest)
  gtest_discover_tests(rd2484r_core_tests)
endif()

if(ament_cmake_FOUND)
  install(TARGETS rd2484r_core EXPORT rd2484r_coreTargets
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin
    INCLUDES DESTINATION include
  )
  install(DIRECTORY include/ DESTINATION include)
  ament_export_targets(rd2484r_coreTargets NAMESPACE rd2484r:: HAS_LIBRARY_TARGET)
  ament_export_include_directories(include)
  ament_package()
else()
  install(TARGETS rd2484r_core EXPORT rd2484r_coreTargets
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin
    INCLUDES DESTINATION include
  )
  install(DIRECTORY include/ DESTINATION include)
  install(EXPORT rd2484r_coreTargets NAMESPACE rd2484r_core:: DESTINATION lib/cmake/rd2484r_core)
endif()
