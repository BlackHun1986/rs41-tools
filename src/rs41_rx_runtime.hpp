#pragma once

// 수신 래퍼 공통 런타임: 설정 파일, 로그, CSV 일별 순환, UDP, GPIO LED,
// rtl_fm 파이프라인, 프로세스 제어. rs41_receiver / rs41_receiver_pi 가 공유한다.
// XDATA 처리는 xdata.hpp 와 동일하다.

#include "iq_decimator.hpp"
#include "rs41_common.hpp"
#include "rs41_nogps.hpp"
#include "sonde_models.hpp"
#include "xdata.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <csignal>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace rs41rx {

inline std::atomic<bool> g_stop{false};

inline void setup_utf8_console() {
#ifdef _WIN32
    SetConsoleOutputCP(65001);
    SetConsoleCP(65001);
#endif
}

#ifdef _WIN32
inline BOOL WINAPI console_handler(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
        g_stop = true;
        return TRUE;
    }
    return FALSE;
}
#else
inline void on_signal(int) { g_stop = true; }
#endif

inline void install_stop_handler() {
#ifdef _WIN32
    SetConsoleCtrlHandler(console_handler, TRUE);
#else
    struct sigaction sa{};
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGHUP, &sa, nullptr);
    signal(SIGPIPE, SIG_IGN);
#endif
}

inline bool file_on_path(const std::string& name) {
#ifdef _WIN32
    std::string cmd = "where " + name + " >NUL 2>&1";
#else
    std::string cmd = "command -v " + name + " >/dev/null 2>&1";
#endif
    return std::system(cmd.c_str()) == 0;
}

inline bool exists_file(const std::string& p) {
    std::ifstream f(p);
    return f.good();
}

inline bool parse_freq_mhz(const std::string& s, double& mhz, std::string& err) {
    try {
        size_t idx = 0;
        double v = std::stod(s, &idx);
        if (idx == 0) {
            err = "주파수를 해석할 수 없습니다.";
            return false;
        }
        std::string unit = rs41::trim(s.substr(idx));
        unit = rs41::to_lower(unit);
        if (unit == "hz") v = v / 1e6;
        else if (unit == "khz" || unit == "k") v = v / 1e3;
        else if (unit == "mhz" || unit == "m" || unit.empty()) {
            if (v > 1e7) v = v / 1e6;
            else if (v > 1000.0) v = v / 1e3;
        } else {
            err = "알 수 없는 주파수 단위: " + unit;
            return false;
        }
        if (v < 400.0 || v > 406.0) {
            err = "주파수는 400–406 MHz 범위여야 합니다 (RS41 기상관측 대역). 입력: " +
                  rs41::fmt_num(v, 6) + " MHz";
            return false;
        }
        mhz = v;
        return true;
    } catch (...) {
        err = "주파수를 해석할 수 없습니다.";
        return false;
    }
}

inline std::string format_hz(double mhz) {
    std::ostringstream oss;
    oss << static_cast<long long>(std::llround(mhz * 1e6));
    return oss.str();
}

inline std::string quote_arg(const std::string& s) {
#ifdef _WIN32
    if (s.find_first_of(" \t\"") == std::string::npos) return s;
    return "\"" + s + "\"";
#else
    if (s.find_first_of(" \t\"'\\$&;|*?<>()[]{}") == std::string::npos) return s;
    std::string o = "'";
    for (char c : s) {
        if (c == '\'') o += "'\\''";
        else o += c;
    }
    o += "'";
    return o;
#endif
}

inline bool parse_bool(const std::string& raw, bool default_v = false) {
    const std::string s = rs41::to_lower(rs41::trim(raw));
    if (s == "1" || s == "true" || s == "yes" || s == "on" || s == "iq") return true;
    if (s == "0" || s == "false" || s == "no" || s == "off") return false;
    return default_v;
}

inline std::string now_stamp() {
    const auto now = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
    return buf;
}

inline std::string today_yyyymmdd() {
    const auto now = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char buf[16];
    std::strftime(buf, sizeof(buf), "%Y%m%d", &tm);
    return buf;
}

