/*
 * Swaption Vol Probe — returns a single swaption volatility value as NPV.
 * Simplest possible instrument for validating AAD vol sensitivity correctness.
 * NPV = vol(optionTenor, swapTenor, strike) * scale
 * Scale factor (default 1e6) makes the vol visible in sensitivity reports.
 */

#pragma once

#include <ored/portfolio/trade.hpp>
#include <ql/termstructures/volatility/swaption/swaptionvolstructure.hpp>

namespace ore {
namespace data {

//! Minimal QuantLib instrument for the swaption vol probe
class SwaptionVolProbeInstrument : public QuantLib::Instrument {
public:
    class arguments : public QuantLib::PricingEngine::arguments {
    public:
        void validate() const override {}
    };

    class results : public QuantLib::Instrument::results {
    public:
        void reset() override { QuantLib::Instrument::results::reset(); }
    };

    typedef QuantLib::GenericEngine<arguments, results> engine;

    SwaptionVolProbeInstrument() {}
    bool isExpired() const override { return false; }
    void setupArguments(QuantLib::PricingEngine::arguments*) const override {}
};

//! Engine that returns a swaption volatility value from a vol surface
class SwaptionVolProbeEngine : public SwaptionVolProbeInstrument::engine {
public:
    SwaptionVolProbeEngine(const QuantLib::Handle<QuantLib::SwaptionVolatilityStructure>& vol,
                           const QuantLib::Period& optionTenor,
                           const QuantLib::Period& swapTenor,
                           QuantLib::Real scale = 1e6)
        : vol_(vol), optionTenor_(optionTenor), swapTenor_(swapTenor), scale_(scale) {
        registerWith(vol_);
    }

    void calculate() const override {
        // ATM vol (Null<Real>() strike)
        results_.value = vol_->volatility(optionTenor_, swapTenor_, QuantLib::Null<QuantLib::Real>(), true) * scale_;
    }

private:
    QuantLib::Handle<QuantLib::SwaptionVolatilityStructure> vol_;
    QuantLib::Period optionTenor_;
    QuantLib::Period swapTenor_;
    QuantLib::Real scale_;
};

//! Trade that returns a single swaption vol value as NPV
class SwaptionVolProbe : public Trade {
public:
    SwaptionVolProbe() : Trade("SwaptionVolProbe") {}

    void build(const QuantLib::ext::shared_ptr<EngineFactory>& engineFactory) override;
    void fromXML(XMLNode* node) override;
    XMLNode* toXML(XMLDocument& doc) const override;

private:
    std::string currency_;
    std::string volKey_;  // e.g. "USD-LIBOR-3M", "EUR" — key for market->swaptionVol()
    QuantLib::Period optionTenor_;
    QuantLib::Period swapTenor_;
    QuantLib::Real scale_ = 1e6;
};

} // namespace data
} // namespace ore
