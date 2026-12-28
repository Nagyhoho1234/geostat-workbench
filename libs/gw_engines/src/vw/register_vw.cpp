// Registration of the VarioWin adapters (WS4 owns src/vw/):
// vw.directional, vw.lm, vw.declus.cell, vw.declus.polygon, vw.nscore.
// Nothing is registered when vw_core is not linked (GW_CONTRACTS_ONLY);
// vw.declus.polygon only when GEOS is available.
#include "gw/engines/services.hpp"

#include "vw_adapters.hpp"

#include <memory>
#include <string>

namespace gw::engines {

void register_vw_services(ServiceRegistry& registry) {
    using namespace vw_adapters;
    if (!make_directional_engine()) return;   // vw_core not linked

    // Wave 4 (E-G-1, provisional): the default experimental engine.
    (void)registry.add({std::string(ids::kDirectional), ServiceKind::ExperimentalEngine,
                        "Directional variogram (VarioWin, gamv semantics)", true},
                       [] { return std::unique_ptr<IService>(make_directional_engine()); });
    (void)registry.add({std::string(ids::kLevenbergMarquardt), ServiceKind::VariogramFitter,
                        "Levenberg-Marquardt fit (VarioWin)", false},
                       [] { return std::unique_ptr<IService>(make_lm_fitter()); });
    (void)registry.add({std::string(ids::kCellDeclus), ServiceKind::Declusterer,
                        "Cell declustering (VarioWin / GSLIB declus)", true},
                       [] { return std::unique_ptr<IService>(make_cell_declusterer()); });
    if (make_polygon_declusterer()) {
        (void)registry.add({std::string(ids::kPolygonDeclus), ServiceKind::Declusterer,
                            "Polygonal declustering (VarioWin)", false},
                           [] { return std::unique_ptr<IService>(make_polygon_declusterer()); });
    }
    (void)registry.add({std::string(ids::kNormalScore), ServiceKind::Transform,
                        "Normal score transform (VarioWin + GSLIB back-transform)", true},
                       [] { return std::unique_ptr<IService>(make_normal_score()); });
}

}  // namespace gw::engines
