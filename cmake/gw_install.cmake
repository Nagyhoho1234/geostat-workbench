# =============================================================================
#  gw_install.cmake — install rules and CPack packaging (WS1, plan §6.3)
# =============================================================================
#  Package layout (Windows; the code looks for schemas and GSLIB next to the
#  executable, PROJ/GDAL look for their data in <exe dir>/../share; Linux:
#  see "Linux" below):
#
#    bin/GeostatWorkbench.exe, bin/gwb.exe     applications
#    bin/*.dll, bin/<qt plugin dirs>/          vcpkg runtime DLLs, Qt (windeployqt),
#                                              MSVC runtime (app-local)
#    bin/gslib/*.exe, gslib_build.json         the 49 GSLIB programs (E17: <app>/gslib)
#    bin/schemas/                              operation schemas (default_schemas_dir)
#    share/proj/, share/gdal/                  PROJ and GDAL data
#    samples/gslib, samples/variowin,          sample data and a ready project
#    samples/cluster-kt3d.gwproj
#    licenses/, THIRD-PARTY-NOTICES.txt        every component licence (generated)
#    README.txt
#
#  Linux (tar.gz): bin/geostat-workbench, bin/gwb, bin/gslib/<programs>,
#  bin/schemas, bin/qt.conf; lib/ the Qt libraries of the build's Qt and
#  plugins/ its plugins (Qt's deployment script; RPATH $ORIGIN/../lib).
#  GDAL, PROJ (and its data), GEOS, libzip, SQLite and libgfortran come from
#  the system (docs/dev/linux.md lists the packages).
#
#  macOS (tar.gz): GeostatWorkbench.app with Contents/MacOS/{GeostatWorkbench,
#  gwb, gslib/, schemas/} (the code looks for schemas and GSLIB next to the
#  executable), Contents/Frameworks the Qt frameworks, Contents/PlugIns the Qt
#  plugins, Contents/Resources/qt.conf (packaging/macos_deploy_qt.cmake);
#  samples/, licenses/, THIRD-PARTY-NOTICES.txt and README.txt next to the .app.
#  GDAL, PROJ (and its data), GEOS, libzip, HDF5, GMP and libgfortran come from
#  Homebrew (docs/dev/macos.md).
#
#  cmake --install <build> --prefix <dir>       staged install
#  cmake --build <build> --target package       ZIP (+ NSIS / WiX when found); Linux: TGZ
# =============================================================================
include_guard(GLOBAL)

option(GW_INSTALL "Add install rules and CPack packaging" ON)
if(NOT GW_INSTALL OR GW_CONTRACTS_ONLY)
    return()
endif()

set(GW_INSTALL_BINDIR bin)
set(GW_INSTALL_GSLIBDIR bin/gslib)
set(GW_INSTALL_SCHEMADIR bin/schemas)
if(APPLE)
    set(GW_MACOS_BUNDLE "GeostatWorkbench.app")
    set(GW_INSTALL_BINDIR "${GW_MACOS_BUNDLE}/Contents/MacOS")
    set(GW_INSTALL_GSLIBDIR "${GW_INSTALL_BINDIR}/gslib")
    set(GW_INSTALL_SCHEMADIR "${GW_INSTALL_BINDIR}/schemas")
endif()

# ---- sample project (built in the build tree) ------------------------------------
add_subdirectory("${CMAKE_SOURCE_DIR}/packaging/sample_project" "${CMAKE_BINARY_DIR}/packaging/sample_project")

# ---- applications and their runtime DLLs ----------------------------------------------
set(_gw_apps "")
foreach(_t IN ITEMS geostat-workbench gwb)
    if(TARGET ${_t})
        list(APPEND _gw_apps ${_t})
    endif()
endforeach()
if(NOT _gw_apps)
    message(STATUS "[gw] install: no applications configured, packaging skipped")
    return()
endif()

