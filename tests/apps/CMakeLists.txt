# Installation self-tests of the two applications (E-P-8):
#   GeostatWorkbench --self-test [project]   (offscreen, label ui)
#   gwb self-test                            (label unit)
# tools/package_smoke.ps1 runs the same commands on the unpacked ZIP.
# The result line is matched at the start of a line, not of the output: Qt's
# offscreen plugin on Linux prints "does not support propagateSizeHints()" first.

set(_gw_apps_qt_bin "")
if(WIN32 AND TARGET Qt6::Core)
    get_target_property(_gw_apps_qtcore Qt6::Core IMPORTED_LOCATION_RELEASE)
    if(NOT _gw_apps_qtcore)
        get_target_property(_gw_apps_qtcore Qt6::Core LOCATION)
    endif()
    get_filename_component(_gw_apps_qt_bin "${_gw_apps_qtcore}" DIRECTORY)
endif()

function(_gw_apps_env test)
    set_property(TEST ${test} APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    if(_gw_apps_qt_bin)
        set_property(TEST ${test} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_gw_apps_qt_bin}")
    endif()
endfunction()

if(TARGET gwb)
    add_test(NAME app_gwb_self_test COMMAND gwb self-test)
    set_tests_properties(app_gwb_self_test PROPERTIES LABELS "unit" PASS_REGULAR_EXPRESSION "(^|\n)gwb self-test: OK \\(")
    _gw_apps_env(app_gwb_self_test)
    # A missing schemas directory must fail with exit code 1.
    add_test(NAME app_gwb_self_test_no_schemas
             COMMAND gwb self-test --schemas "${CMAKE_CURRENT_BINARY_DIR}/no-such-schemas")
    set_tests_properties(app_gwb_self_test_no_schemas PROPERTIES LABELS "unit" WILL_FAIL TRUE)
    _gw_apps_env(app_gwb_self_test_no_schemas)
endif()

if(TARGET geostat-workbench)
    add_test(NAME app_gui_self_test COMMAND geostat-workbench --self-test)
    set_tests_properties(app_gui_self_test PROPERTIES LABELS "ui" TIMEOUT 120
        PASS_REGULAR_EXPRESSION "(^|\n)GeostatWorkbench self-test: OK \\(.*charts")
    _gw_apps_env(app_gui_self_test)
    add_test(NAME app_gui_self_test_bad_project
             COMMAND geostat-workbench --self-test "${CMAKE_CURRENT_BINARY_DIR}/no-such.gwproj")
    set_tests_properties(app_gui_self_test_bad_project PROPERTIES LABELS "ui" TIMEOUT 120 WILL_FAIL TRUE)
    _gw_apps_env(app_gui_self_test_bad_project)

    # With the packaged sample project; its generator is defined by
    # gw_install.cmake after tests/, hence the deferred check.
    # The call runs in the top-level directory: values of this directory are
    # passed as arguments.
    function(_gw_apps_add_project_test _qt_bin _work)
        if(NOT TARGET gw_make_sample_project)
            return()
        endif()
        set(_proj "${_work}/cluster-kt3d.gwproj")
        add_test(NAME app_gui_self_test_project_setup
                 COMMAND gw_make_sample_project "${CMAKE_SOURCE_DIR}/third_party/gslib/data/cluster.dat" "${_proj}")
        set_tests_properties(app_gui_self_test_project_setup PROPERTIES LABELS "ui" FIXTURES_SETUP gw_app_sample_project)
        add_test(NAME app_gui_self_test_project COMMAND geostat-workbench --self-test "${_proj}")
        set_tests_properties(app_gui_self_test_project PROPERTIES LABELS "ui" TIMEOUT 120
            FIXTURES_REQUIRED gw_app_sample_project
            PASS_REGULAR_EXPRESSION "(^|\n)GeostatWorkbench self-test: OK \\(.*project cluster-kt3d\\.gwproj: [1-9]")
        set_property(TEST app_gui_self_test_project APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        if(_qt_bin)
            set_property(TEST app_gui_self_test_project APPEND PROPERTY ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:${_qt_bin}")
        endif()
    endfunction()
    # EVAL: expand the arguments now, not when the deferred call runs.
    cmake_language(EVAL CODE "cmake_language(DEFER DIRECTORY [[${CMAKE_SOURCE_DIR}]] CALL _gw_apps_add_project_test [[${_gw_apps_qt_bin}]] [[${CMAKE_CURRENT_BINARY_DIR}/work]])")
endif()

# User-guide screenshots (E-D-1): gw_doc_screenshots writes them offscreen
# from the sample project into the build tree; a second test checks the PNGs.
# docs/dev/testing.md has the command that refreshes docs/user/images/.
if(TARGET gw_ui)
    add_subdirectory("${CMAKE_SOURCE_DIR}/tools/doc_screenshots" doc_screenshots)
    set(GW_DOC_SCREENSHOT_NAMES
        main-window studio-model studio-map krige-dialog chart-kriged-grid chart-location-map gslib-toolbox simulate-dialog view3d)
    function(_gw_apps_add_doc_screenshots _qt_bin _work _names _check)
        if(NOT TARGET gw_doc_screenshots OR NOT TARGET gw_make_sample_project)
            return()
        endif()
        add_test(NAME docs_screenshots
                 COMMAND gw_doc_screenshots "${_work}/doc_screenshots" "${_work}/cluster-kt3d.gwproj")
        set_tests_properties(docs_screenshots PROPERTIES LABELS "docs;ui" TIMEOUT 600
            FIXTURES_REQUIRED gw_app_sample_project FIXTURES_SETUP gw_doc_screenshots
            PASS_REGULAR_EXPRESSION "gw_doc_screenshots: OK")
        set_property(TEST docs_screenshots APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        if(_qt_bin)
            set_property(TEST docs_screenshots APPEND PROPERTY ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:${_qt_bin}")
        endif()
        add_test(NAME docs_screenshots_check
                 COMMAND "${CMAKE_COMMAND}" "-DDIR=${_work}/doc_screenshots" "-DNAMES=${_names}" -P "${_check}")
        set_tests_properties(docs_screenshots_check PROPERTIES LABELS "docs" FIXTURES_REQUIRED gw_doc_screenshots)
    endfunction()
    string(REPLACE ";" "," _gw_doc_names "${GW_DOC_SCREENSHOT_NAMES}")
    cmake_language(EVAL CODE "cmake_language(DEFER DIRECTORY [[${CMAKE_SOURCE_DIR}]] CALL _gw_apps_add_doc_screenshots [[${_gw_apps_qt_bin}]] [[${CMAKE_CURRENT_BINARY_DIR}/work]] [[${_gw_doc_names}]] [[${CMAKE_SOURCE_DIR}/tools/doc_screenshots/check_pngs.cmake]])")
endif()

# LICENSES/Qt/THIRD-PARTY-ATTRIBUTIONS.txt is up to date with the Qt SBOMs of
# the Qt used for the build, and every SPDX id it uses has a text (E-P-5).
find_package(Python3 3.9 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND AND DEFINED QT6_INSTALL_PREFIX AND EXISTS "${QT6_INSTALL_PREFIX}/sbom")
    add_test(NAME licenses_qt_attributions_current
             COMMAND Python3::Interpreter "${CMAKE_SOURCE_DIR}/tools/qt_attributions.py"
                     --qt-dir "${QT6_INSTALL_PREFIX}" --qt-version "${Qt6_VERSION}" --check)
    set_tests_properties(licenses_qt_attributions_current PROPERTIES LABELS "unit")
endif()
