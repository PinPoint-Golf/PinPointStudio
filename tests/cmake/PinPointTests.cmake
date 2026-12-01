# PinPointTests.cmake — shared infrastructure for the standalone unit-test suites.
#
# DRAFT SKELETON (Option A). Included once by tests/CMakeLists.txt (the umbrella)
# and — after migration — by each src/<Sub>/tests/CMakeLists.txt for fast single-
# suite iteration. It centralises the four things that currently diverge across
# the 7 suites:
#   1. the Qt prefix             (suites hardcode the Linux gcc_64 path in docs)
#   2. the Eigen locate routine  (Analysis globs; IMU hardcodes a Linux build dir
#                                 → eskf_gyro_units_test is silently skipped on macOS)
#   3. the sanitizer convention  (3 different flag names today)
#   4. the pp_add_test helper    (redefined 6× with subtly different link sets)
#
# Nothing here pulls in the app, whisper/ggml, FFmpeg or espeak — the lightweight,
# app-decoupled property of the current design is preserved.
#
# ⚠ THE QML MODULE IS NO LONGER ON THAT LIST, AND THE DISTINCTION IS THE WHOLE POINT.
# The Gui suite now declares the PinPointStudio QML module itself, from the same lists
# the app builds it from (cmake/PinPointQmlModule.cmake), so that the offscreen UI suite
# can press real components. What it does NOT do is depend on the app target: the module's
# C++ needs only Qt (plus Multimedia and GuiPrivate) and its link closure stays inside
# sources other suites here already compile. "Decoupled from the app" is the invariant;
# "never builds QML" was only ever a proxy for it, and holding the proxy was what kept
# this suite out of every release gate on every platform.

include_guard(GLOBAL)

# --- Default C++ standard -----------------------------------------------------
# Match the app (and src/Buffer): C++20. This propagates to every suite added by
# the umbrella, so a suite/test dir pulled in as a sibling still gets the right
# standard. Per-target `STD 17|20` on pp_add_test overrides it where needed.
if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
endif()

# --- MSVC math constants ------------------------------------------------------
# MSVC's <cmath> does not expose M_PI without this. Several suites need it: the
# vendored imu_ekf ESKF/Quaternion headers (reached via eskf_orientation_filter.cpp
# in both the Analysis and IMU suites) and other angle math. The app target defines
# the same globally (see root CMakeLists.txt), so centralise it here for parity.
if(MSVC)
    add_compile_definitions(_USE_MATH_DEFINES)
endif()

