# swinglab_run_cli_test — THE --out GUARD ON THE REAL BINARY (the shot-ownership plan's phase 3, audit N7). Before phase 3,
# `swinglab_run <swing> --out <swing>` rewrote the swing's own document into its folder and then removed it, so the shot
# lost its document. Now an --out that is a swing folder, or inside one, is refused before anything runs: exit 1, a
# "refused" line, and the swing's document byte for byte as it was. A folder that is not a shot is refused too.
#   cmake -DTOOL=<swinglab_run> -DFIXTURE=<a swing.json> -DWORK=<scratch folder> -P swinglab_run_cli_check.cmake
file(REMOVE_RECURSE "${WORK}")
set(SWING "${WORK}/lib/Golfer/2026-01-01_Golfer_Wrist_01/swing_0001")
file(MAKE_DIRECTORY "${SWING}")
file(COPY "${FIXTURE}" DESTINATION "${SWING}")
file(SHA256 "${SWING}/swing.json" BEFORE)
set(FAILS 0)
foreach(OUT "${SWING}" "${SWING}/out")
    execute_process(COMMAND "${TOOL}" "${SWING}" --out "${OUT}" RESULT_VARIABLE RC ERROR_VARIABLE ERR OUTPUT_VARIABLE STDOUT)
    file(SHA256 "${SWING}/swing.json" AFTER)
    if(RC EQUAL 0 OR NOT ERR MATCHES "refused" OR NOT AFTER STREQUAL BEFORE OR EXISTS "${SWING}/result.json"
       OR EXISTS "${SWING}/swing.ppsw" OR EXISTS "${SWING}/out")
        message(SEND_ERROR "[FAIL] --out ${OUT}: rc=${RC}, document unchanged=${AFTER} vs ${BEFORE}; ${ERR}")
        math(EXPR FAILS "${FAILS} + 1")
    else()
        message(STATUS "[PASS] --out ${OUT} (the swing folder or inside it) is refused and the swing's document is untouched")
    endif()
endforeach()
execute_process(COMMAND "${TOOL}" "${WORK}/lib/Golfer/2026-01-01_Golfer_Wrist_01" --out "${WORK}/run" RESULT_VARIABLE RC ERROR_VARIABLE ERR)
if(RC EQUAL 0 OR NOT ERR MATCHES "not a swing folder")
    message(SEND_ERROR "[FAIL] a session folder handed as the swing: rc=${RC}; ${ERR}")
    math(EXPR FAILS "${FAILS} + 1")
else()
    message(STATUS "[PASS] a folder that is not a shot is refused, and says so")
endif()
file(REMOVE_RECURSE "${WORK}")
if(FAILS GREATER 0)
    message(FATAL_ERROR "FAIL (${FAILS})")
endif()
message(STATUS "PASS")
