# Library registration, in dependency order (contract C7). Each directory is
# built once its owner adds a CMakeLists.txt.
add_subdirectory(imported)

gw_add_optional_subdirectory(gw_model)     # WS6 + WS5 (contracts C1-C3, C6)
gw_add_optional_subdirectory(gw_engines)   # WS4, WS7a (contract C4)
if(NOT GW_CONTRACTS_ONLY)
    gw_add_optional_subdirectory(gw_estim) # WS7b, WS11
endif()
gw_add_optional_subdirectory(gw_gslib)     # WS8 (contract C5)
if(NOT GW_CONTRACTS_ONLY)
    gw_add_optional_subdirectory(gw_app)   # lead: register_all_services (contracts-v3)
endif()
if(GW_BUILD_GUI)
    gw_add_optional_subdirectory(gw_ui)    # WS9, WS10, WS12
endif()