# --- Repo layout --------------------------------------------------------------
# This file lives at <repo>/tests/cmake/, so the repo root is two levels up.
get_filename_component(PP_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(PP_REPO_ROOT "${PP_REPO_ROOT}" CACHE INTERNAL "PinPoint repo root")
set(PP_SRC    "${PP_REPO_ROOT}/src"          CACHE INTERNAL "")
set(PP_BUFFER "${PP_SRC}/Buffer"             CACHE INTERNAL "")  # types.h, swing_window.h
set(PP_CORE   "${PP_SRC}/Core"               CACHE INTERNAL "")
set(PP_THIRD  "${PP_REPO_ROOT}/third_party"  CACHE INTERNAL "")  # imu_ekf, imu_ekf_compat

# --- Qt prefix ----------------------------------------------------------------
# Shared with the app's top-level CMakeLists.txt so a developer gets the same Qt
# whether they configure the app or a suite. Picks the newest ~/Qt/<ver>/<abi>;
# see that file for why it is not a hardcoded version.
include(${PP_REPO_ROOT}/cmake/PinPointQtPrefix.cmake)
include(${PP_REPO_ROOT}/cmake/PinPointOpenCV.cmake)

# Components needed by nearly every suite. Suites that need more (Qml, Bluetooth)
# add their own find_package — that is additive and cheap (results are cached).
find_package(Qt6 REQUIRED COMPONENTS Core Gui)
find_package(Threads REQUIRED)

# --- googletest (lazy; only suites that link it pay the fetch/build) ----------
# Buffer and Core use gtest; the hand-rolled-main suites do not. pp_add_test
# calls this automatically when GTEST/GTEST_NO_MAIN is requested, so a standalone
# configure of a gtest-free suite (e.g. IMU) never fetches googletest.
function(pp_require_gtest)
    if(NOT TARGET GTest::gtest_main)
        include(FetchContent)
        FetchContent_Declare(googletest
            GIT_REPOSITORY https://github.com/google/googletest.git
            GIT_TAG        v1.14.0)
        FetchContent_MakeAvailable(googletest)
    endif()
endfunction()

# --- Eigen (single locate routine — replaces Analysis' glob + IMU's hardcode) --
# Resolution order: explicit -DPP_EIGEN_DIR; any app build's FetchContent copy
# (build/*/_deps/eigen-src, matched regardless of the build-dir name); else fetch.
set(PP_EIGEN_DIR "" CACHE PATH "Eigen include root (dir containing Eigen/Core)")
function(pp_find_eigen out_var)
    if(PP_EIGEN_DIR AND EXISTS "${PP_EIGEN_DIR}/Eigen/Core")
        set(${out_var} "${PP_EIGEN_DIR}" PARENT_SCOPE)
        return()
    endif()
    file(GLOB _cand "${PP_REPO_ROOT}/build/*/_deps/eigen-src")
    foreach(_c ${_cand})
        if(EXISTS "${_c}/Eigen/Core")
            set(${out_var} "${_c}" PARENT_SCOPE)
            message(STATUS "PinPointTests: Eigen from app build ${_c}")
            return()
        endif()
    endforeach()
    message(STATUS "PinPointTests: Eigen not found under build/* — fetching 3.4.0")
    include(FetchContent)
    FetchContent_Declare(eigen
        GIT_REPOSITORY https://gitlab.com/libeigen/eigen.git GIT_TAG 3.4.0)
    FetchContent_MakeAvailable(eigen)
    set(${out_var} "${eigen_SOURCE_DIR}" PARENT_SCOPE)
endfunction()

# --- libwrist (lazy; defines the `wrist` target) --------------------
# Shaped like pp_require_gtest rather than pp_find_eigen because what a suite
# needs here is a TARGET, not an include dir. The umbrella deliberately pulls in
# none of the app's dependencies (see the header above), so it resolves its own.
#
# Resolution order mirrors the app's, with one extra step: explicit
# -DPP_LIBWRIST_DIR; a sibling ../libwrist checkout; any app build's
# FetchContent copy (build/*/_deps/wrist-src); else fetch main from GitHub.
# Everything routes through FetchContent even when the source is already on disk,
# so an out-of-tree source still gets a binary dir inside this build.
set(PP_LIBWRIST_DIR "" CACHE PATH "libwrist source root (dir containing CMakeLists.txt)")
function(pp_require_wrist)
    if(TARGET wrist)
        return()
    endif()

    set(_wrist_src "")
    if(PP_LIBWRIST_DIR AND EXISTS "${PP_LIBWRIST_DIR}/CMakeLists.txt")
        set(_wrist_src "${PP_LIBWRIST_DIR}")
    elseif(EXISTS "${PP_REPO_ROOT}/../libwrist/CMakeLists.txt")
        get_filename_component(_wrist_src "${PP_REPO_ROOT}/../libwrist" ABSOLUTE)
    else()
        file(GLOB _cand "${PP_REPO_ROOT}/build/*/_deps/wrist-src")
        foreach(_c ${_cand})
            if(EXISTS "${_c}/CMakeLists.txt")
                set(_wrist_src "${_c}")
                break()
            endif()
        endforeach()
    endif()

    if(_wrist_src)
        message(STATUS "PinPointTests: libwrist from ${_wrist_src}")
        set(FETCHCONTENT_SOURCE_DIR_WRIST "${_wrist_src}" CACHE PATH "" FORCE)
    else()
        # Clear it, don't just skip setting it: the branch above writes FORCE, so
        # a build dir that once found a local source would keep using that path
        # after it moved away or -DPP_LIBWRIST_DIR was pointed elsewhere.
        unset(FETCHCONTENT_SOURCE_DIR_WRIST CACHE)
        message(STATUS "PinPointTests: libwrist not found locally — fetching main")
    endif()

    # The library defaults its tests, tools, FFI object, -Werror and install
    # rules off when embedded, so there is nothing to switch off here. Record is
    # the exception — it defaults ON as a library target, and no suite reads a
    # .wrwire container, so skip compiling it.
    set(WR_BUILD_RECORD OFF CACHE BOOL "" FORCE)

    include(FetchContent)
    FetchContent_Declare(wrist
        GIT_REPOSITORY https://github.com/PinPoint-Golf/libwrist.git
        GIT_TAG        main
        GIT_SHALLOW    TRUE
        EXCLUDE_FROM_ALL)

    FetchContent_MakeAvailable(wrist)
endfunction()

# --- libbuffer (defines the `libbuffer` target) --------------------------------
# The capture ring buffer under src/Buffer's golf layer (docs/design/libbuffer_split_design.md). Resolution order
# mirrors the app's root CMakeLists.txt, as pp_require_wrist's does: explicit -DPP_LIBBUFFER_DIR; a sibling
# ../libbuffer checkout; any app build's FetchContent copy (build/*/_deps/libbuffer-src); else GitHub at the app's
# pinned tag. tests/CMakeLists.txt calls it before it adds src/Buffer. Leaves PP_LIBBUFFER_INCLUDE_DIR (for a target
# that sees types.h without linking pinpoint_buffer) and PP_LIBBUFFER_VERSION (pp_deps.h), as CACHE INTERNAL.
set(PP_LIBBUFFER_DIR "" CACHE PATH "libbuffer source root (dir containing CMakeLists.txt)")
function(pp_require_libbuffer)
    if(TARGET libbuffer)
        return()
    endif()

    set(_lb_src "")
    if(PP_LIBBUFFER_DIR AND EXISTS "${PP_LIBBUFFER_DIR}/CMakeLists.txt")
        set(_lb_src "${PP_LIBBUFFER_DIR}")
    elseif(EXISTS "${PP_REPO_ROOT}/../libbuffer/CMakeLists.txt")
        get_filename_component(_lb_src "${PP_REPO_ROOT}/../libbuffer" ABSOLUTE)
    else()
        file(GLOB _cand "${PP_REPO_ROOT}/build/*/_deps/libbuffer-src")
        foreach(_c ${_cand})
            if(EXISTS "${_c}/CMakeLists.txt")
                set(_lb_src "${_c}")
                break()
            endif()
        endforeach()
    endif()

    if(_lb_src)
        message(STATUS "PinPointTests: libbuffer from ${_lb_src}")
        set(FETCHCONTENT_SOURCE_DIR_LIBBUFFER "${_lb_src}" CACHE PATH "" FORCE)
    else()
        # Cleared, as libwrist's: a build dir that once found a local source would keep using a moved path.
        unset(FETCHCONTENT_SOURCE_DIR_LIBBUFFER CACHE)
        message(STATUS "PinPointTests: libbuffer not found locally — fetching v0.1.2")
    endif()

    # Embedded, the library builds no tests, no -Werror and no install rules. Under PP_SANITIZE the ring code is
    # instrumented too (trap 6 of the design note): each sanitizer in the list turns on the library's own option.
    set(_lb_asan OFF)
    set(_lb_ubsan OFF)
    set(_lb_tsan OFF)
    if("address" IN_LIST PP_SANITIZE)
        set(_lb_asan ON)
    endif()
    if("undefined" IN_LIST PP_SANITIZE)
        set(_lb_ubsan ON)
    endif()
    if("thread" IN_LIST PP_SANITIZE)
        set(_lb_tsan ON)
    endif()
    set(LIBBUFFER_ENABLE_ASAN  ${_lb_asan}  CACHE BOOL "" FORCE)
    set(LIBBUFFER_ENABLE_UBSAN ${_lb_ubsan} CACHE BOOL "" FORCE)
    set(LIBBUFFER_ENABLE_TSAN  ${_lb_tsan}  CACHE BOOL "" FORCE)

    include(FetchContent)
    FetchContent_Declare(libbuffer
        GIT_REPOSITORY https://github.com/PinPoint-Golf/libbuffer.git
        GIT_TAG        v0.1.2
        GIT_SHALLOW    TRUE
        EXCLUDE_FROM_ALL)
    FetchContent_MakeAvailable(libbuffer)

    file(STRINGS "${libbuffer_SOURCE_DIR}/include/libbuffer/version.h" _lb_ver_line REGEX "#define LIBBUFFER_VERSION +\"")
    string(REGEX REPLACE ".*\"([^\"]+)\".*" "\\1" _lb_version "${_lb_ver_line}")
    execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY "${libbuffer_SOURCE_DIR}"
                    OUTPUT_VARIABLE _lb_sha OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(_lb_sha)
        string(APPEND _lb_version " (${_lb_sha})")
    endif()
    set(PP_LIBBUFFER_VERSION "${_lb_version}" CACHE INTERNAL "libbuffer version, for pp_deps.h")
    set(PP_LIBBUFFER_INCLUDE_DIR "${libbuffer_SOURCE_DIR}/include" CACHE INTERNAL "libbuffer's include directory")
endfunction()

# --- libppswing + pinpoint_swingstore (lazy) -----------------------------------
# The swing-document store (cmake/PinPointSwingStore.cmake): every suite that compiles a document
# reader or writer — swing_doc_*.cpp, measure_sample.cpp, markup_truth.cpp, the replay and re-analysis
# loaders — needs it, which is most of them. pp_add_test therefore links it into every Qt test;
# a static library costs nothing where nothing calls it.
#
# Resolution order mirrors the app's: explicit -DPP_LIBPPSWING_DIR; a sibling ../libppswing
# checkout, which WINS; any app build's FetchContent copy; else fetch main from GitHub.
set(PP_LIBPPSWING_DIR "" CACHE PATH "libppswing source root (dir containing CMakeLists.txt)")
function(pp_require_swingstore)
    if(TARGET pinpoint_swingstore)
        return()
    endif()
    if(NOT TARGET ppswing::ppswing)
        set(_ppsw_src "")
        if(PP_LIBPPSWING_DIR AND EXISTS "${PP_LIBPPSWING_DIR}/CMakeLists.txt")
            set(_ppsw_src "${PP_LIBPPSWING_DIR}")
        elseif(EXISTS "${PP_REPO_ROOT}/../libppswing/CMakeLists.txt")
            get_filename_component(_ppsw_src "${PP_REPO_ROOT}/../libppswing" ABSOLUTE)
        else()
            file(GLOB _cand "${PP_REPO_ROOT}/build/*/_deps/ppswing-src")
            foreach(_c ${_cand})
                if(EXISTS "${_c}/CMakeLists.txt")
                    set(_ppsw_src "${_c}")
                    break()
                endif()
            endforeach()
        endif()
        if(_ppsw_src)
            message(STATUS "PinPointTests: libppswing from ${_ppsw_src}")
            set(FETCHCONTENT_SOURCE_DIR_PPSWING "${_ppsw_src}" CACHE PATH "" FORCE)
        else()
            # Cleared rather than skipped — the stale-FORCE trap, as for libppcp above.
            unset(FETCHCONTENT_SOURCE_DIR_PPSWING CACHE)
            message(STATUS "PinPointTests: libppswing not found locally — fetching main")
        endif()
        set(PPSW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(PPSW_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
        include(FetchContent)
        FetchContent_Declare(ppswing
            GIT_REPOSITORY https://github.com/PinPoint-Golf/libppswing.git
            GIT_TAG        main
            GIT_SHALLOW    TRUE
            EXCLUDE_FROM_ALL)
        FetchContent_MakeAvailable(ppswing)
    endif()
    include(${PP_REPO_ROOT}/cmake/PinPointSwingStore.cmake)
    pp_define_swingstore(${PP_REPO_ROOT})
endfunction()

# --- libppcp (lazy; defines the `ppcp` target) --------------------------------
# Shaped exactly like pp_require_wrist above, and for the same reason: what the
# Ppcp suite needs is a TARGET, not an include dir. Work package H0 embedded the
# library in the app; the suites resolve it themselves so a standalone configure
# of src/Ppcp/tests still gets <ppcp/ppcp.h> and libppcp.a.
#
# Resolution order mirrors the app's (CMakeLists.txt, decision A4): explicit
# -DPP_LIBPPCP_DIR; a sibling ../libppcp checkout, which WINS; any app build's
# FetchContent copy; else fetch main from GitHub.
set(PP_LIBPPCP_DIR "" CACHE PATH "libppcp source root (dir containing CMakeLists.txt)")
function(pp_require_ppcp)
    if(TARGET ppcp)
        return()
    endif()

    set(_ppcp_src "")
    if(PP_LIBPPCP_DIR AND EXISTS "${PP_LIBPPCP_DIR}/CMakeLists.txt")
        set(_ppcp_src "${PP_LIBPPCP_DIR}")
    elseif(EXISTS "${PP_REPO_ROOT}/../libppcp/CMakeLists.txt")
        get_filename_component(_ppcp_src "${PP_REPO_ROOT}/../libppcp" ABSOLUTE)
    else()
        file(GLOB _cand "${PP_REPO_ROOT}/build/*/_deps/ppcp-src")
        foreach(_c ${_cand})
            if(EXISTS "${_c}/CMakeLists.txt")
                set(_ppcp_src "${_c}")
                break()
            endif()
        endforeach()
    endif()

    if(_ppcp_src)
        message(STATUS "PinPointTests: libppcp from ${_ppcp_src}")
        set(FETCHCONTENT_SOURCE_DIR_PPCP "${_ppcp_src}" CACHE PATH "" FORCE)
    else()
        # Clear it rather than skipping: the branch above writes FORCE, so a
        # build dir that once found a local source would keep using that path
        # after it moved away. Same trap as libwrist.
        unset(FETCHCONTENT_SOURCE_DIR_PPCP CACHE)
        message(STATUS "PinPointTests: libppcp not found locally — fetching main")
    endif()

    # The library's own tests, tools and -Werror default off when embedded; set
    # them anyway so a suite build never inherits a gate that is the library's.
    set(PPCP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(PPCP_BUILD_TOOLS OFF CACHE BOOL "" FORCE)

    include(FetchContent)
    FetchContent_Declare(ppcp
        GIT_REPOSITORY https://github.com/PinPoint-Golf/libppcp.git
        GIT_TAG        main
        GIT_SHALLOW    TRUE
        EXCLUDE_FROM_ALL)

    FetchContent_MakeAvailable(ppcp)

    # ⚠ FetchContent SETS `ppcp_SOURCE_DIR` IN THE CALLING SCOPE, WHICH HERE IS
    # THIS FUNCTION'S. Without this line it evaporates on return and
    # pp_ppcp_landed() below — which reads the header on disk to decide which
    # work packages have landed — silently answers OFF for everything, however
    # complete the checkout is. It did exactly that from H1 until H3: the
    # configure line said "L6 peer engine OFF" while L6 was sitting in
    # ../libppcp. A probe that fails CLOSED is worse than no probe, because it
    # reads as evidence.
    set(ppcp_SOURCE_DIR "${ppcp_SOURCE_DIR}" PARENT_SCOPE)
endfunction()

# --- libgspro (lazy; defines the `gspro` target) -------------------------------
# Shaped exactly like pp_require_wrist and pp_require_ppcp above, and for the
# same reason: what a suite needs here is a TARGET, not an include dir. The
# umbrella pulls in none of the app's dependencies, so it resolves its own — and
# a standalone configure of src/LaunchMonitor/tests must get <gspro/gspro.h> and
# libgspro.a without the app ever having been configured.
#
# Resolution order mirrors the app's (CMakeLists.txt): explicit -DPP_LIBGSPRO_DIR;
# a sibling ../libgspro checkout, which WINS; any app build's FetchContent copy;
# else fetch main from GitHub.
#
# ⚠ NEITHER OPTIONAL MODULE IS ASKED FOR. The library's reference socket
# transport (GS_BUILD_NET) and .gswire recorder (GS_BUILD_RECORD) both default
# OFF when embedded, and they stay off: PinPoint's connector owns a QTcpServer
# and PinPoint owns its storage. They are set explicitly all the same, so a suite
# never inherits a gate that belongs to the library rather than to us.
set(PP_LIBGSPRO_DIR "" CACHE PATH "libgspro source root (dir containing CMakeLists.txt)")
function(pp_require_gspro)
    if(TARGET gspro)
        return()
    endif()

    set(_gspro_src "")
    if(PP_LIBGSPRO_DIR AND EXISTS "${PP_LIBGSPRO_DIR}/CMakeLists.txt")
        set(_gspro_src "${PP_LIBGSPRO_DIR}")
    elseif(EXISTS "${PP_REPO_ROOT}/../libgspro/CMakeLists.txt")
        get_filename_component(_gspro_src "${PP_REPO_ROOT}/../libgspro" ABSOLUTE)
    else()
        file(GLOB _cand "${PP_REPO_ROOT}/build/*/_deps/gspro-src")
        foreach(_c ${_cand})
            if(EXISTS "${_c}/CMakeLists.txt")
                set(_gspro_src "${_c}")
                break()
            endif()
        endforeach()
    endif()

    if(_gspro_src)
        message(STATUS "PinPointTests: libgspro from ${_gspro_src}")
        set(FETCHCONTENT_SOURCE_DIR_GSPRO "${_gspro_src}" CACHE PATH "" FORCE)
    else()
        # Cleared rather than skipped: the branch above writes FORCE, so a build
        # dir that once found a local source would keep using that path after it
        # moved away. Same trap as libwrist and libppcp.
        unset(FETCHCONTENT_SOURCE_DIR_GSPRO CACHE)
        message(STATUS "PinPointTests: libgspro not found locally — fetching main")
    endif()

    set(GS_BUILD_TESTS  OFF CACHE BOOL "" FORCE)
    set(GS_BUILD_TOOLS  OFF CACHE BOOL "" FORCE)
    set(GS_BUILD_FFI    OFF CACHE BOOL "" FORCE)
    set(GS_BUILD_NET    OFF CACHE BOOL "" FORCE)
    set(GS_BUILD_RECORD OFF CACHE BOOL "" FORCE)

    include(FetchContent)
    FetchContent_Declare(gspro
        GIT_REPOSITORY https://github.com/PinPoint-Golf/libgspro.git
        GIT_TAG        main
        GIT_SHALLOW    TRUE
        EXCLUDE_FROM_ALL)

    FetchContent_MakeAvailable(gspro)

    # FetchContent sets this in the CALLING scope, which here is this function's;
    # hoist it so a caller can read the resolved source (the same trap that made
    # pp_ppcp_landed() answer OFF for everything, above).
    set(gspro_SOURCE_DIR "${gspro_SOURCE_DIR}" PARENT_SCOPE)
endfunction()

# --- Which libppcp work packages have landed ----------------------------------
# Team L runs one session ahead of this repository (plan §7), so a package we
# code against may or may not exist in the checkout we build with. planned.h
# says the right answer for a symbol that has not landed is an UNDEFINED SYMBOL
# AT LINK TIME naming the function — never a stub. So the guard is set from the
# header actually on disk rather than from a hand-maintained list, and the day
# L lands a package the guard flips with no edit here.
#
#   pp_ppcp_landed(<header-basename> <symbol> <out-var>)
function(pp_ppcp_landed header symbol out)
    set(${out} OFF PARENT_SCOPE)
    if(NOT ppcp_SOURCE_DIR)
        return()
    endif()
    set(_h "${ppcp_SOURCE_DIR}/include/ppcp/${header}")
    if(NOT EXISTS "${_h}")
        return()
    endif()
    file(STRINGS "${_h}" _hit REGEX "${symbol}")
    if(_hit)
        set(${out} ON PARENT_SCOPE)
    endif()
endfunction()

# --- OpenSSL (lazy; only the Ppcp suite needs it) -----------------------------
# Shared with the app through cmake/PinPointOpenSSL.cmake so both resolve the
# same library. Leaves PP_OPENSSL_FOUND for the caller; it does not fail.
include(${PP_REPO_ROOT}/cmake/PinPointOpenSSL.cmake)

# --- Sanitizers (one convention for ALL suites) -------------------------------
# -DPP_SANITIZE=address  |  "address;undefined"  |  thread
# Replaces the three current spellings (PINPOINT_ENABLE_ASAN/UBSAN/TSAN,
# PP_SANITIZE, IMU_TESTS_TSAN) with a single knob applied by pp_add_test.
set(PP_SANITIZE "" CACHE STRING "Sanitizers for the test build (address;undefined;thread)")
function(pp_apply_sanitizers target)
    if(PP_SANITIZE)
        string(REPLACE ";" "," _s "${PP_SANITIZE}")
        target_compile_options(${target} PRIVATE -fsanitize=${_s} -g -fno-omit-frame-pointer)
        target_link_options(${target}    PRIVATE -fsanitize=${_s})
    endif()
endfunction()

# --- Canonical test helper ----------------------------------------------------
# pp_add_test(<name>
#     SOURCES <files...>            # required
#     [LINK <libs...>]              # extra link libs (OpenCV_LIBS, Qt6::Qml, ...)
#     [INCLUDE <dirs...>]           # extra include dirs
#     [DEFINES <defs...>]           # extra compile definitions
#     [COMPILE_OPTIONS <opts...>]   # e.g. -O2 for timing tests
#     [STD 17|20]                   # CXX_STANDARD (default: inherit)
#     [AUTOMOC]                     # Q_OBJECT in the test/sources
#     [GTEST]                       # link GTest::gtest_main
#     [GTEST_NO_MAIN]               # link GTest::gtest (suite supplies its own main)
#     [NO_QT])                      # do not auto-link Qt6::Core/Gui (e.g. OpenCV-only)
#
# Buffer's PP_BUFFER include dir is always on the path (types.h is ubiquitous), and libbuffer is always linked: Studio's
# types.h includes <libbuffer/types.h>, and a test that compiles src/Buffer sources directly (swing_window.cpp, through
# PP_RECORDING_STORE_SOURCES or on its own) needs the library's CaptureWindow and EventBuffer::nowMicros. A static
# library a test does not use costs it nothing. (tests/CMakeLists.txt adds src/Buffer, which resolves libbuffer,
# before any suite.)
function(pp_add_test name)
    cmake_parse_arguments(T
        "AUTOMOC;GTEST;GTEST_NO_MAIN;NO_QT"
        "STD"
        "SOURCES;LINK;INCLUDE;DEFINES;COMPILE_OPTIONS"
        ${ARGN})

    add_executable(${name} ${T_SOURCES})
    target_include_directories(${name} PRIVATE ${PP_BUFFER} ${T_INCLUDE})
    target_link_libraries(${name} PRIVATE libbuffer)
    # THE TESTS' WRITE KEYS (src/DomainModel/tests/write_keys_for_tests.h; the shot-ownership plan's phase 3b): every test
    # executable, and nothing else (no ring library, no app, no tool), may make an owner's write key.
    target_compile_definitions(${name} PRIVATE PP_WRITE_KEYS_FOR_TESTS)

    if(NOT T_NO_QT)
        target_link_libraries(${name} PRIVATE Qt6::Core Qt6::Gui)
        # Every Qt suite gets the swing-document store (pp_require_swingstore above).
        pp_require_swingstore()
        target_link_libraries(${name} PRIVATE pinpoint_swingstore)
    endif()
    if(T_GTEST)
        pp_require_gtest()
        target_link_libraries(${name} PRIVATE GTest::gtest_main)
    endif()
    if(T_GTEST_NO_MAIN)
        pp_require_gtest()
        target_link_libraries(${name} PRIVATE GTest::gtest)
    endif()
    if(T_LINK)
        target_link_libraries(${name} PRIVATE ${T_LINK})
    endif()
    if(T_DEFINES)
        target_compile_definitions(${name} PRIVATE ${T_DEFINES})
    endif()
    if(T_COMPILE_OPTIONS)
        target_compile_options(${name} PRIVATE ${T_COMPILE_OPTIONS})
    endif()
    if(T_STD)
        set_target_properties(${name} PROPERTIES CXX_STANDARD ${T_STD} CXX_STANDARD_REQUIRED ON)
    endif()
    if(T_AUTOMOC)
        set_target_properties(${name} PROPERTIES AUTOMOC ON)
    endif()

    pp_apply_sanitizers(${name})
    add_test(NAME ${name} COMMAND ${name})
endfunction()

# --- Requirement labels (the traceability report) ------------------------------
# pp_requirement(<test> <REQ-ID>...)
#
# Names the requirements a test checks (REQ-ANA-8), when it checks one: a habit, not a
# gate, so an unlabelled test is fine. Call it beside the test's pp_add_test or add_test,
# AFTER the registration and after any set_tests_properties(... LABELS ...), which
# replaces a test's labels. It APPENDS, so a label already set (qml_ui) survives, and
# `ctest -L REQ-ANA-8` then runs the requirement's tests. A test this configuration does
# not register is skipped. tools/method/make_rtm.py greps these calls to list each
# requirement's tests. A QML test (tst_*.qml) names its ids with `// REQ:` lines instead
# (src/Gui/CMakeLists.txt, the QML loop).
function(pp_requirement test)
    if(NOT ARGN)
        message(FATAL_ERROR "pp_requirement(${test}): name at least one REQ-<AREA>-n")
    endif()
    foreach(_id IN LISTS ARGN)
        if(NOT _id MATCHES "^REQ-[A-Z]+-[0-9]+$")
            message(FATAL_ERROR "pp_requirement(${test}): '${_id}' is not REQ-<AREA>-n")
        endif()
    endforeach()
    if(TEST ${test})
        set_property(TEST ${test} APPEND PROPERTY LABELS ${ARGN})
    endif()
endfunction()

# --- The ring libraries (cmake/PinPointRings.cmake) ------------------------------
# Defined once for the whole tree, after everything above (Qt, Eigen, the sanitizer flags), so any suite, standalone
# or under the umbrella, links them by name (LINK pp_platform) and lists none of their sources.
include(${PP_REPO_ROOT}/cmake/PinPointRings.cmake)
pp_require_ring(platform)
pp_require_ring(vocabulary)
pp_find_eigen(PP_RINGS_EIGEN)   # pp_rules' own files (the orientation filter, the 3-D series maths)
pp_require_ring(rules)
pp_require_ring(domain)
pp_require_swingstore()   # pp_stores links the swing-document store
pp_require_ring(stores)
