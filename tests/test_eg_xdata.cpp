// EG (0x4C) XDATA 변환 단위 시험.
// samples/eg_xdata_4C01_reference.csv 의 16행과 표시 정밀도로 비교한다.

#include "xdata.hpp"

#include <cmath>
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
        if (!dec || dec->field_defs().size() != 4 || dec->field_defs()[0].key != "battery_v" ||
            dec->field_defs()[2].unit != "V") {
            std::cerr << "FAIL field_defs()\n";
            ++fail;
        } else {
            std::cout << "  [OK] field_defs() 4 fields\n";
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
        ok = ok && fs.size() == 4;
        if (fs.size() == 4) {
            ok = ok && fs[0].key == "battery_v" && close_to(fs[0].value, r.battery, 1e-9) && fs[0].unit == "V";
            ok = ok && fs[1].key == "internal_temp_c" && close_to(fs[1].value, r.tint, 1e-9);
            ok = ok && fs[2].key == "voltage_v" && close_to(fs[2].value, r.volt, 5e-7) && fs[2].valid;
            ok = ok && fs[3].key == "sensor_temp_c" && close_to(fs[3].value, r.stemp, 1e-9);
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

    if (fail) {
        std::cerr << "실패한 검사: " << fail << "\n";
        return 1;
    }
    std::cout << "EG XDATA 16행 + 접두사 변형 모두 통과.\n";
    return 0;
}
