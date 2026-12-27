# Contract check (wave 0): includes every contract header and instantiates
# every type. Owned by the lead.
gw_add_catch2_test(test_contracts_headers
    SOURCES test_contracts_headers.cpp
    DEPS gw_model gw_engines gw_gslib
    LABELS unit)
