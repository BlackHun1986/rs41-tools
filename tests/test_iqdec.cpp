// iq_decimator.hpp 단위 시험 (합성 IQ, 하드웨어 불필요)
#include "iq_decimator.hpp"

#include <cmath>
#include <cstdio>
#include <random>

using namespace rs41iq;

static int g_fail = 0;
#define CHECK(cond, msg)                                         \
    do {                                                         \
        if (cond) std::printf("  [OK] %s\n", msg);               \
        else { std::printf("  [FAIL] %s\n", msg); ++g_fail; }    \
    } while (0)

static std::vector<float> tone(double fs, double f, size_t n, double phase0 = 0.0) {
    std::vector<float> v(2 * n);
    for (size_t i = 0; i < n; ++i) {
        const double ph = phase0 + 2.0 * kPi * f * static_cast<double>(i) / fs;
        v[2 * i] = static_cast<float>(std::cos(ph));
        v[2 * i + 1] = static_cast<float>(std::sin(ph));
    }
    return v;
}

// 정착 구간(앞부분 skip 샘플 제외)의 평균 진폭과 주파수(위상 증분)를 측정
static void measure(const std::vector<float>& y, size_t skip, double out_rate, double& amp, double& freq) {
    const size_t n = y.size() / 2;
    double sum = 0;
    double dphi = 0;
    size_t cnt = 0;
    for (size_t i = skip; i < n; ++i) {
        sum += std::hypot(y[2 * i], y[2 * i + 1]);
        if (i > skip) {
            const std::complex<double> a(y[2 * i], y[2 * i + 1]), b(y[2 * (i - 1)], y[2 * (i - 1) + 1]);
            dphi += std::arg(a * std::conj(b));
            ++cnt;
        }
        (void)out_rate;
    }
    amp = sum / static_cast<double>(n - skip);
    freq = (cnt ? dphi / static_cast<double>(cnt) : 0.0) * out_rate / (2.0 * kPi);
}

static std::vector<float> run(Decimator& d, const std::vector<float>& x) {
    std::vector<float> y;
    d.process(x.data(), x.size() / 2, y);
    return y;
}

int main() {
    std::printf("== 계획(데시메이션 인수) ==\n");
    {
        const Plan p = make_plan(2500000.0);
        CHECK(p.total == 52 && p.stage1 == 13 && p.stage2 == 4, "2.5 MSPS → 52 = 13x4");
        CHECK(p.out_rate_int() == 48077, "2.5 MSPS 출력율 48077");
        const Plan q = make_plan(10000000.0);
        CHECK(q.total == 208 && q.stage1 == 52 && q.stage2 == 4, "10 MSPS → 208 = 52x4");
        CHECK(q.out_rate_int() == 48077, "10 MSPS 출력율 48077");
        const Plan r = make_plan(48000.0);
        CHECK(r.total == 1 && r.out_rate_int() == 48000, "48 kHz 입력은 통과");
    }

    std::printf("== 필터 설계 ==\n");
    {
        const auto h = design_lowpass(192307.7, 10000, 38000, 80);
        double sum = 0, asym = 0;
        for (float t : h) sum += t;
        for (size_t i = 0; i < h.size(); ++i) asym += std::fabs(h[i] - h[h.size() - 1 - i]);
        CHECK(std::fabs(sum - 1.0) < 1e-5, "직류 이득 1");
        CHECK(asym < 1e-7 && h.size() % 2 == 1, "대칭 + 홀수 길이");
    }

    for (double fs : {2500000.0, 10000000.0}) {
        const char* tag = fs < 5e6 ? "2.5 MSPS" : "10 MSPS";
        std::printf("== %s ==\n", tag);
        const size_t n = static_cast<size_t>(fs * 0.5);
        {
            Decimator d(fs, 0.0);
            const auto y = run(d, tone(fs, 3000.0, n));
            double amp, freq;
            measure(y, 200, d.plan().out_rate, amp, freq);
            char m[96];
            std::snprintf(m, sizeof m, "%s: +3 kHz 신호 진폭 %.4f (≈1), 주파수 %.2f Hz", tag, amp, freq);
            CHECK(std::fabs(amp - 1.0) < 0.01 && std::fabs(freq - 3000.0) < 1.0, m);
        }
        {
            Decimator d(fs, 0.0);
            const auto y = run(d, tone(fs, -9000.0, n));
            double amp, freq;
            measure(y, 200, d.plan().out_rate, amp, freq);
            CHECK(std::fabs(amp - 1.0) < 0.02 && std::fabs(freq + 9000.0) < 1.0, "-9 kHz 신호 통과 (통과대역 가장자리)");
        }
        {
            // 중심에서 150 kHz 벗어난 신호 + 이동 → 0 Hz
            Decimator d(fs, 150000.0);
            const auto y = run(d, tone(fs, 150000.0 + 1234.0, n));
            double amp, freq;
            measure(y, 200, d.plan().out_rate, amp, freq);
            char m[96];
            std::snprintf(m, sizeof m, "%s: 주파수 이동 후 1234 Hz (측정 %.2f Hz, 진폭 %.3f)", tag, freq, amp);
            CHECK(std::fabs(amp - 1.0) < 0.01 && std::fabs(freq - 1234.0) < 1.0, m);
        }
        // 대역 밖 신호 억제: 별칭(alias) 위치와 임의 위치
        const double ro = fs / make_plan(fs).total;
        const double stage1_out = fs / make_plan(fs).stage1;
        const double bad[] = {stage1_out + 3000.0, ro + 3000.0, 2 * ro - 2000.0, 100000.0, 300000.0, fs * 0.4};
        for (double f : bad) {
            Decimator d(fs, 0.0);
            const auto y = run(d, tone(fs, f, n));
            double amp, freq;
            measure(y, 200, d.plan().out_rate, amp, freq);
            char m[112];
            std::snprintf(m, sizeof m, "%s: %.0f Hz 대역 밖 신호 억제 %.1f dB (< -70 dB)", tag, f, 20 * std::log10(amp + 1e-12));
            CHECK(amp < 3.2e-4, m);
        }
        // 청크 경계 독립성
        {
            std::mt19937 rng(7);
            std::vector<float> x = tone(fs, 4321.0, static_cast<size_t>(fs * 0.05));
            // 잡음 추가
            std::normal_distribution<float> nd(0.f, 0.3f);
            for (auto& v : x) v += nd(rng);
            Decimator a(fs, 12345.0), b(fs, 12345.0);
            const auto ya = run(a, x);
            std::vector<float> yb;
            size_t pos = 0;
            const size_t total = x.size() / 2;
            while (pos < total) {
                size_t c = 1 + rng() % 9000;
                if (pos + c > total) c = total - pos;
                b.process(x.data() + 2 * pos, c, yb);
                pos += c;
            }
            double maxd = 0;
            for (size_t i = 0; i < ya.size() && i < yb.size(); ++i) maxd = std::max(maxd, (double)std::fabs(ya[i] - yb[i]));
            CHECK(ya.size() == yb.size() && maxd < 1e-6, "임의 청크 크기와 한 번에 처리한 결과가 동일");
        }
    }

    std::printf("%s (%d 실패)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
