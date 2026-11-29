#pragma once

// 웹 뷰어(rs41_web) ↔ 수신 데몬(rs41_receiver_pi) 사이의 제어 파일 규약.
// 두 서비스는 같은 사용자(rs41)로 돌고 control_dir (기본 <output_dir>/ctl) 의 작은 파일로만 통신한다.
// Airspy 는 한 프로세스만 열 수 있으므로 SDR 을 쥔 수신 데몬이 요청을 받아 직접 처리한다:
//   scan.req    웹 → 데몬  스펙트럼 스캔 요청 (key=value 줄: id, gain)
//   scan.json   데몬 → 웹  마지막 스캔 결과 (rs41_scan 의 JSON)
//   scan.status 데몬 → 웹  {"state":"running|done|error","id":..,"msg":..}
//   tune.req    웹 → 데몬  주파수 변경 요청 (id, freq_mhz)
//   tune.res    데몬 → 웹  {"ok":..,"id":..,"freq_mhz":..,"persisted":..,"msg":..}
//   rx.json     데몬 → 웹  현재 수신 상태 {"freq_mhz":..,"state":"rx|scan"}
// 모든 쓰기는 임시 파일 + rename (원자적).

#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

namespace rs41ctl {

namespace fs = std::filesystem;

struct Paths {
    std::string dir;
    bool enabled() const { return !dir.empty(); }
    std::string scan_req() const { return dir + "/scan.req"; }
    std::string scan_json() const { return dir + "/scan.json"; }
    std::string scan_status() const { return dir + "/scan.status"; }
    std::string tune_req() const { return dir + "/tune.req"; }
    std::string tune_res() const { return dir + "/tune.res"; }
    std::string rx_json() const { return dir + "/rx.json"; }
    std::string scan_ident() const { return dir + "/scan_ident.json"; }  // 피크별 모델 판별 결과 (rs41_scan)
};

inline std::string default_control_dir(const std::string& control_dir, const std::string& output_dir) {
    if (!control_dir.empty()) return control_dir;
    if (!output_dir.empty()) return output_dir + "/ctl";
    return "";
}

inline bool exists(const std::string& p) {
    std::error_code ec;
    return fs::exists(p, ec);
}

inline std::string read_file(const std::string& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return "";
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

inline bool write_atomic(const std::string& path, const std::string& text) {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
        if (!o) return false;
        o << text;
        if (!o) return false;
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    return !ec;
}

inline void remove_file(const std::string& p) {
    std::error_code ec;
    fs::remove(p, ec);
}

// 파일을 마지막으로 쓴 지 몇 초 지났는지. 없으면 -1.
inline double age_seconds(const std::string& p) {
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    if (ec) return -1;
    return std::chrono::duration<double>(fs::file_time_type::clock::now() - t).count();
}

inline std::map<std::string, std::string> parse_kv(const std::string& text) {
    std::map<std::string, std::string> m;
    std::istringstream is(text);
    std::string line;
    while (std::getline(is, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        m[line.substr(0, eq)] = line.substr(eq + 1);
    }
    return m;
}

inline std::string new_request_id() {
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count();
    return std::to_string(ms);
}

inline std::string fmt_freq(double mhz) {
    char b[32];
    std::snprintf(b, sizeof b, "%.3f", mhz);
    return b;
}

// 설정 파일 텍스트에서 freq= 를 바꾼다. 유효한 `scan=` 줄은 주석 처리한다(scan 목록이 있으면 freq 보다 우선하므로).
// freq 줄이 없으면 맨 앞에 추가한다. 다른 줄은 그대로 둔다.
inline std::string replace_freq_in_conf(const std::string& text, double mhz) {
    std::istringstream is(text);
    std::string line, out;
    bool replaced = false;
    const std::string f = fmt_freq(mhz);
    auto key_of = [](const std::string& l) {
        size_t i = 0;
        while (i < l.size() && (l[i] == ' ' || l[i] == '\t')) ++i;
        if (i >= l.size() || l[i] == '#' || l[i] == ';' || l[i] == '[') return std::string();
        const auto eq = l.find('=', i);
        if (eq == std::string::npos) return std::string();
        std::string k = l.substr(i, eq - i);
        while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
        for (auto& c : k) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return k;
    };
    while (std::getline(is, line)) {
        const bool cr = !line.empty() && line.back() == '\r';
        if (cr) line.pop_back();
        const std::string k = key_of(line);
        if ((k == "freq" || k == "frequency") && !replaced) {
            line = "freq=" + f;
            replaced = true;
        } else if (k == "freq" || k == "frequency") {
            line = "# " + line + "   # (웹에서 주파수 변경으로 비활성화)";
        } else if (k == "scan") {
            line = "# " + line + "   # (웹에서 주파수 변경으로 비활성화)";
        }
        out += line + (cr ? "\r\n" : "\n");
    }
    if (!replaced) out = "freq=" + f + "\n" + out;
    return out;
}

// key=value 한 줄을 바꾸거나(첫 번째), 없으면 add_if_missing 일 때 맨 앞에 넣는다. 나머지 같은 키는 주석 처리.
inline std::string replace_key_in_conf(const std::string& text, const std::string& key, const std::string& value,
                                       bool add_if_missing) {
    std::istringstream is(text);
    std::string line, out;
    bool replaced = false;
    while (std::getline(is, line)) {
        const bool cr = !line.empty() && line.back() == '\r';
        if (cr) line.pop_back();
        size_t i = 0;
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
        std::string k;
        if (i < line.size() && line[i] != '#' && line[i] != ';' && line[i] != '[') {
            const auto eq = line.find('=', i);
            if (eq != std::string::npos) {
                k = line.substr(i, eq - i);
                while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
                for (auto& c : k) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
        }
        if (k == key && !replaced) {
            line = key + "=" + value;
            replaced = true;
        } else if (k == key) {
            line = "# " + line + "   # (웹에서 변경으로 비활성화)";
        }
        out += line + (cr ? "\r\n" : "\n");
    }
    if (!replaced && add_if_missing) out = key + "=" + value + "\n" + out;
    return out;
}

// 설정 파일에 model= 저장 (rs41 이고 키가 없으면 그대로 둔다: 기본값이 rs41).
inline bool persist_model(const std::string& conf_path, const std::string& model, std::string& err) {
    if (conf_path.empty()) { err = "설정 파일 없이 실행 중"; return false; }
    const std::string cur = read_file(conf_path);
    if (cur.empty()) { err = "설정 파일을 읽을 수 없습니다: " + conf_path; return false; }
    const std::string next = replace_key_in_conf(cur, "model", model, model != "rs41");
    if (next == cur) return true;
    std::ofstream o(conf_path, std::ios::binary | std::ios::trunc);
    if (!o) { err = "설정 파일에 쓸 수 없습니다 (권한): " + conf_path; return false; }
    o << next;
    o.flush();
    return static_cast<bool>(o);
}

// 설정 파일에 freq= 를 저장 (제자리 덮어쓰기: 파일 쓰기 권한만 있으면 됨).
inline bool persist_freq(const std::string& conf_path, double mhz, std::string& err) {
    if (conf_path.empty()) { err = "설정 파일 없이 실행 중이라 저장하지 못했습니다"; return false; }
    const std::string cur = read_file(conf_path);
    if (cur.empty()) { err = "설정 파일을 읽을 수 없습니다: " + conf_path; return false; }
    const std::string next = replace_freq_in_conf(cur, mhz);
    std::ofstream o(conf_path, std::ios::binary | std::ios::trunc);
    if (!o) {
        err = "설정 파일에 쓸 수 없습니다 (권한): " + conf_path +
              "  → sudo chgrp rs41 " + conf_path + " && sudo chmod 664 " + conf_path;
        return false;
    }
    o << next;
    o.flush();
    if (!o) { err = "설정 파일 쓰기 실패: " + conf_path; return false; }
    return true;
}

}  // namespace rs41ctl
