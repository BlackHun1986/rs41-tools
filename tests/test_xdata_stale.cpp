// T-14 회귀 시험: 수신기는 프레임에 실제로 실려 온 XDATA 만 기록하고(이어 쓰기 금지),
// 웹 뷰어의 StaleXdataFilter 는 옛 CSV 의 반복(이어 쓴) EG 패킷을 걸러낸다.
#include "rs41_rx_runtime.hpp"
#include <iostream>

static int fail = 0;
#define EXPECT(c, msg) do { if (!(c)) { std::cerr << "FAIL " << msg << "\n"; ++fail; } } while (0)

static rs41::Telemetry frame(int n, const std::string& aux) {
    rs41::Telemetry t;
    t.serial = "W2350483";
    t.frame = n;
    t.timestamp = "2026-11-29T10:25:0" + std::to_string(n % 10) + ".000Z";
    t.temp = 10.0;
    t.aux_data = aux;
    return t;
}

int main() {
    const std::string A1 = "4C013121088ED5D747088A00";
    const std::string A1b = "4C013221088ED5D747088A00";  // 카운트만 다름
    const std::string A2 = "4C0231240896D5B20708A400";
    {
        rs41rx::FrameHandlers h;
        h.echo_live = false;
        auto f1 = frame(1, A1 + "#" + A2);
        rs41rx::emit_frame(f1, "", h);
        EXPECT(f1.eg[0].has && f1.eg[1].has, "첫 프레임 EG 1,2");
        auto f2 = frame(2, "");  // XDATA 없는 프레임
        f2.temp = NAN;           // PTU 는 이어 써도 됨
        rs41rx::emit_frame(f2, "", h);
        EXPECT(f2.aux_data.empty(), "XDATA 없는 프레임에 aux 가 이어 써졌음: " + f2.aux_data);
        EXPECT(!f2.eg[0].has && !f2.eg[1].has && !f2.has_eg, "XDATA 없는 프레임에 EG 가 이어 써졌음");
        EXPECT(f2.temp == 10.0, "PTU(온도) 이어 쓰기는 유지");
        auto f3 = frame(3, A1b);  // 모듈 1만
        rs41rx::emit_frame(f3, "", h);
        EXPECT(f3.eg[0].has && !f3.eg[1].has, "모듈 1만 온 프레임에 모듈 2가 생기면 안 됨");
        if (!fail) std::cout << "  [OK] 수신기: XDATA 이어 쓰기 없음 (PTU 는 유지)\n";
    }
    {
        const int before = fail;
        rs41::StaleXdataFilter f;
        std::vector<rs41::Telemetry> rows = {frame(1, A1 + "#" + A2), frame(2, A1 + "#" + A2),
                                             frame(3, A1b + "#" + A2), frame(4, A1b)};
        for (auto& r : rows) { rs41::fill_xdata_fields(r); f.apply(r); }
        EXPECT(!rows[0].xdata_stale && rows[0].eg[0].has, "첫 행은 그대로");
        EXPECT(rows[1].xdata_stale && !rows[1].eg[0].has && !rows[1].eg[1].has && !rows[1].has_eg,
               "똑같은 행은 반복으로 표시하고 EG 를 비움");
        EXPECT(rows[2].xdata_stale && rows[2].eg[0].has && !rows[2].eg[1].has, "모듈 1 새 값, 모듈 2 반복");
        EXPECT(rows[3].xdata_stale && !rows[3].eg[0].has, "직전 슬롯 값(A1b)과 같으면 반복");
        EXPECT(f.stale_rows == 3, "반복 행 수 " + std::to_string(f.stale_rows));
        // 존데가 바뀌면 처음부터
        auto other = frame(5, A1b);
        other.serial = "X1234567";
        rs41::fill_xdata_fields(other);
        f.apply(other);
        EXPECT(!other.xdata_stale, "다른 존데는 새로 시작");
        if (fail == before) std::cout << "  [OK] 뷰어: 반복 XDATA 표시\n";
    }
    if (fail) { std::cerr << "실패: " << fail << "\n"; return 1; }
    std::cout << "T-14 XDATA 이어 쓰기 시험 통과.\n";
    return 0;
}
