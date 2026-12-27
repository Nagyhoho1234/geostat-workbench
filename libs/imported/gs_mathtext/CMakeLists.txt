# =============================================================================
#  gs_mathtext — WS-01 Math-Text Parser/Layout, .LBT Templates, LabelFormat &
#  ISO-8601 Date/Time Engine (Tasks T-012, T-013, T-014, T-015)
# =============================================================================

set(_gs_mt_deps gs_core)
if(TARGET nlohmann_json::nlohmann_json)
    list(APPEND _gs_mt_deps nlohmann_json::nlohmann_json)
endif()

gs_add_library(gs_mathtext
    SOURCES
        src/parser.cpp
        src/serializer.cpp
        src/layout.cpp
        src/templates.cpp
        src/label_format.cpp
        src/datetime_format.cpp
    HEADERS
        src/parser.hpp
        src/serializer.hpp
        src/layout.hpp
        src/templates.hpp
        src/label_format.hpp
        src/datetime_format.hpp
    DEPS
        ${_gs_mt_deps}
)

target_include_directories(gs_mathtext PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
add_library(GS::mathtext ALIAS gs_mathtext)
target_compile_features(gs_mathtext PUBLIC cxx_std_23)
