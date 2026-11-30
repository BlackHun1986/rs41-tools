// rs41_web.cpp
// Raspberry Pi (또는 Linux) 에서 동작하는 RS41 웹 뷰어.
// 유선 LAN 의 PC 브라우저에서 http://<pi-ip>:8080 으로 연다.
// 데이터: 수신기의 일별 CSV 및/또는 rs41_receiver_pi 의 UDP JSON.
// 정적 UI 는 CDN 없이 web/ 또는 내장 리소스로 제공한다.

#include "rs41_common.hpp"
#include "rs41_control.hpp"
#include "rs41_csv.hpp"
#include "rs41_rx_runtime.hpp"
#include "rs41_flight.hpp"
#include "gruan_corr.hpp"
#include "xdata.hpp"

// 열린 페이지마다 /api/stream(SSE) 이 작업 스레드 하나를 최대 10 분 붙잡는다.
// 4 개면 휴대폰·PC·태블릿을 함께 열었을 때 API 요청이 막히므로 넉넉히 둔다.
#ifndef CPPHTTPLIB_THREAD_POOL_COUNT
#define CPPHTTPLIB_THREAD_POOL_COUNT 16
#endif
#include "httplib.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>
#include <deque>
#include <atomic>
#include <cstdio>

#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using rs41rx::Logger;
using rs41rx::g_stop;

static std::string json_escape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    o += buf;
                } else {
                    o += static_cast<char>(c);
                }
        }
    }
    return o;
}

static std::string json_num(double v, int prec) {
    if (!std::isfinite(v)) return "null";
    return rs41::fmt_num(v, prec);
}

static std::string json_int(int v, int invalid = -1) {
    if (v == invalid) return "null";
    return std::to_string(v);
}

static std::string eg_module_json(const rs41::EgModule& m, int index) {
    std::ostringstream o;
    o << "{\"index\":" << index
      << ",\"has\":" << (m.has ? "true" : "false")
      << ",\"daisy_index\":" << (m.daisy_index >= 0 ? std::to_string(m.daisy_index) : "null")
      << ",\"count\":" << (m.count >= 0 ? std::to_string(m.count) : "null")
      << ",\"battery_v\":" << json_num(m.battery_v, 2)
      << ",\"internal_temp_c\":" << json_num(m.internal_temp_c, 2)
      << ",\"voltage_v\":" << json_num(m.voltage_v, 6)
      << ",\"gas_ppb\":" << json_num(m.gas_ppb, 1)
      << ",\"sensor_temp_c\":" << json_num(m.sensor_temp_c, 2)
      << ",\"reserved\":\"" << json_escape(m.reserved) << "\""
      << ",\"hex\":\"" << json_escape(m.hex) << "\"}";
    return o.str();
}

static std::string eg_modules_json(const rs41::Telemetry& t) {
    std::ostringstream o;
    o << "[";
    for (int i = 0; i < rs41::kEgModuleCount; ++i) {
        if (i) o << ",";
        o << eg_module_json(t.eg[static_cast<size_t>(i)], i + 1);
    }
    o << "]";
    return o.str();
}

static const rs41::EgModule* first_eg_module(const rs41::Telemetry& t) {
    if (t.eg[0].has) return &t.eg[0];
    for (const auto& m : t.eg) {
        if (m.has) return &m;
    }
    return nullptr;
}

static std::string point_json(const rs41::Telemetry& t) {
    std::ostringstream o;
    o << "{\"timestamp\":\"" << json_escape(t.timestamp) << "\""
      << ",\"serial\":\"" << json_escape(t.serial) << "\""
      << ",\"frame\":" << json_int(t.frame)
      << ",\"lat\":" << json_num(t.lat, 5)
      << ",\"lon\":" << json_num(t.lon, 5)
      << ",\"alt\":" << json_num(t.alt, 1)
      << ",\"temp\":" << json_num(t.temp, 1)
      << ",\"humidity\":" << json_num(t.humidity, 1)
      << ",\"pressure\":" << json_num(t.pressure, 2)
      << ",\"snr\":" << json_num(t.snr, 1)
      << ",\"vel_v\":" << json_num(t.vel_v, 1)
      << ",\"freq_mhz\":" << json_num(t.freq_mhz, 3)
      << ",\"gps_valid\":" << (t.gps_valid ? "true" : "false")
      << ",\"sats\":" << json_int(t.sats)
      << ",\"batt\":" << json_num(t.batt_v, 2);
    if (rs41gruan::global_config().enabled)
        o << ",\"t_corr\":" << json_num(t.t_corr, 2)
          << ",\"dt_rad\":" << json_num(t.dt_rad, 3)
          << ",\"rh_corr\":" << json_num(t.rh_corr, 1)
          << ",\"sun_el\":" << json_num(t.sun_el, 1);
    o << ",\"aux\":\"" << json_escape(t.aux_data) << "\""
      << ",\"xdata_ids\":\"" << json_escape(t.xdata_ids) << "\""
      << ",\"xdata_stale\":" << (t.xdata_stale ? "true" : "false")
      << ",\"xdata\":";
    {
        std::ostringstream xd;
        xd << "{";
        bool first = true;
        // 하위 호환: 평탄 키는 1번(또는 첫) EG 모듈 값
        if (const auto* m = first_eg_module(t)) {
            for (const auto& f : rs41::decoded_fields_for_hex(m->hex)) {
                if (!f.valid) continue;
                if (!first) xd << ",";
                first = false;
                xd << "\"" << json_escape(f.key) << "\":" << json_num(f.value, f.precision);
            }
        } else {
            for (const auto& b : rs41::parse_xdata(t.aux_data)) {
                if (!b.has_id || b.id == 0x4C) continue;
                for (const auto& f : rs41::decoded_fields_for_hex(b.hex)) {
                    if (!f.valid) continue;
                    if (!first) xd << ",";
                    first = false;
                    xd << "\"" << json_escape(f.key) << "\":" << json_num(f.value, f.precision);
                }
            }
        }
        xd << "}";
        o << xd.str();
    }
    o << ",\"eg_modules\":" << eg_modules_json(t);
    o << "}";
    return o.str();
}

// 휴대폰용 가벼운 점 JSON (?lite=1). UI 가 쓰는 값만 보낸다: 원시 헥스/aux/평탄 xdata 는 뺀다.
// eg_modules 는 길이 3 을 유지하고, 신호 없는 모듈은 null.
static std::string point_json_lite(const rs41::Telemetry& t) {
    std::ostringstream o;
    o << "{\"timestamp\":\"" << json_escape(t.timestamp) << "\""
      << ",\"frame\":" << json_int(t.frame)
      << ",\"lat\":" << json_num(t.lat, 5)
      << ",\"lon\":" << json_num(t.lon, 5)
      << ",\"alt\":" << json_num(t.alt, 1)
      << ",\"temp\":" << json_num(t.temp, 1)
      << ",\"humidity\":" << json_num(t.humidity, 1)
      << ",\"pressure\":" << json_num(t.pressure, 2)
      << ",\"gps_valid\":" << (t.gps_valid ? "true" : "false")
      << ",\"sats\":" << json_int(t.sats)
      << ",\"batt\":" << json_num(t.batt_v, 2);
    if (rs41gruan::global_config().enabled)
        o << ",\"t_corr\":" << json_num(t.t_corr, 2)
          << ",\"dt_rad\":" << json_num(t.dt_rad, 3)
          << ",\"rh_corr\":" << json_num(t.rh_corr, 1)
          << ",\"sun_el\":" << json_num(t.sun_el, 1);
    if (!t.xdata_ids.empty()) o << ",\"xdata_ids\":\"" << json_escape(t.xdata_ids) << "\"";
    if (t.xdata_stale) o << ",\"xstale\":1";
    bool any = false;
    for (const auto& m : t.eg) any = any || m.has;
    if (any) {
        o << ",\"eg_modules\":[";
        for (int i = 0; i < rs41::kEgModuleCount; ++i) {
            const auto& m = t.eg[static_cast<size_t>(i)];
            if (i) o << ",";
            if (!m.has) { o << "null"; continue; }
            o << "{\"has\":true"
              << ",\"daisy_index\":" << (m.daisy_index >= 0 ? std::to_string(m.daisy_index) : "null")
              << ",\"count\":" << (m.count >= 0 ? std::to_string(m.count) : "null")
              << ",\"battery_v\":" << json_num(m.battery_v, 2)
              << ",\"internal_temp_c\":" << json_num(m.internal_temp_c, 2)
              << ",\"voltage_v\":" << json_num(m.voltage_v, 6)
              << ",\"gas_ppb\":" << json_num(m.gas_ppb, 1)
              << ",\"sensor_temp_c\":" << json_num(m.sensor_temp_c, 2) << "}";
        }
        o << "]";
    }
    o << "}";
    return o.str();
}

