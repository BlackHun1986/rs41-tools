// 비행 자동 감지 + EDT(Vaisala MW41 EDT 텍스트 내보내기 형식을 본뜬) 파일 쓰기.
//
// 감지 규칙 (GPS 가 유효한 프레임만 센다):
//   시작: GPS 고도가 N 프레임 연속으로 올라가면, 그 연속 구간의 첫 프레임(올라가기 직전 프레임)부터 비행.
//   끝:   비행 중 GPS 고도가 N 프레임 연속으로 내려가면 그 시점(N 번째 하강 프레임)에서 끝.
//         flight_end=peak 이면 하강이 시작된 최고점 프레임에서 끝.
//   N = rs41_receiver.conf 의 flight_detect_frames (기본 10).
//   연속 GPS 프레임 사이가 gap_s(기본 60초)보다 벌어지면 센 횟수를 처음부터 다시 센다.
//   데이터가 끝날 때까지 하강 N 회가 없으면 "진행 중" 비행으로 내보낸다 (파일은 계속 갱신).
//   비행 중 GPS 가 lost_s(기본 600초) 넘게 끊기면 끊기기 직전 프레임에서 "신호 끊김" 으로 닫는다.
//   위성 수가 0 인 프레임은 GPS 없음으로 본다 (실내에서 RS41 이 얼어붙은 옛 위치를 계속 보내는 경우).
//   발사 지점보다 min_ascent_m(기본 100 m) 이상 올라가지 않은 "비행" 은 버린다 (실내 GPS 고도 흔들림).
//   max_climb_ms(기본 40 m/s)보다 빠른 상승은 세지 않는다 (실내 GPS 가 혼자 초속 80 m 로 "올라가는" 경우).
//
// EDT 열은 아래 kEdtColumns 표에 한 줄씩 있다. 순서/선택은 edt_columns=키,키,... 로 바꾼다.
#pragma once
#include "rs41_common.hpp"
#include "gruan_corr.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace rs41flight {

struct Config {
    int n_frames = 10;          // flight_detect_frames
    bool end_at_peak = false;   // flight_end=detect|peak
    double gap_s = 60.0;        // 이보다 긴 GPS 빈틈은 연속으로 보지 않음
    double lost_s = 600.0;      // 비행 중 이보다 긴 GPS 빈틈이면 비행을 닫음 (flight_lost_s)
    double min_ascent_m = 100;  // 발사 지점 대비 이만큼 오르지 않으면 비행으로 치지 않음 (flight_min_ascent_m)
    double max_alt_m = 50000;   // 이보다 높은 GPS 고도는 오류로 보고 GPS 없음 취급 (flight_max_alt_m; 존데는 ~35 km 에서 터짐)
    double max_climb_ms = 40;   // 이보다 빠른 "상승" 은 GPS 오류로 보고 세지 않음 (flight_max_climb_ms; 풍선은 5–8 m/s)
    std::vector<std::string> columns;  // 비면 기본 열
    std::string missing = "-";  // 값이 없을 때
    std::string sep = "\t";     // 열 구분자 (edt_separator=tab|space|comma|semicolon)
};

struct Flight {
    std::string serial;
    size_t start = 0;        // rows 인덱스 (포함)
    size_t end = 0;          // rows 인덱스 (포함)
    size_t peak = 0;         // 최고 고도 프레임
    bool complete = false;   // 하강 감지로 끝났는지
    bool lost = false;       // GPS 가 오래 끊겨 닫았는지
};

inline bool gps_ok(const rs41::Telemetry& r, double max_alt_m = 50000) {
    return r.gps_valid && r.sats != 0 && std::isfinite(r.alt) && std::isfinite(r.lat) && std::isfinite(r.lon) &&
           (max_alt_m <= 0 || r.alt <= max_alt_m);
}

inline double t_of(const rs41::Telemetry& r) {
    const auto t = rs41::parse_iso_unix(r.timestamp);
    return t ? *t : NAN;
}

