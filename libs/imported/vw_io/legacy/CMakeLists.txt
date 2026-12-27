add_library(vw_io_legacy STATIC
    src/geoeas_reader.cpp
    src/surfer_grd.cpp
)
target_include_directories(vw_io_legacy PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
# GW-ADAPT: Qt6::Core dropped (no Qt use); Workbench imported-code flags; SYSTEM.
target_link_libraries(vw_io_legacy PUBLIC vw_types PRIVATE GW::ImportedFlags)
set_target_properties(vw_io_legacy PROPERTIES SYSTEM ON)
