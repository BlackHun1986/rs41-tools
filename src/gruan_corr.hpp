// GRUAN-style approximation of RS41 corrections (NOT the official GRUAN RS41-GDP.1 product).
//
// 1) Temperature solar-radiation correction, after von Rohden et al. (2022, AMT 15, 383-405):
//      dT_rad = dT_dir + dT_dif (Eq. 16),  T_rc = T_raw - dT_rad (Eq. 17)
//      dT_x   = I_x / I_exp * dT_x,exp(p, v)  (Eq. 14/15), linear in irradiance
//    Paper's Eq. 5 is a polynomial in p^-1/2 and v^-1/2 whose coefficients c_ij are NOT published, and
//    the official product takes I_dir / I_dif from the Streamer radiative-transfer model (cloudy + clear
//    average). Here instead:
//      S(p, v)  = k * (p / 1000 hPa)^-a * (v / 5 m/s)^-1/2   (paper: dT ~ x^-b, b = 0.30 ... 0.65)
//      I_dir    = I0 * 0.7^((m * p/1013.25)^0.678)          (Meinel clear-sky beam, pressure-scaled airmass)
//      I_dif    = 0.4 * I0 sin(a) (1 - tau) + albedo * GHI_sfc (sky diffuse above + reflected from below)
//      dT_rad   = S * (I_dir + f_dif * I_dif) / 1361
//    k, a, f_dif were tuned so a Lindenberg noon June profile reproduces the paper's Fig. 18/19 magnitude
//    (~0.1 K at the ground, ~0.2 K at the tropopause, ~0.75-0.8 K at 35 km).
//    Solar elevation from UTC time + GPS position, with the paper's horizon correction (Eq. 6-9):
//    a_cor = 0.0321 sqrt(h), theta' = 85 + (theta - 85) * 5 / (5 + a_cor) for theta > 85 deg. Sun below the
//    (corrected) horizon -> 0 correction.
//    Pressure: sonde pressure if valid, else hydrostatic integration of GPS altitude with virtual
//    temperature from T/RH (anchored on US standard atmosphere 1976 at the first point or after a gap).
//    Ventilation: sqrt(vz^2 + v_pend^2), vz = GPS ascent rate (smoothed over ~10 s); v_pend is a config
//    value (default 0; GDP derives it from the trajectory, method not published in a reproducible form).
//
// 2) RH time-lag correction. TN-13 documents the variables (rh_corr_tl, tau_rh) but not the formula or
//    coefficients. Here: tau(T) through the Vaisala RS41-SG datasheet points (0.3 s at +20 C, 10 s at -40 C,
//    63.2 %, 6 m/s, 1000 hPa), exponential in T; correction by first-order sensor
//    inversion, Miloshevich et al. 2004 form) U = (U(t) - U(t-D) X) / (1 - X), X = exp(-D/tau),
//    D = clamp(tau, 2, 30) s, on 3 s means (limits noise gain to ~1.6). Causal, so it works live too.
// 3) RH radiation part (GDP rh_corr_trc): RH * es(T_raw) / es(T_rc), keeping vapour pressure constant.
#pragma once
#include "rs41_common.hpp"

#include <cmath>
#include <deque>
#include <map>
#include <string>
#include <vector>

