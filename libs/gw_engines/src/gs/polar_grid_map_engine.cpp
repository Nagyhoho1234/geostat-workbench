// gs.polar_grid.map (contracts-v3): IVariogramMapEngine over the gs.polar_grid
// engine — N equal sectors over 180°, rasterised by rasterize_sector_curves.
// This is the Variogram Studio's map computation (E-WS9-5) behind the registry.
#include "gs_adapters.hpp"

#if defined(GW_HAVE_GS_GRIDDING)

namespace gw::engines::gsadapt {
namespace {

class PolarGridMapEngine final : public IVariogramMapEngine {
public:
    [[nodiscard]] std::string_view id() const override { return ids::kPolarGridMap; }
    [[nodiscard]] Result<VariogramMap> compute(const Dataset& data, const ExpVarParams& in, JobContext& ctx) override {
        if (in.variables.empty())
            return make_gw_error(ErrorCode::InvalidArgument, "gw.engines.no_variable", "variogram map: no variable");
        const int nsectors = in.polar_angle_sectors > 0 ? in.polar_angle_sectors : 18;
        ExpVarParams p = in;
        // N-32: two angular bins per sector, so the sector edges k·w ± w/2 fall on bin
        // edges. With one bin per sector the edges ran through bin centres and every
        // bin was selected by both neighbouring sectors (pairs counted twice).
        p.polar_angle_sectors = 2 * nsectors;
        p.directions.clear();
        const double half = 90.0 / nsectors;
        for (int k = 0; k < nsectors; ++k) {
            Direction3 d;
            d.azimuth = k * (180.0 / nsectors);
            d.az_tol = half;
            p.directions.push_back(d);
        }
        auto svc = make_polar_grid_engine();
        auto* engine = static_cast<IExperimentalEngine*>(svc.get());
        auto ev = engine->compute(data, p, ctx);
        if (!ev) return ev.error();
        return rasterize_sector_curves(*ev, nsectors);
    }
};

}  // namespace

std::unique_ptr<IService> make_polar_grid_map() { return std::make_unique<PolarGridMapEngine>(); }

}  // namespace gw::engines::gsadapt

#endif
