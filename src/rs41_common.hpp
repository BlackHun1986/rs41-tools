#pragma once

#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

// RS41 공통 유틸리티: 텔레메트리 구조, auto_rx CSV, 평탄 JSON 파서, 거리 계산.
// 식별자는 영어, 주석/메시지는 한국어.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <cctype>
#include <cstdint>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace rs41 {

// projecthorus/radiosonde_auto_rx auto_rx/autorx/logger.py LOG_HEADER (현재 master)
// timestamp,serial,frame,lat,lon,alt,vel_v,vel_h,heading,temp,humidity,pressure,type,freq_mhz,snr,f_error_hz,sats,batt_v,burst_timer,aux_data
// 구형 로그는 pressure 열이 없고 19열이다. aux_data 는 rs41mod JSON 의 "aux" 필드(헥스, 여러 블록은 # 구분).
inline constexpr const char* CSV_HEADER =
    "timestamp,serial,frame,lat,lon,alt,vel_v,vel_h,heading,temp,humidity,pressure,"
    "type,freq_mhz,snr,f_error_hz,sats,batt_v,burst_timer,aux_data";

// auto_rx 호환 20열 뒤에 붙이는 선택 열. 분석기는 헤더가 있으면 읽고, 없어도 aux_data 에서 ID 를 추출한다.
inline constexpr const char* CSV_EXTRA_XDATA_IDS = "xdata_ids";
// auto_rx 20열 + xdata_ids 뒤에 붙는 EG(0x4C) 변환 열
inline constexpr const char* CSV_EXTRA_EG =
    "eg_count,eg_battery_v,eg_internal_temp_c,eg_voltage_v,eg_sensor_temp_c,eg_gas_ppb";
// 체인으로 붙인 EG 모듈 1/2/3 각각의 변환 열 (레거시 eg_* 는 1번, 없으면 첫 모듈)
inline constexpr int kEgModuleCount = 3;
inline constexpr const char* CSV_EXTRA_EG_MODULES =
    "eg1_count,eg1_battery_v,eg1_internal_temp_c,eg1_voltage_v,eg1_sensor_temp_c,eg1_gas_ppb,"
    "eg2_count,eg2_battery_v,eg2_internal_temp_c,eg2_voltage_v,eg2_sensor_temp_c,eg2_gas_ppb,"
    "eg3_count,eg3_battery_v,eg3_internal_temp_c,eg3_voltage_v,eg3_sensor_temp_c,eg3_gas_ppb";

// 한 프레임의 EG(0x4C) 모듈 하나. index 는 뷰어 탭 번호(1..3).
struct EgModule {
    bool has = false;
    int index = -1;
    int daisy_index = -1;  // 프레임 2번째 바이트 (4C01 의 01)
    int count = -1;
    double battery_v = NAN;
    double internal_temp_c = NAN;
    double voltage_v = NAN;  // 가스 센서 전압 (raw_adc)
    double gas_ppb = NAN;    // (-voltage_v - 0.825) * 30000
    double sensor_temp_c = NAN;
    std::string reserved;
    std::string hex;
};

// 가스 농도(ppb). V 는 raw_adc 에서 온 가스 센서 전압(voltage_v).
// PPB = (-V - 0.825) * 30000. 음수도 자르지 않는다.
inline constexpr double kEgGasVOffset = 0.825;
inline constexpr double kEgGasPpbScale = 30000.0;
inline double eg_gas_ppb(double voltage_v) {
    if (!std::isfinite(voltage_v)) return NAN;
    return (-voltage_v - kEgGasVOffset) * kEgGasPpbScale;
}
inline void fill_eg_gas_ppb(EgModule& m) {
    if (std::isfinite(m.voltage_v)) m.gas_ppb = eg_gas_ppb(m.voltage_v);
}

