// gw/model/persistence.hpp — stubs (contract C6). WS6 replaces the bodies.
#include "gw/model/persistence.hpp"

namespace gw::persistence {

nlohmann::json encode_header(const ProjectHeader& h) {
    return nlohmann::json{{"format", h.format}, {"version", h.version}};
}
Result<ProjectHeader> decode_header(const nlohmann::json&) { return not_implemented("decode_header"); }

int current_schema_version(ObjectKind) noexcept { return 1; }

nlohmann::json encode_object(const ObjectInfo&, const ObjectValue&) { return nlohmann::json::object(); }
Result<std::pair<ObjectInfo, ObjectValue>> decode_object(const nlohmann::json&, const Layout&) {
    return not_implemented("decode_object");
}
Result<nlohmann::json> migrate_payload(ObjectKind, nlohmann::json, int) {
    return not_implemented("migrate_payload");
}

Result<void> write_gwcol(const std::filesystem::path&, std::span<const Column>) {
    return not_implemented("write_gwcol");
}
Result<std::vector<Column>> read_gwcol(const std::filesystem::path&) { return not_implemented("read_gwcol"); }
Result<void> write_gwgrid(const std::filesystem::path&, const Grid&) { return not_implemented("write_gwgrid"); }
Result<Grid> read_gwgrid(const std::filesystem::path&) { return not_implemented("read_gwgrid"); }

Result<void> write_file_atomic(const std::filesystem::path&, std::span<const std::byte>) {
    return not_implemented("write_file_atomic");
}
Result<void> write_json_atomic(const std::filesystem::path&, const nlohmann::json&) {
    return not_implemented("write_json_atomic");
}
Result<void> pack_gwpz(const std::filesystem::path&, const std::filesystem::path&, bool) {
    return not_implemented("pack_gwpz");
}
Result<std::filesystem::path> unpack_gwpz(const std::filesystem::path&, const std::filesystem::path&) {
    return not_implemented("unpack_gwpz");
}
Result<std::vector<ObjectId>> import_vwproj(Project&, const std::filesystem::path&) {
    return not_implemented("import_vwproj");
}

}  // namespace gw::persistence
