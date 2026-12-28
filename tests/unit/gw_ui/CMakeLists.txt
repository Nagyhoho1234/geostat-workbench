# gw_ui unit/UI tests (QtTest, offscreen, label "ui"). Each subdirectory is
# owned by the stream that owns the matching libs/gw_ui/src/<area>/:
#   shell, vario: WS9    toolbox, charts: WS10
if(NOT TARGET gw_ui)
    return()
endif()

# Qt runtime DLLs for test executables on Windows (shared by every subdirectory).
set(GW_UI_QT_BIN_DIR "")
if(WIN32 AND TARGET Qt6::Core)
    get_target_property(_gw_ui_qtcore Qt6::Core IMPORTED_LOCATION_RELEASE)
    if(NOT _gw_ui_qtcore)
        get_target_property(_gw_ui_qtcore Qt6::Core LOCATION)
    endif()
    get_filename_component(GW_UI_QT_BIN_DIR "${_gw_ui_qtcore}" DIRECTORY)
endif()
get_filename_component(GW_UI_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)

# gw_ui_add_test(<name> SOURCES ... [DEPS ...]): QtTest executable linked
# against gw_ui, label "ui", offscreen platform, Qt on PATH, GW_REPO_ROOT and
# GW_TEST_WORK_DIR defined.
function(gw_ui_add_test name)
    cmake_parse_arguments(ARG "" "" "SOURCES;DEPS" ${ARGN})
    gw_add_qt_test(${name} SOURCES ${ARG_SOURCES} DEPS gw_ui ${ARG_DEPS} LABELS ui)
    if(NOT TARGET ${name})
        return()
    endif()
    target_compile_definitions(${name} PRIVATE
        GW_REPO_ROOT="${GW_UI_REPO_ROOT}"
        GW_TEST_WORK_DIR="${CMAKE_CURRENT_BINARY_DIR}/work")
    if(GW_UI_QT_BIN_DIR)
        set_property(TEST ${name} APPEND PROPERTY ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${GW_UI_QT_BIN_DIR}")
    endif()
endfunction()

gw_add_optional_subdirectory(shell)     # WS9
gw_add_optional_subdirectory(vario)     # WS9
gw_add_optional_subdirectory(toolbox)   # WS10
gw_add_optional_subdirectory(charts)    # WS10
gw_add_optional_subdirectory(i2)        # lead (I2): GUI links + cluster.dat workflow
gw_add_optional_subdirectory(checks)    # WS12
gw_add_optional_subdirectory(view3d)    # WS12
gw_add_optional_subdirectory(i3)        # lead (I3): Simulate/Postsim dialogs, tree hooks, native-SGSIM workflow
gw_add_optional_subdirectory(w4)        # wave 4: Data menu dialogs, std-dev convention, GSLIB folder setting
gw_add_optional_subdirectory(rerun)     # decision round: re-run of stale results, GSLIB binding options
gw_add_optional_subdirectory(griddata)  # leftovers: Grid data… dialog (gs.idw, gs.rbf, …; E-G-10)
gw_add_optional_subdirectory(krige)     # leftovers: Krige runner on the gw_app steps (M7), drift types (M10)
gw_add_optional_subdirectory(dec)       # m7 decisions: CSV import, CrossValidation view
gw_add_optional_subdirectory(imp)       # leftovers: vector/grid import, properties panel (M3)
