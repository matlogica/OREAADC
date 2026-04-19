#pragma once
#ifdef AADC_QL

#include <aadc/aadc_ext.h>
#include <aadc/idouble.h>
#include <qle/math/randomvariable.hpp>
#include <vector>
#include <cmath>

namespace QuantExt {

// External function for LGM convolution rollback.
// Only v[j] grid values are registered as AADC inputs/outputs.
// sigma, dx, std_dev, dx2 are stored as plain double constants —
// their sensitivity is handled via an on-tape linearization correction
// in aadcRollback() (see lgmconvolutionsolver2.cpp).
class LgmRollbackExtFunc : public aadc::ConstStateExtFunc {
public:
    // Non-t0 constructor: rollback from t1 > t0 > 0
    // sigma_in, dx_in, std_dev_in, dx2_in are Real but only their passive values are stored.
    LgmRollbackExtFunc(
        RandomVariable& result,
        const RandomVariable& v,
        Real sigma_in,
        Real dx_in,
        Real std_dev_in,
        Real dx2_in,
        int mx, int my, int nx,
        const std::vector<Real>& w,
        const std::vector<Real>& y)
        : mx_(mx), my_(my), nx_(nx), is_t0_zero_(false),
          sigma_const_(AAD_PASSIVE(sigma_in)),
          dx_const_(AAD_PASSIVE(dx_in)),
          std_dev_const_(AAD_PASSIVE(std_dev_in)),
          dx2_const_(AAD_PASSIVE(dx2_in))
    {
        init(result, v, w, y);
    }

    // t0=0 constructor
    LgmRollbackExtFunc(
        RandomVariable& result,
        const RandomVariable& v,
        Real sigma_in,
        Real dx_in,
        int mx, int my, int nx,
        const std::vector<Real>& w,
        const std::vector<Real>& y)
        : mx_(mx), my_(my), nx_(nx), is_t0_zero_(true),
          sigma_const_(AAD_PASSIVE(sigma_in)),
          dx_const_(AAD_PASSIVE(dx_in)),
          std_dev_const_(0.0),
          dx2_const_(0.0)
    {
        init(result, v, w, y);
    }

    template<typename mmType>
    void forward(mmType* v) const {
        if (!is_any_random_) return;
        int N = 2 * mx_ + 1;
        const int AVX_length = aadc::mmSize<mmType>();

        fwd_v_in_.resize(AVX_length);

        std::vector<double> v_in(N);
        for (int avxi = 0; avxi < AVX_length; ++avxi) {
            for (int j = 0; j < N; ++j) {
                aadc::ExtFuncInScalarParamValue tmp;
                tmp.setValue(in_v[j], v, avxi);
                v_in[j] = tmp.val;
            }
            fwd_v_in_[avxi] = v_in;

            if (is_t0_zero_) {
                double value = 0.0;
                computeRollbackT0(v_in.data(), N, sigma_const_, dx_const_, value);
                for (int k = 0; k < N; ++k) {
                    aadc::ExtFuncOutScalarParamValue res;
                    res.val = value;
                    res.setValue(out_value[k], v, avxi);
                }
            } else {
                std::vector<double> v_out(N);
                computeRollbackGeneric(v_in.data(), N, std_dev_const_, dx_const_, dx2_const_, v_out.data());
                for (int k = 0; k < N; ++k) {
                    aadc::ExtFuncOutScalarParamValue res;
                    res.val = v_out[k];
                    res.setValue(out_value[k], v, avxi);
                }
            }
        }
    }

