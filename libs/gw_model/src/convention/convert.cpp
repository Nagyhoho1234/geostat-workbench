// GSLIB ↔ unified converters (docs/plan.md §3.2, §3.4.1). The VarioWin and
// Gridding Studio converters live in libs/gw_engines/src/convention/.
#include "gw/model/convention/convert.hpp"

#include "../variogram_detail.hpp"

#include <cmath>
#include <cstdio>
#include <numbers>
#include <string>
#include <utility>

namespace gw::convention {
namespace {

Error refuse(std::string_view code, std::string msg) {
    return make_gw_error(ErrorCode::InvalidArgument, code, std::move(msg));
}

std::string num(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.10g", v);
    return buf;
}

}  // namespace

Result<Converted<VariogramModel>> from_gslib(const GslibModel& g, bool is_2d) {
    Converted<VariogramModel> out;
    auto& m = out.value;
    if (!std::isfinite(g.c0) || g.c0 < 0.0) return refuse(kInvalidModel, "c0 must be finite and >= 0");
    m.nugget_micro = g.c0;
    m.nugget_error = 0.0;
    m.vertical_defined = !is_2d;
    for (std::size_t i = 0; i < g.structures.size(); ++i) {
        const auto& s = g.structures[i];
        const std::string where = "structure " + std::to_string(i + 1) + ": ";
        if (!std::isfinite(s.aa_hmax) || !(s.aa_hmax > 0.0))
            return refuse(kInvalidModel, where + "a_hmax must be finite and > 0");
        if (!std::isfinite(s.aa_hmin) || !(s.aa_hmin > 0.0))
            return refuse(kInvalidModel, where + "a_hmin must be finite and > 0");
        if (!is_2d && (!std::isfinite(s.aa_vert) || !(s.aa_vert > 0.0)))
            return refuse(kInvalidModel, where + "a_vert must be finite and > 0");
        Structure u;
        u.sill = s.cc;
        // Anisotropy ratios are a_hmin/a_hmax and a_vert/a_hmax for every type;
        // for the power model GSLIB divides by the exponent in the aa slot.
        u.aniso.azimuth = detail::reduce_azimuth(s.ang1);
        u.aniso.anis1 = s.aa_hmin / s.aa_hmax;
        if (is_2d) {
            u.aniso.dip = 0.0;
            u.aniso.plunge = 0.0;
            u.aniso.anis2 = 1.0;
        } else {
            u.aniso.dip = s.ang2;
            u.aniso.plunge = s.ang3;
            u.aniso.anis2 = s.aa_vert / s.aa_hmax;
        }
        switch (s.it) {
            case 1:
                u.type = StructureType::Spherical;
                u.length = s.aa_hmax;
                break;
            case 2:
                u.type = StructureType::Exponential;
                u.length = s.aa_hmax / 3.0;
                break;
            case 3:
                u.type = StructureType::Gaussian;
                u.length = s.aa_hmax / std::numbers::sqrt3;
                break;
            case 4:
                if (!(s.aa_hmax < 2.0))
                    return refuse(kInvalidModel, where + "power exponent must lie in (0, 2)");
                u.type = StructureType::Power;
                u.length = 1.0;
                u.power = s.aa_hmax;
                break;
            case 5:
                if (is_2d)  // kb2d's cova2 has no hole effect (it = 5 falls into its power branch)
                    return refuse(kUnsupportedType, where + "kb2d has no hole-effect model (it = 5)");
                u.type = StructureType::HoleEffectCos;
                u.length = s.aa_hmax;
                break;
            default:
                return refuse(kInvalidModel, where + "unknown GSLIB structure type it = " + std::to_string(s.it));
        }
        m.structures.push_back(u);
    }
    if (auto r = m.validate(); !r) return r.error();
    if (is_2d)
        out.notes.push_back({ConversionNote::Kind::Info, "2D GSLIB model: no vertical anisotropy defined"});
    return out;
}

Result<Converted<GslibModel>> to_gslib(const VariogramModel& m, const ToGslibOptions& opt) {
    if (auto r = m.validate(); !r) return r.error();
    Converted<GslibModel> out;
    auto& g = out.value;

    // Types first: an unsupported type is the most fundamental refusal.
    for (std::size_t i = 0; i < m.structures.size(); ++i) {
        const auto t = m.structures[i].type;
        const bool ok = t == StructureType::Spherical || t == StructureType::Exponential ||
                        t == StructureType::Gaussian || t == StructureType::Power ||
                        t == StructureType::Linear || (t == StructureType::HoleEffectCos && !opt.target_2d);
        if (!ok)
            return refuse(kUnsupportedType, "structure " + std::to_string(i + 1) + ": GSLIB" +
                                                (opt.target_2d ? " (kb2d)" : "") + " has no " +
                                                std::string(structure_type_name(t)) + " model");
    }
    if (m.nugget_error > 0.0 && !opt.fold_error_nugget_into_c0)
        return refuse(kErrorNugget, "GSLIB has no error nugget (nugget_error = " + num(m.nugget_error) +
                                        "); fold it into c0 explicitly");
    if (static_cast<int>(m.structures.size()) > opt.max_structures)
        return refuse(kTooManyStructures, std::to_string(m.structures.size()) + " structures, GSLIB allows " +
                                              std::to_string(opt.max_structures));
    if (opt.target_2d) {
        for (std::size_t i = 0; i < m.structures.size(); ++i) {
            const auto& a = m.structures[i].aniso;
            if (a.dip != 0.0 || a.plunge != 0.0)
                return refuse(kNot2D, "structure " + std::to_string(i + 1) +
                                          " has dip/plunge; kb2d needs a horizontal model (use the 2D section)");
        }
    }

    g.c0 = m.nugget_micro;
    if (m.nugget_error > 0.0) {
        g.c0 += m.nugget_error;
        out.notes.push_back({ConversionNote::Kind::Approximation,
                             "error nugget " + num(m.nugget_error) +
                                 " folded into c0: kriging becomes exact at data points"});
    }
    bool dropped_vertical = false;
    for (std::size_t i = 0; i < m.structures.size(); ++i) {
        const auto& s = m.structures[i];
        GslibStructure o;
        o.ang1 = detail::reduce_azimuth(s.aniso.azimuth);
        o.ang2 = opt.target_2d ? 0.0 : s.aniso.dip;
        o.ang3 = opt.target_2d ? 0.0 : s.aniso.plunge;
        switch (s.type) {
            case StructureType::Spherical:
                o.it = 1;
                o.cc = s.sill;
                o.aa_hmax = s.length;
                break;
            case StructureType::Exponential:
                o.it = 2;
                o.cc = s.sill;
                o.aa_hmax = 3.0 * s.length;
                out.notes.push_back({ConversionNote::Kind::Info, "structure " + std::to_string(i + 1) +
                                                                     ": exponential length ×3 → GSLIB practical range"});
                break;
            case StructureType::Gaussian:
                o.it = 3;
                o.cc = s.sill;
                o.aa_hmax = std::numbers::sqrt3 * s.length;
                out.notes.push_back({ConversionNote::Kind::Info, "structure " + std::to_string(i + 1) +
                                                                     ": gaussian length ×√3 → GSLIB practical range"});
                break;
            case StructureType::Power:
                o.it = 4;
                o.cc = s.length == 1.0 ? s.sill : s.sill / std::pow(s.length, s.power);
                o.aa_hmax = s.power;
                if (s.length != 1.0)
                    out.notes.push_back({ConversionNote::Kind::Info,
                                         "structure " + std::to_string(i + 1) + ": power C/A^p → GSLIB slope"});
                break;
            case StructureType::Linear:
                o.it = 4;
                o.cc = s.sill / s.length;
                o.aa_hmax = 1.0;
                out.notes.push_back({ConversionNote::Kind::Info, "structure " + std::to_string(i + 1) +
                                                                     ": linear → GSLIB power with exponent 1, cc = C/A"});
                break;
            case StructureType::HoleEffectCos:
                o.it = 5;
                o.cc = s.sill;
                o.aa_hmax = s.length;
                break;
            default:
                return refuse(kUnsupportedType, "unreachable");
        }
        o.aa_hmin = s.aniso.anis1 * o.aa_hmax;
        if (opt.target_2d) {
            o.aa_vert = o.aa_hmax;
            dropped_vertical = dropped_vertical || (m.vertical_defined && s.aniso.anis2 != 1.0);
        } else {
            o.aa_vert = s.aniso.anis2 * o.aa_hmax;
        }
        g.structures.push_back(o);
    }
    if (dropped_vertical)
        out.notes.push_back({ConversionNote::Kind::Info, "2D target: vertical anisotropy not used"});

    const bool rescale = opt.rescale_to_unit_sill || opt.normalize_sill_to_one;
    if (rescale || opt.require_unit_sill) {
        if (!m.bounded())
            return refuse(kSillNotNormalized, "an unbounded model has no total sill (unit sill required)");
        const double total = g.c0 + [&] {
            double s = 0.0;
            for (const auto& o : g.structures) s += o.cc;
            return s;
        }();
        if (!(total > 0.0)) return refuse(kSillNotNormalized, "total sill is zero");
        if (!rescale && std::abs(total - 1.0) > 1e-6)
            return refuse(kSillNotNormalized, "total sill is " + num(total) + ", 1 is required (normal scores)");
        if (rescale && std::abs(total - 1.0) > 1e-12) {
            g.c0 /= total;
            for (auto& o : g.structures) o.cc /= total;
            out.notes.push_back({ConversionNote::Kind::Approximation,
                                 "sills rescaled by 1/" + num(total) + " to a total sill of 1 (normal scores)"});
        }
    }
    return out;
}

Result<Converted<std::vector<GslibModel>>> to_gslib(const IndicatorModelSet& set, const ToGslibOptions& opt) {
    const bool sizes_ok = set.median_ik ? set.models.size() == 1 : set.models.size() == set.cutoffs.size();
    if (!sizes_ok)
        return refuse(kInvalidModel, set.median_ik ? "median IK needs exactly one model"
                                                   : "one model per cutoff is required (" +
                                                         std::to_string(set.cutoffs.size()) + " cutoffs, " +
                                                         std::to_string(set.models.size()) + " models)");
    for (std::size_t i = 0; i < set.cutoffs.size(); ++i) {
        if (!std::isfinite(set.cutoffs[i])) return refuse(kInvalidModel, "cutoffs must be finite");
        if (i > 0 && !(set.cutoffs[i] > set.cutoffs[i - 1]))
            return refuse(kInvalidModel, "cutoffs must be strictly increasing");
    }
    Converted<std::vector<GslibModel>> out;
    for (std::size_t k = 0; k < set.models.size(); ++k) {
        auto r = to_gslib(set.models[k], opt);
        const std::string who = set.median_ik ? std::string("median IK model") : "cutoff " + std::to_string(k + 1);
        if (!r) {
            auto e = r.error();
            e.message = who + ": " + e.message;
            return e;
        }
        for (auto& n : r->notes) out.notes.push_back({n.kind, who + ": " + n.text});
        out.value.push_back(std::move(r->value));
    }
    return out;
}

}  // namespace gw::convention
