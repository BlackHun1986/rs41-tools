// T-15: 비행 자동 감지 (연속 N 프레임 상승=시작, 하강=끝) 시험. 합성 고도열.
#include "rs41_flight.hpp"
#include <iostream>

static int fail = 0;
#define EXPECT(c, msg) do { if (!(c)) { std::cerr << "FAIL " << msg << "\n"; ++fail; } } while (0)

static std::vector<rs41::Telemetry> make(const std::vector<double>& alts) {
    std::vector<rs41::Telemetry> v;
    for (size_t i = 0; i < alts.size(); ++i) {
        rs41::Telemetry t;
        t.serial = "S1";
        char b[64];
        std::snprintf(b, sizeof b, "2026-11-30T01:%02zu:%02zu.000Z", i / 60, i % 60);
        t.timestamp = b;
        t.lat = 37; t.lon = 127; t.alt = alts[i]; t.gps_valid = true;
        v.push_back(t);
    }
    return v;
}

int main() {
    std::vector<double> a;
    for (int i = 0; i < 30; ++i) a.push_back(100 + (i % 2 ? 1 : -1) * (i % 5));  // 지상 흔들림
    a[29] = 90;  // 마지막 지상 프레임은 직전보다 낮게 → 상승 구간은 29 에서 시작
    for (int i = 1; i <= 50; ++i) a.push_back(100 + 5 * i);                   // 상승 (index 30..79)
    for (int i = 1; i <= 20; ++i) a.push_back(350 - 10 * i);                  // 하강 (80..99)
    const auto rows = make(a);
    rs41flight::Config c;
    auto f = rs41flight::detect_flights(rows, c);
    EXPECT(f.size() == 1, "비행 1개");
    if (f.size() == 1) {
        EXPECT(f[0].start == 29, "시작 = 상승 직전 프레임 29, 실제 " + std::to_string(f[0].start));
        EXPECT(f[0].peak == 79, "최고점 79");
        EXPECT(f[0].end == 89, "끝 = 10번째 하강 프레임 89, 실제 " + std::to_string(f[0].end));
        EXPECT(f[0].complete, "완료");
    }
    c.end_at_peak = true;
    f = rs41flight::detect_flights(rows, c);
    EXPECT(f.size() == 1 && f[0].end == 79, "flight_end=peak → 79");
    c.end_at_peak = false;
    // 하강 9번만: 진행 중
    std::vector<double> b(a.begin(), a.begin() + 89);
    f = rs41flight::detect_flights(make(b), c);
    EXPECT(f.size() == 1 && !f[0].complete && f[0].end == 88, "하강 9번 → 진행 중");
    // N=60 이면 50번 상승으로는 시작 안 함
    c.n_frames = 60;
    EXPECT(rs41flight::detect_flights(rows, c).empty(), "N=60 이면 비행 없음");
    // GPS 없는 프레임은 세지 않음 (사이에 끼어도 연속으로 본다)
    c.n_frames = 10;
    auto r2 = rows;
    r2[40].gps_valid = false;
    f = rs41flight::detect_flights(r2, c);
    EXPECT(f.size() == 1 && f[0].start == 29, "GPS 없는 프레임은 건너뜀");
    // 위성 0 (얼어붙은 옛 위치) 은 GPS 없음
    auto r3 = rows;
    for (auto& r : r3) r.sats = 0;
    EXPECT(rs41flight::detect_flights(r3, c).empty(), "sats=0 프레임은 세지 않음");
    // 실내 흔들림: 12 m 만 오르고 내려오면 비행 아님 (min_ascent_m=100)
    std::vector<double> small;
    for (int i = 0; i < 12; ++i) small.push_back(100 + i);
    for (int i = 0; i < 12; ++i) small.push_back(111 - i);
    EXPECT(rs41flight::detect_flights(make(small), c).empty(), "12 m 상승은 비행 아님");
    // 비행 중 GPS 가 15분 끊기면 끊기기 직전에서 닫음
    auto r4 = make(a);
    for (size_t i = 50; i < r4.size(); ++i) {
        char b2[64];
        const size_t t = i + 900;
        std::snprintf(b2, sizeof b2, "2026-11-30T01:%02zu:%02zu.000Z", t / 60, t % 60);
        r4[i].timestamp = b2;
    }
    f = rs41flight::detect_flights(r4, c);
    EXPECT(!f.empty() && f[0].lost && f[0].end == 49, "GPS 끊김으로 닫힘");
    // GPS 오류: 초속 80 m "상승" 은 세지 않음
    std::vector<double> fast;
    for (int i = 0; i < 40; ++i) fast.push_back(100 + 80.0 * i);
    for (int i = 0; i < 20; ++i) fast.push_back(3200 - 10.0 * i);
    EXPECT(rs41flight::detect_flights(make(fast), c).empty(), "80 m/s 상승은 비행 아님");
    // 76 km 근처에서 천천히 "오르는" GPS 오류
    std::vector<double> high;
    for (int i = 0; i < 40; ++i) high.push_back(76600 + 5.0 * i);
    EXPECT(rs41flight::detect_flights(make(high), c).empty(), "50 km 위 GPS 는 무시");
    EXPECT(std::abs(rs41flight::dewpoint_c(20, 50) - 9.26) < 0.1, "이슬점");
    EXPECT(std::abs(rs41flight::geopotential_m(10000, 45) - 9984.3) < 5, "지오퍼텐셜");
    if (fail) { std::cerr << "실패: " << fail << "\n"; return 1; }
    std::cout << "T-15 비행 감지 시험 통과.\n";
    return 0;
}