inline bool is_dir(const std::string& p) {
#ifdef _WIN32
    const DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st{};
    return ::stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

inline bool mkdir_p(const std::string& path) {
    if (path.empty() || is_dir(path)) return true;
#ifdef _WIN32
    std::string acc;
    for (size_t i = 0; i < path.size(); ++i) {
        acc.push_back(path[i]);
        if (path[i] == '/' || path[i] == '\\' || i + 1 == path.size()) {
            if (acc.back() == '/' || acc.back() == '\\') continue;
            CreateDirectoryA(acc.c_str(), nullptr);
        }
    }
    return is_dir(path);
#else
    std::string acc;
    for (size_t i = 0; i < path.size(); ++i) {
        acc.push_back(path[i]);
        if (path[i] == '/' || i + 1 == path.size()) {
            if (acc.empty() || acc == "/") continue;
            if (acc.back() == '/') continue;
            ::mkdir(acc.c_str(), 0755);
        }
    }
    return is_dir(path);
#endif
}

// -------------------- 로그 (stderr + 선택 파일) --------------------

class Logger {
public:
    bool open(const std::string& path) {
        path_ = path;
        if (path_.empty()) return true;
        const auto slash = path_.find_last_of("/\\");
        if (slash != std::string::npos) {
            if (!mkdir_p(path_.substr(0, slash))) return false;
        }
        file_.open(path_, std::ios::app);
        return static_cast<bool>(file_);
    }

    void info(const std::string& msg) { write("INFO", msg); }
    void warn(const std::string& msg) { write("WARN", msg); }
    void error(const std::string& msg) { write("ERROR", msg); }

private:
    void write(const char* level, const std::string& msg) {
        const std::string line = std::string("[") + now_stamp() + "] " + level + " " + msg;
        std::cerr << line << "\n";
        std::cerr.flush();
        if (file_) {
            file_ << line << "\n";
            file_.flush();
        }
    }
    std::string path_;
    std::ofstream file_;
};

// -------------------- 설정 --------------------

struct Options {
    double freq_mhz = NAN;
    int ppm = 0;
    double gain = -1;
    std::string device = "0";
    std::string decoder = "rs41mod";
    std::string rtl_fm = "rtl_fm";
    std::string sox = "sox";
    bool force_sox = false;
    bool no_sox = false;
    bool iq = false;  // Pi 빌드는 기본 true
    bool jsnsubfrm = false;
    bool invert = false;
    // GPS 를 못 잡은 프레임(JSON 없음)도 rs41mod 텍스트(-vv)에서 복원해 내보낸다. nogps_frames=0 이면 끔.
    bool nogps_frames = true;
    bool dry_run = false;
    std::string csv;
    std::string wav;
    std::string raw_iq;
    std::string wav_in;
    std::string json_file;
    std::string output_dir;
    bool csv_rotate_daily = true;
    std::vector<double> scan;  // MHz
    int scan_dwell_s = 20;
    int lock_timeout_s = 45;
    std::string udp_host;
    int udp_port = 50000;  // auto_rx UDP 기본 포트
    std::string udp_format = "json";  // json | csv
    int gpio_led = -1;  // BCM 핀, -1 이면 사용 안 함
    std::string log_file;
    std::string config_path;
    bool daemon = false;

    // --- SDR 백엔드 (기본 rtlsdr: 기존 동작 그대로) ---
    std::string sdr = "rtlsdr";            // rtlsdr | airspy
    std::string airspy_rx = "airspy_rx";   // libairspy 의 airspy_rx
    std::string iqdec = "rs41_iqdec";      // 이 저장소의 데시메이터
    std::string airspy_serial;             // 예: 0x1234567890ABCDEF (airspy_info 로 확인). 선택, 바이어스 티에는 필수
    int airspy_rate = 2500000;             // R2: 2500000 | 10000000
    std::string airspy_gain_mode = "sensitivity";  // sensitivity | linearity | manual
    int airspy_gain = 12;                  // sensitivity/linearity: 0..21
    int airspy_lna = 10;                   // manual: 0..14
    int airspy_mixer = 10;                 // manual: 0..15
    int airspy_vga = 10;                   // manual: 0..15
    bool airspy_bias_tee = false;          // 기본 꺼짐 (안테나/LNA 가 DC 를 받는다!)

    // --- 웹 스펙트럼 스캐너 / 주파수 변경 (rs41_receiver_pi 가 요청 파일을 처리) ---
    std::string control_dir;               // 웹 뷰어와 주고받는 제어 파일 디렉터리 (기본: output_dir/ctl)
    int spectrum_gain = 5;                 // 스캔 캡처용 airspy 이득 (sensitivity/linearity 0..21). 수신 이득과 별개
    int spectrum_rate = 10000000;          // 스캔 샘플율 (10 MSPS 면 중심 2개로 400–406 MHz 를 덮음)
    double spectrum_capture_s = 0.5;       // 중심 주파수당 캡처 시간
    double spectrum_threshold_db = 8.0;    // 잡음 바닥 위 이 값 이상이면 신호로 표시
    std::string spectrum_tool = "rs41_scan";
    double spectrum_identify_s = 2.5;      // 1회 스캔 때 모델 판별용 캡처 길이(초). 0 이면 판별 안 함

    // --- 존데 모델 (T-16). 기본 rs41: 기존 rs41mod 파이프라인 그대로 ---
    std::string model = "rs41";            // rs41 | m10 | m20 | imet54 | imet4
    std::string decoder_m10 = "m10mod";
    std::string decoder_m20 = "m20mod";
    std::string decoder_imet54 = "imet54mod";
    std::string decoder_imet4 = "imet4iq";
};

// 모델별 디코더 실행 파일
inline std::string decoder_for_model(const Options& opt, const std::string& model) {
    if (model == "m10") return opt.decoder_m10;
    if (model == "m20") return opt.decoder_m20;
    if (model == "imet54") return opt.decoder_imet54;
    if (model == "imet4") return opt.decoder_imet4;
    return opt.decoder;
}

// Airspy 설정 검증. 문제가 있으면 한국어 메시지를 err 로 돌려준다.
inline bool validate_sdr_options(const Options& opt, std::string& err) {
    if (opt.sdr != "rtlsdr" && opt.sdr != "airspy") {
        err = "sdr 은 rtlsdr 또는 airspy 여야 합니다: " + opt.sdr;
        return false;
    }
    if (opt.spectrum_gain < 0 || opt.spectrum_gain > 21) {
        err = "spectrum_gain 은 0..21 이어야 합니다.";
        return false;
    }
    if (opt.spectrum_rate != 2500000 && opt.spectrum_rate != 10000000) {
        err = "spectrum_rate 는 2500000 또는 10000000 이어야 합니다.";
        return false;
    }
    if (!(opt.spectrum_capture_s >= 0.1 && opt.spectrum_capture_s <= 5.0)) {
        err = "spectrum_capture_s 는 0.1..5 초여야 합니다.";
        return false;
    }
    if (!(opt.spectrum_threshold_db >= 3.0 && opt.spectrum_threshold_db <= 40.0)) {
        err = "spectrum_threshold_db 는 3..40 이어야 합니다.";
        return false;
    }
    if (opt.sdr != "airspy") return true;
    if (opt.airspy_rate != 2500000 && opt.airspy_rate != 10000000) {
        err = "airspy_rate 는 2500000 또는 10000000 (Airspy R2 지원 값) 이어야 합니다.";
        return false;
    }
    const std::string& m = opt.airspy_gain_mode;
    if (m != "sensitivity" && m != "linearity" && m != "manual") {
        err = "airspy_gain_mode 는 sensitivity, linearity, manual 중 하나여야 합니다.";
        return false;
    }
    if (opt.airspy_gain < 0 || opt.airspy_gain > 21) {
        err = "airspy_gain 은 0..21 이어야 합니다.";
        return false;
    }
    if (opt.airspy_lna < 0 || opt.airspy_lna > 14 || opt.airspy_mixer < 0 || opt.airspy_mixer > 15 ||
        opt.airspy_vga < 0 || opt.airspy_vga > 15) {
        err = "airspy_lna 0..14, airspy_mixer 0..15, airspy_vga 0..15 범위를 확인하세요.";
        return false;
    }
    // airspy_rx 는 -b 를 주면 내부적으로 시리얼 번호로 장치를 열기 때문에(-s 없으면 시리얼 0),
    // 바이어스 티를 켜려면 반드시 -s 시리얼이 필요하다 (airspy_rx.c 의 case 'b' 참고).
    if (opt.airspy_bias_tee && opt.airspy_serial.empty()) {
        err = "airspy_bias_tee=1 은 airspy_serial 이 필요합니다 (airspy_info 로 시리얼 확인; airspy_rx 의 -b 동작 때문).";
        return false;
    }
    if (!opt.airspy_serial.empty()) {
        const std::string& s = opt.airspy_serial;
        const size_t st = (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ? 2 : 0;
        bool good = s.size() > st;
        for (size_t i = st; i < s.size(); ++i)
            if (!std::isxdigit(static_cast<unsigned char>(s[i]))) good = false;
        if (!good) {
            err = "airspy_serial 은 16진수여야 합니다. 예: 0x1234567890ABCDEF";
            return false;
        }
    }
    return true;
}

// Airspy 를 쓸 때 rs41mod 에 넘길 샘플율 (rs41_iqdec 의 실제 출력율).
inline long airspy_decoder_rate(const Options& opt) {
    return rs41iq::make_plan(opt.airspy_rate).out_rate_int();
}

// airspy_rx 명령 인자 (실행 파일 이름 제외). 검증된 플래그만 사용:
//   -r - (stdout) -f MHz -a rate -t 2 (INT16_IQ) [-s serial] [-b 1] -h/-g N | -l/-m/-v
inline std::vector<std::string> airspy_rx_args(const Options& opt) {
    std::vector<std::string> a;
    a.push_back("-r");
    a.push_back("-");
    a.push_back("-f");
    {
        std::ostringstream f;
        f << std::fixed << std::setprecision(6) << opt.freq_mhz;
        a.push_back(f.str());
    }
    a.push_back("-a");
    a.push_back(std::to_string(opt.airspy_rate));
    a.push_back("-t");
    a.push_back("2");
    if (!opt.airspy_serial.empty()) {
        a.push_back("-s");
        a.push_back(opt.airspy_serial);
    }
    if (opt.airspy_bias_tee) {
        a.push_back("-b");
        a.push_back("1");
    }
    if (opt.airspy_gain_mode == "manual") {
        a.push_back("-l"); a.push_back(std::to_string(opt.airspy_lna));
        a.push_back("-m"); a.push_back(std::to_string(opt.airspy_mixer));
        a.push_back("-v"); a.push_back(std::to_string(opt.airspy_vga));
    } else {
        // 주의: airspy_rx 에서 -h 는 도움말이 아니라 sensitivity gain 이다.
        a.push_back(opt.airspy_gain_mode == "linearity" ? "-g" : "-h");
        a.push_back(std::to_string(opt.airspy_gain));
    }
    return a;
}

inline std::string decoder_args(const Options& opt) {
    // -vv: GPS 없는 프레임을 텍스트 줄(배터리 포함)로 복원하기 위해 필요. JSON 줄은 그대로 나온다.
    std::string a = "--ptu2 --json";
    if (opt.nogps_frames) a += " -vv";
    if (opt.jsnsubfrm) a += " --jsnsubfrm1";
    if (opt.invert) a += " -i";
    return a;
}

inline std::string build_pipeline(const Options& opt, bool sox_available, std::string& mode_note) {
    const std::string dec = quote_arg(opt.decoder) + " " + decoder_args(opt);
    std::string rtl_common = quote_arg(opt.rtl_fm) + " -p " + std::to_string(opt.ppm) +
                             " -d " + quote_arg(opt.device);
    if (opt.gain >= 0) {
        std::ostringstream g;
        g << std::fixed << std::setprecision(1) << opt.gain;
        rtl_common += " -g " + g.str();
    }

    if (!opt.wav_in.empty()) {
        mode_note = "파일 모드 (WAV → rs41mod)";
        return dec + " " + quote_arg(opt.wav_in);
    }

    if (opt.sdr == "airspy") {
        // airspy_rx (int16 IQ, 2.5/10 MSPS) → rs41_iqdec (→ ~48 kHz float32 IQ) → rs41mod --IQ
        // ppm: airspy_rx 에는 주파수 보정 옵션이 없어서 rs41_iqdec 가 소프트웨어로 보정한다.
        const long sr = airspy_decoder_rate(opt);
        mode_note = "Airspy IQ 파이프라인 (airspy_rx " + std::to_string(opt.airspy_rate / 1000) +
                    " kS/s → rs41_iqdec → rs41mod --IQ 0.0 --lpIQ - " + std::to_string(sr) + " 32)";
        std::string cmd = quote_arg(opt.iqdec) + " --in-rate " + std::to_string(opt.airspy_rate) +
                          " --in-format s16 --center-mhz " + rs41::fmt_num(opt.freq_mhz, 6) +
                          " --ppm " + std::to_string(opt.ppm) + " -- " + quote_arg(opt.airspy_rx);
        for (const auto& x : airspy_rx_args(opt)) cmd += " " + quote_arg(x);
        const sonde::Model* md = sonde::find(opt.model);
        if (md && std::string(md->key) != "rs41") {
            // 다른 모델 (M10/M20/iMet): 같은 airspy_rx → rs41_iqdec, 출력율/대역만 모델에 맞춘다.
            const long msr = rs41iq::make_plan(opt.airspy_rate, md->out_rate).out_rate_int();
            mode_note = std::string("Airspy IQ 파이프라인 [") + md->label + "] (airspy_rx → rs41_iqdec " +
                        std::to_string(msr) + " S/s → " + decoder_for_model(opt, md->key) + ")";
            std::string c2 = quote_arg(opt.iqdec) + " --in-rate " + std::to_string(opt.airspy_rate) +
                             " --in-format s16 --out-rate " + std::to_string(static_cast<long>(md->out_rate)) +
                             " --passband " + std::to_string(static_cast<long>(md->passband_hz)) +
                             " --center-mhz " + rs41::fmt_num(opt.freq_mhz, 6) +
                             " --ppm " + std::to_string(opt.ppm) + " -- " + quote_arg(opt.airspy_rx);
            for (const auto& x : airspy_rx_args(opt)) c2 += " " + quote_arg(x);
            if (!opt.raw_iq.empty()) c2 += " | tee " + quote_arg(opt.raw_iq);
            c2 += " | " + quote_arg(decoder_for_model(opt, md->key)) + " " + md->args + " - " + std::to_string(msr) + " 32";
            return c2;
        }
        if (!opt.raw_iq.empty()) cmd += " | tee " + quote_arg(opt.raw_iq);
        cmd += " | " + quote_arg(opt.decoder) + " " + decoder_args(opt) + " --IQ 0.0 --lpIQ - " +
               std::to_string(sr) + " 32";
        return cmd;
    }

    const bool use_iq = opt.iq || opt.no_sox || !sox_available;
    if (use_iq) {
        mode_note = "IQ 파이프라인 (저부하, sox 불필요: rtl_fm -M raw -F9 -s 48k | rs41mod --IQ 0.0 --lpIQ)";
        std::string cmd = rtl_common + " -M raw -s 48000 -F9 -f " + format_hz(opt.freq_mhz);
#ifndef _WIN32
        cmd += " 2>/dev/null";
#endif
        if (!opt.raw_iq.empty()) cmd += " | tee " + quote_arg(opt.raw_iq);
        cmd += " | " + quote_arg(opt.decoder) + " " + decoder_args(opt) +
               " --IQ 0.0 --lpIQ - 48000 16";
        return cmd;
    }

    mode_note = "FM 파이프라인 (auto_rx: rtl_fm -M fm -F9 -s 15k | sox 48k highpass 20 lowpass 2600 | rs41mod)";
    std::string cmd = rtl_common + " -M fm -F9 -s 15000 -f " + format_hz(opt.freq_mhz);
#ifndef _WIN32
    cmd += " 2>/dev/null";
#endif
    cmd += " | " + quote_arg(opt.sox) +
           " -t raw -r 15000 -e s -b 16 -c 1 - -r 48000 -b 16 -t wav - highpass 20 lowpass 2600";
#ifndef _WIN32
    cmd += " 2>/dev/null";
#endif
    if (!opt.wav.empty()) cmd += " | tee " + quote_arg(opt.wav);
    cmd += " | " + dec;
    return cmd;
}

inline bool parse_scan_list(const std::string& raw, std::vector<double>& out, std::string& err) {
    out.clear();
    std::string cur;
    auto push = [&](const std::string& tok) -> bool {
        const std::string t = rs41::trim(tok);
        if (t.empty()) return true;
        double mhz = 0;
        if (!parse_freq_mhz(t, mhz, err)) return false;
        out.push_back(mhz);
        return true;
    };
    for (char c : raw) {
        if (c == ',' || c == ';' || c == ' ' || c == '\t') {
            if (!push(cur)) return false;
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!push(cur)) return false;
    return true;
}

inline bool apply_config_kv(Options& opt, const std::string& key0, const std::string& val0,
                            std::string& err) {
    const std::string key = rs41::to_lower(rs41::trim(key0));
    const std::string val = rs41::trim(val0);
    if (key.empty()) return true;
    if (key == "freq" || key == "frequency") return parse_freq_mhz(val, opt.freq_mhz, err);
    if (key == "ppm") {
        opt.ppm = std::stoi(val);
        return true;
    }
    if (key == "gain") {
        opt.gain = std::stod(val);
        return true;
    }
    if (key == "device") {
        opt.device = val;
        return true;
    }
    if (key == "decoder") {
        opt.decoder = val;
        return true;
    }
    if (key == "rtl_fm" || key == "rtl-fm") {
        opt.rtl_fm = val;
        return true;
    }
    if (key == "sox") {
        opt.sox = val;
        return true;
    }
    if (key == "sdr") {
        opt.sdr = rs41::to_lower(val);
        return true;
    }
    if (key == "control_dir" || key == "control-dir") {
        opt.control_dir = val;
        return true;
    }
    if (key == "spectrum_gain") {
        opt.spectrum_gain = std::stoi(val);
        return true;
    }
    if (key == "spectrum_rate") {
        opt.spectrum_rate = std::stoi(val);
        return true;
    }
    if (key == "spectrum_capture_s") {
        opt.spectrum_capture_s = std::stod(val);
        return true;
    }
    if (key == "spectrum_threshold_db") {
        opt.spectrum_threshold_db = std::stod(val);
        return true;
    }
    if (key == "spectrum_tool") {
        opt.spectrum_tool = val;
        return true;
    }
    if (key == "spectrum_identify_s") {
        opt.spectrum_identify_s = std::stod(val);
        return true;
    }
    if (key == "model") {
        if (!sonde::find(val)) {
            err = "model 은 rs41 | m10 | m20 | imet54 | imet4 중 하나여야 합니다: " + val;
            return false;
        }
        opt.model = sonde::find(val)->key;
        return true;
    }
    if (key == "decoder_m10") { opt.decoder_m10 = val; return true; }
    if (key == "decoder_m20") { opt.decoder_m20 = val; return true; }
    if (key == "decoder_imet54") { opt.decoder_imet54 = val; return true; }
    if (key == "decoder_imet4") { opt.decoder_imet4 = val; return true; }
    if (key == "airspy_rx" || key == "airspy-rx") {
        opt.airspy_rx = val;
        return true;
    }
    if (key == "iqdec") {
        opt.iqdec = val;
        return true;
    }
    if (key == "airspy_serial") {
        opt.airspy_serial = val;
        return true;
    }
    if (key == "airspy_rate") {
        opt.airspy_rate = std::stoi(val);
        return true;
    }
    if (key == "airspy_gain_mode") {
        opt.airspy_gain_mode = rs41::to_lower(val);
        return true;
    }
    if (key == "airspy_gain") {
        opt.airspy_gain = std::stoi(val);
        return true;
    }
    if (key == "airspy_lna") {
        opt.airspy_lna = std::stoi(val);
        return true;
    }
    if (key == "airspy_mixer") {
        opt.airspy_mixer = std::stoi(val);
        return true;
    }
    if (key == "airspy_vga") {
        opt.airspy_vga = std::stoi(val);
        return true;
    }
    if (key == "airspy_bias_tee" || key == "airspy_biast") {
        opt.airspy_bias_tee = parse_bool(val, false);
        return true;
    }
    if (key == "iq") {
        opt.iq = parse_bool(val, true);
        opt.no_sox = opt.iq;
        return true;
    }
    if (key == "use_sox" || key == "use-sox") {
        opt.force_sox = parse_bool(val, false);
        if (opt.force_sox) opt.iq = false;
        return true;
    }
    if (key == "jsnsubfrm") {
        opt.jsnsubfrm = parse_bool(val, false);
        return true;
    }
    if (key == "invert") {
        opt.invert = parse_bool(val, false);
        return true;
    }
    if (key == "nogps_frames" || key == "nogps-frames") {
        opt.nogps_frames = parse_bool(val, true);
        return true;
    }
    if (key == "csv") {
        opt.csv = val;
        return true;
    }
    if (key == "output_dir" || key == "output-dir") {
        opt.output_dir = val;
        return true;
    }
    if (key == "csv_rotate" || key == "csv-rotate") {
        const std::string v = rs41::to_lower(val);
        opt.csv_rotate_daily = (v == "daily" || v == "day" || v == "1" || v == "true" || v == "on");
        return true;
    }
    if (key == "scan") return parse_scan_list(val, opt.scan, err);
    if (key == "scan_dwell_s" || key == "scan-dwell-s" || key == "dwell") {
        opt.scan_dwell_s = std::stoi(val);
        return true;
    }
    if (key == "lock_timeout_s" || key == "lock-timeout-s") {
        opt.lock_timeout_s = std::stoi(val);
        return true;
    }
    if (key == "udp_host" || key == "udp-host") {
        opt.udp_host = val;
        return true;
    }
    if (key == "udp_port" || key == "udp-port") {
        opt.udp_port = std::stoi(val);
        return true;
    }
    if (key == "udp_format" || key == "udp-format") {
        opt.udp_format = rs41::to_lower(val);
        return true;
    }
    if (key == "gpio_led" || key == "gpio-led") {
        opt.gpio_led = (val.empty() || val == "-" ? -1 : std::stoi(val));
        return true;
    }
    if (key == "log_file" || key == "log-file") {
        opt.log_file = val;
        return true;
    }
    // 웹 뷰어 전용 키. 수신기와 같은 설정 파일을 쓰므로 여기서는 허용(무시)한다.
    // rs41_web 이 파일을 다시 읽어 web_port / web_bind / web_root / udp_listen_port 를 적용한다.
    if (key == "web_port" || key == "web-port" ||
        key == "web_bind" || key == "web-bind" ||
        key == "web_root" || key == "web-root" ||
        key == "udp_listen_port" || key == "udp-listen-port") {
        return true;
    }
    // 비행 감지 / EDT (rs41_web 이 처리): flight_detect_frames, flight_end, flight_gap_s, edt_*
    {
        std::string k2 = key;
        for (auto& ch : k2) if (ch == '-') ch = '_';
        if (k2 == "flight_detect_frames" || k2 == "flight_end" || k2 == "flight_gap_s" ||
            k2 == "flight_lost_s" || k2 == "flight_min_ascent_m" || k2 == "flight_max_climb_ms" || k2 == "flight_max_alt_m" ||
            k2 == "edt_enabled" || k2 == "edt_columns" || k2 == "edt_missing" || k2 == "edt_separator" ||
            k2.rfind("gruan_", 0) == 0) {  // GRUAN-style 보정 (rs41_web 이 처리)
            return true;
        }
    }
    err = "알 수 없는 설정 키: " + key;
    return false;
}

// SDR 관련 CLI 옵션 처리 (--sdr, --airspy-* ...). 처리했으면 true. next() 는 값 인자를 돌려준다.
template <typename NextFn>
inline bool apply_cli_sdr_option(const std::string& a, NextFn next, Options& opt) {
    if (a == "--sdr") opt.sdr = rs41::to_lower(next());
    else if (a == "--airspy-rx") opt.airspy_rx = next();
    else if (a == "--iqdec") opt.iqdec = next();
    else if (a == "--airspy-serial") opt.airspy_serial = next();
    else if (a == "--airspy-rate") opt.airspy_rate = std::stoi(next());
    else if (a == "--airspy-gain-mode") opt.airspy_gain_mode = rs41::to_lower(next());
    else if (a == "--airspy-gain") opt.airspy_gain = std::stoi(next());
    else if (a == "--airspy-lna") opt.airspy_lna = std::stoi(next());
    else if (a == "--airspy-mixer") opt.airspy_mixer = std::stoi(next());
    else if (a == "--airspy-vga") opt.airspy_vga = std::stoi(next());
    else if (a == "--airspy-bias-tee") opt.airspy_bias_tee = true;
    else if (a == "--control-dir") opt.control_dir = next();
    else if (a == "--spectrum-gain") opt.spectrum_gain = std::stoi(next());
    else if (a == "--spectrum-rate") opt.spectrum_rate = std::stoi(next());
    else if (a == "--spectrum-capture-s") opt.spectrum_capture_s = std::stod(next());
    else if (a == "--spectrum-threshold-db") opt.spectrum_threshold_db = std::stod(next());
    else if (a == "--spectrum-tool") opt.spectrum_tool = next();
    else return false;
    return true;
}

inline bool load_config_file(const std::string& path, Options& opt, std::string& err) {
    std::ifstream in(path);
    if (!in) {
        err = "설정 파일을 열 수 없습니다: " + path;
        return false;
    }
    std::string line;
    int lineno = 0;
    while (std::getline(in, line)) {
        ++lineno;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string t = rs41::trim(line);
        if (t.empty() || t[0] == '#' || t[0] == ';') continue;
        // [section] 은 무시 (단일 섹션 키=값)
        if (t.front() == '[' && t.back() == ']') continue;
        const auto eq = t.find('=');
        if (eq == std::string::npos) {
            err = path + ":" + std::to_string(lineno) + ": '=' 가 없습니다";
            return false;
        }
        if (!apply_config_kv(opt, t.substr(0, eq), t.substr(eq + 1), err)) {
            err = path + ":" + std::to_string(lineno) + ": " + err;
            return false;
        }
    }
    return true;
}

// -------------------- CSV (일별 순환) --------------------

class RotatingCsv {
public:
    bool configure(const std::string& fixed_path, const std::string& output_dir, bool daily) {
        fixed_ = fixed_path;
        dir_ = output_dir;
        daily_ = daily;
        if (!dir_.empty() && !mkdir_p(dir_)) return false;
        return true;
    }

    bool write(const rs41::Telemetry& t) {
        const std::string serial = t.serial.empty() ? "unknown" : t.serial;
        const std::string day = today_yyyymmdd();
        const std::string path = current_path(serial, day);
        if (path.empty()) return true;
        if (path != open_path_) {
            out_.close();
            std::ifstream probe(path);
            const bool exists = probe.good() && probe.peek() != std::ifstream::traits_type::eof();
            probe.close();
            out_.open(path, std::ios::app);
            if (!out_) return false;
            if (!exists) {
                out_ << rs41::csv_header_line(true);
                out_.flush();
            }
            open_path_ = path;
        }
        out_ << rs41::telemetry_to_csv_line(t, true);
        out_.flush();
        ++n_;
        last_path_ = path;
        return true;
    }

    int count() const { return n_; }
    const std::string& last_path() const { return last_path_; }
    const std::string& open_path() const { return open_path_; }

private:
    std::string current_path(const std::string& serial, const std::string& day) const {
        if (!fixed_.empty() && dir_.empty()) return fixed_;
        if (!dir_.empty()) {
            if (daily_) return dir_ + "/" + serial + "_" + day + ".csv";
            if (!fixed_.empty()) {
                // output_dir + 고정 이름
                const auto slash = fixed_.find_last_of("/\\");
                const std::string name = (slash == std::string::npos) ? fixed_ : fixed_.substr(slash + 1);
                return dir_ + "/" + name;
            }
            return dir_ + "/" + serial + ".csv";
        }
        return fixed_;
    }

    std::string fixed_;
    std::string dir_;
    bool daily_ = true;
    std::string open_path_;
    std::string last_path_;
    std::ofstream out_;
    int n_ = 0;
};

// -------------------- UDP --------------------

class UdpSender {
public:
    bool configure(const std::string& host, int port, const std::string& format, std::string& err) {
        host_ = host;
        port_ = port;
        format_ = rs41::to_lower(format);
        if (host_.empty()) return true;
#ifndef _WIN32
        sock_ = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (sock_ < 0) {
            err = "UDP 소켓을 만들 수 없습니다.";
            return false;
        }
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        addrinfo* res = nullptr;
        if (getaddrinfo(host_.c_str(), std::to_string(port_).c_str(), &hints, &res) != 0 || !res) {
            err = "UDP 호스트를 해석할 수 없습니다: " + host_;
            return false;
        }
        dest_ = *reinterpret_cast<sockaddr_in*>(res->ai_addr);
        freeaddrinfo(res);
        ready_ = true;
        return true;
#else
        err = "UDP 전송은 Linux 에서만 지원합니다.";
        return false;
#endif
    }

    void send_json_line(const std::string& json_line) {
        if (!ready_) return;
        if (format_ == "csv") return;
        send_raw(json_line);
    }

    void send_csv_line(const rs41::Telemetry& t) {
        if (!ready_) return;
        if (format_ != "csv") return;
        std::string line = rs41::telemetry_to_csv_line(t, true);
        if (!line.empty() && line.back() == '\n') line.pop_back();
        send_raw(line);
    }

    bool ready() const { return ready_; }

    ~UdpSender() {
#ifndef _WIN32
        if (sock_ >= 0) ::close(sock_);
#endif
    }

private:
    void send_raw(const std::string& payload) {
#ifndef _WIN32
        if (sock_ < 0) return;
        ::sendto(sock_, payload.data(), payload.size(), 0,
                 reinterpret_cast<sockaddr*>(&dest_), sizeof(dest_));
#else
        (void)payload;
#endif
    }

    std::string host_;
    int port_ = 50000;
    std::string format_ = "json";
    bool ready_ = false;
#ifndef _WIN32
    int sock_ = -1;
    sockaddr_in dest_{};
#endif
};

// -------------------- GPIO LED (하드 의존성 없음) --------------------

class GpioLed {
public:
    enum State { Off, Scan, Locked, Error };

    bool configure(int bcm_pin, Logger& log) {
        pin_ = bcm_pin;
        if (pin_ < 0) return true;
#ifndef _WIN32
        if (file_on_path("pinctrl")) {
            backend_ = "pinctrl";
        } else if (file_on_path("raspi-gpio")) {
            backend_ = "raspi-gpio";
        } else if (file_on_path("gpioset")) {
            backend_ = "gpioset";
        } else if (exists_file("/sys/class/gpio/export")) {
            backend_ = "sysfs";
            const std::string export_path = "/sys/class/gpio/export";
            const std::string dir = "/sys/class/gpio/gpio" + std::to_string(pin_);
            if (!exists_file(dir + "/value")) {
                std::ofstream ex(export_path);
                if (ex) ex << pin_ << "\n";
            }
            std::ofstream d(dir + "/direction");
            if (d) d << "out\n";
        } else {
            log.warn("GPIO LED: pinctrl/raspi-gpio/gpioset/sysfs 를 찾지 못해 LED 를 건너뜁니다 (핀 " +
                     std::to_string(pin_) + ")");
            pin_ = -1;
            return true;
        }
        log.info("GPIO LED: 핀 " + std::to_string(pin_) + " (" + backend_ + ")");
        set_level(false);
        return true;
#else
        log.warn("GPIO LED 는 Linux 에서만 지원합니다.");
        pin_ = -1;
        return true;
#endif
    }

    void set_state(State s) {
        state_ = s;
        if (s == Locked) set_level(true);
        else if (s == Off) set_level(false);
        // Scan/Error 는 tick() 에서 깜빡임
    }

    void tick() {
        if (pin_ < 0) return;
        using clock = std::chrono::steady_clock;
        const auto now = clock::now();
        if (state_ == Locked) {
            set_level(true);
            return;
        }
        if (state_ == Off) {
            set_level(false);
            return;
        }
        const int period_ms = (state_ == Error) ? 200 : 500;
        const auto ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
        set_level((ms / period_ms) % 2 == 0);
    }

    ~GpioLed() {
        if (pin_ >= 0) set_level(false);
    }

private:
    void set_level(bool on) {
        if (pin_ < 0) return;
        if (on == level_known_ && have_level_) return;
        have_level_ = true;
        level_known_ = on;
#ifndef _WIN32
        std::string cmd;
        if (backend_ == "pinctrl") {
            cmd = "pinctrl set " + std::to_string(pin_) + (on ? " op dh" : " op dl") +
                  " >/dev/null 2>&1";
            std::system(cmd.c_str());
        } else if (backend_ == "raspi-gpio") {
            cmd = "raspi-gpio set " + std::to_string(pin_) + (on ? " op dh" : " op dl") +
                  " >/dev/null 2>&1";
            std::system(cmd.c_str());
        } else if (backend_ == "gpioset") {
            cmd = "gpioset gpiochip0 " + std::to_string(pin_) + "=" + (on ? "1" : "0") +
                  " >/dev/null 2>&1";
            std::system(cmd.c_str());
        } else if (backend_ == "sysfs") {
            std::ofstream v("/sys/class/gpio/gpio" + std::to_string(pin_) + "/value");
            if (v) v << (on ? "1\n" : "0\n");
        }
#endif
    }

    int pin_ = -1;
    std::string backend_;
    State state_ = Off;
    bool have_level_ = false;
    bool level_known_ = false;
};

// -------------------- 프로세스 파이프 + 타임아웃 읽기 --------------------

class ProcPipe {
public:
    bool start(const std::string& cmdline) {
#ifdef _WIN32
        std::string full = "cmd.exe /S /C \"" + cmdline + "\"";
        fp_ = _popen(full.c_str(), "r");
        return fp_ != nullptr;
#else
        if (pipe(pipe_fd_) != 0) return false;
        pid_t pid = fork();
        if (pid < 0) {
            close(pipe_fd_[0]);
            close(pipe_fd_[1]);
            return false;
        }
        if (pid == 0) {
            setpgid(0, 0);
            dup2(pipe_fd_[1], STDOUT_FILENO);
            close(pipe_fd_[0]);
            close(pipe_fd_[1]);
            execl("/bin/sh", "sh", "-c", cmdline.c_str(), (char*)nullptr);
            _exit(127);
        }
        setpgid(pid, pid);
        pgid_ = pid;
        close(pipe_fd_[1]);
        pipe_fd_[1] = -1;
        fp_ = fdopen(pipe_fd_[0], "r");
        if (fp_) {
            // 비차단 — poll 후 read
            const int fd = fileno(fp_);
            const int flags = fcntl(fd, F_GETFL, 0);
            if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        }
        return fp_ != nullptr;
#endif
    }

    bool read_line(std::string& line) {
        bool timed_out = false;
        return read_line_timeout(line, -1, timed_out);
    }

    // timeout_ms < 0 이면 무기한. 한 줄을 얻으면 true.
    bool read_line_timeout(std::string& line, int timeout_ms, bool& timed_out) {
        timed_out = false;
        if (extract_line(line)) return true;
        if (!fp_) return false;
#ifdef _WIN32
        (void)timeout_ms;
        char buf[4096];
        if (!fgets(buf, sizeof(buf), fp_)) return false;
        acc_ += buf;
        return extract_line(line);
#else
        const int fd = fileno(fp_);
        pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLIN;
        const int r = ::poll(&pfd, 1, timeout_ms);
        if (r == 0) {
            timed_out = true;
            return false;
        }
        if (r < 0) {
            if (errno == EINTR) {
                timed_out = true;
                return false;
            }
            return false;
        }
        char buf[4096];
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n == 0) return false;  // EOF
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                timed_out = true;
                return false;
            }
            return false;
        }
        acc_.append(buf, static_cast<size_t>(n));
        if (extract_line(line)) return true;
        // 아직 줄이 완성되지 않았다 (rs41mod 는 stdout 을 버퍼링하지 않아 한 줄이 여러 조각으로 온다).
        // EOF 가 아니므로 호출자가 종료로 오해하지 않게 timed_out 으로 알린다.
        timed_out = true;
        return false;
#endif
    }

    void stop() {
#ifdef _WIN32
        if (fp_) {
            _pclose(fp_);
            fp_ = nullptr;
        }
#else
        if (pgid_ > 0) {
            kill(-pgid_, SIGTERM);
            for (int i = 0; i < 10; ++i) {
                int status = 0;
                if (waitpid(-pgid_, &status, WNOHANG) < 0) break;
                usleep(50000);
            }
            kill(-pgid_, SIGKILL);
            int status = 0;
            waitpid(-pgid_, &status, 0);
            pgid_ = -1;
        }
        if (fp_) {
            fclose(fp_);
            fp_ = nullptr;
        }
#endif
        acc_.clear();
    }

    ~ProcPipe() { stop(); }

private:
    bool extract_line(std::string& line) {
        const auto pos = acc_.find('\n');
        if (pos == std::string::npos) return false;
        line = acc_.substr(0, pos);
        acc_.erase(0, pos + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return true;
    }

    FILE* fp_ = nullptr;
    std::string acc_;
#ifndef _WIN32
    pid_t pgid_ = -1;
    int pipe_fd_[2]{-1, -1};
#endif
};

inline std::string format_live(const rs41::Telemetry& t) {
    std::ostringstream oss;
    oss << (t.timestamp.empty() ? "--------" : t.timestamp);
    oss << "  " << (t.serial.empty() ? "?" : t.serial);
    if (t.frame >= 0) oss << "  frame=" << t.frame;
    if (rs41::valid_lat(t.lat) && rs41::valid_lon(t.lon)) {
        oss << "  " << rs41::fmt_num(t.lat, 5) << "," << rs41::fmt_num(t.lon, 5);
    }
    if (rs41::valid_alt(t.alt)) oss << "  alt=" << rs41::fmt_num(t.alt, 1) << "m";
    if (rs41::valid_temp(t.temp)) oss << "  T=" << rs41::fmt_num(t.temp, 1) << "C";
    if (rs41::valid_humidity(t.humidity)) oss << "  RH=" << rs41::fmt_num(t.humidity, 1) << "%";
    if (rs41::valid_pressure(t.pressure)) oss << "  P=" << rs41::fmt_num(t.pressure, 1) << "hPa";
    if (rs41::valid_vel(t.vel_v)) oss << "  vz=" << rs41::fmt_num(t.vel_v, 1);
    const auto blocks = rs41::parse_xdata(t.aux_data);
    if (!blocks.empty()) oss << "  " << rs41::format_xdata_live(blocks);
    return oss.str();
}

struct FrameHandlers {
    RotatingCsv* csv = nullptr;
    UdpSender* udp = nullptr;
    Logger* log = nullptr;
    bool echo_live = true;
    bool nogps = true;  // GPS 없는 프레임 복원 (Options::nogps_frames)
    rs41::NoGpsTracker tracker;
    int decoded = 0;
    int decoded_nogps = 0;
    int ignored = 0;
    // 같은 존데에서 직전 프레임의 PTU/위성 (JSON 이 한두 프레임 생략해도 CSV/웹에 남긴다).
    // XDATA(aux/EG)는 여기 담지도, 이어 쓰지도 않는다 (T-14: 오래된 EG 값이 계속 기록되던 원인).
    rs41::Telemetry last_keep;
    std::chrono::steady_clock::time_point last_keep_at{};
    std::string model = "rs41";  // T-16: rs41 이 아니면 JSON 을 normalize_other_model 로 다듬는다
};

// M10/M20/iMet JSON 을 RS41 CSV 와 같은 꼴로 맞춘다.
//  - 날짜 없는 datetime ("HH:MM:SS(.s)Z", iMet) → 오늘(UTC) 날짜를 붙임 (자정 직후면 어제)
//  - freq 가 없으면 수신 주파수
//  - iMet-4 는 시리얼을 보내지 않음 ("iMet") → IMET4-<kHz> 로 주파수별 구분
//  - type 이 비면 모델 이름
inline void normalize_other_model(rs41::Telemetry& t, const std::string& model, double rx_freq_mhz) {
    const sonde::Model* md = sonde::find(model);
    if (!rs41::valid_freq_mhz(t.freq_mhz) && rs41::valid_freq_mhz(rx_freq_mhz)) t.freq_mhz = rx_freq_mhz;
    if (t.type.empty() && md) t.type = md->label;
    const std::string& ts = t.timestamp;
    const bool time_only = ts.size() >= 8 && ts.size() <= 13 && ts[2] == ':' && ts[5] == ':';
    if (time_only) {
        const std::time_t now = std::time(nullptr);
        std::tm tm{};
        gmtime_r(&now, &tm);
        const int sec_now = tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec;
        const int sec_ts = std::atoi(ts.substr(0, 2).c_str()) * 3600 + std::atoi(ts.substr(3, 2).c_str()) * 60 +
                           std::atoi(ts.substr(6, 2).c_str());
        std::time_t day = now;
        if (sec_ts - sec_now > 6 * 3600) day -= 86400;  // 23:59 프레임을 00:01 에 받음
        gmtime_r(&day, &tm);
        char d[16];
        std::strftime(d, sizeof d, "%Y-%m-%d", &tm);
        std::string tpart = ts;
        if (!tpart.empty() && tpart.back() == 'Z') tpart.pop_back();
        if (tpart.size() == 8) tpart += ".000";
        t.timestamp = std::string(d) + "T" + tpart + "Z";
    }
    if (!rs41::parse_iso_unix(t.timestamp)) t.timestamp = rs41::utc_now_iso();
    if (model == "imet4" && (t.serial.empty() || t.serial == "iMet")) {
        char b[32];
        std::snprintf(b, sizeof b, "IMET4-%ld", std::lround((rs41::valid_freq_mhz(t.freq_mhz) ? t.freq_mhz : rx_freq_mhz) * 1000.0));
        t.serial = b;
    }
    for (auto& ch : t.serial) if (ch == ' ' || ch == '/' || ch == '\\') ch = '-';
}

// 프레임 한 개를 로그/CSV/UDP 로 내보낸다. json_line 이 비어 있으면 GPS 없는 프레임으로 보고 JSON 을 만든다.
inline void emit_frame(rs41::Telemetry& tel, const std::string& json_line, FrameHandlers& h) {
    (void)json_line;
    // 같은 존데의 최근 센서값을 이어 쓴다 (재시작 직후 보정 전, PTU CRC 실패 등). 3분까지만.
    if (!tel.serial.empty() && tel.serial == h.last_keep.serial) {
        const auto age = std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::steady_clock::now() - h.last_keep_at).count();
        if (age >= 0 && age < 180) rs41::fill_missing_telemetry(tel, h.last_keep, /*with_xdata=*/false);
    }
    rs41::fill_xdata_fields(tel);
    if (!tel.serial.empty()) {
        if (tel.serial != h.last_keep.serial) h.last_keep = rs41::Telemetry{};
        h.last_keep.serial = tel.serial;
        rs41::fill_missing_telemetry(h.last_keep, tel, /*with_xdata=*/false);
        // 방금 받은 유효 값은 항상 최신으로 덮는다.
        if (rs41::valid_temp(tel.temp)) h.last_keep.temp = tel.temp;
        if (rs41::valid_humidity(tel.humidity)) h.last_keep.humidity = tel.humidity;
        if (rs41::valid_pressure(tel.pressure)) h.last_keep.pressure = tel.pressure;
        if (rs41::valid_batt(tel.batt_v)) h.last_keep.batt_v = tel.batt_v;
        if (tel.sats > 0) h.last_keep.sats = tel.sats;
        if (!tel.type.empty()) h.last_keep.type = tel.type;
        if (rs41::valid_freq_mhz(tel.freq_mhz)) h.last_keep.freq_mhz = tel.freq_mhz;
        h.last_keep_at = std::chrono::steady_clock::now();
    }
    std::string live = format_live(tel);
    if (!tel.gps_valid) live += "  [GPS 없음]";
    if (h.echo_live) {
        std::cout << live << "\n";
        std::cout.flush();
    }
    if (h.log) h.log->info(live);
    if (h.csv) h.csv->write(tel);
    if (h.udp) {
        h.udp->send_json_line(rs41::telemetry_json_line(tel));
        h.udp->send_csv_line(tel);
    }
    ++h.decoded;
    if (!tel.gps_valid) ++h.decoded_nogps;
}

