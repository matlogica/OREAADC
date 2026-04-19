/*
 * LGM Alpha Probe trade type — returns a single calibrated LGM alpha
 * parameter as NPV. Used to diagnose AAD-vs-ORE-FD sensitivity mismatches
 * by isolating the calibration chain from pricing.
 */

#pragma once

#include <ored/portfolio/trade.hpp>
#include <qle/models/lgm.hpp>

namespace ore {
namespace data {

//! Minimal QuantLib instrument for the alpha probe
class LGMAlphaProbeInstrument : public QuantLib::Instrument {
public:
    class arguments : public QuantLib::PricingEngine::arguments {
    public:
        QuantLib::Size alphaIndex = 0;
        void validate() const override {}
    };

    class results : public QuantLib::Instrument::results {
    public:
        void reset() override { QuantLib::Instrument::results::reset(); }
    };

    typedef QuantLib::GenericEngine<arguments, results> engine;

    LGMAlphaProbeInstrument(QuantLib::Size alphaIndex = 0) : alphaIndex_(alphaIndex) {}

    bool isExpired() const override { return false; }

    void setupArguments(QuantLib::PricingEngine::arguments* args) const override {
        auto* a = dynamic_cast<arguments*>(args);
        QL_REQUIRE(a, "LGMAlphaProbeInstrument: wrong argument type");
        a->alphaIndex = alphaIndex_;
    }

private:
    QuantLib::Size alphaIndex_;
};

//! Engine that reads a single alpha from a calibrated LGM model
class LGMAlphaProbeEngine : public LGMAlphaProbeInstrument::engine {
public:
    explicit LGMAlphaProbeEngine(
        const QuantLib::ext::shared_ptr<QuantExt::LinearGaussMarkovModel>& model)
        : model_(model) {
        registerWith(model_);
    }

    void calculate() const override {
        auto alphas = model_->parametrization()->parameterValues(0);
        QL_REQUIRE(arguments_.alphaIndex < alphas.size(),
                   "LGMAlphaProbeEngine: alphaIndex " << arguments_.alphaIndex
                   << " >= " << alphas.size());
        // Scale alpha by 1e8 so NPV (~750,000) is visible at 2dp in ORE sensitivity reports
        results_.value = alphas[arguments_.alphaIndex] * 1e8;
    }

private:
    QuantLib::ext::shared_ptr<QuantExt::LinearGaussMarkovModel> model_;
};

//! Trade that returns a single calibrated LGM alpha parameter as NPV
class LGMAlphaProbe : public Trade {
public:
    LGMAlphaProbe() : Trade("LGMAlphaProbe") {}

    void build(const QuantLib::ext::shared_ptr<EngineFactory>& engineFactory) override;
    void fromXML(XMLNode* node) override;
    XMLNode* toXML(XMLDocument& doc) const override;

private:
    std::string currency_;
    std::string qualifier_;
    QuantLib::Size alphaIndex_ = 0;
    std::vector<QuantLib::Date> exerciseDates_;
    QuantLib::Date probeMaturity_;
};

} // namespace data
} // namespace ore
