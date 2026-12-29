# test_gw_no_incremental_guard (E45): configures tests/buildsys/inc_guard three
# times with the build's compiler and generator.
#   ok      -> configures, /INCREMENTAL:NO in effect
#   option  -> GW_LINK_NO_INCREMENTAL=OFF fails with the LNK1235 message
#   target  -> target_link_options(/INCREMENTAL) fails, naming the target
function(run_case name expect_ok regex)
    set(bin "${WORK}/${name}")
    file(REMOVE_RECURSE "${bin}")
    set(extra "")
    if(name STREQUAL "option")
        set(extra -DGW_LINK_NO_INCREMENTAL=OFF)
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -S "${SRC}" -B "${bin}" -G "${GENERATOR}"
                "-DCMAKE_MAKE_PROGRAM=${MAKE_PROGRAM}" "-DCMAKE_CXX_COMPILER=${CXX}"
                "-DGW_CMAKE_DIR=${GW_CMAKE_DIR}" -DCMAKE_BUILD_TYPE=Debug
                "-DGUARD_CASE=${name}" ${extra}
        RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE out)
    if(expect_ok AND NOT rc EQUAL 0)
        message(FATAL_ERROR "case ${name}: configure failed (${rc}):\n${out}")
    endif()
    if(NOT expect_ok AND rc EQUAL 0)
        message(FATAL_ERROR "case ${name}: configure succeeded, the guard did not fire:\n${out}")
    endif()
    if(NOT out MATCHES "${regex}")
        message(FATAL_ERROR "case ${name}: output does not match '${regex}':\n${out}")
    endif()
    message(STATUS "case ${name}: ok")
endfunction()
run_case(ok     TRUE  "link with /INCREMENTAL:NO")
run_case(option FALSE "GW_LINK_NO_INCREMENTAL=OFF with link.exe 14\\.5.*LNK1235")
run_case(target FALSE "LNK1235.*target t LINK_OPTIONS = /INCREMENTAL")
file(REMOVE_RECURSE "${WORK}")