// rows 는 시각순 (CSV 로더가 정렬). 존데(serial)마다 따로 센다.
inline std::vector<Flight> detect_flights(const std::vector<rs41::Telemetry>& rows, const Config& cfg) {
    std::vector<Flight> out;
    const int N = cfg.n_frames < 1 ? 1 : cfg.n_frames;
    std::map<std::string, std::vector<size_t>> by_serial;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (!gps_ok(rows[i], cfg.max_alt_m) || !std::isfinite(t_of(rows[i]))) continue;
        by_serial[rows[i].serial].push_back(i);
    }
    for (const auto& kv : by_serial) {
        const auto& v = kv.second;
        bool in_flight = false;
        int rises = 0, falls = 0;
        size_t run_start = 0, fall_start = 0;
        Flight cur;
        cur.serial = kv.first;
        auto finish = [&](Flight f) {
            if (rows[f.peak].alt - rows[f.start].alt >= cfg.min_ascent_m) out.push_back(f);
        };
        for (size_t k = 1; k < v.size(); ++k) {
            const auto& a = rows[v[k - 1]];
            const auto& b = rows[v[k]];
            const double dt = t_of(b) - t_of(a);
            if (in_flight && dt > cfg.lost_s) {  // 신호 끊김: 끊기기 직전에서 닫는다
                cur.end = v[k - 1];
                cur.complete = false;
                cur.lost = true;
                finish(cur);
                in_flight = false;
                cur = Flight{};
                cur.serial = kv.first;
                rises = falls = 0;
                continue;
            }
            if (!(dt > 0) || dt > cfg.gap_s) {  // 빈틈/역순: 다시 센다
                rises = falls = 0;
                continue;
            }
            const bool rise = b.alt > a.alt && (cfg.max_climb_ms <= 0 || (b.alt - a.alt) / dt <= cfg.max_climb_ms);
            if (!in_flight) {
                if (rise) {
                    if (rises == 0) run_start = v[k - 1];
                    if (++rises >= N) {
                        in_flight = true;
                        cur.start = run_start;
                        cur.peak = v[k];
                        falls = 0;
                    }
                } else {
                    rises = 0;
                }
            } else {
                if (b.alt > rows[cur.peak].alt) cur.peak = v[k];
                if (b.alt < a.alt) {
                    if (falls == 0) fall_start = v[k - 1];
                    if (++falls >= N) {
                        cur.end = cfg.end_at_peak ? fall_start : v[k];
                        cur.complete = true;
                        finish(cur);
                        in_flight = false;
                        cur = Flight{};
                        cur.serial = kv.first;
                        rises = falls = 0;
                    }
                } else {
                    falls = 0;
                }
            }
        }
        if (in_flight) {
            cur.end = v.back();
            cur.complete = false;
            finish(cur);
        }
    }
    return out;
}

// ---------------- 계산 값 ----------------
inline double dewpoint_c(double t, double rh) {
    if (!std::isfinite(t) || !std::isfinite(rh) || rh <= 0) return NAN;
    // Magnus (물 위, Sonntag 1990 계수)
    const double a = 17.62, b = 243.12;
    const double g = std::log(rh / 100.0) + a * t / (b + t);
    return b * g / (a - g);
}

// GPS 해발 고도(m) → 지오퍼텐셜 고도(gpm). 위도별 중력·지구 반지름 (WMO/Mahoney 근사).
inline double geopotential_m(double z, double lat_deg) {
    if (!std::isfinite(z)) return NAN;
    const double phi = (std::isfinite(lat_deg) ? lat_deg : 45.0) * M_PI / 180.0;
    const double s2 = std::sin(phi) * std::sin(phi);
    const double g = 9.780325 * (1 + 0.00193185 * s2) / std::sqrt(1 - 0.00669435 * s2);
    const double R = 6378137.0 / (1.006803 - 0.006706 * s2);
    return g / 9.80665 * R * z / (R + z);
}

