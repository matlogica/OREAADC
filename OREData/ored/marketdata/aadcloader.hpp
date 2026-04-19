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

#pragma once

#include <ored/marketdata/inmemoryloader.hpp>

namespace ore {
namespace data {

//! Loader that lazily marks quote values as AADC inputs when accessed during recording.
/*!
 * Derives from InMemoryLoader so data can be populated outside AADC recording.
 * Overrides get() and loadQuotes() to automatically mark accessed quotes as AADC
 * inputs during recording. Only quotes actually requested by TodaysMarket curve
 * construction are marked, keeping the tape minimal.
 *
 * Uses the global AADCKernelInputOutputRegistry for dedup and storage — no local
 * state needed. Registry reset (before each recording) handles cleanup.
 *
 * Use with TodaysMarket(lazyBuild=true, preserveQuoteLinkage=true) so only
 * the curves you access are built, and they keep live Handle<Quote> linkage.
 *
 * \ingroup marketdata
 */
class AADCLoader : public InMemoryLoader {
public:
    AADCLoader() {}

    //! Populate from an existing loader
    AADCLoader(const QuantLib::ext::shared_ptr<Loader>& source, const QuantLib::Date& asof);

    //! Override: mark returned quotes as AADC inputs if recording is active
    std::vector<QuantLib::ext::shared_ptr<MarketDatum>> loadQuotes(const QuantLib::Date& d) const override;
    QuantLib::ext::shared_ptr<MarketDatum> get(const std::string& name, const QuantLib::Date& d) const override;
    std::set<QuantLib::ext::shared_ptr<MarketDatum>> get(const std::set<std::string>& names,
                                                         const QuantLib::Date& asof) const override;
    std::set<QuantLib::ext::shared_ptr<MarketDatum>> get(const Wildcard& wildcard,
                                                         const QuantLib::Date& asof) const override;

private:
    //! Mark a single MarketDatum's SimpleQuote as AADC input if not already marked
    void markQuoteIfRecording(const QuantLib::ext::shared_ptr<MarketDatum>& md) const;
};

} // namespace data
} // namespace ore
