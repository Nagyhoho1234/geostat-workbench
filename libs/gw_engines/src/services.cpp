// gw/engines/services.hpp — ServiceRegistry, IOperation::run, names.
#include "gw/engines/services.hpp"

#include <algorithm>
#include <cmath>
#include <map>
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

Result<nlohmann::json> resolve_interpolation_options(const std::vector<InterpolationParam>& params,
                                                     const nlohmann::json& options) {
    const auto bad = [](std::string msg) { return make_gw_error(ErrorCode::InvalidArgument, kBadOption, std::move(msg)); };
    if (!options.is_null() && !options.is_object()) return bad("method options must be a JSON object");
    if (options.is_object())
        for (const auto& item : options.items()) {
            const bool known =
                std::any_of(params.begin(), params.end(), [&](const InterpolationParam& p) { return p.key == item.key(); });
            if (!known) return bad("unknown option '" + item.key() + "'");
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