struct Telemetry {
    std::string timestamp;
    std::string serial;
    int frame = -1;
    double lat = NAN;
    double lon = NAN;
    double alt = NAN;
    double vel_v = NAN;
    double vel_h = NAN;
    double heading = NAN;
    double temp = NAN;
    double humidity = NAN;
    double pressure = NAN;
    std::string type;
    double freq_mhz = NAN;
    double snr = NAN;
    int f_error_hz = 0;
    int sats = -1;
    // GPS 위치를 받았는지. false 면 lat/lon/alt 는 비어 있고 sats 는 0 (실내 등에서 GPS 미수신).
    bool gps_valid = false;
    double batt_v = NAN;
    std::string burst_timer;  // HH:MM:SS 또는 빈 문자열
    int bt_seconds = -1;
    std::string aux_data;     // auto_rx 호환 원시 헥스(# 구분)
    std::string xdata_ids;    // 예: 0x01,0x4C
    // EG Radiosonde (XDATA 0x4C). 없으면 has_eg=false.
    bool has_eg = false;
    int eg_index = -1;
    int eg_count = -1;
    double eg_battery_v = NAN;
    double eg_internal_temp_c = NAN;
    double eg_voltage_v = NAN;
    double eg_gas_ppb = NAN;
    double eg_sensor_temp_c = NAN;
    std::string eg_reserved;
    // 체인 모듈 3세트. fill_xdata_fields 가 aux_data 에서 채운다.
    std::array<EgModule, kEgModuleCount> eg{};
    // 웹 뷰어 표시용: 이 행의 EG 패킷 중 직전과 똑같은(헥스+카운트) 반복이 있어 뺐음 (StaleXdataFilter).
    bool xdata_stale = false;
    // GRUAN-style 보정 (gruan_corr.hpp). 원시 temp/humidity 는 그대로 두고 따로 채운다. 없으면 NAN.
    double t_corr = NAN;   // 복사 보정 온도 (°C)
    double dt_rad = NAN;   // 복사 오차 (K), t_corr = temp - dt_rad
    double rh_corr = NAN;  // 시간지연 + 복사 보정 습도 (%)
    double sun_el = NAN;   // 태양 고도각 (°)
};

inline std::string trim(std::string s) {
    auto not_space = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
    return s;
}

inline std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

inline std::string replace_chars(std::string s, char from, char to) {
    for (char& c : s) {
        if (c == from) c = to;
    }
    return s;
}

// auto_rx 센티널: 온도 -273, 습도 -1, 기압 -1, SNR -99, 위성 -1, 배터리 -1, 버스트 타이머 -1/65535
inline bool valid_temp(double t) { return std::isfinite(t) && t > -270.0 && t < 80.0; }
inline bool valid_humidity(double h) { return std::isfinite(h) && h >= 0.0 && h <= 105.0; }
inline bool valid_pressure(double p) { return std::isfinite(p) && p > 0.0 && p < 1100.0; }
inline bool valid_alt(double a) { return std::isfinite(a) && a > -500.0 && a < 80000.0; }
inline bool valid_lat(double v) { return std::isfinite(v) && v >= -90.0 && v <= 90.0; }
inline bool valid_lon(double v) { return std::isfinite(v) && v >= -180.0 && v <= 180.0; }
inline bool valid_snr(double v) { return std::isfinite(v) && v > -90.0; }
inline bool valid_batt(double v) { return std::isfinite(v) && v >= 0.0 && v < 30.0; }
inline bool valid_sats(int v) { return v >= 0 && v <= 32; }
inline bool valid_vel(double v) { return std::isfinite(v) && std::fabs(v) < 500.0; }
inline bool valid_heading(double v) { return std::isfinite(v) && v >= 0.0 && v <= 360.0; }
inline bool valid_freq_mhz(double v) { return std::isfinite(v) && v >= 400.0 && v <= 406.0; }