static void points_json(std::ostringstream& o, const std::vector<rs41::Telemetry>& rows, size_t from, bool lite) {
    o << "[";
    for (size_t i = from; i < rows.size(); ++i) {
        if (i > from) o << ",";
        o << (lite ? point_json_lite(rows[i]) : point_json(rows[i]));
    }
    o << "]";
}

static std::string xdata_fields_json(const std::vector<rs41::Telemetry>& rows) {
    const auto series = rs41::collect_decoded_series(rows);
    std::ostringstream o;
    o << "[";
    bool first = true;
    for (const auto& s : series) {
        if (!first) o << ",";
        first = false;
        o << "{\"key\":\"" << json_escape(s.key) << "\""
          << ",\"id_key\":\"" << json_escape(s.id_key) << "\""
          << ",\"name\":\"" << json_escape(s.name) << "\""
          << ",\"unit\":\"" << json_escape(s.unit) << "\""
          << ",\"id\":\"" << json_escape(rs41::format_id_hex(s.instrument_id)) << "\""
          << ",\"module\":" << s.module
          << ",\"precision\":" << s.precision
          << ",\"points\":" << s.values.size() << "}";
    }
    o << "]";
    return o.str();
}

static std::string xdata_latest_json(const std::vector<rs41::Telemetry>& rows) {
    std::map<uint8_t, rs41::XdataBlock> last;
    std::vector<rs41::XdataBlock> unknown;
    rs41::Telemetry last_eg;
    bool have_eg = false;
    for (const auto& r : rows) {
        for (const auto& b : rs41::parse_xdata(r.aux_data)) {
            if (b.has_id && b.id == 0x4C) continue;
            if (b.has_id) last[b.id] = b;
            else unknown.push_back(b);
        }
        for (int i = 0; i < rs41::kEgModuleCount; ++i) {
            if (r.eg[static_cast<size_t>(i)].has) {
                last_eg.eg[static_cast<size_t>(i)] = r.eg[static_cast<size_t>(i)];
                have_eg = true;
            }
        }
    }
    std::ostringstream o;
    o << "[";
    bool first = true;
    auto emit = [&](const rs41::XdataBlock& b, int module = 0) {
        if (!first) o << ",";
        first = false;
        o << "{\"id\":\"" << (b.has_id ? rs41::format_id_hex(b.id) : "")
          << "\",\"name\":\"" << json_escape(b.instrument_name)
          << "\",\"hex\":\"" << json_escape(b.hex)
          << "\",\"decoded\":\"" << json_escape(b.decoded) << "\""
          << ",\"module\":" << module << "}";
    };
    if (have_eg) {
        for (int i = 0; i < rs41::kEgModuleCount; ++i) {
            const auto& m = last_eg.eg[static_cast<size_t>(i)];
            if (!m.has) continue;
            rs41::XdataBlock b;
            b.has_id = true;
            b.id = 0x4C;
            b.hex = m.hex;
            b.instrument_name = "EG Radiosonde";
            b.decoded = rs41::format_eg_decoded(rs41::parse_eg_xdata(m.hex));
            b.module = i + 1;
            emit(b, i + 1);
        }
    }
    for (const auto& kv : last) emit(kv.second, 0);
    if (!unknown.empty()) emit(unknown.back(), 0);
    o << "]";
    return o.str();
}

static void fill_status_ptu(rs41::Telemetry& t, const std::vector<rs41::Telemetry>& rows,
                            size_t max_look = 30) {
    const size_t n = rows.size();
    for (size_t k = 0; k < max_look && k < n; ++k) {
        const auto& r = rows[n - 1 - k];
        if (!t.serial.empty() && !r.serial.empty() && r.serial != t.serial) continue;
        rs41::fill_missing_telemetry(t, r);
    }
}

static std::string status_from_rows(const std::vector<rs41::Telemetry>& rows,
                                    const std::string& source, bool live,
                                    const std::vector<rs41::Telemetry>* extra = nullptr) {
    rs41::Telemetry t;
    if (!rows.empty()) {
        t = rows.back();
        // 온도/습도/기압/배터리/위성은 프레임마다 빠질 수 있으므로(PTU 보정 전, CRC 오류 등)
        // 같은 존데의 최근 프레임 값으로 채운다. 위치/고도/GPS 상태는 마지막 프레임 그대로.
        fill_status_ptu(t, rows, 16);
        if (extra) fill_status_ptu(t, *extra, 40);
    }
    std::ostringstream o;
    o << "{\"serial\":\"" << json_escape(t.serial) << "\""
      << ",\"freq_mhz\":" << json_num(t.freq_mhz, 3)
      << ",\"frame\":" << json_int(t.frame)
      << ",\"last_frame\":\"" << json_escape(t.timestamp) << "\""
      << ",\"snr\":" << json_num(t.snr, 1)
      << ",\"lat\":" << json_num(t.lat, 5)
      << ",\"lon\":" << json_num(t.lon, 5)
      << ",\"alt\":" << json_num(t.alt, 1)
      << ",\"temp\":" << json_num(t.temp, 1)
      << ",\"humidity\":" << json_num(t.humidity, 1)
      << ",\"pressure\":" << json_num(t.pressure, 2)
      << ",\"gps_valid\":" << (!rows.empty() && t.gps_valid ? "true" : "false")
      << ",\"sats\":" << json_int(t.sats)
      << ",\"batt\":" << json_num(t.batt_v, 2);
    if (rs41gruan::global_config().enabled)
        o << ",\"t_corr\":" << json_num(t.t_corr, 2)
          << ",\"dt_rad\":" << json_num(t.dt_rad, 3)
          << ",\"rh_corr\":" << json_num(t.rh_corr, 1)
          << ",\"sun_el\":" << json_num(t.sun_el, 1);
    o << ",\"has_data\":" << (rows.empty() ? "false" : "true")
      << ",\"source\":\"" << json_escape(source) << "\""
      << ",\"eg_modules\":" << eg_modules_json(t)
      << ",\"live\":" << (live ? "true" : "false")
      << "}";
    return o.str();
}

static std::string strip_nul(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (char c : s) if (c != '\0') o += c;
    return rs41::trim(o);
}

struct CachedCsv {
    fs::file_time_type mtime{};
    rs41::CsvLoad load;
    bool ok = false;
    size_t stale_rows = 0;  // 반복(이어 쓴) XDATA 로 표시한 행 수
};

class Store {
public:
    std::string output_dir;
    Logger* log = nullptr;

