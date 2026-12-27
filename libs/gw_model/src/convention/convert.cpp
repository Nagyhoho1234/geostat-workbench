// gw/model/convention/convert.hpp — GSLIB converters, stubs (WS5 owns this
// directory). VarioWin/GS converters: libs/gw_engines/src/convention/.
#include "gw/model/convention/convert.hpp"

namespace gw::convention {

Result<Converted<VariogramModel>> from_gslib(const GslibModel&, bool) { return not_implemented("from_gslib"); }
Result<Converted<GslibModel>> to_gslib(const VariogramModel&, const ToGslibOptions&) {
    return not_implemented("to_gslib");
}
Result<Converted<std::vector<GslibModel>>> to_gslib(const IndicatorModelSet&, const ToGslibOptions&) {
    return not_implemented("to_gslib(IndicatorModelSet)");
}

}  // namespace gw::convention
