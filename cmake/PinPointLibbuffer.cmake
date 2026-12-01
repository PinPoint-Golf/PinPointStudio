# PinPointLibbuffer.cmake — resolves libbuffer, the capture ring buffer under src/Buffer's golf layer, for every
# build that adds src/Buffer: the app (root CMakeLists.txt), the test umbrella (tests/), and src/Buffer on its own.
#
# github.com/PinPoint-Golf/libbuffer, MIT, the fifth sister project (docs/design/libbuffer_split_design.md). It is the
# lock-free buffer itself; src/Buffer keeps the formats, the SwingWindow and the IMU interpolation (GPL), and
# `pinpoint_buffer` links it PUBLICLY, so a target that links pinpoint_buffer needs nothing more.
#
# SOURCE RESOLUTION, in order: -DPP_LIBBUFFER_DIR=<checkout>; a sibling ../libbuffer checkout while
# PP_LIBBUFFER_LOCAL is ON (the default); otherwise GitHub at the pinned tag.
#
# ⚠ PINNED TO A TAG, NOT `main`, unlike libwrist and libppswing: this code sits on the capture path and is stable, so
# a release must be reproducible. Moving the pin is a deliberate commit.
# ⚠ NEVER edit the fetched copy under build/*/_deps/libbuffer-src.
#
# Leaves, as CACHE INTERNAL so every directory sees them:
#   PP_LIBBUFFER_INCLUDE_DIR   the library's include/ (for a target that sees src/Buffer's types.h without linking
#                              pinpoint_buffer: it includes <libbuffer/types.h>)
#   PP_LIBBUFFER_VERSION       "0.1.1 (<sha>[-dirty][, local])", for the About box (pp_deps.h)
# A macro, so FetchContent's variables land in the caller's scope. Idempotent.
macro(pp_resolve_libbuffer repo_root)
    if(NOT TARGET libbuffer)
        include(FetchContent)
        option(PP_LIBBUFFER_LOCAL "Prefer a sibling ../libbuffer checkout over GitHub" ON)
        set(PP_LIBBUFFER_DIR "" CACHE PATH "libbuffer source root to build against (overrides the sibling)")

        set(_lb_local "${repo_root}/../libbuffer")
        if(PP_LIBBUFFER_DIR AND EXISTS "${PP_LIBBUFFER_DIR}/CMakeLists.txt")
            get_filename_component(_lb_local "${PP_LIBBUFFER_DIR}" ABSOLUTE)
            set(FETCHCONTENT_SOURCE_DIR_LIBBUFFER "${_lb_local}" CACHE PATH
                "Local libbuffer checkout to build against instead of fetching" FORCE)
            set(_lb_origin "local ${_lb_local}")
        elseif(PP_LIBBUFFER_LOCAL AND EXISTS "${_lb_local}/CMakeLists.txt")
            get_filename_component(_lb_local "${_lb_local}" ABSOLUTE)
            set(FETCHCONTENT_SOURCE_DIR_LIBBUFFER "${_lb_local}" CACHE PATH
                "Local libbuffer checkout to build against instead of fetching" FORCE)
            set(_lb_origin "local ${_lb_local}")
        else()
            # Cleared, not merely unset: a stale cached path would make -DPP_LIBBUFFER_LOCAL=OFF a silent no-op.
            unset(FETCHCONTENT_SOURCE_DIR_LIBBUFFER CACHE)
            unset(_lb_local)
            set(_lb_origin "github v0.1.1")
        endif()

        # Embedded, the library already builds no tests, no -Werror and no install rules. Under the test umbrella's
        # PP_SANITIZE the ring code must be instrumented too (trap 6 of the design note), so the list passes through.
        if(DEFINED PP_SANITIZE)
            set(LIBBUFFER_SANITIZE "${PP_SANITIZE}" CACHE STRING "" FORCE)
        endif()

        FetchContent_Declare(
            libbuffer
            GIT_REPOSITORY https://github.com/PinPoint-Golf/libbuffer.git
            GIT_TAG        v0.1.1
            GIT_SHALLOW    TRUE
            EXCLUDE_FROM_ALL
        )
        FetchContent_MakeAvailable(libbuffer)

        file(STRINGS "${libbuffer_SOURCE_DIR}/include/libbuffer/version.h" _lb_ver_line
             REGEX "#define LIBBUFFER_VERSION +\"")
        string(REGEX REPLACE ".*\"([^\"]+)\".*" "\\1" _lb_version "${_lb_ver_line}")
        execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY "${libbuffer_SOURCE_DIR}"
                        OUTPUT_VARIABLE _lb_sha OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        execute_process(COMMAND git status --porcelain WORKING_DIRECTORY "${libbuffer_SOURCE_DIR}"
                        OUTPUT_VARIABLE _lb_dirty OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(_lb_sha)
            if(_lb_dirty)
                string(APPEND _lb_sha "-dirty")
            endif()
            if(_lb_local)
                string(APPEND _lb_version " (${_lb_sha}, local)")
            else()
                string(APPEND _lb_version " (${_lb_sha})")
            endif()
        endif()
        set(PP_LIBBUFFER_VERSION "${_lb_version}" CACHE INTERNAL "libbuffer version, for the About box")
        set(PP_LIBBUFFER_INCLUDE_DIR "${libbuffer_SOURCE_DIR}/include" CACHE INTERNAL "libbuffer's include directory")
        message(STATUS "libbuffer: ${PP_LIBBUFFER_VERSION} — ${_lb_origin}")
        unset(_lb_local)
        unset(_lb_origin)
        unset(_lb_ver_line)
        unset(_lb_version)
        unset(_lb_sha)
        unset(_lb_dirty)
    endif()
endmacro()
