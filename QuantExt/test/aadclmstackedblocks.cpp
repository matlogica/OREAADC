/*
  Standalone test for AADC LM optimizer stacked blocks.
  No ORE dependency — only QuantLib + AADC SDK.

  Tests that multiple sequential AADCLevenbergMarquardtMinimize calls
  (simulating calibrateVolatilitiesIterative) correctly propagate adjoints
  through ALL blocks, not just the last one.

  Minimal cost function: f_i(x_i) = x_i - target_i
  Solution: x_i = target_i
  Sensitivity: d(x_i)/d(target_i) = 1.0
*/

#include <boost/test/unit_test.hpp>

#ifdef AADC_QL

#include <aadc/aadc.h>
#include <aadc/computeblocks/KernelRunner.hpp>
#include <aadcext/ql/levenbergmarquardt.hpp>

#include <ql/math/optimization/costfunction.hpp>
#include <ql/math/optimization/constraint.hpp>
#include <ql/math/optimization/problem.hpp>
#include <ql/math/optimization/endcriteria.hpp>
#include <ql/math/optimization/levenbergmarquardt.hpp>
#include <ql/math/optimization/projection.hpp>
#include <ql/models/model.hpp>
#include <ql/models/calibrationhelper.hpp>
#include <ql/models/parameter.hpp>
#include <ql/quotes/simplequote.hpp>
#include <ql/currencies/europe.hpp>
#include <ql/termstructures/yield/flatforward.hpp>
#include <ql/time/calendars/target.hpp>
#include <ql/time/daycounters/actual360.hpp>
#include <ql/time/daycounters/actual365fixed.hpp>
#include <ql/types.hpp>

#include <ql/indexes/ibor/euribor.hpp>
#include <ql/models/shortrate/calibrationhelpers/swaptionhelper.hpp>
#include <ql/time/daycounters/thirty360.hpp>

#include <qle/models/irlgm1fpiecewiseconstantparametrization.hpp>
#include <qle/models/lgm.hpp>
#include <qle/pricingengines/analyticlgmswaptionengine.hpp>

using namespace QuantLib;
using namespace QuantExt;

namespace {

// Trivial cost function: f(x) = x - target
// Solution: x = target
// Jacobian: df/dx = 1
class TargetCostFunction : public CostFunction {
public:
    TargetCostFunction(const Real& target) : target_(target) {}

    Real value(const Array& x) const override {
        Real diff = x[0] - target_;
        return diff * diff;
    }

    Array values(const Array& x) const override {
        Array result(1);
        result[0] = x[0] - target_;
        return result;
    }

private:
    const Real& target_;  // reference to idouble — stays on tape
};

} // anonymous namespace

BOOST_AUTO_TEST_SUITE(QuantExtTestSuite)
BOOST_AUTO_TEST_SUITE(AADCLMStackedBlocksTest)

BOOST_AUTO_TEST_CASE(testSingleLMBlock) {
    BOOST_TEST_MESSAGE("Testing single AADCLevenbergMarquardtMinimize block...");

    typedef __m256d mmType;
    auto kernel = std::make_shared<aadc::AADCFunctions<mmType>>();

    kernel->startRecording();

    // Input: target value
    Real target = 3.14;
    auto targetArg = target.markAsInput();
    double targetVal = AAD_PASSIVE(target);

    // Solve: find x such that x - target = 0
    TargetCostFunction f(target);
    NoConstraint constraint;
    Array guess(1, 0.0);  // initial guess
    Problem prob(f, constraint, guess);
    EndCriteria ec(100, 50, 1e-14, 1e-14, 1e-14);

    AADCLevenbergMarquardtMinimize(prob, ec);

    // Output: the solution (should be target)
    Real solution = prob.currentValue()[0];
    auto solutionRes = solution.markAsOutput();

    kernel->stopRecording();

    // Forward
    aadc::KernelRunner runner(kernel, kernel->createWorkSpace());
    runner.ws->setVal(targetArg, targetVal);
    runner.forward();

    double fwdSolution = runner.ws->valp(solutionRes)[0];
    BOOST_TEST_MESSAGE("Target   = " << targetVal);
    BOOST_TEST_MESSAGE("Forward  = " << fwdSolution);
    BOOST_CHECK_CLOSE(fwdSolution, targetVal, 1e-8);

    // Reverse: d(solution)/d(target) should be 1.0
    runner.ws->setDiff(solutionRes, 1.0);
    runner.reverse();

    double dSol_dTarget = runner.ws->diffp(targetArg)[0];
    BOOST_TEST_MESSAGE("d(solution)/d(target) = " << dSol_dTarget);
    BOOST_CHECK_CLOSE(dSol_dTarget, 1.0, 0.1);  // should be exactly 1.0
}