// rs41mod 는 GPS 시각/위치 CRC 만 맞으면 JSON 을 낸다. 픽스가 아직이면 lat/lon 이 0 이고
// 시각이 1980-01-06 (GPS 주 0) 이다. 그 값은 실제 위치가 아니므로 유효한 픽스로 보지 않는다.
inline bool placeholder_gps_time(const std::string& ts) {
    if (ts.size() < 10) return false;
    return ts.compare(0, 10, "1980-01-05") == 0 || ts.compare(0, 10, "1980-01-06") == 0;
}

inline std::string utc_now_iso() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto ms = duration_cast<milliseconds>(now.time_since_epoch()).count();
    const time_t sec = static_cast<time_t>(ms / 1000);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &sec);
#else
    gmtime_r(&sec, &tm);
#endif
    char buf[64];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", tm.tm_year + 1900, tm.tm_mon + 1,
                  tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, static_cast<int>(ms % 1000));
    return buf;
}

inline bool plausible_gps_fix(double lat, double lon, const std::string& timestamp = {}) {
    if (!valid_lat(lat) || !valid_lon(lon)) return false;
    if (std::fabs(lat) < 1e-4 && std::fabs(lon) < 1e-4) return false;
    if (placeholder_gps_time(timestamp)) return false;
    return true;
}

inline bool plausible_gps_fix(const Telemetry& t) {
    return plausible_gps_fix(t.lat, t.lon, t.timestamp);
}

// 유효한 픽스가 아니면 0,0 같은 자리 표시 좌표를 비운다.
inline void clear_implausible_gps(Telemetry& t) {
    if (!plausible_gps_fix(t)) {
        t.gps_valid = false;
        t.lat = NAN;
        t.lon = NAN;
        t.alt = NAN;
        t.vel_v = NAN;
        t.vel_h = NAN;
        t.heading = NAN;
    }
}

// eg[] 배열에서 레거시 단일 필드(has_eg, eg_*)를 다시 채운다. 1번 모듈 우선, 없으면 첫 유효 모듈.
inline void apply_legacy_eg_from_modules(Telemetry& t) {
    t.has_eg = false;
    t.eg_index = -1;
    t.eg_count = -1;
    t.eg_battery_v = NAN;
    t.eg_internal_temp_c = NAN;
    t.eg_voltage_v = NAN;
    t.eg_gas_ppb = NAN;
    t.eg_sensor_temp_c = NAN;
    t.eg_reserved.clear();
    const EgModule* m = nullptr;
    if (t.eg[0].has) m = &t.eg[0];
    else {
        for (const auto& x : t.eg) {
            if (x.has) {
                m = &x;
                break;
            }
        }
    }
    if (!m) return;
    t.has_eg = true;
    t.eg_index = m->index;
    t.eg_count = m->count;
    t.eg_battery_v = m->battery_v;
    t.eg_internal_temp_c = m->internal_temp_c;
    t.eg_voltage_v = m->voltage_v;
    t.eg_gas_ppb = m->gas_ppb;
    t.eg_sensor_temp_c = m->sensor_temp_c;
    t.eg_reserved = m->reserved;
}

// aux 없이 옛 CSV 의 eg_* 열만 있을 때 모듈 1 로 복원한다.
inline void legacy_eg_into_module1(Telemetry& t) {
    if (t.eg[0].has || !t.has_eg) return;
    t.eg[0].has = true;
    t.eg[0].index = 1;
    t.eg[0].daisy_index = (t.eg_index > 0) ? t.eg_index : 1;
    t.eg[0].count = t.eg_count;
    t.eg[0].battery_v = t.eg_battery_v;
    t.eg[0].internal_temp_c = t.eg_internal_temp_c;
    t.eg[0].voltage_v = t.eg_voltage_v;
    t.eg[0].gas_ppb = std::isfinite(t.eg_gas_ppb) ? t.eg_gas_ppb : eg_gas_ppb(t.eg_voltage_v);
    t.eg[0].sensor_temp_c = t.eg_sensor_temp_c;
    fill_eg_gas_ppb(t.eg[0]);
    t.eg[0].reserved = t.eg_reserved;
}

