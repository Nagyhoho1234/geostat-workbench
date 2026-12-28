// gw_engines/src/vw/lm_fitter.cpp — vw.lm: VarioWin's Levenberg–Marquardt
// auto-fit behind IVariogramFitter. The unified start model is converted to
// VarioWin's model with the C3 converters (to_variowin / from_variowin).
//
// Dispatch on the selected semivariogram curves (omnidirectional curves are
// isotropic and never count as a direction):
//   * any curve with dip != 0            -> autoFit3D (angles held fixed;
//                                           needs >= 3 directional curves)
//   * 2D, >= 3 directional curves        -> autoFitAnisotropic (fits the 2D
//                                           anisotropy angle and ratio)
//   * otherwise                          -> autoFitUnivariate on the
//                                           omnidirectional curve (or the one
//                                           with most pairs); anisotropy ratios
//                                           and angles kept from the start model
// Review services M3: FitSpec options this cannot honour are refused with
// gw.not_implemented (weighting other than pairs, fix_nugget, Linear with
// fix_types, free angles in 3D, fixed angles/ratios in the 2D anisotropic fit,
// free ratios from two directions). The error nugget is held, the result is the
// start model with the fitted parameters (types, vertical_defined, notes kept).
#include "vw_adapters.hpp"

#if defined(GW_HAVE_VW_CORE)

#include "vw_common.hpp"

#include "vw/model/auto_fit.hpp"
#include "vw/types/experimental_variogram.hpp"
#include "vw/types/variogram_model.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>

namespace gw::engines::vw_adapters {

namespace {

using ::vw::NestedStructure;

Error fit_error(ErrorCode code, std::string message) {
    return make_gw_error(code, kFitFailed, std::move(message));
}

bool semivariogram_like(Estimator e) noexcept {   // as gs.powell
    return e == Estimator::Semivariogram || e == Estimator::CrossSemivariogram ||
           e == Estimator::StandardizedSemivariogram || e == Estimator::Indicator;
}

std::int64_t total_pairs(const DirectionalCurve& c, double max_lag) {
    std::int64_t n = 0;
    for (const auto& l : c.lags)
        if (l.pairs > 0 && std::isfinite(l.value) && std::isfinite(l.mean_distance) &&
            (max_lag <= 0.0 || l.mean_distance <= max_lag))
            n += l.pairs;
    return n;
}

// 2D fits leave the vertical range and dip/plunge undefined: take them from
// the start structure (vertical range scaled with the fitted major range).
void restore_vertical(::vw::VariogramModel& fitted, const ::vw::VariogramModel& start) {
    std::vector<NestedStructure> s = fitted.structures();
    fitted.clearStructures();
    for (std::size_t i = 0; i < s.size(); ++i) {
        NestedStructure st = s[i];
        if (i < start.structures().size()) {
            const NestedStructure& s0 = start.structures()[i];
            st.ang2 = s0.ang2;
            st.ang3 = s0.ang3;
            if (st.type == ::vw::ModelType::Power) {
                st.rangeVert = st.rangeMajor;
            } else {
                const double ratio = s0.rangeMajor > 0.0 ? s0.rangeVert / s0.rangeMajor : 1.0;
                st.rangeVert = st.rangeMajor * (ratio > 0.0 ? ratio : 1.0);
            }
        } else {
            st.rangeVert = st.rangeMajor;
        }
        fitted.addStructure(st);
    }
}

class LmFitter final : public IVariogramFitter {
public:
    [[nodiscard]] std::string_view id() const override { return ids::kLevenbergMarquardt; }

