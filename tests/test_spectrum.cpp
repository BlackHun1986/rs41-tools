// spectrum.hpp 단위 시험: FFT/Welch 보정, 합치기(DC 구간 대체), 피크 검출, 설정 파일 freq 치환.
#include "rs41_control.hpp"
#include "spectrum.hpp"

#include <cstdio>
#include <random>

using namespace rs41spec;

static int g_fail = 0;
static void check(const char* name, bool ok) {
    std::printf("  [%s] %s\n", ok ? "OK" : "FAIL", name);
    if (!ok) ++g_fail;
}

// 합성 캡처: 중심/샘플율, (절대 MHz, 진폭(풀스케일 비), CW) 목록, 잡음 σ, DC
static Capture synth(double center_mhz, double rate, const std::vector<std::pair<double, double>>& tones,
                     double sigma, double dc, size_t nsamp = 600000) {
    std::mt19937 rng(7);
    std::normal_distribution<double> nd(0, 1);
    Welch w;
    std::vector<float> iq(2 * 4096);
    size_t done = 0;
    while (done < nsamp) {
        for (size_t i = 0; i < 4096; ++i) {
            double re = dc, im = dc;
            const double t = static_cast<double>(done + i) / rate;
            for (auto& tn : tones) {
                const double ph = 2 * kPi * (tn.first - center_mhz) * 1e6 * t;
                re += tn.second * std::cos(ph);
                im += tn.second * std::sin(ph);
            }
            iq[2 * i] = static_cast<float>(re + sigma * nd(rng));
            iq[2 * i + 1] = static_cast<float>(im + sigma * nd(rng));
        }
        w.feed(iq.data(), 4096);
        done += 4096;
    }
    Capture c;
    c.center_hz = center_mhz * 1e6;
    c.rate_hz = rate;
    c.power = w.power();
    return c;
}

int main() {
    std::printf("== spectrum 단위 시험 ==\n");
    // 1) 보정: 풀스케일 톤의 bin 중심 근처 피크가 0 dBFS (Hann 의 scalloping 최대 -1.42 dB 허용)
    {
        const double rate = 10e6;
        // bin 중심에 정확히 놓인 톤: offset = 100 * rate/N
        const double off_hz = 100.0 * rate / kFftSize;
        Capture c = synth(403.0, rate, {{403.0 + off_hz / 1e6, 1.0}}, 0.0, 0.0, 100000);
        double mx = -1e9;
        for (double p : c.power) mx = std::max(mx, db10(p));
        check("풀스케일 톤 = 0 dBFS (±0.1)", std::fabs(mx) < 0.1);
    }
    // 2) 계획: 10 MSPS → 2개 중심, 모두 범위 안; 2.5 MSPS → 더 많음
    {
        auto c10 = plan_centers(400e6, 406e6, 10e6);
        auto c25 = plan_centers(400e6, 406e6, 2.5e6);
        check("10 MSPS 중심 2개", c10.size() == 2);
        check("2.5 MSPS 중심 >= 6개", c25.size() >= 6);
    }
    // 3) 합치기 + 피크 검출: 400.7 / 403.0 / 405.3 CW, 각 캡처 DC 스퍼(큼)
    {
        const double rate = 10e6;
        auto centers = plan_centers(400e6, 406e6, rate);
        std::vector<std::pair<double, double>> tones = {{400.7, 0.02}, {403.0, 0.05}, {405.3, 0.2}, {404.05, 0.004}};
        std::vector<Capture> caps;
        for (double cf : centers) caps.push_back(synth(cf / 1e6, rate, tones, 0.002, 0.01));
        const Combined sp = combine(caps, 400e6, 406e6);
        const Analysis an = find_peaks(sp, 8.0);
        check("피크 4개 (DC 스퍼 제외)", an.peaks.size() == 4);
        const double want[4] = {400.7, 403.0, 404.05, 405.3};
        for (size_t i = 0; i < an.peaks.size() && i < 4; ++i) {
            char nm[64];
            std::snprintf(nm, sizeof nm, "피크 %.2f MHz 오차 < 3 kHz (%.4f)", want[i], an.peaks[i].freq_hz / 1e6);
            check(nm, std::fabs(an.peaks[i].freq_hz / 1e6 - want[i]) < 0.003);
        }
        // 가장 강한 405.3 은 20log10(0.2) = -14 dBFS
        double p405 = -999;
        for (auto& p : an.peaks) if (std::fabs(p.freq_hz / 1e6 - 405.3) < 0.01) p405 = p.dbfs;
        check("405.3 MHz 레벨 약 -14 dBFS (±2)", std::fabs(p405 + 13.98) < 2.0);
        bool dc_peak = false;
        for (auto& p : an.peaks)
            for (double cf : centers) if (std::fabs(p.freq_hz - cf) < 50e3) dc_peak = true;
        check("캡처 중심(DC 스퍼) 에 피크 없음", !dc_peak);
        check("잡음 바닥이 잡음 수준 (< -60 dBFS 대역)", an.floor_dbfs < -60.0 && an.floor_dbfs > -140.0);
    }
    // 4) 강한 신호 skirt 속 약한 신호 분리 + 잡음만 있으면 피크 0
    {
        const double rate = 10e6;
        auto centers = plan_centers(400e6, 406e6, rate);
        std::vector<Capture> caps;
        for (double cf : centers) caps.push_back(synth(cf / 1e6, rate, {}, 0.002, 0.0));
        const Analysis an = find_peaks(combine(caps, 400e6, 406e6), 8.0);
        check("잡음만: 피크 0개", an.peaks.empty());
    }
    // 5) 설정 파일 freq 치환
    {
        const std::string in = "# 주석\nfreq=403.5\n# scan=403.0,403.5\nscan=403.0,404.0\nsdr=airspy\nppm=0\n";
        const std::string out = rs41ctl::replace_freq_in_conf(in, 405.3);
        check("freq= 치환", out.find("freq=405.300\n") != std::string::npos && out.find("freq=403.5") == std::string::npos);
        check("활성 scan= 는 주석 처리", out.find("\n# scan=403.0,404.0") != std::string::npos);
        check("다른 줄 유지", out.find("sdr=airspy\nppm=0\n") != std::string::npos && out.find("# 주석\n") == 0);
        const std::string out2 = rs41ctl::replace_freq_in_conf("sdr=airspy\n", 404.0);
        check("freq 없으면 추가", out2 == "freq=404.000\nsdr=airspy\n");
    }
    std::printf(g_fail ? "실패 %d\n" : "모두 통과\n", g_fail);
    return g_fail ? 1 : 0;
}