    std::vector<rs41::Telemetry> live;
    bool live_dirty = false;
    std::mutex mu;
    // 증분 조회(/api/flight?since=N) 용. 프레임 번호는 버퍼 시작부터의 누적 순번(base + 인덱스).
    // epoch 는 프로세스 시작 시각(ms)에서 시작해 버퍼를 비울 때마다 바뀐다 → 클라이언트가 전체 재로딩한다.
    uint64_t live_epoch = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::system_clock::now().time_since_epoch()).count());
    size_t live_base = 0;
    // 1 초 1 프레임 기준 약 2 일. 넘으면 가장 오래된 5% 를 버린다 (CSV 에는 남는다).
    static constexpr size_t kLiveMax = 172800;
    static constexpr size_t kLiveTrim = 8640;

    rs41::StaleXdataFilter live_stale;  // 라이브 프레임의 반복 XDATA 표시 (mu 로 보호)
    rs41gruan::Processor live_gruan;    // 라이브 프레임 GRUAN-style 보정 (mu 로 보호)

    std::map<std::string, std::shared_ptr<const CachedCsv>> cache;  // key = basename
    std::mutex csv_mu;  // HTTP 스레드 여러 개가 같이 쓴다

    void push_live(rs41::Telemetry t) {
        std::lock_guard<std::mutex> g(mu);
        if (!live.empty() && !t.serial.empty() && !live.back().serial.empty() &&
            t.serial != live.back().serial) {
            live.clear();
            live_base = 0;
            ++live_epoch;
        }
        // CSV 로 미리 채운 뒤 같은 프레임이 UDP 로 한 번 더 올 수 있다.
        if (!live.empty() && t.frame >= 0 && t.frame == live.back().frame && t.serial == live.back().serial &&
            t.timestamp == live.back().timestamp) {
            return;
        }
        live_stale.apply(t);
        if (rs41gruan::global_config().enabled) live_gruan.process(t);
        live.push_back(std::move(t));
        if (live.size() > kLiveMax) {
            live.erase(live.begin(), live.begin() + static_cast<std::ptrdiff_t>(kLiveTrim));
            live_base += kLiveTrim;
        }
        live_dirty = true;
    }

    bool has_live() {
        std::lock_guard<std::mutex> g(mu);
        return !live.empty();
    }

    std::vector<rs41::Telemetry> copy_live() {
        std::lock_guard<std::mutex> g(mu);
        return live;
    }

    // 웹 서비스가 재시작돼도 하루 기록이 사라지지 않게, 지금 쓰이고 있는 CSV(최근 10 분 안에 수정됨)로
    // 라이브 버퍼를 미리 채운다. 수신기는 같은 프레임을 CSV 와 UDP 로 동시에 내보낸다.
    size_t seed_live_from_csv(const std::string& csv_file) {
        const auto c = get_csv(csv_file);
        if (!c || c->load.rows.empty()) return 0;
        std::vector<rs41::Telemetry> rows;
        rows.reserve(c->load.rows.size());
        std::string serial;
        for (auto it = c->load.rows.rbegin(); it != c->load.rows.rend(); ++it) {
            if (rs41::parse_iso_unix(it->timestamp) && !it->serial.empty()) { serial = it->serial; break; }
        }
        for (const auto& r : c->load.rows) {
            if (!rs41::parse_iso_unix(r.timestamp)) continue;   // NUL 등으로 깨진 행
            if (!serial.empty() && r.serial != serial) continue;
            rows.push_back(r);
        }
        if (rows.size() > kLiveMax) rows.erase(rows.begin(), rows.end() - static_cast<std::ptrdiff_t>(kLiveMax));
        std::lock_guard<std::mutex> g(mu);
        if (!live.empty()) return 0;
        live = std::move(rows);
        live_stale.prime(live);
        live_gruan.reset();
        if (rs41gruan::global_config().enabled) for (auto& r : live) live_gruan.process(r);
        live_dirty = true;
        return live.size();
    }

    struct LiveInfo {
        size_t count = 0;      // 버퍼에 있는 프레임 수
        size_t total = 0;      // base + count (증분 커서)
        size_t base = 0;
        uint64_t epoch = 0;
        std::string serial;
    };

    LiveInfo live_info() {
        std::lock_guard<std::mutex> g(mu);
        LiveInfo i;
        i.count = live.size();
        i.base = live_base;
        i.total = live_base + live.size();
        i.epoch = live_epoch;
        if (!live.empty()) i.serial = live.back().serial;
        return i;
    }

    // 전체 스냅샷 + 커서 정보
    std::vector<rs41::Telemetry> snapshot_live(LiveInfo& info) {
        std::lock_guard<std::mutex> g(mu);
        info.count = live.size();
        info.base = live_base;
        info.total = live_base + live.size();
        info.epoch = live_epoch;
        if (!live.empty()) info.serial = live.back().serial;
        return live;
    }

    // since(누적 순번) 이후 프레임 + 상태 계산용 앞쪽 ctx 개. new_from = 반환 벡터에서 새 프레임 시작 위치.
    // since 가 범위 밖이면 reset=true (재시작/존데 변경/버퍼 정리).
    std::vector<rs41::Telemetry> tail_live(long long since, size_t ctx, LiveInfo& info, size_t& new_from,
                                           bool& reset) {
        std::lock_guard<std::mutex> g(mu);
        info.count = live.size();
        info.base = live_base;
        info.total = live_base + live.size();
        info.epoch = live_epoch;
        if (!live.empty()) info.serial = live.back().serial;
        reset = since < 0 || static_cast<size_t>(since) < live_base || static_cast<size_t>(since) > info.total;
        const size_t rel = reset ? live.size() : static_cast<size_t>(since) - live_base;
        const size_t start = rel > ctx ? rel - ctx : 0;
        new_from = rel - start;
        return std::vector<rs41::Telemetry>(live.begin() + static_cast<std::ptrdiff_t>(start), live.end());
    }

    std::vector<rs41::Telemetry> recent_live(size_t n) {
        std::lock_guard<std::mutex> g(mu);
        const size_t start = live.size() > n ? live.size() - n : 0;
        return std::vector<rs41::Telemetry>(live.begin() + static_cast<std::ptrdiff_t>(start), live.end());
    }

    bool take_dirty() {
        std::lock_guard<std::mutex> g(mu);
        const bool d = live_dirty;
        live_dirty = false;
        return d;
    }

    std::string safe_path(const std::string& file) const {
        if (file.empty() || file == "live") return "";
        const fs::path p(file);
        if (p.has_parent_path() || file.find("..") != std::string::npos) return "";
        const fs::path full = fs::path(output_dir) / p.filename();
        std::error_code ec;
        const auto canon = fs::weakly_canonical(full, ec);
        const auto root = fs::weakly_canonical(output_dir, ec);
        if (ec) return "";
        const std::string cs = canon.string(), rs = root.string();
        if (cs.size() < rs.size() || cs.compare(0, rs.size(), rs) != 0) return "";
        if (!fs::exists(canon) || !fs::is_regular_file(canon)) return "";
        return canon.string();
    }

    std::shared_ptr<const CachedCsv> get_csv(const std::string& basename) {
        const std::string path = safe_path(basename);
        if (path.empty()) return nullptr;
        std::error_code ec;
        const auto mt = fs::last_write_time(path, ec);
        std::lock_guard<std::mutex> g(csv_mu);
        auto it = cache.find(basename);
        if (it != cache.end() && it->second && it->second->ok && it->second->mtime == mt) return it->second;
        try {
            auto c = std::make_shared<CachedCsv>();
            c->load = rs41::load_radiosonde_csv(path);
            {
                // 옛 수신기가 이어 쓴 반복 XDATA 는 화면에서 뺀다 (파일은 건드리지 않음).
                rs41::StaleXdataFilter f;
                for (auto& r : c->load.rows) f.apply(r);
                c->stale_rows = f.stale_rows;
            }
            if (rs41gruan::global_config().enabled) rs41gruan::apply(c->load.rows);  // GRUAN-style 보정값을 따로 채운다 (원시값·파일은 그대로)
            c->mtime = mt;
            c->ok = true;
            cache[basename] = c;
            return c;
        } catch (const std::exception& e) {
            if (log) log->warn(std::string("CSV 읽기 실패: ") + e.what());
            return nullptr;
        }
    }

    struct FlightInfo {
        std::string file;
        std::string serial;
        std::string date;
        int frames = 0;
        std::string start;
        std::string end;
        std::string type;
        fs::file_time_type mtime{};
    };

    std::vector<FlightInfo> list_flights() {
        std::vector<FlightInfo> out;
        std::error_code ec;
        if (output_dir.empty() || !fs::is_directory(output_dir, ec)) return out;
        for (const auto& ent : fs::directory_iterator(output_dir, ec)) {
            if (ec || !ent.is_regular_file()) continue;
            const auto name = ent.path().filename().string();
            const auto ext = rs41::to_lower(ent.path().extension().string());
            if (ext != ".csv" && ext != ".log") continue;
            const auto c = get_csv(name);
            FlightInfo f;
            f.file = name;
            f.mtime = ent.last_write_time(ec);
            if (c && !c->load.rows.empty()) {
                const auto& rows = c->load.rows;
                f.frames = static_cast<int>(rows.size());
                // 전원이 갑자기 끊기면 CSV 에 NUL 바이트가 남을 수 있다. 목록에서는 NUL 을 지우고,
                // 비어 버린 값은 건너뛴다 (데이터 파일은 건드리지 않는다).
                // 행은 시각순으로 정렬돼 있고, 시각을 읽을 수 없는 행(NUL 과 붙은 행)은 맨 뒤로 간다.
                // 그래서 시작/끝은 시각을 읽을 수 있는 첫/마지막 행으로 정한다.
                for (const auto& r : rows) {
                    if (f.serial.empty()) f.serial = strip_nul(r.serial);
                    if (f.type.empty() && !r.type.empty()) f.type = strip_nul(r.type);
                    if (f.start.empty() && rs41::parse_iso_unix(r.timestamp)) f.start = strip_nul(r.timestamp);
                    if (!f.start.empty() && !f.serial.empty()) break;
                }
                for (auto it = rows.rbegin(); it != rows.rend() && f.end.empty(); ++it) {
                    if (rs41::parse_iso_unix(it->timestamp)) f.end = strip_nul(it->timestamp);
                }
                if (f.start.empty()) f.start = strip_nul(rows.front().timestamp);
                if (f.end.empty()) f.end = strip_nul(rows.back().timestamp);
                if (f.start.size() >= 10) f.date = f.start.substr(0, 10);
            }
            out.push_back(std::move(f));
        }
        std::sort(out.begin(), out.end(), [](const FlightInfo& a, const FlightInfo& b) {
            return a.mtime > b.mtime;
        });
        return out;
    }

    std::string newest_file() {
        const auto fl = list_flights();
        if (fl.empty()) return "";
        return fl.front().file;
    }
};

