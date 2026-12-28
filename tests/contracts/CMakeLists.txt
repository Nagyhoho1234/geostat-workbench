# Contract check (wave 0): includes every contract header and instantiates
# every type. Owned by the lead.
gw_add_catch2_test(test_contracts_headers
    SOURCES test_contracts_headers.cpp
    DEPS gw_model gw_engines gw_gslib
    LABELS unit)

# contracts-v3 (I2): additive changes; needs the app-level registration.
if(TARGET gw_app)
    gw_add_catch2_test(test_contracts_v3
        SOURCES test_contracts_v3.cpp
        DEPS gw_app gw_model gw_engines
        LABELS unit)
endif()
