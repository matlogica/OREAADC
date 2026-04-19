/*
 * Swaption Vol Probe trade implementation.
 */

#include <ored/portfolio/swaptionvolprobe.hpp>
#include <ored/utilities/parsers.hpp>
#include <ored/utilities/to_string.hpp>
#include <ored/marketdata/market.hpp>

namespace ore {
namespace data {

void SwaptionVolProbe::build(const QuantLib::ext::shared_ptr<EngineFactory>& engineFactory) {
    LOG("SwaptionVolProbe::build() " << id());

    auto market = engineFactory->market();
    std::string config = engineFactory->configuration(ore::data::MarketContext::pricing);

    // Get swaption vol surface from market
    auto volHandle = market->swaptionVol(volKey_, config);
    QL_REQUIRE(!volHandle.empty(), "SwaptionVolProbe: no swaption vol for " << volKey_);

    // Create probe instrument and engine
    auto inst = QuantLib::ext::make_shared<SwaptionVolProbeInstrument>();
    inst->setPricingEngine(
        QuantLib::ext::make_shared<SwaptionVolProbeEngine>(volHandle, optionTenor_, swapTenor_, scale_));

    instrument_ = QuantLib::ext::make_shared<VanillaInstrument>(inst);
    npvCurrency_ = currency_;
    notional_ = scale_;
    notionalCurrency_ = currency_;

    // Maturity = option date
    QuantLib::Date asof = QuantLib::Settings::instance().evaluationDate();
    maturity_ = asof + optionTenor_ + swapTenor_;

    LOG("SwaptionVolProbe::build() done, vol(" << optionTenor_ << "x" << swapTenor_
        << ") = " << inst->NPV() / scale_);
}

void SwaptionVolProbe::fromXML(XMLNode* node) {
    Trade::fromXML(node);
    XMLNode* data = XMLUtils::getChildNode(node, "SwaptionVolProbeData");
    QL_REQUIRE(data, "SwaptionVolProbe: no SwaptionVolProbeData node");

    currency_ = XMLUtils::getChildValue(data, "Currency", true);
    volKey_ = XMLUtils::getChildValue(data, "VolKey", true);
    optionTenor_ = parsePeriod(XMLUtils::getChildValue(data, "OptionTenor", true));
    swapTenor_ = parsePeriod(XMLUtils::getChildValue(data, "SwapTenor", true));

    std::string scaleStr = XMLUtils::getChildValue(data, "Scale", false);
    if (!scaleStr.empty())
        scale_ = parseReal(scaleStr);
}

XMLNode* SwaptionVolProbe::toXML(XMLDocument& doc) const {
    XMLNode* node = Trade::toXML(doc);
    XMLNode* data = doc.allocNode("SwaptionVolProbeData");
    XMLUtils::appendNode(node, data);

    XMLUtils::addChild(doc, data, "Currency", currency_);
    XMLUtils::addChild(doc, data, "VolKey", volKey_);
    XMLUtils::addChild(doc, data, "OptionTenor", ore::data::to_string(optionTenor_));
    XMLUtils::addChild(doc, data, "SwapTenor", ore::data::to_string(swapTenor_));
    XMLUtils::addChild(doc, data, "Scale", std::to_string(scale_));

    return node;
}

} // namespace data
} // namespace ore