static std::string flight_payload(const std::string& file, const std::vector<rs41::Telemetry>& rows,
                                  const std::string& source, bool live, bool lite = false,
                                  const std::string& cursor = std::string()) {
    std::ostringstream o;
    o << "{\"ok\":true,\"file\":\"" << json_escape(file) << "\""
      << ",\"source\":\"" << json_escape(source) << "\""
      << cursor
      << ",\"gruan_display\":" << (rs41gruan::global_config().enabled && rs41gruan::global_config().display ? "true" : "false")
      << ",\"status\":" << status_from_rows(rows, source, live)
      << ",\"xdata\":" << xdata_latest_json(rows)
      << ",\"xdata_fields\":" << xdata_fields_json(rows)
      << ",\"points\":";
    // 매우 긴 로그도 샘플링하지 않고 전부 보낸다. 휴대폰은 lite=1 + since= 증분 조회를 쓴다.
    points_json(o, rows, 0, lite);
    o << "}";
    return o.str();
}

static std::string cursor_json(uint64_t epoch, size_t base, size_t total) {
    return ",\"epoch\":" + std::to_string(epoch) + ",\"base\":" + std::to_string(base) +
           ",\"total\":" + std::to_string(total);
}

// since 이후 프레임만. status 는 앞쪽 문맥 행까지 써서 전체 응답과 같은 값이 나오게 한다.
static std::string incremental_payload(const std::string& file, const std::vector<rs41::Telemetry>& rows,
                                       size_t new_from, const std::string& source, bool live, bool lite,
                                       long long since, uint64_t epoch, size_t base, size_t total) {
    std::ostringstream o;
    o << "{\"ok\":true,\"file\":\"" << json_escape(file) << "\""
      << ",\"source\":\"" << json_escape(source) << "\""
      << ",\"incremental\":true,\"reset\":false,\"since\":" << since
      << cursor_json(epoch, base, total)
      << ",\"gruan_display\":" << (rs41gruan::global_config().enabled && rs41gruan::global_config().display ? "true" : "false")
      << ",\"status\":" << status_from_rows(rows, source, live)
      << ",\"xdata\":" << xdata_latest_json(rows)
      << ",\"points\":";
    points_json(o, rows, new_from, lite);
    o << "}";
    return o.str();
}

static std::string reset_payload(const std::string& file, uint64_t epoch, size_t base, size_t total) {
    return "{\"ok\":true,\"file\":\"" + json_escape(file) + "\",\"incremental\":true,\"reset\":true" +
           cursor_json(epoch, base, total) + ",\"points\":[]}";
}

static std::string find_web_root(const std::string& cli) {
    if (!cli.empty() && fs::exists(fs::path(cli) / "index.html")) return cli;
    const char* cands[] = {"web", "../web", "/usr/local/share/rs41-tools/web",
                           "/usr/share/rs41-tools/web"};
    for (const char* c : cands) {
        if (fs::exists(fs::path(c) / "index.html")) return c;
    }
    return "";
}

#ifndef _WIN32
static void udp_listen_loop(int port, Store& store, Logger& log) {
    const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        log.error("UDP 수신 소켓을 만들 수 없습니다.");
        return;
    }
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        log.error("UDP 포트 " + std::to_string(port) + " 바인드 실패");
        close(fd);
        return;
    }
    log.info("UDP JSON 수신 대기 중 (: " + std::to_string(port) + ")");
    // 종료를 위해 짧은 타임아웃
    timeval tv{};
    tv.tv_sec = 0;
    tv.tv_usec = 300000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    char buf[8192];
    while (!g_stop) {
        const ssize_t n = recvfrom(fd, buf, sizeof(buf) - 1, 0, nullptr, nullptr);
        if (n <= 0) continue;
        buf[n] = 0;
        std::string line(buf, static_cast<size_t>(n));
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        const std::string t = rs41::trim(line);
        if (t.empty() || t[0] != '{') continue;
        rs41::Telemetry tel;
        if (!rs41::telemetry_from_rs41mod_json(t, tel)) continue;
        rs41::fill_xdata_fields(tel);
        store.push_live(std::move(tel));
    }
    close(fd);
}
#endif


// ---------------- 비행 자동 감지 → EDT 파일 (T-15) ----------------
// CSV 가 바뀔 때마다 비행을 다시 찾아 output_dir 에 <serial>_<발사UTC>.edt 를 쓴다 (내용이 같으면 건드리지 않음).
// 데이터 CSV 는 읽기만 한다.
class EdtWorker {
public:
    EdtWorker(Store& st, const rs41flight::Config& cfg, Logger& log) : store_(st), cfg_(cfg), log_(log) {}

