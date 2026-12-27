// gw_engines/src/vw/normal_score.cpp — vw.nscore: VarioWin's weighted normal
// score transform (forward) and the GSLIB backtr back-transform (back).
#include "vw_adapters.hpp"

#if defined(GW_HAVE_VW_CORE)

#include "vw_common.hpp"

#include "vw/transform/data_transform.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <string>
#include <utility>

namespace gw::engines::vw_adapters {
namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

class NormalScore final : public ITransform {
public:
    [[nodiscard]] std::string_view id() const override { return ids::kNormalScore; }

    [[nodiscard]] Result<NscoreOutput> forward(const Dataset& ds, const NscoreParams& p,
                                               JobContext& ctx) override {
        if (ctx.is_cancelled()) return cancelled_error("vw.nscore");
        PointRequest req;
        req.variable = p.variable;
        req.weight_set = p.weight_set;
        req.tmin = p.tmin;
        req.tmax = p.tmax;
        req.min_weight = 1.0e-10;   // GSLIB nscore drops weights <= 1e-10
        auto pts = extract_points(ds, req);
        if (!pts) return pts.error();
        const auto& points = pts->data.points();
        if (points.size() < 2)
            return make_gw_error(ErrorCode::InvalidArgument, kTooFewData,
                                 "vw.nscore: fewer than two usable data for '" + p.variable + "'");

        std::vector<double> values, weights;
        values.reserve(points.size());
        weights.reserve(points.size());
        for (const auto& q : points) {
            values.push_back(q.values[0]);
            weights.push_back(q.weight);
        }
        std::vector<::vw::transform::NormalScoreLookupEntry> lookup;
        std::vector<double> scores;
        try {
            scores = ::vw::transform::applyNormalScoreTransform(values, weights, &lookup);
        } catch (const std::exception& e) {
            return bad_input(std::string("vw.nscore: ") + e.what());
        }

        NscoreOutput out;
        out.table.kind = TransformTable::Kind::NormalScore;
        out.table.source_variable = p.variable;
        out.table.weight_set = p.weight_set;
        out.table.table.reserve(lookup.size());
        for (const auto& e : lookup) out.table.table.emplace_back(e.originalValue, e.transformedValue);
        out.table.lower = p.lower;
        out.table.upper = p.upper;
        const auto [mn, mx] = std::minmax_element(values.begin(), values.end());
        out.table.zmin = p.zmin.value_or(*mn);
        out.table.zmax = p.zmax.value_or(*mx);
        if (auto v = validate_transform_table(out.table); !v) return v.error();

        out.scores.name = p.output_column.empty() ? p.variable + "_ns" : p.output_column;
        out.scores.values.assign(ds.row_count(), kNaN);
        for (std::size_t k = 0; k < scores.size(); ++k) out.scores.values[pts->rows[k]] = scores[k];
        ctx.report_progress(1.0, "vw.nscore");
        return out;
    }

    [[nodiscard]] Result<std::vector<double>> back(const TransformTable& table, std::span<const double> y,
                                                   JobContext& ctx) override {
        if (auto v = validate_transform_table(table); !v) return v.error();
        std::vector<double> z(y.size());
        const std::size_t step = std::max<std::size_t>(1, y.size() / 100);
        for (std::size_t i = 0; i < y.size(); ++i) {
            if (i % step == 0) {
                if (ctx.is_cancelled()) return cancelled_error("vw.nscore back-transform");
                ctx.report_progress(static_cast<double>(i) / static_cast<double>(y.size()), "vw.nscore");
            }
            z[i] = back_transform_value(table, y[i]);
        }
        ctx.report_progress(1.0, "vw.nscore");
        return z;
    }
};

}  // namespace

std::unique_ptr<ITransform> make_normal_score() { return std::make_unique<NormalScore>(); }

}  // namespace gw::engines::vw_adapters

#else

namespace gw::engines::vw_adapters {
std::unique_ptr<ITransform> make_normal_score() { return nullptr; }
}  // namespace gw::engines::vw_adapters

#endif  // GW_HAVE_VW_CORE