    template<class mmType>
    void reverse(const mmType* v, mmType* d) const {
        if (!is_any_diff_) return;
        int N = 2 * mx_ + 1;
        int Nw = 2 * my_ + 1;
        const int AVX_length = aadc::mmSize<mmType>();
        for (int avxi = 0; avxi < AVX_length; ++avxi) {
            [[maybe_unused]] const std::vector<double>& v_in = fwd_v_in_[avxi];

            std::vector<double> d_out(N);
            for (int k = 0; k < N; ++k)
                d_out[k] = out_value[k].getDiff(d, avxi);

            // Analytical grid value adjoints (rollback is linear in v[])
            std::vector<double> d_v(N, 0.0);
            if (is_t0_zero_) {
                double d_value_total = 0.0;
                for (int k = 0; k < N; ++k) d_value_total += d_out[k];
                for (int i = 0; i < Nw; ++i) {
                    double kp = y_[i] * sigma_const_ / dx_const_ + mx_;
                    int kk = static_cast<int>(std::floor(kp));
                    if (kk < 0) {
                        d_v[0] += d_value_total * w_[i];
                    } else if (kk + 1 > 2 * mx_) {
                        d_v[2 * mx_] += d_value_total * w_[i];
                    } else {
                        double a = kp - kk;
                        d_v[kk] += d_value_total * w_[i] * (1.0 - a);
                        d_v[kk + 1] += d_value_total * w_[i] * a;
                    }
                }
            } else {
                for (int k = 0; k < N; ++k) {
                    if (d_out[k] == 0.0) continue;
                    for (int i = 0; i < Nw; ++i) {
                        double kp = (dx2_const_ * (k - mx_) + y_[i] * std_dev_const_) / dx_const_ + mx_;
                        int kk = static_cast<int>(std::floor(kp));
                        if (kk < 0) {
                            d_v[0] += d_out[k] * w_[i];
                        } else if (kk + 1 > 2 * mx_) {
                            d_v[2 * mx_] += d_out[k] * w_[i];
                        } else {
                            double a = kp - kk;
                            d_v[kk] += d_out[k] * w_[i] * (1.0 - a);
                            d_v[kk + 1] += d_out[k] * w_[i] * a;
                        }
                    }
                }
            }
            for (int j = 0; j < N; ++j) {
                if (d_v[j] != 0.0)
                    in_v[j].addDiff(d, avxi, d_v[j]);
            }
            // No FD block for sigma/dx/std_dev/dx2 — handled by on-tape
            // linearization correction in aadcRollback().
        }
    }

private:
    int mx_, my_, nx_;
    bool is_t0_zero_;

    // Constant parameter values (not tape-tracked)
    double sigma_const_, dx_const_, std_dev_const_, dx2_const_;

    // AADC-registered input params — only v[j] grid values
    std::vector<aadc::ExtFuncInScalarParam> in_v;
    std::vector<aadc::ExtFuncOutScalarParam> out_value;
    std::vector<double> w_, y_;
    bool is_any_random_, is_any_diff_;

    mutable std::vector<std::vector<double>> fwd_v_in_;

    void init(RandomVariable& result, const RandomVariable& v,
              const std::vector<Real>& w, const std::vector<Real>& y) {
        int N = 2 * mx_ + 1;
        int Nw = 2 * my_ + 1;

        w_.resize(Nw);
        y_.resize(Nw);
        for (int i = 0; i < Nw; ++i) {
            w_[i] = AAD_PASSIVE(w[i]);
            y_[i] = AAD_PASSIVE(y[i]);
        }

        in_v.reserve(N);
        Real* v_data = const_cast<RandomVariable&>(v).data();
        for (int j = 0; j < N; ++j)
            in_v.emplace_back(v_data[j]);

        is_any_random_ = false;
        is_any_diff_ = false;
        for (int j = 0; j < N; ++j) {
            is_any_random_ = is_any_random_ || in_v[j].is_random;
            is_any_diff_ = is_any_diff_ || in_v[j].is_diff;
        }

        // Compute recording-time result values using constant params
        idouble::pauseRecording();
        std::vector<double> v_vals(N);
        for (int j = 0; j < N; ++j)
            v_vals[j] = in_v[j].rec_val;

        if (is_t0_zero_) {
            double value = 0.0;
            computeRollbackT0(v_vals.data(), N, sigma_const_, dx_const_, value);
            for (int k = 0; k < N; ++k)
                result.set(k, value);
        } else {
            std::vector<double> v_out(N);
            computeRollbackGeneric(v_vals.data(), N, std_dev_const_, dx_const_, dx2_const_, v_out.data());
            for (int k = 0; k < N; ++k)
                result.set(k, v_out[k]);
        }
        idouble::resumeRecording();

        Real* res_data = result.data();
        out_value.resize(N);
        for (int k = 0; k < N; ++k)
            out_value[k].bind(res_data[k], is_any_random_, is_any_diff_);
    }

    void computeRollbackT0(const double* v_in, int N, double sigma, double dx, double& value) const {
        int Nw = 2 * my_ + 1;
        value = 0.0;
        for (int i = 0; i < Nw; ++i) {
            double kp = y_[i] * sigma / dx + mx_;
            int kk = static_cast<int>(std::floor(kp));
            if (kk < 0)
                value += w_[i] * v_in[0];
            else if (kk + 1 > 2 * mx_)
                value += w_[i] * v_in[2 * mx_];
            else
                value += w_[i] * ((kp - kk) * v_in[kk + 1] + (1.0 + kk - kp) * v_in[kk]);
        }
    }

    void computeRollbackGeneric(const double* v_in, int N, double std_dev, double dx, double dx2, double* v_out) const {
        int Nw = 2 * my_ + 1;
        for (int k = 0; k < N; ++k) {
            v_out[k] = 0.0;
            for (int i = 0; i < Nw; ++i) {
                double kp = (dx2 * (k - mx_) + y_[i] * std_dev) / dx + mx_;
                int kk = static_cast<int>(std::floor(kp));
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
