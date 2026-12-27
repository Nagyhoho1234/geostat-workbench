#pragma once
// Internal helpers of the unified variogram model, shared by variogram.cpp and
// the GSLIB converter (src/convention/). Not part of contract C3.
#include "gw/model/variogram.hpp"

#include <array>
#include <cstddef>

namespace gw::detail {

using Mat3 = std::array<std::array<double, 3>, 3>;

// Rotation of GSLIB setrot without the anisotropy factors: rows are the unit
// major, minor and vertical axes of the ellipsoid in (x east, y north, z up).
[[nodiscard]] Mat3 setrot_rotation(double azimuth_deg, double dip_deg, double plunge_deg) noexcept;

// h = ‖diag(1, 1/anis1, 1/anis2) · R · d‖ / A for one structure.
[[nodiscard]] double reduced_distance(const Structure& s, double dx, double dy, double dz) noexcept;

// f_type(h) with partial sill c and power exponent p (Power only).
[[nodiscard]] double component(StructureType type, double c, double p, double h) noexcept;

// Parameter checks of one structure; error detail gw.convert.invalid_model.
// Cross-variogram members of an LMC may carry negative sills.
[[nodiscard]] Result<void> validate_structure(const Structure& s, std::size_t index, bool allow_negative_sill);

// Azimuth reduced to [0, 360).
[[nodiscard]] double reduce_azimuth(double az) noexcept;

}  // namespace gw::detail
