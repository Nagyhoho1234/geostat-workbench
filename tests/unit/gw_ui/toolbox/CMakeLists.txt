# gw_ui toolbox tests (WS10): BoundFormWidget, run console, ToolboxPanel with
# a fake binder/orchestrator (toolbox_fakes.hpp). QtTest, offscreen.
if(NOT TARGET gw_ui)
    return()
endif()
foreach(_t test_bound_form_widget test_toolbox_panel)
    gw_add_qt_test(${_t} SOURCES ${_t}.cpp toolbox_fakes.hpp DEPS gw_ui LABELS "unit;ui")
    target_compile_definitions(${_t} PRIVATE GW_SCHEMAS_DIR="${GW_SCHEMAS_DIR}")
    if(WIN32)
        get_target_property(_qtcore_loc Qt6::Core IMPORTED_LOCATION_RELEASE)
        get_filename_component(_qtbin "${_qtcore_loc}" DIRECTORY)
        set_property(TEST ${_t} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_qtbin}")
    endif()
endforeach()
