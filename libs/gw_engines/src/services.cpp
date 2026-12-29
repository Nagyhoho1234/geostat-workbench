// gw/engines/services.hpp — ServiceRegistry, IOperation::run, names.
#include "gw/engines/services.hpp"

#include "gw/model/number_text.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <string_view>
#include <utility>

namespace gw::engines {

std::string_view service_kind_name(ServiceKind k) noexcept {
    switch (k) {
        case ServiceKind::Operation: return "operation";
        case ServiceKind::ExperimentalEngine: return "experimental_engine";
        case ServiceKind::VariogramFitter: return "variogram_fitter";
        case ServiceKind::Declusterer: return "declusterer";
        case ServiceKind::Transform: return "transform";
        case ServiceKind::Estimator: return "estimator";
        case ServiceKind::Simulator: return "simulator";
        case ServiceKind::VariogramMapEngine: return "variogram_map_engine";
        case ServiceKind::Interpolator: return "interpolator";
        case ServiceKind::Cokriger: return "cokriger";
        case ServiceKind::IndicatorKriger: return "indicator_kriger";
    }
    return {};
}

std::string_view cokrige_type_name(CokrigeParams::Type t) noexcept {
    switch (t) {
        case CokrigeParams::Type::Simple: return "simple";
        case CokrigeParams::Type::OrdinaryStandardized: return "ordinary";
        case CokrigeParams::Type::OrdinaryTraditional: return "ordinary-traditional";
    }
    return {};
}

std::optional<CokrigeParams::Type> cokrige_type_from_name(std::string_view s) noexcept {
    for (auto t : {CokrigeParams::Type::Simple, CokrigeParams::Type::OrdinaryStandardized,
                   CokrigeParams::Type::OrdinaryTraditional})
        if (cokrige_type_name(t) == s) return t;
    return std::nullopt;
}

std::string_view indicator_krige_type_name(IndicatorKrigeParams::Type t) noexcept {
    return t == IndicatorKrigeParams::Type::Simple ? "simple" : "ordinary";
}

std::optional<IndicatorKrigeParams::Type> indicator_krige_type_from_name(std::string_view s) noexcept {
    if (s == "simple" || s == "sk") return IndicatorKrigeParams::Type::Simple;
    if (s == "ordinary" || s == "ok") return IndicatorKrigeParams::Type::Ordinary;
    return std::nullopt;
}

std::string indicator_band_name(double cutoff) { return "prob_le_" + text::format_number(cutoff, 9); }

Result<void> validate_indicator_models(const IndicatorModelSet& set) {
    const auto bad = [](std::string msg) {
        return make_gw_error(ErrorCode::InvalidArgument, kBadIndicatorModels, std::move(msg));
    };
    if (set.cutoffs.empty()) return bad("the indicator model set has no cutoffs");
    for (std::size_t k = 0; k < set.cutoffs.size(); ++k) {
        if (!std::isfinite(set.cutoffs[k])) return bad("cutoff " + std::to_string(k + 1) + " is not a number");
        if (k > 0 && !(set.cutoffs[k] > set.cutoffs[k - 1]))
            return bad("the cutoffs must be strictly ascending (cutoff " + std::to_string(k + 1) + ")");
    }
    const std::size_t want = set.median_ik ? 1 : set.cutoffs.size();
    if (set.median_ik ? set.models.empty() : set.models.size() != want)
        return bad(set.median_ik ? std::string("median indicator kriging needs one model")
                                 : "one variogram model per cutoff is needed (" + std::to_string(set.models.size()) +
                                       " models, " + std::to_string(set.cutoffs.size()) + " cutoffs)");
    for (std::size_t k = 0; k < (set.median_ik ? 1 : set.models.size()); ++k) {
        if (auto v = set.models[k].validate(); !v) return v.error();
        if (!set.models[k].bounded())
            return bad("indicator variogram model " + std::to_string(k + 1) +
                       " is unbounded (power, linear or logarithmic structure)");
    }
    return {};
}

Result<std::vector<double>> indicator_global_cdf(const Dataset& ds, const IndicatorModelSet& set,
                                                 const IndicatorKrigeParams& p, std::vector<std::string>* notes) {
    const auto bad = [](std::string msg) {
        return make_gw_error(ErrorCode::InvalidArgument, kBadIndicatorModels, std::move(msg));
    };
    const std::size_t n = set.cutoffs.size();
    if (!p.global_cdf.empty()) {
        if (p.global_cdf.size() != n)
            return bad("give one global cdf value per cutoff (" + std::to_string(n) + "), or none");
        for (double f : p.global_cdf)
            if (!(f >= 0.0 && f <= 1.0)) return bad("global cdf values must lie in [0, 1]");
        if (notes) notes->push_back("global cdf as given");
        return p.global_cdf;
    }
    const Column* c = ds.column(p.variable);
    if (!c) return make_gw_error(ErrorCode::InvalidArgument, gw::kUnknownColumn,
                                 "no column named '" + p.variable + "'");
    const WeightSet* ws = nullptr;
    if (p.weight_set) {
        ws = ds.weight_set(*p.weight_set);
        if (!ws) return make_gw_error(ErrorCode::InvalidArgument, gw::kUnknownColumn,
                                      "no weight set named '" + *p.weight_set + "'");
    }
    std::vector<double> cdf(n, 0.0);
    double wsum = 0.0;
    for (std::size_t i = 0; i < c->values.size(); ++i) {
        const double z = c->values[i];
        if (!std::isfinite(z) || z < p.tmin || z >= p.tmax) continue;
        const double w = ws ? (i < ws->w.size() ? ws->w[i] : 0.0) : 1.0;
        if (!(w > 0.0) || !std::isfinite(w)) continue;
        wsum += w;
        for (std::size_t k = 0; k < n; ++k) cdf[k] += w * indicator_code(z, set.cutoffs[k]);
    }
    if (!(wsum > 0.0)) return make_gw_error(ErrorCode::InvalidArgument, "gw.engines.no_data",
                                            "no valid data of '" + p.variable + "' for the global cdf");
    std::string list;
    for (std::size_t k = 0; k < n; ++k) {
        cdf[k] /= wsum;
        list += (k ? " " : "") + text::format_number(cdf[k], 4);
    }
    if (notes)
        notes->push_back(std::string("global cdf from the data (") +
                         (ws ? "declustering weights '" + *p.weight_set + "'" : std::string("equal weights")) +
                         "): " + list);
    return cdf;
}

Result<nlohmann::json> resolve_interpolation_options(const std::vector<InterpolationParam>& params,
                                                     const nlohmann::json& options) {
    const auto bad = [](std::string msg) { return make_gw_error(ErrorCode::InvalidArgument, kBadOption, std::move(msg)); };
    if (!options.is_null() && !options.is_object()) return bad("method options must be a JSON object");
    // Retired options: accepted and ignored, so that RunRecords of older
    // projects still re-run. `use_outside_data` was gs.min_curvature's
    // lattice extension to the data outside the grid, removed at m11 (D48: not
    // Surfer's rule); no other method has used the key.
    static constexpr std::array<std::string_view, 1> kRetiredOptions{"use_outside_data"};
    if (options.is_object())
        for (const auto& item : options.items()) {
            const bool known =
                std::any_of(params.begin(), params.end(), [&](const InterpolationParam& p) { return p.key == item.key(); });
            const bool retired = std::find(kRetiredOptions.begin(), kRetiredOptions.end(), item.key()) !=
                                 kRetiredOptions.end();
            if (!known && !retired) return bad("unknown option '" + item.key() + "'");
        }
    nlohmann::json out = nlohmann::json::object();
    for (const auto& p : params) {
        const nlohmann::json& v = options.is_object() && options.contains(p.key) ? options[p.key] : p.default_value;
        using T = InterpolationParam::Type;
        switch (p.type) {
            case T::Number:
            case T::Integer: {
                if (!v.is_number()) return bad("option '" + p.key + "' expects a number");
                const double d = v.get<double>();
                if (!std::isfinite(d)) return bad("option '" + p.key + "' must be finite");
                if (p.type == T::Integer && d != std::floor(d)) return bad("option '" + p.key + "' expects an integer");
                if (d < p.min || d > p.max)
                    return bad("option '" + p.key + "' = " + v.dump() + " is outside [" + nlohmann::json(p.min).dump() +
                               ", " + nlohmann::json(p.max).dump() + "]");
                if (p.type == T::Integer) out[p.key] = static_cast<std::int64_t>(d);
                else out[p.key] = d;
                break;
            }
            case T::Boolean:
                if (!v.is_boolean()) return bad("option '" + p.key + "' expects true or false");
                out[p.key] = v.get<bool>();
                break;
            case T::Choice: {
                if (!v.is_string()) return bad("option '" + p.key + "' expects one of its choices");
                const auto s = v.get<std::string>();
                if (std::find(p.choices.begin(), p.choices.end(), s) == p.choices.end()) {
                    std::string list;
                    for (const auto& c : p.choices) list += (list.empty() ? "" : ", ") + c;
                    return bad("option '" + p.key + "' is one of: " + list);
                }
                out[p.key] = s;
                break;
            }
        }
    }
    return out;
}

Result<std::vector<ObjectId>> IOperation::run(Project& project, const nlohmann::json& bound_values,
                                              JobContext& ctx) {
    auto prepared = prepare(project, bound_values);
    if (!prepared) return prepared.error();
    if (auto r = (*prepared)->compute(ctx); !r) return r.error();
    return (*prepared)->commit(project);
}

struct ServiceRegistry::Impl {
    struct Entry {
        ServiceInfo info;
        Factory factory;
    };
    std::vector<Entry> entries;   // registration order

