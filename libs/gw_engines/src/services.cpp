// gw/engines/services.hpp — ServiceRegistry, IOperation::run, names.
#include "gw/engines/services.hpp"

#include <algorithm>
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
    }
    return {};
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
