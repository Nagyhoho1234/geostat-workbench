// gw/model/ids.hpp — ObjectId, object kind names, Workbench error codes.
#include "gw/model/ids.hpp"

#include <array>
#include <random>
#include <string>

namespace gw {
namespace {

constexpr std::array<std::string_view, 15> kKindNames = {
    "dataset",          "variogram_model",  "indicator_model_set", "coregionalization_model",
    "experimental_variogram", "variogram_map", "grid_def",         "grid",
    "grid_stack",       "transform_table",  "decluster_result",    "cross_validation",
    "reproduction_check", "parameter_set",  "run_record",
};
static_assert(kKindNames.size() == static_cast<std::size_t>(ObjectKind::RunRecord) + 1);

int hex_value(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

}  // namespace

ObjectId ObjectId::generate() {
    thread_local std::mt19937_64 rng = [] {
        std::random_device rd;
        std::seed_seq seq{rd(), rd(), rd(), rd(), rd(), rd(), rd(), rd()};
        return std::mt19937_64(seq);
    }();
    ObjectId id;
    for (std::size_t i = 0; i < 16; i += 8) {
        const std::uint64_t v = rng();
        for (std::size_t k = 0; k < 8; ++k) id.bytes[i + k] = static_cast<std::uint8_t>(v >> (8 * k));
    }
    id.bytes[6] = static_cast<std::uint8_t>((id.bytes[6] & 0x0F) | 0x40);  // version 4
    id.bytes[8] = static_cast<std::uint8_t>((id.bytes[8] & 0x3F) | 0x80);  // RFC 4122 variant
    return id;
}

std::string ObjectId::to_string() const {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string s;
    s.reserve(36);
    for (std::size_t i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) s.push_back('-');
        s.push_back(kHex[bytes[i] >> 4]);
        s.push_back(kHex[bytes[i] & 0x0F]);
    }
    return s;
}

std::optional<ObjectId> ObjectId::parse(std::string_view text) {
    if (text.size() != 36) return std::nullopt;
    ObjectId id;
    std::size_t b = 0;
    for (std::size_t i = 0; i < 36;) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (text[i] != '-') return std::nullopt;
            ++i;
            continue;
        }
        const int hi = hex_value(text[i]);
        const int lo = hex_value(text[i + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;
        id.bytes[b++] = static_cast<std::uint8_t>((hi << 4) | lo);
        i += 2;
    }
    return id;
}

std::string_view object_kind_name(ObjectKind k) noexcept {
    const auto i = static_cast<std::size_t>(k);
    return i < kKindNames.size() ? kKindNames[i] : std::string_view{};
}

std::optional<ObjectKind> object_kind_from_name(std::string_view name) noexcept {
    for (std::size_t i = 0; i < kKindNames.size(); ++i)
        if (kKindNames[i] == name) return static_cast<ObjectKind>(i);
    return std::nullopt;
}

std::string_view detail_code(const Error& e) noexcept {
    std::string_view d = e.detail;
    if (d.substr(0, 3) != "gw.") return {};
    const auto end = d.find_first_of(": \t");
    return d.substr(0, end);
}

Error make_gw_error(ErrorCode code, std::string_view gw_code, std::string message) {
    return gs::core::make_error(code, std::move(message), std::string(gw_code));
}

Error not_implemented(std::string_view what) {
    return make_gw_error(ErrorCode::InvalidArgument, kNotImplemented,
                         std::string(what) + " is not implemented");
}

Error cancelled_error(std::string_view what) {
    return make_gw_error(ErrorCode::Cancelled, kCancelled, std::string(what) + " cancelled");
}

Error with_cancel_code(Error e) {
    if (e.code == ErrorCode::Cancelled && detail_code(e).empty())
        e.detail = e.detail.empty() ? std::string(kCancelled) : std::string(kCancelled) + ": " + e.detail;
    return e;
}

}  // namespace gw
