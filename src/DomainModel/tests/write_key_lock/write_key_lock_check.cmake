# Copyright (c) 2026 Mark Liversedge (liversedge@gmail.com)
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.
#
# This program is distributed in the hope that it will be useful, but WITHOUT
# ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
# FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
# more details.
#
# You should have received a copy of the GNU General Public License along
# with this program; if not, write to the Free Software Foundation, Inc., 51
# Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA

# write_key_lock_test (the shot-ownership plan's phase 3b; src/DomainModel/write_keys.h): proves the write keys lock.
# Builds each case target (wk_case_0 .. wk_case_7: cases.cpp, one WK_CASE each) in this tree, one after another:
# case 0, the control, must compile; every other case must FAIL to compile, and its compiler output must name the
# reason the case is for, so a case that fails for another reason (a missing include, a typo) fails this test.
#   cmake -DTREE=<build tree> [-DCONFIG=<config>] -P write_key_lock_check.cmake
if(NOT TREE)
    message(FATAL_ERROR "write_key_lock_check: -DTREE=<build tree> is required")
endif()
set(_config_args "")
if(CONFIG)
    set(_config_args --config "${CONFIG}")
endif()

# Each failing case: two patterns its output must both match (clang, GCC and MSVC wordings).
set(_private "private|C2248")
set(_want_1a "${_private}")
set(_want_1b "WriteKey<pinpoint::Shot>|Owner = pinpoint::Shot")
set(_want_2a "${_private}")
set(_want_2b "WriteKey<pinpoint::Session>|Owner = pinpoint::Session")
set(_want_3a "${_private}")
set(_want_3b "WriteKey<pinpoint::Athlete>|Owner = pinpoint::Athlete")
set(_want_4a "${_private}")
set(_want_4b "WriteKey<pinpoint::Rig>|Owner = pinpoint::Rig")
set(_want_5a "conver|C2664")
set(_want_5b "WriteKey<pinpoint::Session>|WriteKey<Session>|SessionWriteKey")
set(_want_6a "write keys are for tests only")
set(_want_6b "write keys are for tests only")
set(_want_7a "the migration write key is for the four migration files only")
set(_want_7b "${_want_7a}")

set(_failed 0)
foreach(n RANGE 0 7)
    execute_process(COMMAND "${CMAKE_COMMAND}" --build "${TREE}" --target wk_case_${n} ${_config_args}
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE out)
    if(n EQUAL 0)
        if(rc EQUAL 0)
            message(STATUS "PASS case 0: the control compiles (every write with a key made the legal way)")
        else()
            message(STATUS "FAIL case 0: the control did not compile:\n${out}")
            math(EXPR _failed "${_failed} + 1")
        endif()
        continue()
    endif()
    if(rc EQUAL 0)
        message(STATUS "FAIL case ${n}: it compiled, and must not")
        math(EXPR _failed "${_failed} + 1")
    elseif(out MATCHES "${_want_${n}a}" AND out MATCHES "${_want_${n}b}")
        string(REGEX MATCH "[^\n]*(error|C2248|C2664|#error)[^\n]*" _line "${out}")
        message(STATUS "PASS case ${n}: refused - ${_line}")
    else()
        message(STATUS "FAIL case ${n}: it failed, but not for its reason (wanted '${_want_${n}a}' and '${_want_${n}b}'):\n${out}")
        math(EXPR _failed "${_failed} + 1")
    endif()
endforeach()
if(_failed GREATER 0)
    message(FATAL_ERROR "write_key_lock_test: ${_failed} case(s) failed")
endif()
message(STATUS "write_key_lock_test: all 8 cases as expected")
