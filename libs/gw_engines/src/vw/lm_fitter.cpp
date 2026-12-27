// gw_engines/src/vw/lm_fitter.cpp — vw.lm: VarioWin's Levenberg–Marquardt
// auto-fit behind IVariogramFitter. The unified start model is converted to
// VarioWin's model with the C3 converters (to_variowin / from_variowin).
//
// Dispatch on the selected semivariogram curves:
//   * any curve with dip != 0            -> autoFit3D (angles held fixed;
//                                           needs >= 3 usable directions)
//   * 2D, >= 3 usable directions         -> autoFitAnisotropic (fits the 2D
//                                           anisotropy angle; see notes)
//   * otherwise                          -> autoFitUnivariate on the curve with
//                                           the most pairs; anisotropy ratios
//                                           and angles kept from the start model
#include "vw_adapters.hpp"

#if defined(GW_HAVE_VW_CORE)

#include "vw_common.hpp"

#include "vw/model/auto_fit.hpp"
#include "vw/types/experimental_variogram.hpp"
#include "vw/types/variogram_model.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>

namespace gw::engines::vw_adapters {

VariowinConverters& variowin_converters() noexcept {
    static VariowinConverters converters;
    return converters;
}

namespace {

using ::vw::NestedStructure;

Error fit_error(ErrorCode code, std::string message) {
    return make_gw_error(code, kFitFailed, std::move(message));
}

std::int64_t total_pairs(const DirectionalCurve& c, double max_lag) {
    std::int64_t n = 0;
    for (const auto& l : c.lags)
        if (l.pairs > 0 && (max_lag <= 0.0 || l.mean_distance <= max_lag)) n += l.pairs;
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

        // ---- curves ------------------------------------------------------------
        std::vector<std::size_t> idx = spec.curves;
        if (idx.empty())
            for (std::size_t i = 0; i < ev.curves.size(); ++i) idx.push_back(i);
        std::vector<const DirectionalCurve*> curves;
        for (const std::size_t i : idx) {
            if (i >= ev.curves.size()) return bad_input("vw.lm: curve index out of range");
            const auto& c = ev.curves[i];
            if (c.est != Estimator::Semivariogram && c.est != Estimator::Indicator &&
                c.est != Estimator::StandardizedSemivariogram) {
                out.notes.push_back("curve " + std::to_string(i) + " skipped: not a semivariogram");
                continue;
            }
            if (total_pairs(c, spec.max_lag) > 0) curves.push_back(&c);
        }
        if (curves.empty()) return bad_input("vw.lm: no semivariogram curve with pairs to fit");

        // ---- start model -------------------------------------------------------
        ::vw::VariogramModel vstart;
        auto conv = variowin_converters().to(start, vstart, false);
        if (!conv) return conv.error();
        for (auto& n : *conv) out.notes.push_back(n.text);
        if (vstart.structures().empty()) return bad_input("vw.lm: the start model has no structure");

        const bool mode3d = std::any_of(curves.begin(), curves.end(),
                                        [](const DirectionalCurve* c) { return c->dir.dip != 0.0; });
        const int usable = static_cast<int>(curves.size());

        // ---- unsupported options -> notes -----------------------------------------
        if (spec.weighting != FitSpec::Weighting::Pairs)
            out.notes.push_back("VarioWin LM weights residuals by pair count; requested weighting ignored");
        if (spec.fix_nugget) out.notes.push_back("VarioWin LM always fits the nugget; fix_nugget ignored");
        if (spec.fix_anisotropy_ratios)
            out.notes.push_back("VarioWin LM fits anisotropy ranges; fix_anisotropy_ratios ignored");

        // ---- unified curves -> VarioWin experimental variogram ------------------------
        const auto to_vw_dir = [&](const DirectionalCurve& c, bool with_dip) {
            ::vw::DirectionalVariogram d;
            d.directionDeg = azimuth_to_math_deg(c.dir.azimuth);
            if (with_dip) d.dipDeg = c.dir.dip;
            for (const auto& l : c.lags) {
                ::vw::VariogramLagBin b;
                b.pairCount = l.pairs > 0 ? static_cast<std::size_t>(l.pairs) : 0;
                b.meanDistance = l.mean_distance;
                b.variogramValue = l.value;
                d.lags.push_back(b);
            }
            return d;
        };

        ::vw::model::AutoFitResult r;
        try {
            if (mode3d) {
                if (usable < ::vw::model::kMinDirectionsForFit3D)
                    return bad_input("vw.lm: a 3D fit needs at least 3 directions with pairs");
                ::vw::ExperimentalVariogram vev;
                for (const auto* c : curves) vev.addDirection(to_vw_dir(*c, true));
                ::vw::model::AutoFitParams3D ap;
                ap.initialNugget = vstart.nugget();
                ap.maxLag = spec.max_lag;
                ap.maxIterations = spec.max_iterations;
                for (const auto& s : vstart.structures())
                    ap.structures.push_back({s.type, s.sill, s.rangeMajor, s.rangeMinor, s.rangeVert,
                                             s.angleDeg, s.ang2, s.ang3});
                if (!spec.fix_angles) out.notes.push_back("VarioWin 3D LM keeps the angles fixed");
                r = ::vw::model::autoFit3D(vev, ap);
            } else if (usable >= ::vw::model::kMinDirectionsForAnisotropicFit) {
                ::vw::ExperimentalVariogram vev;
                for (const auto* c : curves) vev.addDirection(to_vw_dir(*c, false));
                ::vw::model::AutoFitAnisotropicParams ap;
                ap.initialNugget = vstart.nugget();
                ap.maxLag = spec.max_lag;
                ap.maxIterations = spec.max_iterations;
                for (const auto& s : vstart.structures())
                    ap.structures.push_back({s.type, s.sill, s.rangeMajor, s.rangeMinor, s.angleDeg});
                if (spec.fix_angles)
                    out.notes.push_back(
                        "warning: VarioWin 2D LM fits the anisotropy angle; fix_angles not honoured");
                r = ::vw::model::autoFitAnisotropic(vev, ap);
                restore_vertical(r.model, vstart);
            } else {
                const DirectionalCurve* best = *std::max_element(
                    curves.begin(), curves.end(), [&](const DirectionalCurve* a, const DirectionalCurve* b) {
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
                out.notes.push_back("isotropic fit on one direction (azimuth " +
                                    std::to_string(best->dir.azimuth) +
                                    "); anisotropy ratios and angles kept from the start model");
            }
        } catch (const std::invalid_argument& e) {
            return bad_input(std::string("vw.lm: ") + e.what());
        } catch (const std::exception& e) {
            return fit_error(ErrorCode::ConvergenceFailed, std::string("vw.lm: ") + e.what());
        }
        if (ctx.is_cancelled()) return cancelled_error("vw.lm");

        auto back = variowin_converters().from(r.model);
        if (!back) return back.error();
        out.model = std::move(back->value);
        out.model.nugget_error = 0.0;
        out.model.notes = start.notes;
        for (auto& n : back->notes) out.notes.push_back(n.text);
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
VariowinConverters& variowin_converters() noexcept {
    static VariowinConverters converters;
    return converters;
}
std::unique_ptr<IVariogramFitter> make_lm_fitter() { return nullptr; }
}  // namespace gw::engines::vw_adapters

#endif  // GW_HAVE_VW_CORE