    [[nodiscard]] Result<FitResult> fit(const ExperimentalVariogram& ev, const VariogramModel& start,
                                        const FitSpec& spec, JobContext& ctx) override {
        if (ctx.is_cancelled()) return cancelled_error("vw.lm");
        FitResult out;

        // ---- curves (the same policy as gs.powell) --------------------------------
        std::vector<std::size_t> idx = spec.curves;
        if (idx.empty())
            for (std::size_t i = 0; i < ev.curves.size(); ++i) idx.push_back(i);
        std::vector<const DirectionalCurve*> curves;
        for (const std::size_t i : idx) {
            if (i >= ev.curves.size()) return bad_input("vw.lm: curve index out of range");
            const auto& c = ev.curves[i];
            if (!semivariogram_like(c.est)) return not_implemented("vw.lm fit of covariance/correlogram curves");
            if (total_pairs(c, spec.max_lag) > 0) curves.push_back(&c);
        }
        if (curves.empty()) return bad_input("vw.lm: no semivariogram curve with pairs to fit");
        if (start.structures.empty()) return bad_input("vw.lm: the start model has no structure");

        // ---- options VarioWin's LM cannot honour: refused (review services M3) ----
        // The common contract (FitSpec) is honoured or the fit is refused with
        // gw.not_implemented, so vw.lm and gs.powell are interchangeable.
        if (spec.weighting != FitSpec::Weighting::Pairs)
            return not_implemented("vw.lm weights residuals by pair count only (weighting = pairs)");
        if (spec.fix_nugget) return not_implemented("vw.lm always fits the nugget (fix nugget)");
        if (spec.fix_types)
            for (const auto& st : start.structures)
                if (st.type == StructureType::Linear)
                    return not_implemented(
                        "vw.lm fits the exponent of a power structure, so a Linear structure cannot stay linear "
                        "(use gs.powell, or allow type changes)");

        // N-7: omnidirectional only when the dip is unconstrained too (or the curve is
        // horizontal), the predicate of gridded_engine/reproduction. A GSLIB vertical
        // curve (az_tol 90, dip 90, dip_tol 22.5) is directional.
        const auto is_omni = [](const DirectionalCurve* c) {
            return c->dir.az_tol >= 90.0 && (c->dir.dip_tol >= 90.0 || c->dir.dip == 0.0);
        };
        const bool mode3d = std::any_of(curves.begin(), curves.end(),
                                        [&](const DirectionalCurve* c) { return c->dir.dip != 0.0; });
        // Directional curves (omnidirectional ones are isotropic: never read as azimuth 0).
        std::vector<const DirectionalCurve*> directional;
        for (const auto* c : curves)
            if (!is_omni(c)) directional.push_back(c);
        std::set<double> azimuths;
        for (const auto* c : directional) azimuths.insert(std::fmod(std::fmod(c->dir.azimuth, 180.0) + 180.0, 180.0));
        const int usable = static_cast<int>(directional.size());
        const bool aniso2d = !mode3d && usable >= ::vw::model::kMinDirectionsForAnisotropicFit;
        if (mode3d) {
            if (usable < ::vw::model::kMinDirectionsForFit3D)
                return not_implemented("vw.lm: a 3D fit needs at least 3 directional curves with pairs");
            if (!spec.fix_angles) return not_implemented("vw.lm keeps the angles of a 3D model fixed (fix angles)");
            if (spec.fix_anisotropy_ratios)
                return not_implemented("vw.lm fits the ranges of a 3D model (fix anisotropy ratios)");
        } else if (aniso2d) {
            if (spec.fix_angles)
                return not_implemented("vw.lm fits the 2D anisotropy angle from 3 or more directions (fix angles)");
            if (spec.fix_anisotropy_ratios)
                return not_implemented("vw.lm fits the 2D anisotropy ratio from 3 or more directions "
                                       "(fix anisotropy ratios)");
        } else if (!spec.fix_anisotropy_ratios && azimuths.size() >= 2) {
            return not_implemented("vw.lm cannot fit an anisotropy ratio from two directions "
                                   "(fix anisotropy ratios, select one curve, or add a third direction)");
        }
        if (spec.tolerance != FitSpec{}.tolerance) out.notes.push_back("vw.lm: tolerance not used (VarioWin's own stop rule)");

        // ---- start model: the error nugget is held aside (as gs.powell does) ------
        VariogramModel folded = start;
        folded.nugget_micro = start.nugget_micro + start.nugget_error;
        folded.nugget_error = 0.0;
        ::vw::VariogramModel vstart;
        auto conv = convention::to_variowin(folded, vstart, false);
        if (!conv) return conv.error();
        for (auto& n : *conv) out.notes.push_back(n.text);

        // ---- unified curves -> VarioWin experimental variogram ------------------------
        const auto to_vw_dir = [&](const DirectionalCurve& c, bool with_dip) {
            ::vw::DirectionalVariogram d;
            d.directionDeg = azimuth_to_math_deg(c.dir.azimuth);
            if (with_dip) d.dipDeg = c.dir.dip;
            for (const auto& l : c.lags) {
                ::vw::VariogramLagBin b;
                // N-64: a non-finite bin (e.g. standardised by a zero variance) is skipped
                // like an empty one, as gs.powell does.
                const bool finite = std::isfinite(l.value) && std::isfinite(l.mean_distance);
                b.pairCount = l.pairs > 0 && finite ? static_cast<std::size_t>(l.pairs) : 0;
                b.meanDistance = l.mean_distance;
                b.variogramValue = l.value;
                d.lags.push_back(b);
            }
            return d;
        };
        if (directional.size() < curves.size() && (mode3d || aniso2d))
            out.notes.push_back("omnidirectional curves are not used by the directional fit");

        ::vw::model::AutoFitResult r;
        try {
            if (mode3d) {
                ::vw::ExperimentalVariogram vev;
                for (const auto* c : directional) vev.addDirection(to_vw_dir(*c, true));
                ::vw::model::AutoFitParams3D ap;
                ap.initialNugget = vstart.nugget();
                ap.maxLag = spec.max_lag;
                ap.maxIterations = spec.max_iterations;
                for (const auto& s : vstart.structures())
                    ap.structures.push_back({s.type, s.sill, s.rangeMajor, s.rangeMinor, s.rangeVert,
                                             s.angleDeg, s.ang2, s.ang3});
                r = ::vw::model::autoFit3D(vev, ap);
            } else if (aniso2d) {
                ::vw::ExperimentalVariogram vev;
                for (const auto* c : directional) vev.addDirection(to_vw_dir(*c, false));
                ::vw::model::AutoFitAnisotropicParams ap;
                ap.initialNugget = vstart.nugget();
                ap.maxLag = spec.max_lag;
                ap.maxIterations = spec.max_iterations;
                for (const auto& s : vstart.structures())
                    ap.structures.push_back({s.type, s.sill, s.rangeMajor, s.rangeMinor, s.angleDeg});
                r = ::vw::model::autoFitAnisotropic(vev, ap);
                restore_vertical(r.model, vstart);
            } else {
                // One curve: an omnidirectional one if selected, else the one with most pairs.
                std::vector<const DirectionalCurve*> pool;
                for (const auto* c : curves)
                    if (is_omni(c)) pool.push_back(c);
                if (pool.empty()) pool = curves;
                const DirectionalCurve* best = *std::max_element(
                    pool.begin(), pool.end(), [&](const DirectionalCurve* a, const DirectionalCurve* b) {
                        return total_pairs(*a, spec.max_lag) < total_pairs(*b, spec.max_lag);
                    });
                ::vw::model::AutoFitParams ap;
                ap.initialNugget = vstart.nugget();
                ap.maxLag = spec.max_lag;
                ap.maxIterations = spec.max_iterations;
                for (const auto& s : vstart.structures()) ap.structures.push_back({s.type, s.sill, s.rangeMajor});
                r = ::vw::model::autoFitUnivariate(to_vw_dir(*best, false), ap);
                // Keep the start model's anisotropy shape around the fitted major range.
                std::vector<NestedStructure> s = r.model.structures();
                r.model.clearStructures();
                for (std::size_t i = 0; i < s.size(); ++i) {
                    NestedStructure st = s[i];
                    const NestedStructure& s0 = vstart.structures()[i];
                    if (st.type != ::vw::ModelType::Power && s0.rangeMajor > 0.0) {
                        st.rangeMinor = st.rangeMajor * (s0.rangeMinor / s0.rangeMajor);
                        st.angleDeg = s0.angleDeg;
                    }
                    r.model.addStructure(st);
                }
                restore_vertical(r.model, vstart);
                out.notes.push_back(is_omni(best) ? std::string("fit on the omnidirectional curve; anisotropy ratios "
                                                                "and angles kept from the start model")
                                                  : "fit on one direction (azimuth " + std::to_string(best->dir.azimuth) +
                                                        "); anisotropy ratios and angles kept from the start model");
            }
        } catch (const std::invalid_argument& e) {
            return bad_input(std::string("vw.lm: ") + e.what());
        } catch (const std::exception& e) {
            return fit_error(ErrorCode::ConvergenceFailed, std::string("vw.lm: ") + e.what());
        }
        if (ctx.is_cancelled()) return cancelled_error("vw.lm");

        auto back = convention::from_variowin(r.model);
        if (!back) return back.error();
        for (auto& n : back->notes) out.notes.push_back(n.text);
        // ---- the start model with what LM fitted (review services M3 / D-11) -------
        // Kept from the start: structure types, nugget_error, vertical_defined,
        // notes; in 2D also the vertical anisotropy, dip and plunge.
        out.model = start;
        const double total_nugget = back->value.nugget_micro;
        out.model.nugget_micro = std::max(0.0, total_nugget - start.nugget_error);
        if (start.nugget_error > 0.0) {
            out.notes.push_back("nugget_error held at its start value; nugget_micro fitted");
            if (total_nugget < start.nugget_error)
                out.notes.push_back("warning: the fitted nugget is below the error nugget; nugget_micro set to 0");
        }
        if (back->value.structures.size() != start.structures.size())
            return fit_error(ErrorCode::ConvergenceFailed, "vw.lm: the fit changed the number of structures");
        for (std::size_t i = 0; i < start.structures.size(); ++i) {
            Structure& dst = out.model.structures[i];
            const Structure& fitted = back->value.structures[i];
            dst.sill = fitted.sill;
            if (fitted.type == StructureType::Power) {   // also a Linear start when types may change
                dst.type = StructureType::Power;
                dst.length = fitted.length;
                dst.power = fitted.power;
                continue;
            }
            dst.length = fitted.length;
            dst.aniso.azimuth = fitted.aniso.azimuth;
            dst.aniso.anis1 = fitted.aniso.anis1;
            if (mode3d) dst.aniso.anis2 = fitted.aniso.anis2;
        }
        if (auto v = out.model.validate(); !v) return v.error();
        out.objective = 2.0 * r.finalCost;
        out.iterations = r.iterations;
        out.converged = r.converged;
        if (r.stalled) out.notes.push_back("LM stalled (ill-conditioned normal equations)");
        ctx.report_progress(1.0, "vw.lm");
        return out;
    }
};

}  // namespace

std::unique_ptr<IVariogramFitter> make_lm_fitter() { return std::make_unique<LmFitter>(); }

}  // namespace gw::engines::vw_adapters

#else

namespace gw::engines::vw_adapters {
std::unique_ptr<IVariogramFitter> make_lm_fitter() { return nullptr; }
}  // namespace gw::engines::vw_adapters

#endif  // GW_HAVE_VW_CORE
