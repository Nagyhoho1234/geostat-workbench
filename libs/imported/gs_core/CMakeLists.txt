# =============================================================================
#  gs_core — Wave 0 Complete Core Contracts (T-002..T-006). ZERO third-party deps.
# =============================================================================

gs_add_library(gs_core
    SOURCES
        src/scheduler.cpp
        src/grid2d.cpp
        src/colormap.cpp
        src/coords.cpp
        src/layer_compat.cpp
    HEADERS
        include/gs/core/types.hpp
        include/gs/core/job.hpp
        include/gs/core/scheduler.hpp
        include/gs/core/grid2d.hpp
        include/gs/core/style.hpp
        include/gs/core/coords.hpp
        include/gs/core/command.hpp
        include/gs/core/layer_compat.hpp
        include/gs/core/number_parse.hpp
)

add_library(GS::core ALIAS gs_core)

target_compile_features(gs_core PUBLIC cxx_std_23)
