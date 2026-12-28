// gw/engines/search.hpp — search from the model, normal-score sill policy (fix round B).
#include "gw/engines/search.hpp"

#include "gw/model/convention/convert.hpp"

#include <cmath>
#include <cstdio>

namespace gw::engines {

namespace {

std::string num(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.6g", v);
    return buf;
}

bool given(double r) { return r > 0.0 && r < 1e20; }

}  // namespace

ModelSearch search_from_models(std::span<const VariogramModel* const> models) {
    ModelSearch out;
    double best = -1.0;
    for (const VariogramModel* m : models) {
        if (!m) continue;
        for (std::size_t i = 0; i < m->structures.size(); ++i) {
            const double a = m->practical_range(i);
            // NaN (unbounded types) never wins: compare only finite ranges.
            if (!std::isfinite(a) || !(a > 0.0) || a <= best) continue;
            best = a;
            const auto& an = m->structures[i].aniso;
            out.radii = {a, a * an.anis1, a * an.anis2};
            out.angles = {an.azimuth, an.dip, an.plunge};
            out.bounded = true;
        }
    }
    return out;
}

ModelSearch search_from_model(const VariogramModel& model) {
    const VariogramModel* one[] = {&model};
    return search_from_models(one);
}

std::string fill_search_from_models(SearchParams& s, std::span<const VariogramModel* const> models, bool keep_angles) {
    const ModelSearch m = search_from_models(models);
    for (std::size_t i = 0; i < 3; ++i)
        if (!given(s.radii[i])) s.radii[i] = m.radii[i];
    if (!keep_angles) s.angles = m.angles;
    if (!m.bounded) {
        bool any_unlimited = false;
        for (double r : s.radii) any_unlimited = any_unlimited || !given(r);
        if (any_unlimited) return "search: the model has no bounded structure; radii not given are unlimited";
    }
    return {};
}

std::string fill_search_from_model(SearchParams& s, const VariogramModel& model, bool keep_angles) {
    const VariogramModel* one[] = {&model};
    return fill_search_from_models(s, one, keep_angles);
}

Result<VariogramModel> apply_normal_score_policy(const VariogramModel& model, SillPolicy policy, bool fold,
                                                 std::vector<std::string>& notes) {
    namespace conv = gw::convention;
    if (model.nugget_error > 0.0 && !fold)
        return make_gw_error(ErrorCode::InvalidArgument, conv::kErrorNugget,
                             "the model has an error nugget (" + num(model.nugget_error) +
                                 "); set 'fold error nugget' to simulate it as part of the nugget effect");
    VariogramModel m = model;
    if (model.nugget_error > 0.0) {
        // Folded as the GSLIB converter does (c0 = error + micro nugget), so
        // native and GSLIB sgsim simulate the same model.
        m.nugget_micro += m.nugget_error;
        m.nugget_error = 0.0;
        notes.push_back("approximation: error nugget " + num(model.nugget_error) +
                        " simulated as part of the nugget effect (fold error nugget)");
    }
    if (policy == SillPolicy::AsIs) {
        if (std::abs(m.total_sill() - 1.0) > 1e-6)
            notes.push_back("warning: total sill " + num(m.total_sill()) +
                            " used unchanged in normal-score space (sill policy as-is)");
        return m;
    }
    if (!m.bounded())
        return make_gw_error(ErrorCode::InvalidArgument, conv::kSillNotNormalized,
                             "an unbounded model has no total sill (unit sill required)");
    const double total = m.total_sill();
    if (!(total > 0.0)) return make_gw_error(ErrorCode::InvalidArgument, conv::kSillNotNormalized, "total sill is zero");
    if (std::abs(total - 1.0) <= 1e-6) return m;
    if (policy == SillPolicy::Require)
        return make_gw_error(ErrorCode::InvalidArgument, conv::kSillNotNormalized,
                             "total sill is " + num(total) +
                                 ", 1 is required (normal scores); choose sill policy rescale or as-is");
    m.nugget_error /= total;
    m.nugget_micro /= total;
    for (auto& st : m.structures)
        if (is_bounded(st.type)) st.sill /= total;
    notes.push_back("approximation: sills rescaled by 1/" + num(total) + " to a total sill of 1 (normal scores)");
    return m;
}

}  // namespace gw::engines