    const Entry* find(std::string_view id) const {
        for (const auto& e : entries)
            if (e.info.id == id) return &e;
        return nullptr;
    }
};

ServiceRegistry::ServiceRegistry() : impl_(std::make_unique<Impl>()) {}
ServiceRegistry::~ServiceRegistry() = default;

Result<void> ServiceRegistry::add(ServiceInfo info, Factory factory) {
    if (info.id.empty() || !factory)
        return make_gw_error(ErrorCode::InvalidArgument, "gw.engines.bad_service", "empty id or factory");
    if (impl_->find(info.id))
        return make_gw_error(ErrorCode::InvalidArgument, kDuplicateService, "service already registered: " + info.id);
    impl_->entries.push_back({std::move(info), std::move(factory)});
    return {};
}

std::vector<ServiceInfo> ServiceRegistry::list(ServiceKind kind) const {
    std::vector<ServiceInfo> out;
    for (const auto& e : impl_->entries)
        if (e.info.kind == kind) out.push_back(e.info);
    return out;
}

std::optional<ServiceInfo> ServiceRegistry::info(std::string_view id) const {
    if (const auto* e = impl_->find(id)) return e->info;
    return std::nullopt;
}

std::optional<std::string> ServiceRegistry::default_id(ServiceKind kind) const {
    const Impl::Entry* first = nullptr;
    for (const auto& e : impl_->entries) {
        if (e.info.kind != kind) continue;
        if (e.info.is_default) return e.info.id;
        if (!first) first = &e;
    }
    if (first) return first->info.id;
    return std::nullopt;
}

std::unique_ptr<IService> ServiceRegistry::create(ServiceKind kind, std::string_view id) const {
    const auto* e = impl_->find(id);
    if (!e || e->info.kind != kind) return nullptr;
    return e->factory();
}

void register_gridded_services(ServiceRegistry&);   // WS12 (src/gridded/, gw/engines/gridded.hpp)

void register_engine_services(ServiceRegistry& registry) {
    register_gs_services(registry);
    register_vw_services(registry);
    register_gridded_services(registry);
}

}  // namespace gw::engines
