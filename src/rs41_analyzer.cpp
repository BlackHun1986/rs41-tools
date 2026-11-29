// rs41_analyzer.cpp
// Vaisala RS41 라디오존데 로그(CSV) 분석기.
// auto_rx 스타일 및 일반 CSV 를 읽어 요약과 고도-온도/고도-습도 프로파일(SVG, 선택 ASCII/gnuplot)을 만든다.
//
// 사용 예:
//   rs41_analyzer samples/sample_autorx.csv
//   rs41_analyzer samples/sample_generic.csv -o out/profile.svg --show
//   rs41_analyzer flight.csv --xdata xdata_dump.csv --no-split

#include "rs41_common.hpp"
#include "xdata.hpp"

#include <cmath>
#include <ctime>
#include <cstdio>
#include <stdexcept>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

using rs41::Telemetry;
using rs41::trim;
using rs41::to_lower;
using rs41::replace_chars;

void setup_utf8_console() {
#ifdef _WIN32
    SetConsoleOutputCP(65001);
    SetConsoleCP(65001);
#endif
}

void print_usage(const char* argv0) {
    std::cout
        << "사용법: " << argv0 << " [옵션] <입력.csv>\n"
        << "\n"
        << "라디오존데 로그 CSV(auto_rx 또는 일반 형식)를 읽어 요약을 출력하고\n"
        << "고도-온도, 고도-습도 프로파일 그래프(SVG)를 저장합니다.\n"
        << "\n"
        << "옵션:\n"
        << "  -o, --out FILE       출력 SVG 경로 (기본: <입력>_profile.svg)\n"
        << "  --show               터미널에 ASCII 그래프를 함께 출력\n"
        << "  --no-split           버스트 이후 하강 구간을 색으로 나누지 않음\n"
        << "  --gnuplot            gnuplot 이 있으면 PNG/SVG 도 생성\n"
        << "  --xdata [FILE]       프레임별 XDATA 덤프 (변환 열 포함, 생략 시 <입력>_xdata.csv)\n"
        << "  --xdata-field NAME   선택한 XDATA 변환 필드를 터미널 ASCII 그래프로 출력\n"
        << "                       (예: battery_v, voltage_v, 0x4C.sensor_temp_c)\n"
        << "  --no-xdata-plot      XDATA 변환값 SVG 를 만들지 않음\n"
        << "  --no-eg-plot         --no-xdata-plot 과 같음 (구형 별칭)\n"
        << "  --raw-xdata-plot     변환기가 없는 ID 의 원시 바이트도 SVG 에 포함\n"
        << "  --no-extra-cols      정리된 CSV 저장 시 xdata_ids/EG 열을 넣지 않음\n"
        << "  --export-csv FILE    정규화한 auto_rx 형식 CSV 로 저장\n"
        << "  -h, --help           이 도움말\n"
        << "\n"
        << "지원 형식:\n"
        << "  - auto_rx 로그 (헤더 있음/없음, 19열 구형 또는 20열+pressure)\n"
        << "  - 일반 CSV (열 이름: alt/altitude/height/gpsalt, temp/temperature/t,\n"
        << "    humidity/rh/hum, pressure, time/timestamp 등)\n"
        << "  결측/센티널(-273, -1, -99 등)은 무시하고, 시간이 있으면 시간순 정렬합니다.\n"
        << "  XDATA(aux_data) 가 있으면 요약과 --xdata 덤프에 포함합니다.\n"
        << "  XDATA 가 있으면 변환값이 있는 필드를 고도/시간 그래프(*_xdata.svg)로 저장합니다.\n"
        << "  기기 0x4C (4C01...) 는 내장 변환기로 배터리·온도·전압을 해석합니다.\n";
}

std::string normalize_col(std::string name) {
    name = to_lower(trim(name));
    // BOM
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

int map_column_name(const std::string& raw) {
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
    return -1;
}

void assign_field(Telemetry& t, int field, const std::string& raw) {
    const std::string s = trim(raw);
    auto as_d = [&]() { return rs41::parse_double(s); };
    auto as_i = [&]() { return rs41::parse_int(s); };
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
        case 19:
            t.aux_data = (s == "-1" || s == "-" ? "" : s);
            break;
        case 20: t.xdata_ids = s; break;
        case 21: if (auto v = as_i()) { t.eg_count = *v; t.has_eg = true; } break;
        case 22: if (auto v = as_d()) { t.eg_battery_v = *v; t.has_eg = true; } break;
        case 23: if (auto v = as_d()) { t.eg_internal_temp_c = *v; t.has_eg = true; } break;
        case 24: if (auto v = as_d()) { t.eg_voltage_v = *v; t.has_eg = true; } break;
        case 25: if (auto v = as_d()) { t.eg_sensor_temp_c = *v; t.has_eg = true; } break;
        default: break;
    }
}

