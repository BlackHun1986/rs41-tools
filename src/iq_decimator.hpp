// iq_decimator.hpp — 광대역 IQ(예: Airspy R2 2.5/10 MSPS)를 rs41mod 가 받는
// 약 48 kHz IQ 로 낮추는 헤더 전용 DSP (외부 의존성 없음).
//
// 구성: (선택) 주파수 이동(NCO) → 1단 FIR 데시메이션 → (선택) 2단 FIR 데시메이션
//   - 총 데시메이션 D = round(입력율 / 48000). 출력율 = 입력율 / D (정확히 48000 은 아님).
//     2.5 MSPS → D=52 → 48076.92 Hz,  10 MSPS → D=208 → 48076.92 Hz.
//     rs41mod 는 샘플율을 인자로 받으므로(`- <sr> <bits>`) 48077 을 넘기면 된다.
//   - D 가 4 의 배수이면 192 kHz 중간율을 거쳐 2단으로 처리해 CPU 를 줄인다.
//   - 필터: Kaiser 창 sinc 저역통과, 통과대역 ±10 kHz, 80 dB 이상 감쇠 설계.
#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace rs41iq {

using cf = std::complex<float>;

constexpr double kPi = 3.14159265358979323846;
constexpr double kTargetOutRate = 48000.0;
constexpr double kPassbandHz = 10000.0;

inline double bessel_i0(double x) {
    double sum = 1.0, term = 1.0;
    const double q = x * x / 4.0;
    for (int k = 1; k < 200; ++k) {
        term *= q / (static_cast<double>(k) * k);
        sum += term;
        if (term < 1e-14 * sum) break;
    }
    return sum;
}

// Kaiser 창 저역통과 FIR (홀수 길이, 대칭, 직류 이득 1).
inline std::vector<float> design_lowpass(double fs, double fpass, double fstop, double atten_db) {
    const double dw = 2.0 * kPi * (fstop - fpass) / fs;  // 천이대역 폭 (rad/sample)
    double beta;
    if (atten_db > 50.0) beta = 0.1102 * (atten_db - 8.7);
    else if (atten_db >= 21.0) beta = 0.5842 * std::pow(atten_db - 21.0, 0.4) + 0.07886 * (atten_db - 21.0);
    else beta = 0.0;
    int n = static_cast<int>(std::ceil((atten_db - 7.95) / (2.285 * dw))) + 1;
    if (n < 3) n = 3;
    if (n % 2 == 0) ++n;
    const double fc = 0.5 * (fpass + fstop) / fs;  // 정규화 차단 주파수 (cycles/sample)
    const int mid = n / 2;
    std::vector<double> h(static_cast<size_t>(n));
    const double i0b = bessel_i0(beta);
    double sum = 0.0;
    for (int i = 0; i < n; ++i) {
        const double m = i - mid;
        const double sinc = (m == 0.0) ? 2.0 * fc : std::sin(2.0 * kPi * fc * m) / (kPi * m);
        const double r = (mid == 0) ? 0.0 : m / mid;
        const double w = bessel_i0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0b;
        h[static_cast<size_t>(i)] = sinc * w;
        sum += h[static_cast<size_t>(i)];
    }
    std::vector<float> out(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) out[static_cast<size_t>(i)] = static_cast<float>(h[static_cast<size_t>(i)] / sum);
    return out;
}

// 복소 입력, 실수 탭 FIR + M:1 데시메이션. 청크 경계와 무관하게 동일한 출력을 낸다.
class FirDecimator {
public:
    FirDecimator(std::vector<float> taps, int m) : taps_(std::move(taps)), m_(m < 1 ? 1 : m) {
        hist_.assign(2 * (taps_.size() - 1), 0.0f);
    }

    // 입력: 인터리브 float (I,Q,...) n 샘플. 출력은 out 뒤에 덧붙인다 (인터리브 I,Q).
    void process(const float* in, size_t n, std::vector<float>& out) {
        const size_t ntap = taps_.size();
        work_.assign(hist_.begin(), hist_.end());
        work_.insert(work_.end(), in, in + 2 * n);
        const size_t total = work_.size() / 2;
        size_t p = pos_;
        while (p + ntap <= total) {
            const float* w = work_.data() + 2 * p;
            float ai = 0.0f, aq = 0.0f;
            for (size_t k = 0; k < ntap; ++k) {
                const float t = taps_[k];
                ai += t * w[2 * k];
                aq += t * w[2 * k + 1];
            }
            out.push_back(ai);
            out.push_back(aq);
            p += static_cast<size_t>(m_);
        }
        const size_t keep = ntap - 1;
        const size_t drop = total - keep;
        hist_.assign(work_.begin() + static_cast<std::ptrdiff_t>(2 * drop), work_.end());
        pos_ = p - drop;
    }

