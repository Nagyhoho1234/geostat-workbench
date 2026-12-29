# Linker launcher (E45 / E-P-9): runs the link command given after `--` and
# repeats it when MSVC link.exe fails with LNK1235 ("corrupt or invalid COFF
# symbol table"). That error shows up intermittently under heavy machine load
# on static libraries that are valid and unchanged (the same file links before
# and after; no second writer exists in build.ninja), so one more attempt is
# the remedy. Every other failure is passed through unchanged. Every retry is
# also appended to GW_LINK_RETRY_LOG (default: gw_link_retry.log in the working
# directory, i.e. the build tree) as "<time> <target> <LNK1235 line>", so an
# empty log over many builds shows that the retry was not needed.
#
#   cmake [-DGW_LINK_RETRIES=<n>] [-DGW_LINK_RETRY_LOG=<file>]
#         -P gw_link_retry.cmake -- <command> [args...]
cmake_minimum_required(VERSION 3.28)

set(_cmd "")
set(_seen_sep FALSE)
math(EXPR _last "${CMAKE_ARGC} - 1")
foreach(_i RANGE 1 ${_last})
    if(_seen_sep)
        list(APPEND _cmd "${CMAKE_ARGV${_i}}")
    elseif(CMAKE_ARGV${_i} STREQUAL "--")
        set(_seen_sep TRUE)
    endif()
endforeach()
if(NOT _cmd)
    message(FATAL_ERROR "gw_link_retry: no command after --")
endif()
if(NOT DEFINED GW_LINK_RETRIES)
    set(GW_LINK_RETRIES 2)
endif()
if(NOT DEFINED GW_LINK_RETRY_LOG)
    set(GW_LINK_RETRY_LOG "${CMAKE_CURRENT_BINARY_DIR}/gw_link_retry.log")
endif()
set(_target "")
foreach(_a IN LISTS _cmd)
    if(_a MATCHES "^[/-][Oo][Uu][Tt]:(.+)$")
        set(_target "${CMAKE_MATCH_1}")
    endif()
endforeach()

set(_attempt 0)
while(TRUE)
    execute_process(COMMAND ${_cmd} RESULT_VARIABLE _rc
                    OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
    if(_rc EQUAL 0 OR NOT _out MATCHES "LNK1235" OR _attempt GREATER_EQUAL GW_LINK_RETRIES)
        break()
    endif()
    math(EXPR _attempt "${_attempt} + 1")
    string(REGEX MATCH "[^\r\n]*LNK1235[^\r\n]*" _line "${_out}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E echo
        "gw_link_retry: transient '${_line}', retry ${_attempt}/${GW_LINK_RETRIES} (E45)")
    string(TIMESTAMP _now "%Y-%m-%dT%H:%M:%S")
    file(APPEND "${GW_LINK_RETRY_LOG}"
        "${_now} ${_target} retry ${_attempt}/${GW_LINK_RETRIES}: ${_line}\n")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1)
endwhile()

if(NOT _out STREQUAL "")
    # Pass the tool output through on stdout (as Ninja shows it).
    string(RANDOM LENGTH 12 _tag)
    set(_tmp "${CMAKE_CURRENT_BINARY_DIR}/.gw_link_retry_${_tag}.txt")
    file(WRITE "${_tmp}" "${_out}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E cat "${_tmp}")
    file(REMOVE "${_tmp}")
endif()
if(NOT _rc EQUAL 0)
    if(_rc MATCHES "^[0-9]+$" AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.29)
        cmake_language(EXIT ${_rc})
    endif()
    message(FATAL_ERROR "gw_link_retry: link command failed (${_rc})")
endif()