inline bool eg_module_has_values(const EgModule& m) {
    return m.has && (std::isfinite(m.battery_v) || std::isfinite(m.internal_temp_c) ||
                     std::isfinite(m.voltage_v) || std::isfinite(m.sensor_temp_c) || m.count >= 0);
}

// dst 에 없는 센서/형식 값을 src 에서 채운다 (JSON 에 PTU 가 빠지고 텍스트에는 있을 때, 또는
// 직전 프레임 값을 잠시 이어 쓸 때). 위치는 복사하지 않는다.
// with_xdata=false 면 XDATA(aux_data, EG 모듈)는 절대 복사하지 않는다: XDATA 는 그 프레임에 실제로
// 실려 온 것만 기록해야 한다 (이어 쓰면 EG 가 멈춰도 마지막 값이 몇 시간이고 평평하게 남는다).
inline void fill_missing_telemetry(Telemetry& dst, const Telemetry& src, bool with_xdata = true) {
    if (!valid_temp(dst.temp) && valid_temp(src.temp)) dst.temp = src.temp;
    if (!valid_humidity(dst.humidity) && valid_humidity(src.humidity)) dst.humidity = src.humidity;
    if (!valid_pressure(dst.pressure) && valid_pressure(src.pressure)) dst.pressure = src.pressure;
    if (!valid_batt(dst.batt_v) && valid_batt(src.batt_v)) dst.batt_v = src.batt_v;
    if (!valid_freq_mhz(dst.freq_mhz) && valid_freq_mhz(src.freq_mhz)) dst.freq_mhz = src.freq_mhz;
    if (dst.sats <= 0 && src.sats > 0) dst.sats = src.sats;
    if ((dst.type.empty() || dst.type == "RS41") && !src.type.empty() && src.type != "RS41") {
        dst.type = src.type;
    }
    if (with_xdata && dst.aux_data.empty() && !src.aux_data.empty()) dst.aux_data = src.aux_data;
    if (dst.burst_timer.empty() && !src.burst_timer.empty()) {
        dst.burst_timer = src.burst_timer;
        dst.bt_seconds = src.bt_seconds;
    }
    if (!with_xdata) return;
    bool any_eg = false;
    for (int i = 0; i < kEgModuleCount; ++i) {
        if (!dst.eg[i].has && src.eg[i].has) dst.eg[i] = src.eg[i];
        if (dst.eg[i].has) any_eg = true;
    }
    if (any_eg) apply_legacy_eg_from_modules(dst);
}

// 옛 수신기(T-14 수정 전)는 EG 패킷이 끊겨도 마지막 XDATA 를 계속 이어 써서 CSV 에 같은 헥스가
// 몇 시간씩 반복된다. EG 카운트(니블)는 패킷마다 바뀌므로, 같은 슬롯에서 직전에 본 헥스와 완전히 같으면
// 실제 수신이 아니라 이어 쓴 값으로 보고 그 슬롯을 비운다 (데이터 파일은 그대로 두고 화면에서만 뺀다).
struct StaleXdataFilter {
    std::string serial;
    std::array<std::string, kEgModuleCount> last{};
    size_t stale_rows = 0;

