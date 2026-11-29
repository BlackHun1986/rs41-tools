// rs41_web.cpp
// Raspberry Pi (또는 Linux) 에서 동작하는 RS41 웹 뷰어.
// 유선 LAN 의 PC 브라우저에서 http://<pi-ip>:8080 으로 연다.
// 데이터: 수신기의 일별 CSV 및/또는 rs41_receiver_pi 의 UDP JSON.
// 정적 UI 는 CDN 없이 web/ 또는 내장 리소스로 제공한다.

#include "rs41_common.hpp"
#include "rs41_control.hpp"
#include "rs41_csv.hpp"
#include "rs41_rx_runtime.hpp"
#include "xdata.hpp"

#ifndef CPPHTTPLIB_THREAD_POOL_COUNT
#define CPPHTTPLIB_THREAD_POOL_COUNT 4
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
      << ",\"batt\":" << json_num(t.batt_v, 2)
      << ",\"aux\":\"" << json_escape(t.aux_data) << "\""
      << ",\"xdata_ids\":\"" << json_escape(t.xdata_ids) << "\""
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
      << ",\"batt\":" << json_num(t.batt_v, 2)
      << ",\"has_data\":" << (rows.empty() ? "false" : "true")
      << ",\"source\":\"" << json_escape(source) << "\""
      << ",\"eg_modules\":" << eg_modules_json(t)
      << ",\"live\":" << (live ? "true" : "false")
      << "}";
    return o.str();
}

struct CachedCsv {
    fs::file_time_type mtime{};
    rs41::CsvLoad load;
    bool ok = false;
};

class Store {
public:
    std::string output_dir;
    Logger* log = nullptr;

    std::vector<rs41::Telemetry> live;
    bool live_dirty = false;
    std::mutex mu;

    std::map<std::string, CachedCsv> cache;  // key = basename

