// EG (0x4C) XDATA 변환 단위 시험.
// samples/eg_xdata_4C01_reference.csv 의 16행과 표시 정밀도로 비교한다.

#include "xdata.hpp"
#include "rs41_csv.hpp"
#include "rs41_nogps.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

struct Row {
    std::string raw;
    int count = 0;
    double battery = 0, tint = 0, volt = 0, stemp = 0;
    std::string reserved;
};

static std::string trim_cr(std::string s) {
    if (!s.empty() && s.back() == '\r') s.pop_back();
    return s;
}

static bool starts_with_ci(const std::string& s, const char* pfx) {
    const std::string low = rs41::to_lower(s);
    return low.compare(0, std::strlen(pfx), pfx) == 0;
}

static bool load_reference(const std::string& path, std::vector<Row>& out, std::string& err) {
    std::ifstream in(path);
    if (!in) {
        err = "cannot open " + path;
        return false;
    }
    std::string line;
    while (std::getline(in, line)) {
        line = trim_cr(line);
        if (!starts_with_ci(rs41::trim(line), "xdata=")) continue;
        auto cols = rs41::split_csv_line(line);
        if (cols.size() < 10) {
            err = "short row: " + line;
            return false;
        }
        Row r;
        r.raw = rs41::trim(cols[0]);
        try {
            r.count = std::stoi(rs41::trim(cols[4]));
            r.battery = std::stod(rs41::trim(cols[5]));
            r.tint = std::stod(rs41::trim(cols[6]));
            r.volt = std::stod(rs41::trim(cols[7]));
            r.stemp = std::stod(rs41::trim(cols[8]));
            r.reserved = rs41::trim(cols[9]);
        } catch (...) {
            err = "parse error: " + line;
            return false;
        }
        out.push_back(std::move(r));
    }
    return true;
}

static bool close_to(double a, double b, double eps) {
    return std::fabs(a - b) <= eps;
}