    void reset() {
        serial.clear();
        last = {};
    }
    // t 에서 반복 슬롯을 비웠으면 true (t.xdata_stale 도 켬).
    bool apply(Telemetry& t) {
        if (t.serial != serial) {
            reset();
            serial = t.serial;
        }
        bool removed = false;
        for (int i = 0; i < kEgModuleCount; ++i) {
            auto& m = t.eg[static_cast<size_t>(i)];
            if (!m.has || m.hex.empty()) continue;
            if (m.hex == last[static_cast<size_t>(i)]) {
                m = EgModule{};
                removed = true;
            } else {
                last[static_cast<size_t>(i)] = m.hex;
            }
        }
        if (!removed) return false;
        t.xdata_stale = true;
        ++stale_rows;
        apply_legacy_eg_from_modules(t);
        return true;
    }
    // 이미 걸러진 행들 뒤에 이어서 걸러야 할 때 (라이브 버퍼를 CSV 로 채운 직후).
    void prime(const std::vector<Telemetry>& rows) {
        reset();
        if (rows.empty()) return;
        serial = rows.back().serial;
        for (int i = 0; i < kEgModuleCount; ++i) {
            for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
                if (it->serial != serial) break;
                const auto& m = it->eg[static_cast<size_t>(i)];
                if (m.has && !m.hex.empty()) { last[static_cast<size_t>(i)] = m.hex; break; }
            }
        }
    }
};

inline bool looks_sentinel_number(double v, const std::string& kind) {
    if (!std::isfinite(v)) return true;
    if (kind == "temp") return v <= -270.0;
    if (kind == "humidity" || kind == "pressure" || kind == "batt") return v < 0.0;
    if (kind == "snr") return v <= -90.0;
    if (kind == "sats") return v < 0.0;
    return false;
}

inline std::optional<double> parse_double(const std::string& raw) {
    const std::string s = trim(raw);
    if (s.empty() || s == "NaN" || s == "nan" || s == "NULL" || s == "null" || s == "-") {
        return std::nullopt;
    }
    try {
        size_t idx = 0;
        double v = std::stod(s, &idx);
        if (idx == 0) return std::nullopt;
        return v;
    } catch (...) {
        return std::nullopt;
    }
}

inline std::optional<int> parse_int(const std::string& raw) {
    auto d = parse_double(raw);
    if (!d) return std::nullopt;
    return static_cast<int>(std::lround(*d));
}

inline void apply_sentinel_fields(Telemetry& t) {
    if (!valid_temp(t.temp)) t.temp = NAN;
    if (!valid_humidity(t.humidity)) t.humidity = NAN;
    if (!valid_pressure(t.pressure)) t.pressure = NAN;
    if (!valid_alt(t.alt)) t.alt = NAN;
    if (!valid_lat(t.lat)) t.lat = NAN;
    if (!valid_lon(t.lon)) t.lon = NAN;
    if (!valid_snr(t.snr)) t.snr = NAN;
    if (!valid_batt(t.batt_v)) t.batt_v = NAN;
    if (!valid_vel(t.vel_v)) t.vel_v = NAN;
    if (!valid_vel(t.vel_h)) t.vel_h = NAN;
    if (!valid_heading(t.heading)) t.heading = NAN;
    if (!valid_sats(t.sats)) t.sats = -1;
}

// 위도/경도 사이 대권 거리 (m). 지구 반지름 6371 km.
inline double haversine_m(double lat1, double lon1, double lat2, double lon2) {
    constexpr double R = 6371000.0;
    const double p1 = lat1 * M_PI / 180.0;
    const double p2 = lat2 * M_PI / 180.0;
    const double dp = (lat2 - lat1) * M_PI / 180.0;
    const double dl = (lon2 - lon1) * M_PI / 180.0;
    const double a = std::sin(dp / 2) * std::sin(dp / 2) +
                     std::cos(p1) * std::cos(p2) * std::sin(dl / 2) * std::sin(dl / 2);
    return 2.0 * R * std::atan2(std::sqrt(a), std::sqrt(std::max(0.0, 1.0 - a)));
}

