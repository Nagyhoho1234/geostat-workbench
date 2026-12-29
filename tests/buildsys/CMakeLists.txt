# Build-system checks (E45 / E-P-9: intermittent LNK1235 on MSVC).
add_test(NAME test_gw_link_retry
    COMMAND "${CMAKE_COMMAND}"
            "-DRETRY_SCRIPT=${PROJECT_SOURCE_DIR}/cmake/gw_link_retry.cmake"
            "-DFAKE=${CMAKE_CURRENT_SOURCE_DIR}/fake_link.cmake"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/link_retry"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_link_retry.cmake")
set_tests_properties(test_gw_link_retry PROPERTIES LABELS unit)
if(CMAKE_GENERATOR MATCHES "Ninja" AND NOT CMAKE_GENERATOR MATCHES "Multi-Config")
    # MSVC: every static-library rule must delete the old .lib first (E45).
    # MSVC: executables and DLLs must link with /INCREMENTAL:NO (E45).
    set(_gw_require_lib_delete OFF)
    set(_gw_require_no_incremental OFF)
    if(MSVC AND GW_LIB_DELETE_FIRST)
        set(_gw_require_lib_delete ON)
    endif()
    if(MSVC AND GW_LINK_NO_INCREMENTAL)
        set(_gw_require_no_incremental ON)
    endif()
    add_test(NAME test_gw_build_graph
        COMMAND "${CMAKE_COMMAND}" "-DNINJA_FILE=${CMAKE_BINARY_DIR}/build.ninja"
                "-DREQUIRE_LIB_DELETE=${_gw_require_lib_delete}"
                "-DREQUIRE_NO_INCREMENTAL=${_gw_require_no_incremental}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/check_build_graph.cmake")
    set_tests_properties(test_gw_build_graph PROPERTIES LABELS unit)
endif()
# The checker itself must flag a second writer, an unordered read, a copy, an
# archive rule that does not delete the old .lib first and an incremental link.
add_test(NAME test_gw_build_graph_detects
    COMMAND "${CMAKE_COMMAND}" "-DNINJA_FILE=${CMAKE_CURRENT_SOURCE_DIR}/bad_graph.ninja"
            -DREQUIRE_LIB_DELETE=ON -DREQUIRE_NO_INCREMENTAL=ON "-DRULES_FILE=${CMAKE_CURRENT_SOURCE_DIR}/bad_rules.ninja"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_build_graph.cmake")
set_tests_properties(test_gw_build_graph_detects PROPERTIES LABELS unit
    PASS_REGULAR_EXPRESSION "lib/a.lib: written by more than one edge.*bin/t.exe: reads lib/b.lib without an input edge.*unexpected edge writing a .lib: build lib/copy.lib.*CXX_STATIC_LIBRARY_LINKER__a_Release: archiver runs without deleting.*bin/t.exe: LINK_FLAGS without /INCREMENTAL:NO")
