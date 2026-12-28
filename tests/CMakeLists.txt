# Test registration (contract C7). Labels: unit, imported, oracle, parity,
# links, gslib_live, ui, stress.
set(GW_TEST_DATA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/data")
set(GW_ORACLE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/oracle")

gw_add_optional_subdirectory(contracts)         # lead: header-only contract test
if(GW_CONTRACTS_ONLY)
    return()
endif()
gw_add_optional_subdirectory(unit)              # per-library unit tests
gw_add_optional_subdirectory(imported)          # migrated source tests
gw_add_optional_subdirectory(oracle)            # WS2
gw_add_optional_subdirectory(parity)
gw_add_optional_subdirectory(links)             # WS8, WS12
gw_add_optional_subdirectory(apps)              # --self-test of the applications
gw_add_optional_subdirectory(buildsys)          # build.ninja / link retry checks (E45)