// ISO-8601 (예: 2020-06-07T11:49:45.001Z) 을 UTC 유닉스 초로. 실패 시 nullopt.
inline std::optional<double> parse_iso_unix(const std::string& ts) {
    const std::string s = trim(ts);
    if (s.size() < 19) return std::nullopt;
    int Y = 0, M = 0, D = 0, h = 0, m = 0;
    double sec = 0.0;
    // YYYY-MM-DDTHH:MM:SS
    if (std::sscanf(s.c_str(), "%d-%d-%dT%d:%d:%lf", &Y, &M, &D, &h, &m, &sec) < 6 &&
        std::sscanf(s.c_str(), "%d-%d-%d %d:%d:%lf", &Y, &M, &D, &h, &m, &sec) < 6) {
        return std::nullopt;
    }
    if (Y < 1970 || M < 1 || M > 12 || D < 1 || D > 31) return std::nullopt;
    std::tm tm{};
    tm.tm_year = Y - 1900;
    tm.tm_mon = M - 1;
    tm.tm_mday = D;
    tm.tm_hour = h;
    tm.tm_min = m;
    tm.tm_sec = static_cast<int>(sec);
#ifdef _WIN32
    time_t t = _mkgmtime(&tm);
#else
    time_t t = timegm(&tm);
#endif
    if (t == static_cast<time_t>(-1)) return std::nullopt;
    const double frac = sec - std::floor(sec);
    return static_cast<double>(t) + frac;
}

inline std::string format_duration(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0) return "-";
    const int total = static_cast<int>(std::lround(seconds));
    const int h = total / 3600;
    const int m = (total % 3600) / 60;
    const int s = total % 60;
    std::ostringstream oss;
    if (h > 0) oss << h << "시간 ";
    if (h > 0 || m > 0) oss << m << "분 ";
    oss << s << "초";
    return oss.str();
}

inline std::string format_burst_timer(int bt_seconds) {
    if (bt_seconds < 0 || bt_seconds == 65535) return "";
    const int h = bt_seconds / 3600;
    const int m = (bt_seconds % 3600) / 60;
    const int s = bt_seconds % 60;
    std::ostringstream oss;
    oss << std::setfill('0') << std::setw(2) << h << ":"
        << std::setw(2) << m << ":" << std::setw(2) << s;
    return oss.str();
}

inline std::string csv_escape(const std::string& s) {
    if (s.find_first_of(",\"\n\r") == std::string::npos) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\"\"";
        else out += c;
    }
    out += "\"";
    return out;
}

inline std::string fmt_num(double v, int prec, const char* invalid = "") {
    if (!std::isfinite(v)) return invalid;
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(prec) << v;
    return oss.str();
}

inline std::string telemetry_to_csv_line(const Telemetry& t, bool extra_xdata_ids = true) {
    std::ostringstream oss;
    oss << csv_escape(t.timestamp) << ","
        << csv_escape(t.serial) << ","
        << t.frame << ","
        << fmt_num(t.lat, 5, "") << ","
        << fmt_num(t.lon, 5, "") << ","
        << fmt_num(t.alt, 1, "") << ","
        << fmt_num(valid_vel(t.vel_v) ? t.vel_v : NAN, 1, "") << ","
        << fmt_num(valid_vel(t.vel_h) ? t.vel_h : NAN, 1, "") << ","
        << fmt_num(valid_heading(t.heading) ? t.heading : NAN, 1, "") << ","
        << (valid_temp(t.temp) ? fmt_num(t.temp, 1) : "-273.0") << ","
        << (valid_humidity(t.humidity) ? fmt_num(t.humidity, 1) : "-1.0") << ","
        << (valid_pressure(t.pressure) ? fmt_num(t.pressure, 1) : "-1.0") << ","
        << csv_escape(t.type.empty() ? "RS41" : t.type) << ","
        << fmt_num(t.freq_mhz, 3, "") << ","
        << (valid_snr(t.snr) ? fmt_num(t.snr, 1) : "-99.0") << ","
        << t.f_error_hz << ","
        << (valid_sats(t.sats) ? std::to_string(t.sats) : "-1") << ","
        << (valid_batt(t.batt_v) ? fmt_num(t.batt_v, 1) : "-1") << ","
        << csv_escape(t.burst_timer) << ","
        << csv_escape(t.aux_data);
    if (extra_xdata_ids) {
        oss << "," << csv_escape(t.xdata_ids);
        if (t.has_eg) {
            oss << "," << t.eg_count
                << "," << fmt_num(t.eg_battery_v, 2)
                << "," << fmt_num(t.eg_internal_temp_c, 2)
                << "," << fmt_num(t.eg_voltage_v, 6)
                << "," << fmt_num(t.eg_sensor_temp_c, 2)
                << "," << fmt_num(t.eg_gas_ppb, 1);
        } else {
            oss << ",,,,,,";
        }
        for (int i = 0; i < kEgModuleCount; ++i) {
            const auto& m = t.eg[static_cast<size_t>(i)];
            if (m.has) {
                oss << "," << m.count
                    << "," << fmt_num(m.battery_v, 2)
                    << "," << fmt_num(m.internal_temp_c, 2)
                    << "," << fmt_num(m.voltage_v, 6)
                    << "," << fmt_num(m.sensor_temp_c, 2)
                    << "," << fmt_num(m.gas_ppb, 1);
            } else {
                oss << ",,,,,,";
            }
        }
    }
    oss << "\n";
    return oss.str();
}

