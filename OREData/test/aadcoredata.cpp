/*
 Copyright (C) 2024 Quaternion Risk Management Ltd
 All rights reserved.

 Tests for OREData AADC level2 T0 functionality:
 - AADCLoader quote marking
 - AADCQuote lazy FX input marking
 - YieldCurve curveId propagation + DF marking
*/

#include <boost/test/unit_test.hpp>

#ifdef AADC_QL

#include <aadc/aadc.h>
#include <aadc/computeblocks/KernelRunner.hpp>
#include <ql/AADCTask.hpp>
#include <ql/quotes/simplequote.hpp>
#include <ql/quotes/aadcquote.hpp>
#include <ql/termstructures/yield/flatforward.hpp>
#include <ql/time/calendars/target.hpp>
#include <ql/time/daycounters/actual360.hpp>
#include <ql/settings.hpp>
#include <ored/marketdata/aadcloader.hpp>
#include <ored/marketdata/marketdatumparser.hpp>

using namespace QuantLib;
using namespace ore::data;
using namespace aadc;

BOOST_AUTO_TEST_SUITE(OREDataTestSuite)
BOOST_AUTO_TEST_SUITE(AADCOREDataTests)

BOOST_AUTO_TEST_CASE(AADCLoaderMarkQuotes) {
    // Test that AADCLoader marks accessed quotes as AADC inputs during recording
    // and correctly deduplicates.

    typedef __m256d mmType;

    auto& registry = AADCKernelInputOutputRegistryInstance();
    registry.reset();
    registry.task = AADCTaskIncrementalPricing;

    auto kernel = std::make_shared<AADCFunctions<mmType>>();
    registry.aadc_kernel = kernel;

    // Build a simple InMemoryLoader with some quotes
    auto baseLoader = QuantLib::ext::make_shared<InMemoryLoader>();
    Date asof(24, Mar, 2026);
    Settings::instance().evaluationDate() = asof;

    // Add some market data
    baseLoader->add(QuantLib::ext::make_shared<MarketDatum>(
        0.03, asof, "IR_SWAP/RATE/EUR/2D/6M/5Y",
        MarketDatum::QuoteType::RATE, MarketDatum::InstrumentType::IR_SWAP));
    baseLoader->add(QuantLib::ext::make_shared<MarketDatum>(
        120.5, asof, "EQUITY/PRICE/SP5/USD",
        MarketDatum::QuoteType::PRICE, MarketDatum::InstrumentType::EQUITY_SPOT));
    baseLoader->add(QuantLib::ext::make_shared<MarketDatum>(
        0.20, asof, "SWAPTION/RATE_LNVOL/EUR/5Y/10Y/ATM",
        MarketDatum::QuoteType::RATE_LNVOL, MarketDatum::InstrumentType::SWAPTION));

    AADCLoader loader(baseLoader, asof);

    // Before recording — access quotes should NOT mark
    auto quotes_before = loader.loadQuotes(asof);
    BOOST_CHECK_EQUAL(registry.inputs.size(), 0u);

    kernel->startRecording();

    // During recording — access quotes should mark non-IR
    auto quotes = loader.loadQuotes(asof);
    BOOST_CHECK_EQUAL(quotes.size(), 3u);

    // IR_SWAP should be skipped (markIRQuotes is false)
    // EQUITY_SPOT and SWAPTION should be marked
    BOOST_CHECK_EQUAL(registry.inputs.size(), 2u);

    // Dedup: access same quotes again
    auto quotes2 = loader.loadQuotes(asof);
    BOOST_CHECK_EQUAL(registry.inputs.size(), 2u);  // still 2

    // Check input names contain the right quote names
    bool foundEquity = false, foundSwaption = false;
    for (const auto& inp : registry.inputs) {
        if (inp.first.find("EQUITY") != std::string::npos) foundEquity = true;
        if (inp.first.find("SWAPTION") != std::string::npos) foundSwaption = true;
    }
    BOOST_CHECK(foundEquity);
    BOOST_CHECK(foundSwaption);

    kernel->stopRecording();

    kernel->printPassiveExtractLocations(std::cout, "AADCLoaderMarkQuotes");
    BOOST_CHECK_MESSAGE(kernel->getPassiveWarnings().empty(),
        "AADCLoader should not trigger passive warnings");

    registry.reset();
}

BOOST_AUTO_TEST_CASE(AADCLoaderMarkIRQuotes) {
    // Test that AADCLoader marks IR quotes when markIRQuotes=true

    typedef __m256d mmType;

    auto& registry = AADCKernelInputOutputRegistryInstance();
    registry.reset();
    registry.task = AADCTaskIncrementalPricing;
    registry.markIRQuotes = true;  // Enable IR marking (for xVA mode)

    auto kernel = std::make_shared<AADCFunctions<mmType>>();
    registry.aadc_kernel = kernel;

    auto baseLoader = QuantLib::ext::make_shared<InMemoryLoader>();
    Date asof(24, Mar, 2026);
    Settings::instance().evaluationDate() = asof;

    baseLoader->add(QuantLib::ext::make_shared<MarketDatum>(
        0.03, asof, "IR_SWAP/RATE/EUR/2D/6M/5Y",
        MarketDatum::QuoteType::RATE, MarketDatum::InstrumentType::IR_SWAP));

    AADCLoader loader(baseLoader, asof);

    kernel->startRecording();
    loader.loadQuotes(asof);

    // With markIRQuotes=true, IR_SWAP should be marked
    BOOST_CHECK_EQUAL(registry.inputs.size(), 1u);

    kernel->stopRecording();

    BOOST_CHECK_MESSAGE(kernel->getPassiveWarnings().empty(),
        "AADCLoaderMarkIRQuotes should not trigger passive warnings");

    registry.reset();
}

