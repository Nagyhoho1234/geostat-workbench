#pragma once
// =============================================================================
//  gs_expr/special_math.hpp — C++17 mathematical special functions, portably
//
//  libstdc++ and MSVC provide std::cyl_bessel_j & co. (P0226). libc++ (Apple
//  Xcode, LLVM) does not implement them, so there the header-only Boost.Math
//  equivalents are used. The Boost policy returns NaN / +-inf and sets errno
//  instead of throwing, which matches the std:: functions' domain behaviour
//  (callers already validate arguments and map NaN to a domain error).
//
//  GS_HAVE_STD_SPECIAL_MATH is set by CMake (check_cxx_source_compiles);
//  GS_FORCE_BOOST_SPECIAL_MATH=1 selects Boost on any platform (tests).
// =============================================================================

#include <cmath>

#if !defined(GS_FORCE_BOOST_SPECIAL_MATH) && \
    (defined(GS_HAVE_STD_SPECIAL_MATH) || defined(__cpp_lib_math_special_functions))
#    define GS_SPECIAL_MATH_USES_BOOST 0
#else
#    define GS_SPECIAL_MATH_USES_BOOST 1
#    include <boost/math/policies/policy.hpp>
#    include <boost/math/special_functions/bessel.hpp>
#    include <boost/math/special_functions/beta.hpp>
#endif

namespace gs::expr::special {

#if GS_SPECIAL_MATH_USES_BOOST
namespace detail {
using namespace boost::math::policies;
using NoThrow = policy<domain_error<errno_on_error>, pole_error<errno_on_error>,
                       overflow_error<errno_on_error>, underflow_error<ignore_error>,
                       evaluation_error<errno_on_error>, rounding_error<errno_on_error>,
                       promote_double<false>>;
}  // namespace detail

inline double cyl_bessel_j(double nu, double x) {
    return boost::math::cyl_bessel_j(nu, x, detail::NoThrow{});
}
inline double cyl_neumann(double nu, double x) {
    return boost::math::cyl_neumann(nu, x, detail::NoThrow{});
}
inline double cyl_bessel_i(double nu, double x) {
    return boost::math::cyl_bessel_i(nu, x, detail::NoThrow{});
}
inline double cyl_bessel_k(double nu, double x) {
    return boost::math::cyl_bessel_k(nu, x, detail::NoThrow{});
}
inline double beta(double a, double b) {
    return boost::math::beta(a, b, detail::NoThrow{});
}
#else
inline double cyl_bessel_j(double nu, double x) { return std::cyl_bessel_j(nu, x); }
inline double cyl_neumann(double nu, double x) { return std::cyl_neumann(nu, x); }
inline double cyl_bessel_i(double nu, double x) { return std::cyl_bessel_i(nu, x); }
inline double cyl_bessel_k(double nu, double x) { return std::cyl_bessel_k(nu, x); }
inline double beta(double a, double b) { return std::beta(a, b); }
#endif

}  // namespace gs::expr::special