inline std::string csv_header_line(bool extra_xdata_ids = true) {
    std::string h = CSV_HEADER;
    if (extra_xdata_ids) {
        h += ",";
        h += CSV_EXTRA_XDATA_IDS;
        h += ",";
        h += CSV_EXTRA_EG;
        h += ",";
        h += CSV_EXTRA_EG_MODULES;
    }
    h += "\n";
    return h;
}

// 간단한 CSV 한 줄 분리(큰따옴표 지원).
inline std::vector<std::string> split_csv_line(const std::string& line) {
    std::vector<std::string> cols;
    std::string cur;
    bool in_quotes = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (in_quotes) {
            if (c == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') {
                    cur.push_back('"');
                    ++i;
                } else {
                    in_quotes = false;
                }
            } else {
                cur.push_back(c);
            }
        } else {
            if (c == '"') in_quotes = true;
            else if (c == ',') {
                cols.push_back(cur);
                cur.clear();
            } else if (c != '\r') {
                cur.push_back(c);
            }
        }
    }
    cols.push_back(cur);
    return cols;
}

inline bool looks_iso_timestamp(const std::string& s) {
    // 2020-06-07T11:49:45.001Z 또는 2020-06-07 11:49:45
    if (s.size() < 19) return false;
    return std::isdigit(static_cast<unsigned char>(s[0])) && s[4] == '-' && s[7] == '-' &&
           (s[10] == 'T' || s[10] == ' ');
}

// -------------------- 평탄 JSON 한 줄 파서 (rs41mod --json 출력용) --------------------
// 외부 라이브러리 없이 "key": value 형태만 처리한다.

inline void skip_ws(const std::string& s, size_t& i) {
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
}

inline bool json_locate_key(const std::string& s, const std::string& key, size_t& value_pos) {
    const std::string pat = "\"" + key + "\"";
    size_t pos = 0;
    while (true) {
        pos = s.find(pat, pos);
        if (pos == std::string::npos) return false;
        size_t i = pos + pat.size();
        skip_ws(s, i);
        if (i < s.size() && s[i] == ':') {
            ++i;
            skip_ws(s, i);
            value_pos = i;
            return true;
        }
        pos += 1;
    }
}

inline bool json_get_string(const std::string& s, const std::string& key, std::string& out) {
    size_t i = 0;
    if (!json_locate_key(s, key, i)) return false;
    if (i >= s.size() || s[i] != '"') return false;
    ++i;
    std::string acc;
    while (i < s.size()) {
        const char c = s[i++];
        if (c == '"') {
            out = acc;
            return true;
        }
        if (c == '\\' && i < s.size()) {
            const char n = s[i++];
            if (n == 'n') acc.push_back('\n');
            else if (n == 't') acc.push_back('\t');
            else if (n == 'r') acc.push_back('\r');
            else acc.push_back(n);
        } else {
            acc.push_back(c);
        }
    }
    return false;
}