// 존데 진행 방향(heading, 북=0 시계방향)과 수평 속도 → 바람. 바람은 존데가 "가는" 방향의 반대에서 분다.
inline double wind_dir(const rs41::Telemetry& r) {
    if (!std::isfinite(r.heading) || !std::isfinite(r.vel_h)) return NAN;
    double d = std::fmod(r.heading + 180.0, 360.0);
    if (d < 0) d += 360.0;
    return d;
}
inline double wind_u(const rs41::Telemetry& r) {  // 동쪽 성분 (동쪽으로 가면 +)
    if (!std::isfinite(r.heading) || !std::isfinite(r.vel_h)) return NAN;
    return r.vel_h * std::sin(r.heading * M_PI / 180.0);
}
inline double wind_v(const rs41::Telemetry& r) {  // 북쪽 성분
    if (!std::isfinite(r.heading) || !std::isfinite(r.vel_h)) return NAN;
    return r.vel_h * std::cos(r.heading * M_PI / 180.0);
}

struct RowCtx {
    const rs41::Telemetry& r;
    double t0;  // 발사 시각 (unix)
};

struct Column {
    const char* key;     // edt_columns 에 쓰는 이름
    const char* header;  // MW41 EDT 열 이름
    const char* unit;
    std::function<std::string(const RowCtx&, const std::string& missing)> get;
};

inline std::string num(double v, int prec, const std::string& missing) {
    if (!std::isfinite(v)) return missing;
    char b[48];
    std::snprintf(b, sizeof b, "%.*f", prec, v);
    return b;
}

// 열 표: 여기 한 줄을 고치거나 더하면 된다 (MW41 EDT 샘플을 받으면 이름/단위/순서를 맞춘다).
inline const std::vector<Column>& edt_columns() {
    static const std::vector<Column> cols = {
        {"elapsed", "Elapsed time", "s", [](const RowCtx& c, const std::string& m) { return num(t_of(c.r) - c.t0, 0, m); }},
        {"time", "TimeUTC", "hh:mm:ss", [](const RowCtx& c, const std::string& m) {
             return c.r.timestamp.size() >= 19 ? c.r.timestamp.substr(11, 8) : m; }},
        {"p", "P", "hPa", [](const RowCtx& c, const std::string& m) {
             return rs41::valid_pressure(c.r.pressure) ? num(c.r.pressure, 2, m) : m; }},
        {"t", "Temp", "degC", [](const RowCtx& c, const std::string& m) {
             return rs41::valid_temp(c.r.temp) ? num(c.r.temp, 2, m) : m; }},
        {"rh", "RH", "%", [](const RowCtx& c, const std::string& m) {
             return rs41::valid_humidity(c.r.humidity) ? num(c.r.humidity, 1, m) : m; }},
        {"dewp", "Dewp", "degC", [](const RowCtx& c, const std::string& m) {
             if (!rs41::valid_temp(c.r.temp) || !rs41::valid_humidity(c.r.humidity)) return m;
             return num(dewpoint_c(c.r.temp, c.r.humidity), 2, m); }},
        {"wspd", "Speed", "m/s", [](const RowCtx& c, const std::string& m) { return num(c.r.vel_h, 2, m); }},
        {"wdir", "Dir", "deg", [](const RowCtx& c, const std::string& m) { return num(wind_dir(c.r), 0, m); }},
        {"ecomp", "Ecomp", "m/s", [](const RowCtx& c, const std::string& m) { return num(wind_u(c.r), 2, m); }},
        {"ncomp", "Ncomp", "m/s", [](const RowCtx& c, const std::string& m) { return num(wind_v(c.r), 2, m); }},
        {"height", "HeightMSL", "m", [](const RowCtx& c, const std::string& m) {
             return c.r.gps_valid ? num(c.r.alt, 1, m) : m; }},
        {"geopot", "GeoPot", "gpm", [](const RowCtx& c, const std::string& m) {
             return c.r.gps_valid ? num(geopotential_m(c.r.alt, c.r.lat), 1, m) : m; }},
        {"lat", "Lat", "deg", [](const RowCtx& c, const std::string& m) { return c.r.gps_valid ? num(c.r.lat, 5, m) : m; }},
        {"lon", "Lon", "deg", [](const RowCtx& c, const std::string& m) { return c.r.gps_valid ? num(c.r.lon, 5, m) : m; }},
        {"ascrate", "AscRate", "m/s", [](const RowCtx& c, const std::string& m) { return num(c.r.vel_v, 2, m); }},
        {"sats", "Sats", "", [](const RowCtx& c, const std::string& m) {
             return c.r.sats > 0 ? std::to_string(c.r.sats) : m; }},
        {"frame", "Frame", "", [](const RowCtx& c, const std::string& m) {
             return c.r.frame >= 0 ? std::to_string(c.r.frame) : m; }},
        {"batt", "Battery", "V", [](const RowCtx& c, const std::string& m) {
             return rs41::valid_batt(c.r.batt_v) ? num(c.r.batt_v, 1, m) : m; }},
        {"gas", "EG1 Gas", "ppb", [](const RowCtx& c, const std::string& m) {
             return c.r.eg[0].has ? num(c.r.eg[0].gas_ppb, 1, m) : m; }},
        // GRUAN-style 보정 (gruan_corr.hpp). gruan_correction=1 이면 맨 끝에 자동으로 붙는다.
        {"t_gruan", "Temp GRUAN", "degC", [](const RowCtx& c, const std::string& m) { return num(c.r.t_corr, 2, m); }},
        {"dt_rad", "dT rad", "K", [](const RowCtx& c, const std::string& m) { return num(c.r.dt_rad, 3, m); }},
        {"rh_gruan", "RH GRUAN", "%", [](const RowCtx& c, const std::string& m) { return num(c.r.rh_corr, 1, m); }},
        {"sun_el", "SunElev", "deg", [](const RowCtx& c, const std::string& m) { return num(c.r.sun_el, 1, m); }},
    };
    return cols;
}

