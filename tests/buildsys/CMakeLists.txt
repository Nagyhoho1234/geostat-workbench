# Build-system checks (E45: link.exe 14.52 reports LNK1235 on valid libraries
# in incremental relinks; executables and DLLs link with /INCREMENTAL:NO).
if(CMAKE_GENERATOR MATCHES "Ninja" AND NOT CMAKE_GENERATOR MATCHES "Multi-Config")
    # One writer per static library, every link ordered after its libraries,
    # and (MSVC) /INCREMENTAL:NO on every executable and DLL link edge.
    set(_gw_require_no_incremental OFF)
    if(MSVC AND GW_LINK_NO_INCREMENTAL)
        set(_gw_require_no_incremental ON)
    endif()
    add_test(NAME test_gw_build_graph
        COMMAND "${CMAKE_COMMAND}" "-DNINJA_FILE=${CMAKE_BINARY_DIR}/build.ninja"
                "-DREQUIRE_NO_INCREMENTAL=${_gw_require_no_incremental}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/check_build_graph.cmake")
    set_tests_properties(test_gw_build_graph PROPERTIES LABELS unit)
endif()
# The checker itself must flag a second writer, an unordered read, a copy and
# an incremental link.
add_test(NAME test_gw_build_graph_detects
    COMMAND "${CMAKE_COMMAND}" "-DNINJA_FILE=${CMAKE_CURRENT_SOURCE_DIR}/bad_graph.ninja"
            -DREQUIRE_NO_INCREMENTAL=ON
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_build_graph.cmake")
set_tests_properties(test_gw_build_graph_detects PROPERTIES LABELS unit
    PASS_REGULAR_EXPRESSION "lib/a.lib: written by more than one edge.*bin/t.exe: reads lib/b.lib without an input edge.*unexpected edge writing a .lib: build lib/copy.lib.*bin/t.exe: LINK_FLAGS without /INCREMENTAL:NO")
# The configure-time guard (cmake/gw_helpers.cmake) must refuse incremental
# linking on a 14.5x linker: GW_LINK_NO_INCREMENTAL=OFF, and /INCREMENTAL in a
# target's LINK_OPTIONS.
if(MSVC AND GW_MSVC_LINKER_HAS_LNK1235_BUG AND CMAKE_GENERATOR MATCHES "Ninja")
    add_test(NAME test_gw_no_incremental_guard
        COMMAND "${CMAKE_COMMAND}"
                "-DSRC=${CMAKE_CURRENT_SOURCE_DIR}/inc_guard"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/inc_guard"
                "-DGW_CMAKE_DIR=${PROJECT_SOURCE_DIR}/cmake"
                "-DGENERATOR=${CMAKE_GENERATOR}"
                "-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
                "-DCXX=${CMAKE_CXX_COMPILER}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/check_incremental_guard.cmake")
    set_tests_properties(test_gw_no_incremental_guard PROPERTIES LABELS unit)
endif()