namespace rs41gruan {

struct Config {
    bool enabled = false;        // gruan_correction=1|0 (기본 꺼짐: 계산·출력 안 함)
    double pendulum_ms = 0.0;    // gruan_pendulum_ms
    double albedo = 0.3;         // gruan_albedo (effective surface + cloud reflectance)
    double v_min_ms = 1.5;       // ventilation floor (pre-launch / float)
    bool rh_timelag = true;      // gruan_rh_timelag=1|0
    bool display = false;        // gruan_display=1|0 : 뷰어에 보정선/상태/버튼 표시 (기본 숨김, 계산·저장은 계속)
};

inline Config& global_config() {
    static Config c;
    return c;
}

inline bool apply_config_key(Config& c, const std::string& k, const std::string& v) {
    auto num = [&](double& dst) { try { dst = std::stod(v); } catch (...) {} };
    auto flag = [&](bool& dst) {
        const auto s = rs41::to_lower(rs41::trim(v));
        dst = !(s == "0" || s == "off" || s == "false" || s == "no");
    };
    if (k == "gruan_correction" || k == "gruan-correction") { flag(c.enabled); return true; }
    if (k == "gruan_pendulum_ms" || k == "gruan-pendulum-ms") { num(c.pendulum_ms); return true; }
    if (k == "gruan_albedo" || k == "gruan-albedo") { num(c.albedo); return true; }
    if (k == "gruan_display" || k == "gruan-display") { flag(c.display); return true; }
    if (k == "gruan_rh_timelag" || k == "gruan-rh-timelag") { flag(c.rh_timelag); return true; }
    return false;
}

constexpr double kDeg = M_PI / 180.0;
constexpr double kK = 0.105;     // K at 1000 hPa, 5 m/s, 1361 W/m2
constexpr double kA = 0.36;      // pressure exponent
constexpr double kFdif = 1.3;    // diffuse/direct sensitivity ratio (paper: "diff" curves lie above)

// Solar elevation (deg, geometric) and TOA irradiance (W/m2) for unix time t (s) at lat/lon (deg).
inline double solar_elevation(double t, double lat, double lon, double* toa = nullptr) {
    const double n = t / 86400.0 + 2440587.5 - 2451545.0;
    const double L = std::fmod(280.460 + 0.9856474 * n, 360.0);
    const double g = std::fmod(357.528 + 0.9856003 * n, 360.0) * kDeg;
    const double lam = (L + 1.915 * std::sin(g) + 0.020 * std::sin(2 * g)) * kDeg;
    const double eps = (23.439 - 0.0000004 * n) * kDeg;
    const double dec = std::asin(std::sin(eps) * std::sin(lam));
    const double ra = std::atan2(std::cos(eps) * std::sin(lam), std::cos(lam));
    const double gmst_h = std::fmod(18.697374558 + 24.06570982441908 * n, 24.0);
    const double ha = gmst_h * 15.0 * kDeg + lon * kDeg - ra;
    const double se = std::sin(lat * kDeg) * std::sin(dec) + std::cos(lat * kDeg) * std::cos(dec) * std::cos(ha);
    if (toa) {
        const double R = 1.00014 - 0.01671 * std::cos(g) - 0.00014 * std::cos(2 * g);
        *toa = 1361.0 / (R * R);
    }
    return std::asin(std::max(-1.0, std::min(1.0, se))) / kDeg;
}

// Paper Eq. 6-9: effective elevation seen from altitude h (m). <= 0 means the sun is not visible.
inline double effective_elevation(double el, double h) {
    const double acor = 0.0321 * std::sqrt(std::max(0.0, h));
    const double th = 90.0 - el;
    if (th <= 85.0) return el;
    const double thp = 85.0 + (th - 85.0) * 5.0 / (5.0 + acor);
    return 90.0 - thp;
}

// US standard atmosphere 1976 pressure (hPa) at geometric-ish altitude h (m), up to ~71 km.
inline double us76_pressure(double h) {
    struct L { double hb, Tb, lr; };
    static const L lay[] = {{0, 288.15, -0.0065}, {11000, 216.65, 0}, {20000, 216.65, 0.001},
                            {32000, 228.65, 0.0028}, {47000, 270.65, 0}, {51000, 270.65, -0.0028},
                            {71000, 214.65, -0.002}};
    const double g = 9.80665, R = 287.053;
    double p = 1013.25;
    const int n = sizeof lay / sizeof lay[0];
    for (int i = 0; i < n; ++i) {
        const double top = (i + 1 < n) ? lay[i + 1].hb : 1e9;
        const double z = std::min(h, top), dz = z - lay[i].hb;
        double pn;
        if (lay[i].lr == 0) pn = p * std::exp(-g * dz / (R * lay[i].Tb));
        else pn = p * std::pow((lay[i].Tb + lay[i].lr * dz) / lay[i].Tb, -g / (lay[i].lr * R));
        if (h <= top) return pn;
        p = pn;
    }
    return p;
}

inline double es_water_hpa(double tc) { return 6.112 * std::exp(17.62 * tc / (243.12 + tc)); }

// RS41 humidity sensor time constant (s) vs air temperature (C): datasheet 0.3 s @ +20, 10 s @ -40.
inline double tau_rh(double tc) {
    const double t = 0.3 * std::exp(std::log(10.0 / 0.3) * (20.0 - tc) / 60.0);
    return std::max(0.05, std::min(t, 120.0));
}

struct RadResult {
    double el = NAN;       // geometric solar elevation (deg)
    double dt_dir = 0.0, dt_dif = 0.0;
    double dT() const { return dt_dir + dt_dif; }
};

// Radiation error (K) at pressure p (hPa), ventilation v (m/s), altitude h (m), elevation el (deg).
inline RadResult radiation_error(double el, double toa, double p, double v, double h, const Config& c) {
    RadResult r;
    r.el = el;
    const double ae = effective_elevation(el, h);
    if (!(ae > 0.0) || !(p > 0.0)) return r;
    const double s = std::sin(ae * kDeg);
    const double m = 1.0 / (s + 0.50572 * std::pow(ae + 6.07995, -1.6364));
    const double tau = std::pow(0.7, std::pow(m * p / 1013.25, 0.678));
    const double tau_sfc = std::pow(0.7, std::pow(m, 0.678));
    const double dni = toa * tau;
    const double ghi_sfc = toa * s * (tau_sfc + 0.4 * (1.0 - tau_sfc));
    const double dif = 0.4 * toa * s * (1.0 - tau) + c.albedo * ghi_sfc;
    const double S = kK * std::pow(p / 1000.0, -kA) * std::pow(std::max(v, c.v_min_ms) / 5.0, -0.5);
    r.dt_dir = S * dni / 1361.0;
    r.dt_dif = S * kFdif * dif / 1361.0;
    return r;
}

// Sequential processor: feed rows in time order (same sonde). Fills t_corr, dt_rad, rh_corr, sun_el.
class Processor {
public:
    explicit Processor(const Config& c = global_config()) : c_(&c) {}

