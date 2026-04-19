#include <ql/experimental/inflation/yoycapfloortermpricesurface.hpp>
#include <ql/termstructures/volatility/inflation/yoyinflationoptionletvolatilitystructure.hpp>
#include <ql/types.hpp>

namespace QuantExt {

class YoYOptionletSurfaceStripper {
public:
    QuantLib::ext::shared_ptr<QuantLib::YoYOptionletVolatilitySurface>
    operator()(const QuantLib::ext::shared_ptr<QuantLib::YoYCapFloorTermPriceSurface>& priceSurface,
               const QuantLib::ext::shared_ptr<QuantLib::YoYInflationIndex>& index,
               const QuantLib::Handle<QuantLib::YieldTermStructure>& discountCurve, Real accuracy,
               Real globalAccuracy, size_t maxAttemps, Real maxFactor, Real minFactor, bool dontThrow,
               size_t dontThrowSteps) const;
};
} // namespace QuantExt