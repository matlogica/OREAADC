/*
 Copyright (C) 2024 Quaternion Risk Management Ltd
 All rights reserved.

 This file is part of ORE, a free-software/open-source library
 for transparent pricing and risk analysis - http://opensourcerisk.org

 ORE is free software: you can redistribute it and/or modify it
 under the terms of the Modified BSD License.  You should have received a
 copy of the license along with this program.
 The license is also available online at <http://opensourcerisk.org>

 This program is distributed on the basis that it will form a useful
 contribution to risk analytics and model standardisation, but WITHOUT
 ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 FITNESS FOR A PARTICULAR PURPOSE. See the license for more details.
*/

#include <ored/marketdata/aadcloader.hpp>
#include <ored/marketdata/marketdatum.hpp>
#include <ql/quotes/simplequote.hpp>
#include <ql/AADCTask.hpp>

namespace ore {
namespace data {

AADCLoader::AADCLoader(const QuantLib::ext::shared_ptr<Loader>& source, const QuantLib::Date& asof) {
    for (const auto& md : source->loadQuotes(asof))
        add(md);
    for (const auto& f : source->loadFixings())
        addFixing(f.date, f.name, f.fixing);
    for (const auto& d : source->loadDividends())
        addDividend(d);
}

void AADCLoader::markQuoteIfRecording(const QuantLib::ext::shared_ptr<MarketDatum>& md) const {
#ifndef AADC_QL
    return;  // No-op in native mode
#else
    if (!idouble::isRecording())
        return;

    auto& registry = AADCKernelInputOutputRegistryInstance();

    // Skip IR quotes unless markIRQuotes is set. For SimMarket-based recording, IR
    // sensitivities come through DF-level or spread-quote inputs. For xVA, the chain is:
    // TodaysMarket IR quotes → yield curves → LGM parametrization → discountBond() → CVA.
    auto itype = md->instrumentType();
    if (!registry.markIRQuotes) {
        if (itype == MarketDatum::InstrumentType::ZERO ||
            itype == MarketDatum::InstrumentType::DISCOUNT ||
            itype == MarketDatum::InstrumentType::MM ||
            itype == MarketDatum::InstrumentType::FRA ||
            itype == MarketDatum::InstrumentType::IR_SWAP ||
            itype == MarketDatum::InstrumentType::BASIS_SWAP ||
            itype == MarketDatum::InstrumentType::BMA_SWAP ||
            itype == MarketDatum::InstrumentType::CC_BASIS_SWAP ||
            itype == MarketDatum::InstrumentType::CC_FIX_FLOAT_SWAP ||
            itype == MarketDatum::InstrumentType::OI_FUTURE ||
            itype == MarketDatum::InstrumentType::MM_FUTURE) {
            return;
        }
    }

    // Dedup using global registry's string-keyed map
    if (registry.input_index_str.count(md->name()))
        return;

    auto simpleQuote =
        QuantLib::ext::dynamic_pointer_cast<QuantLib::SimpleQuote>(md->quote().currentLink());
    if (!simpleQuote || !simpleQuote->isValid())
        return;

    // Store the idouble in a persistent vector BEFORE calling markAsInput().
    // This avoids AADC address collision: local variables share stack addresses
    // across calls, causing all inputs to map to the same workspace position.
    // Following the pattern of aadcRegisterMarketInput().
    //
    // NG PORT: the chunked `reserve(idx + 1024)` that used to sit here did NOT
    // prevent the problem it names — it merely made it periodic. Reserving on a
    // std::vector still REALLOCATES at each growth step, and every reallocation
    // moves the already-marked idoubles, orphaning the addresses aadc-ng
    // registered for them in its ptr-identity map (markAsInput passes `&val`).
    // Those inputs then drop off the tape and report zero adjoints.
    // `input_idoubles` is now a std::deque, whose push_back is specified not to
    // invalidate pointers to existing elements, so no reservation is needed or
    // wanted. See the container's declaration in ql/AADCTask.hpp.
    size_t idx = registry.input_idoubles.size();
    registry.input_idoubles.push_back(simpleQuote->value());
    auto aadcArg = registry.input_idoubles.back().markAsInput();
    simpleQuote->setValue(registry.input_idoubles.back());

    registry.input_index_str[md->name()] = idx;
    registry.inputs.push_back({md->name(), aadcArg});
    registry.input_values.push_back(registry.input_idoubles.back().val);
    registry.input_times.push_back(0.0);
    registry.input_types.push_back(AADCInputQuote);
#endif // AADC_QL
}

std::vector<QuantLib::ext::shared_ptr<MarketDatum>> AADCLoader::loadQuotes(const QuantLib::Date& d) const {
    auto result = InMemoryLoader::loadQuotes(d);
    for (const auto& md : result)
        markQuoteIfRecording(md);
    return result;
}

QuantLib::ext::shared_ptr<MarketDatum> AADCLoader::get(const std::string& name, const QuantLib::Date& d) const {
    auto md = InMemoryLoader::get(name, d);
    markQuoteIfRecording(md);
    return md;
}

std::set<QuantLib::ext::shared_ptr<MarketDatum>> AADCLoader::get(const std::set<std::string>& names,
                                                                  const QuantLib::Date& asof) const {
    auto result = InMemoryLoader::get(names, asof);
    for (const auto& md : result)
        markQuoteIfRecording(md);
    return result;
}

std::set<QuantLib::ext::shared_ptr<MarketDatum>> AADCLoader::get(const Wildcard& wildcard,
                                                                  const QuantLib::Date& asof) const {
    auto result = InMemoryLoader::get(wildcard, asof);
    for (const auto& md : result)
        markQuoteIfRecording(md);
    return result;
}

} // namespace data
} // namespace ore
