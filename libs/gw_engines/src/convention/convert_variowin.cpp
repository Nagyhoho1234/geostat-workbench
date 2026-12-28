// VarioWin ↔ unified converters (docs/plan.md §3.4.2), declared in
// gw/model/convention/convert.hpp.
//
// The implementation needs vw_core's vw/types/variogram_model.hpp. gw_engines
// gains that include path when WS4 links vw_core; until then this file
// compiles to stubs returning gw.not_implemented, so contract-only builds keep
// working.
#include "gw/model/convention/convert.hpp"

#if __has_include("vw/types/variogram_model.hpp")
#define GW_HAVE_VW_MODEL 1
#include "vw/types/variogram_model.hpp"

#include <utility>
#endif

namespace gw::convention {

#if defined(GW_HAVE_VW_MODEL)
// Review D-03: the rules are gw_model's (from_variowin / to_variowin over
// VarioWinModel); these overloads only translate vw_core's types.
namespace {

VarioWinStructure::Type plain_type(vw::ModelType t) {
    switch (t) {
        case vw::ModelType::Spherical: return VarioWinStructure::Type::Spherical;
        case vw::ModelType::Exponential: return VarioWinStructure::Type::Exponential;
        case vw::ModelType::Gaussian: return VarioWinStructure::Type::Gaussian;
        case vw::ModelType::Power: return VarioWinStructure::Type::Power;
        case vw::ModelType::Nugget: return VarioWinStructure::Type::Nugget;
    }
    return VarioWinStructure::Type::Spherical;
}

vw::ModelType vw_type(VarioWinStructure::Type t) {
    switch (t) {
        case VarioWinStructure::Type::Spherical: return vw::ModelType::Spherical;
        case VarioWinStructure::Type::Exponential: return vw::ModelType::Exponential;
        case VarioWinStructure::Type::Gaussian: return vw::ModelType::Gaussian;
        case VarioWinStructure::Type::Power: return vw::ModelType::Power;
        case VarioWinStructure::Type::Nugget: return vw::ModelType::Nugget;
    }
    return vw::ModelType::Spherical;
}

}  // namespace

Result<Converted<VariogramModel>> from_variowin(const vw::VariogramModel& v) {
    VarioWinModel plain;
    plain.nugget = v.nugget();
    plain.vertical_defined = true;   // vw_core's model has no 2D/3D flag
    for (const auto& s : v.structures())
        plain.structures.push_back({plain_type(s.type), s.sill, s.rangeMajor, s.rangeMinor, s.rangeVert, s.angleDeg,
                                    s.ang2, s.ang3});
    return from_variowin(plain);
}

Result<std::vector<ConversionNote>> to_variowin(const VariogramModel& m, vw::VariogramModel& out,
                                                bool fold_error_nugget) {
    auto plain = to_variowin(m, fold_error_nugget);
    if (!plain) return plain.error();
    vw::VariogramModel v;
    v.setNugget(plain->value.nugget);
    for (const auto& s : plain->value.structures) {
        vw::NestedStructure n;
        n.type = vw_type(s.type);
        n.sill = s.sill;
        n.rangeMajor = s.range_major;
        n.rangeMinor = s.range_minor;
        n.rangeVert = s.range_vert;
        n.angleDeg = s.angle_deg;
        n.ang2 = s.ang2;
        n.ang3 = s.ang3;
        v.addStructure(n);
    }
    out = std::move(v);
    return std::move(plain->notes);
}

#else  // vw_core headers not available to this build of gw_engines

Result<Converted<VariogramModel>> from_variowin(const vw::VariogramModel&) {
    return not_implemented("from_variowin (gw_engines built without vw_core)");
}
Result<std::vector<ConversionNote>> to_variowin(const VariogramModel&, vw::VariogramModel&, bool) {
    return not_implemented("to_variowin (gw_engines built without vw_core)");
}

#endif

}  // namespace gw::convention
