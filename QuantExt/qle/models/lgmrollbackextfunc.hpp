#pragma once
#ifdef AADC_QL

// =============================================================================
// NG PORT of the LGM convolution-rollback external function.
//
// WHAT CHANGED AND WHY
// --------------------
// This was an AADC 1.x `aadc::ConstStateExtFunc` with `forward(mmType*)` /
// `reverse(const mmType*, mmType*)` and `aadc::ExtFuncIn/OutScalarParam`
// operands. aadc-ng issue #408 DELETED that base class outright: it extended
// through a VIRTUAL `forwardImpl`, a virtual cannot be a template, so a block
// written against it could not express per-lane behaviour at all.
//
// The replacement — and the ONE ext-func vocabulary in aadc-ng — is a CRTP
// `ComputeBlockT<Derived>` with kind-generic `blockForward<WS>` /
// `blockReverse<WS>`, plus `aadcNG::ExtInParam` / `aadcNG::ExtOutParam` for
// the operands. Those adapters are a strict improvement here, not just a
// rename: `ExtInParam::addDiff` packages aadc-ng's issue-#199 first-access
// adjoint protocol (flag-gated out-adjoint read, seed-then-accumulate) and
// short-circuits on operands whose bank carries NO adjoint plane — a passive
// constants-pool c-ref, or a NoDiff R-bank input. Under the old flat v[]/d[]
// arrays every index addressed *something*; under per-bank storage the raw
// spelling segfaults, and the grid values here really can bind passive.
//
// TWO BEHAVIOURAL NOTES
//   * The 1.x `is_any_random_` / `is_any_diff_` early-outs are GONE. They were
//     aadc-ng issue #402: a block that forgot that gate produced a silent zero,
//     and the CRTP base has no gate to forget. `ExtInParam` handles the passive
//     case per-operand instead, which is strictly finer-grained.
//   * The block declares itself SCALAR-ONLY. It always was: the rollback
//     indexes v_in[floor(kp)] by a value-derived integer, so each lane would
//     take its own data-dependent path. Declaring the narrower mask makes a
//     vector drive hit aadc-ng's DEFINED unsupported-kind latch rather than
//     silently replaying lane 0's answer across every lane.
//
// UNCHANGED: only the v[j] grid values are registered as inputs/outputs.
// sigma, dx, std_dev, dx2 stay plain double constants — their sensitivity is
// carried by the on-tape linearisation correction in aadcRollback()
// (lgmconvolutionsolver2.cpp).
// =============================================================================

#include <aadc/aadc_ext.h>
#include <aadc/idouble.h>
#include <aadcNG/aadcNG.h>
#include <qle/math/randomvariable.hpp>
#include <memory>
#include <vector>
#include <cmath>

namespace QuantExt {

class LgmRollbackExtFunc : public aadcNG::ComputeBlockT<LgmRollbackExtFunc> {
public:
    LgmRollbackExtFunc() {
        name = "lgm_rollback";
        // Scalar-only — see the header note on data-dependent lane paths.
        m_supported_kinds = aadcNG::kindMask(CAADNG_WS_ScalarF64);
    }

    // ── Factory: performs aadc-ng's ORDERING CONTRACT ────────────────────
    // Operand binds must precede attachExtFuncBlock (an operand's markAsOutput
    // can record a real Op_CopyT — the issue-#79 reroute of a recycled
    // non-Random slot — which has to replay in the PROLOGUE segment); the
    // result binds must follow it (markAsInput mints a fresh virgin slot,
    // issue #61, and records nothing). Doing this inside a constructor, the
    // way the 1.x version did, cannot express that split — hence a factory.
    //
    // t0 > 0 overload.
    static std::shared_ptr<LgmRollbackExtFunc> attach(
        RandomVariable& result, const RandomVariable& v,
        Real sigma_in, Real dx_in, Real std_dev_in, Real dx2_in,
        int mx, int my, int nx,
        const std::vector<Real>& w, const std::vector<Real>& y)
    {
        auto blk = std::make_shared<LgmRollbackExtFunc>();
        blk->mx_ = mx; blk->my_ = my; blk->nx_ = nx;
        blk->is_t0_zero_    = false;
        blk->sigma_const_   = AAD_PASSIVE(sigma_in);
        blk->dx_const_      = AAD_PASSIVE(dx_in);
        blk->std_dev_const_ = AAD_PASSIVE(std_dev_in);
        blk->dx2_const_     = AAD_PASSIVE(dx2_in);
        sequence(blk, result, v, w, y);
        return blk;
    }

    // t0 == 0 overload.
    static std::shared_ptr<LgmRollbackExtFunc> attach(
        RandomVariable& result, const RandomVariable& v,
        Real sigma_in, Real dx_in,
        int mx, int my, int nx,
        const std::vector<Real>& w, const std::vector<Real>& y)
    {
        auto blk = std::make_shared<LgmRollbackExtFunc>();
        blk->mx_ = mx; blk->my_ = my; blk->nx_ = nx;
        blk->is_t0_zero_    = true;
        blk->sigma_const_   = AAD_PASSIVE(sigma_in);
        blk->dx_const_      = AAD_PASSIVE(dx_in);
        blk->std_dev_const_ = 0.0;
        blk->dx2_const_     = 0.0;
        sequence(blk, result, v, w, y);
        return blk;
    }