// 대기 중인 GPS 없는 프레임을 내보낸다. force 면 즉시, 아니면 400 ms 이상 지난 것만. 내보냈으면 true.
inline bool flush_nogps(FrameHandlers& h, bool force) {
    std::vector<rs41::Telemetry> done;
    h.tracker.flush_due(done, force);
    for (auto& t : done) emit_frame(t, "", h);
    return !done.empty();
}

// 디코더 출력 한 줄을 처리. 프레임을 내보냈으면 true (JSON 프레임이거나 GPS 없는 프레임).
inline bool handle_decoder_line(const std::string& raw, FrameHandlers& h) {
    const std::string tline = rs41::trim(raw);
    if (tline.empty()) return false;
    if (tline[0] != '{') {
        if (h.nogps) {
            std::vector<rs41::Telemetry> done;
            const bool consumed = h.tracker.feed_text(tline, done);
            for (auto& t : done) emit_frame(t, "", h);
            if (consumed) return !done.empty();
        }
        // -vv 가 내는 프레임/덤프 줄은 저널에 남기지 않는다 (초당 여러 줄).
        if (rs41::is_frame_text_line(tline)) return false;
        if (h.model != "rs41") return false;  // M10/M20/iMet -v 텍스트 프레임 줄도 남기지 않는다
        if (h.log) h.log->info(tline);
        else std::cerr << tline << "\n";
        return false;
    }
    rs41::Telemetry tel;
    if (!rs41::telemetry_from_rs41mod_json(tline, tel)) {
        ++h.ignored;
        return false;
    }
    if (h.model != "rs41") {
        normalize_other_model(tel, h.model, h.tracker.default_freq_mhz);
        emit_frame(tel, tline, h);
        return true;
    }
    h.tracker.merge_and_drop(tel);  // JSON 에 없는 PTU/위성은 텍스트 줄에서 채운다
    emit_frame(tel, tline, h);
    return true;
}

#ifndef _WIN32
// systemd Type=simple 에서는 포크하지 않는다. INVOCATION_ID 가 없으면 백그라운드로 전환.
inline bool maybe_daemonize(const Options& opt, Logger& log) {
    if (!opt.daemon) return true;
    if (std::getenv("INVOCATION_ID") != nullptr) {
        log.info("systemd 아래에서 포그라운드로 실행합니다 (Type=simple).");
        return true;
    }
    const pid_t pid = fork();
    if (pid < 0) {
        log.error("daemonize fork 실패");
        return false;
    }
    if (pid > 0) _exit(0);
    if (setsid() < 0) return false;
    const pid_t pid2 = fork();
    if (pid2 < 0) return false;
    if (pid2 > 0) _exit(0);
    umask(022);
    if (chdir("/") != 0) { /* 계속 */ }
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
        dup2(devnull, STDIN_FILENO);
        if (opt.log_file.empty()) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
        }
        if (devnull > 2) close(devnull);
    }
    log.info("백그라운드(daemon)로 전환했습니다. pid=" + std::to_string(getpid()));
    return true;
}
#endif

}  // namespace rs41rx
