# test_gw_link_retry (E45): cmake/gw_link_retry.cmake retries LNK1235 only.
#   cmake -DRETRY_SCRIPT=... -DFAKE=... -DWORK=... -P check_link_retry.cmake
file(MAKE_DIRECTORY "${WORK}")
# The exact MSVC codes (1235, 1120) come through only with CMake >= 3.29
# (cmake_language(EXIT)) and on Windows; POSIX exit statuses are 8 bits, and an
# older CMake exits with 1. Elsewhere a failing case must just fail.
function(run_case name fail_times fail_code expect_rc expect_count expect_re)
    if(NOT expect_rc EQUAL 0)
        if(CMAKE_VERSION VERSION_LESS 3.29)
            set(expect_rc 1)
        elseif(NOT CMAKE_HOST_WIN32)
            math(EXPR expect_rc "${expect_rc} % 256")
        endif()
    endif()
    set(counter "${WORK}/${name}.count")
    file(REMOVE "${counter}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -P "${RETRY_SCRIPT}" --
                "${CMAKE_COMMAND}" -DCOUNTER_FILE=${counter} -DFAIL_TIMES=${fail_times}
                -DFAIL_CODE=${fail_code} -P "${FAKE}"
        RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    file(READ "${counter}" n)
    if(NOT rc STREQUAL "${expect_rc}" OR NOT n EQUAL expect_count OR NOT out MATCHES "${expect_re}")
        message(FATAL_ERROR "case ${name}: rc=${rc} (want ${expect_rc}) runs=${n} (want ${expect_count})\nstdout:\n${out}\nstderr:\n${err}")
    endif()
    message(STATUS "case ${name}: ok (rc=${rc}, runs=${n})")
endfunction()
run_case(pass       0 lnk1235 0    1 "fake link ok")
run_case(retry_once 1 lnk1235 0    2 "retry 1/2.*fake link ok")
run_case(gives_up   5 lnk1235 1235 3 "retry 2/2.*LNK1235")
run_case(other      0 other   1120 1 "LNK2019")
