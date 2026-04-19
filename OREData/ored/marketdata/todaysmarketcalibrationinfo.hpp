/*
 Copyright (C) 2021 Quaternion Risk Management Ltd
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

/*! \file marketdata/todaysmarketcalibrationinfo.hpp
    \brief a container holding information on calibration results during the t0 market build
    \ingroup marketdata
*/

#pragma once

#include <ored/portfolio/cashflowutils.hpp>

#include <ql/math/array.hpp>
#include <ql/time/date.hpp>
#include <ql/time/period.hpp>
#include <ql/utilities/null.hpp>

#include <map>
#include <string>
#include <vector>
#include <ql/types.hpp>

namespace ore {
namespace data {

// yield curves

struct YieldCurveCalibrationInfo {
    virtual ~YieldCurveCalibrationInfo() {}

    // default periods to determine pillarDates relative to asof
    const static std::vector<QuantLib::Period> defaultPeriods;

    std::string dayCounter;
    std::string currency;

    // these are all curve pillar dates used for interpolation or overwritten by report config date list
    std::vector<QuantLib::Date> pillarDates;
    std::vector<Real> zeroRates;
    std::vector<Real> discountFactors;
    std::vector<Real> times;

    // a rate helper can have 0...n pillar dates associated to it in general
    std::vector<std::set<QuantLib::Date>> rateHelperPillarDates;
    std::vector<std::string> mdQuoteLabels;
    std::vector<Real> mdQuoteValues;
    std::vector<std::string> rateHelperTypes;
    std::vector<std::vector<TradeCashflowReportData>> rateHelperCashflows;
    std::vector<Real> rateHelperQuoteErrors;
};

struct FittedBondCurveCalibrationInfo : public YieldCurveCalibrationInfo {
    std::string fittingMethod;
    std::vector<Real> solution;
    int iterations = 0;
    Real costValue = QuantLib::Null<QuantLib::Real>();
    Real tolerance = QuantLib::Null<QuantLib::Real>();
    std::vector<std::string> securities;
    std::vector<QuantLib::Date> securityMaturityDates;
    std::vector<Real> marketPrices;
    std::vector<Real> modelPrices;
    std::vector<Real> marketYields;
    std::vector<Real> modelYields;
};

// inflation curves

struct InflationCurveCalibrationInfo {
    virtual ~InflationCurveCalibrationInfo() {}
    std::string dayCounter;
    std::string calendar;
    QuantLib::Date baseDate;
    std::vector<QuantLib::Date> pillarDates;
    std::vector<Real> times;
    std::vector<std::string> mdQuoteLabels;
    std::vector<Real> mdQuoteValues;
    std::vector<std::string> rateHelperTypes;
    std::vector<std::vector<TradeCashflowReportData>> rateHelperCashflows;
};

struct ZeroInflationCurveCalibrationInfo : public InflationCurveCalibrationInfo {
    Real baseCpi = 0.0;
    std::vector<Real> zeroRates;
    std::vector<Real> forwardCpis;
};

struct YoYInflationCurveCalibrationInfo : public InflationCurveCalibrationInfo {
    std::vector<Real> yoyRates;
};

// commodity curves

struct CommodityCurveCalibrationInfo {
    virtual ~CommodityCurveCalibrationInfo() = default;
    std::string dayCounter;
    std::string calendar;
    std::string currency;
    std::string interpolationMethod;
    std::vector<QuantLib::Date> pillarDates;
    std::vector<QuantLib::Real> futurePrices;
    std::vector<QuantLib::Real> times;
};

// fx, eq vols

struct FxEqCommVolCalibrationInfo {
    virtual ~FxEqCommVolCalibrationInfo() {}
    std::string dayCounter;
    std::string calendar;
    std::string atmType;
    std::string deltaType;
    std::string longTermAtmType;
    std::string longTermDeltaType;
    std::string switchTenor;
    std::string riskReversalInFavorOf;
    std::string butterflyStyle;
    bool isArbitrageFree;
    std::vector<QuantLib::Date> expiryDates;
    std::vector<Real> times;
    std::vector<std::string> deltas;
    std::vector<Real> moneyness;
    std::vector<Real> forwards;
    std::vector<std::vector<Real>> moneynessGridStrikes;
    std::vector<std::vector<Real>> moneynessGridProb;
    std::vector<std::vector<Real>> moneynessGridImpliedVolatility;
    std::vector<std::vector<Real>> deltaGridStrikes;
    std::vector<std::vector<Real>> deltaGridProb;
    std::vector<std::vector<Real>> deltaGridImpliedVolatility;
    std::vector<std::vector<Real>> deltaCallPrices;
    std::vector<std::vector<Real>> deltaPutPrices;
    std::vector<std::vector<Real>> moneynessCallPrices;
    std::vector<std::vector<Real>> moneynessPutPrices;
    std::vector<std::vector<bool>> moneynessGridCallSpreadArbitrage;
    std::vector<std::vector<bool>> moneynessGridButterflyArbitrage;
    std::vector<std::vector<bool>> moneynessGridCalendarArbitrage;
    std::vector<std::vector<bool>> deltaGridCallSpreadArbitrage;
    std::vector<std::vector<bool>> deltaGridButterflyArbitrage;
    std::vector<std::string> messages;
};

// ir vols

struct IrVolCalibrationInfo {
    virtual ~IrVolCalibrationInfo() {}
    std::string dayCounter;
    std::string calendar;
    bool isArbitrageFree;
    std::vector<QuantLib::Date> expiryDates;
    std::vector<QuantLib::Period> underlyingTenors;
    std::string volatilityType;
    std::vector<Real> times;
    std::vector<Real> strikeSpreads;
    std::vector<Real> strikes;
    std::vector<std::vector<Real>> forwards;
    std::vector<std::vector<std::vector<Real>>> strikeSpreadGridStrikes;
    std::vector<std::vector<std::vector<Real>>> strikeSpreadGridProb;
    std::vector<std::vector<std::vector<Real>>> strikeSpreadGridImpliedVolatility;
    std::vector<std::vector<std::vector<Real>>> strikeGridStrikes;
    std::vector<std::vector<std::vector<Real>>> strikeGridProb;
    std::vector<std::vector<std::vector<Real>>> strikeGridImpliedVolatility;
    std::vector<std::vector<std::vector<bool>>> strikeSpreadGridCallSpreadArbitrage;
    std::vector<std::vector<std::vector<bool>>> strikeSpreadGridButterflyArbitrage;
    std::vector<std::vector<std::vector<bool>>> strikeGridCallSpreadArbitrage;
    std::vector<std::vector<std::vector<bool>>> strikeGridButterflyArbitrage;
    std::vector<std::string> messages;
};

// cpi vols

struct CpiVolCalibrationInfo {
    std::string dayCounter;
    std::string calendar;
    bool isArbitrageFree;
    std::vector<QuantLib::Date> expiryDates;
    std::vector<QuantLib::Date> optionObservationDates;
    std::vector<Real> times;
    std::vector<Real> optionLifeTimes;
    std::vector<Real> forwards;
    std::vector<Real> strikes;
    std::vector<std::vector<Real>> strikeGridProb;
    std::vector<std::vector<Real>> strikeGridImpliedVolatility;
    std::vector<std::vector<bool>> strikeGridCallSpreadArbitrage;
    std::vector<std::vector<bool>> strikeGridButterflyArbitrage;
    std::vector<Real> forwardCPI;
    std::vector<std::vector<Real>> strikeCPI;
};

// main container

struct TodaysMarketCalibrationInfo {
    QuantLib::Date asof;
    // discount, index and yield curves
    std::map<std::string, QuantLib::ext::shared_ptr<YieldCurveCalibrationInfo>> yieldCurveCalibrationInfo;
    // equity dividend yield curves
    std::map<std::string, QuantLib::ext::shared_ptr<YieldCurveCalibrationInfo>> dividendCurveCalibrationInfo;
    // inflation curves
    std::map<std::string, QuantLib::ext::shared_ptr<InflationCurveCalibrationInfo>> inflationCurveCalibrationInfo;
    // commodity curves
    std::map<std::string, QuantLib::ext::shared_ptr<CommodityCurveCalibrationInfo>> commodityCurveCalibrationInfo;
    // fx vols
    std::map<std::string, QuantLib::ext::shared_ptr<FxEqCommVolCalibrationInfo>> fxVolCalibrationInfo;
    // eq vols
    std::map<std::string, QuantLib::ext::shared_ptr<FxEqCommVolCalibrationInfo>> eqVolCalibrationInfo;
    // ir vols (swaption, capfloor)
    std::map<std::string, QuantLib::ext::shared_ptr<IrVolCalibrationInfo>> irVolCalibrationInfo;
    // comm vols
    std::map<std::string, QuantLib::ext::shared_ptr<FxEqCommVolCalibrationInfo>> commVolCalibrationInfo;
    // cpi vols
    std::map<std::string, QuantLib::ext::shared_ptr<CpiVolCalibrationInfo>> cpiVolCalibrationInfo;
};

} // namespace data
} // namespace ore