// 헤더 없는 auto_rx: 20열(pressure 포함) 또는 19열(구형, humidity 다음이 type).
void assign_autorx_positional(Telemetry& t, const std::vector<std::string>& cols) {
    const bool has_pressure = (cols.size() >= 20);
    const int type_idx = has_pressure ? 12 : 11;
    const int shift = has_pressure ? 0 : -1;  // type 이후 인덱스가 한 칸 당김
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

bool is_header_row(const std::vector<std::string>& cols) {
    if (cols.empty()) return false;
    const std::string c0 = normalize_col(cols[0]);
    if (c0 == "timestamp" || c0 == "time" || c0 == "datetime" || c0 == "date") return true;
    int mapped = 0;
    for (const auto& c : cols) {
        if (map_column_name(c) >= 0) ++mapped;
    }
    return mapped >= 2;
}

std::string strip_bom(std::string s) {
    if (s.size() >= 3 &&
        static_cast<unsigned char>(s[0]) == 0xEF &&
        static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF) {
        return s.substr(3);
    }
    return s;
}

struct LoadResult {
    std::vector<Telemetry> rows;
    std::string format_name;
    int skipped = 0;
};

LoadResult load_csv(const std::string& path) {
    LoadResult result;
    std::ifstream in(path);
    if (!in) {
        throw std::runtime_error("파일을 열 수 없습니다: " + path);
    }
    std::string line;
    bool header_done = false;
    std::vector<int> colmap;
    bool autorx_positional = false;

    while (std::getline(in, line)) {
        line = strip_bom(line);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string tline = trim(line);
        if (tline.empty() || tline[0] == '#') continue;

        auto cols = rs41::split_csv_line(line);
        if (!header_done) {
            header_done = true;
            if (is_header_row(cols)) {
                colmap.assign(cols.size(), -1);
                int hits = 0;
                for (size_t i = 0; i < cols.size(); ++i) {
                    colmap[i] = map_column_name(cols[i]);
                    if (colmap[i] >= 0) ++hits;
                }
                result.format_name = (hits >= 8 && map_column_name(cols[0]) == 0 &&
                                      cols.size() >= 18)
                                         ? "auto_rx (헤더 있음)"
                                         : "일반 CSV (열 이름 감지)";
                continue;
            }
            // 헤더 없음
            if (!cols.empty() && rs41::looks_iso_timestamp(trim(cols[0])) &&
                cols.size() >= 11) {
                autorx_positional = true;
                result.format_name = (cols.size() >= 20)
                                         ? "auto_rx (헤더 없음, 20열)"
                                         : "auto_rx (헤더 없음, 구형 19열)";
            } else {
                result.format_name = "일반 CSV (위치 추정 실패 — 열 이름 헤더가 필요합니다)";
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
        rs41::apply_sentinel_fields(t);
        if (!t.aux_data.empty()) {
            rs41::fill_xdata_fields(t);
        } else {
            bool any = false;
            for (auto& m : t.eg) {
                if (m.has) {
                    any = true;
                    if (m.index < 1) m.index = 1;
                }
            }
            if (any) rs41::apply_legacy_eg_from_modules(t);
            else rs41::legacy_eg_into_module1(t);
        }
        if (!rs41::valid_alt(t.alt) && !rs41::valid_temp(t.temp) && t.timestamp.empty() &&
            t.serial.empty()) {
            ++result.skipped;
            continue;
        }
        result.rows.push_back(std::move(t));
    }

    std::sort(result.rows.begin(), result.rows.end(),
              [](const Telemetry& a, const Telemetry& b) {
                  auto ta = rs41::parse_iso_unix(a.timestamp);
                  auto tb = rs41::parse_iso_unix(b.timestamp);
                  if (ta && tb && *ta != *tb) return *ta < *tb;
                  if (ta && !tb) return true;
                  if (!ta && tb) return false;
                  if (a.timestamp != b.timestamp) return a.timestamp < b.timestamp;
                  return a.frame < b.frame;
              });
    return result;
}

size_t burst_index(const std::vector<Telemetry>& rows) {
    size_t imax = 0;
    double amax = -1e99;
    bool any = false;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (rs41::valid_alt(rows[i].alt) && rows[i].alt >= amax) {
            amax = rows[i].alt;
            imax = i;
            any = true;
        }
    }
    return any ? imax : 0;
}

std::string first_nonempty_serial(const std::vector<Telemetry>& rows) {
    for (const auto& r : rows) {
        if (!r.serial.empty() && r.serial != "-") return r.serial;
    }
    return "-";
}

void print_summary(const std::vector<Telemetry>& rows, const std::string& path,
                   const std::string& format_name) {
    std::cout << "========================================\n";
    std::cout << "  Vaisala RS41 라디오존데 분석 요약\n";
    std::cout << "========================================\n";
    std::cout << "파일: " << path << "\n";
    std::cout << "형식: " << format_name << "\n";
    if (rows.empty()) {
        std::cout << "유효한 행이 없습니다.\n";
        return;
    }

    const std::string serial = first_nonempty_serial(rows);
    std::cout << "일련번호: " << serial << "\n";
    std::cout << "프레임 수: " << rows.size() << "\n";

    std::string t0, t1;
    for (const auto& r : rows) {
        if (!r.timestamp.empty()) {
            if (t0.empty()) t0 = r.timestamp;
            t1 = r.timestamp;
        }
    }
    std::cout << "시작 시각: " << (t0.empty() ? "-" : t0) << "\n";
    std::cout << "종료 시각: " << (t1.empty() ? "-" : t1) << "\n";
    auto u0 = rs41::parse_iso_unix(t0);
    auto u1 = rs41::parse_iso_unix(t1);
    if (u0 && u1) {
        std::cout << "지속 시간: " << rs41::format_duration(*u1 - *u0) << "\n";
    } else {
        std::cout << "지속 시간: -\n";
    }

    const size_t ib = burst_index(rows);
    const auto& burst = rows[ib];
    if (rs41::valid_alt(burst.alt)) {
        std::cout << "최대 고도(버스트): " << rs41::fmt_num(burst.alt, 1) << " m";
        if (!burst.timestamp.empty()) std::cout << "  (" << burst.timestamp << ")";
        if (burst.frame >= 0) std::cout << "  frame=" << burst.frame;
        std::cout << "\n";
    } else {
        std::cout << "최대 고도(버스트): -\n";
    }

    int min_temp_i = -1;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (!rs41::valid_temp(rows[i].temp)) continue;
        if (min_temp_i < 0 || rows[i].temp < rows[static_cast<size_t>(min_temp_i)].temp)
            min_temp_i = static_cast<int>(i);
    }
    if (min_temp_i >= 0) {
        const auto& r = rows[static_cast<size_t>(min_temp_i)];
        std::cout << "최저 온도: " << rs41::fmt_num(r.temp, 1) << " °C";
        if (rs41::valid_alt(r.alt)) std::cout << "  (고도 " << rs41::fmt_num(r.alt, 1) << " m)";
        std::cout << "\n";
    } else {
        std::cout << "최저 온도: -\n";
    }

    double rh_min = NAN, rh_max = NAN;
    for (const auto& r : rows) {
        if (!rs41::valid_humidity(r.humidity)) continue;
        if (!std::isfinite(rh_min) || r.humidity < rh_min) rh_min = r.humidity;
        if (!std::isfinite(rh_max) || r.humidity > rh_max) rh_max = r.humidity;
    }
    if (std::isfinite(rh_min)) {
        std::cout << "습도: 최소 " << rs41::fmt_num(rh_min, 1) << " % / 최대 "
                  << rs41::fmt_num(rh_max, 1) << " %\n";
    } else {
        std::cout << "습도: -\n";
    }

    // 평균 상승률: 버스트 이전 vel_v > 0.3 의 평균, 없으면 고도/시간으로 추정
    double sum_v = 0.0;
    int n_v = 0;
    for (size_t i = 0; i <= ib && i < rows.size(); ++i) {
        if (rs41::valid_vel(rows[i].vel_v) && rows[i].vel_v > 0.3) {
            sum_v += rows[i].vel_v;
            ++n_v;
        }
    }
    if (n_v > 0) {
        std::cout << "평균 상승률: " << rs41::fmt_num(sum_v / n_v, 2) << " m/s\n";
    } else {
        auto ub = rs41::parse_iso_unix(burst.timestamp);
        double start_alt = NAN;
        std::optional<double> us;
        for (const auto& r : rows) {
            if (rs41::valid_alt(r.alt)) {
                start_alt = r.alt;
                us = rs41::parse_iso_unix(r.timestamp);
                break;
            }
        }
        if (us && ub && *ub > *us && rs41::valid_alt(burst.alt) && rs41::valid_alt(start_alt)) {
            const double rate = (burst.alt - start_alt) / (*ub - *us);
            std::cout << "평균 상승률(고도/시간 추정): " << rs41::fmt_num(rate, 2) << " m/s\n";
        } else {
            std::cout << "평균 상승률: -\n";
        }
    }

    int i_first = -1, i_last = -1;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (rs41::valid_lat(rows[i].lat) && rs41::valid_lon(rows[i].lon)) {
            if (i_first < 0) i_first = static_cast<int>(i);
            i_last = static_cast<int>(i);
        }
    }
    if (i_first >= 0) {
        const auto& a = rows[static_cast<size_t>(i_first)];
        const auto& b = rows[static_cast<size_t>(i_last)];
        std::cout << "출발 위치: " << rs41::fmt_num(a.lat, 5) << ", " << rs41::fmt_num(a.lon, 5)
                  << "\n";
        std::cout << "마지막 위치: " << rs41::fmt_num(b.lat, 5) << ", " << rs41::fmt_num(b.lon, 5)
                  << "\n";
        double maxd = 0.0;
        for (const auto& r : rows) {
            if (rs41::valid_lat(r.lat) && rs41::valid_lon(r.lon)) {
                maxd = std::max(maxd, rs41::haversine_m(a.lat, a.lon, r.lat, r.lon));
            }
        }
        std::cout << "출발지로부터 최대 거리: " << rs41::fmt_num(maxd / 1000.0, 2) << " km\n";
    } else {
        std::cout << "출발 위치: -\n마지막 위치: -\n출발지로부터 최대 거리: -\n";
    }

    // XDATA 통계
    int with_x = 0;
    std::map<uint8_t, int> id_counts;
    std::vector<std::string> samples;
    for (const auto& r : rows) {
        auto blocks = rs41::parse_xdata(r.aux_data);
        if (blocks.empty()) continue;
        ++with_x;
        for (const auto& b : blocks) {
            if (b.has_id) id_counts[b.id]++;
            if (samples.size() < 3) {
                samples.push_back(b.hex);
            }
        }
    }
    std::cout << "----------------------------------------\n";
    std::cout << "XDATA 프레임 수: " << with_x << " / " << rows.size() << "\n";
    if (id_counts.empty()) {
        std::cout << "XDATA 기기 ID: (없음)\n";
    } else {
        std::cout << "XDATA 기기 ID: ";
        bool first = true;
        for (const auto& kv : id_counts) {
            if (!first) std::cout << ", ";
            first = false;
            std::cout << rs41::format_id_hex(kv.first) << " ("
                      << rs41::instrument_name_for_id(kv.first) << ", " << kv.second << "회)";
        }
        std::cout << "\n";
    }
    if (!samples.empty()) {
        std::cout << "XDATA 원시 값 예시:\n";
        for (const auto& s : samples) {
            std::cout << "  " << s << "\n";
        }
    }
    const auto xseries = rs41::collect_decoded_series(rows);
    if (!xseries.empty()) {
        std::cout << "XDATA 변환값:\n";
        for (const auto& s : xseries) {
            double lo = NAN, hi = NAN;
            for (double v : s.values) {
                if (!std::isfinite(v)) continue;
                lo = std::isfinite(lo) ? std::min(lo, v) : v;
                hi = std::isfinite(hi) ? std::max(hi, v) : v;
            }
            std::cout << "  " << s.id_key << "  " << s.name;
            if (!s.unit.empty()) std::cout << " (" << s.unit << ")";
            std::cout << ": " << rs41::fmt_num(lo, s.precision) << " ~ "
                      << rs41::fmt_num(hi, s.precision) << "  (" << s.values.size() << "점)\n";
        }
    }
    std::cout << "========================================\n";
}

