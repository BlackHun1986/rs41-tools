#pragma once

// auto_rx / 일반 CSV 로더. 분석기와 웹 뷰어가 공유한다.

#include "rs41_common.hpp"
#include "xdata.hpp"

#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace rs41 {

inline std::string normalize_col(std::string name) {
    name = to_lower(trim(name));
    if (name.size() >= 3 &&
        static_cast<unsigned char>(name[0]) == 0xEF &&
        static_cast<unsigned char>(name[1]) == 0xBB &&
        static_cast<unsigned char>(name[2]) == 0xBF) {
        name = name.substr(3);
    }
    name = replace_chars(name, '-', '_');
    name = replace_chars(name, ' ', '_');
    return name;
}

inline int map_column_name(const std::string& raw) {
    const std::string n = normalize_col(raw);
    if (n == "timestamp" || n == "time" || n == "datetime" || n == "date" ||
        n == "utc" || n == "gps_time" || n == "gmt")
        return 0;
    if (n == "serial" || n == "id" || n == "sonde_id" || n == "serial_number" ||
        n == "sonde" || n == "uid")
        return 1;
    if (n == "frame" || n == "sequence" || n == "seq" || n == "framenumber" ||
        n == "frame_number" || n == "frnr")
        return 2;
    if (n == "lat" || n == "latitude") return 3;
    if (n == "lon" || n == "lng" || n == "long" || n == "longitude") return 4;
    if (n == "alt" || n == "altitude" || n == "height" || n == "gpsalt" ||
        n == "gps_alt" || n == "elev" || n == "elevation" || n == "msl")
        return 5;
    if (n == "vel_v" || n == "ascent_rate" || n == "ascent" || n == "vz" ||
        n == "vertical_velocity" || n == "climb")
        return 6;
    if (n == "vel_h" || n == "ground_speed" || n == "speed" || n == "vh" ||
        n == "horizontal_velocity" || n == "gspeed")
        return 7;
    if (n == "heading" || n == "course" || n == "dir" || n == "bearing" || n == "az")
        return 8;
    if (n == "temp" || n == "temperature" || n == "t" || n == "tmp" || n == "air_temp")
        return 9;
    if (n == "humidity" || n == "rh" || n == "hum" || n == "relhum" ||
        n == "relative_humidity" || n == "rel_humidity")
        return 10;
    if (n == "pressure" || n == "pres" || n == "press" || n == "p" || n == "hpa" ||
        n == "pressure_hpa")
        return 11;
    if (n == "type" || n == "sonde_type" || n == "model" || n == "subtype")
        return 12;
    if (n == "freq" || n == "freq_mhz" || n == "frequency" || n == "mhz")
        return 13;
    if (n == "snr") return 14;
    if (n == "f_error_hz" || n == "f_error" || n == "ferror" || n == "freq_error")
        return 15;
    if (n == "sats" || n == "satellites" || n == "num_sats" || n == "svs")
        return 16;
    if (n == "batt_v" || n == "batt" || n == "battery" || n == "vbat")
        return 17;
    if (n == "burst_timer" || n == "bt" || n == "kill_timer")
        return 18;
    if (n == "aux_data" || n == "aux" || n == "xdata" || n == "x_data")
        return 19;
    if (n == "xdata_ids" || n == "xdata_id" || n == "xdata_instrument")
        return 20;
    if (n == "eg_count" || n == "egcount") return 21;
    if (n == "eg_battery_v" || n == "eg_battery") return 22;
    if (n == "eg_internal_temp_c" || n == "eg_internal_temp") return 23;
    if (n == "eg_voltage_v" || n == "eg_voltage") return 24;
    if (n == "eg_sensor_temp_c" || n == "eg_sensor_temp") return 25;
    if (n == "eg_gas_ppb" || n == "eg_ppb") return 26;
    // eg{1,2,3}_*  → 27 + (module-1)*6 + field
    if (n.size() >= 5 && n[0] == 'e' && n[1] == 'g' && n[2] >= '1' && n[2] <= '3' && n[3] == '_') {
        const int mod = n[2] - '1';
        const std::string rest = n.substr(4);
        int field = -1;
        if (rest == "count") field = 0;
        else if (rest == "battery_v" || rest == "battery") field = 1;
        else if (rest == "internal_temp_c" || rest == "internal_temp") field = 2;
        else if (rest == "voltage_v" || rest == "voltage") field = 3;
        else if (rest == "sensor_temp_c" || rest == "sensor_temp") field = 4;
        else if (rest == "gas_ppb" || rest == "ppb") field = 5;
        if (field >= 0) return 27 + mod * 6 + field;
    }
    return -1;
}

