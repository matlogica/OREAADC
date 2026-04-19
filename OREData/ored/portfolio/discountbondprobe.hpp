/*
 * Discount Bond Probe — returns sum of DF(maturity_i) * notional as NPV.
 * Simplest possible instrument for validating AAD sensitivity correctness.
 * Single maturity: only 2 non-zero AAD sensitivities (bracketing curve nodes).
 * Multiple maturities: sensitivities to all bracketing node pairs.
 */

#pragma once

#include <ored/portfolio/trade.hpp>
#include <ql/termstructures/yieldtermstructure.hpp>

namespace ore {
namespace data {

//! Minimal QuantLib instrument for the discount bond probe
class DiscountBondProbeInstrument : public QuantLib::Instrument {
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

    DiscountBondProbeInstrument() {}
    bool isExpired() const override { return false; }
    void setupArguments(QuantLib::PricingEngine::arguments*) const override {}
};

//! Engine that returns sum of DF(maturity_i) * notional from a yield curve
class DiscountBondProbeEngine : public DiscountBondProbeInstrument::engine {
public:
    DiscountBondProbeEngine(const QuantLib::Handle<QuantLib::YieldTermStructure>& yts,
                            const std::vector<QuantLib::Date>& maturities, QuantLib::Real notional)
        : yts_(yts), maturities_(maturities), notional_(notional) {
        registerWith(yts_);
    }

    void calculate() const override {
        QuantLib::Real sum = 0.0;
        for (const auto& d : maturities_)
            sum += yts_->discount(d) * notional_;
        results_.value = sum;
    }

private:
    QuantLib::Handle<QuantLib::YieldTermStructure> yts_;
    std::vector<QuantLib::Date> maturities_;
    QuantLib::Real notional_;
};

//! Trade that returns discount factor(s) as NPV
class DiscountBondProbe : public Trade {
public:
    DiscountBondProbe() : Trade("DiscountBondProbe") {}

    void build(const QuantLib::ext::shared_ptr<EngineFactory>& engineFactory) override;
    void fromXML(XMLNode* node) override;
    XMLNode* toXML(XMLDocument& doc) const override;

private:
    std::string currency_;
    std::vector<QuantLib::Date> probeMaturities_;
    QuantLib::Real notional_ = 1.0;
};

} // namespace data
} // namespace ore