std::string xml_escape(const std::string& s) {
    std::string o;
    for (char c : s) {
        switch (c) {
            case '&': o += "&amp;"; break;
            case '<': o += "&lt;"; break;
            case '>': o += "&gt;"; break;
            case '"': o += "&quot;"; break;
            default: o += c; break;
        }
    }
    return o;
}

struct Series {
    std::vector<double> x, y;
};

void collect_profile(const std::vector<Telemetry>& rows, bool temp, bool ascent_only,
                     bool descent_only, size_t iburst, Series& out) {
    for (size_t i = 0; i < rows.size(); ++i) {
        if (ascent_only && i > iburst) continue;
        if (descent_only && i < iburst) continue;
        if (!rs41::valid_alt(rows[i].alt)) continue;
        const double xv = temp ? rows[i].temp : rows[i].humidity;
        const bool ok = temp ? rs41::valid_temp(xv) : rs41::valid_humidity(xv);
        if (!ok) continue;
        out.x.push_back(xv);
        out.y.push_back(rows[i].alt);
    }
}

void minmax(const std::vector<double>& v, double& lo, double& hi) {
    lo = 1e99;
    hi = -1e99;
    for (double x : v) {
        lo = std::min(lo, x);
        hi = std::max(hi, x);
    }
    if (lo > hi) {
        lo = 0;
        hi = 1;
    }
}

void nice_range(double& lo, double& hi, double pad_frac = 0.05) {
    if (lo == hi) {
        lo -= 1.0;
        hi += 1.0;
    }
    const double pad = (hi - lo) * pad_frac;
    lo -= pad;
    hi += pad;
}

