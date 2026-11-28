// spectrum.hpp — 헤더 전용 스펙트럼 분석 (외부 의존성 없음).
//
// airspy_rx 가 내는 광대역 IQ(10 MSPS 등)를 평균 FFT(Welch, Hann, 50% 겹침)로 전력 스펙트럼으로 만들고,
// 중심 주파수가 다른 여러 번의 캡처를 하나의 400–406 MHz 스펙트럼으로 합친 다음,
// 잡음 바닥 대비 피크(신호)를 찾는다.
//
// DC(중심) 스퍼: 각 캡처의 중심 ±kDcExcludeHz 는 쓰지 않는다. 중심을 서로 다르게 잡은 다른 캡처가 그 구간을 덮는다.
// 단위: dBFS (복소 풀스케일 톤 = 0 dBFS). 잡음 바닥은 스펙트럼 전체의 중앙값.
#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

namespace rs41spec {

constexpr double kPi = 3.14159265358979323846;
constexpr size_t kFftSize = 4096;          // 10 MSPS 에서 bin = 2.44 kHz
constexpr double kDcExcludeHz = 100e3;     // 캡처 중심 ±100 kHz 는 버림 (DC/LO 누설)
constexpr double kUsableFraction = 0.40;   // 샘플율의 ±40% 만 사용 (Airspy R2 의 필터 롤오프 피함: 10 MSPS → ±4 MHz)

// ---------------- FFT (radix-2, in-place) ----------------
class Fft {
public:
    explicit Fft(size_t n) : n_(n), tw_(n / 2), rev_(n) {
        for (size_t i = 0; i < n / 2; ++i) {
            const double a = -2.0 * kPi * static_cast<double>(i) / static_cast<double>(n);
            tw_[i] = std::complex<float>(static_cast<float>(std::cos(a)), static_cast<float>(std::sin(a)));
        }
        size_t bits = 0;
        while ((size_t(1) << bits) < n) ++bits;
        for (size_t i = 0; i < n; ++i) {
            size_t r = 0;
            for (size_t b = 0; b < bits; ++b)
                if (i & (size_t(1) << b)) r |= size_t(1) << (bits - 1 - b);
            rev_[i] = r;
        }
    }
    size_t size() const { return n_; }
    void forward(std::complex<float>* x) const {
        for (size_t i = 0; i < n_; ++i)
            if (rev_[i] > i) std::swap(x[i], x[rev_[i]]);
        for (size_t len = 2; len <= n_; len <<= 1) {
            const size_t half = len / 2, step = n_ / len;
            for (size_t i = 0; i < n_; i += len) {
                for (size_t k = 0; k < half; ++k) {
                    const std::complex<float> t = x[i + k + half] * tw_[k * step];
                    x[i + k + half] = x[i + k] - t;
                    x[i + k] += t;
                }
            }
        }
    }

private:
    size_t n_;
    std::vector<std::complex<float>> tw_;
    std::vector<size_t> rev_;
};

// ---------------- Welch 누적기 (한 번의 캡처) ----------------
class Welch {
public:
    Welch() : fft_(kFftSize), win_(kFftSize), acc_(kFftSize, 0.0), buf_(kFftSize) {
        double s = 0;
        for (size_t i = 0; i < kFftSize; ++i) {
            win_[i] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(kFftSize)));
            s += win_[i];
        }
        norm_ = 1.0 / (s * s);
    }

    // 입력: 풀스케일 ±1 로 정규화된 복소 샘플(I,Q 인터리브 float) n 개
    void feed(const float* iq, size_t n) {
        size_t pos = 0;
        while (pos < n) {
            const size_t take = std::min(n - pos, kFftSize - fill_);
            for (size_t i = 0; i < take; ++i)
                pending_[fill_ + i] = std::complex<float>(iq[2 * (pos + i)], iq[2 * (pos + i) + 1]);
            fill_ += take;
            pos += take;
            if (fill_ == kFftSize) {
                transform_block();
                // 50% 겹침: 뒷 절반을 앞으로
                std::copy(pending_.begin() + kFftSize / 2, pending_.end(), pending_.begin());
                fill_ = kFftSize / 2;
            }
        }
    }
    size_t blocks() const { return blocks_; }

    // fftshift 된 평균 전력 (dBFS 가 아닌 선형), 길이 kFftSize. index k ↔ 오프셋 (k - N/2) * fs / N
    std::vector<double> power() const {
        std::vector<double> p(kFftSize, 0.0);
        if (!blocks_) return p;
        for (size_t k = 0; k < kFftSize; ++k) {
            const size_t src = (k + kFftSize / 2) % kFftSize;
            p[k] = acc_[src] / static_cast<double>(blocks_);
        }
        return p;
    }

private:
    void transform_block() {
        for (size_t i = 0; i < kFftSize; ++i) buf_[i] = pending_[i] * win_[i];
        fft_.forward(buf_.data());
        for (size_t i = 0; i < kFftSize; ++i) acc_[i] += static_cast<double>(std::norm(buf_[i])) * norm_;
        ++blocks_;
    }

    Fft fft_;
    std::vector<float> win_;
    std::vector<double> acc_;
    std::vector<std::complex<float>> buf_;
    std::vector<std::complex<float>> pending_ = std::vector<std::complex<float>>(kFftSize);
    size_t fill_ = 0;
    size_t blocks_ = 0;
    double norm_ = 1.0;
};