if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
    set(GW_VCPKG_TRIPLET_DIR "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
else()
    set(GW_VCPKG_TRIPLET_DIR "")
endif()

if(WIN32)
    install(TARGETS ${_gw_apps} RUNTIME_DEPENDENCY_SET gw_runtime_deps RUNTIME DESTINATION ${GW_INSTALL_BINDIR})
    # Qt DLLs are left to windeployqt (it also deploys their plugins); system
    # DLLs stay on the system. Everything else (GDAL, PROJ, GEOS, GMP, ... and
    # their transitive imports) comes from the vcpkg tree.
    install(RUNTIME_DEPENDENCY_SET gw_runtime_deps
        DESTINATION ${GW_INSTALL_BINDIR}
        PRE_EXCLUDE_REGEXES "^api-ms-" "^ext-ms-" "^[Qq]t6"
        POST_EXCLUDE_REGEXES "[/\\\\][Ss][Yy][Ss][Tt][Ee][Mm]32[/\\\\]" "[/\\\\][Ww][Ii][Nn][Dd][Oo][Ww][Ss][/\\\\]"
        DIRECTORIES "${GW_VCPKG_TRIPLET_DIR}/bin")

    # MSVC runtime, app-local, so the ZIP runs without the VC++ redistributable.
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION ${GW_INSTALL_BINDIR})
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_NO_WARNINGS ON)
    include(InstallRequiredSystemLibraries)

    # Qt: windeployqt on the installed executables.
    set(GW_WINDEPLOYQT "" CACHE FILEPATH "windeployqt executable (default: next to the Qt used for the build)")
    if(NOT GW_WINDEPLOYQT)
        if(TARGET Qt6::windeployqt)
            get_target_property(GW_WINDEPLOYQT Qt6::windeployqt IMPORTED_LOCATION)
        elseif(DEFINED QT6_INSTALL_PREFIX)
            set(GW_WINDEPLOYQT "${QT6_INSTALL_PREFIX}/bin/windeployqt.exe")
        endif()
    endif()
    if(GW_WINDEPLOYQT AND EXISTS "${GW_WINDEPLOYQT}")
        set(_gw_deploy_files "")
        foreach(_t IN LISTS _gw_apps)
            list(APPEND _gw_deploy_files "\${_gw_bin}/$<TARGET_FILE_NAME:${_t}>")
        endforeach()
        list(JOIN _gw_deploy_files "\" \"" _gw_deploy_args)
        install(CODE "
            set(_gw_bin \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${GW_INSTALL_BINDIR}\")
            message(STATUS \"[gw] windeployqt -> \${_gw_bin}\")
            execute_process(
                COMMAND \"${GW_WINDEPLOYQT}\" --release --no-translations --no-system-d3d-compiler --no-system-dxc-compiler
                        --no-opengl-sw --no-compiler-runtime --verbose 0 --dir \"\${_gw_bin}\" \"${_gw_deploy_args}\"
                RESULT_VARIABLE _gw_rc)
            if(NOT _gw_rc EQUAL 0)
                message(FATAL_ERROR \"windeployqt failed (\${_gw_rc})\")
            endif()")
        # The offscreen platform plugin, for headless use (gwb, smoke tests,
        # QT_QPA_PLATFORM=offscreen); windeployqt deploys only qwindows.
        if(DEFINED QT6_INSTALL_PREFIX AND EXISTS "${QT6_INSTALL_PREFIX}/plugins/platforms/qoffscreen.dll")
            install(FILES "${QT6_INSTALL_PREFIX}/plugins/platforms/qoffscreen.dll"
                DESTINATION ${GW_INSTALL_BINDIR}/platforms)
        endif()
    else()
        message(WARNING "[gw] install: windeployqt not found; the package will lack the Qt runtime")
    endif()
else()
    # Linux: Qt from the package (lib/, plugins/), everything else from the
    # system. (macOS: Qt into the .app, everything else from Homebrew; below.) Qt's deployment script copies the Qt libraries the applications
    # load, their plugins and a qt.conf; it leaves system libraries alone.
    # The deployment script finds the Qt libraries through the RPATH of the
    # installed executables, so they keep the build's Qt lib directory until
    # the script has run; then the RPATH is set to $ORIGIN/../lib alone.
    set(GW_INSTALL_LIBDIR lib)
    set(_gw_qt_libdir "")
    if(DEFINED QT6_INSTALL_PREFIX AND DEFINED QT6_INSTALL_LIBS)
        set(_gw_qt_libdir "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_LIBS}")
    endif()
    if(APPLE)
        set_target_properties(${_gw_apps} PROPERTIES INSTALL_RPATH "@executable_path/../Frameworks")
    else()
        set_target_properties(${_gw_apps} PROPERTIES INSTALL_RPATH "$ORIGIN/../${GW_INSTALL_LIBDIR};${_gw_qt_libdir}")
    endif()
    install(TARGETS ${_gw_apps} BUNDLE DESTINATION . RUNTIME DESTINATION ${GW_INSTALL_BINDIR})
    if(APPLE)
        # Qt into the bundle; everything else stays with Homebrew (see the script).
        set(_gw_mac_exes "")
        foreach(_t IN LISTS _gw_apps)
            list(APPEND _gw_mac_exes "$<TARGET_FILE_NAME:${_t}>")
        endforeach()
        set(_gw_mac_plugins
            platforms/libqcocoa.dylib platforms/libqoffscreen.dylib styles/libqmacstyle.dylib
            imageformats/libqgif.dylib imageformats/libqico.dylib imageformats/libqjpeg.dylib
            imageformats/libqsvg.dylib iconengines/libqsvgicon.dylib)
        install(CODE "
            set(GW_BUNDLE \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${GW_MACOS_BUNDLE}\")
            set(GW_QT_DIR \"${QT6_INSTALL_PREFIX}\")
            set(GW_QT_PLUGINS \"${_gw_mac_plugins}\")
            set(GW_EXECUTABLES \"${_gw_mac_exes}\")
            include(\"${CMAKE_SOURCE_DIR}/packaging/macos_deploy_qt.cmake\")")
    elseif(COMMAND qt_generate_deploy_script)
        list(GET _gw_apps 0 _gw_main)
        set(_gw_more "")
        foreach(_t IN LISTS _gw_apps)
            if(NOT _t STREQUAL _gw_main)
                string(APPEND _gw_more " \"${GW_INSTALL_BINDIR}/$<TARGET_FILE_NAME:${_t}>\"")
            endif()
        endforeach()
        set(_gw_more_arg "")
        if(_gw_more)
            set(_gw_more_arg "ADDITIONAL_EXECUTABLES ${_gw_more}")
        endif()
        qt_generate_deploy_script(TARGET ${_gw_main} OUTPUT_SCRIPT _gw_qt_deploy CONTENT "
qt_deploy_runtime_dependencies(
    EXECUTABLE \"${GW_INSTALL_BINDIR}/$<TARGET_FILE_NAME:${_gw_main}>\"
    ${_gw_more_arg}
    BIN_DIR ${GW_INSTALL_BINDIR}
    LIB_DIR ${GW_INSTALL_LIBDIR}
    GENERATE_QT_CONF
    NO_TRANSLATIONS)")
        # Besides the default xcb platform: offscreen (headless use, smoke tests,
        # QT_QPA_PLATFORM=offscreen, as qoffscreen.dll on Windows) and the
        # compose/ibus input contexts (dead keys, input methods).
        set(_gw_extra_plugins "")
        foreach(_p IN ITEMS QOffscreenIntegrationPlugin QComposePlatformInputContextPlugin
                            QIbusPlatformInputContextPlugin)
            if(TARGET Qt6::${_p})
                list(APPEND _gw_extra_plugins Qt6::${_p})
            endif()
        endforeach()
        if(_gw_extra_plugins)
            qt_import_plugins(${_gw_main} INCLUDE ${_gw_extra_plugins})
        endif()
        # The plugin list of the script (<target>-plugins.cmake) is written when
        # the target is finalized; plain add_executable targets are finalized here.
        qt_finalize_target(${_gw_main})
        install(SCRIPT "${_gw_qt_deploy}")
        foreach(_t IN LISTS _gw_apps)
            install(CODE "file(RPATH_SET FILE \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${GW_INSTALL_BINDIR}/$<TARGET_FILE_NAME:${_t}>\"
                                   NEW_RPATH \"\$ORIGIN/../${GW_INSTALL_LIBDIR}\")")
        endforeach()
    else()
        message(WARNING "[gw] install: qt_generate_deploy_script unavailable (Qt < 6.3); the package will lack the Qt runtime")
    endif()
endif()

# ---- PROJ and GDAL data -------------------------------------------------------------------
# AUTO: share/proj and share/gdal are installed when the package contains the
# library that reads them (proj_*.dll / gdal*.dll in bin/, found at install
# time). Since gw_app links gs_io (E-G-8), both applications load gdal.dll and
# proj_9.dll, so AUTO ships both data directories.
set(GW_INSTALL_GEODATA "AUTO" CACHE STRING "Install PROJ/GDAL data: ON, OFF or AUTO (only with the DLL)")
set_property(CACHE GW_INSTALL_GEODATA PROPERTY STRINGS ON OFF AUTO)
if(GW_VCPKG_TRIPLET_DIR AND NOT GW_INSTALL_GEODATA STREQUAL "OFF")
    install(CODE "
        set(_gw_prefix \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\")
        foreach(_gw_pair IN ITEMS \"proj:proj_*.dll\" \"gdal:gdal*.dll\")
            string(REPLACE \":\" \";\" _gw_pair \"\${_gw_pair}\")
            list(GET _gw_pair 0 _gw_d)
            list(GET _gw_pair 1 _gw_glob)
            file(GLOB _gw_dll \"\${_gw_prefix}/${GW_INSTALL_BINDIR}/\${_gw_glob}\")
            if(\"${GW_INSTALL_GEODATA}\" STREQUAL \"ON\" OR _gw_dll)
                file(GLOB _gw_items \"${GW_VCPKG_TRIPLET_DIR}/share/\${_gw_d}/*\")
                list(FILTER _gw_items EXCLUDE REGEX \"(\\\\.cmake|/usage|/copyright|/vcpkg[^/]*)$\")
                file(INSTALL \${_gw_items} DESTINATION \"\${_gw_prefix}/share/\${_gw_d}\")
            else()
                message(STATUS \"[gw] share/\${_gw_d} not installed: no \${_gw_glob} in the package\")
            endif()
        endforeach()")
endif()

# ---- GSLIB executables ------------------------------------------------------------------
if(GW_GSLIB_RUNTIME_DIR)
    if(WIN32)
        install(DIRECTORY "${GW_GSLIB_RUNTIME_DIR}/" DESTINATION ${GW_INSTALL_GSLIBDIR}
            FILES_MATCHING
            PATTERN "*.exe"
            PATTERN "gslib_build.json"
            PATTERN "sgsim2*" EXCLUDE)   # Statios reference: never shipped (plan §10.1)
        set(_gw_gx_glob "*.exe")
    else()
        # Programs have no suffix: every lower-case name without a dot.
        install(DIRECTORY "${GW_GSLIB_RUNTIME_DIR}/" DESTINATION ${GW_INSTALL_GSLIBDIR}
            USE_SOURCE_PERMISSIONS
            FILES_MATCHING
            REGEX "/[a-z0-9_]+$"
            PATTERN "gslib_build.json"
            PATTERN "sgsim2*" EXCLUDE)   # Statios reference: never shipped (plan §10.1)
        set(_gw_gx_glob "[a-z]*")
    endif()
    install(CODE "
        file(GLOB _gw_gx \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${GW_INSTALL_GSLIBDIR}/${_gw_gx_glob}\")
        list(FILTER _gw_gx EXCLUDE REGEX \"\\\\.json$\")
        list(LENGTH _gw_gx _gw_ngx)
        message(STATUS \"[gw] GSLIB executables installed: \${_gw_ngx}\")
        if(_gw_ngx LESS 49)
            message(WARNING \"[gw] expected 49 GSLIB executables, found \${_gw_ngx}\")
        endif()")
else()
    message(STATUS "[gw] install: no GSLIB executables (set GW_GSLIB_BIN_DIR); the package will lack bin/gslib")
endif()

# ---- schemas, samples, readme -------------------------------------------------------------
install(DIRECTORY "${CMAKE_SOURCE_DIR}/schemas/" DESTINATION ${GW_INSTALL_SCHEMADIR})
install(DIRECTORY "${CMAKE_SOURCE_DIR}/third_party/gslib/data/" DESTINATION samples/gslib)
install(FILES
    "${CMAKE_SOURCE_DIR}/tests/imported/variowin/fixtures/GOSSAN.DAT"
    "${CMAKE_SOURCE_DIR}/tests/imported/variowin/fixtures/PCA.DAT"
    DESTINATION samples/variowin)
install(FILES "${CMAKE_SOURCE_DIR}/packaging/samples/README.txt" DESTINATION samples)
if(GW_SAMPLE_PROJECT_DIR)
    install(DIRECTORY "${GW_SAMPLE_PROJECT_DIR}" DESTINATION samples)
endif()
if(WIN32)
    install(FILES "${CMAKE_SOURCE_DIR}/packaging/README.txt" DESTINATION .)
elseif(APPLE)
    install(FILES "${CMAKE_SOURCE_DIR}/packaging/README.macos.txt" DESTINATION . RENAME README.txt)
else()
    install(FILES "${CMAKE_SOURCE_DIR}/packaging/README.linux.txt" DESTINATION . RENAME README.txt)
endif()

# ---- licences and THIRD-PARTY-NOTICES.txt (last: it inventories bin/) -------------------
if(NOT DEFINED Qt6_VERSION)
    set(Qt6_VERSION "")
endif()
set(GW_HEADER_ONLY_PORTS cgal eigen3 nlohmann-json boost-headers)
# Qt licence texts / attributions (E-P-5): LICENSES/Qt/THIRD-PARTY-ATTRIBUTIONS.txt
# is generated from the Qt SBOMs by tools/qt_attributions.py for one Qt version.
option(GW_QT_ATTRIBUTION_CHECK "Fail the install step when the Qt attribution file is for another Qt version" ON)
if(WIN32)
    set(_gw_qt_attr "${CMAKE_SOURCE_DIR}/LICENSES/Qt/THIRD-PARTY-ATTRIBUTIONS.txt")
    set(_gw_platform windows)
elseif(APPLE)
    set(_gw_qt_attr "${CMAKE_SOURCE_DIR}/LICENSES/Qt/THIRD-PARTY-ATTRIBUTIONS-macos.txt")
    set(_gw_platform macos)
else()
    set(_gw_qt_attr "${CMAKE_SOURCE_DIR}/LICENSES/Qt/THIRD-PARTY-ATTRIBUTIONS-linux.txt")
    set(_gw_platform linux)
endif()
set(_gw_cgal_version "")
if(DEFINED CGAL_VERSION)
    set(_gw_cgal_version "${CGAL_VERSION}")
endif()
if(EXISTS "${_gw_qt_attr}" AND Qt6_VERSION)
    file(STRINGS "${_gw_qt_attr}" _gw_qa_first LIMIT_COUNT 1)
    string(REGEX REPLACE "^Qt version: *" "" _gw_qa_ver "${_gw_qa_first}")
    if(NOT _gw_qa_ver STREQUAL Qt6_VERSION)
        message(WARNING "[gw] LICENSES/Qt/THIRD-PARTY-ATTRIBUTIONS.txt is for Qt ${_gw_qa_ver}, the build uses Qt ${Qt6_VERSION}: "
                        "run python tools/qt_attributions.py --qt-dir ${QT6_INSTALL_PREFIX} and commit the result "
                        "(the install step fails until then unless GW_QT_ATTRIBUTION_CHECK=OFF)")
    endif()
endif()
install(CODE "
    set(GW_PREFIX \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\")
    set(GW_SOURCE_DIR \"${CMAKE_SOURCE_DIR}\")
    set(GW_VCPKG_TRIPLET_DIR \"${GW_VCPKG_TRIPLET_DIR}\")
    set(GW_VCPKG_INFO_DIR \"${VCPKG_INSTALLED_DIR}/vcpkg/info\")
    set(GW_QT_DIR \"${QT6_INSTALL_PREFIX}\")
    set(GW_QT_VERSION \"${Qt6_VERSION}\")
    set(GW_VERSION \"${PROJECT_VERSION}\")
    set(GW_HEADER_ONLY_PORTS \"${GW_HEADER_ONLY_PORTS}\")
    set(GW_GSLIB_DIR \"${GW_INSTALL_GSLIBDIR}\")
    set(GW_GSLIB_GLOB \"${_gw_gx_glob}\")
    set(GW_QT_ATTRIBUTION_CHECK ${GW_QT_ATTRIBUTION_CHECK})
    set(GW_QT_ATTRIBUTION_FILE \"${_gw_qt_attr}\")
    set(GW_PLATFORM \"${_gw_platform}\")
    set(GW_MACOS_BUNDLE \"${GW_MACOS_BUNDLE}\")
    set(GW_CGAL_VERSION \"${_gw_cgal_version}\")
    include(\"${CMAKE_SOURCE_DIR}/packaging/collect_licenses.cmake\")")

# ---- macOS: ad-hoc signature over the finished bundle -----------------------------------
# Apple Silicon runs only signed code. The deployment step re-signs each binary
# it changes; this seals the whole bundle (frameworks, plugins, GSLIB programs,
# schemas) once nothing is added to it any more. Ad-hoc: no Developer ID, not
# notarized (packaging/README.macos.txt explains the quarantine flag).
if(APPLE)
    install(CODE "
        set(_gw_b \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${GW_MACOS_BUNDLE}\")
        execute_process(COMMAND codesign --force --deep --sign - \"\${_gw_b}\" RESULT_VARIABLE _gw_rc ERROR_VARIABLE _gw_err)
        if(NOT _gw_rc EQUAL 0)
            message(FATAL_ERROR \"[gw] codesign \${_gw_b}: \${_gw_err}\")
        endif()
        execute_process(COMMAND codesign --verify --deep --strict \"\${_gw_b}\" RESULT_VARIABLE _gw_rc ERROR_VARIABLE _gw_err)
        if(NOT _gw_rc EQUAL 0)
            message(FATAL_ERROR \"[gw] codesign --verify \${_gw_b}: \${_gw_err}\")
        endif()
        message(STATUS \"[gw] ${GW_MACOS_BUNDLE}: ad-hoc signed\")")
endif()

# ---- CPack ----------------------------------------------------------------------------------
configure_file("${CMAKE_SOURCE_DIR}/LICENSE" "${CMAKE_BINARY_DIR}/packaging/LICENSE.txt" COPYONLY)
set(CPACK_PACKAGE_NAME "GeostatWorkbench")
set(CPACK_PACKAGE_VENDOR "LessStrict")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Geostatistics Workbench")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "Geostatistics Workbench")
set(CPACK_PACKAGE_EXECUTABLES "GeostatWorkbench" "Geostatistics Workbench")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_BINARY_DIR}/packaging/LICENSE.txt")
if(WIN32)
    set(CPACK_PACKAGE_FILE_NAME "GeostatWorkbench-${PROJECT_VERSION}-win64")
    set(CPACK_GENERATOR ZIP)
else()
    set(CPACK_PACKAGE_FILE_NAME "GeostatWorkbench-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
    set(CPACK_GENERATOR TGZ)
endif()
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)

# Installers only when their tool is installed locally (no system software is
# installed by the build). NSIS: makensis; WiX: v3 candle/light or v4+ wix.
find_program(GW_MAKENSIS makensis PATHS "$ENV{ProgramFiles}/NSIS" "$ENV{ProgramFiles\(x86\)}/NSIS")
find_program(GW_WIX_V4 wix)
find_program(GW_WIX_V3 candle PATHS "$ENV{WIX}/bin")
if(GW_MAKENSIS)
    list(APPEND CPACK_GENERATOR NSIS)
    set(CPACK_NSIS_DISPLAY_NAME "Geostatistics Workbench ${PROJECT_VERSION}")
    set(CPACK_NSIS_PACKAGE_NAME "Geostatistics Workbench")
    set(CPACK_NSIS_INSTALLED_ICON_NAME "bin\\\\GeostatWorkbench.exe")
    set(CPACK_NSIS_MENU_LINKS "bin\\\\GeostatWorkbench.exe" "Geostatistics Workbench")
    set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
endif()
if(GW_WIX_V4 OR GW_WIX_V3)
    list(APPEND CPACK_GENERATOR WIX)
    if(GW_WIX_V4)
        set(CPACK_WIX_VERSION 4)
    endif()
    set(CPACK_WIX_UPGRADE_GUID "6B7C8E54-2F1D-4C7A-9E3B-5A0D8F1C2E47")
    set(CPACK_WIX_PROGRAM_MENU_FOLDER "Geostatistics Workbench")
endif()
string(REPLACE ";" ", " _gw_gens "${CPACK_GENERATOR}")
message(STATUS "[gw] CPack generators: ${_gw_gens}")
include(CPack)
