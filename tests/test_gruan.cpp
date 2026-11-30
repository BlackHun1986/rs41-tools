// GRUAN-style 보정 시험: 합성 프로파일(US76, 상승 5 m/s, 0..35 km), 낮/밤, RH 시간지연, EDT 열 호환.
#include "gruan_corr.hpp"
#include "rs41_flight.hpp"
#include <cstdio>
#include <ctime>
#include <iostream>

static int fail = 0;
#define EXPECT(c, msg) do { if (!(c)) { std::cerr << "FAIL " << msg << "\n"; ++fail; } } while (0)

static std::string iso(double t) {
    std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
    gmtime_r(&tt, &tm);
    char b[40];
    std::strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%S.000Z", &tm);
    return b;
}

// US76 temperature (C) for the synthetic profile
static double us76_t(double h) {
    if (h < 11000) return 15.0 - 6.5e-3 * h;
    if (h < 20000) return -56.5;
    if (h < 32000) return -56.5 + 1e-3 * (h - 20000);
    return -44.5 + 2.8e-3 * (h - 32000);
}

static std::vector<rs41::Telemetry> profile(double t0, double lat, double lon, bool with_pressure) {
    std::vector<rs41::Telemetry> v;
    for (int i = 0; i <= 7000; ++i) {
        rs41::Telemetry r;
        r.serial = "T1";
        r.frame = i;
        r.timestamp = iso(t0 + i);
        r.alt = 30.0 + 5.0 * i;
        r.lat = lat; r.lon = lon; r.gps_valid = true; r.sats = 9;
        r.vel_v = 5.0;
        r.temp = us76_t(r.alt);
        r.humidity = 50.0;
        if (with_pressure) r.pressure = rs41gruan::us76_pressure(r.alt);
        v.push_back(r);
    }
    return v;
}

static const rs41::Telemetry& at(const std::vector<rs41::Telemetry>& v, double h) {
    size_t best = 0;
    for (size_t i = 0; i < v.size(); ++i) if (std::fabs(v[i].alt - h) < std::fabs(v[best].alt - h)) best = i;
    return v[best];
}

