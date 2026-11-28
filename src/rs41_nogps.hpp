#pragma once

// GPS 없이 디코딩되는 RS41 프레임 처리.
//
// rs41mod --json 은 GPS 시각/위치 패킷의 CRC 가 맞을 때만 JSON 줄을 낸다. 존데가 실내에 있어
// GPS 를 못 잡았으면(위성 0개, 날짜 1980-01-06) 프레임은 정상 복호되는데도 JSON 이 하나도 안 나온다.
// 그래서 rs41mod 의 텍스트 출력(-vv: 프레임 줄 + XDATA 줄)을 같이 읽어,
// "위치(lat:)가 없는 프레임" 을 일련번호/프레임/온도/습도/기압/배터리/XDATA 로 복원한다 (gps_valid=false, sats=0).
// GPS 가 잡힌 프레임은 이전과 같이 JSON 줄이 처리하며, 텍스트 줄은 무시한다 (중복 없음).
//
// 텍스트 형식 (rs1729/RS demod/mod/rs41mod.c, prn_frm/prn_gpstime/prn_gpspos/prn_ptu):
//   [  680] (W2350483) (3.0 V)  Sun 1980-01-06 00:00:00.000 (W 0)   T=23.0C  RH2=37%
//   [  680]  0x11: 00 00 ...  : fq 405300          (16바이트 서브프레임 덤프 + 설명)
//    # xdata = <ASCII 헥스> # <다음 블록>          (XDATA, JSON 의 "aux" 와 같은 내용)

#include "rs41_common.hpp"

#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sstream>
#include <string>
#include <vector>

