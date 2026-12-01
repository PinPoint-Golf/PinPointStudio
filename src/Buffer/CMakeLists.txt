# Studio's golf layer over libbuffer (docs/design/libbuffer_split_design.md): the formats, the SwingWindow, the IMU
# interpolation and the format table (GPL). libbuffer itself is resolved by whoever adds this directory: the app's
# root CMakeLists.txt, or the test umbrella (pp_require_libbuffer in tests/cmake/PinPointTests.cmake).
# Headers and source live flat in this directory. Consumers add src/Buffer to their include path and use
# #include "event_buffer.h" etc.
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
target_compile_features(pinpoint_buffer PUBLIC cxx_std_20)

target_compile_options(pinpoint_buffer PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
    $<$<CXX_COMPILER_ID:MSVC>:/W4>
)

# Under the test umbrella's PP_SANITIZE the golf layer is instrumented too, as libbuffer is (trap 6 of the design
# note); pp_apply_sanitizers exists only there.
if(COMMAND pp_apply_sanitizers)
    pp_apply_sanitizers(pinpoint_buffer)
endif()
