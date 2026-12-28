# Native-vs-GSLIB parity tests (label "parity").
gw_add_optional_subdirectory(kriging)   # WS7b: native.krige3d vs kt3d / kb2d oracle fixtures
gw_add_optional_subdirectory(sim)       # WS11: native simulation ensembles
gw_add_optional_subdirectory(surfer)    # validation (wave 4): Workbench 2D kriging vs stored Surfer grids
