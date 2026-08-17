/*
 Copyright (C) 2016 Quaternion Risk Management Ltd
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

#include <ql/event.hpp>

#include <qle/pricingengines/discountingfxforwardengine.hpp>
#include <qle/instruments/cashflowresults.hpp>

namespace QuantExt {

DiscountingFxForwardEngine::DiscountingFxForwardEngine(
    const Currency& ccy1, const Handle<YieldTermStructure>& currency1Discountcurve, const Currency& ccy2,
    const Handle<YieldTermStructure>& currency2Discountcurve, const Handle<Quote>& spotFX, const Date& settlementDate,
    const Date& npvDate, const Handle<YieldTermStructure>& discountCurve)
    : ccy1_(ccy1), currency1Discountcurve_(currency1Discountcurve), ccy2_(ccy2),
      currency2Discountcurve_(currency2Discountcurve), spotFX_(spotFX), settlementDate_(settlementDate),
      npvDate_(npvDate), discountCurve_(discountCurve) {
    registerWith(currency1Discountcurve_);
    registerWith(currency2Discountcurve_);
    registerWith(spotFX_);
    registerWith(discountCurve_);
}

void DiscountingFxForwardEngine::calculate() const {
    Date npvDate = npvDate_;
    if (npvDate == Null<Date>()) {
        npvDate = currency1Discountcurve_->referenceDate();
    }
    Date settlementDate = settlementDate_;
    if (settlementDate == Null<Date>()) {
        settlementDate = npvDate;
    }

    Real tmpNominal1, tmpNominal2;
    bool tmpPayCurrency1;
    if (ccy1_ == arguments_.currency1) {
        QL_REQUIRE(ccy2_ == arguments_.currency2, "mismatched currency pairs ("
                                                      << ccy1_ << "," << ccy2_ << ") in the engine and ("
                                                      << arguments_.currency1 << "," << arguments_.currency2
                                                      << ") in the instrument");
        tmpNominal1 = arguments_.nominal1;
        tmpNominal2 = arguments_.nominal2;
        tmpPayCurrency1 = arguments_.payCurrency1;
    } else {
        QL_REQUIRE(ccy1_ == arguments_.currency2 && ccy2_ == arguments_.currency1,
                   "mismatched currency pairs (" << ccy1_ << "," << ccy2_ << ") in the engine and ("
                                                 << arguments_.currency1 << "," << arguments_.currency2
                                                 << ") in the instrument");
        tmpNominal1 = arguments_.nominal2;
        tmpNominal2 = arguments_.nominal1;
        tmpPayCurrency1 = !arguments_.payCurrency1;
    }

    QL_REQUIRE(!currency1Discountcurve_.empty() && !currency2Discountcurve_.empty(),
               "Discounting term structure handle is empty.");

    QL_REQUIRE(currency1Discountcurve_->referenceDate() == currency2Discountcurve_->referenceDate(),
               "Term structures should have the same reference date.");

    QL_REQUIRE(arguments_.payDate >= currency1Discountcurve_->referenceDate(),
               "FX forward maturity should exceed or equal the "
               "discount curve reference date.");

    results_.value = 0.0;
    results_.fairForwardRate = ExchangeRate(ccy2_, ccy1_, tmpNominal1 / tmpNominal2); // strike rate
    results_.additionalResults["fairForwardRate"] = tmpNominal1 / tmpNominal2;
    results_.additionalResults["currency[1]"] = ccy1_.code();
    results_.additionalResults["currency[2]"] = ccy2_.code();

    ext::optional<bool> includeToday = Settings::instance().includeTodaysCashFlows();
    if (!detail::simple_event(arguments_.payDate).hasOccurred(settlementDate, includeToday)) {
        Real disc1near = currency1Discountcurve_->discount(npvDate);
        Real disc1far = currency1Discountcurve_->discount(arguments_.payDate);
        Real disc2near = currency2Discountcurve_->discount(npvDate);
        Real disc2far = currency2Discountcurve_->discount(arguments_.payDate);
        Real fxfwd = disc1near / disc1far * disc2far / disc2near * spotFX_->value();

        // settle ccy is ccy1 if no pay ccy provided
        Currency settleCcy = arguments_.payCcy.empty() ? ccy1_ : arguments_.payCcy;
        bool settleCcy1 = ccy1_ == settleCcy;

        Real discNear = settleCcy1 ? disc1near : disc2near;
        Real discFar = settleCcy1 ? disc1far : disc2far;
        Real fx1 = settleCcy1 ? Real(1.0) : fxfwd;
        Real fx2 = settleCcy1 ? 1.0 / fxfwd : Real(1.0);

        QL_REQUIRE(arguments_.isPhysicallySettled || arguments_.payDate <= arguments_.fixingDate ||
                       arguments_.fxIndex != nullptr,
                   "If pay date (" << arguments_.payDate << ") is strictly after fixing date (" << arguments_.fixingDate
                                   << "), an FX Index must be given for a cash-settled FX Forward.");
        if (!arguments_.isPhysicallySettled && arguments_.payDate >= arguments_.fixingDate &&
            arguments_.fxIndex != nullptr) {
            fx1 = settleCcy1 ? Real(1.0) : arguments_.fxIndex->fixing(arguments_.fixingDate);
            fx2 = settleCcy1 ? arguments_.fxIndex->fixing(arguments_.fixingDate) : Real(1.0);
            fxfwd = arguments_.fxIndex->fixing(arguments_.fixingDate);
        }

        // populate cashflow results
        std::vector<CashFlowResults> cashFlowResults;
        CashFlowResults cf1, cf2;
        cf1.payDate = arguments_.payDate;
        cf1.type = "Notional";
        cf2.payDate = arguments_.payDate;
        cf2.type = "Notional";
        if (!arguments_.isPhysicallySettled) {
            if (arguments_.payDate >= arguments_.fixingDate) {
                cf1.fixingDate = arguments_.fixingDate;
                cf2.fixingDate = arguments_.fixingDate;
            }
            // NO AAD_PASSIVE on these four.
            //
            // fx1/fx2 derive from fxfwd, which is
            //   disc1near/disc1far * disc2far/disc2near * spotFX_->value()
            // i.e. a live function of both discount curves and FX spot (or, on
            // the fxIndex path above, of a fixing). Wrapping these in
            // AAD_PASSIVE froze a genuinely live value: every CashFlowResults
            // field is a QuantLib::Real (= idouble under AADC_QL), so the
            // wrapper was never needed to compile -- it silently pinned the
            // cash-settled amount and fixing to their record-time values, and
            // any market tick afterwards reported a stale amount while the NPV
            // moved. AADC_ASSERT/AAD_PASSIVE_SAFE are not substitutes here:
            // these values are report OUTPUTS, not control flow or I/O.
            cf1.fixingValue = 1.0 / fx1;
            cf2.fixingValue = 1.0 / fx2;
            cf1.amount = (tmpPayCurrency1 ? -1.0 : 1.0) * tmpNominal1 / fx1;
            cf2.amount = (tmpPayCurrency1 ? -1.0 : 1.0) * (-tmpNominal2 / fx2);
            cf1.currency = settleCcy.code();
            cf2.currency = settleCcy.code();
        } else {
            // Physically settled: these two ARE the contractual notionals, so
            // they are constants and stay constants. AAD_PASSIVE was redundant
            // rather than harmful -- but it is not free, because it registers a
            // passive-extraction site with a source location, so a book of FX
            // forwards filled the passive report with entries that look like
            // findings and are not. Dropping it leaves the values constant and
            // the report honest.
            cf1.amount = (tmpPayCurrency1 ? -1.0 : 1.0) * tmpNominal1;
            cf2.amount = (tmpPayCurrency1 ? -1.0 : 1.0) * (-tmpNominal2);
            cf1.currency = ccy1_.code();
            cf2.currency = ccy2_.code();
        }
        if (ccy1_ == arguments_.currency1) {
            cf1.legNumber = 0;
            cf2.legNumber = 1;
            cashFlowResults.push_back(cf1);
            cashFlowResults.push_back(cf2);
        } else {
            cf1.legNumber = 1;
            cf2.legNumber = 0;
            cashFlowResults.push_back(cf2);
            cashFlowResults.push_back(cf1);
        }
        results_.additionalResults["cashFlowResults"] = cashFlowResults;

        Real applicableDiscountFactor = discFar / discNear;
        if (!discountCurve_.empty()) {
            applicableDiscountFactor = discountCurve_->discount(arguments_.payDate) / discountCurve_->discount(npvDate);
        }

        results_.value = (tmpPayCurrency1 ? -1.0 : 1.0) * applicableDiscountFactor * (tmpNominal1 / fx1 - tmpNominal2 / fx2);

        results_.npv = Money(settleCcy, results_.value);

        results_.fairForwardRate = ExchangeRate(ccy2_, ccy1_, fxfwd);
        results_.additionalResults["fairForwardRate"] = fxfwd;
        results_.additionalResults["fxSpot"] = spotFX_->value();
        results_.additionalResults["discountFactor[1]"] = disc1far;
        results_.additionalResults["discountFactor[2]"] = disc2far;
        results_.additionalResults["legNPV[1]"] = (tmpPayCurrency1 ? -1.0 : 1.0) * discFar / discNear * tmpNominal1 / fx1;
        results_.additionalResults["legNPV[2]"] = (tmpPayCurrency1 ? -1.0 : 1.0) * discFar / discNear * (-tmpNominal2 / fx2);
        if(!discountCurve_.empty()) {
            results_.additionalResults["applicableDiscountFactor"] = applicableDiscountFactor;
        }

        // set notional
        if (arguments_.isPhysicallySettled) {
            // Align notional with ISDA AANA/GRID guidance as of November 2020 for deliverable forwards
            //
            // KNOWN LIMITATION -- deliberately left visible, do not "fix" by swapping
            // the macro. This comparison is ACTIVE: the notionals are contractual
            // constants but fxfwd is live (both discount curves x FX spot). AAD_BRANCH
            // therefore FREEZES the direction at record time, and it is the only
            // active-to-passive conversion this engine still reports (IBOOL2BOOL, once
            // per trade).
            //
            // It is not theoretical. These are typically near-at-market forwards, so
            // tmpNominal1/tmpNominal2 sits within a percent or two of fxfwd and an
            // ordinary FX move flips the comparison, after which a replayed tape keeps
            // reporting the recorded side.
            //
            // It is also not cosmetic: FxForward::notional() / notionalCurrency() read
            // these two keys back out of additionalResults (fxforward.cpp), and
            // BaCvaCalculator branches on tt == "FxForward" to use them for effective
            // maturity, with SmrcCalculator, SimmTradeData and the NPV report consuming
            // them too. A stale pair feeds regulatory capital, not a display column.
            //
            // AAD_PASSIVE_SAFE is NOT the answer and was tried and reverted: it expands
            // to extractPassiveSafe(), which returns the same .val and freezes the same
            // branch, differing only in NOT recording the warning. That deletes the
            // audit trail while leaving the defect, on a field feeding capital.
            //
            // The real fix changes what is reported: iIf(cond, tmpNominal1,
            // tmpNominal2 * fxfwd) with notionalCurrency fixed to ccy1_ is branch-free,
            // live and self-consistent -- but it stops being "leg 2's own notional in
            // ccy2", so it alters an ISDA-reported, capital-feeding field and needs an
            // explicit decision rather than a drive-by change.
            if (AAD_BRANCH(tmpNominal1 > tmpNominal2 * fxfwd)) {
                results_.additionalResults["currentNotional"] = tmpNominal1;
                results_.additionalResults["notionalCurrency"] = ccy1_.code();
            } else {
                results_.additionalResults["currentNotional"] = tmpNominal2;
                results_.additionalResults["notionalCurrency"] = ccy2_.code();
            }
        } else {
            // for cash settled forwards we take the notional from the settlement ccy leg
            results_.additionalResults["currentNotional"] =
                arguments_.currency1 == arguments_.payCcy ? arguments_.nominal1 : arguments_.nominal2;
            results_.additionalResults["notionalCurrency"] = arguments_.payCcy.code();
        }
    }

} // calculate

} // namespace QuantExt
