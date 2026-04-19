/*
 * LGM Alpha Probe trade implementation.
 */

#include <ored/portfolio/lgmalphaprobe.hpp>
#include <ored/portfolio/builders/swaption.hpp>
#include <ored/model/lgmbuilder.hpp>
#include <ored/utilities/parsers.hpp>
#include <ored/utilities/to_string.hpp>

namespace ore {
namespace data {

void LGMAlphaProbe::build(const QuantLib::ext::shared_ptr<EngineFactory>& engineFactory) {
    LOG("LGMAlphaProbe::build() " << id());

    // Get BermudanSwaption engine builder to trigger LGM calibration
    auto swaptionBuilder = QuantLib::ext::dynamic_pointer_cast<SwaptionEngineBuilder>(
        engineFactory->builder("BermudanSwaption"));
    QL_REQUIRE(swaptionBuilder, "LGMAlphaProbe: could not get BermudanSwaption engine builder");

    // Call engine() to trigger LGM calibration — returned engine is discarded.
    // Null<Real>() strikes → ATM calibration helpers
    std::vector<Real> atmStrikes(exerciseDates_.size(), QuantLib::Null<Real>());
    std::vector<Date> maturities(exerciseDates_.size(), probeMaturity_);
    swaptionBuilder->engine(id(), qualifier_, exerciseDates_, maturities,
                            atmStrikes, false, "", "");

    // Find the calibrated LGM model from the engine factory's model builders
    // Match by qualifier key to ensure EUR probe gets EUR model, USD gets USD model
    QuantLib::ext::shared_ptr<QuantExt::LGM> lgmModel;
    for (const auto& [key, builder] : engineFactory->modelBuilders()) {
        auto lgmBuilder = QuantLib::ext::dynamic_pointer_cast<ore::data::LgmBuilder>(builder);
        if (lgmBuilder) {
            LOG("LGMAlphaProbe: found LgmBuilder with key '" << key
                << "', currency = " << lgmBuilder->model()->parametrizationBase()->currency());
            if (lgmBuilder->model()->parametrizationBase()->currency().code() == currency_) {
                lgmModel = QuantLib::ext::dynamic_pointer_cast<QuantExt::LGM>(lgmBuilder->model());
                LOG("LGMAlphaProbe: matched LGM model for currency " << currency_);
                break;
            }
        }
    }
    QL_REQUIRE(lgmModel, "LGMAlphaProbe: could not find calibrated LGM model for " << currency_);

    auto nAlphas = lgmModel->parametrization()->parameterValues(0).size();
    QL_REQUIRE(alphaIndex_ < nAlphas,
               "LGMAlphaProbe: alphaIndex " << alphaIndex_ << " >= " << nAlphas);

    // Create probe instrument and engine
    auto inst = QuantLib::ext::make_shared<LGMAlphaProbeInstrument>(alphaIndex_);
    inst->setPricingEngine(QuantLib::ext::make_shared<LGMAlphaProbeEngine>(lgmModel));

    instrument_ = QuantLib::ext::make_shared<VanillaInstrument>(inst);
    npvCurrency_ = currency_;
    notional_ = 1.0;
    notionalCurrency_ = currency_;
    maturity_ = probeMaturity_;

    // Register model builder for recalibration during sensitivity analysis
    setSensitivityTemplate(*swaptionBuilder);
    addProductModelEngine(*swaptionBuilder);

    LOG("LGMAlphaProbe::build() done, alpha[" << alphaIndex_ << "] = "
        << inst->NPV());
}

void LGMAlphaProbe::fromXML(XMLNode* node) {
    Trade::fromXML(node);
    XMLNode* data = XMLUtils::getChildNode(node, "LGMAlphaProbeData");
    QL_REQUIRE(data, "LGMAlphaProbe: no LGMAlphaProbeData node");

    currency_ = XMLUtils::getChildValue(data, "Currency", true);
    qualifier_ = XMLUtils::getChildValue(data, "Qualifier", true);
    alphaIndex_ = parseInteger(XMLUtils::getChildValue(data, "AlphaIndex", true));
    probeMaturity_ = parseDate(XMLUtils::getChildValue(data, "Maturity", true));

    // Parse comma-separated exercise dates
    exerciseDates_.clear();
    std::string dateStr = XMLUtils::getChildValue(data, "ExerciseDates", true);
    std::istringstream iss(dateStr);
    std::string token;
    while (std::getline(iss, token, ',')) {
        auto start = token.find_first_not_of(" \t");
        auto end = token.find_last_not_of(" \t");
        if (start != std::string::npos)
            exerciseDates_.push_back(parseDate(token.substr(start, end - start + 1)));
    }
    QL_REQUIRE(!exerciseDates_.empty(), "LGMAlphaProbe: no exercise dates");
}

XMLNode* LGMAlphaProbe::toXML(XMLDocument& doc) const {
    XMLNode* node = Trade::toXML(doc);
    XMLNode* data = doc.allocNode("LGMAlphaProbeData");
    XMLUtils::appendNode(node, data);

    XMLUtils::addChild(doc, data, "Currency", currency_);
    XMLUtils::addChild(doc, data, "Qualifier", qualifier_);
    XMLUtils::addChild(doc, data, "AlphaIndex", static_cast<int>(alphaIndex_));
    XMLUtils::addChild(doc, data, "Maturity", ore::data::to_string(probeMaturity_));

    std::string dateStr;
    for (size_t i = 0; i < exerciseDates_.size(); ++i) {
        if (i > 0) dateStr += ",";
        dateStr += ore::data::to_string(exerciseDates_[i]);
    }
    XMLUtils::addChild(doc, data, "ExerciseDates", dateStr);

    return node;
}

} // namespace data
} // namespace ore
