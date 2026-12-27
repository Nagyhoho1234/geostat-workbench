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

#include <cmath>
#include <cstdio>
#include <numbers>
#include <string>
#include <utility>
#endif

namespace gw::convention {

#if defined(GW_HAVE_VW_MODEL)
namespace {

Error refuse(std::string_view code, std::string msg) {
    return make_gw_error(ErrorCode::InvalidArgument, code, std::move(msg));
}

std::string num(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.10g", v);
    return buf;
}

double reduce_deg(double a) {
    double r = std::fmod(a, 360.0);
    if (r < 0.0) r += 360.0;
    if (r >= 360.0) r = 0.0;
    return r;
}

std::string where(std::size_t i) { return "structure " + std::to_string(i + 1) + ": "; }

}  // namespace

Result<Converted<VariogramModel>> from_variowin(const vw::VariogramModel& v) {
    Converted<VariogramModel> out;
    auto& m = out.value;
    if (!std::isfinite(v.nugget()) || v.nugget() < 0.0)
        return refuse(kInvalidModel, "VarioWin nugget must be finite and >= 0");
    m.nugget_micro = v.nugget();
    m.vertical_defined = true;
    const auto& ss = v.structures();
    for (std::size_t i = 0; i < ss.size(); ++i) {
        const auto& s = ss[i];
        if (s.type == vw::ModelType::Nugget) {
            // vw::VariogramModel::evaluate gives a Nugget-type structure 0.
            out.notes.push_back({ConversionNote::Kind::Warning,
                                 where(i) + "VarioWin nugget-type structure ignored (VarioWin evaluates it as 0; "
                                            "the model nugget is used instead)"});
            continue;
        }
        if (!std::isfinite(s.rangeMajor) || !(s.rangeMajor > 0.0))
            return refuse(kInvalidModel, where(i) + "rangeMajor must be finite and > 0");
        Structure u;
        u.sill = s.sill;
        u.aniso.azimuth = reduce_deg(90.0 - s.angleDeg);
        u.aniso.dip = s.ang2;
        u.aniso.plunge = s.ang3;
        const bool power = s.type == vw::ModelType::Power;
        // VarioWin's 3D evaluation falls back to the isotropic formula for the
        // power model and whenever rangeMinor or rangeVert is not positive.
        const bool isotropic = power || !(s.rangeMinor > 0.0) || !(s.rangeVert > 0.0);
        if (isotropic) {
            u.aniso.anis1 = 1.0;
            u.aniso.anis2 = 1.0;
            const bool had = power ? (s.rangeMinor != s.rangeMajor || s.rangeVert != s.rangeMajor)
                                   : true;
            if (had)
                out.notes.push_back({ConversionNote::Kind::Info,
                                     where(i) + (power ? "power model is isotropic in VarioWin; minor/vertical "
                                                         "ranges ignored"
                                                       : "non-positive minor/vertical range: VarioWin evaluates "
                                                         "the structure isotropically")});
        } else {
            u.aniso.anis1 = s.rangeMinor / s.rangeMajor;
            u.aniso.anis2 = s.rangeVert / s.rangeMajor;
        }
        switch (s.type) {
            case vw::ModelType::Spherical:
                u.type = StructureType::Spherical;
                u.length = s.rangeMajor;
                break;
            case vw::ModelType::Exponential:
                u.type = StructureType::Exponential;
                u.length = s.rangeMajor / 3.0;
                break;
            case vw::ModelType::Gaussian:
                u.type = StructureType::Gaussian;
                u.length = s.rangeMajor / std::numbers::sqrt3;
                break;
            case vw::ModelType::Power:
                u.type = StructureType::Power;
                u.length = 1.0;
                u.power = s.rangeMajor;  // the exponent
                break;
            case vw::ModelType::Nugget:
                break;  // handled above
        }
        m.structures.push_back(u);
    }
    if (auto r = m.validate(); !r) return r.error();
    return out;
}

Result<std::vector<ConversionNote>> to_variowin(const VariogramModel& m, vw::VariogramModel& out,
                                                bool fold_error_nugget) {
    if (auto r = m.validate(); !r) return r.error();
    for (std::size_t i = 0; i < m.structures.size(); ++i) {
        const auto& s = m.structures[i];
        const auto t = s.type;
        const bool ok = t == StructureType::Spherical || t == StructureType::Exponential ||
                        t == StructureType::Gaussian || t == StructureType::Power || t == StructureType::Linear;
        if (!ok)
            return refuse(kUnsupportedType,
                          where(i) + "VarioWin has no " + std::string(structure_type_name(t)) + " model");
        if ((t == StructureType::Power || t == StructureType::Linear) && !s.aniso.is_isotropic())
            return refuse(kUnsupportedType, where(i) + "VarioWin's power model is isotropic; anisotropic " +
                                                std::string(structure_type_name(t)) + " cannot be represented");
    }
    if (m.nugget_error > 0.0 && !fold_error_nugget)
        return refuse(kErrorNugget, "VarioWin has no error nugget (nugget_error = " + num(m.nugget_error) +
                                        "); fold it into the nugget explicitly");

    std::vector<ConversionNote> notes;
    vw::VariogramModel v;
    v.setNugget(m.nugget_micro + m.nugget_error);
    if (m.nugget_error > 0.0)
        notes.push_back({ConversionNote::Kind::Approximation,
                         "error nugget " + num(m.nugget_error) +
                             " folded into the VarioWin nugget: kriging becomes exact at data points"});
    for (std::size_t i = 0; i < m.structures.size(); ++i) {
        const auto& s = m.structures[i];
        vw::NestedStructure n;
        n.angleDeg = 90.0 - s.aniso.azimuth;
        n.ang2 = s.aniso.dip;
        n.ang3 = s.aniso.plunge;
        n.sill = s.sill;
        switch (s.type) {
            case StructureType::Spherical:
                n.type = vw::ModelType::Spherical;
                n.rangeMajor = s.length;
                break;
            case StructureType::Exponential:
                n.type = vw::ModelType::Exponential;
                n.rangeMajor = 3.0 * s.length;
                notes.push_back({ConversionNote::Kind::Info, where(i) + "exponential length ×3 → practical range"});
                break;
            case StructureType::Gaussian:
                n.type = vw::ModelType::Gaussian;
                n.rangeMajor = std::numbers::sqrt3 * s.length;
                notes.push_back({ConversionNote::Kind::Info, where(i) + "gaussian length ×√3 → practical range"});
                break;
            case StructureType::Power:
                n.type = vw::ModelType::Power;
                n.rangeMajor = s.power;
                n.sill = s.length == 1.0 ? s.sill : s.sill / std::pow(s.length, s.power);
                if (s.length != 1.0)
                    notes.push_back({ConversionNote::Kind::Info, where(i) + "power C/A^p → VarioWin sill"});
                break;
            case StructureType::Linear:
                n.type = vw::ModelType::Power;
                n.rangeMajor = 1.0;
                n.sill = s.sill / s.length;
                notes.push_back({ConversionNote::Kind::Info,
                                 where(i) + "linear → VarioWin power with exponent 1, sill = C/A"});
                break;
            default:
                return refuse(kUnsupportedType, "unreachable");
        }
        n.rangeMinor = s.aniso.anis1 * n.rangeMajor;
        n.rangeVert = s.aniso.anis2 * n.rangeMajor;
        v.addStructure(n);
    }
    out = std::move(v);
    return notes;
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
