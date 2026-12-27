# =============================================================================
#  gs_expr — WS-01 Expression DSL, Bytecode VM & Vectorized Grid/Worksheet Eval
#  (Tasks T-009, T-010, T-011)
# =============================================================================

gs_add_library(gs_expr
    SOURCES
        src/ast.cpp
        src/lexer.cpp
        src/parser.cpp
        src/builtins.cpp
        src/vm.cpp
        src/grid_eval.cpp
        src/interval_stats.cpp
    HEADERS
        src/ast.hpp
        src/lexer.hpp
        src/parser.hpp
        src/builtins.hpp
        src/vm.hpp
        src/grid_eval.hpp
        src/interval_stats.hpp
        src/expr_safe_cast.hpp
        src/special_math.hpp
    DEPS
        gs_core
)

target_include_directories(gs_expr PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
add_library(GS::expr ALIAS gs_expr)
target_compile_features(gs_expr PUBLIC cxx_std_23)

# C++17 special math functions (std::cyl_bessel_j, std::beta, ...): libstdc++
# and MSVC provide them, libc++ (Apple Xcode / LLVM) does not. There the
# header-only Boost.Math equivalents are used (see src/special_math.hpp).
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_FLAGS "-std=c++2b")
if(MSVC)
    set(CMAKE_REQUIRED_FLAGS "/std:c++latest")
endif()
check_cxx_source_compiles("
#include <cmath>
int main() { return std::cyl_bessel_j(0.5, 1.0) + std::beta(1.0, 2.0) > 0.0 ? 0 : 1; }
" GS_HAVE_STD_SPECIAL_MATH)
unset(CMAKE_REQUIRED_FLAGS)
if(GS_HAVE_STD_SPECIAL_MATH)
    target_compile_definitions(gs_expr PUBLIC GS_HAVE_STD_SPECIAL_MATH=1)
else()
    find_package(Boost 1.70 CONFIG QUIET)
    if(NOT Boost_FOUND)
        find_package(Boost 1.70 QUIET)
    endif()
    if(NOT Boost_FOUND)
        message(FATAL_ERROR
            "gs_expr: this standard library lacks the C++17 special math functions "
            "(std::cyl_bessel_j, std::beta, ...). Install Boost (header-only Boost.Math "
            "is enough, e.g. 'brew install boost') so they can be used instead.")
    endif()
    if(TARGET Boost::headers)
        target_link_libraries(gs_expr PUBLIC Boost::headers)
    else()
        target_include_directories(gs_expr SYSTEM PUBLIC ${Boost_INCLUDE_DIRS})
    endif()
    message(STATUS "[gs_expr] special math functions: Boost.Math ${Boost_VERSION}")
endif()
