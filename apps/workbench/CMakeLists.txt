# Geostatistics Workbench GUI executable (WS9).
if(NOT TARGET gw_ui)
    return()
endif()

add_executable(geostat-workbench WIN32 src/main.cpp src/self_test.cpp src/self_test.hpp)
target_link_libraries(geostat-workbench PRIVATE GW::BuildFlags gw_ui)
set_target_properties(geostat-workbench PROPERTIES OUTPUT_NAME "GeostatWorkbench")
target_compile_definitions(geostat-workbench PRIVATE GW_APP_VERSION="${PROJECT_VERSION}")
if(WIN32)
    target_link_libraries(geostat-workbench PRIVATE psapi)   # --self-test module list
endif()
# macOS: an application bundle (bin/GeostatWorkbench.app/Contents/MacOS/...), so
# that the Dock, the menu bar and Cocoa treat it as an application. The install
# step deploys Qt into it (packaging/macos_deploy_qt.cmake).
if(APPLE)
    set_target_properties(geostat-workbench PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_NAME "Geostatistics Workbench"
        MACOSX_BUNDLE_GUI_IDENTIFIER "org.lessstrict.geostat-workbench"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_COPYRIGHT "LessStrict")
endif()