inline std::vector<std::string> gruan_columns() { return {"t_gruan", "dt_rad", "rh_gruan", "sun_el"}; }

inline std::vector<std::string> default_columns() {
    return {"elapsed", "time", "p", "t", "rh", "dewp", "wspd", "wdir", "ecomp", "ncomp",
            "height", "geopot", "lat", "lon", "ascrate"};
}

inline std::string fmt_utc(double t) {
    if (!std::isfinite(t)) return "";
    std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &tt);
#else
    gmtime_r(&tt, &tm);
#endif
    char b[32];
    std::strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", &tm);
    return b;
}

// 파일 이름: <serial>_<발사 UTC YYYYMMDD_HHMMSS>.edt
inline std::string edt_filename(const std::vector<rs41::Telemetry>& rows, const Flight& f) {
    std::string s = rows[f.start].serial.empty() ? "unknown" : rows[f.start].serial;
    for (auto& ch : s) if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '-') ch = '_';
    std::string st = fmt_utc(t_of(rows[f.start]));
    std::string d;
    for (char ch : st) {
        if (std::isdigit(static_cast<unsigned char>(ch))) d += ch;
        else if (ch == ' ') d += '_';
    }
    return s + "_" + d + ".edt";
}

inline std::string edt_text(const std::vector<rs41::Telemetry>& rows, const Flight& f, const Config& cfg) {
    const auto& all = edt_columns();
    std::vector<const Column*> cols;
    auto keys = cfg.columns.empty() ? default_columns() : cfg.columns;
    const bool gruan = rs41gruan::global_config().enabled;
    if (gruan) {
        for (const auto& g : gruan_columns())
            if (std::find(keys.begin(), keys.end(), g) == keys.end()) keys.push_back(g);
    }
    for (const auto& k : keys) {
        for (const auto& c : all) if (k == c.key) { cols.push_back(&c); break; }
    }
    const auto& L = rows[f.start];
    const auto& P = rows[f.peak];
    const auto& E = rows[f.end];
    const double t0 = t_of(L);
    size_t n = 0;
    for (size_t i = f.start; i <= f.end && i < rows.size(); ++i) if (rows[i].serial == f.serial) ++n;
    std::ostringstream o;
    // 머리말: "이름<구분자>값" 줄. 빈 줄 뒤에 열 이름 줄, 단위 줄, 데이터.
    const std::string& S = cfg.sep;
    o << "Sounding program" << S << "rs41-tools (MW41 EDT style)\n";
    o << "Sonde serial number" << S << L.serial << "\n";
    o << "Sonde type" << S << (L.type.empty() ? "RS41" : L.type) << "\n";
    if (rs41::valid_freq_mhz(L.freq_mhz)) o << "Frequency" << S << num(L.freq_mhz, 3, "") << " MHz\n";
    o << "Launch time (UTC)" << S << fmt_utc(t0) << "\n";
    o << "Launch position" << S << num(L.lat, 5, "") << S << num(L.lon, 5, "") << S << num(L.alt, 1, "") << " m\n";
    o << "Max height" << S << num(P.alt, 1, "") << " m at " << fmt_utc(t_of(P)) << "\n";
    o << "End time (UTC)" << S << fmt_utc(t_of(E)) << "\n";
    o << "Status" << S
      << (f.complete ? "complete (descent detected)" : f.lost ? "ended (GPS lost)" : "in progress") << "\n";
    o << "Detection" << S << "rise/fall " << cfg.n_frames << " consecutive GPS frames, end="
      << (cfg.end_at_peak ? "peak" : "detect") << "\n";
    o << "Records" << S << n << "\n";
    if (gruan)
        o << "Correction" << S << "Temp/RH GRUAN = GRUAN-style approximation (von Rohden 2022 radiation, "
          << "clear-sky irradiance model, RH time-lag); raw Temp/RH unchanged; not official RS41-GDP\n";
    o << "\n";
    for (size_t i = 0; i < cols.size(); ++i) o << (i ? S : "") << cols[i]->header;
    o << "\n";
    for (size_t i = 0; i < cols.size(); ++i) o << (i ? S : "") << cols[i]->unit;
    o << "\n";
    for (size_t i = f.start; i <= f.end && i < rows.size(); ++i) {
        const auto& r = rows[i];
        if (r.serial != f.serial) continue;
        RowCtx c{r, t0};
        for (size_t k = 0; k < cols.size(); ++k) o << (k ? S : "") << cols[k]->get(c, cfg.missing);
        o << "\n";
    }
    return o.str();
}