    void reset() { have_prev_ = false; vz_.clear(); rh_.clear(); serial_.clear(); }

    void process(rs41::Telemetry& r) {
        r.t_corr = r.dt_rad = r.rh_corr = r.sun_el = NAN;
        if (!c_->enabled) return;
        const Config& cfg = *c_;
        const auto to = rs41::parse_iso_unix(r.timestamp);
        if (!to) return;
        const double t = *to;
        if (!r.serial.empty() && r.serial != serial_) { reset(); serial_ = r.serial; }
        if (have_prev_ && (t - prev_t_ > 60.0 || t < prev_t_)) reset_state();
        const bool T_ok = rs41::valid_temp(r.temp);
        const bool gps = r.gps_valid && rs41::valid_alt(r.alt) && rs41::valid_lat(r.lat) && rs41::valid_lon(r.lon);

        // pressure
        double p = NAN;
        if (rs41::valid_pressure(r.pressure)) p = r.pressure;
        else if (gps) {
            if (have_prev_ && std::isfinite(prev_p_) && std::isfinite(prev_alt_)) {
                const double tv_now = T_ok ? virt_k(r.temp, r.humidity) : NAN;
                const double tv = std::isfinite(tv_now) && std::isfinite(prev_tv_) ? 0.5 * (tv_now + prev_tv_)
                                  : std::isfinite(tv_now) ? tv_now : prev_tv_;
                p = std::isfinite(tv) ? prev_p_ * std::exp(-9.80665 * (r.alt - prev_alt_) / (287.053 * tv))
                                      : us76_pressure(r.alt);
            } else {
                p = us76_pressure(r.alt);
            }
        }
        // ventilation: smoothed ascent rate (trailing 10 s)
        double vz = rs41::valid_vel(r.vel_v) ? r.vel_v : NAN;
        if (!std::isfinite(vz) && gps && have_prev_ && std::isfinite(prev_alt_) && t > prev_t_)
            vz = (r.alt - prev_alt_) / (t - prev_t_);
        if (std::isfinite(vz)) vz_.push_back({t, vz});
        while (!vz_.empty() && t - vz_.front().t > 10.0) vz_.pop_front();
        double vzm = NAN;
        if (!vz_.empty()) { double s = 0; for (auto& e : vz_) s += e.v; vzm = s / vz_.size(); }
        const double vent = std::isfinite(vzm) ? std::hypot(vzm, c_->pendulum_ms) : c_->v_min_ms;

        double toa = 1361.0;
        if (gps) r.sun_el = solar_elevation(t, r.lat, r.lon, &toa);
        if (T_ok && gps && std::isfinite(p)) {
            const auto rad = radiation_error(r.sun_el, toa, p, vent, r.alt, cfg);
            r.dt_rad = rad.dT();
            r.t_corr = r.temp - r.dt_rad;
        }

        // RH: time-lag (trailing linear fit) then radiation part
        if (rs41::valid_humidity(r.humidity)) {
            rh_.push_back({t, r.humidity});
            double u = r.humidity;
            if (c_->rh_timelag && T_ok) {
                // First-order sensor inversion over a step D (Miloshevich et al. 2004 form):
                //   U_true ~= (U(t) - U(t-D) * X) / (1 - X),  X = exp(-D / tau),  D = clamp(tau, 2, 30) s
                // U(t) and U(t-D) are 3 s means (light smoothing; noise gain 1/(1-X) <= ~1.6 at D = tau).
                const double tau = tau_rh(r.temp);
                const double D = std::max(2.0, std::min(30.0, tau));
                while (rh_.size() > 2 && t - rh_.front().t > D + 3.0) rh_.pop_front();
                double s0 = 0, n0 = 0, s1 = 0, n1 = 0;
                for (auto& e : rh_) {
                    const double age = t - e.t;
                    if (age <= 2.0) { s0 += e.v; n0 += 1; }
                    if (age >= D && age <= D + 2.0) { s1 += e.v; n1 += 1; }
                }
                if (n0 > 0 && n1 > 0) {
                    const double X = std::exp(-D / tau);
                    u = (s0 / n0 - (s1 / n1) * X) / (1.0 - X);
                }
            } else {
                while (rh_.size() > 1) rh_.pop_front();
            }
            if (T_ok && std::isfinite(r.t_corr)) u *= es_water_hpa(r.temp) / es_water_hpa(r.t_corr);
            r.rh_corr = std::max(0.0, std::min(100.0, u));
        }

        have_prev_ = true;
        prev_t_ = t;
        if (gps) { prev_alt_ = r.alt; prev_p_ = p; prev_tv_ = T_ok ? virt_k(r.temp, r.humidity) : NAN; }
    }

private:
    struct Sample { double t, v; };
    static double virt_k(double tc, double rh) {
        const double tk = tc + 273.15;
        if (!rs41::valid_humidity(rh)) return tk;
        const double e = rh / 100.0 * es_water_hpa(tc);
        const double q = 0.622 * e / 1000.0;  // rough (p ~ 1000); effect is < 0.5 % anyway
        return tk * (1.0 + 0.61 * q);
    }
    void reset_state() { have_prev_ = false; vz_.clear(); rh_.clear(); prev_alt_ = prev_p_ = prev_tv_ = NAN; }

    const Config* c_;
    std::string serial_;
    bool have_prev_ = false;
    double prev_t_ = 0, prev_alt_ = NAN, prev_p_ = NAN, prev_tv_ = NAN;
    std::deque<Sample> vz_, rh_;
};

// Batch over a row vector (rows of other serials are handled by the serial switch reset).
inline void apply(std::vector<rs41::Telemetry>& rows, const Config& c = global_config()) {
    std::map<std::string, Processor> per;  // CSV 는 시각순이라 여러 존데가 섞일 수 있다
    for (auto& r : rows) per.emplace(r.serial, Processor(c)).first->second.process(r);
}

}  // namespace rs41gruan