    // ── Forward ─────────────────────────────────────────────────────────
    // Replaces 1.x `forward(mmType* v)`. The per-lane loop is over WS::lanes
    // rather than aadc::mmSize<mmType>(), and the operand/result accesses go
    // through ExtInParam::get / ExtOutParam::set instead of raw slot writes:
    // under per-bank, lane-strided workspace storage a flat index no longer
    // addresses a slot.
    template <class WS>
    void blockForward(aadcNG::AADCWorkSpace<WS>& ws,
                      aadcNG::StatePtr& block_state,
                      aadcNG::BlockRun& /*run*/) const
    {
        const int N = 2 * mx_ + 1;

        auto state = std::make_shared<State>();
        state->v_in.assign(WS::lanes, std::vector<double>(N));

        for (uint32_t l = 0; l < WS::lanes; ++l) {
            std::vector<double>& v_in = state->v_in[l];
            for (int j = 0; j < N; ++j)
                v_in[j] = in_v[j].get(ws, l);

            if (is_t0_zero_) {
                double value = 0.0;
                computeRollbackT0(v_in.data(), N, sigma_const_, dx_const_, value);
                for (int k = 0; k < N; ++k)
                    out_value[k].set(ws, l, value);
            } else {
                std::vector<double> v_out(N);
                computeRollbackGeneric(v_in.data(), N, std_dev_const_, dx_const_,
                                       dx2_const_, v_out.data());
                for (int k = 0; k < N; ++k)
                    out_value[k].set(ws, l, v_out[k]);
            }
        }
        block_state = state;
    }

    // ── Reverse ─────────────────────────────────────────────────────────
    // Replaces 1.x `reverse(const mmType*, mmType*)`. The rollback is LINEAR in
    // v[], so the interpolation weights ARE the partials; each is handed to
    // ExtInParam::addDiff, which reads the corresponding output's adjoint
    // (flag-gated) and accumulates under the issue-#199 protocol. The 1.x code
    // read d_out[k] itself and did the multiply-accumulate by hand into the
    // flat d[] array — that spelling has no per-bank equivalent.
    template <class WS>
    void blockReverse(aadcNG::AADCWorkSpace<WS>& ws,
                      aadcNG::StatePtr& /*block_state*/,
                      aadcNG::BlockRun& /*run*/) const
    {
        const int N  = 2 * mx_ + 1;
        const int Nw = 2 * my_ + 1;

        for (uint32_t l = 0; l < WS::lanes; ++l) {
            if (is_t0_zero_) {
                // Every output carries the same scalar, so each output's
                // adjoint contributes through the same interpolation weights.
                for (int i = 0; i < Nw; ++i) {
                    const double kp = y_[i] * sigma_const_ / dx_const_ + mx_;
                    const int kk = static_cast<int>(std::floor(kp));
                    for (int k = 0; k < N; ++k) {
                        if (kk < 0) {
                            in_v[0].addDiff(ws, l, out_value[k], w_[i]);
                        } else if (kk + 1 > 2 * mx_) {
                            in_v[2 * mx_].addDiff(ws, l, out_value[k], w_[i]);
                        } else {
                            const double a = kp - kk;
                            in_v[kk    ].addDiff(ws, l, out_value[k], w_[i] * (1.0 - a));
                            in_v[kk + 1].addDiff(ws, l, out_value[k], w_[i] * a);
                        }
                    }
                }
            } else {
                for (int k = 0; k < N; ++k) {
                    for (int i = 0; i < Nw; ++i) {
                        const double kp =
                            (dx2_const_ * (k - mx_) + y_[i] * std_dev_const_) / dx_const_ + mx_;
                        const int kk = static_cast<int>(std::floor(kp));
                        if (kk < 0) {
                            in_v[0].addDiff(ws, l, out_value[k], w_[i]);
                        } else if (kk + 1 > 2 * mx_) {
                            in_v[2 * mx_].addDiff(ws, l, out_value[k], w_[i]);
                        } else {
                            const double a = kp - kk;
                            in_v[kk    ].addDiff(ws, l, out_value[k], w_[i] * (1.0 - a));
                            in_v[kk + 1].addDiff(ws, l, out_value[k], w_[i] * a);
                        }
                    }
                }
            }
            // No FD block for sigma/dx/std_dev/dx2 — those are handled by the
            // on-tape linearisation correction in aadcRollback().
        }
    }

private:
    // Per-run scratch. aadc-ng issue #332 made block state OPAQUE
    // (aadcNG::StatePtr = std::shared_ptr<void>), so there is no base class to
    // derive from any more.
    struct State {
        std::vector<std::vector<double>> v_in;   // [lane][gridpoint]
    };

    int mx_ = 0, my_ = 0, nx_ = 0;
    bool is_t0_zero_ = false;