int nice_ticks(double lo, double hi, std::vector<double>& ticks, int target = 6) {
    ticks.clear();
    const double span = hi - lo;
    if (!(span > 0)) return 0;
    const double raw = span / target;
    const double mag = std::pow(10.0, std::floor(std::log10(raw)));
    double step = mag;
    const double r = raw / mag;
    if (r > 5) step = 10 * mag;
    else if (r > 2) step = 5 * mag;
    else if (r > 1) step = 2 * mag;
    double t0 = std::ceil(lo / step) * step;
    for (double t = t0; t <= hi + step * 0.01; t += step) ticks.push_back(t);
    return static_cast<int>(ticks.size());
}

std::string svg_polyline(const Series& s, double x0, double y0, double w, double h, double xmin,
                         double xmax, double ymin, double ymax, const char* color,
                         double width = 1.8) {
    if (s.x.empty()) return "";
    std::ostringstream oss;
    oss << "<polyline fill=\"none\" stroke=\"" << color << "\" stroke-width=\"" << width
        << "\" stroke-linejoin=\"round\" stroke-linecap=\"round\" points=\"";
    for (size_t i = 0; i < s.x.size(); ++i) {
        const double px = x0 + (s.x[i] - xmin) / (xmax - xmin) * w;
        const double py = y0 + h - (s.y[i] - ymin) / (ymax - ymin) * h;
        oss << rs41::fmt_num(px, 2) << "," << rs41::fmt_num(py, 2);
        if (i + 1 < s.x.size()) oss << " ";
    }
    oss << "\"/>\n";
    return oss.str();
}

std::string fmt_hms_utc(double unix_s) {
    if (!std::isfinite(unix_s)) return "";
    const time_t t = static_cast<time_t>(unix_s);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buf;
}

int tick_decimals(double lo, double hi) {
    const double span = std::fabs(hi - lo);
    if (span < 0.02) return 4;
    if (span < 0.2) return 3;
    if (span < 2.0) return 2;
    if (span < 100.0) return 1;
    return 0;
}

void write_panel(std::ostringstream& svg, double ox, double oy, double w, double h,
                 const std::string& title, const std::string& xlabel, const std::string& ylabel,
                 const Series& ascent, const Series& descent, bool split, double ymin, double ymax,
                 bool x_is_time = false) {
    static int clip_seq = 0;
    const int clip_id = ++clip_seq;
    Series all = ascent;
    all.x.insert(all.x.end(), descent.x.begin(), descent.x.end());
    all.y.insert(all.y.end(), descent.y.begin(), descent.y.end());
    double xmin, xmax;
    minmax(all.x, xmin, xmax);
    nice_range(xmin, xmax);
    if (!(ymax > ymin)) {
        minmax(all.y, ymin, ymax);
        nice_range(ymin, ymax, 0.08);
    }

    const char* font =
        "'Malgun Gothic','맑은 고딕','Noto Sans CJK KR','Noto Sans KR',"
        "'Apple SD Gothic Neo','Segoe UI',sans-serif";

    svg << "<rect x=\"" << ox << "\" y=\"" << oy << "\" width=\"" << w << "\" height=\"" << h
        << "\" fill=\"#ffffff\" stroke=\"#cccccc\"/>\n";

    const double lpad = 62, rpad = 18, tpad = 36, bpad = 48;
    const double px = ox + lpad, py = oy + tpad, pw = w - lpad - rpad, ph = h - tpad - bpad;

    svg << "<text x=\"" << (ox + w / 2) << "\" y=\"" << (oy + 22)
        << "\" text-anchor=\"middle\" font-size=\"15\" font-weight=\"600\" font-family=\"" << font
        << "\" fill=\"#222\">" << xml_escape(title) << "</text>\n";

    std::vector<double> xt, yt;
    nice_ticks(xmin, xmax, xt);
    nice_ticks(ymin, ymax, yt);

    for (double gv : yt) {
        const double yy = py + ph - (gv - ymin) / (ymax - ymin) * ph;
        svg << "<line x1=\"" << px << "\" y1=\"" << yy << "\" x2=\"" << (px + pw) << "\" y2=\"" << yy
            << "\" stroke=\"#eeeeee\"/>\n";
        svg << "<text x=\"" << (px - 8) << "\" y=\"" << (yy + 4)
            << "\" text-anchor=\"end\" font-size=\"11\" font-family=\"" << font << "\" fill=\"#555\">"
            << rs41::fmt_num(gv, tick_decimals(ymin, ymax)) << "</text>\n";
    }
    for (double gv : xt) {
        const double xx = px + (gv - xmin) / (xmax - xmin) * pw;
        svg << "<line x1=\"" << xx << "\" y1=\"" << py << "\" x2=\"" << xx << "\" y2=\"" << (py + ph)
            << "\" stroke=\"#eeeeee\"/>\n";
        const std::string lab = x_is_time ? fmt_hms_utc(gv) : rs41::fmt_num(gv, tick_decimals(xmin, xmax));
        svg << "<text x=\"" << xx << "\" y=\"" << (py + ph + 18)
            << "\" text-anchor=\"middle\" font-size=\"11\" font-family=\"" << font
            << "\" fill=\"#555\">" << xml_escape(lab) << "</text>\n";
    }
    svg << "<rect x=\"" << px << "\" y=\"" << py << "\" width=\"" << pw << "\" height=\"" << ph
        << "\" fill=\"none\" stroke=\"#444\"/>\n";

    svg << "<text x=\"" << (ox + w / 2) << "\" y=\"" << (oy + h - 12)
        << "\" text-anchor=\"middle\" font-size=\"12\" font-family=\"" << font << "\" fill=\"#333\">"
        << xml_escape(xlabel) << "</text>\n";
    svg << "<text x=\"" << (ox + 16) << "\" y=\"" << (oy + h / 2)
        << "\" text-anchor=\"middle\" font-size=\"12\" font-family=\"" << font
        << "\" fill=\"#333\" transform=\"rotate(-90 " << (ox + 16) << " " << (oy + h / 2) << ")\">"
        << xml_escape(ylabel) << "</text>\n";

    svg << "<clipPath id=\"clip_" << clip_id << "\"><rect x=\"" << px << "\" y=\"" << py
        << "\" width=\"" << pw << "\" height=\"" << ph << "\"/></clipPath>\n";
    svg << "<g clip-path=\"url(#clip_" << clip_id << ")\">\n";
    if (split) {
        svg << svg_polyline(ascent, px, py, pw, ph, xmin, xmax, ymin, ymax, "#1f4e8c", 2.0);
        svg << svg_polyline(descent, px, py, pw, ph, xmin, xmax, ymin, ymax, "#d35400", 2.0);
    } else {
        Series both = ascent;
        both.x.insert(both.x.end(), descent.x.begin(), descent.x.end());
        both.y.insert(both.y.end(), descent.y.begin(), descent.y.end());
        svg << svg_polyline(both, px, py, pw, ph, xmin, xmax, ymin, ymax, "#1f4e8c", 2.0);
    }
    svg << "</g>\n";

    if (split) {
        const double lx = px + 10, ly = py + 14;
        svg << "<rect x=\"" << lx << "\" y=\"" << (ly - 8) << "\" width=\"10\" height=\"3\" fill=\"#1f4e8c\"/>\n";
        svg << "<text x=\"" << (lx + 16) << "\" y=\"" << (ly - 1) << "\" font-size=\"11\" font-family=\""
            << font << "\" fill=\"#333\">ascent / 상승</text>\n";
        svg << "<rect x=\"" << (lx + 110) << "\" y=\"" << (ly - 8) << "\" width=\"10\" height=\"3\" fill=\"#d35400\"/>\n";
        svg << "<text x=\"" << (lx + 126) << "\" y=\"" << (ly - 1) << "\" font-size=\"11\" font-family=\""
            << font << "\" fill=\"#333\">descent / 하강</text>\n";
    }
}

