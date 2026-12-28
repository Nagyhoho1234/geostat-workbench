// gw/gslib/roles.hpp — name tables (parsing and conditions: roles_parse.cpp).
#include "gw/gslib/roles.hpp"

#include <array>
#include <utility>

namespace gw::gslib {
namespace {

struct RoleRow {
    Role role;
    RoleGroup group;
    std::string_view name;
};
constexpr std::array<RoleRow, kRoleCount> kRoles = {{
    {Role::DataFile, RoleGroup::Data, "data.file"},
    {Role::DataX, RoleGroup::Data, "data.x"},
    {Role::DataY, RoleGroup::Data, "data.y"},
    {Role::DataZ, RoleGroup::Data, "data.z"},
    {Role::DataVariable, RoleGroup::Data, "data.variables"},
    {Role::DataWeight, RoleGroup::Data, "data.weight"},
    {Role::DataSecondary, RoleGroup::Data, "data.secondary"},
    {Role::DataTrim, RoleGroup::Data, "data.trim"},
    {Role::GridX, RoleGroup::Grid, "grid.x"},
    {Role::GridY, RoleGroup::Grid, "grid.y"},
    {Role::GridZ, RoleGroup::Grid, "grid.z"},
    {Role::VariogramNst, RoleGroup::Variogram, "variogram.nst"},
    {Role::VariogramNugget, RoleGroup::Variogram, "variogram.nugget"},
    {Role::VariogramStructures, RoleGroup::Variogram, "variogram.structures"},
    {Role::SearchRadii, RoleGroup::Search, "search.radii"},
    {Role::SearchAngles, RoleGroup::Search, "search.angles"},
    {Role::TransformFlag, RoleGroup::Transform, "transform.flag"},
    {Role::TransformTableFile, RoleGroup::Transform, "transform.table_file"},
    {Role::TransformTails, RoleGroup::Transform, "transform.tails"},
    {Role::Seed, RoleGroup::Seed, "seed"},
    {Role::Count, RoleGroup::Count, "count"},
    {Role::CutoffThresholds, RoleGroup::Cutoffs, "cutoffs.thresholds"},
    {Role::CutoffCdf, RoleGroup::Cutoffs, "cutoffs.cdf"},
    {Role::OutputFile, RoleGroup::Output, "outputs.field"},
    {Role::RealizationsFile, RoleGroup::Realizations, "realizations.file"},
    {Role::RealizationsDims, RoleGroup::Realizations, "realizations.n"},
    {Role::GridInputFile, RoleGroup::GridInput, "grid_inputs.file"},
    {Role::GridInputColumn, RoleGroup::GridInput, "grid_inputs.column"},
    {Role::RealizationsColumn, RoleGroup::Realizations, "realizations.column"},
    {Role::RealizationsCells, RoleGroup::Realizations, "realizations.cells"},
}};

template <class E, std::size_t N>
std::string_view name_in(const std::array<std::pair<E, std::string_view>, N>& table, E v) noexcept {
    for (const auto& [e, n] : table)
        if (e == v) return n;
    return {};
}
template <class E, std::size_t N>
std::optional<E> value_in(const std::array<std::pair<E, std::string_view>, N>& table, std::string_view s) noexcept {
    for (const auto& [e, n] : table)
        if (n == s) return e;
    return std::nullopt;
}

constexpr std::array<std::pair<Backend, std::string_view>, 2> kBackends = {{
    {Backend::Gslib, "gslib"}, {Backend::Native, "native"}}};
constexpr std::array<std::pair<VariogramShape, std::string_view>, 4> kShapes = {{
    {VariogramShape::Gslib3d2Line, "gslib3d-2line"},
    {VariogramShape::Gslib2d1Line, "gslib2d-1line"},
    {VariogramShape::IndicatorNested, "indicator-nested"},
    {VariogramShape::CoregFixed, "coreg-fixed"}}};
constexpr std::array<std::pair<OutputKind, std::string_view>, 9> kOutputs = {{
    {OutputKind::Points, "points"},
    {OutputKind::TransformTable, "transform_table"},
    {OutputKind::Grid, "grid"},
    {OutputKind::Realizations, "realizations"},
    {OutputKind::Experimental, "experimental"},
    {OutputKind::Varmap, "varmap"},
    {OutputKind::ModelCurve, "model_curve"},
    {OutputKind::ExperimentalGridded, "experimental_gridded"},
    {OutputKind::CrossValidation, "cross_validation"}}};
constexpr std::array<std::pair<SearchSource, std::string_view>, 2> kSearch = {{
    {SearchSource::VariogramMajorStructure, "variogram-major-structure"},
    {SearchSource::SessionEllipsoid, "session"}}};

}  // namespace

RoleGroup role_group(Role r) noexcept {
    for (const auto& row : kRoles)
        if (row.role == r) return row.group;
    return RoleGroup::Output;
}
std::string_view role_name(Role r) noexcept {
    for (const auto& row : kRoles)
        if (row.role == r) return row.name;
    return {};
}
std::optional<Role> role_from_name(std::string_view n) noexcept {
    for (const auto& row : kRoles)
        if (row.name == n) return row.role;
    return std::nullopt;
}

std::string_view backend_name(Backend b) noexcept { return name_in(kBackends, b); }
std::optional<Backend> backend_from_name(std::string_view s) noexcept { return value_in(kBackends, s); }
std::string_view shape_name(VariogramShape v) noexcept { return name_in(kShapes, v); }
std::optional<VariogramShape> shape_from_name(std::string_view s) noexcept { return value_in(kShapes, s); }
std::string_view output_kind_name(OutputKind k) noexcept { return name_in(kOutputs, k); }
std::optional<OutputKind> output_kind_from_name(std::string_view s) noexcept { return value_in(kOutputs, s); }
std::string_view search_source_name(SearchSource k) noexcept { return name_in(kSearch, k); }
std::optional<SearchSource> search_source_from_name(std::string_view s) noexcept { return value_in(kSearch, s); }

// parse_bindings / encode_bindings / evaluate_condition: roles_parse.cpp

}  // namespace gw::gslib
