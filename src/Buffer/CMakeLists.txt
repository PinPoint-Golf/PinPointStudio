cmake_minimum_required(VERSION 3.21)
project(pinpoint_buffer CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The capture buffer itself is libbuffer (docs/design/libbuffer_split_design.md). This directory is Studio's golf
# layer over it: the formats, the SwingWindow, the IMU interpolation and the format table (GPL). The app and the test
# umbrella resolve libbuffer before adding this directory; on its own, or from any other build, it resolves it here.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/PinPointLibbuffer.cmake)
pp_resolve_libbuffer(${CMAKE_CURRENT_LIST_DIR}/../..)

# Headers and source live flat in this directory.
# Consumers add src/Buffer to their include path and use #include "event_buffer.h" etc.
add_library(pinpoint_buffer
    event_buffer.cpp
    swing_window.cpp
    source_descriptor.cpp
)

target_include_directories(pinpoint_buffer
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
)
# PUBLIC, so every target linking pinpoint_buffer gets the library and its include directory with no line of its own.
target_link_libraries(pinpoint_buffer PUBLIC libbuffer)

target_compile_options(pinpoint_buffer PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
    $<$<CXX_COMPILER_ID:MSVC>:/W4>
)

# Under the test umbrella's PP_SANITIZE the golf layer is instrumented too, as libbuffer is (trap 6 of the design
# note); pp_apply_sanitizers exists only there.
if(COMMAND pp_apply_sanitizers)
    pp_apply_sanitizers(pinpoint_buffer)
endif()

# Only include tests when Buffer is the top-level project (standalone build).
# When consumed via add_subdirectory() from the main app, tests are skipped.
if(PROJECT_IS_TOP_LEVEL)
    enable_testing()
    add_subdirectory(tests)
endif()