    // Constant parameter values (not tape-tracked).
    double sigma_const_ = 0.0, dx_const_ = 0.0, std_dev_const_ = 0.0, dx2_const_ = 0.0;

    // AADC-registered params — only the v[j] grid values.
    std::vector<aadcNG::ExtInParam>  in_v;
    std::vector<aadcNG::ExtOutParam> out_value;
    std::vector<double> w_, y_;

    // Runs aadc-ng's ordering contract. Takes the OWNING shared_ptr because
    // attachExtFuncBlock stores a shared_ptr<const Blk> in the tape's block
    // tree — the tape is what keeps the block alive for replay, so the pointer
    // handed to it must be the real one, not an aliasing view of `this`.
    static void sequence(const std::shared_ptr<LgmRollbackExtFunc>& blk,
                         RandomVariable& result, const RandomVariable& v,
                         const std::vector<Real>& w, const std::vector<Real>& y) {
        const int N  = 2 * blk->mx_ + 1;
        const int Nw = 2 * blk->my_ + 1;

        blk->w_.resize(Nw);
        blk->y_.resize(Nw);
        for (int i = 0; i < Nw; ++i) {
            blk->w_[i] = AAD_PASSIVE(w[i]);
            blk->y_[i] = AAD_PASSIVE(y[i]);
        }

        // 1. OPERANDS FIRST (see the ordering contract on attach()).
        blk->in_v.resize(N);
        Real* v_data = const_cast<RandomVariable&>(v).data();
        std::vector<double> v_vals(N);
        for (int j = 0; j < N; ++j) {
            // Read the record-time value BEFORE bind: bind() calls
            // markAsOutput, which on a non-Random recycled slot performs the
            // issue-#79 reroute, and we want the operand's own value either way.
            v_vals[j] = AAD_PASSIVE_SAFE(v_data[j]);
            blk->in_v[j].bind(v_data[j]);
        }

        // OR of the operand banks — decides which bank the results land in
        // (aadc-ng issue #206). Passive c-refs contribute 0.
        uint8_t or_flags = 0;
        for (int j = 0; j < N; ++j)
            or_flags = static_cast<uint8_t>(or_flags | blk->in_v[j].bankFlags());

        // 2. CHECKPOINT + ATTACH.
        aadcNG::attachExtFuncBlock(blk, "lgm_rollback");

        // 3. Record-time result values, computed with recording PAUSED so this
        //    scalar arithmetic emits no tape ops, then RESULTS BOUND.
        idouble::pauseRecording();
        if (blk->is_t0_zero_) {
            double value = 0.0;
            blk->computeRollbackT0(v_vals.data(), N, blk->sigma_const_, blk->dx_const_, value);
            for (int k = 0; k < N; ++k) result.set(k, value);
        } else {
            std::vector<double> v_out(N);
            blk->computeRollbackGeneric(v_vals.data(), N, blk->std_dev_const_,
                                        blk->dx_const_, blk->dx2_const_, v_out.data());
            for (int k = 0; k < N; ++k) result.set(k, v_out[k]);
        }
        idouble::resumeRecording();

        blk->out_value.resize(N);
        if (or_flags == 0) {
            // Every grid value bound passive: there is nothing to differentiate,
            // and ExtOutParam::bind asserts on an all-passive result (code 0).
            // Leave the results as the plain record-time constants written above.
            return;
        }
        Real* res_data = result.data();
        for (int k = 0; k < N; ++k)
            blk->out_value[k].bind(res_data[k], or_flags);
    }

    void computeRollbackT0(const double* v_in, int /*N*/, double sigma, double dx,
                           double& value) const {
        const int Nw = 2 * my_ + 1;
        value = 0.0;
        for (int i = 0; i < Nw; ++i) {
            const double kp = y_[i] * sigma / dx + mx_;
            const int kk = static_cast<int>(std::floor(kp));
            if (kk < 0)
                value += w_[i] * v_in[0];
            else if (kk + 1 > 2 * mx_)
                value += w_[i] * v_in[2 * mx_];
            else
                value += w_[i] * ((kp - kk) * v_in[kk + 1] + (1.0 + kk - kp) * v_in[kk]);
        }
    }

    void computeRollbackGeneric(const double* v_in, int N, double std_dev, double dx,
                                double dx2, double* v_out) const {
        const int Nw = 2 * my_ + 1;
        for (int k = 0; k < N; ++k) {
            v_out[k] = 0.0;
            for (int i = 0; i < Nw; ++i) {
                const double kp = (dx2 * (k - mx_) + y_[i] * std_dev) / dx + mx_;
                const int kk = static_cast<int>(std::floor(kp));
                if (kk < 0)
                    v_out[k] += w_[i] * v_in[0];
                else if (kk + 1 > 2 * mx_)
                    v_out[k] += w_[i] * v_in[2 * mx_];
                else
                    v_out[k] += w_[i] * ((kp - kk) * v_in[kk + 1] + (1.0 + kk - kp) * v_in[kk]);
            }
        }
    }
};

} // namespace QuantExt

#endif // AADC_QL
