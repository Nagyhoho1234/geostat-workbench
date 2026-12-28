# Build-system checks (E45 / E-P-9: intermittent LNK1235 on MSVC).
add_test(NAME test_gw_link_retry
    COMMAND "${CMAKE_COMMAND}"
            "-DRETRY_SCRIPT=${PROJECT_SOURCE_DIR}/cmake/gw_link_retry.cmake"
            "-DFAKE=${CMAKE_CURRENT_SOURCE_DIR}/fake_link.cmake"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/link_retry"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_link_retry.cmake")
set_tests_properties(test_gw_link_retry PROPERTIES LABELS unit)
if(CMAKE_GENERATOR MATCHES "Ninja" AND NOT CMAKE_GENERATOR MATCHES "Multi-Config")
    add_test(NAME test_gw_build_graph
        COMMAND "${CMAKE_COMMAND}" "-DNINJA_FILE=${CMAKE_BINARY_DIR}/build.ninja"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/check_build_graph.cmake")
    set_tests_properties(test_gw_build_graph PROPERTIES LABELS unit)
endif()
# The checker itself must flag a second writer, an unordered read and a copy.
add_test(NAME test_gw_build_graph_detects
    COMMAND "${CMAKE_COMMAND}" "-DNINJA_FILE=${CMAKE_CURRENT_SOURCE_DIR}/bad_graph.ninja"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_build_graph.cmake")
set_tests_properties(test_gw_build_graph_detects PROPERTIES LABELS unit
    PASS_REGULAR_EXPRESSION "lib/a.lib: written by more than one edge.*bin/t.exe: reads lib/b.lib without an input edge.*unexpected edge writing a .lib: build lib/copy.lib")