    void run_once() {
        std::error_code ec;
        const fs::path dir(store_.output_dir);
        if (!fs::is_directory(dir, ec)) return;
        for (const auto& ent : fs::directory_iterator(dir, ec)) {
            if (ec || !ent.is_regular_file()) continue;
            const auto name = ent.path().filename().string();
            if (rs41::to_lower(ent.path().extension().string()) != ".csv") continue;
            const auto mt = ent.last_write_time(ec);
            auto it = seen_.find(name);
            if (it != seen_.end() && it->second == mt) continue;
            const auto c = store_.get_csv(name);
            if (!c) continue;
            seen_[name] = mt;
            const auto& rows = c->load.rows;
            for (const auto& f : rs41flight::detect_flights(rows, cfg_)) {
                const std::string fname = rs41flight::edt_filename(rows, f);
                const std::string text = rs41flight::edt_text(rows, f, cfg_);
                write_if_changed(dir / fname, text, f.complete);
            }
        }
    }

private:
    void write_if_changed(const fs::path& path, const std::string& text, bool complete) {
        {
            std::ifstream in(path, std::ios::binary);
            if (in) {
                std::ostringstream ss;
                ss << in.rdbuf();
                if (ss.str() == text) return;
            }
        }
        const fs::path tmp = path.parent_path() / ("." + path.filename().string() + ".tmp");
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) {
                if (!warned_) log_.warn("EDT 파일을 쓸 수 없습니다 (권한?): " + path.string());
                warned_ = true;
                return;
            }
            out << text;
        }
        std::error_code ec;
        fs::rename(tmp, path, ec);
        if (ec) {
            log_.warn("EDT 파일 이름 바꾸기 실패: " + ec.message());
            fs::remove(tmp, ec);
            return;
        }
        if (!logged_.count(path.filename().string()) || complete) {
            log_.info("EDT " + std::string(complete ? "완료" : "기록 중") + ": " + path.filename().string());
            logged_.insert(path.filename().string());
        }
    }

    Store& store_;
    rs41flight::Config cfg_;
    Logger& log_;
    std::map<std::string, fs::file_time_type> seen_;
    std::set<std::string> logged_;
    bool warned_ = false;
};

// output_dir 의 .edt 목록 (머리말 "이름<탭>값" 에서 정보를 읽는다).
static std::string edt_list_json(const std::string& output_dir) {
    struct E { std::string file, serial, type, launch, end, status, records, maxh; long long size = 0; };
    std::vector<E> list;
    std::error_code ec;
    if (fs::is_directory(output_dir, ec)) {
        for (const auto& ent : fs::directory_iterator(output_dir, ec)) {
            if (ec || !ent.is_regular_file()) continue;
            if (rs41::to_lower(ent.path().extension().string()) != ".edt") continue;
            E e;
            e.file = ent.path().filename().string();
            e.size = static_cast<long long>(ent.file_size(ec));
            std::ifstream in(ent.path());
            std::string line;
            int n = 0;
            while (std::getline(in, line) && n++ < 40) {
                if (rs41::trim(line).empty()) break;
                std::string k, v;
                const auto p = line.find_first_of("\t,;");
                if (p == std::string::npos) continue;
                k = line.substr(0, p);
                v = rs41::trim(line.substr(p + 1));
                if (k == "Sonde serial number") e.serial = v;
                else if (k == "Sonde type") e.type = v;
                else if (k == "Launch time (UTC)") e.launch = v;
                else if (k == "End time (UTC)") e.end = v;
                else if (k == "Status")
                    e.status = v.compare(0, 8, "complete") == 0 ? "complete" : v.compare(0, 5, "ended") == 0 ? "lost" : "in_progress";
                else if (k == "Records") e.records = v;
                else if (k == "Max height") e.maxh = v.substr(0, v.find(' '));
            }
            list.push_back(std::move(e));
        }
    }
    std::sort(list.begin(), list.end(), [](const E& a, const E& b) { return a.launch > b.launch; });
    std::ostringstream o;
    o << "{\"ok\":true,\"edt\":[";
    for (size_t i = 0; i < list.size(); ++i) {
        const auto& e = list[i];
        if (i) o << ",";
        o << "{\"file\":\"" << json_escape(e.file) << "\",\"serial\":\"" << json_escape(e.serial)
          << "\",\"type\":\"" << json_escape(e.type) << "\",\"launch\":\"" << json_escape(e.launch)
          << "\",\"end\":\"" << json_escape(e.end) << "\",\"status\":\"" << json_escape(e.status)
          << "\",\"records\":" << (e.records.empty() ? "null" : json_escape(e.records))
          << ",\"max_height_m\":" << (e.maxh.empty() ? "null" : json_escape(e.maxh))
          << ",\"size\":" << e.size << "}";
    }
    o << "]}";
    return o.str();
}

static void print_usage(const char* argv0) {
    std::cout
        << "사용법: " << argv0 << " [옵션]\n"
        << "\n"
        << "RS41 수신 CSV/UDP 를 웹 브라우저로 보여 줍니다.\n"
        << "같은 유선 LAN 의 PC 에서 http://<파이IP>:8080 또는 http://raspberrypi.local:8080\n"
        << "\n"
        << "옵션:\n"
        << "  --config FILE        수신기와 같은 키=값 설정 파일 (web_port, web_bind, output_dir, ...)\n"
        << "  --output-dir DIR     CSV 디렉터리 (기본: 현재 또는 설정의 output_dir)\n"
        << "  --port N             HTTP 포트 (기본 8080)\n"
        << "  --bind ADDR          바인드 주소 (기본 0.0.0.0)\n"
        << "  --web-root DIR       정적 파일 경로 (index.html, style.css, app.js)\n"
        << "  --udp-listen PORT    수신기가 보내는 JSON UDP 를 이 포트에서 수신 (0 이면 끔)\n"
        << "  --control-dir DIR    수신 데몬과 스캔/주파수 변경 요청을 주고받는 디렉터리 (기본: <output-dir>/ctl)\n"
        << "  --flight-frames N    비행 감지 연속 상승/하강 프레임 수 (설정 flight_detect_frames, 기본 10)\n"
        << "  --edt-interval S     EDT 갱신 주기 초 (기본 30)\n"
        << "  --no-edt             비행 감지/EDT 끔 (설정 edt_enabled=0)\n"
        << "  --log-file FILE\n"
        << "  -h, --help\n";
}