// ---------------- 합치기 ----------------
struct Capture {
    double center_hz = 0;
    double rate_hz = 0;
    std::vector<double> power;  // Welch::power()
    double clip_fraction = 0;   // |I| 또는 |Q| 가 풀스케일 근처인 샘플 비율
};

struct Combined {
    double f_start_hz = 0, step_hz = 0;
    std::vector<double> dbfs;
};

inline double db10(double p) { return 10.0 * std::log10(std::max(p, 1e-20)); }

// 각 출력 주파수에서 DC 제외 구간 밖이면서 (usable 범위 안의) 중심에 가장 가까운 캡처를 골라 보간한다.
inline Combined combine(const std::vector<Capture>& caps, double f_start_hz, double f_stop_hz) {
    Combined out;
    out.f_start_hz = f_start_hz;
    // 출력 격자: 첫 캡처의 bin 폭
    const double step = caps.empty() ? 1.0 : caps[0].rate_hz / static_cast<double>(kFftSize);
    out.step_hz = step;
    const size_t n = static_cast<size_t>(std::floor((f_stop_hz - f_start_hz) / step)) + 1;
    out.dbfs.assign(n, -200.0);
    for (size_t i = 0; i < n; ++i) {
        const double f = f_start_hz + static_cast<double>(i) * step;
        const Capture* best = nullptr;
        double best_off = 1e18;
        for (const auto& c : caps) {
            const double off = f - c.center_hz;
            if (std::fabs(off) < kDcExcludeHz) continue;
            if (std::fabs(off) > c.rate_hz * kUsableFraction) continue;
            if (std::fabs(off) < best_off) { best_off = std::fabs(off); best = &c; }
        }
        if (!best) continue;
        const double pos = (f - best->center_hz) / best->rate_hz * static_cast<double>(kFftSize) +
                           static_cast<double>(kFftSize) / 2.0;
        const size_t k0 = static_cast<size_t>(std::floor(pos));
        const double fr = pos - static_cast<double>(k0);
        const size_t k1 = std::min(k0 + 1, kFftSize - 1);
        const double p = best->power[k0] * (1.0 - fr) + best->power[k1] * fr;
        out.dbfs[i] = db10(p);
    }
    return out;
}

// 캡처 중심 주파수를 자동으로 정한다 (범위 전체가 사용 가능 폭 안에 들어오고, 모든 중심의 DC 구간은 다른 중심이 덮는다).
inline std::vector<double> plan_centers(double f_lo_hz, double f_hi_hz, double rate_hz) {
    const double usable = rate_hz * kUsableFraction;      // 중심에서 ±usable
    const double span = f_hi_hz - f_lo_hz;
    int k = static_cast<int>(std::ceil(span / (0.9 * usable)));
    if (k < 2) k = 2;                                      // DC 구간을 다른 캡처가 덮으려면 최소 2개
    std::vector<double> c;
    for (int i = 0; i < k; ++i) c.push_back(f_lo_hz + (i + 0.5) * span / k);
    return c;
}

// ---------------- 피크 검출 ----------------
struct Peak {
    double freq_hz = 0;
    double above_db = 0;  // 잡음 바닥 대비 피크 높이
    double dbfs = 0;
    double bw_hz = 0;     // -10 dB 폭
};

struct Analysis {
    double floor_dbfs = 0;
    std::vector<Peak> peaks;
};

inline double median_of(std::vector<double> v) {
    if (v.empty()) return -100.0;
    const size_t m = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + static_cast<long>(m), v.end());
    return v[m];
}

