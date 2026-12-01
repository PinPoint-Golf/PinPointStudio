include(FetchContent)

FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG        v1.14.0
)
FetchContent_MakeAvailable(googletest)

# The suites that test Studio's golf layer over libbuffer (docs/design/libbuffer_split_design.md §7). The buffer's
# own suites (the rings, the index, the merger, the window, the latency benchmark) are libbuffer's.
foreach(_t source_descriptor_test swing_window_test event_buffer_format_test)
    add_executable(${_t} ${_t}.cpp)
    target_link_libraries(${_t} PRIVATE pinpoint_buffer GTest::gtest_main)
    if(COMMAND pp_apply_sanitizers)
        pp_apply_sanitizers(${_t})
    endif()
    add_test(NAME ${_t} COMMAND ${_t})
endforeach()
