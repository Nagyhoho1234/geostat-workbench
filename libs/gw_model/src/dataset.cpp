// gw/model/dataset.hpp — trivial accessors (WS6 owns this file).
#include "gw/model/dataset.hpp"

namespace gw {

bool Dataset::is3d() const noexcept {
    auto it = roles.find(ColumnRole::Z);
    return it != roles.end() && !it->second.empty();
}

std::size_t Dataset::row_count() const noexcept {
    return columns.empty() ? 0 : columns.front().values.size();
}

const Column* Dataset::column(std::string_view n) const noexcept {
    for (const auto& c : columns)
        if (c.name == n) return &c;
    return nullptr;
}

std::optional<std::size_t> Dataset::column_index(std::string_view n) const noexcept {
    for (std::size_t i = 0; i < columns.size(); ++i)
        if (columns[i].name == n) return i;
    return std::nullopt;
}

const WeightSet* Dataset::weight_set(std::string_view n) const noexcept {
    for (const auto& w : weights)
        if (w.name == n) return &w;
    return nullptr;
}

}  // namespace gw