inline bool json_get_number(const std::string& s, const std::string& key, double& out) {
    size_t i = 0;
    if (!json_locate_key(s, key, i)) return false;
    if (i < s.size() && (s.compare(i, 4, "null") == 0)) return false;
    size_t idx = 0;
    try {
        out = std::stod(s.substr(i), &idx);
        return idx > 0;
    } catch (...) {
        return false;
    }
}

inline bool json_get_int(const std::string& s, const std::string& key, int& out) {
    double d = 0;
    if (!json_get_number(s, key, d)) return false;
    out = static_cast<int>(std::lround(d));
    return true;
}

inline bool json_get_bool(const std::string& s, const std::string& key, bool& out) {
    size_t i = 0;
    if (!json_locate_key(s, key, i)) return false;
    if (s.compare(i, 4, "true") == 0) {
        out = true;
        return true;
    }
    if (s.compare(i, 5, "false") == 0) {
        out = false;
        return true;
    }
    return false;
}

// rs41mod --json 한 줄을 Telemetry 로 변환.
// 출처: rs1729/RS demod/mod/rs41mod.c (fprintf "type","frame","id","datetime",...,"aux")
// freq 필드는 kHz. auto_rx CSV 의 freq_mhz 로 나눈다.
inline bool telemetry_from_rs41mod_json(const std::string& line, Telemetry& t) {
    const std::string s = trim(line);
    if (s.empty() || s[0] != '{') return false;

    t = Telemetry{};
    json_get_string(s, "id", t.serial);
    json_get_string(s, "datetime", t.timestamp);
    json_get_int(s, "frame", t.frame);
    json_get_number(s, "lat", t.lat);
    json_get_number(s, "lon", t.lon);
    json_get_number(s, "alt", t.alt);
    json_get_number(s, "vel_v", t.vel_v);
    json_get_number(s, "vel_h", t.vel_h);
    json_get_number(s, "heading", t.heading);
    json_get_number(s, "temp", t.temp);
    json_get_number(s, "humidity", t.humidity);
    json_get_number(s, "pressure", t.pressure);
    if (!json_get_string(s, "subtype", t.type)) {
        json_get_string(s, "type", t.type);
    }
    json_get_number(s, "snr", t.snr);
    json_get_int(s, "sats", t.sats);
    json_get_number(s, "batt", t.batt_v);

    int f_err = 0;
    if (json_get_int(s, "f_error", f_err) || json_get_int(s, "f_error_hz", f_err)) {
        t.f_error_hz = f_err;
    }

    double freq = NAN;
    if (json_get_number(s, "tx_frequency", freq) || json_get_number(s, "freq", freq)) {
        if (freq > 10000.0) t.freq_mhz = freq / 1000.0;  // kHz -> MHz (rs41mod 는 kHz)
        else t.freq_mhz = freq;
    }

    int bt = -1;
    if (json_get_int(s, "bt", bt)) {
        t.bt_seconds = bt;
        t.burst_timer = format_burst_timer(bt);
    }

    json_get_string(s, "aux", t.aux_data);
    t.aux_data = trim(t.aux_data);
    if (t.aux_data == "-1" || t.aux_data == "-") t.aux_data.clear();

    apply_sentinel_fields(t);
    bool gv = false;
    if (json_get_bool(s, "gps_valid", gv)) t.gps_valid = gv && plausible_gps_fix(t);
    else t.gps_valid = plausible_gps_fix(t);
    if (!t.gps_valid) {
        clear_implausible_gps(t);
        if (placeholder_gps_time(t.timestamp)) t.timestamp = utc_now_iso();
    }
    return !t.serial.empty() || t.frame >= 0;
}

}  // namespace rs41