std::string default_out_path(const std::string& input, const std::string& suffix) {
    std::string base = input;
    const auto slash = base.find_last_of("/\\");
    if (slash != std::string::npos) base = base.substr(slash + 1);
    const auto dot = base.find_last_of('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    return base + suffix;
}

bool write_svg(const std::string& path, const std::vector<Telemetry>& rows, bool split,
               const std::string& title_extra) {
    const size_t ib = burst_index(rows);
    Series t_up, t_dn, h_up, h_dn;
    collect_profile(rows, true, true, false, ib, t_up);
    collect_profile(rows, true, false, true, ib, t_dn);
    collect_profile(rows, false, true, false, ib, h_up);
    collect_profile(rows, false, false, true, ib, h_dn);

    double ymin = 1e99, ymax = -1e99;
    auto accy = [&](const Series& s) {
        for (double y : s.y) {
            ymin = std::min(ymin, y);
            ymax = std::max(ymax, y);
        }
    };
    accy(t_up);
    accy(t_dn);
    accy(h_up);
    accy(h_dn);
    if (ymin > ymax) {
        ymin = 0;
        ymax = 1000;
    }
    const double raw_ymin = ymin;
    nice_range(ymin, ymax, 0.04);
    if (raw_ymin >= 0.0 && ymin < 0.0) ymin = 0.0;  // 고도가 모두 양수면 0 아래로 늘리지 않음

    const double W = 1200, H = 640, margin = 20, gap = 16;
    const double pw = (W - margin * 2 - gap) / 2.0;
    const double ph = H - margin * 2 - 36;

    std::ostringstream svg;
    svg << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    svg << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << W << "\" height=\"" << H
        << "\" viewBox=\"0 0 " << W << " " << H << "\">\n";
    svg << "<rect width=\"100%\" height=\"100%\" fill=\"#f7f7f4\"/>\n";
    const char* font =
        "'Malgun Gothic','맑은 고딕','Noto Sans CJK KR','Noto Sans KR',"
        "'Apple SD Gothic Neo','Segoe UI',sans-serif";
    const std::string serial = first_nonempty_serial(rows);
    std::string head = "RS41 profile / 고도 프로파일";
    if (serial != "-") head += "  —  " + serial;
    if (!title_extra.empty()) head += "  (" + title_extra + ")";
    svg << "<text x=\"" << (W / 2) << "\" y=\"24\" text-anchor=\"middle\" font-size=\"18\" "
        << "font-weight=\"700\" font-family=\"" << font << "\" fill=\"#111\">" << xml_escape(head)
        << "</text>\n";

    write_panel(svg, margin, 40, pw, ph, "Altitude vs Temperature / 고도-온도",
                "Temperature (°C) / 온도", "Altitude (m) / 고도", t_up, t_dn, split, ymin, ymax);
    write_panel(svg, margin + pw + gap, 40, pw, ph, "Altitude vs Humidity / 고도-습도",
                "Relative humidity (%) / 상대습도", "Altitude (m) / 고도", h_up, h_dn, split, ymin,
                ymax);
    svg << "</svg>\n";

    std::ofstream out(path);
    if (!out) return false;
    out << svg.str();
    return true;
}

void ascii_plot(const std::vector<Telemetry>& rows, bool temp, size_t ib, bool split) {
    Series up, dn;
    collect_profile(rows, temp, true, false, ib, up);
    collect_profile(rows, temp, false, true, ib, dn);
    Series all = up;
    all.x.insert(all.x.end(), dn.x.begin(), dn.x.end());
    all.y.insert(all.y.end(), dn.y.begin(), dn.y.end());
    if (all.x.empty()) {
        std::cout << "(그릴 데이터가 없습니다)\n";
        return;
    }
    const int W = 56, H = 18;
    double xmin, xmax, ymin, ymax;
    minmax(all.x, xmin, xmax);
    minmax(all.y, ymin, ymax);
    nice_range(xmin, xmax);
    nice_range(ymin, ymax, 0.04);
    std::vector<std::string> grid(H, std::string(W, ' '));
    auto plot = [&](const Series& s, char ch) {
        for (size_t i = 0; i < s.x.size(); ++i) {
            int cx = static_cast<int>((s.x[i] - xmin) / (xmax - xmin) * (W - 1));
            int cy = static_cast<int>((s.y[i] - ymin) / (ymax - ymin) * (H - 1));
            cx = std::max(0, std::min(W - 1, cx));
            cy = std::max(0, std::min(H - 1, cy));
            grid[H - 1 - cy][static_cast<size_t>(cx)] = ch;
        }
    };
    if (split) {
        plot(up, '+');
        plot(dn, 'o');
    } else {
        plot(all, '*');
    }
    std::cout << (temp ? "고도-온도" : "고도-습도") << "  (Y=" << rs41::fmt_num(ymax, 0) << " .. "
              << rs41::fmt_num(ymin, 0) << " m, X=" << rs41::fmt_num(xmin, 1) << " .. "
              << rs41::fmt_num(xmax, 1) << (temp ? " °C" : " %") << ")\n";
    std::cout << "  +" << std::string(W, '-') << "+\n";
    for (const auto& row : grid) {
        std::cout << "  |" << row << "|\n";
    }
    std::cout << "  +" << std::string(W, '-') << "+\n";
    if (split) std::cout << "    + 상승   o 하강\n";
}

int run_gnuplot(const std::string& dat_path, const std::string& out_png, const std::string& out_svg,
                bool split) {
    const char* gp = "gnuplot";
    std::string cmd = std::string(gp) + " -e " + "\"";
    // Write a script file instead, safer.
    const std::string script = dat_path + ".gp";
    std::ofstream s(script);
    if (!s) return 1;
    s << "set datafile separator ','\n";
    s << "set grid\n";
    s << "set key top left\n";
    s << "set ylabel 'Altitude (m)'\n";
    s << "set terminal pngcairo size 1200,640 font 'sans,11'\n";
    s << "set output '" << out_png << "'\n";
    s << "set multiplot layout 1,2 title 'RS41 profile'\n";
    s << "set xlabel 'Temperature (C)'\n";
    if (split) {
        s << "plot '" << dat_path << "' using 1:3 with lines lc rgb '#1f4e8c' title 'ascent', "
          << "'" << dat_path << "' using 1:4 with lines lc rgb '#d35400' title 'descent'\n";
    } else {
        s << "plot '" << dat_path << "' using 1:3 with lines lc rgb '#1f4e8c' title 'temp'\n";
    }
    s << "set xlabel 'Humidity (%)'\n";
    if (split) {
        s << "plot '" << dat_path << "' using 2:3 with lines lc rgb '#1f4e8c' title 'ascent', "
          << "'" << dat_path << "' using 2:4 with lines lc rgb '#d35400' title 'descent'\n";
    } else {
        s << "plot '" << dat_path << "' using 2:3 with lines lc rgb '#1f4e8c' title 'humidity'\n";
    }
    s << "unset multiplot\n";
    s << "set terminal svg size 1200,640\n";
    s << "set output '" << out_svg << "'\n";
    s << "set multiplot layout 1,2 title 'RS41 profile'\n";
    s << "set xlabel 'Temperature (C)'\n";
    if (split) {
        s << "plot '" << dat_path << "' using 1:3 with lines lc rgb '#1f4e8c' title 'ascent', "
          << "'" << dat_path << "' using 1:4 with lines lc rgb '#d35400' title 'descent'\n";
    } else {
        s << "plot '" << dat_path << "' using 1:3 with lines lc rgb '#1f4e8c' title 'temp'\n";
    }
    s << "set xlabel 'Humidity (%)'\n";
    if (split) {
        s << "plot '" << dat_path << "' using 2:3 with lines lc rgb '#1f4e8c' title 'ascent', "
          << "'" << dat_path << "' using 2:4 with lines lc rgb '#d35400' title 'descent'\n";
    } else {
        s << "plot '" << dat_path << "' using 2:3 with lines lc rgb '#1f4e8c' title 'humidity'\n";
    }
    s << "unset multiplot\n";
    s.close();
    cmd = std::string("gnuplot \"") + script + "\"";
    return std::system(cmd.c_str());
}

void write_gnuplot_dat(const std::string& path, const std::vector<Telemetry>& rows, size_t ib) {
    std::ofstream out(path);
    out << "temp,rh,alt_ascent,alt_descent\n";
    for (size_t i = 0; i < rows.size(); ++i) {
        if (!rs41::valid_alt(rows[i].alt)) continue;
        const bool up = i <= ib;
        const std::string t = rs41::valid_temp(rows[i].temp) ? rs41::fmt_num(rows[i].temp, 3) : "";
        const std::string h =
            rs41::valid_humidity(rows[i].humidity) ? rs41::fmt_num(rows[i].humidity, 3) : "";
        if (t.empty() && h.empty()) continue;
        out << t << "," << h << ",";
        if (up) out << rs41::fmt_num(rows[i].alt, 2) << ",\n";
        else out << "," << rs41::fmt_num(rows[i].alt, 2) << "\n";
    }
}


void series_to_xy(const rs41::XdataFieldSeries& s, bool vs_alt, bool want_down,
                  Series& out) {
    for (size_t i = 0; i < s.values.size(); ++i) {
        const bool down = i < s.descent.size() && s.descent[i];
        if (want_down != down) continue;
        if (vs_alt) {
            if (!rs41::valid_alt(s.alts[i]) || !std::isfinite(s.values[i])) continue;
            out.x.push_back(s.values[i]);
            out.y.push_back(s.alts[i]);
        } else {
            if (!std::isfinite(s.times[i]) || !std::isfinite(s.values[i])) continue;
            out.x.push_back(s.times[i]);
            out.y.push_back(s.values[i]);
        }
    }
}

std::string field_label(const rs41::XdataFieldSeries& s) {
    std::string lab = s.name;
    if (!s.unit.empty()) lab += " (" + s.unit + ")";
    return lab;
}

void ascii_xdata_plot(const rs41::XdataFieldSeries& s, bool vs_alt) {
    Series up, dn;
    series_to_xy(s, vs_alt, false, up);
    series_to_xy(s, vs_alt, true, dn);
    Series all = up;
    all.x.insert(all.x.end(), dn.x.begin(), dn.x.end());
    all.y.insert(all.y.end(), dn.y.begin(), dn.y.end());
    const std::string lab = field_label(s);
    if (all.x.empty()) {
        std::cout << "XDATA " << lab << "  (그릴 데이터가 없습니다)\n";
        return;
    }
    const int W = 56, H = 18;
    double xmin, xmax, ymin, ymax;
    minmax(all.x, xmin, xmax);
    minmax(all.y, ymin, ymax);
    nice_range(xmin, xmax);
    nice_range(ymin, ymax, 0.08);
    std::vector<std::string> grid(H, std::string(W, ' '));
    auto plot = [&](const Series& ser, char ch) {
        for (size_t i = 0; i < ser.x.size(); ++i) {
            int cx = static_cast<int>((ser.x[i] - xmin) / (xmax - xmin) * (W - 1));
            int cy = static_cast<int>((ser.y[i] - ymin) / (ymax - ymin) * (H - 1));
            cx = std::max(0, std::min(W - 1, cx));
            cy = std::max(0, std::min(H - 1, cy));
            grid[H - 1 - cy][static_cast<size_t>(cx)] = ch;
        }
    };
    plot(up, '+');
    plot(dn, 'o');
    if (vs_alt) {
        std::cout << "XDATA 고도–" << lab << "  (Y=" << rs41::fmt_num(ymax, 0) << " .. "
                  << rs41::fmt_num(ymin, 0) << " m, X=" << rs41::fmt_num(xmin, s.precision)
                  << " .. " << rs41::fmt_num(xmax, s.precision);
        if (!s.unit.empty()) std::cout << " " << s.unit;
        std::cout << ")\n";
    } else {
        std::cout << "XDATA 시간–" << lab << "  (Y=" << rs41::fmt_num(ymin, s.precision) << " .. "
                  << rs41::fmt_num(ymax, s.precision);
        if (!s.unit.empty()) std::cout << " " << s.unit;
        std::cout << ", X=" << fmt_hms_utc(xmin) << " .. " << fmt_hms_utc(xmax) << " UTC)\n";
    }
    std::cout << "  +" << std::string(W, '-') << "+\n";
    for (const auto& row : grid) std::cout << "  |" << row << "|\n";
    std::cout << "  +" << std::string(W, '-') << "+\n";
    std::cout << "    + 상승   o 하강    " << s.id_key << "\n";
}

bool write_xdata_svg(const std::string& path, const std::vector<rs41::XdataFieldSeries>& series,
                     const std::string& serial, bool raw_fallback) {
    if (series.empty()) return false;
    const double W = 1200, margin = 20, gap = 16, header = 52, ph = 280;
    const double pw = (W - margin * 2 - gap) / 2.0;
    const int n = static_cast<int>(series.size());
    const double H = header + n * ph + (n - 1) * gap + margin;
    std::ostringstream svg;
    svg << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    svg << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << W << "\" height=\"" << H
        << "\" viewBox=\"0 0 " << W << " " << H << "\">\n";
    svg << "<rect width=\"100%\" height=\"100%\" fill=\"#f7f7f4\"/>\n";
    std::string head = raw_fallback ? "XDATA (미변환 원시 값)" : "XDATA (변환값)";
    if (!serial.empty() && serial != "-") head += "  —  " + serial;
    const char* font =
        "'Malgun Gothic','맑은 고딕','Noto Sans CJK KR','Noto Sans KR',"
        "'Apple SD Gothic Neo','Segoe UI',sans-serif";
    svg << "<text x=\"" << (W / 2) << "\" y=\"28\" text-anchor=\"middle\" font-size=\"18\" "
        << "font-weight=\"700\" font-family=\"" << font << "\" fill=\"#111\">" << xml_escape(head)
        << "</text>\n";

    for (int i = 0; i < n; ++i) {
        const auto& s = series[static_cast<size_t>(i)];
        Series a_up, a_dn, t_up, t_dn;
        series_to_xy(s, true, false, a_up);
        series_to_xy(s, true, true, a_dn);
        series_to_xy(s, false, false, t_up);
        series_to_xy(s, false, true, t_dn);
        const double oy = header + i * (ph + gap);
        const std::string lab = field_label(s);
        // 왼쪽: 값 vs 고도 (X=값, Y=고도)
        double ymin = 1e99, ymax = -1e99;
        auto accy = [&](const Series& ser) {
            for (double y : ser.y) {
                ymin = std::min(ymin, y);
                ymax = std::max(ymax, y);
            }
        };
        accy(a_up);
        accy(a_dn);
        if (ymin <= ymax && rs41::valid_alt(ymin)) {
            const double raw_ymin = ymin;
            nice_range(ymin, ymax, 0.04);
            if (raw_ymin >= 0.0 && ymin < 0.0) ymin = 0.0;
        } else {
            ymin = 0;
            ymax = -1;  // auto (no alt points)
        }
        write_panel(svg, margin, oy, pw, ph, "고도 – " + lab, lab, "고도 (m)", a_up, a_dn, true,
                    ymin, ymax, false);
        // 오른쪽: 시간 vs 값 (X=시간, Y=값)
        write_panel(svg, margin + pw + gap, oy, pw, ph, "시간 – " + lab, "시각 (UTC)", lab, t_up,
                    t_dn, true, 0, -1, true);
    }
    svg << "</svg>\n";
    std::ofstream out(path);
    if (!out) return false;
    out << svg.str();
    return true;
}

bool write_xdata_dump(const std::string& path, const std::vector<Telemetry>& rows) {
    std::ostream* os = &std::cout;
    std::ofstream file;
    const bool to_file = !path.empty() && path != "-";
    if (to_file) {
        file.open(path);
        if (!file) return false;
        os = &file;
    }
    *os << "timestamp,frame,alt,instrument_id,module,instrument_name,raw_hex,decoded,"
           "eg_count,eg_battery_v,eg_internal_temp_c,eg_voltage_v,eg_sensor_temp_c,eg_gas_ppb,eg_reserved\n";
    int n = 0;
    for (const auto& r : rows) {
        auto blocks = rs41::parse_xdata(r.aux_data);
        const auto mods = rs41::assign_eg_modules(blocks);
        std::map<std::string, int> hex_mod;
        for (const auto& m : mods) {
            if (m.has && !m.hex.empty()) hex_mod[m.hex] = m.index;
        }
        for (const auto& b : blocks) {
            int module = 0;
            if (b.has_id && b.id == 0x4C) {
                auto it = hex_mod.find(b.hex);
                if (it != hex_mod.end()) module = it->second;
            }
            *os << rs41::csv_escape(r.timestamp) << ","
                << r.frame << ","
                << rs41::fmt_num(r.alt, 1, "") << ","
                << (b.has_id ? rs41::format_id_hex(b.id) : "") << ","
                << (module > 0 ? std::to_string(module) : "") << ","
                << rs41::csv_escape(b.instrument_name) << ","
                << rs41::csv_escape(b.hex) << ","
                << rs41::csv_escape(b.decoded);
            if (b.has_id && b.id == 0x4C) {
                const auto e = rs41::parse_eg_xdata(b.hex);
                if (e.ok) {
                    *os << "," << e.count
                        << "," << rs41::fmt_num(e.battery_v, 2)
                        << "," << rs41::fmt_num(e.internal_temp_c, 2)
                        << "," << rs41::fmt_num(e.voltage_v, 6)
                        << "," << rs41::fmt_num(e.sensor_temp_c, 2)
                        << "," << rs41::fmt_num(e.gas_ppb, 1)
                        << "," << rs41::csv_escape(e.reserved);
                } else {
                    *os << ",,,,,,,";
                }
            } else {
                *os << ",,,,,,,";
            }
            *os << "\n";
            ++n;
        }
    }
    if (to_file) {
        std::cout << "XDATA 덤프: " << path << " (" << n << "개 블록)\n";
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    setup_utf8_console();

    std::string input, out_svg, xdata_path, export_csv;
    bool show = false, split = true, use_gnuplot = false, extra_cols = true;
    bool xdata_requested = false, xdata_plot = true, raw_xdata_plot = false;
    bool xdata_path_set = false;
    std::string xdata_field;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto need = [&](const char* opt) -> std::string {
            if (i + 1 >= argc) {
                std::cerr << opt << " 에 값이 필요합니다.\n";
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "-h" || a == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (a == "-o" || a == "--out") {
            out_svg = need(a.c_str());
        } else if (a == "--show") {
            show = true;
        } else if (a == "--no-split") {
            split = false;
        } else if (a == "--gnuplot") {
            use_gnuplot = true;
        } else if (a == "--xdata") {
            xdata_requested = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                xdata_path = argv[++i];
                xdata_path_set = true;
            }
        } else if (a == "--no-eg-plot" || a == "--no-xdata-plot") {
            xdata_plot = false;
        } else if (a == "--raw-xdata-plot") {
            raw_xdata_plot = true;
        } else if (a == "--xdata-field") {
            xdata_field = need("--xdata-field");
        } else if (a == "--no-extra-cols") {
            extra_cols = false;
        } else if (a == "--export-csv") {
            export_csv = need(a.c_str());
        } else if (!a.empty() && a[0] == '-') {
            std::cerr << "알 수 없는 옵션: " << a << "\n";
            print_usage(argv[0]);
            return 2;
        } else if (input.empty()) {
            input = a;
        } else {
            std::cerr << "입력 파일이 둘 이상입니다.\n";
            return 2;
        }
    }

    if (input.empty()) {
        print_usage(argv[0]);
        return 2;
    }

    LoadResult loaded;
    try {
        loaded = load_csv(input);
    } catch (const std::exception& e) {
        std::cerr << "오류: " << e.what() << "\n";
        return 1;
    }

    print_summary(loaded.rows, input, loaded.format_name);
    if (loaded.skipped) {
        std::cout << "(건너뛴 줄: " << loaded.skipped << ")\n";
    }
    if (loaded.rows.empty()) return 1;

    if (out_svg.empty()) out_svg = default_out_path(input, "_profile.svg");
    if (write_svg(out_svg, loaded.rows, split, loaded.format_name)) {
        std::cout << "그래프 저장: " << out_svg << "\n";
    } else {
        std::cerr << "SVG 를 저장하지 못했습니다: " << out_svg << "\n";
    }
    auto decoded_series = rs41::collect_decoded_series(loaded.rows);
    auto raw_series = rs41::collect_raw_series(loaded.rows);
    if (xdata_plot) {
        std::vector<rs41::XdataFieldSeries> plot_series = decoded_series;
        bool used_raw = false;
        if (plot_series.empty() && !raw_series.empty()) {
            plot_series = raw_series;
            used_raw = true;
        } else if (raw_xdata_plot && !raw_series.empty()) {
            plot_series.insert(plot_series.end(), raw_series.begin(), raw_series.end());
            used_raw = true;
        }
        if (!plot_series.empty()) {
            std::string xd_path = out_svg;
            const auto dot = xd_path.find_last_of('.');
            if (dot != std::string::npos) xd_path = xd_path.substr(0, dot);
            xd_path += "_xdata.svg";
            const std::string serial = first_nonempty_serial(loaded.rows);
            if (write_xdata_svg(xd_path, plot_series, serial, used_raw && decoded_series.empty())) {
                std::cout << "XDATA 그래프 저장: " << xd_path << "\n";
            }
        }
    }

    if (!xdata_field.empty()) {
        std::vector<rs41::XdataFieldSeries> all = decoded_series;
        all.insert(all.end(), raw_series.begin(), raw_series.end());
        const auto* s = rs41::find_series(all, xdata_field);
        if (!s) {
            std::cerr << "알 수 없는 XDATA 필드: " << xdata_field << "\n";
            if (all.empty()) {
                std::cerr << "이 로그에는 그릴 수 있는 XDATA 변환값이 없습니다.\n";
            } else {
                std::cerr << "사용 가능한 필드:\n";
                for (const auto& f : all) {
                    std::cerr << "  " << f.id_key << "  (" << f.name;
                    if (!f.unit.empty()) std::cerr << ", " << f.unit;
                    std::cerr << ")\n";
                }
            }
            return 2;
        }
        ascii_xdata_plot(*s, true);
        ascii_xdata_plot(*s, false);
    }

    if (show) {
        const size_t ib = burst_index(loaded.rows);
        ascii_plot(loaded.rows, true, ib, split);
        ascii_plot(loaded.rows, false, ib, split);
    }

    if (use_gnuplot) {
        const std::string dat = out_svg + ".dat";
        write_gnuplot_dat(dat, loaded.rows, burst_index(loaded.rows));
        std::string png = out_svg;
        const auto dot = png.find_last_of('.');
        if (dot != std::string::npos) png = png.substr(0, dot);
        const std::string gp_svg = png + "_gnuplot.svg";
        png += "_gnuplot.png";
        const int rc = run_gnuplot(dat, png, gp_svg, split);
        if (rc == 0) std::cout << "gnuplot 출력: " << png << " , " << gp_svg << "\n";
        else std::cerr << "gnuplot 실행에 실패했습니다(설치되어 있는지 확인하세요).\n";
    }

    if (xdata_requested) {
        if (!xdata_path_set) xdata_path = default_out_path(input, "_xdata.csv");
        if (!write_xdata_dump(xdata_path, loaded.rows)) {
            std::cerr << "XDATA 덤프를 저장하지 못했습니다: " << xdata_path << "\n";
        }
    }

    if (!export_csv.empty()) {
        std::ofstream out(export_csv);
        if (!out) {
            std::cerr << "CSV 를 저장하지 못했습니다: " << export_csv << "\n";
        } else {
            out << rs41::csv_header_line(extra_cols);
            for (const auto& r : loaded.rows) out << rs41::telemetry_to_csv_line(r, extra_cols);
            std::cout << "정규화 CSV 저장: " << export_csv << "\n";
        }
    }
    return 0;
}
