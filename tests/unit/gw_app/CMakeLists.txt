# gw_app unit tests (wave 4, lead): grid builder, native operations as
# commands (declustering, normal score, back-transform, kriging with the
# std-dev convention, cross-validation), undo/redo and staleness, and the
# registry defaults (E-G-1).
if(NOT TARGET gw_app)
    return()
endif()
gw_add_catch2_test(test_gw_app
    SOURCES test_gw_app.cpp
    DEPS gw_app gw_engines gw_model
    LABELS "unit;gw_app")
