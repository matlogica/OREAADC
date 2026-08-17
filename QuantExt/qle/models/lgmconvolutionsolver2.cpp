/*
 Copyright (C) 2020 Quaternion Risk Management Ltd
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

#include <qle/models/lgmconvolutionsolver2.hpp>

#include <ql/math/distributions/normaldistribution.hpp>

#ifdef AADC_QL
#include <qle/models/lgmrollbackextfunc.hpp>
#endif

namespace QuantExt {

bool LgmConvolutionSolver2::useAADCExtFunc = true;

LgmConvolutionSolver2::LgmConvolutionSolver2(const QuantLib::ext::shared_ptr<LinearGaussMarkovModel>& model, const Real sy,
                                             const Size ny, const Real sx, const Size nx)
    : model_(model), nx_(static_cast<int>(nx)) {

    // precompute weights

    // number of x, y grid points > 0
    mx_ = static_cast<int>(floor(sx * static_cast<Real>(nx)) + 0.5);
    my_ = static_cast<int>(floor(sy * static_cast<Real>(ny)) + 0.5);

    // y-grid spacing
    h_ = 1.0 / static_cast<Real>(ny);

    // weights for convolution in the rollback step
    CumulativeNormalDistribution N;
    NormalDistribution G;

    y_.resize(2 * my_ + 1); // x-coordinate / standard deviation of x
    w_.resize(2 * my_ + 1); // probability weight around y-grid point i
    for (int i = 0; i <= 2 * my_; i++) {
        y_[i] = h_ * (i - my_);
        if (i == 0 || i == 2 * my_)
            w_[i] = (1. + y_[0] / h_) * N(y_[0] + h_) - y_[0] / h_ * N(y_[0]) + (G(y_[0] + h_) - G(y_[0])) / h_;
        else
            w_[i] = (1. + y_[i] / h_) * N(y_[i] + h_) - 2. * y_[i] / h_ * N(y_[i]) -
                    (1. - y_[i] / h_) * N(y_[i] - h_) // opposite sign in the paper
                    + (G(y_[i] + h_) - 2. * G(y_[i]) + G(y_[i] - h_)) / h_;
        // w_[i] might be negative due to numerical errors
        if (AAD_BRANCH(w_[i] < 0.0)) {
            QL_REQUIRE(w_[i] > -1.0E-10, "LgmConvolutionSolver: negative w (" << w_[i] << ") at i=" << i);
            w_[i] = 0.0;
        }
    }
}

RandomVariable LgmConvolutionSolver2::stateGrid(const Real t) const {
    if (QuantLib::close_enough(t, 0.0))
        return RandomVariable(2 * mx_ + 1, 0.0);
    RandomVariable x(2 * mx_ + 1);
    Real dx = std::sqrt(model_->parametrization()->zeta(t)) / static_cast<Real>(nx_);
    for (int k = 0; k <= 2 * mx_; ++k) {
        x.set(k, dx * (k - mx_));
    }
    return x;
}

#ifdef AADC_QL
RandomVariable LgmConvolutionSolver2::aadcRollback(
    const RandomVariable& v, const Real t1, const Real t0) const {

    // Compute derived quantities ON TAPE so chain rule flows to alpha/kappa
    Real zeta_t1 = model_->parametrization()->zeta(t1);
    Real sigma = std::sqrt(zeta_t1);
    Real dx = sigma / static_cast<Real>(nx_);

    // Capture constant values for the ext func (not tape-tracked)
    double dx_const = AAD_PASSIVE(dx);

    RandomVariable result(2 * mx_ + 1, 0.0);
    result.expand();

    if (QuantLib::close_enough(AAD_PASSIVE(t0), 0.0)) {
        // t0 = 0: rollback produces a single scalar value replicated to all grid points.
        // For this case, kp = y[i] * sigma / dx + mx = y[i] * nx + mx, which is constant
        // w.r.t. sigma. So the ext func only needs v[j] inputs.
        // NG port: aadc-ng issue #408 deleted `aadc::ConstStateExtFunc` and
        // `addConstStateExtFunction`. The block now owns the whole recording
        // sequence (bind operands -> checkpoint+attach -> bind results), which
        // has to happen in that ORDER and so cannot live in a constructor —
        // hence the static factory. The tape keeps the returned block alive.
        (void)LgmRollbackExtFunc::attach(
            result, v, sigma, dx,
            mx_, my_, nx_, w_, y_);
    } else {
        // t0 > 0: kp = (dx2*(k-mx) + y[i]*std_dev) / dx + mx
        // The result depends on dx, std_dev, dx2 through kp.
        // We use a linearization approach:
        //   1. Ext func computes rollback at CONSTANT dx_c, std_dev_c, dx2_c (no tape tracking)
        //   2. On tape, we add a first-order correction:
        //      result[k] += d(result[k])/d(dx) * (dx_tape - dx_c) + ...
        //   At recording time, dx_tape == dx_c so correction is zero (correct forward).
        //   In reverse, d(correction)/d(dx_tape) = d(result[k])/d(dx), which flows to alpha.
        Real zeta_t0 = model_->parametrization()->zeta(t0);
        Real std_dev = std::sqrt(zeta_t1 - zeta_t0);
        Real dx2 = std::sqrt(zeta_t0) / static_cast<Real>(nx_);

        double std_dev_const = AAD_PASSIVE(std_dev);
        double dx2_const = AAD_PASSIVE(dx2);

        // Step 1: Ext func with CONSTANT params (v[j]-only inputs).
        // NG port: see the t0 == 0 branch above — static factory replaces
        // `aadc::addConstStateExtFunction(make_shared<...>)` (issue #408).
        (void)LgmRollbackExtFunc::attach(
            result, v, sigma, dx,   // sigma/dx passed but stored as constants now
            std_dev, dx2,
            mx_, my_, nx_, w_, y_);

        // Step 2: Compute FD partial derivatives at constant values
        const double h = 1e-7;
        int N = 2 * mx_ + 1;
        int Nw = 2 * my_ + 1;

        // d(result)/d(dx) via FD — for each output grid point
        std::vector<double> drdx(N, 0.0), drds(N, 0.0), drdx2(N, 0.0);

        // Get recording-time v values
        std::vector<double> v_vals(N);
        for (int j = 0; j < N; ++j)
            v_vals[j] = AAD_PASSIVE(v[j]);

        // Base
        std::vector<double> r_base(N), r_up(N);
        auto computeGeneric = [&](double sd, double d, double d2, double* out) {
            for (int k = 0; k < N; ++k) {
                out[k] = 0.0;
                for (int i = 0; i < Nw; ++i) {
                    double kp = (d2 * (k - mx_) + AAD_PASSIVE(y_[i]) * sd) / d + mx_;
                    int kk = static_cast<int>(std::floor(kp));
                    if (kk < 0)
                        out[k] += AAD_PASSIVE(w_[i]) * v_vals[0];
                    else if (kk + 1 > 2 * mx_)
                        out[k] += AAD_PASSIVE(w_[i]) * v_vals[2 * mx_];
                    else
                        out[k] += AAD_PASSIVE(w_[i]) * ((kp - kk) * v_vals[kk + 1] + (1.0 + kk - kp) * v_vals[kk]);
                }
            }
        };

        computeGeneric(std_dev_const, dx_const, dx2_const, r_base.data());

        // d/d(dx)
        computeGeneric(std_dev_const, dx_const + h, dx2_const, r_up.data());
        for (int k = 0; k < N; ++k)
            drdx[k] = (r_up[k] - r_base[k]) / h;

        // d/d(std_dev)
        computeGeneric(std_dev_const + h, dx_const, dx2_const, r_up.data());
        for (int k = 0; k < N; ++k)
            drds[k] = (r_up[k] - r_base[k]) / h;

        // d/d(dx2)
        computeGeneric(std_dev_const, dx_const, dx2_const + h, r_up.data());
        for (int k = 0; k < N; ++k)
            drdx2[k] = (r_up[k] - r_base[k]) / h;

        // Step 3: Add correction ON TAPE
        // correction[k] = drdx[k] * (dx - dx_const) + drds[k] * (std_dev - std_dev_const) + drdx2[k] * (dx2 - dx2_const)
        // At recording time dx == dx_const so correction is zero.
        // In reverse, d(correction)/d(dx) = drdx[k] which flows through tape to alpha.
        Real dx_delta = dx - Real(dx_const);
        Real sd_delta = std_dev - Real(std_dev_const);
        Real dx2_delta = dx2 - Real(dx2_const);

        for (int k = 0; k < N; ++k) {
            Real correction = Real(drdx[k]) * dx_delta
                            + Real(drds[k]) * sd_delta
                            + Real(drdx2[k]) * dx2_delta;
            result.set(k, result[k] + correction);
        }
    }

    return result;
}
#endif

RandomVariable LgmConvolutionSolver2::rollback(const RandomVariable& v, const Real t1, const Real t0, Size) const {
    if (QuantLib::close_enough(t0, t1) || v.deterministic())
        return v;

#ifdef AADC_QL
    if (useAADCExtFunc && idouble::isRecording()) {
        return aadcRollback(v, t1, t0);
    }
#endif

    QL_REQUIRE(t0 < t1, "LgmConvolutionSolver2::rollback(): t0 (" << t0 << ") < t1 (" << t1 << ") required.");
    Real sigma = std::sqrt(model_->parametrization()->zeta(t1));
    Real dx = sigma / static_cast<Real>(nx_);
    if (QuantLib::close_enough(t0, 0.0)) {
        // rollback from t1 to t0 = 0
        Real value = 0.0;
        for (int i = 0; i <= 2 * my_; i++) {
            // Map y index to x index, not integer in general
            Real kp = y_[i] * sigma / dx + mx_;
            // Adjacent integer x index <= k
            int kk = int(floor(kp));
            // Get value at kp by linear interpolation on
            // kk <= kp <= kk + 1 with flat extrapolation
            value +=
                w_[i] *
                (kk < 0 ? v[0] : (kk + 1 > 2 * mx_ ? v[2 * mx_] : (kp - kk) * v[kk + 1] + (1.0 + kk - kp) * v[kk]));
        }
        return RandomVariable(2 * mx_ + 1, value);
    } else {
        RandomVariable value(2 * mx_ + 1, 0.0);
        value.expand();
        // rollback from t1 to t0 > 0
        Real std = std::sqrt(model_->parametrization()->zeta(t1) - model_->parametrization()->zeta(t0));
        Real dx2 = std::sqrt(model_->parametrization()->zeta(t0)) / static_cast<Real>(nx_);
        for (int k = 0; k <= 2 * mx_; k++) {
            for (int i = 0; i <= 2 * my_; i++) {
                // Map y index to x index, not integer in generalTo
                Real kp = (dx2 * (k - mx_) + y_[i] * std) / dx + mx_;
                // Adjacent integer x index <= k
                int kk = int(floor(kp));
                // Get value at kp by linear interpolation on
                // kk <= kp <= kk + 1 with flat extrapolation
                value.set(k, value[k] + w_[i] * (kk < 0 ? v[0]
                                                        : (kk + 1 > 2 * mx_
                                                               ? v[2 * mx_]
                                                               : (kp - kk) * v[kk + 1] + (1.0 + kk - kp) * v[kk])));
            }
        }
        return value;
    }
}

} // namespace QuantExt