int main(int argc, char** argv) {
    rs41rx::setup_utf8_console();
    rs41rx::install_stop_handler();

    std::string config, output_dir, bind = "0.0.0.0", web_root, log_file, control_dir;
    rs41flight::Config flight_cfg;
    bool edt_enabled = true;
    int flight_frames_cli = 0, edt_interval_s = 30;
    bool no_edt_cli = false;
    int port = 8080;
    int udp_listen = 50000;
    bool udp_listen_set = false;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto need = [&](const char* n) {
            if (i + 1 >= argc) {
                std::cerr << n << " 에 값이 필요합니다.\n";
                std::exit(2);
            }
            return std::string(argv[++i]);
        };
        if (a == "-h" || a == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (a == "--config") {
            config = need("--config");
        } else if (a == "--output-dir") {
            output_dir = need("--output-dir");
        } else if (a == "--port") {
            port = std::stoi(need("--port"));
        } else if (a == "--bind") {
            bind = need("--bind");
        } else if (a == "--web-root") {
            web_root = need("--web-root");
        } else if (a == "--udp-listen") {
            udp_listen = std::stoi(need("--udp-listen"));
            udp_listen_set = true;
        } else if (a == "--log-file") {
            log_file = need("--log-file");
        } else if (a == "--control-dir") {
            control_dir = need("--control-dir");
        } else if (a == "--flight-frames") {
            flight_frames_cli = std::stoi(need("--flight-frames"));
        } else if (a == "--edt-interval") {
            edt_interval_s = std::stoi(need("--edt-interval"));
        } else if (a == "--no-edt") {
            no_edt_cli = true;
        } else {
            std::cerr << "알 수 없는 옵션: " << a << "\n";
            print_usage(argv[0]);
            return 2;
        }
    }

    if (!config.empty()) {
        rs41rx::Options opt;
        std::string err;
        if (!rs41rx::load_config_file(config, opt, err)) {
            std::cerr << err << "\n";
            return 2;
        }
        if (output_dir.empty()) output_dir = opt.output_dir;
        if (log_file.empty()) log_file = opt.log_file;
        if (control_dir.empty()) control_dir = opt.control_dir;
        // 웹 전용 키
        std::ifstream in(config);
        std::string line;
        while (std::getline(in, line)) {
            auto t = rs41::trim(line);
            if (t.empty() || t[0] == '#' || t[0] == ';' || t[0] == '[') continue;
            const auto eq = t.find('=');
            if (eq == std::string::npos) continue;
            const auto k = rs41::to_lower(rs41::trim(t.substr(0, eq)));
            const auto v = rs41::trim(t.substr(eq + 1));
            if (k == "web_port" || k == "web-port") port = std::stoi(v);
            else if (k == "web_bind" || k == "web-bind") bind = v;
            else if (k == "web_root" || k == "web-root") {
                if (web_root.empty()) web_root = v;
            } else if ((k == "udp_listen_port" || k == "udp-listen-port") && !udp_listen_set) {
                udp_listen = std::stoi(v);
            } else if (k == "edt_enabled" || k == "edt-enabled") {
                edt_enabled = !(v == "0" || rs41::to_lower(v) == "false" || rs41::to_lower(v) == "no");
            } else if (!rs41gruan::apply_config_key(rs41gruan::global_config(), k, v)) {
                rs41flight::apply_config_key(flight_cfg, k, v);
            }
        }
        // CLI 재적용
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            if (i + 1 < argc && a == "--port") port = std::stoi(argv[++i]);
            else if (i + 1 < argc && a == "--bind") bind = argv[++i];
            else if (i + 1 < argc && a == "--output-dir") output_dir = argv[++i];
            else if (i + 1 < argc && a == "--web-root") web_root = argv[++i];
            else if (i + 1 < argc && a == "--udp-listen") udp_listen = std::stoi(argv[++i]);
            else if (i + 1 < argc && a == "--log-file") log_file = argv[++i];
            else if (i + 1 < argc && a == "--config") ++i;
        }
    }

    Logger log;
    if (!log_file.empty() && !log.open(log_file)) {
        std::cerr << "로그 파일을 열 수 없습니다: " << log_file << "\n";
        return 1;
    }

    web_root = find_web_root(web_root);
    if (web_root.empty()) {
        log.error("정적 UI (web/index.html) 를 찾지 못했습니다. --web-root 를 지정하세요.");
        return 1;
    }
    // 제어 디렉터리: 명시했거나 output_dir 이 명시된 경우에만 사용 (현재 디렉터리에 멋대로 만들지 않는다)
    rs41ctl::Paths ctl;
    ctl.dir = rs41ctl::default_control_dir(control_dir, output_dir);
    if (output_dir.empty()) output_dir = ".";
    if (!fs::exists(output_dir)) {
        log.warn("출력 디렉터리가 아직 없습니다: " + output_dir);
        rs41rx::mkdir_p(output_dir);
    }

    Store store;
    store.output_dir = output_dir;
    store.log = &log;

#ifndef _WIN32
    if (udp_listen > 0) {
        for (const auto& f : store.list_flights()) {
            const auto ext = rs41::to_lower(fs::path(f.file).extension().string());
            if (ext != ".csv") continue;
            const auto age = fs::file_time_type::clock::now() - f.mtime;
            if (age < std::chrono::minutes(10)) {
                const size_t n = store.seed_live_from_csv(f.file);
                if (n) log.info("라이브 버퍼를 " + f.file + " 의 " + std::to_string(n) + " 프레임으로 채웠습니다");
            }
            break;  // 가장 최근 CSV 만 본다
        }
    }
#endif

#ifndef _WIN32
    std::thread udp_thr;
    if (udp_listen > 0) {
        udp_thr = std::thread([&] { udp_listen_loop(udp_listen, store, log); });
    }