inline bool apply_config_key(Config& c, const std::string& k, const std::string& v) {
    if (k == "flight_detect_frames" || k == "flight-detect-frames") {
        try { c.n_frames = std::max(1, std::stoi(v)); } catch (...) {}
        return true;
    }
    if (k == "flight_end" || k == "flight-end") { c.end_at_peak = (rs41::to_lower(v) == "peak"); return true; }
    if (k == "flight_gap_s" || k == "flight-gap-s") {
        try { c.gap_s = std::stod(v); } catch (...) {}
        return true;
    }
    if (k == "edt_columns" || k == "edt-columns") {
        c.columns.clear();
        std::string cur;
        for (char ch : v + ",") {
            if (ch == ',' || ch == ' ') { if (!cur.empty()) c.columns.push_back(rs41::to_lower(cur)); cur.clear(); }
            else cur += ch;
        }
        return true;
    }
    if (k == "edt_missing" || k == "edt-missing") { c.missing = v; return true; }
    if (k == "flight_max_alt_m" || k == "flight-max-alt-m") {
        try { c.max_alt_m = std::stod(v); } catch (...) {}
        return true;
    }
    if (k == "flight_max_climb_ms" || k == "flight-max-climb-ms") {
        try { c.max_climb_ms = std::stod(v); } catch (...) {}
        return true;
    }
    if (k == "flight_lost_s" || k == "flight-lost-s") {
        try { c.lost_s = std::stod(v); } catch (...) {}
        return true;
    }
    if (k == "flight_min_ascent_m" || k == "flight-min-ascent-m") {
        try { c.min_ascent_m = std::stod(v); } catch (...) {}
        return true;
    }
    if (k == "edt_separator" || k == "edt-separator") {
        const auto s = rs41::to_lower(v);
        c.sep = s == "space" ? " " : s == "comma" ? "," : s == "semicolon" ? ";" : "\t";
        return true;
    }
    return false;
}

}  // namespace rs41flight