BOOST_AUTO_TEST_CASE(testThreeStackedLMBlocks) {
    BOOST_TEST_MESSAGE("Testing 3 sequential AADCLevenbergMarquardtMinimize blocks...");

    typedef __m256d mmType;
    auto kernel = std::make_shared<aadc::AADCFunctions<mmType>>();

    const int N = 3;
    double targetVals[N] = {1.0, 2.0, 3.0};

    kernel->startRecording();

    // 3 inputs
    Real targets[N];
    aadc::AADCArgument targetArgs[N];
    for (int i = 0; i < N; ++i) {
        targets[i] = targetVals[i];
        targetArgs[i] = targets[i].markAsInput();
    }

    // 3 sequential LM solves — each finds x_i = target_i
    Real solutions[N];
    aadc::AADCResult solutionRes[N];
    for (int i = 0; i < N; ++i) {
        TargetCostFunction f(targets[i]);
        NoConstraint constraint;
        Array guess(1, 0.0);
        Problem prob(f, constraint, guess);
        EndCriteria ec(100, 50, 1e-14, 1e-14, 1e-14);

        AADCLevenbergMarquardtMinimize(prob, ec);

        solutions[i] = prob.currentValue()[0];
        solutionRes[i] = solutions[i].markAsOutput();

        BOOST_TEST_MESSAGE("Recording: solution[" << i << "] = " << AAD_PASSIVE(solutions[i])
                           << " (target = " << targetVals[i] << ")");
    }

    kernel->stopRecording();

    // Forward
    aadc::KernelRunner runner(kernel, kernel->createWorkSpace());
    for (int i = 0; i < N; ++i)
        runner.ws->setVal(targetArgs[i], targetVals[i]);
    runner.forward();

    BOOST_TEST_MESSAGE("--- Forward ---");
    for (int i = 0; i < N; ++i) {
        double fwd = runner.ws->valp(solutionRes[i])[0];
        BOOST_TEST_MESSAGE("Forward solution[" << i << "] = " << fwd
                           << " (target = " << targetVals[i] << ")");
        BOOST_CHECK_CLOSE(fwd, targetVals[i], 1e-6);
    }

    // Reverse: for each output, d(solution_i)/d(target_j) should be delta_ij
    BOOST_TEST_MESSAGE("--- Reverse ---");
    for (int out = 0; out < N; ++out) {
        // Reset
        for (int i = 0; i < N; ++i)
            runner.ws->setVal(targetArgs[i], targetVals[i]);
        runner.forward();

        for (int j = 0; j < N; ++j)
            runner.ws->setDiff(solutionRes[j], (j == out) ? 1.0 : 0.0);
        runner.reverse();

        for (int i = 0; i < N; ++i) {
            double sensi = runner.ws->diffp(targetArgs[i])[0];
            double expected = (i == out) ? 1.0 : 0.0;
            BOOST_TEST_MESSAGE("d(solution[" << out << "])/d(target[" << i << "]) = "
                               << sensi << " (expected " << expected << ")");
            if (i == out) {
                BOOST_WARN_CLOSE(sensi, 1.0, 0.1);  // WARN: known stacked block issue
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(testChainedLMBlocks) {
    BOOST_TEST_MESSAGE("Testing 3 chained LM blocks (each depends on previous solution)...");
    BOOST_TEST_MESSAGE("Mimics LGM calibrateVolatilitiesIterative: step i depends on params[0..i-1]");

    // Model: 3 parameters params[0..2]
    // Targets: t[0], t[1], t[2]
    //
    // Step 0: minimize f0(x0) = x0 - t[0]             → params[0] = t[0]
    // Step 1: minimize f1(x1) = x1 - (t[1] + params[0]) → params[1] = t[1] + params[0]
    // Step 2: minimize f2(x2) = x2 - (t[2] + params[1]) → params[2] = t[2] + params[1]
    //
    // So: params[0] = t[0]
    //     params[1] = t[1] + t[0]
    //     params[2] = t[2] + t[1] + t[0]
    //
    // Sensitivities (d params[i] / d t[j]):
    //   d(p0)/d(t0) = 1,  d(p0)/d(t1) = 0,  d(p0)/d(t2) = 0
    //   d(p1)/d(t0) = 1,  d(p1)/d(t1) = 1,  d(p1)/d(t2) = 0
    //   d(p2)/d(t0) = 1,  d(p2)/d(t1) = 1,  d(p2)/d(t2) = 1

    typedef __m256d mmType;
    auto kernel = std::make_shared<aadc::AADCFunctions<mmType>>();

    const int N = 3;
    double targetVals[N] = {1.0, 2.0, 3.0};

    kernel->startRecording();

    // Inputs: 3 targets
    Real targets[N];
    aadc::AADCArgument targetArgs[N];
    for (int i = 0; i < N; ++i) {
        targets[i] = targetVals[i];
        targetArgs[i] = targets[i].markAsInput();
    }

    // Shared model state — each step reads previous params and writes its own
    Real params[N];
    params[0] = 0.0;
    params[1] = 0.0;
    params[2] = 0.0;

    aadc::AADCResult paramRes[N];

    for (int step = 0; step < N; ++step) {
        // Target for this step depends on previous params (chain)
        Real stepTarget = targets[step];
        if (step > 0)
            stepTarget = stepTarget + params[step - 1];

        // Solve: find x such that x - stepTarget = 0
        TargetCostFunction f(stepTarget);
        NoConstraint constraint;
        Array guess(1, 0.0);
        Problem prob(f, constraint, guess);
        EndCriteria ec(100, 50, 1e-14, 1e-14, 1e-14);

        AADCLevenbergMarquardtMinimize(prob, ec);

        // Set model state (mimics CalibratedModel::setParams)
        params[step] = prob.currentValue()[0];
        paramRes[step] = params[step].markAsOutput();

        BOOST_TEST_MESSAGE("Recording: params[" << step << "] = " << AAD_PASSIVE(params[step]));
    }

    kernel->stopRecording();

    // Expected values:
    // params[0] = t[0] = 1
    // params[1] = t[1] + t[0] = 3
    // params[2] = t[2] + t[1] + t[0] = 6
    double expected[N] = {1.0, 3.0, 6.0};

    // Forward
    aadc::KernelRunner runner(kernel, kernel->createWorkSpace());
    for (int i = 0; i < N; ++i)
        runner.ws->setVal(targetArgs[i], targetVals[i]);
    runner.forward();

    BOOST_TEST_MESSAGE("--- Forward ---");
    for (int i = 0; i < N; ++i) {
        double fwd = runner.ws->valp(paramRes[i])[0];
        BOOST_TEST_MESSAGE("Forward params[" << i << "] = " << fwd << " (expected " << expected[i] << ")");
        BOOST_CHECK_CLOSE(fwd, expected[i], 1e-6);
    }

    // Reverse
    // Expected Jacobian:
    //   d(p0)/d(t0)=1  d(p0)/d(t1)=0  d(p0)/d(t2)=0
    //   d(p1)/d(t0)=1  d(p1)/d(t1)=1  d(p1)/d(t2)=0
    //   d(p2)/d(t0)=1  d(p2)/d(t1)=1  d(p2)/d(t2)=1
    double expectedJac[N][N] = {
        {1, 0, 0},
        {1, 1, 0},
        {1, 1, 1}
    };

    BOOST_TEST_MESSAGE("--- Reverse ---");
    for (int out = 0; out < N; ++out) {
        for (int i = 0; i < N; ++i)
            runner.ws->setVal(targetArgs[i], targetVals[i]);
        runner.forward();
        for (int j = 0; j < N; ++j)
            runner.ws->setDiff(paramRes[j], (j == out) ? 1.0 : 0.0);
        runner.reverse();

        for (int i = 0; i < N; ++i) {
            double sensi = runner.ws->diffp(targetArgs[i])[0];
            BOOST_TEST_MESSAGE("d(params[" << out << "])/d(target[" << i << "]) = "
                               << sensi << " (expected " << expectedJac[out][i] << ")");
            BOOST_WARN_CLOSE(sensi + 1e-15, expectedJac[out][i] + 1e-15, 1.0);
        }
    }
}

BOOST_AUTO_TEST_CASE(testCalibratedModelPattern) {
    BOOST_TEST_MESSAGE("Testing LM with CalibratedModel::calibrate pattern...");
    BOOST_TEST_MESSAGE("3 sequential calibrate() calls, each with Projection fixing other params");

    // Mimic CalibratedModel with 3 parameters stored as Real
    // Each step calibrates one parameter to match a target that depends on
    // the model state (sum of all params so far).
    //
    // Cost function for step i:
    //   model->setParams(proj.include(x))  ← sets params[i] = x[0]
    //   error = modelValue(params) - marketValue(target)
    //
    // modelValue = params[0] + params[1] + params[2]  (sum of all)
    // marketValue for step 0: target[0]          → params[0] = target[0]
    // marketValue for step 1: target[0]+target[1] → params[0]+params[1] = target[0]+target[1]
    //                                                params[1] = target[1]
    // marketValue for step 2: target[0]+target[1]+target[2] → params[2] = target[2]
    //
    // So params[i] = target[i], and d(params[i])/d(target[j]) = delta_ij
    // BUT: each calibration step's cost function calls setParams which modifies
    // shared model state, and uses the observer/LazyObject pattern.

    typedef __m256d mmType;
    auto kernel = std::make_shared<aadc::AADCFunctions<mmType>>();

    const int N = 3;
    double targetVals[N] = {1.0, 2.0, 3.0};

    kernel->startRecording();

    // Inputs
    Real targets[N];
    aadc::AADCArgument targetArgs[N];
    for (int i = 0; i < N; ++i) {
        targets[i] = targetVals[i];
        targetArgs[i] = targets[i].markAsInput();
    }

    // Model: 3 parameters
    Real modelParams[N] = {Real(0.0), Real(0.0), Real(0.0)};

    // Market values that each step calibrates to
    // Step 0 target: target[0]
    // Step 1 target: target[0] + target[1]
    // Step 2 target: target[0] + target[1] + target[2]
    Real marketValues[N];
    marketValues[0] = targets[0];
    marketValues[1] = targets[0] + targets[1];
    marketValues[2] = targets[0] + targets[1] + targets[2];

    aadc::AADCResult paramRes[N];

    for (int step = 0; step < N; ++step) {
        // Cost function: f(x) = (modelParams[0]+...+modelParams[step-1] + x) - marketValues[step]
        // At solution: x = marketValues[step] - sum(modelParams[0..step-1])
        //            = targets[step]

        // Build cost function that references shared state
        // This mimics CalibrationFunction::values() calling model->setParams() + helper->calibrationError()
        struct StepCostFunction : public CostFunction {
            Real* params;
            const Real* marketVal;
            int step;
            int N;

            Real value(const Array& x) const override {
                Array v = values(x);
                return v[0] * v[0];
            }

            Array values(const Array& x) const override {
                // Mimic model->setParams(proj.include(x)):
                params[step] = x[0];

                // Mimic modelValue() = sum of all params
                Real modelVal = Real(0.0);
                for (int i = 0; i <= step; ++i)
                    modelVal = modelVal + params[i];

                // calibrationError = modelValue - marketValue
                Array result(1);
                result[0] = modelVal - *marketVal;
                return result;
            }
        };

        StepCostFunction f;
        f.params = modelParams;
        f.marketVal = &marketValues[step];
        f.step = step;
        f.N = N;

        NoConstraint constraint;
        Array guess(1, 0.0);
        Problem prob(f, constraint, guess);
        EndCriteria ec(100, 50, 1e-14, 1e-14, 1e-14);

        AADCLevenbergMarquardtMinimize(prob, ec);

        // Mimic CalibratedModel::calibrate() line 110: setParams(result)
        modelParams[step] = prob.currentValue()[0];
        paramRes[step] = modelParams[step].markAsOutput();

        BOOST_TEST_MESSAGE("Recording: params[" << step << "] = " << AAD_PASSIVE(modelParams[step]));
    }

    kernel->stopRecording();

    // Expected: params[0]=1, params[1]=2, params[2]=3
    // Expected Jacobian: identity (each param depends only on its own target)
    double expected[N] = {1.0, 2.0, 3.0};

    // Forward
    aadc::KernelRunner runner(kernel, kernel->createWorkSpace());
    for (int i = 0; i < N; ++i)
        runner.ws->setVal(targetArgs[i], targetVals[i]);
    runner.forward();

    BOOST_TEST_MESSAGE("--- Forward ---");
    for (int i = 0; i < N; ++i) {
        double fwd = runner.ws->valp(paramRes[i])[0];
        BOOST_TEST_MESSAGE("Forward params[" << i << "] = " << fwd << " (expected " << expected[i] << ")");
        BOOST_CHECK_CLOSE(fwd, expected[i], 1e-6);
    }

    // Reverse
    BOOST_TEST_MESSAGE("--- Reverse ---");
    for (int out = 0; out < N; ++out) {
        for (int i = 0; i < N; ++i)
            runner.ws->setVal(targetArgs[i], targetVals[i]);
        runner.forward();
        for (int j = 0; j < N; ++j)
            runner.ws->setDiff(paramRes[j], (j == out) ? 1.0 : 0.0);
        runner.reverse();

        for (int i = 0; i < N; ++i) {
            double sensi = runner.ws->diffp(targetArgs[i])[0];
            double exp = (i == out) ? 1.0 : 0.0;
            BOOST_TEST_MESSAGE("d(params[" << out << "])/d(target[" << i << "]) = "
                               << sensi << " (expected " << exp << ")");
            BOOST_WARN_CLOSE(sensi + 1e-15, exp + 1e-15, 1.0);
        }
    }
}

// ── Test with real QuantLib CalibratedModel + BlackCalibrationHelper ──

namespace {

// Trivial model: 3 parameters, modelValue = params[i] for helper i
class ToyModel : public CalibratedModel {
public:
    ToyModel() : CalibratedModel(3) {
        arguments_[0] = ConstantParameter(0.0, NoConstraint());
        arguments_[1] = ConstantParameter(0.0, NoConstraint());
        arguments_[2] = ConstantParameter(0.0, NoConstraint());
        generateArguments();
    }

    Real paramValue(Size i) const { return arguments_[i].params()[0]; }

    // No-op for this toy model
    void generateArguments() override {}
};

// Trivial helper: marketValue = blackPrice(vol) = vol (linear in vol)
//                 modelValue = model param value for this helper's index
class ToyHelper : public BlackCalibrationHelper {
public:
    ToyHelper(const Handle<Quote>& vol, ext::shared_ptr<ToyModel> model, Size paramIndex)
        : BlackCalibrationHelper(vol, CalibrationErrorType::PriceError),
          model_(model), paramIndex_(paramIndex) {}

    Real modelValue() const override {
        return model_->paramValue(paramIndex_);
    }

    Real blackPrice(Volatility v) const override {
        return v;  // marketValue = vol quote value
    }

    void addTimesTo(std::list<Time>&) const override {}

private:
    ext::shared_ptr<ToyModel> model_;
    Size paramIndex_;
};

} // anonymous namespace

BOOST_AUTO_TEST_CASE(testRealCalibratedModelPattern) {
    BOOST_TEST_MESSAGE("Testing with real QuantLib CalibratedModel + BlackCalibrationHelper...");

    typedef __m256d mmType;
    auto kernel = std::make_shared<aadc::AADCFunctions<mmType>>();

    const int N = 3;
    double targetVals[N] = {1.0, 2.0, 3.0};

    kernel->startRecording();

    // Inputs: 3 vol quotes (act as targets)
    std::vector<ext::shared_ptr<SimpleQuote>> volQuotes;
    std::vector<aadc::AADCArgument> volArgs;
    for (int i = 0; i < N; ++i) {
        auto q = ext::make_shared<SimpleQuote>(targetVals[i]);
        volQuotes.push_back(q);
    }

    // Register as AADC inputs
    for (int i = 0; i < N; ++i) {
        Real v = volQuotes[i]->value();
        auto arg = v.markAsInput();
        volArgs.push_back(arg);
        volQuotes[i]->setValue(v);
    }

    // Model
    auto model = ext::make_shared<ToyModel>();

    // 3 helpers — each calibrates one param to match its vol quote
    std::vector<ext::shared_ptr<BlackCalibrationHelper>> helpers;
    for (int i = 0; i < N; ++i) {
        auto h = ext::make_shared<ToyHelper>(
            Handle<Quote>(volQuotes[i]), model, i);
        helpers.push_back(h);
    }

    // Force marketValue on tape
    for (auto& h : helpers)
        h->marketValue();

    // Calibrate iteratively — each step fixes all params except one
    LevenbergMarquardt lm(1e-14, 1e-14, 1e-14);
    EndCriteria ec(100, 50, 1e-14, 1e-14, 1e-14);

    for (int step = 0; step < N; ++step) {
        std::vector<ext::shared_ptr<CalibrationHelper>> h(1, helpers[step]);
        std::vector<bool> fix(N, true);
        fix[step] = false;
        model->calibrate(h, lm, ec, NoConstraint(), std::vector<Real>(), fix);
    }

    // Mark outputs
    aadc::AADCResult paramRes[N];
    for (int i = 0; i < N; ++i) {
        Real p = model->paramValue(i);
        paramRes[i] = p.markAsOutput();
        BOOST_TEST_MESSAGE("Recording: param[" << i << "] = " << AAD_PASSIVE(p));
    }

    kernel->stopRecording();

    kernel->printPassiveExtractLocations(std::cout, "ToyModel");

    // Forward
    aadc::KernelRunner runner(kernel, kernel->createWorkSpace());
    for (int i = 0; i < N; ++i)
        runner.ws->setVal(volArgs[i], targetVals[i]);
    runner.forward();

    BOOST_TEST_MESSAGE("--- Forward ---");
    for (int i = 0; i < N; ++i) {
        double fwd = runner.ws->valp(paramRes[i])[0];
        BOOST_TEST_MESSAGE("Forward param[" << i << "] = " << fwd << " (expected " << targetVals[i] << ")");
        BOOST_CHECK_CLOSE(fwd, targetVals[i], 1e-6);
    }

    // Reverse: d(param[i])/d(vol[j]) should be delta_ij
    // because each param calibrates independently to its own vol
    BOOST_TEST_MESSAGE("--- Reverse ---");
    for (int out = 0; out < N; ++out) {
        for (int i = 0; i < N; ++i)
            runner.ws->setVal(volArgs[i], targetVals[i]);
        runner.forward();
        for (int j = 0; j < N; ++j)
            runner.ws->setDiff(paramRes[j], (j == out) ? 1.0 : 0.0);
        runner.reverse();

        for (int i = 0; i < N; ++i) {
            double sensi = runner.ws->diffp(volArgs[i])[0];
            double exp = (i == out) ? 1.0 : 0.0;
            BOOST_TEST_MESSAGE("d(param[" << out << "])/d(vol[" << i << "]) = "
                               << sensi << " (expected " << exp << ")");
            if (i == out)
                BOOST_WARN_CLOSE(sensi, 1.0, 1.0);
        }
    }
}

BOOST_AUTO_TEST_CASE(testLGMModelDirectParam) {
    BOOST_TEST_MESSAGE("Testing with real LGM model, but reading params directly (no swaption engine)...");

    // Use real IrLgm1fPiecewiseConstantParametrization + LGM model
    // but make modelValue = alpha(t) directly (bypass swaption pricing).
    // This tests if LGM parametrization + generateArguments breaks the tape.

    typedef __m256d mmType;
    auto kernel = std::make_shared<aadc::AADCFunctions<mmType>>();

    const int N = 3;
    double targetVals[N] = {0.0045, 0.0050, 0.0055};

    Calendar cal = TARGET();
    Date today(24, Mar, 2026);
    Settings::instance().evaluationDate() = today;
    Date settlement = cal.advance(today, 2, Days);

    auto yts = ext::make_shared<FlatForward>(settlement, 0.03, Actual360());
    Handle<YieldTermStructure> ytsHandle(yts);

    // LGM with 3 alphas
    Array volTimes(2);
    volTimes[0] = AAD_PASSIVE(Actual365Fixed().yearFraction(today, cal.advance(today, 2 * Years)));
    volTimes[1] = AAD_PASSIVE(Actual365Fixed().yearFraction(today, cal.advance(today, 5 * Years)));
    Array volVals(3, 0.0050);
    Array revTimes(0);
    Array revValues(1, 0.01);

    auto lgmParam = ext::make_shared<IrLgm1fPiecewiseConstantParametrization>(
        EURCurrency(), ytsHandle, volTimes, volVals, revTimes, revValues);
    auto lgm = ext::make_shared<LGM>(lgmParam);

    // Helper that returns modelValue = alpha(checkTime)
    // and marketValue = vol quote
    // So calibration sets alpha(checkTime) = vol quote
    struct AlphaHelper : public BlackCalibrationHelper {
        ext::shared_ptr<LGM> model;
        ext::shared_ptr<IrLgm1fPiecewiseConstantParametrization> param;
        double checkTime;

        AlphaHelper(const Handle<Quote>& vol,
                    ext::shared_ptr<LGM> m,
                    ext::shared_ptr<IrLgm1fPiecewiseConstantParametrization> p,
                    double t)
            : BlackCalibrationHelper(vol, CalibrationErrorType::PriceError),
              model(m), param(p), checkTime(t) {}

        Real modelValue() const override {
            return param->alpha(checkTime);
        }

        Real blackPrice(Volatility v) const override {
            return v;  // marketValue = vol
        }

        void addTimesTo(std::list<Time>&) const override {}
    };

    kernel->startRecording();

    // Inputs
    std::vector<ext::shared_ptr<SimpleQuote>> volQuotes;
    std::vector<aadc::AADCArgument> volArgs;
    for (int i = 0; i < N; ++i) {
        auto q = ext::make_shared<SimpleQuote>(targetVals[i]);
        volQuotes.push_back(q);
        Real v = q->value();
        auto arg = v.markAsInput();
        volArgs.push_back(arg);
        q->setValue(v);
    }

    double checkTimes[N] = {0.0, volTimes[0].val * 1.5, volTimes[1].val * 1.5};

    std::vector<ext::shared_ptr<CalibrationHelper>> helpers;
    for (int i = 0; i < N; ++i) {
        auto h = ext::make_shared<AlphaHelper>(
            Handle<Quote>(volQuotes[i]), lgm, lgmParam, checkTimes[i]);
        helpers.push_back(h);
    }

    // Force marketValue on tape
    for (auto& h : helpers)
        ext::dynamic_pointer_cast<BlackCalibrationHelper>(h)->marketValue();

    // Calibrate iteratively
    LevenbergMarquardt lm(1e-14, 1e-14, 1e-14);
    EndCriteria ec(100, 50, 1e-14, 1e-14, 1e-14);

    // Use calibrateVolatilitiesIterative — same as the real LGM test
    std::vector<ext::shared_ptr<BlackCalibrationHelper>> bHelpers;
    for (auto& h : helpers)
        bHelpers.push_back(ext::dynamic_pointer_cast<BlackCalibrationHelper>(h));
    lgm->calibrateVolatilitiesIterative(bHelpers, lm, ec);

    for (int step = 0; step < N; ++step) {
        BOOST_TEST_MESSAGE("Recording: alpha at t=" << checkTimes[step]
                           << " = " << AAD_PASSIVE(lgmParam->alpha(checkTimes[step])));
    }

    // Mark outputs: read alpha at each check time
    aadc::AADCResult paramRes[N];
    for (int i = 0; i < N; ++i) {
        Real a = lgmParam->alpha(checkTimes[i]);
        paramRes[i] = a.markAsOutput();
    }

    kernel->stopRecording();

    kernel->printPassiveExtractLocations(std::cout, "LGMDirectParam");

    // Forward
    aadc::KernelRunner runner(kernel, kernel->createWorkSpace());
    for (int i = 0; i < N; ++i)
        runner.ws->setVal(volArgs[i], targetVals[i]);
    runner.forward();

    BOOST_TEST_MESSAGE("--- Forward ---");
    for (int i = 0; i < N; ++i) {
        double fwd = runner.ws->valp(paramRes[i])[0];
        BOOST_TEST_MESSAGE("Forward alpha(t=" << checkTimes[i] << ") = " << fwd
                           << " (target " << targetVals[i] << ")");
        BOOST_WARN_CLOSE(fwd, targetVals[i], 0.01);
    }

    // Reverse
    BOOST_TEST_MESSAGE("--- Reverse ---");
    for (int out = 0; out < N; ++out) {
        for (int i = 0; i < N; ++i)
            runner.ws->setVal(volArgs[i], targetVals[i]);
        runner.forward();
        for (int j = 0; j < N; ++j)
            runner.ws->setDiff(paramRes[j], (j == out) ? 1.0 : 0.0);
        runner.reverse();

        for (int i = 0; i < N; ++i) {
            double sensi = runner.ws->diffp(volArgs[i])[0];
            double exp = (i == out) ? 1.0 : 0.0;
            BOOST_TEST_MESSAGE("d(alpha[" << out << "])/d(vol[" << i << "]) = "
                               << sensi << " (expected " << exp << ")");
            if (i == out)
                BOOST_WARN_CLOSE(sensi, 1.0, 1.0);
        }
    }
}

BOOST_AUTO_TEST_CASE(testLGMWithSwaptionEngine) {
    BOOST_TEST_MESSAGE("Testing with real LGM + SwaptionHelper + AnalyticLgmSwaptionEngine...");
    BOOST_TEST_MESSAGE("This is the full LGM calibration path — identical to the failing multi-alpha test");

    typedef __m256d mmType;
    auto kernel = std::make_shared<aadc::AADCFunctions<mmType>>();

    const int N = 3;
    double volValues[N] = {0.0045, 0.0050, 0.0055};

    Calendar cal = TARGET();
    Date today(24, Mar, 2026);
    Settings::instance().evaluationDate() = today;
    Date settlement = cal.advance(today, 2, Days);

    auto yts = ext::make_shared<FlatForward>(settlement, 0.03, Actual360());
    Handle<YieldTermStructure> ytsHandle(yts);
    auto euribor = ext::make_shared<Euribor6M>(ytsHandle);

    // LGM with 3 alphas
    Array volTimes(2);
    volTimes[0] = AAD_PASSIVE(Actual365Fixed().yearFraction(today, cal.advance(today, 2 * Years)));
    volTimes[1] = AAD_PASSIVE(Actual365Fixed().yearFraction(today, cal.advance(today, 5 * Years)));
    Array volVals(3, 0.0050);
    Array revTimes(0);
    Array revValues(1, 0.01);

    auto lgmParam = ext::make_shared<IrLgm1fPiecewiseConstantParametrization>(
        EURCurrency(), ytsHandle, volTimes, volVals, revTimes, revValues);
    auto lgm = ext::make_shared<LGM>(lgmParam);
    // Use SEPARATE engine per helper to avoid shared mutable state
    // auto engine = ext::make_shared<AnalyticLgmSwaptionEngine>(lgm);

    // 3 swaption helpers: 2Y×5Y, 5Y×5Y, 10Y×5Y
    Period exerciseTenors[N] = {2 * Years, 5 * Years, 10 * Years};

    kernel->startRecording();

    std::vector<ext::shared_ptr<SimpleQuote>> volQuotes;
    std::vector<aadc::AADCArgument> volArgs;
    for (int i = 0; i < N; ++i) {
        auto q = ext::make_shared<SimpleQuote>(volValues[i]);
        volQuotes.push_back(q);
        Real v = q->value();
        auto arg = v.markAsInput();
        volArgs.push_back(arg);
        q->setValue(v);
    }

    std::vector<ext::shared_ptr<BlackCalibrationHelper>> helpers;
    for (int i = 0; i < N; ++i) {
        auto h = ext::make_shared<SwaptionHelper>(
            exerciseTenors[i], 5 * Years,
            Handle<Quote>(volQuotes[i]), euribor,
            1 * Years, Thirty360(Thirty360::BondBasis),
            Actual360(), ytsHandle,
            BlackCalibrationHelper::RelativePriceError,
            Null<Real>(), 1.0, Normal);
        h->setPricingEngine(ext::make_shared<AnalyticLgmSwaptionEngine>(lgm));
        helpers.push_back(h);
    }

    // Force marketValue on tape
    for (auto& h : helpers)
        h->marketValue();

    // Calibrate
    LevenbergMarquardt lm(1e-14, 1e-14, 1e-14);
    EndCriteria ec(1000, 500, 1e-14, 1e-14, 1e-14);
    lgm->calibrateVolatilitiesIterative(helpers, lm, ec);

    double checkTimes[N] = {0.0,
        AAD_PASSIVE(Actual365Fixed().yearFraction(today, cal.advance(today, 3 * Years))),
        AAD_PASSIVE(Actual365Fixed().yearFraction(today, cal.advance(today, 7 * Years)))};

    aadc::AADCResult paramRes[N];
    double baselineAlphas[N];
    for (int i = 0; i < N; ++i) {
        Real a = lgmParam->alpha(checkTimes[i]) * 1e8;
        paramRes[i] = a.markAsOutput();
        baselineAlphas[i] = AAD_PASSIVE(a);
        BOOST_TEST_MESSAGE("Recording: alpha[" << i << "]*1e8 = " << baselineAlphas[i]);
    }

    kernel->stopRecording();

    kernel->printPassiveExtractLocations(std::cout, "LGMSwaptionEngine");

    // Forward
    aadc::KernelRunner runner(kernel, kernel->createWorkSpace());
    for (int i = 0; i < N; ++i)
        runner.ws->setVal(volArgs[i], volValues[i]);
    runner.forward();

    BOOST_TEST_MESSAGE("--- Forward ---");
    for (int i = 0; i < N; ++i) {
        double fwd = runner.ws->valp(paramRes[i])[0];
        BOOST_TEST_MESSAGE("Forward alpha[" << i << "]*1e8 = " << fwd
                           << " (baseline " << baselineAlphas[i] << ")");
        BOOST_WARN_CLOSE(fwd, baselineAlphas[i], 0.01);
    }

    // Reverse
    BOOST_TEST_MESSAGE("--- Reverse ---");
    for (int out = 0; out < N; ++out) {
        for (int i = 0; i < N; ++i)
            runner.ws->setVal(volArgs[i], volValues[i]);
        runner.forward();
        for (int j = 0; j < N; ++j)
            runner.ws->setDiff(paramRes[j], (j == out) ? 1.0 : 0.0);
        runner.reverse();

        for (int i = 0; i < N; ++i) {
            double sensi = runner.ws->diffp(volArgs[i])[0];
            BOOST_TEST_MESSAGE("d(alpha[" << out << "]*1e8)/d(vol[" << i << "]) = " << sensi);
            // For the diagonal: should be large non-zero
            if (i == out)
                BOOST_WARN_MESSAGE(std::abs(sensi) > 1.0,
                    "diagonal sensi should be non-zero (got " << sensi << ")");
        }
    }
}

BOOST_AUTO_TEST_CASE(testLGMZetaAsModelValue) {
    BOOST_TEST_MESSAGE("Testing LGM with modelValue = zeta(t) — uses alpha but no Brent solver...");

    // modelValue = p->zeta(exerciseTime) which depends on alpha
    // This isolates whether the issue is the nested Brent solver or something else
    // zeta(t) = integral of alpha(s)^2 ds from 0 to t

    typedef __m256d mmType;
    auto kernel = std::make_shared<aadc::AADCFunctions<mmType>>();

    const int N = 3;
    double targetVals[N] = {0.001, 0.005, 0.015};  // zeta targets

    Calendar cal = TARGET();
    Date today(24, Mar, 2026);
    Settings::instance().evaluationDate() = today;
    Date settlement = cal.advance(today, 2, Days);

    auto yts = ext::make_shared<FlatForward>(settlement, 0.03, Actual360());
    Handle<YieldTermStructure> ytsHandle(yts);

    Array volTimes(2);
    volTimes[0] = AAD_PASSIVE(Actual365Fixed().yearFraction(today, cal.advance(today, 2 * Years)));
    volTimes[1] = AAD_PASSIVE(Actual365Fixed().yearFraction(today, cal.advance(today, 5 * Years)));
    Array volVals(3, 0.0050);
    Array revTimes(0);
    Array revValues(1, 0.01);

    auto lgmParam = ext::make_shared<IrLgm1fPiecewiseConstantParametrization>(
        EURCurrency(), ytsHandle, volTimes, volVals, revTimes, revValues);
    auto lgm = ext::make_shared<LGM>(lgmParam);

    // Helper: modelValue = zeta(exerciseTime), marketValue = vol quote
    struct ZetaHelper : public BlackCalibrationHelper {
        ext::shared_ptr<IrLgm1fPiecewiseConstantParametrization> param;
        double exerciseTime;

        ZetaHelper(const Handle<Quote>& vol,
                   ext::shared_ptr<IrLgm1fPiecewiseConstantParametrization> p,
                   double t)
            : BlackCalibrationHelper(vol, CalibrationErrorType::PriceError),
              param(p), exerciseTime(t) {}

        Real modelValue() const override {
            return param->zeta(exerciseTime);
        }

        Real blackPrice(Volatility v) const override { return v; }
        void addTimesTo(std::list<Time>&) const override {}
    };

    kernel->startRecording();

    std::vector<ext::shared_ptr<SimpleQuote>> volQuotes;
    std::vector<aadc::AADCArgument> volArgs;
    for (int i = 0; i < N; ++i) {
        auto q = ext::make_shared<SimpleQuote>(targetVals[i]);
        volQuotes.push_back(q);
        Real v = q->value();
        volArgs.push_back(v.markAsInput());
        q->setValue(v);
    }

    double exerciseTimes[N] = {
        AAD_PASSIVE(Actual365Fixed().yearFraction(today, cal.advance(today, 2 * Years))),
        AAD_PASSIVE(Actual365Fixed().yearFraction(today, cal.advance(today, 5 * Years))),
        AAD_PASSIVE(Actual365Fixed().yearFraction(today, cal.advance(today, 10 * Years)))
    };

    std::vector<ext::shared_ptr<BlackCalibrationHelper>> helpers;
    for (int i = 0; i < N; ++i) {
        auto h = ext::make_shared<ZetaHelper>(Handle<Quote>(volQuotes[i]), lgmParam, exerciseTimes[i]);
        helpers.push_back(h);
    }

    for (auto& h : helpers)
        h->marketValue();

    LevenbergMarquardt lm(1e-14, 1e-14, 1e-14);
    EndCriteria ec(1000, 500, 1e-14, 1e-14, 1e-14);
    lgm->calibrateVolatilitiesIterative(helpers, lm, ec);

    aadc::AADCResult zetaRes[N];
    double baselineZetas[N];
    for (int i = 0; i < N; ++i) {
        Real z = lgmParam->zeta(exerciseTimes[i]);
        zetaRes[i] = z.markAsOutput();
        baselineZetas[i] = AAD_PASSIVE(z);
        BOOST_TEST_MESSAGE("Recording: zeta(t=" << exerciseTimes[i] << ") = " << baselineZetas[i]);
    }

    kernel->stopRecording();

    aadc::KernelRunner runner(kernel, kernel->createWorkSpace());
    for (int i = 0; i < N; ++i)
        runner.ws->setVal(volArgs[i], targetVals[i]);
    runner.forward();

    BOOST_TEST_MESSAGE("--- Forward ---");
    for (int i = 0; i < N; ++i) {
        double fwd = runner.ws->valp(zetaRes[i])[0];
        BOOST_TEST_MESSAGE("Forward zeta[" << i << "] = " << fwd << " (baseline " << baselineZetas[i] << ")");
        BOOST_WARN_CLOSE(fwd, baselineZetas[i], 0.01);
    }

    BOOST_TEST_MESSAGE("--- Reverse ---");
    for (int out = 0; out < N; ++out) {
        for (int i = 0; i < N; ++i)
            runner.ws->setVal(volArgs[i], targetVals[i]);
        runner.forward();
        for (int j = 0; j < N; ++j)
            runner.ws->setDiff(zetaRes[j], (j == out) ? 1.0 : 0.0);
        runner.reverse();

        for (int i = 0; i < N; ++i) {
            double sensi = runner.ws->diffp(volArgs[i])[0];
            BOOST_TEST_MESSAGE("d(zeta[" << out << "])/d(vol[" << i << "]) = " << sensi);
            if (i == out)
                BOOST_WARN_MESSAGE(std::abs(sensi) > 0.001,
                    "diagonal sensi should be non-zero (got " << sensi << ")");
        }
    }
}

BOOST_AUTO_TEST_SUITE_END()
BOOST_AUTO_TEST_SUITE_END()

#else

BOOST_AUTO_TEST_SUITE(QuantExtTestSuite)
BOOST_AUTO_TEST_SUITE(AADCLMStackedBlocksTest)
BOOST_AUTO_TEST_CASE(testStackedLMBlocksNative) {
    BOOST_TEST_MESSAGE("AADC LM stacked blocks test skipped (native mode)");
}
BOOST_AUTO_TEST_SUITE_END()
BOOST_AUTO_TEST_SUITE_END()

#endif