    size_t num_taps() const { return taps_.size(); }
    int factor() const { return m_; }

private:
    std::vector<float> taps_;
    int m_;
    std::vector<float> hist_;
    std::vector<float> work_;
    size_t pos_ = 0;
};

// 총 데시메이션 계획 (입력율 → 출력율).
struct Plan {
    double in_rate = 0;
    int total = 1;     // D
    int stage1 = 1;
    int stage2 = 1;    // 1 이면 단일 단계
    double out_rate = 0;
    long out_rate_int() const { return std::lround(out_rate); }
};

inline Plan make_plan(double in_rate, double target = kTargetOutRate) {
    Plan p;
    p.in_rate = in_rate;
    int d = static_cast<int>(std::lround(in_rate / target));
    if (d < 1) d = 1;
    p.total = d;
    if (d % 4 == 0 && d >= 8) {
        p.stage1 = d / 4;
        p.stage2 = 4;
    } else {
        p.stage1 = d;
        p.stage2 = 1;
    }
    p.out_rate = in_rate / d;
    return p;
}

// NCO 주파수 이동 + 데시메이션 체인.
class Decimator {
public:
    // shift_hz: 입력 중심 기준 신호의 위치(+면 신호가 중심보다 위). 신호를 0 Hz 로 옮긴다.
    Decimator(double in_rate, double shift_hz, double target = kTargetOutRate, double passband_hz = kPassbandHz)
        : plan_(make_plan(in_rate, target)), shift_hz_(shift_hz) {
        const double kPassbandHz = passband_hz;  // 아래 설계식에서 쓰는 통과 대역 (기본 10 kHz)
        const double fs1_out = in_rate / plan_.stage1;
        if (plan_.stage2 > 1) {
            s1_ = std::make_unique<FirDecimator>(
                design_lowpass(in_rate, kPassbandHz, fs1_out - kPassbandHz - 4000.0, 80.0), plan_.stage1);
            s2_ = std::make_unique<FirDecimator>(
                design_lowpass(fs1_out, kPassbandHz, plan_.out_rate - kPassbandHz, 80.0), plan_.stage2);
        } else if (plan_.stage1 > 1) {
            s1_ = std::make_unique<FirDecimator>(
                design_lowpass(in_rate, kPassbandHz, plan_.out_rate - kPassbandHz, 80.0), plan_.stage1);
        }
        if (shift_hz_ != 0.0) {
            const double w = -2.0 * kPi * shift_hz_ / in_rate;
            step_r_ = std::cos(w);
            step_i_ = std::sin(w);
        }
    }

    const Plan& plan() const { return plan_; }

    // in: 인터리브 float IQ n 샘플. out: 인터리브 float IQ (덧붙임).
    void process(const float* in, size_t n, std::vector<float>& out) {
        const float* src = in;
        if (shift_hz_ != 0.0) {
            mixed_.resize(2 * n);
            for (size_t i = 0; i < n; ++i) {
                const float c = static_cast<float>(pr_);
                const float s = static_cast<float>(pi_);
                const float xi = in[2 * i], xq = in[2 * i + 1];
                mixed_[2 * i] = xi * c - xq * s;
                mixed_[2 * i + 1] = xi * s + xq * c;
                const double nr = pr_ * step_r_ - pi_ * step_i_;
                const double ni = pr_ * step_i_ + pi_ * step_r_;
                pr_ = nr;
                pi_ = ni;
                if ((++count_ & 1023u) == 0) {  // 진폭 드리프트 보정
                    const double g = 1.0 / std::sqrt(pr_ * pr_ + pi_ * pi_);
                    pr_ *= g;
                    pi_ *= g;
                }
            }
            src = mixed_.data();
        }
        if (!s1_) {
            out.insert(out.end(), src, src + 2 * n);
            return;
        }
        if (!s2_) {
            s1_->process(src, n, out);
            return;
        }
        mid_.clear();
        s1_->process(src, n, mid_);
        s2_->process(mid_.data(), mid_.size() / 2, out);
    }

private:
    Plan plan_;
    double shift_hz_;
    double step_r_ = 1.0, step_i_ = 0.0;
    double pr_ = 1.0, pi_ = 0.0;
    uint64_t count_ = 0;
    std::unique_ptr<FirDecimator> s1_, s2_;
    std::vector<float> mixed_, mid_;
};

}  // namespace rs41iq