#endif

    if (flight_frames_cli > 0) flight_cfg.n_frames = flight_frames_cli;
    if (no_edt_cli) edt_enabled = false;
    std::atomic<bool> edt_stop{false};
    std::thread edt_thr;
    if (edt_enabled) {
        log.info("비행 감지/EDT: 연속 " + std::to_string(flight_cfg.n_frames) + " 프레임 상승=시작, 하강=끝 (" +
                 (flight_cfg.end_at_peak ? "최고점에서 끝" : "감지 시점에서 끝") + ")");
        edt_thr = std::thread([&] {
            EdtWorker w(store, flight_cfg, log);
            while (!edt_stop) {
                try { w.run_once(); } catch (const std::exception& e) { log.warn(std::string("EDT 오류: ") + e.what()); }
                for (int i = 0; i < edt_interval_s * 10 && !edt_stop; ++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        });
    }
    auto stop_edt = [&] {
        edt_stop = true;
        if (edt_thr.joinable()) edt_thr.join();
    };

    httplib::Server svr;
    svr.set_keep_alive_max_count(20);
    svr.set_read_timeout(5, 0);
    svr.set_write_timeout(10, 0);
    svr.set_mount_point("/", web_root);

    svr.Get("/api/status", [&](const httplib::Request&, httplib::Response& res) {
        std::vector<rs41::Telemetry> rows;
        std::string source = "csv";
        bool live = false;
        std::vector<rs41::Telemetry> extra;
        const std::vector<rs41::Telemetry>* extra_ptr = nullptr;
        if (store.has_live()) {
            rows = store.recent_live(64);  // 상태는 마지막 몇 프레임만 본다
            source = "udp";
            live = true;
            // 수신기 재시작 직후 라이브 JSON 에 PTU 가 없을 수 있다. 같은 존데의 최근 CSV 로 채운다.
            const std::string serial = rows.empty() ? std::string() : rows.back().serial;
            if (!serial.empty()) {
                for (const auto& f : store.list_flights()) {
                    if (f.serial != serial) continue;
                    if (f.file.size() < 4 || f.file.compare(f.file.size() - 4, 4, ".csv") != 0) continue;
                    if (const auto c = store.get_csv(f.file)) {
                        extra = c->load.rows;
                        extra_ptr = &extra;
                    }
                    break;
                }
            }
        } else {
            const auto f = store.newest_file();
            if (!f.empty()) {
                if (const auto c = store.get_csv(f)) rows = c->load.rows;
            }
        }
        res.set_content("{\"ok\":true,\"status\":" + status_from_rows(rows, source, live, extra_ptr) + "}",
                        "application/json; charset=utf-8");
    });

    svr.Get("/api/flights", [&](const httplib::Request&, httplib::Response& res) {
        auto list = store.list_flights();
        std::ostringstream o;
        o << "{\"ok\":true,\"flights\":[";
        bool first = true;
        const auto li = store.live_info();
        if (li.count > 0) {
            o << "{\"file\":\"live\",\"serial\":\""
              << json_escape(li.serial.empty() ? "LIVE" : li.serial)
              << "\",\"date\":\"live\",\"frames\":" << li.count
              << ",\"total\":" << li.total << ",\"epoch\":" << li.epoch << "}";
            first = false;
        }
        for (const auto& f : list) {
            if (!first) o << ",";
            first = false;
            o << "{\"file\":\"" << json_escape(f.file) << "\",\"serial\":\""
              << json_escape(f.serial) << "\",\"date\":\"" << json_escape(f.date)
              << "\",\"frames\":" << f.frames << ",\"start\":\"" << json_escape(f.start)
              << "\",\"end\":\"" << json_escape(f.end) << "\",\"type\":\"" << json_escape(f.type) << "\"}";
        }
        o << "]}";
        res.set_content(o.str(), "application/json; charset=utf-8");
    });

    // /api/flight?file=<csv|live>            전체 (기존 형식 + epoch/base/total)
    //   &lite=1                               휴대폰용 가벼운 점 (헥스/aux 제외)
    //   &since=N[&epoch=E]                    N(=이전 응답의 total) 이후 프레임만. 범위 밖/epoch 불일치면 reset:true
    svr.Get("/api/flight", [&](const httplib::Request& req, httplib::Response& res) {
        std::string file = req.has_param("file") ? req.get_param_value("file") : "";
        const bool lite = req.has_param("lite") && req.get_param_value("lite") != "0";
        const bool inc = req.has_param("since");
        long long since = 0;
        if (inc) {
            try { since = std::stoll(req.get_param_value("since")); } catch (...) { since = -1; }
        }
        bool epoch_given = false;
        uint64_t want_epoch = 0;
        if (req.has_param("epoch")) {
            try { want_epoch = std::stoull(req.get_param_value("epoch")); epoch_given = true; } catch (...) {}
        }
        res.set_header("Cache-Control", "no-store");
        const char* kJson = "application/json; charset=utf-8";
        if (file == "live" || (file.empty() && store.has_live())) {
            if (inc) {
                Store::LiveInfo info;
                size_t new_from = 0;
                bool reset = false;
                auto rows = store.tail_live(since, 40, info, new_from, reset);
                if (reset || (epoch_given && want_epoch != info.epoch)) {
                    res.set_content(reset_payload("live", info.epoch, info.base, info.total), kJson);
                } else {
                    res.set_content(incremental_payload("live", rows, new_from, "udp", true, lite, since,
                                                        info.epoch, info.base, info.total), kJson);
                }
                return;
            }
            Store::LiveInfo info;
            auto rows = store.snapshot_live(info);
            res.set_content(flight_payload("live", rows, "udp", true, lite,
                                           cursor_json(info.epoch, info.base, info.total)), kJson);
            return;
        }
        if (file.empty()) file = store.newest_file();
        const auto c = file.empty() ? nullptr : store.get_csv(file);
        if (!c) {
            res.status = 404;
            res.set_content("{\"ok\":false,\"error\":\"flight not found\"}", kJson);
            return;
        }
        const auto& rows = c->load.rows;
        // CSV 는 epoch 0 고정. 행 수가 줄면(파일 교체) reset.
        if (inc) {
            if (since < 0 || static_cast<size_t>(since) > rows.size() || (epoch_given && want_epoch != 0)) {
                res.set_content(reset_payload(file, 0, 0, rows.size()), kJson);
                return;
            }
            const size_t s0 = static_cast<size_t>(since);
            const size_t start = s0 > 40 ? s0 - 40 : 0;
            std::vector<rs41::Telemetry> tail(rows.begin() + static_cast<std::ptrdiff_t>(start), rows.end());
            res.set_content(incremental_payload(file, tail, s0 - start, "csv", false, lite, since, 0, 0,
                                                rows.size()), kJson);
            return;
        }
        res.set_content(flight_payload(file, rows, "csv", false, lite,
                                       cursor_json(0, 0, rows.size()) + ",\"xdata_stale_rows\":" +
                                           std::to_string(c->stale_rows)),
                        kJson);
    });

    svr.Get("/api/edt", [&](const httplib::Request&, httplib::Response& res) {
        res.set_content(edt_list_json(store.output_dir), "application/json; charset=utf-8");
    });

    svr.Get("/api/download", [&](const httplib::Request& req, httplib::Response& res) {
        if (!req.has_param("file")) {
            res.status = 400;
            res.set_content("missing file", "text/plain");
            return;
        }
        const std::string path = store.safe_path(req.get_param_value("file"));
        if (path.empty()) {
            res.status = 404;
            res.set_content("not found", "text/plain");
            return;
        }
        const std::string ext = rs41::to_lower(fs::path(path).extension().string());
        const bool want_gruan = req.has_param("gruan") && req.get_param_value("gruan") != "0";
        if (want_gruan && ext == ".csv" && rs41gruan::global_config().enabled) {
            // 원시 CSV 열은 그대로, GRUAN-style 보정 4 열을 맨 끝에 붙인 사본 (파일은 건드리지 않음)
            const auto c = store.get_csv(fs::path(path).filename().string());
            if (c) {
                auto strip_nl = [](std::string x) { while (!x.empty() && (x.back() == '\n' || x.back() == '\r')) x.pop_back(); return x; };
                auto f = [](double v, int p) { if (!std::isfinite(v)) return std::string(); char b[32]; std::snprintf(b, sizeof b, "%.*f", p, v); return std::string(b); };
                std::ostringstream o;
                o << strip_nl(rs41::csv_header_line(true)) << ",t_gruan_c,dt_rad_k,rh_gruan_pct,sun_el_deg\n";
                for (const auto& r : c->load.rows)
                    o << strip_nl(rs41::telemetry_to_csv_line(r, true)) << "," << f(r.t_corr, 2) << "," << f(r.dt_rad, 3)
                      << "," << f(r.rh_corr, 1) << "," << f(r.sun_el, 1) << "\n";
                const std::string stem = fs::path(path).stem().string();
                res.set_header("Content-Disposition", "attachment; filename=\"" + stem + "_gruan.csv\"");
                res.set_content(o.str(), "text/csv; charset=utf-8");
                return;
            }
        }
        std::ifstream in(path, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        res.set_header("Content-Disposition",
                       "attachment; filename=\"" + fs::path(path).filename().string() + "\"");
        res.set_content(ss.str(), ext == ".csv" ? "text/csv; charset=utf-8" : "text/plain; charset=utf-8");
    });


    // ---------------- 스펙트럼 스캐너 / 주파수 변경 ----------------
    // 웹은 Airspy 를 열지 않는다. 요청 파일을 control_dir 에 쓰면 수신 데몬이 파이프라인을 멈추고 처리한다.
    if (ctl.enabled()) {
        if (!rs41rx::mkdir_p(ctl.dir)) {
            log.warn("제어 디렉터리를 만들 수 없습니다: " + ctl.dir + " (스캐너 비활성)");
            ctl.dir.clear();
        } else {
            log.info("스캐너 제어 디렉터리: " + ctl.dir);
        }
    }
    auto json_or_null = [](const std::string& txt) {
        const std::string t = rs41::trim(txt);
        return (!t.empty() && t[0] == '{') ? t : std::string("null");
    };
    auto reply = [](httplib::Response& res, int code, const std::string& body) {
        res.status = code;
        res.set_header("Cache-Control", "no-store");
        res.set_content(body, "application/json; charset=utf-8");
    };
    // 같은 LAN 의 다른 웹페이지가 몰래 POST 하지 못하게: 사용자 지정 헤더가 필요하다 (브라우저는 교차 출처 요청에 허락 없이 붙일 수 없음).
    auto from_viewer = [](const httplib::Request& r) { return r.get_header_value("X-Requested-With") == "rs41"; };
    constexpr double kReqStaleS = 20.0;  // 수신 데몬이 이 시간 안에 요청을 가져가지 않으면 응답 없음

    svr.Get("/api/spectrum", [&](const httplib::Request& req, httplib::Response& res) {
        if (!ctl.enabled()) {
            reply(res, 200, "{\"ok\":true,\"enabled\":false}");
            return;
        }
        bool pending = rs41ctl::exists(ctl.scan_req());
        bool stale = false;
        if (pending && rs41ctl::age_seconds(ctl.scan_req()) > kReqStaleS) {
            rs41ctl::remove_file(ctl.scan_req());
            pending = false;
            stale = true;
        }
        long long since = 0;
        if (req.has_param("since")) {
            try { since = std::stoll(req.get_param_value("since")); } catch (...) { since = 0; }
        }
        // 결과 파일의 에포크는 JSON 안의 "epoch" 를 쓴다 (파일 mtime 변환 이식성 문제 회피)
        const std::string result = rs41ctl::read_file(ctl.scan_json());
        long long epoch = 0;
        {
            const auto p = result.find("\"epoch\":");
            if (p != std::string::npos) epoch = std::atoll(result.c_str() + p + 8);
        }
        std::ostringstream o;
        o << "{\"ok\":true,\"enabled\":true,\"pending\":" << (pending ? "true" : "false")
          << ",\"stale\":" << (stale ? "true" : "false")
          << ",\"status\":" << json_or_null(rs41ctl::read_file(ctl.scan_status()))
          << ",\"rx\":" << json_or_null(rs41ctl::read_file(ctl.rx_json()))
          << ",\"ident\":" << json_or_null(rs41ctl::read_file(ctl.scan_ident()))
          << ",\"result_epoch\":" << epoch
          << ",\"result\":" << ((epoch && (!req.has_param("since") || epoch > since)) ? json_or_null(result) : std::string("null"))
          << "}";
        reply(res, 200, o.str());
    });

    svr.Post("/api/spectrum/scan", [&](const httplib::Request& req, httplib::Response& res) {
        if (!from_viewer(req)) { reply(res, 403, "{\"ok\":false,\"msg\":\"forbidden\"}"); return; }
        if (!ctl.enabled()) { reply(res, 503, "{\"ok\":false,\"msg\":\"제어 디렉터리가 설정되지 않았습니다\"}"); return; }
        std::string gain_line;
        if (req.has_param("gain")) {
            int g = -1;
            try {
                size_t idx = 0;
                const std::string gs = req.get_param_value("gain");
                g = std::stoi(gs, &idx);
                if (idx != gs.size()) g = -1;
            } catch (...) { g = -1; }
            if (g < 0 || g > 21) { reply(res, 400, "{\"ok\":false,\"msg\":\"gain 은 0..21 정수여야 합니다\"}"); return; }
            gain_line = "gain=" + std::to_string(g) + "\n";
        }
        // T-16: 1회 스캔은 피크별 모델 판별도 요청 (연속 스캔은 수신을 덜 끊도록 판별 생략)
        if (req.has_param("identify") && req.get_param_value("identify") == "1") gain_line += "identify=1\n";
        if (rs41ctl::exists(ctl.scan_req()) && rs41ctl::age_seconds(ctl.scan_req()) <= kReqStaleS) {
            reply(res, 200, "{\"ok\":true,\"already\":true}");
            return;
        }
        const std::string id = rs41ctl::new_request_id();
        if (!rs41ctl::write_atomic(ctl.scan_req(), "id=" + id + "\n" + gain_line)) {
            reply(res, 500, "{\"ok\":false,\"msg\":\"요청 파일을 쓸 수 없습니다 (" + json_escape(ctl.dir) + ")\"}");
            return;
        }
        log.info("스캔 요청 id=" + id + (gain_line.empty() ? "" : " " + rs41::trim(gain_line)));
        reply(res, 200, "{\"ok\":true,\"id\":\"" + id + "\"}");
    });

    svr.Post("/api/tune", [&](const httplib::Request& req, httplib::Response& res) {
        if (!from_viewer(req)) { reply(res, 403, "{\"ok\":false,\"msg\":\"forbidden\"}"); return; }
        if (!ctl.enabled()) { reply(res, 503, "{\"ok\":false,\"msg\":\"제어 디렉터리가 설정되지 않았습니다\"}"); return; }
        double f = 0;
        std::string err;
        if (!req.has_param("freq") || !rs41rx::parse_freq_mhz(req.get_param_value("freq"), f, err)) {
            if (err.empty()) err = "freq 가 필요합니다";
            reply(res, 400, "{\"ok\":false,\"msg\":\"" + json_escape(err) + "\"}");
            return;
        }
        f = std::round(f * 1000.0) / 1000.0;
        std::string model_line;
        if (req.has_param("model")) {
            const sonde::Model* md = sonde::find(req.get_param_value("model"));
            if (!md) { reply(res, 400, "{\"ok\":false,\"msg\":\"model 은 rs41|m10|m20|imet54|imet4\"}"); return; }
            model_line = std::string("model=") + md->key + "\n";
        }
        const std::string id = rs41ctl::new_request_id();
        rs41ctl::remove_file(ctl.tune_res());
        if (!rs41ctl::write_atomic(ctl.tune_req(), "id=" + id + "\nfreq_mhz=" + rs41ctl::fmt_freq(f) + "\n" + model_line)) {
            reply(res, 500, "{\"ok\":false,\"msg\":\"요청 파일을 쓸 수 없습니다\"}");
            return;
        }
        log.info("주파수 변경 요청 " + rs41ctl::fmt_freq(f) + " MHz " + rs41::trim(model_line) + " (id=" + id + ")");
        // 수신 데몬이 현재 세션을 멈추고 처리할 때까지 최대 ~10 초 기다린다.
        for (int i = 0; i < 100 && !g_stop; ++i) {
            const std::string txt = rs41ctl::read_file(ctl.tune_res());
            if (txt.find("\"id\":\"" + id + "\"") != std::string::npos) {
                reply(res, txt.find("\"ok\":true") != std::string::npos ? 200 : 400, txt);
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        rs41ctl::remove_file(ctl.tune_req());
        reply(res, 504, "{\"ok\":false,\"msg\":\"수신기 서비스가 응답하지 않습니다 (rs41-receiver 가 실행 중인지 확인하세요)\"}");
    });

    svr.Get("/api/stream", [&](const httplib::Request&, httplib::Response& res) {
        res.set_header("Cache-Control", "no-cache");
        res.set_header("Connection", "keep-alive");
        res.set_chunked_content_provider(
            "text/event-stream",
            [&](size_t /*offset*/, httplib::DataSink& sink) {
                for (int i = 0; i < 600 && sink.is_writable() && !g_stop; ++i) {
                    const bool refresh = store.take_dirty() || (i % 5 == 0);
                    std::string ev = std::string("data: {\"refresh\":") +
                                     (refresh ? "true" : "false") + "}\n\n";
                    if (!sink.write(ev.data(), ev.size())) return false;
                    std::this_thread::sleep_for(std::chrono::seconds(1));
                }
                sink.done();
                return true;
            });
    });

    log.info("웹 뷰어 http://" + bind + ":" + std::to_string(port) +
             "  (UI=" + web_root + ", CSV=" + output_dir + ")");
    log.info("인증이 없습니다. 신뢰할 수 있는 LAN 에서만 사용하세요.");

    // SIGTERM/SIGINT 는 g_stop 만 세운다. listen() 은 stop() 이 불려야 돌아오므로 감시 스레드가 대신 부른다
    // (이게 없으면 systemctl restart rs41-web 이 TimeoutStopSec 까지 기다린다).
    std::atomic<bool> listen_done{false};
    std::thread stop_watch([&] {
        while (!g_stop && !listen_done) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (g_stop) svr.stop();
    });
    const bool ok = svr.listen(bind.c_str(), port);
    listen_done = true;
    stop_watch.join();
    if (!ok && !g_stop) {
        log.error("HTTP 서버를 시작하지 못했습니다 (" + bind + ":" + std::to_string(port) + ")");
        g_stop = true;
#ifndef _WIN32
        if (udp_thr.joinable()) udp_thr.join();
#endif
        stop_edt();
        return 1;
    }
    g_stop = true;
    svr.stop();
#ifndef _WIN32
    if (udp_thr.joinable()) udp_thr.join();
#endif
    stop_edt();
    return 0;
}