int main(int argc, char** argv) {
    std::string path = (argc > 1) ? argv[1] : "samples/eg_xdata_4C01_reference.csv";
    std::vector<Row> rows;
    std::string err;
    if (!load_reference(path, rows, err)) {
        std::cerr << err << "\n";
        return 2;
    }
    if (rows.size() != 16) {
        std::cerr << "expected 16 sample rows, got " << rows.size() << "\n";
        return 1;
    }

    int fail = 0;
    auto check = [&](const std::string& raw) {
        const auto e = rs41::parse_eg_xdata(raw);
        return e;
    };

    // Prefix / case variants on the first row
    const std::string first_hex = "4C01700CCD67E0D1E90BE700";
    const std::string variants[] = {
        "xdata=4C01700CCD67E0D1E90BE700",
        "XDATA=4c01700ccd67e0d1e90be700",
        "  xData=4C01700CCD67E0D1E90BE700  ",
        first_hex,
        "4c01700ccd67e0d1e90be700",
    };
    for (const auto& v : variants) {
        const auto e = check(v);
        if (!e.ok || e.count != 7 || !close_to(e.battery_v, 0.12, 1e-9) ||
            !close_to(e.internal_temp_c, -129.53, 1e-9) ||
            !close_to(e.voltage_v, -0.608985, 5e-7) ||
            !close_to(e.sensor_temp_c, 30.47, 1e-9) || e.reserved != "00") {
            std::cerr << "FAIL variant: [" << v << "]\n";
            ++fail;
        } else {
            std::cout << "  [OK] variant " << v.substr(0, 24) << "...\n";
        }
    }

    {
        const auto* dec = rs41::XdataRegistry::instance().find(0x4C);
        if (!dec || dec->field_defs().size() != 5 || dec->field_defs()[0].key != "battery_v" ||
            dec->field_defs()[2].key != "voltage_v" || dec->field_defs()[2].name != "가스 센서 전압" ||
            dec->field_defs()[3].key != "gas_ppb" || dec->field_defs()[3].unit != "ppb") {
            std::cerr << "FAIL field_defs()\n";
            ++fail;
        } else {
            std::cout << "  [OK] field_defs() 5 fields\n";
        }
    }

    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        const auto e = rs41::parse_eg_xdata(r.raw);
        bool ok = e.ok;
        ok = ok && e.count == r.count;
        ok = ok && close_to(e.battery_v, r.battery, 1e-9);
        ok = ok && close_to(e.internal_temp_c, r.tint, 1e-9);
        ok = ok && close_to(e.voltage_v, r.volt, 5e-7);
        ok = ok && close_to(e.sensor_temp_c, r.stemp, 1e-9);
        ok = ok && e.reserved == r.reserved;
        // decoder registry
        const std::string dec = rs41::XdataRegistry::instance().decode_block(0x4C, e.hex);
        ok = ok && dec.find("batt=") != std::string::npos;
        const auto fs = rs41::decoded_fields_for_hex(e.hex);
        ok = ok && fs.size() == 5;
        if (fs.size() == 5) {
            ok = ok && fs[0].key == "battery_v" && close_to(fs[0].value, r.battery, 1e-9) && fs[0].unit == "V";
            ok = ok && fs[1].key == "internal_temp_c" && close_to(fs[1].value, r.tint, 1e-9);
            ok = ok && fs[2].key == "voltage_v" && close_to(fs[2].value, r.volt, 5e-7) && fs[2].valid;
            ok = ok && fs[3].key == "gas_ppb" && close_to(fs[3].value, rs41::eg_gas_ppb(e.voltage_v), 1e-9) &&
                 fs[3].unit == "ppb";
            ok = ok && fs[4].key == "sensor_temp_c" && close_to(fs[4].value, r.stemp, 1e-9);
        }

        if (!ok) {
            std::cerr << "FAIL row " << (i + 1) << " " << r.raw << "\n";
            std::cerr << "  got cnt=" << e.count << " batt=" << e.battery_v
                      << " Tint=" << e.internal_temp_c << " V=" << e.voltage_v
                      << " Ts=" << e.sensor_temp_c << " r=" << e.reserved
                      << " ok=" << e.ok << "\n";
            std::cerr << "  exp cnt=" << r.count << " batt=" << r.battery
                      << " Tint=" << r.tint << " V=" << r.volt
                      << " Ts=" << r.stemp << " r=" << r.reserved << "\n";
            ++fail;
        } else {
            std::cout << "  [OK] row " << (i + 1) << " cnt=" << e.count
                      << " V=" << rs41::fmt_num(e.voltage_v, 6) << "\n";
        }
    }

    // ----- 모듈 3세트 체인 -----
    auto close = [](double a, double b, double eps) {
        return std::fabs(a - b) <= eps;
    };
    auto hex_of = [](int daisy, int count, int batt_cv, int tint_cc, int32_t adc, int st_cc,
                     int reserved = 0) {
        char buf[40];
        std::snprintf(buf, sizeof(buf), "4C%02X%X%03X%04X%06X%04X%02X", daisy & 0xFF, count & 0xF,
                      batt_cv & 0xFFF, static_cast<unsigned>(static_cast<uint16_t>(tint_cc)),
                      static_cast<unsigned>(adc & 0xFFFFFF),
                      static_cast<unsigned>(static_cast<uint16_t>(st_cc)), reserved & 0xFF);
        return std::string(buf);
    };
    // 모듈1: 참조표 1행 값. 모듈2/3: 깔끔한 합성 값.
    const std::string h1 = "4C01700CCD67E0D1E90BE700";
    const int adc2 = static_cast<int>(std::lround(1.0 * 8388608.0 / 2.5));  // 1.0 V
    const int adc3 = static_cast<int>(std::lround(0.5 * 8388608.0 / 2.5));  // 0.5 V
    const std::string h2 = hex_of(2, 1, 330, 2150, adc2, 2200, 0);
    const std::string h3 = hex_of(3, 2, 285, 1800, adc3, 1925, 0xAA);
    const std::string chained = h1 + "#" + h2 + "#" + h3;

    {
        rs41::Telemetry t;
        t.aux_data = chained;
        rs41::fill_xdata_fields(t);
        auto chk = [&](const rs41::EgModule& m, int idx, int cnt, double batt, double tint,
                       double volt, double st, const char* tag) {
            if (!m.has || m.index != idx) {
                std::cerr << "FAIL " << tag << " missing/index got has=" << m.has
                          << " idx=" << m.index << "\n";
                return false;
            }
            bool ok = (m.count == cnt) && close(m.battery_v, batt, 1e-9) &&
                      close(m.internal_temp_c, tint, 1e-9) && close(m.voltage_v, volt, 5e-7) &&
                      close(m.sensor_temp_c, st, 1e-9);
            if (!ok) {
                std::cerr << "FAIL " << tag << " values batt=" << m.battery_v
                          << " Tint=" << m.internal_temp_c << " V=" << m.voltage_v
                          << " Ts=" << m.sensor_temp_c << " cnt=" << m.count << "\n";
            }
            return ok;
        };
        if (!chk(t.eg[0], 1, 7, 0.12, -129.53, -0.608985, 30.47, "mod1") ||
            !chk(t.eg[1], 2, 1, 3.30, 21.50, 1.0, 22.00, "mod2") ||
            !chk(t.eg[2], 3, 2, 2.85, 18.00, 0.5, 19.25, "mod3")) {
            ++fail;
        } else if (!t.has_eg || !close(t.eg_battery_v, 0.12, 1e-9)) {
            std::cerr << "FAIL legacy fields should mirror module 1\n";
            ++fail;
        } else {
            std::cout << "  [OK] 4C01#4C02#4C03 체인 → 모듈 1/2/3 분리\n";
        }
        // 모듈 2만 빠진 프레임 (1과 3)
        t = rs41::Telemetry{};
        t.aux_data = h1 + "#" + h3;
        rs41::fill_xdata_fields(t);
        if (!(t.eg[0].has && !t.eg[1].has && t.eg[2].has && t.eg[2].index == 3 &&
              close(t.eg[2].battery_v, 2.85, 1e-9))) {
            std::cerr << "FAIL sparse 1+3 assignment\n";
            ++fail;
        } else {
            std::cout << "  [OK] 4C01#4C03 → 슬롯 1,3 (2는 비어 있음)\n";
        }
    }

    // 같은 4C01 이 세 번이면 같은 모듈이 연달아 보낸 것: 슬롯 1 에 마지막 것만, 2/3 은 비움
    {
        // 값을 조금만 바꿔 구분 (배터리만 다름, daisy 는 모두 01)
        const std::string a = hex_of(1, 1, 100, 1000, 0, 1000, 0);  // 1.00 V batt, 10C
        const std::string b = hex_of(1, 2, 200, 1100, 0, 1100, 0);
        const std::string c = hex_of(1, 3, 300, 1200, 0, 1200, 0);
        rs41::Telemetry t;
        t.aux_data = a + "#" + b + "#" + c;
        rs41::fill_xdata_fields(t);
        if (!(t.eg[0].has && !t.eg[1].has && !t.eg[2].has && t.eg[0].daisy_index == 1 &&
              t.eg[0].count == 3 && close(t.eg[0].battery_v, 3.00, 1e-9))) {
            std::cerr << "FAIL duplicate daisy index must stay in its own slot. "
                      << "has=" << t.eg[0].has << t.eg[1].has << t.eg[2].has
                      << " b0=" << t.eg[0].battery_v << "\n";
            ++fail;
        } else {
            std::cout << "  [OK] 동일 4C01 세 블록 → 슬롯 1 (마지막 패킷), 2/3 비어 있음\n";
        }
    }

    // 실측 회귀 (2026-11-29T09:02:27Z frame 24333): 4C01 cnt0, 4C02 cnt5, 4C01 cnt1
    // 예전에는 위치로 넣어 두 번째 4C01 이 EG 3 에 들어갔다.
    {
        rs41::Telemetry t;
        t.aux_data = "4C010122092ED5B756098700#4C0251230916D5BAC3095900#4C011122092ED5B89C098700";
        rs41::fill_xdata_fields(t);
        if (!(t.eg[0].has && t.eg[1].has && !t.eg[2].has && t.eg[0].daisy_index == 1 &&
              t.eg[0].count == 1 && t.eg[1].daisy_index == 2 && t.eg[1].count == 5)) {
            std::cerr << "FAIL frame 24333 regression: has=" << t.eg[0].has << t.eg[1].has << t.eg[2].has
                      << " c0=" << t.eg[0].count << " c1=" << t.eg[1].count << "\n";
            ++fail;
        } else {
            std::cout << "  [OK] 실측 4C01#4C02#4C01 → EG1=01(cnt1), EG2=02, EG3 없음\n";
        }
    }

    // 실측 (frame 8810): 4C01 두 번, 4C02 없음 → EG 2 에 모듈 1 값이 들어가면 안 된다
    {
        rs41::Telemetry t;
        t.aux_data = "4C01814B08B4D5C27608DF00#4C01914B08B4D5C3E108DF00";
        rs41::fill_xdata_fields(t);
        if (!(t.eg[0].has && !t.eg[1].has && !t.eg[2].has && t.eg[0].count == 9)) {
            std::cerr << "FAIL frame 8810 regression\n";
            ++fail;
        } else {
            std::cout << "  [OK] 실측 4C01#4C01 → EG1 만 (cnt9), EG2 비어 있음\n";
        }
    }

    // 범위 밖 번호(4C05)는 어느 슬롯에도 넣지 않는다
    {
        rs41::Telemetry t;
        t.aux_data = hex_of(5, 1, 290, 2300, 0, 2400, 0) + "#" + hex_of(1, 1, 290, 2300, 0, 2400, 0);
        rs41::fill_xdata_fields(t);
        if (!(t.eg[0].has && !t.eg[1].has && !t.eg[2].has)) {
            std::cerr << "FAIL out-of-range daisy index\n";
            ++fail;
        } else {
            std::cout << "  [OK] 4C05 (범위 밖) 무시\n";
        }
    }

    // 0부터 세는 인덱스 4C00#4C01#4C02
    {
        const std::string a = hex_of(0, 1, 110, 1000, 0, 1000, 0);
        const std::string b = hex_of(1, 1, 220, 1000, 0, 1000, 0);
        const std::string c = hex_of(2, 1, 330, 1000, 0, 1000, 0);
        rs41::Telemetry t;
        t.aux_data = a + "#" + b + "#" + c;
        rs41::fill_xdata_fields(t);
        if (!(t.eg[0].has && t.eg[1].has && t.eg[2].has && t.eg[0].daisy_index == 0 &&
              t.eg[0].index == 1 && close(t.eg[0].battery_v, 1.10, 1e-9) &&
              close(t.eg[1].battery_v, 2.20, 1e-9) && close(t.eg[2].battery_v, 3.30, 1e-9))) {
            std::cerr << "FAIL 0-based daisy mapping\n";
            ++fail;
        } else {
            std::cout << "  [OK] 4C00#4C01#4C02 → 0부터 세는 번호를 1/2/3 으로\n";
        }
    }

    // rs41mod JSON aux
    {
        const std::string js =
            std::string("{ \"type\": \"RS41\", \"frame\": 2001, \"id\": \"EG3CHAIN\", ") +
            "\"datetime\": \"2026-11-29T04:00:00.000Z\", \"lat\": 37.5, \"lon\": 127.1, "
            "\"alt\": 150.0, \"sats\": 8, \"batt\": 2.9, \"temp\": 11.4, \"humidity\": 43.0, "
            "\"freq\": 405300, \"aux\": \"" +
            chained + "\" }";
        rs41::Telemetry t;
        if (!rs41::telemetry_from_rs41mod_json(js, t)) {
            std::cerr << "FAIL json parse\n";
            ++fail;
        } else {
            rs41::fill_xdata_fields(t);
            if (!(t.eg[0].has && t.eg[1].has && t.eg[2].has && close(t.eg[1].voltage_v, 1.0, 5e-7) &&
                  close(t.eg[2].sensor_temp_c, 19.25, 1e-9))) {
                std::cerr << "FAIL json aux modules\n";
                ++fail;
            } else {
                std::cout << "  [OK] rs41mod JSON aux 체인\n";
            }
        }
    }

    // rs41mod -vv 텍스트: "# xdata = HEX # HEX # HEX"
    {
        rs41::NoGpsTracker tr;
        std::vector<rs41::Telemetry> done;
        const std::string frm =
            "[ 2001] (EG3CHAIN) (2.9 V)  Sun 2026-11-29 04:00:00.000 (W 8)   T=11.4C  RH2=43%";
        const std::string xd = " # xdata = " + h1 + " # " + h2 + " # " + h3;
        if (!tr.feed_text(frm, done)) {
            std::cerr << "FAIL text frame not consumed\n";
            ++fail;
        } else if (!tr.feed_text(xd, done)) {
            std::cerr << "FAIL # xdata line not consumed\n";
            ++fail;
        } else {
            // 다음 프레임이 와야 이전 프레임이 done 으로 나간다. 강제로 한 줄 더.
            const std::string frm2 =
                "[ 2002] (EG3CHAIN) (2.9 V)  Sun 2026-11-29 04:00:01.000 (W 8)   T=11.5C  RH2=43%";
            tr.feed_text(frm2, done);
            if (done.empty() || done.front().aux_data != chained) {
                std::cerr << "FAIL text aux got '"
                          << (done.empty() ? std::string("<none>") : done.front().aux_data)
                          << "'\n";
                ++fail;
            } else {
                rs41::fill_xdata_fields(done.front());
                if (!(done.front().eg[2].has && close(done.front().eg[2].battery_v, 2.85, 1e-9))) {
                    std::cerr << "FAIL text-derived modules\n";
                    ++fail;
                } else {
                    std::cout << "  [OK] rs41mod -vv # xdata = 체인\n";
                }
            }
        }
    }

    // CSV 왕복: 모듈 열이 맞고, 다시 읽어도 슬롯이 유지된다
    {
        rs41::Telemetry t;
        t.timestamp = "2026-11-29T04:00:00.000Z";
        t.serial = "EG3CHAIN";
        t.frame = 2001;
        t.lat = 37.5;
        t.lon = 127.1;
        t.alt = 150;
        t.temp = 11.4;
        t.humidity = 43;
        t.type = "RS41";
        t.freq_mhz = 405.3;
        t.sats = 8;
        t.batt_v = 2.9;
        t.aux_data = chained;
        rs41::fill_xdata_fields(t);
        const std::string path = "/tmp/rs41_eg3_roundtrip.csv";
        {
            std::ofstream out(path);
            out << rs41::csv_header_line();
            out << rs41::telemetry_to_csv_line(t);
        }
        try {
            const auto load = rs41::load_radiosonde_csv(path);
            if (load.rows.size() != 1) {
                std::cerr << "FAIL csv rows " << load.rows.size() << "\n";
                ++fail;
            } else {
                const auto& r = load.rows[0];
                if (!(r.eg[0].has && r.eg[1].has && r.eg[2].has &&
                      close(r.eg[0].battery_v, 0.12, 1e-6) && close(r.eg[1].voltage_v, 1.0, 5e-6) &&
                      close(r.eg[2].sensor_temp_c, 19.25, 1e-6))) {
                    std::cerr << "FAIL csv roundtrip values\n";
                    ++fail;
                } else {
                    std::cout << "  [OK] CSV 왕복 (eg1_/eg2_/eg3_ 열)\n";
                }
            }
        } catch (const std::exception& e) {
            std::cerr << "FAIL csv load: " << e.what() << "\n";
            ++fail;
        }
    }

    // 가스 농도: PPB = (-V - 0.825) * 30000. 음수는 자르지 않는다.
    {
        const struct { double v; double ppb; } cases[] = {
            {-0.825, 0.0},
            {-0.900, 2250.0},
            {0.870, -50850.0},
            {-0.825 - 1.0 / 30000.0, 1.0},
            {-0.800, -750.0},
        };
        bool ok = true;
        for (const auto& c : cases) {
            const double got = rs41::eg_gas_ppb(c.v);
            if (!close(got, c.ppb, 1e-6)) {
                std::cerr << "FAIL gas_ppb(V=" << c.v << ") got " << got << " exp " << c.ppb << "\n";
                ok = false;
            }
        }
        if (!std::isnan(rs41::eg_gas_ppb(NAN))) {
            std::cerr << "FAIL gas_ppb(NAN) should be NAN\n";
            ok = false;
        }
        // parse 경로: V=-0.900 → 2250 ppb
        const int adc900 = static_cast<int>(std::lround(-0.900 * 8388608.0 / 2.5));
        const std::string hx = hex_of(1, 0, 12, 0, adc900, 0, 0);
        const auto e = rs41::parse_eg_xdata(hx);
        if (!e.ok || !close(e.voltage_v, -0.900, 1e-6) || !close(e.gas_ppb, 2250.0, 0.05)) {
            std::cerr << "FAIL parse gas_ppb V=" << e.voltage_v << " ppb=" << e.gas_ppb << "\n";
            ok = false;
        }
        rs41::Telemetry tel;
        tel.aux_data = hx;
        rs41::fill_xdata_fields(tel);
        if (!tel.eg[0].has || !close(tel.eg[0].gas_ppb, 2250.0, 0.05) ||
            !close(tel.eg_gas_ppb, 2250.0, 0.05)) {
            std::cerr << "FAIL module/legacy gas_ppb " << tel.eg[0].gas_ppb << "\n";
            ok = false;
        }
        if (ok) std::cout << "  [OK] 가스 농도 PPB = (-V-0.825)*30000\n";
        else ++fail;
    }

    if (fail) {
        std::cerr << "실패한 검사: " << fail << "\n";
        return 1;
    }
    std::cout << "EG XDATA 16행 + 접두사 변형 + 3모듈 체인 + 가스 ppb 모두 통과.\n";
    return 0;
}
