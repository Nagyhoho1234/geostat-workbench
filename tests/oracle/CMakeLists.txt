# GSLIB oracle fixtures (WS2). See tests/oracle/README.md.
#
#   oracle_fixtures    (label oracle)     offline: manifest parses, every
#                                         fixture, .par and input matches its
#                                         SHA-256, outputs are well-formed
#   oracle_gslib_live  (label gslib_live) regenerates every case with the
#                                         GSLIB executables in
#                                         GW_GSLIB_RUNTIME_DIR and compares at
#                                         print precision; skipped (exit 77)
#                                         when that directory is empty
find_package(Python3 3.9 COMPONENTS Interpreter)
if(NOT Python3_Interpreter_FOUND)
    message(STATUS "[gw] oracle tests: no Python 3 interpreter, not registered")
    return()
endif()

set(_gw_oracle_tool "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/generate_gslib_oracle.py")
cmake_path(NORMAL_PATH _gw_oracle_tool)

add_test(NAME oracle_fixtures
         COMMAND "${Python3_EXECUTABLE}" "${_gw_oracle_tool}" check)
set_tests_properties(oracle_fixtures PROPERTIES LABELS oracle TIMEOUT 120)

# "--bin=" keeps an empty directory as an (empty) argument, so the tool can
# report a skip rather than a usage error.
add_test(NAME oracle_gslib_live
         COMMAND "${Python3_EXECUTABLE}" "${_gw_oracle_tool}" live
                 "--bin=${GW_GSLIB_RUNTIME_DIR}" --print-precision)
set_tests_properties(oracle_gslib_live PROPERTIES
    LABELS gslib_live
    SKIP_RETURN_CODE 77
    TIMEOUT 1800)
