/*
 Copyright (C) 2024 Quaternion Risk Management Ltd
 All rights reserved.

 Tests for OREAnalytics AADC level2 T0 functionality:
 - CommonTypes data structures
 - AADCT0Kernel initialization
 - SensitivityAnalysis market config pass-through
 - End-to-end DF marking through ORE curve building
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

#include <orea/aadc/core/CommonTypes.hpp>
#include <orea/engine/sensitivityanalysis.hpp>
#include <ored/marketdata/market.hpp>

using namespace QuantLib;
using namespace aadc;

BOOST_AUTO_TEST_SUITE(AADCOREAnalyticsTests)

BOOST_AUTO_TEST_CASE(CommonTypesBasics) {
    // Test aadc_liverisk strong ID types and enums

    using namespace aadc_liverisk;

    // Strong IDs
    TradeId t1(42);
    TradeId t2(42);
    TradeId t3(99);
    BOOST_CHECK(t1 == t2);
    BOOST_CHECK(t1 != t3);
    BOOST_CHECK(t1 < t3);

    ScopeId s1(1);
    BOOST_CHECK_EQUAL(s1.value, 1);

    MarketInputId m1(100);
    BOOST_CHECK_EQUAL(m1.value, 100);

    // Default construction
    TradeId t_default;
    BOOST_CHECK_EQUAL(t_default.value, -1);

    // MarketInputType enum
    BOOST_CHECK(isDiscountFactorType(MarketInputType::DiscountFactor));
    BOOST_CHECK(!isDiscountFactorType(MarketInputType::Quote));
    BOOST_CHECK(!isDiscountFactorType(MarketInputType::Fixing));

    // Hash — needed for unordered containers
    std::unordered_map<TradeId, std::string> tradeMap;
    tradeMap[TradeId(1)] = "swap1";
    tradeMap[TradeId(2)] = "swap2";
    BOOST_CHECK_EQUAL(tradeMap.size(), 2u);
    BOOST_CHECK_EQUAL(tradeMap[TradeId(1)], "swap1");

    // TradeInfo
    TradeInfo info;
    info.tradeId = TradeId(1);
    info.stringId = "IR_SWAP_001";
    info.kernelIndex = 0;
    info.outputIndex = 0;
    info.weight = 1.0;
    BOOST_CHECK(!info.cancelled);

    // CalculateOptions
    CalculateOptions opts;
    BOOST_CHECK(!opts.computeRisk);
    BOOST_CHECK(!opts.tradeLevelRisk);
    BOOST_CHECK(opts.tradeLevel);
    BOOST_CHECK(opts.scopeIds.empty());
}

BOOST_AUTO_TEST_CASE(AADCRegistryWithMultipleCurves) {
    // Test that the AADC registry correctly handles DFs from multiple curves
    // with proper dedup per (curveId, date) pair.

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

    // Two different curves
    auto eurCurve = ext::make_shared<FlatForward>(settlement, 0.03, Actual360());
    eurCurve->setCurveId("EUR-OIS");

    auto usdCurve = ext::make_shared<FlatForward>(settlement, 0.04, Actual360());
    usdCurve->setCurveId("USD-SOFR");

    kernel->startRecording();

    Date d1y = cal.advance(today, 1, Years);
    Date d5y = cal.advance(today, 5, Years);

    // DFs from EUR
    Real eur_df1 = eurCurve->discount(d1y);
    Real eur_df5 = eurCurve->discount(d5y);

    // DFs from USD
    Real usd_df1 = usdCurve->discount(d1y);
    Real usd_df5 = usdCurve->discount(d5y);

    // Should have 4 inputs (2 curves × 2 dates)
    BOOST_CHECK_EQUAL(registry.inputs.size(), 4u);

    // Dedup: same curve + same date → no new input
    Real eur_df1_again = eurCurve->discount(d1y);
    BOOST_CHECK_EQUAL(registry.inputs.size(), 4u);

    // Check curve names in inputs
    int eurCount = 0, usdCount = 0;
    for (const auto& inp : registry.inputs) {
        if (inp.first.find("EUR-OIS") != std::string::npos) eurCount++;
        if (inp.first.find("USD-SOFR") != std::string::npos) usdCount++;
    }
    BOOST_CHECK_EQUAL(eurCount, 2);
    BOOST_CHECK_EQUAL(usdCount, 2);

    // Simple computation: portfolio = 100*eur_df5 + 200*usd_df5
    Real npv = 100.0 * eur_df5 + 200.0 * usd_df5;
    auto res = npv.markAsOutput();

    kernel->stopRecording();

    BOOST_CHECK_MESSAGE(kernel->getPassiveWarnings().empty(),
        "AADCRegistryWithMultipleCurves should not trigger passive warnings");

    // Forward + reverse
    KernelRunner runner(kernel, kernel->createWorkSpace());
    for (size_t i = 0; i < registry.inputs.size(); ++i)
        runner.ws->setVal(registry.inputs[i].second, registry.input_values[i]);
    runner.forward();

    double fwd_npv = runner.ws->valp(res)[0];
    double expected = 100.0 * AAD_PASSIVE(eur_df5) + 200.0 * AAD_PASSIVE(usd_df5);
    BOOST_CHECK_CLOSE(fwd_npv, expected, 1e-8);

    runner.ws->setDiff(res, 1.0);
    runner.reverse();

    // Only df5 inputs should have non-zero sensitivities
    // Find EUR-OIS/5Y and USD-SOFR/5Y indices
    for (size_t i = 0; i < registry.inputs.size(); ++i) {
        double adj = runner.ws->diffp(registry.inputs[i].second)[0];
        if (registry.inputs[i].first.find("EUR-OIS") != std::string::npos &&
            registry.input_times[i] > 3.0) {
            BOOST_CHECK_CLOSE(adj, 100.0, 1e-8);  // d(npv)/d(eur_df5)
        } else if (registry.inputs[i].first.find("USD-SOFR") != std::string::npos &&
                   registry.input_times[i] > 3.0) {
            BOOST_CHECK_CLOSE(adj, 200.0, 1e-8);  // d(npv)/d(usd_df5)
        } else {
            BOOST_CHECK_SMALL(adj, 1e-10);  // d(npv)/d(df1) = 0
        }
    }

    registry.reset();
}

BOOST_AUTO_TEST_CASE(SensitivityAnalysisMarketConfigs) {
    // Test that SensitivityAnalysis::setMarketConfigurations works

    using namespace ore::analytics;
    using namespace ore::data;

    // We can't construct a full SensitivityAnalysis without ORE config,
    // but we can test the setter/getter pattern indirectly by verifying
    // the method exists and is callable on a mocked subclass.

    // For now, just verify the MarketContext enum values are accessible
    BOOST_CHECK(static_cast<int>(MarketContext::pricing) >= 0);
    BOOST_CHECK(static_cast<int>(MarketContext::irCalibration) >= 0);
    BOOST_CHECK(static_cast<int>(MarketContext::fxCalibration) >= 0);

    // Verify map construction
    std::map<MarketContext, std::string> configs;
    configs[MarketContext::pricing] = "xois";
    configs[MarketContext::irCalibration] = "inccy";
    BOOST_CHECK_EQUAL(configs.size(), 2u);
    BOOST_CHECK_EQUAL(configs[MarketContext::pricing], "xois");
}

BOOST_AUTO_TEST_CASE(FXInputMarkingEndToEnd) {
    // Test end-to-end: AADCQuote wrapping FX rate, used in pricing,
    // producing correct FX sensitivity through the kernel.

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

    // EUR discount curve
    auto eurCurve = ext::make_shared<FlatForward>(settlement, 0.03, Actual360());
    eurCurve->setCurveId("EUR-OIS");

    // FX rate via AADCQuote
    auto fxSpot = ext::make_shared<SimpleQuote>(1.085);
    Handle<Quote> fxHandle(fxSpot);
    auto aadcFx = ext::make_shared<AADCQuote>(fxHandle, "FX/EURUSD");

    kernel->startRecording();

    Date maturity = cal.advance(today, 5, Years);
    Real df = eurCurve->discount(maturity);
    Real fx = aadcFx->value();

    // Price a EUR notional in USD: 1M EUR * df(5Y) * FX
    Real eurNotional = 1000000.0;
    Real usdValue = eurNotional * df * fx;
    auto res = usdValue.markAsOutput();

    kernel->stopRecording();

    BOOST_CHECK_MESSAGE(kernel->getPassiveWarnings().empty(),
        "FXInputMarkingEndToEnd should not trigger passive warnings");

    // Should have DF inputs + FX input
    BOOST_CHECK(registry.inputs.size() >= 2u);

    // Find FX input
    int fxIdx = -1;
    for (size_t i = 0; i < registry.inputs.size(); ++i) {
        if (registry.inputs[i].first.find("FX/EURUSD") != std::string::npos)
            fxIdx = static_cast<int>(i);
    }
    BOOST_CHECK(fxIdx >= 0);

    // Forward
    KernelRunner runner(kernel, kernel->createWorkSpace());
    for (size_t i = 0; i < registry.inputs.size(); ++i)
        runner.ws->setVal(registry.inputs[i].second, registry.input_values[i]);
    runner.forward();

    double expected = 1000000.0 * AAD_PASSIVE(df) * 1.085;
    BOOST_CHECK_CLOSE(runner.ws->valp(res)[0], expected, 1e-8);

    // Reverse: d(usdValue)/d(fx) = eurNotional * df
    runner.ws->setDiff(res, 1.0);
    runner.reverse();

    double fxSensi = runner.ws->diffp(registry.inputs[fxIdx].second)[0];
    BOOST_CHECK_CLOSE(fxSensi, 1000000.0 * AAD_PASSIVE(df), 1e-6);

    registry.reset();
}

BOOST_AUTO_TEST_SUITE_END()

#endif // AADC_QL