    void push_live(rs41::Telemetry t) {
        std::lock_guard<std::mutex> g(mu);
        if (!live.empty() && !t.serial.empty() && !live.back().serial.empty() &&
            t.serial != live.back().serial) {
            live.clear();
        }
        live.push_back(std::move(t));
        if (live.size() > 20000) live.erase(live.begin(), live.begin() + 2000);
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

    const CachedCsv* get_csv(const std::string& basename) {
        const std::string path = safe_path(basename);
        if (path.empty()) return nullptr;
        std::error_code ec;
        const auto mt = fs::last_write_time(path, ec);
        auto it = cache.find(basename);
        if (it != cache.end() && it->second.ok && it->second.mtime == mt) return &it->second;
        try {
            CachedCsv c;
            c.load = rs41::load_radiosonde_csv(path);
            c.mtime = mt;
            c.ok = true;
            cache[basename] = std::move(c);
            return &cache[basename];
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
            const auto* c = get_csv(name);
            FlightInfo f;
            f.file = name;
            f.mtime = ent.last_write_time(ec);
            if (c && !c->load.rows.empty()) {
                f.frames = static_cast<int>(c->load.rows.size());
                f.serial = c->load.rows.front().serial;
                f.start = c->load.rows.front().timestamp;
                f.end = c->load.rows.back().timestamp;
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
                                  const std::string& source, bool live) {
    std::ostringstream o;
    o << "{\"ok\":true,\"file\":\"" << json_escape(file) << "\""
      << ",\"source\":\"" << json_escape(source) << "\""
      << ",\"status\":" << status_from_rows(rows, source, live)
      << ",\"xdata\":" << xdata_latest_json(rows)
      << ",\"xdata_fields\":" << xdata_fields_json(rows)
      << ",\"points\":[";
    bool first = true;
    // 매우 긴 로그는 샘플링하지 않고 전부 보냄(합성 샘플 ~1500행은 충분).
    for (const auto& t : rows) {
        if (!first) o << ",";
        first = false;
        o << point_json(t);
    }
    o << "]}";
    return o.str();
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
        << "  --log-file FILE\n"
        << "  -h, --help\n";
}

int main(int argc, char** argv) {
    rs41rx::setup_utf8_console();
    rs41rx::install_stop_handler();

    std::string config, output_dir, bind = "0.0.0.0", web_root, log_file, control_dir;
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
    std::thread udp_thr;
    if (udp_listen > 0) {
        udp_thr = std::thread([&] { udp_listen_loop(udp_listen, store, log); });
    }
#endif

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
            rows = store.copy_live();
            source = "udp";
            live = true;
            // 수신기 재시작 직후 라이브 JSON 에 PTU 가 없을 수 있다. 같은 존데의 최근 CSV 로 채운다.
            const std::string serial = rows.empty() ? std::string() : rows.back().serial;
            if (!serial.empty()) {
                for (const auto& f : store.list_flights()) {
                    if (f.serial != serial) continue;
                    if (f.file.size() < 4 || f.file.compare(f.file.size() - 4, 4, ".csv") != 0) continue;
                    if (const auto* c = store.get_csv(f.file)) {
                        extra = c->load.rows;
                        extra_ptr = &extra;
                    }
                    break;
                }
            }
        } else {
            const auto f = store.newest_file();
            if (!f.empty()) {
                if (const auto* c = store.get_csv(f)) rows = c->load.rows;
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
        if (store.has_live()) {
            auto live = store.copy_live();
            o << "{\"file\":\"live\",\"serial\":\""
              << json_escape(live.empty() ? "LIVE" : live.back().serial)
              << "\",\"date\":\"live\",\"frames\":" << live.size() << "}";
            first = false;
        }
        for (const auto& f : list) {
            if (!first) o << ",";
            first = false;
            o << "{\"file\":\"" << json_escape(f.file) << "\",\"serial\":\""
              << json_escape(f.serial) << "\",\"date\":\"" << json_escape(f.date)
              << "\",\"frames\":" << f.frames << ",\"start\":\"" << json_escape(f.start)
              << "\",\"end\":\"" << json_escape(f.end) << "\"}";
        }
        o << "]}";
        res.set_content(o.str(), "application/json; charset=utf-8");
    });

    svr.Get("/api/flight", [&](const httplib::Request& req, httplib::Response& res) {
        std::string file = req.has_param("file") ? req.get_param_value("file") : "";
        if (file == "live" || (file.empty() && store.has_live())) {
            auto rows = store.copy_live();
            res.set_content(flight_payload("live", rows, "udp", true),
                            "application/json; charset=utf-8");
            return;
        }
        if (file.empty()) file = store.newest_file();
        const auto* c = file.empty() ? nullptr : store.get_csv(file);
        if (!c) {
            res.status = 404;
            res.set_content("{\"ok\":false,\"error\":\"flight not found\"}",
                            "application/json; charset=utf-8");
            return;
        }
        res.set_content(flight_payload(file, c->load.rows, "csv", false),
                        "application/json; charset=utf-8");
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
        std::ifstream in(path, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        res.set_header("Content-Disposition",
                       "attachment; filename=\"" + fs::path(path).filename().string() + "\"");
        res.set_content(ss.str(), "text/csv; charset=utf-8");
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
        const std::string id = rs41ctl::new_request_id();
        rs41ctl::remove_file(ctl.tune_res());
        if (!rs41ctl::write_atomic(ctl.tune_req(), "id=" + id + "\nfreq_mhz=" + rs41ctl::fmt_freq(f) + "\n")) {
            reply(res, 500, "{\"ok\":false,\"msg\":\"요청 파일을 쓸 수 없습니다\"}");
            return;
        }
        log.info("주파수 변경 요청 " + rs41ctl::fmt_freq(f) + " MHz (id=" + id + ")");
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
        return 1;
    }
    g_stop = true;
    svr.stop();
#ifndef _WIN32
    if (udp_thr.joinable()) udp_thr.join();
#endif
    return 0;
}