int main() {
    // 기본값은 꺼짐: 아무것도 계산하지 않는다
    {
        EXPECT(!rs41gruan::global_config().enabled, "default gruan_correction=0");
        auto off = profile(1782010800.0, 31.9, 126.4, false);
        rs41gruan::apply(off);
        EXPECT(std::isnan(off[100].t_corr) && std::isnan(off[100].dt_rad) && std::isnan(off[100].rh_corr) && std::isnan(off[100].sun_el), "off -> no values");
    }
    rs41gruan::global_config().enabled = true;
    // 2020-06-11 11:00 UTC, Lindenberg (52.21N, 14.12E): the paper's Fig. 18 case (sun ~59 deg at 12 UTC)
    const double lind = 1591873200.0;
    // 2026-06-21 03:00 UTC = 12:00 KST, Korea west coast (31.9N, 126.4E); night = 15:00 UTC (00 KST)
    const double kday = 1782010800.0, knight = kday + 12 * 3600.0;

    auto L = profile(lind, 52.21, 14.12, false);
    auto D = profile(kday, 31.9, 126.4, false);
    auto N = profile(knight, 31.9, 126.4, false);
    auto Dp = profile(kday, 31.9, 126.4, true);
    const auto raw_before = D[3000].temp;
    rs41gruan::apply(L); rs41gruan::apply(D); rs41gruan::apply(N); rs41gruan::apply(Dp);

    std::printf("%-6s | %-22s | %-22s | %-14s\n", "alt km", "Lindenberg Jun 11-12UTC", "Korea 12 KST (day)", "Korea 00 KST");
    std::printf("%-6s | %6s %6s %7s | %6s %6s %7s | %6s %7s\n", "", "p hPa", "sun", "dT K", "p hPa", "sun", "dT K", "sun", "dT K");
    for (double km : {0.03, 1.0, 2.0, 5.0, 8.0, 11.0, 15.0, 20.0, 25.0, 30.0, 35.0}) {
        const auto& a = at(L, km * 1000), &b = at(D, km * 1000), &c = at(N, km * 1000);
        std::printf("%6.1f | %6.1f %5.1f° %7.3f | %6.1f %5.1f° %7.3f | %5.1f° %7.3f\n", km,
                    rs41gruan::us76_pressure(a.alt), a.sun_el, a.dt_rad, rs41gruan::us76_pressure(b.alt), b.sun_el,
                    b.dt_rad, c.sun_el, c.dt_rad);
    }
    // magnitude vs paper: ~0.1 K near ground, >0.2 K near tropopause, ~0.75-0.8 K at 35 km (daytime)
    EXPECT(at(L, 30).dt_rad > 0.05 && at(L, 30).dt_rad < 0.2, "lindenberg surface ~0.1 K");
    EXPECT(at(L, 11000).dt_rad > 0.15 && at(L, 11000).dt_rad < 0.35, "lindenberg tropopause ~0.2 K");
    EXPECT(at(L, 35000).dt_rad > 0.55 && at(L, 35000).dt_rad < 1.0, "lindenberg 35 km ~0.8 K");
    EXPECT(at(D, 35000).dt_rad > 0.55 && at(D, 35000).dt_rad < 1.1, "korea day 35 km");
    for (const auto& r : N) EXPECT(r.dt_rad == 0.0 && r.t_corr == r.temp, "night correction must be 0");
    EXPECT(D[3000].temp == raw_before, "raw temperature unchanged");
    EXPECT(std::fabs(D[3000].t_corr - (D[3000].temp - D[3000].dt_rad)) < 1e-9, "t_corr = temp - dt_rad");
    // hydrostatic pressure vs sonde pressure: same correction within 3 %
    for (double km : {5.0, 20.0, 35.0}) {
        const double a = at(D, km * 1000).dt_rad, b = at(Dp, km * 1000).dt_rad;
        EXPECT(std::fabs(a - b) < 0.03 * b + 1e-3, "hydrostatic p close to sonde p");
    }
    // day RH: radiation part raises RH slightly (T_corr < T_raw) -> rh_corr >= humidity at constant RH
    EXPECT(at(D, 20000).rh_corr > 50.0 && at(D, 20000).rh_corr < 53.0, "rh radiation part small and positive");
    EXPECT(std::fabs(at(N, 5000).rh_corr - 50.0) < 0.05, "night constant RH stays");

    // RH time-lag: true RH steps 80 -> 20 at T = -50 C; sensor is first order with tau(T)
    {
        const double tc = -50.0, tau = rs41gruan::tau_rh(tc);
        std::vector<rs41::Telemetry> v;
        double s = 80.0;
        for (int i = 0; i < 240; ++i) {
            const double truth = i < 60 ? 80.0 : 20.0;
            s += (truth - s) * (1.0 - std::exp(-1.0 / tau));
            rs41::Telemetry r;
            r.serial = "T2"; r.timestamp = iso(kday + i); r.temp = tc; r.humidity = s;
            r.alt = 10000; r.lat = 31.9; r.lon = 126.4; r.gps_valid = true; r.vel_v = 5;
            v.push_back(r);
        }
        rs41gruan::Config c; c.enabled = true;
        // night time for this check so only the time-lag part acts
        for (auto& r : v) { auto t = *rs41::parse_iso_unix(r.timestamp) + 12 * 3600.0; r.timestamp = iso(t); }
        rs41gruan::apply(v, c);
        std::printf("\nRH time-lag step test (T=-50 C, tau=%.1f s, truth 80->20 at t=60 s)\n", tau);
        std::printf("  t s  | raw RH | corrected\n");
        for (int t : {60, 70, 80, 90, 100, 120, 150, 200}) std::printf("  %4d | %6.1f | %6.1f\n", t, v[t].humidity, v[t].rh_corr);
        EXPECT(std::fabs(v[100].rh_corr - 20.0) < std::fabs(v[100].humidity - 20.0), "time-lag correction moves toward truth");
        EXPECT(std::fabs(v[200].rh_corr - 20.0) < 1.0, "time-lag settles");
        // noise gain at constant RH 40 % with +-0.5 % uniform noise (deterministic LCG)
        std::vector<rs41::Telemetry> w;
        unsigned seed = 12345;
        for (int i = 0; i < 600; ++i) {
            seed = seed * 1103515245u + 12345u;
            rs41::Telemetry r = v[0];
            r.timestamp = iso(knight + i); r.humidity = 40.0 + ((seed >> 16) % 1000) / 1000.0 - 0.5;
            w.push_back(r);
        }
        rs41gruan::apply(w, c);
        double sr = 0, sc = 0;
        for (int i = 100; i < 600; ++i) { sr += std::pow(w[i].humidity - 40, 2); sc += std::pow(w[i].rh_corr - 40, 2); }
        sr = std::sqrt(sr / 500); sc = std::sqrt(sc / 500);
        std::printf("  noise: raw rms %.2f %%RH -> corrected rms %.2f %%RH (gain %.2f)\n", sr, sc, sc / sr);
        EXPECT(sc / sr < 1.5, "noise gain bounded");
        EXPECT(std::fabs(rs41gruan::tau_rh(20) - 0.3) < 1e-6 && std::fabs(rs41gruan::tau_rh(-40) - 10.0) < 1e-6, "tau datasheet points");
    }

    // EDT: default columns unchanged, GRUAN columns appended at the end
    {
        rs41flight::Config fc;
        const auto fl = rs41flight::detect_flights(D, fc);
        EXPECT(!fl.empty(), "flight detected");
        if (!fl.empty()) {
            const auto txt = rs41flight::edt_text(D, fl[0], fc);
            const auto hpos = txt.find("Elapsed time\t");
            const auto line = txt.substr(hpos, txt.find('\n', hpos) - hpos);
            EXPECT(line.rfind("Elapsed time\tTimeUTC\tP\tTemp\tRH\tDewp", 0) == 0, "original columns first");
            EXPECT(line.size() > 40 && line.substr(line.size() - 40).find("Temp GRUAN\tdT rad\tRH GRUAN\tSunElev") != std::string::npos,
                   "gruan columns appended at end: " + line);
            rs41gruan::global_config().enabled = false;
            const auto off = rs41flight::edt_text(D, fl[0], fc);
            EXPECT(off.find("GRUAN") == std::string::npos, "gruan_correction=0 removes columns");
            rs41gruan::global_config().enabled = true;
        }
    }
    std::cout << (fail ? "FAILED" : "OK") << " test_gruan\n";
    return fail ? 1 : 0;
}
