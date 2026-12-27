// gw/model/variogram.hpp — type names are real; evaluation is stubbed (WS5
// owns this file and replaces the stubs).
#include "gw/model/variogram.hpp"

#include <array>
#include <limits>

namespace gw {
namespace {

constexpr std::array<std::string_view, kStructureTypeCount> kTypeNames = {
    "spherical", "exponential", "gaussian", "linear", "power", "logarithmic",
    "quadratic", "rational_quadratic", "wave", "cubic", "pentaspherical", "hole_effect_cos",
};
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

}  // namespace

std::string_view structure_type_name(StructureType t) noexcept {
    const auto i = static_cast<std::size_t>(t);
    return i < kTypeNames.size() ? kTypeNames[i] : std::string_view{};
}

std::optional<StructureType> structure_type_from_name(std::string_view n) noexcept {
    for (std::size_t i = 0; i < kTypeNames.size(); ++i)
        if (kTypeNames[i] == n) return static_cast<StructureType>(i);
    return std::nullopt;
}

bool is_bounded(StructureType t) noexcept {
    switch (t) {
        case StructureType::Linear:
        case StructureType::Power:
        case StructureType::Logarithmic:
            return false;
        default:
            return true;
    }
}

double VariogramModel::gamma(double, double, double) const noexcept { return kNaN; }
double VariogramModel::covariance(double, double, double) const noexcept { return kNaN; }
double VariogramModel::total_sill() const noexcept { return kNaN; }
bool VariogramModel::bounded() const noexcept {
    for (const auto& s : structures)
        if (!is_bounded(s.type)) return false;
    return true;
}
double VariogramModel::practical_range(std::size_t) const noexcept { return kNaN; }
Result<void> VariogramModel::validate() const { return not_implemented("VariogramModel::validate"); }

Result<void> CoregionalizationModel::check_positive_semidefinite() const {
    return not_implemented("CoregionalizationModel::check_positive_semidefinite");
}

}  // namespace gw