// threshold_db: 바닥 위 이 값 이상이어야 신호. 같은 값을 prominence(주변 골짜기 대비) 기준으로도 쓴다.
inline Analysis find_peaks(const Combined& sp, double threshold_db, size_t max_peaks = 24) {
    Analysis an;
    const auto& s = sp.dbfs;
    const long n = static_cast<long>(s.size());
    std::vector<double> valid;
    for (double v : s) if (v > -190.0) valid.push_back(v);
    an.floor_dbfs = median_of(valid);
    const double thr = an.floor_dbfs + threshold_db;
    double gmin = 1e9;
    for (double v : valid) gmin = std::min(gmin, v);

    const long W = 4;  // ±4 bin (±10 kHz) 안에서 최대여야 피크
    for (long i = 0; i < n; ++i) {
        if (s[static_cast<size_t>(i)] < thr) continue;
        bool is_max = true;
        for (long j = std::max(0L, i - W); j <= std::min(n - 1, i + W) && is_max; ++j) {
            if (j == i) continue;
            const double a = s[static_cast<size_t>(j)], b = s[static_cast<size_t>(i)];
            if (j < i ? (a >= b) : (a > b)) is_max = false;
        }
        if (!is_max) continue;
        // 인접 격자의 유효성 (-200 = 덮이지 않은 곳)
        // prominence
        const double pk = s[static_cast<size_t>(i)];
        double col_l = 0, col_r = 0;
        bool hl = false, hr = false;
        {
            double mn = pk;
            for (long j = i - 1; j >= 0; --j) {
                const double v = s[static_cast<size_t>(j)];
                if (v > pk) { hl = true; break; }
                if (v > -190.0) mn = std::min(mn, v);
            }
            col_l = mn;
            mn = pk;
            for (long j = i + 1; j < n; ++j) {
                const double v = s[static_cast<size_t>(j)];
                if (v > pk) { hr = true; break; }
                if (v > -190.0) mn = std::min(mn, v);
            }
            col_r = mn;
        }
        double base;
        if (hl && hr) base = std::max(col_l, col_r);
        else if (hl) base = col_l;
        else if (hr) base = col_r;
        else base = gmin;
        if (pk - base < threshold_db) continue;

        // 중심 주파수: 피크 주변에서 피크 -10 dB 이상인 연속 구간의 전력 가중 평균 (최대 ±8 bin)
        long lo = i, hi = i;
        while (lo > 0 && i - lo < 8 && s[static_cast<size_t>(lo - 1)] >= pk - 10.0) --lo;
        while (hi < n - 1 && hi - i < 8 && s[static_cast<size_t>(hi + 1)] >= pk - 10.0) ++hi;
        double sw = 0, sf = 0;
        for (long j = lo; j <= hi; ++j) {
            const double w = std::pow(10.0, (s[static_cast<size_t>(j)] - pk) / 10.0);
            sw += w;
            sf += w * (sp.f_start_hz + static_cast<double>(j) * sp.step_hz);
        }
        Peak p;
        p.freq_hz = sf / sw;
        p.above_db = pk - an.floor_dbfs;
        p.dbfs = pk;
        p.bw_hz = static_cast<double>(hi - lo + 1) * sp.step_hz;
        an.peaks.push_back(p);
    }
    std::sort(an.peaks.begin(), an.peaks.end(),
              [](const Peak& a, const Peak& b) { return a.above_db > b.above_db; });
    if (an.peaks.size() > max_peaks) an.peaks.resize(max_peaks);
    std::sort(an.peaks.begin(), an.peaks.end(),
              [](const Peak& a, const Peak& b) { return a.freq_hz < b.freq_hz; });
    return an;
}

// ---------------- JSON ----------------
inline std::string fixed(double v, int prec) {
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", prec, v);
    return b;
}

struct ScanMeta {
    std::string time_iso;
    double epoch = 0;
    std::string gain_desc;
    double rx_freq_mhz = 0;
    double max_clip = 0;
    std::vector<double> centers_mhz;
    double rate_hz = 0;
    double seconds_per_capture = 0;
    std::vector<std::string> warnings;
};

inline std::string json_str(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"') o += "\\\"";
        else if (c == '\\') o += "\\\\";
        else if (c < 0x20) o += ' ';
        else o += static_cast<char>(c);
    }
    return o + "\"";
}

inline std::string to_json(const Combined& sp, const Analysis& an, const ScanMeta& m) {
    std::ostringstream o;
    o << "{\"ok\":true,\"time\":" << json_str(m.time_iso) << ",\"epoch\":" << fixed(m.epoch, 0)
      << ",\"f_start_mhz\":" << fixed(sp.f_start_hz / 1e6, 6)
      << ",\"step_khz\":" << fixed(sp.step_hz / 1e3, 4)
      << ",\"floor_dbfs\":" << fixed(an.floor_dbfs, 1)
      << ",\"gain\":" << json_str(m.gain_desc)
      << ",\"rx_freq_mhz\":" << fixed(m.rx_freq_mhz, 6)
      << ",\"clip_pct\":" << fixed(m.max_clip * 100.0, 3)
      << ",\"rate\":" << fixed(m.rate_hz, 0)
      << ",\"capture_s\":" << fixed(m.seconds_per_capture, 2)
      << ",\"centers_mhz\":[";
    for (size_t i = 0; i < m.centers_mhz.size(); ++i) o << (i ? "," : "") << fixed(m.centers_mhz[i], 3);
    o << "],\"warnings\":[";
    for (size_t i = 0; i < m.warnings.size(); ++i) o << (i ? "," : "") << json_str(m.warnings[i]);
    o << "],\"peaks\":[";
    for (size_t i = 0; i < an.peaks.size(); ++i) {
        const auto& p = an.peaks[i];
        o << (i ? "," : "") << "{\"freq_mhz\":" << fixed(p.freq_hz / 1e6, 4)
          << ",\"above_db\":" << fixed(p.above_db, 1) << ",\"dbfs\":" << fixed(p.dbfs, 1)
          << ",\"bw_khz\":" << fixed(p.bw_hz / 1e3, 1) << "}";
    }
    o << "],\"db\":[";
    for (size_t i = 0; i < sp.dbfs.size(); ++i) o << (i ? "," : "") << fixed(sp.dbfs[i], 1);
    o << "]}";
    return o.str();
}

}  // namespace rs41spec