BOOST_AUTO_TEST_CASE(AADCQuoteFXWrapping) {
    // Test AADCQuote wrapping for FX rates — value() marks as input during recording,
    // deduplicates on subsequent calls, and produces correct sensitivities.

    typedef __m256d mmType;

    auto& registry = AADCKernelInputOutputRegistryInstance();
    registry.reset();
    registry.task = AADCTaskIncrementalPricing;

    auto kernel = std::make_shared<AADCFunctions<mmType>>();
    registry.aadc_kernel = kernel;

    // Create FX quote
    auto fxQuote = QuantLib::ext::make_shared<SimpleQuote>(1.085);
    Handle<Quote> fxHandle(fxQuote);
    auto aadcFx = QuantLib::ext::make_shared<AADCQuote>(fxHandle, "FX/EURUSD");

    kernel->startRecording();

    // First access marks as input
    Real fxVal = aadcFx->value();
    BOOST_CHECK_EQUAL(registry.inputs.size(), 1u);
    BOOST_CHECK(registry.inputs[0].first.find("FX/EURUSD") != std::string::npos);
    BOOST_CHECK_EQUAL(registry.input_types[0], AADCInputQuote);

    // Use in pricing: notional * fx
    Real notional = 1000000.0;
    Real result = notional * fxVal;
    auto res = result.markAsOutput();

    kernel->stopRecording();

    BOOST_CHECK_MESSAGE(kernel->getPassiveWarnings().empty(),
        "AADCQuote should not trigger passive warnings");

    // Forward + reverse
    KernelRunner runner(kernel, kernel->createWorkSpace());
    runner.ws->setVal(registry.inputs[0].second, 1.085);
    runner.forward();

    BOOST_CHECK_CLOSE(runner.ws->valp(res)[0], 1085000.0, 1e-10);

    runner.ws->setDiff(res, 1.0);
    runner.reverse();

    // d(notional * fx) / d(fx) = notional = 1000000
    BOOST_CHECK_CLOSE(runner.ws->diffp(registry.inputs[0].second)[0], 1000000.0, 1e-10);

    registry.reset();
}

BOOST_AUTO_TEST_CASE(YieldCurveDFMarkingWithCurveId) {
    // Test that a yield curve with curveId set registers DFs as AADC inputs
    // and produces correct DF sensitivities through the kernel.

    typedef __m256d mmType;

    auto& registry = AADCKernelInputOutputRegistryInstance();
    registry.reset();
    registry.task = AADCTaskIncrementalPricing;

    auto kernel = std::make_shared<AADCFunctions<mmType>>();
    registry.aadc_kernel = kernel;

    Calendar cal = TARGET();
    Date today(24, Mar, 2026);
    Settings::instance().evaluationDate() = today;
    Date settlement = cal.advance(today, 2, Days);

    auto curve = QuantLib::ext::make_shared<FlatForward>(settlement, 0.03, Actual360());
    curve->setCurveId("EUR-OIS");

    kernel->startRecording();

    // Get DFs at different dates — should register as inputs
    Date d1y = cal.advance(today, 1, Years);
    Date d5y = cal.advance(today, 5, Years);
    Date d10y = cal.advance(today, 10, Years);

    Real df1 = curve->discount(d1y);
    Real df5 = curve->discount(d5y);
    Real df10 = curve->discount(d10y);

    // Should have 3 registered inputs
    BOOST_CHECK_EQUAL(registry.inputs.size(), 3u);

    // All should be DF type
    for (size_t i = 0; i < registry.input_types.size(); ++i)
        BOOST_CHECK_EQUAL(registry.input_types[i], AADCInputDiscountFactor);

    // All should contain curve name
    for (const auto& inp : registry.inputs)
        BOOST_CHECK(inp.first.find("EUR-OIS") != std::string::npos);

    // Times should be increasing
    BOOST_CHECK(registry.input_times[0] < registry.input_times[1]);
    BOOST_CHECK(registry.input_times[1] < registry.input_times[2]);

    // Simple portfolio: bond value = 100 * df(10Y)
    Real bondValue = 100.0 * df10;
    auto bondRes = bondValue.markAsOutput();

    kernel->stopRecording();

    BOOST_CHECK_MESSAGE(kernel->getPassiveWarnings().empty(),
        "DF marking should not trigger passive warnings");

    // Forward
    KernelRunner runner(kernel, kernel->createWorkSpace());
    for (size_t i = 0; i < registry.inputs.size(); ++i)
        runner.ws->setVal(registry.inputs[i].second, registry.input_values[i]);
    runner.forward();

    double fwd_bond = runner.ws->valp(bondRes)[0];
    BOOST_CHECK_CLOSE(fwd_bond, 100.0 * AAD_PASSIVE(df10), 1e-8);

    // Reverse — d(bond)/d(df10) = 100, d(bond)/d(df1) = d(bond)/d(df5) = 0
    runner.ws->setDiff(bondRes, 1.0);
    runner.reverse();

    BOOST_CHECK_SMALL(runner.ws->diffp(registry.inputs[0].second)[0], 1e-10);  // df1 — not used
    BOOST_CHECK_SMALL(runner.ws->diffp(registry.inputs[1].second)[0], 1e-10);  // df5 — not used
    BOOST_CHECK_CLOSE(runner.ws->diffp(registry.inputs[2].second)[0], 100.0, 1e-8);  // df10

    registry.reset();
}

BOOST_AUTO_TEST_SUITE_END()
BOOST_AUTO_TEST_SUITE_END()

#endif // AADC_QL