inline void assign_field(Telemetry& t, int field, const std::string& raw) {
    const std::string s = trim(raw);
    auto as_d = [&]() { return parse_double(s); };
    auto as_i = [&]() { return parse_int(s); };
    switch (field) {
        case 0: t.timestamp = s; break;
        case 1: t.serial = s; break;
        case 2: if (auto v = as_i()) t.frame = *v; break;
        case 3: if (auto v = as_d()) t.lat = *v; break;
        case 4: if (auto v = as_d()) t.lon = *v; break;
        case 5: if (auto v = as_d()) t.alt = *v; break;
        case 6: if (auto v = as_d()) t.vel_v = *v; break;
        case 7: if (auto v = as_d()) t.vel_h = *v; break;
        case 8: if (auto v = as_d()) t.heading = *v; break;
        case 9: if (auto v = as_d()) t.temp = *v; break;
        case 10: if (auto v = as_d()) t.humidity = *v; break;
        case 11: if (auto v = as_d()) t.pressure = *v; break;
        case 12: t.type = s; break;
        case 13: if (auto v = as_d()) t.freq_mhz = *v; break;
        case 14: if (auto v = as_d()) t.snr = *v; break;
        case 15: if (auto v = as_i()) t.f_error_hz = *v; break;
        case 16: if (auto v = as_i()) t.sats = *v; break;
        case 17: if (auto v = as_d()) t.batt_v = *v; break;
        case 18: t.burst_timer = (s == "-1" ? "" : s); break;
        case 19: t.aux_data = (s == "-1" || s == "-" ? "" : s); break;
        case 20: t.xdata_ids = s; break;
        case 21: if (auto v = as_i()) { t.eg_count = *v; t.has_eg = true; } break;
        case 22: if (auto v = as_d()) { t.eg_battery_v = *v; t.has_eg = true; } break;
        case 23: if (auto v = as_d()) { t.eg_internal_temp_c = *v; t.has_eg = true; } break;
        case 24: if (auto v = as_d()) { t.eg_voltage_v = *v; t.has_eg = true; } break;
        case 25: if (auto v = as_d()) { t.eg_sensor_temp_c = *v; t.has_eg = true; } break;
        case 26: if (auto v = as_d()) { t.eg_gas_ppb = *v; t.has_eg = true; } break;
        default: {
            if (field >= 27 && field < 27 + kEgModuleCount * 6) {
                const int mod = (field - 27) / 6;
                const int sub = (field - 27) % 6;
                auto& m = t.eg[static_cast<size_t>(mod)];
                m.index = mod + 1;
                if (sub == 0) {
                    if (auto v = as_i()) { m.count = *v; m.has = true; }
                } else if (auto v = as_d()) {
                    if (sub == 1) m.battery_v = *v;
                    else if (sub == 2) m.internal_temp_c = *v;
                    else if (sub == 3) m.voltage_v = *v;
                    else if (sub == 4) m.sensor_temp_c = *v;
                    else if (sub == 5) m.gas_ppb = *v;
                    m.has = true;
                }
            }
            break;
        }
    }
}

inline void assign_autorx_positional(Telemetry& t, const std::vector<std::string>& cols) {
    const bool has_pressure = (cols.size() >= 20);
    const int type_idx = has_pressure ? 12 : 11;
    const int shift = has_pressure ? 0 : -1;
    for (int f = 0; f <= 10; ++f) {
        if (f < static_cast<int>(cols.size())) assign_field(t, f, cols[static_cast<size_t>(f)]);
    }
    if (has_pressure && cols.size() > 11) assign_field(t, 11, cols[11]);
    for (int f = 12; f <= 19; ++f) {
        const int idx = f + shift;
        if (idx >= type_idx && idx < static_cast<int>(cols.size())) {
            assign_field(t, f, cols[static_cast<size_t>(idx)]);
        }
    }
    if (has_pressure && cols.size() >= 21) assign_field(t, 20, cols[20]);
    if (!has_pressure && cols.size() >= 20) assign_field(t, 20, cols[19]);
}

