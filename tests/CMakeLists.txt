# PinPoint umbrella test project (DRAFT SKELETON — Option A).
#
# One configure / one build / one ctest for every standalone unit-test suite,
# WITHOUT building the app (no whisper/ggml, FFmpeg, espeak, OpenCV-app, or QML
# module). Each suite still recompiles only the .cpp it needs, exactly as today.
#
#   cmake -S tests -B build/tests          # configure all suites
#   cmake --build build/tests -j6          # build all tests
#   ctest --test-dir build/tests --output-on-failure   # run all tests
#
# Or via the presets in tests/CMakePresets.json (run from THIS dir — cmake reads
# CMakePresets.json from the current directory):
#   cd tests
#   cmake --preset tests && cmake --build --preset tests && ctest --preset tests
#   # tests-asan / tests-tsan presets build the suites under sanitizers.

# 3.21, not 3.16: the Gui suite declares a QML module (qt_add_qml_module) and Qt's QML
# macros need the newer policy set. CMakePresets.json already declared 3.21.
cmake_minimum_required(VERSION 3.21)
include(${CMAKE_CURRENT_SOURCE_DIR}/../cmake/PinPointCcache.cmake)   # every compile through ccache
project(pinpoint_tests LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(PinPointTests)   # Qt prefix, Eigen locate, sanitizers, gtest, pp_add_test

enable_testing()

# --- Buffer is special -------------------------------------------------------
# Its tests live under src/Buffer/tests and need the real `pinpoint_buffer` library target, which links libbuffer.
# Resolve libbuffer, build the golf layer, then pull its tests in directly. (IMU/tests must reuse this target
# instead of add_subdirectory-ing Buffer again — see MIGRATION.md.)
pp_require_libbuffer()
add_subdirectory("${PP_REPO_ROOT}/cmake/buffer" "${CMAKE_BINARY_DIR}/Buffer-lib")
add_subdirectory("${PP_SRC}/Buffer/tests" "${CMAKE_BINARY_DIR}/Buffer")

# --- The remaining standalone suites -----------------------------------------
foreach(suite Analysis Audio Core Gui IMU LaunchMonitor Pose Ppcp Update)
    add_subdirectory("${PP_SRC}/${suite}/tests" "${CMAKE_BINARY_DIR}/${suite}")
endforeach()

# --- The store-isolation and library-membership lints (#187, #258, #424) -------
# The manifest (cmake/PinPointTargetManifest.cmake: every target's sources and in-tree links, read from CMake), written
# after every suite above is declared and after their late target_sources. store_isolation_lint_test fails when an
# executable reaches code that calls ppSettings() without making a pinpoint::test::IsolatedStores FIRST
# (src/Core/tests/isolated_stores.h); library_membership_lint_test when a source is in two libraries, or a test or
# tool lists a source a ring library holds.
include(${PP_REPO_ROOT}/cmake/PinPointTargetManifest.cmake)
pp_target_manifest("${CMAKE_CURRENT_SOURCE_DIR}" PP_STORE_MANIFEST)
file(WRITE "${CMAKE_BINARY_DIR}/store_isolation_manifest.txt" "${PP_STORE_MANIFEST}")
pp_add_test(store_isolation_lint_test
    SOURCES ${PP_SRC}/Core/tests/store_isolation_lint_test.cpp
    DEFINES PP_STORE_MANIFEST="${CMAKE_BINARY_DIR}/store_isolation_manifest.txt")
pp_add_test(library_membership_lint_test
    SOURCES ${PP_SRC}/Core/tests/library_membership_lint_test.cpp
    DEFINES PP_STORE_MANIFEST="${CMAKE_BINARY_DIR}/store_isolation_manifest.txt" PP_SRC_ROOT="${PP_SRC}")
