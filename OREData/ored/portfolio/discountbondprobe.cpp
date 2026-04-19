/*
 * Discount Bond Probe implementation.
 */

#include <ored/portfolio/discountbondprobe.hpp>
#include <ored/utilities/parsers.hpp>
#include <ored/utilities/to_string.hpp>
#include <ored/portfolio/enginefactory.hpp>

#include <sstream>

namespace ore {
namespace data {

void DiscountBondProbe::build(const QuantLib::ext::shared_ptr<EngineFactory>& engineFactory) {
    LOG("DiscountBondProbe::build() " << id());

    QL_REQUIRE(!probeMaturities_.empty(), "DiscountBondProbe: no maturities specified");

    auto discountCurve = engineFactory->market()->discountCurve(currency_,
        engineFactory->configuration(MarketContext::pricing));

    auto inst = QuantLib::ext::make_shared<DiscountBondProbeInstrument>();
    inst->setPricingEngine(
        QuantLib::ext::make_shared<DiscountBondProbeEngine>(discountCurve, probeMaturities_, notional_));

    instrument_ = QuantLib::ext::make_shared<VanillaInstrument>(inst);
    npvCurrency_ = currency_;
    Trade::notional_ = notional_ * probeMaturities_.size();
    notionalCurrency_ = currency_;
    maturity_ = probeMaturities_.back();

    LOG("DiscountBondProbe::build() done, " << probeMaturities_.size()
        << " maturities, NPV = " << inst->NPV());
}

void DiscountBondProbe::fromXML(XMLNode* node) {
    Trade::fromXML(node);
    XMLNode* data = XMLUtils::getChildNode(node, "DiscountBondProbeData");
    QL_REQUIRE(data, "DiscountBondProbe: no DiscountBondProbeData node");

    currency_ = XMLUtils::getChildValue(data, "Currency", true);
    notional_ = parseReal(XMLUtils::getChildValue(data, "Notional", true));

    probeMaturities_.clear();

    // Try comma-separated Maturities first, fall back to single Maturity
    std::string maturitiesStr = XMLUtils::getChildValue(data, "Maturities", false);
    if (!maturitiesStr.empty()) {
        std::istringstream iss(maturitiesStr);
        std::string token;
        while (std::getline(iss, token, ',')) {
            auto start = token.find_first_not_of(" \t");
            auto end = token.find_last_not_of(" \t");
            if (start != std::string::npos)
                probeMaturities_.push_back(parseDate(token.substr(start, end - start + 1)));
        }
    } else {
        probeMaturities_.push_back(parseDate(XMLUtils::getChildValue(data, "Maturity", true)));
    }

    QL_REQUIRE(!probeMaturities_.empty(), "DiscountBondProbe: no maturities parsed");
}

XMLNode* DiscountBondProbe::toXML(XMLDocument& doc) const {
    XMLNode* node = Trade::toXML(doc);
    XMLNode* data = doc.allocNode("DiscountBondProbeData");
    XMLUtils::appendNode(node, data);

    XMLUtils::addChild(doc, data, "Currency", currency_);

    if (probeMaturities_.size() == 1) {
        XMLUtils::addChild(doc, data, "Maturity", ore::data::to_string(probeMaturities_[0]));
    } else {
        std::string dateStr;
        for (size_t i = 0; i < probeMaturities_.size(); ++i) {
            if (i > 0) dateStr += ",";
            dateStr += ore::data::to_string(probeMaturities_[i]);
        }
        XMLUtils::addChild(doc, data, "Maturities", dateStr);
    }

    XMLUtils::addChild(doc, data, "Notional", notional_);

    return node;
}

} // namespace data
} // namespace ore