inline bool is_header_row(const std::vector<std::string>& cols) {
    if (cols.empty()) return false;
    const std::string c0 = normalize_col(cols[0]);
    if (c0 == "timestamp" || c0 == "time" || c0 == "datetime" || c0 == "date") return true;
    int mapped = 0;
    for (const auto& c : cols) {
        if (map_column_name(c) >= 0) ++mapped;
    }
    return mapped >= 2;
}

inline std::string strip_bom_line(std::string s) {
    if (s.size() >= 3 &&
        static_cast<unsigned char>(s[0]) == 0xEF &&
        static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF) {
        return s.substr(3);
    }
    return s;
}

struct CsvLoad {
    std::vector<Telemetry> rows;
    std::string format_name;
    int skipped = 0;
};

inline CsvLoad load_radiosonde_csv(const std::string& path) {
    CsvLoad result;
    std::ifstream in(path);
    if (!in) throw std::runtime_error("파일을 열 수 없습니다: " + path);
    std::string line;
    bool header_done = false;
    std::vector<int> colmap;
    bool autorx_positional = false;

    while (std::getline(in, line)) {
        line = strip_bom_line(line);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string tline = trim(line);
        if (tline.empty() || tline[0] == '#') continue;

        auto cols = split_csv_line(line);
        if (!header_done) {
            header_done = true;
            if (is_header_row(cols)) {
                colmap.assign(cols.size(), -1);
                int hits = 0;
                for (size_t i = 0; i < cols.size(); ++i) {
                    colmap[i] = map_column_name(cols[i]);
                    if (colmap[i] >= 0) ++hits;
                }
                result.format_name = (hits >= 8 && map_column_name(cols[0]) == 0 && cols.size() >= 18)
                                         ? "auto_rx (헤더 있음)"
                                         : "일반 CSV (열 이름 감지)";
                continue;
            }
            if (!cols.empty() && looks_iso_timestamp(trim(cols[0])) && cols.size() >= 11) {
                autorx_positional = true;
                result.format_name = (cols.size() >= 20) ? "auto_rx (헤더 없음, 20열)"
                                                         : "auto_rx (헤더 없음, 구형 19열)";
            } else {
                result.format_name = "일반 CSV";
                ++result.skipped;
                continue;
            }
        }

        Telemetry t;
        if (!colmap.empty()) {
            for (size_t i = 0; i < cols.size() && i < colmap.size(); ++i) {
                if (colmap[i] >= 0) assign_field(t, colmap[i], cols[i]);
            }
        } else if (autorx_positional) {
            assign_autorx_positional(t, cols);
        } else {
            ++result.skipped;
            continue;
        }
        apply_sentinel_fields(t);
        t.gps_valid = plausible_gps_fix(t);
        if (!t.gps_valid) clear_implausible_gps(t);
        if (!t.aux_data.empty()) fill_xdata_fields(t);
        else {
            // aux 없이 eg1_* / 레거시 열만 있는 로그
            bool any = false;
            for (auto& m : t.eg) {
                if (m.has) {
                    any = true;
                    if (m.index < 1) m.index = 1;
                    fill_eg_gas_ppb(m);
                }
            }
            if (any) apply_legacy_eg_from_modules(t);
            else {
                legacy_eg_into_module1(t);
                fill_eg_gas_ppb(t.eg[0]);
                if (t.eg[0].has) apply_legacy_eg_from_modules(t);
            }
        }
        if (!valid_alt(t.alt) && !valid_temp(t.temp) && t.timestamp.empty() && t.serial.empty()) {
            ++result.skipped;
            continue;
        }
        result.rows.push_back(std::move(t));
    }

    std::sort(result.rows.begin(), result.rows.end(),
              [](const Telemetry& a, const Telemetry& b) {
                  auto ta = parse_iso_unix(a.timestamp);
                  auto tb = parse_iso_unix(b.timestamp);
                  if (ta && tb && *ta != *tb) return *ta < *tb;
                  if (ta && !tb) return true;
                  if (!ta && tb) return false;
                  if (a.timestamp != b.timestamp) return a.timestamp < b.timestamp;
                  return a.frame < b.frame;
              });
    return result;
}

}  // namespace rs41