namespace rs41 {

// "[  680]" 로 시작하는 프레임/덤프 줄 또는 "# xdata =" 줄이면 true. (저널에 그대로 찍지 않는다.)
inline bool is_frame_text_line(const std::string& s) {
    if (s.size() >= 3 && s[0] == '[') {
        size_t i = 1;
        while (i < s.size() && s[i] == ' ') ++i;
        const size_t d0 = i;
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
        if (i > d0 && i < s.size() && s[i] == ']') return true;
    }
    return s.compare(0, 7, "# xdata") == 0;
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

// 프레임 한 줄 → 숫자. key 바로 뒤의 숫자를 읽는다. 없으면 false.
inline bool text_number_after(const std::string& s, const char* key, double& out) {
    const size_t p = s.find(key);
    if (p == std::string::npos) return false;
    const char* b = s.c_str() + p + std::strlen(key);
    char* e = nullptr;
    const double v = std::strtod(b, &e);
    if (e == b) return false;
    out = v;
    return true;
}

class NoGpsTracker {
public:
    // 텍스트 줄을 소비했으면 true. 완성된(내보낼) 프레임은 done 에 추가.
    bool feed_text(const std::string& line, std::vector<Telemetry>& done) {
        const std::string s = trim(line);
        if (s.empty()) return false;
        if (s[0] == '#') {
            const size_t p = s.find("xdata =");
            if (p == std::string::npos) return false;
            if (open_) {
                std::string v = trim(s.substr(p + 7));
                // " # " 로 이어진 블록 → rs41mod JSON 의 aux 와 같은 "#" 구분
                std::string out;
                for (size_t i = 0; i < v.size();) {
                    if (v.compare(i, 3, " # ") == 0) { out.push_back('#'); i += 3; }
                    else out.push_back(v[i++]);
                }
                cur_.aux_data = out;
            }
            return true;
        }
        if (s[0] != '[') return false;
        size_t i = 1;
        while (i < s.size() && s[i] == ' ') ++i;
        const size_t d0 = i;
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
        if (i == d0 || i >= s.size() || s[i] != ']') return false;
        const int frame = std::atoi(s.substr(d0, i - d0).c_str());
        const std::string rest = trim(s.substr(i + 1));

        if (rest.compare(0, 2, "0x") == 0) {  // 서브프레임 덤프 줄 (뒤에 설명이 붙을 수 있음)
            if (open_ && cur_.frame == frame) parse_info_tokens(rest);
            return true;
        }
        if (rest.empty() || rest[0] != '(') return true;  // 알 수 없는 [n] 줄: 소비만

        // 새 프레임 줄: 이전 프레임을 마무리
        flush_into(done);
        const size_t close = rest.find(')');
        if (close == std::string::npos) return true;
        const std::string id = trim(rest.substr(1, close - 1));
        const std::string body = rest.substr(close + 1);
        if (id.empty()) return true;                        // 아직 ID 를 못 읽음
        if (body.find("lat:") != std::string::npos) return true;  // GPS 위치 있음 → JSON 줄이 처리
        if (body.find("[ERROR]") != std::string::npos) return true;
        // CRC 오류 표시 [01010] 가 붙은 프레임은 값이 믿을 수 없다.
        for (size_t p = body.find('['); p != std::string::npos; p = body.find('[', p + 1)) {
            if (p + 6 < body.size() && body[p + 6] == ']') {
                bool bits = true;
                for (int k = 1; k <= 5; ++k) bits = bits && (body[p + k] == '0' || body[p + k] == '1');
                if (bits) return true;
            }
        }

        cur_ = Telemetry{};
        cur_.serial = id;
        cur_.frame = frame;
        cur_.timestamp = utc_now_iso();
        cur_.type = "RS41";
        cur_.sats = 0;
        cur_.gps_valid = false;
        cur_.freq_mhz = default_freq_mhz;
        // 존데는 형식/주파수를 51프레임에 한 번쯤만 알려주므로 같은 존데에서는 기억해 둔다.
        if (id != known_id_) { known_id_ = id; known_type_.clear(); known_freq_ = NAN; }
        if (!known_type_.empty()) cur_.type = known_type_;
        if (std::isfinite(known_freq_)) cur_.freq_mhz = known_freq_;
        open_ = true;
        opened_ = std::chrono::steady_clock::now();

        double v = 0;
        {   // "(3.0 V)" 만 배터리 ("(W 0)" 같은 다른 괄호는 제외)
            const size_t pv = body.find(" V)");
            const size_t po = (pv == std::string::npos) ? std::string::npos : body.rfind('(', pv);
            if (po != std::string::npos) {
                const double b = std::atof(body.c_str() + po + 1);
                if (valid_batt(b)) cur_.batt_v = b;
            }
        }
        if (text_number_after(body, " T=", v)) cur_.temp = v;
        if (text_number_after(body, "RH2=", v)) cur_.humidity = v;
        else if (text_number_after(body, "_RH=", v)) cur_.humidity = v;
        if (text_number_after(body, " P=", v)) cur_.pressure = v;
        parse_info_tokens(body);
        return true;
    }

    // JSON(GPS 있음) 이 같은 프레임을 이미 줬으면 텍스트 쪽은 버린다.
    void drop_frame(int frame) {
        if (open_ && cur_.frame == frame) open_ = false;
    }

    // due_ms 보다 오래된 대기 프레임을 내보낸다 (force 면 무조건).
    void flush_due(std::vector<Telemetry>& done, bool force, int due_ms = 400) {
        if (!open_) return;
        const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - opened_).count();
        if (force || age >= due_ms) flush_into(done);
    }

    bool pending() const { return open_; }

    double default_freq_mhz = NAN;  // 존데가 fq 를 아직 안 알려줬을 때 쓸 수신 주파수

private:
    void flush_into(std::vector<Telemetry>& done) {
        if (!open_) return;
        open_ = false;
        done.push_back(cur_);
    }

    void parse_info_tokens(const std::string& s) {
        double v = 0;
        // ": fq 405300" (kHz)
        const size_t pf = s.find(": fq ");
        if (pf != std::string::npos) {
            v = std::atof(s.c_str() + pf + 5);
            if (v > 300000.0) { cur_.freq_mhz = v / 1000.0; known_freq_ = cur_.freq_mhz; }
        }
        // ": RS41-SG" / ": RS41-SGP" / ": RS41-SGM"
        const size_t pt = s.find(": RS41-");
        if (pt != std::string::npos) {
            size_t e = pt + 2;
            while (e < s.size() && !std::isspace(static_cast<unsigned char>(s[e]))) ++e;
            cur_.type = s.substr(pt + 2, e - pt - 2);
            known_type_ = cur_.type;
        }
        // ": bt 510.0min" (분)
        const size_t pb = s.find(": bt ");
        if (pb != std::string::npos) {
            v = std::atof(s.c_str() + pb + 5);
            if (v >= 0 && v < 100000) {
                cur_.bt_seconds = static_cast<int>(v * 60.0 + 0.5);
                cur_.burst_timer = format_burst_timer(cur_.bt_seconds);
            }
        }
    }

    Telemetry cur_;
    std::string known_id_, known_type_;
    double known_freq_ = NAN;
    bool open_ = false;
    std::chrono::steady_clock::time_point opened_{};
};

inline std::string json_str_escape(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o.push_back('\\'); o.push_back(static_cast<char>(c)); }
        else if (c < 0x20) o.push_back(' ');
        else o.push_back(static_cast<char>(c));
    }
    return o;
}

// rs41mod 의 JSON 과 같은 키 이름으로, 웹 뷰어(UDP)에 보낼 한 줄. lat/lon/alt 는 넣지 않는다.
inline std::string nogps_json_line(const Telemetry& t) {
    std::ostringstream o;
    o << "{ \"type\": \"RS41\", \"frame\": " << t.frame << ", \"id\": \"" << json_str_escape(t.serial)
      << "\", \"datetime\": \"" << json_str_escape(t.timestamp) << "\", \"gps_valid\": false, \"sats\": 0";
    if (valid_batt(t.batt_v)) o << ", \"batt\": " << fmt_num(t.batt_v, 2);
    if (valid_temp(t.temp)) o << ", \"temp\": " << fmt_num(t.temp, 1);
    if (valid_humidity(t.humidity)) o << ", \"humidity\": " << fmt_num(t.humidity, 1);
    if (valid_pressure(t.pressure)) o << ", \"pressure\": " << fmt_num(t.pressure, 2);
    if (!t.aux_data.empty()) o << ", \"aux\": \"" << json_str_escape(t.aux_data) << "\"";
    if (t.bt_seconds >= 0) o << ", \"bt\": " << t.bt_seconds;
    o << ", \"subtype\": \"" << json_str_escape(t.type.empty() ? "RS41" : t.type) << "\"";
    if (std::isfinite(t.freq_mhz)) o << ", \"tx_frequency\": " << static_cast<int>(t.freq_mhz * 1000.0 + 0.5);
    o << " }";
    return o.str();
}

}  // namespace rs41
