// VarioWin and Gridding Studio converters declared in
// gw/model/convention/convert.hpp — stubs. WS5 owns this directory; the real
// implementation includes vw/types/variogram_model.hpp and gs_gridding's
// variogram_models.hpp and links vw_core / gs_gridding into gw_engines.
#include "gw/model/convention/convert.hpp"

namespace gw::convention {

Result<Converted<VariogramModel>> from_variowin(const vw::VariogramModel&) {
    return not_implemented("from_variowin");
}
Result<std::vector<ConversionNote>> to_variowin(const VariogramModel&, vw::VariogramModel&, bool) {
    return not_implemented("to_variowin");
}
Result<Converted<VariogramModel>> from_gs2d(const gs::gridding::VariogramModel&) {
    return not_implemented("from_gs2d");
}
Result<std::vector<ConversionNote>> to_gs2d(const VariogramModel&, gs::gridding::VariogramModel&) {
    return not_implemented("to_gs2d");
}

}  // namespace gw::convention
