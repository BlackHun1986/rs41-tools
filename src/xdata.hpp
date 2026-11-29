#pragma once

// RS41 XDATA(보조 센서, 프레임 블록 0x7E) 파서와 플러그형 변환기 인터페이스.
//
// 출처 (rs1729/RS demod/mod/rs41mod.c):
//   - 프레임 위치 0x12B 의 패킷 타입 0x7E (pck_AUX), 가변 길이 + CRC16
//   - 여러 0x7E 블록을 이어 붙이고, 페이로드를 ASCII 헥스로 모아 xdata 문자열을 만든다
//   - 블록 사이 구분자는 '#' (예: "01010349FDC54296#050108CA186A0750B637")
//   - --json 출력의 "aux" 필드가 이 문자열이다. -vx / --aux 는 터미널에 디코드 요약을 인쇄
//   - rs41mod 가 인식하는 예시 ID: 0x01 ECC 오존존데, 0x05 Vaisala OIF411, 0x08 CFH
//
// 기본으로 원시 헥스와 기기 ID 를 추출한다.
// 기기 0x4C (EG Radiosonde, 문자열 4C01...) 는 내장 EgXdataDecoder 로 값을 변환한다.
// 다른 ID 는 XdataDecoder 를 구현해 등록하면 된다.

#include "rs41_common.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <iomanip>
#include <sstream>
#include <cstdio>
#include <cctype>
#include <string>
#include <vector>

namespace rs41 {

struct XdataBlock {
    bool has_id = false;
    uint8_t id = 0;
    int instrument_number = -1;   // 2번째 바이트 (기기 번호 / 데이지체인 인덱스)
    int module = 0;               // EG 모듈 슬롯 1..3 (할당 후), 그 외 0
    std::string hex;              // 한 블록의 원시 헥스(구분자 없음)
    std::string instrument_name;  // 알려진 기기 이름 또는 "unknown"
    std::string decoded;          // 변환기 결과. 없으면 원시 헥스
};

// NOAA XDATA Instrument ID Allocation / SondeHub / rs41mod 주석 기준. 식별만 하고 값은 변환하지 않는다.
inline const char* instrument_name_for_id(uint8_t id) {
    switch (id) {
        case 0x01:
        case 0x02:
        case 0x03:
        case 0x06:
        case 0x07:
            return "EN-SCI ECC Ozonesonde";
        case 0x04:
            return "Wendell OIF411";
        case 0x05:
            return "Vaisala OIF411";
        case 0x08:
            return "CFH (Cryogenic Frost Point Hygrometer)";
        case 0x4C:
            return "EG Radiosonde";
        default:
            return "unknown";
    }
}

inline int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

inline bool is_hex_string(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (hex_nibble(c) < 0) return false;
    }
    return true;
}

inline std::optional<uint8_t> parse_instrument_id(const std::string& hex) {
    if (hex.size() < 2) return std::nullopt;
    const int hi = hex_nibble(hex[0]);
    const int lo = hex_nibble(hex[1]);
    if (hi < 0 || lo < 0) return std::nullopt;
    return static_cast<uint8_t>((hi << 4) | lo);
}

inline std::string format_id_hex(uint8_t id) {
    std::ostringstream oss;
    oss << "0x" << std::hex << std::uppercase << std::setw(2) << std::setfill('0')
        << static_cast<int>(id);
    return oss.str();
}

// -------------------- 플러그형 변환기 --------------------

// 변환기가 내놓는 숫자 필드. 그래프·요약·웹 선택기에 쓰인다.
// key 는 안정적인 영문 식별자(battery_v). name/unit 은 표시용.
struct XdataField {
    std::string key;
    std::string name;
    std::string unit;
    double value = NAN;
    bool valid = false;
    int precision = 3;
};

class XdataDecoder {
public:
    virtual ~XdataDecoder() = default;
    // 이 변환기가 담당하는 기기 ID (한 변환기 = 한 ID).
    virtual uint8_t instrument_id() const = 0;
    virtual const char* name() const = 0;
    // hex_block 은 ID 바이트를 포함한 한 블록의 헥스 문자열.
    // 사람이 읽을 수 있는 짧은 요약을 반환한다. 실패 시 빈 문자열.
    virtual std::string decode(const std::string& hex_block) const = 0;
    // 필드 메타데이터(key/name/unit). 샘플 없이도 UI 선택기를 채울 수 있다.
    virtual std::vector<XdataField> field_defs() const { return {}; }
    // hex 한 블록에서 변환된 숫자 필드. 변환 실패·해당 없음이면 valid=false 또는 빈 목록.
    // 그래프는 이 목록을 그대로 그린다. 새 변환기를 등록하면 자동으로 플롯된다.
    virtual std::vector<XdataField> fields(const std::string& hex_block) const {
        (void)hex_block;
        return {};
    }
};

// 기본 변환기: 값을 해석하지 않고 원시 헥스와 기기 이름만 돌려준다.
// 등록되지 않은 ID 에도 이 구현이 사용된다(레지스트리의 fallback).
class RawHexDecoder : public XdataDecoder {
public:
    explicit RawHexDecoder(uint8_t id = 0) : id_(id) {}

    uint8_t instrument_id() const override { return id_; }

    const char* name() const override { return instrument_name_for_id(id_); }

    std::string decode(const std::string& hex_block) const override {
        std::ostringstream oss;
        oss << "raw=" << hex_block;
        return oss.str();
    }

private:
    uint8_t id_;
};

class XdataRegistry {
public:
    static XdataRegistry& instance() {
        static XdataRegistry reg;
        return reg;
    }

    void add(std::unique_ptr<XdataDecoder> decoder) {
        if (!decoder) return;
        const uint8_t id = decoder->instrument_id();
        decoders_[id] = std::move(decoder);
    }

    const XdataDecoder* find(uint8_t id) const {
        auto it = decoders_.find(id);
        if (it == decoders_.end()) return nullptr;
        return it->second.get();
    }

    // 사용자 변환기가 있으면 그것을, 없으면 RawHexDecoder 요약을 쓴다.
    std::string decode_block(uint8_t id, const std::string& hex) const {
        if (const XdataDecoder* d = find(id)) {
            std::string s = d->decode(hex);
            if (!s.empty()) return s;
        }
        RawHexDecoder fallback(id);
        return fallback.decode(hex);
    }

    bool has_custom_decoder(uint8_t id) const { return find(id) != nullptr; }

private:
    XdataRegistry() = default;
    std::map<uint8_t, std::unique_ptr<XdataDecoder>> decoders_;
};

// 사용자 변환기 등록 매크로(번역 단위에서 한 번 호출).
// 사용 예는 README 와 파일 하단 주석을 참고.
inline void register_xdata_decoder(std::unique_ptr<XdataDecoder> decoder) {
    XdataRegistry::instance().add(std::move(decoder));
}

inline std::vector<std::string> split_aux_blocks(const std::string& aux_raw) {
    std::string aux = trim(aux_raw);
    std::vector<std::string> blocks;
    if (aux.empty() || aux == "-1" || aux == "-") return blocks;

    std::string cur;
    for (char c : aux) {
        if (c == '#') {
            const std::string t = trim(cur);
            if (!t.empty()) blocks.push_back(t);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    const std::string t = trim(cur);
    if (!t.empty()) blocks.push_back(t);
    return blocks;
}

inline std::vector<XdataBlock> parse_xdata(const std::string& aux_raw) {
    std::vector<XdataBlock> out;
    const auto& reg = XdataRegistry::instance();
    for (const std::string& hex : split_aux_blocks(aux_raw)) {
        XdataBlock b;
        b.hex = hex;
        if (auto id = parse_instrument_id(hex)) {
            b.has_id = true;
            b.id = *id;
            if (hex.size() >= 4) {
                const int hi = hex_nibble(hex[2]);
                const int lo = hex_nibble(hex[3]);
                if (hi >= 0 && lo >= 0) b.instrument_number = (hi << 4) | lo;
            }
            b.instrument_name = instrument_name_for_id(*id);
            if (const XdataDecoder* d = reg.find(*id)) {
                b.instrument_name = d->name();
            }
            b.decoded = reg.decode_block(*id, hex);
        } else {
            b.instrument_name = "unknown";
            b.decoded = "raw=" + hex;
        }
        out.push_back(std::move(b));
    }
    return out;
}

inline std::string xdata_ids_column(const std::vector<XdataBlock>& blocks) {
    std::ostringstream oss;
    bool first = true;
    for (const auto& b : blocks) {
        if (!b.has_id) continue;
        if (!first) oss << ",";
        first = false;
        oss << format_id_hex(b.id);
    }
    return oss.str();
}

inline std::string format_xdata_live(const std::vector<XdataBlock>& blocks) {
    if (blocks.empty()) return "";
    std::ostringstream oss;
    oss << "XDATA";
    for (const auto& b : blocks) {
        oss << " [";
        if (b.has_id) oss << format_id_hex(b.id);
        else oss << "ID?";
        oss << " " << b.instrument_name << " " << b.decoded << "]";
    }
    return oss.str();
}


// -------------------- EG Radiosonde (instrument ID 0x4C, daisy-chain 예: 4C01) --------------------
// phy_uart_parser.c send_EG_Data() / 사용자 제공 참조표 samples/eg_xdata_4C01_reference.csv
// 입력: "xdata=4C01" + 본문 20헥스 또는 접두사 없는 "4C01...". 대소문자 무시.
// 본문 20자: d_cnt(1) + battery(3) + internal_temp(4) + raw_adc(6) + sensor_temp(4) + reserved(2)
//   count          = 헥스 1자리
//   battery_V      = uint12 / 100
//   internal_temp_C= int16 signed / 100
//   voltage_V      = int24 signed * 2.5 / 2^23   (가스 센서 전압, raw_adc)
//   gas_ppb        = (-voltage_V - 0.825) * 30000  (가스 농도, 음수 그대로)
//   sensor_temp_C  = int16 signed / 100  (센서 보드 온도. 습도가 아님)
//   reserved       = 원시 헥스 2자리

struct EgXdata {
    bool ok = false;
    int daisy_index = 0;
    int count = 0;
    double battery_v = NAN;
    double internal_temp_c = NAN;
    double voltage_v = NAN;
    double gas_ppb = NAN;
    double sensor_temp_c = NAN;
    std::string reserved;
    std::string hex;  // 정규화된 헥스 (접두사 없음, 대문자)
};

inline std::string normalize_xdata_token(std::string s) {
    s = trim(s);
    const std::string low = to_lower(s);
    if (low.size() >= 6 && low.compare(0, 6, "xdata=") == 0) {
        s = s.substr(6);
    }
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (std::isspace(c)) continue;
        if (c >= 'a' && c <= 'f') out.push_back(static_cast<char>(c - 'a' + 'A'));
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

inline int sign_extend(int value, int bits) {
    const int sign = 1 << (bits - 1);
    if (value & sign) value -= (1 << bits);
    return value;
}

inline std::optional<int> hex_uint(const std::string& s, size_t pos, size_t nibbles) {
    if (pos + nibbles > s.size()) return std::nullopt;
    int v = 0;
    for (size_t i = 0; i < nibbles; ++i) {
        const int n = hex_nibble(s[pos + i]);
        if (n < 0) return std::nullopt;
        v = (v << 4) | n;
    }
    return v;
}

// 한 블록(또는 xdata=... 한 줄)을 EG 값으로 해석. 0x4C 가 아니면 ok=false.
inline EgXdata parse_eg_xdata(const std::string& raw) {
    EgXdata e;
    const std::string hex = normalize_xdata_token(raw);
    e.hex = hex;
    if (hex.size() < 24) return e;  // 4C + idx(2) + 20
    const auto id = parse_instrument_id(hex);
    if (!id || *id != 0x4C) return e;
    auto idx = hex_uint(hex, 2, 2);
    auto cnt = hex_uint(hex, 4, 1);
    auto batt = hex_uint(hex, 5, 3);
    auto tint = hex_uint(hex, 8, 4);
    auto adc = hex_uint(hex, 12, 6);
    auto st = hex_uint(hex, 18, 4);
    if (!idx || !cnt || !batt || !tint || !adc || !st) return e;
    if (hex.size() < 24) return e;
    e.daisy_index = *idx;
    e.count = *cnt;
    e.battery_v = static_cast<double>(*batt) / 100.0;
    e.internal_temp_c = static_cast<double>(sign_extend(*tint, 16)) / 100.0;
    const int32_t adc_s = sign_extend(*adc, 24);
    e.voltage_v = static_cast<double>(adc_s) * 2.5 / 8388608.0;  // 2^23
    e.gas_ppb = eg_gas_ppb(e.voltage_v);
    e.sensor_temp_c = static_cast<double>(sign_extend(*st, 16)) / 100.0;
    e.reserved = (hex.size() >= 24) ? hex.substr(22, 2) : "";
    e.ok = true;
    return e;
}

inline std::string format_eg_decoded(const EgXdata& e) {
    if (!e.ok) return {};
    std::ostringstream oss;
    oss << std::fixed
        << "idx=" << std::setfill('0') << std::setw(2) << std::hex << std::uppercase << e.daisy_index
        << std::dec << std::setfill(' ')
        << " cnt=" << e.count
        << " batt=" << std::setprecision(2) << e.battery_v << "V"
        << " Tint=" << std::setprecision(2) << e.internal_temp_c << "C"
        << " V=" << std::setprecision(6) << e.voltage_v
        << " ppb=" << std::setprecision(1) << e.gas_ppb
        << " Ts=" << std::setprecision(2) << e.sensor_temp_c << "C"
        << " reserved=" << e.reserved;
    return oss.str();
}

class EgXdataDecoder : public XdataDecoder {
public:
    uint8_t instrument_id() const override { return 0x4C; }
    const char* name() const override { return "EG Radiosonde"; }
    std::string decode(const std::string& hex_block) const override {
        const EgXdata e = parse_eg_xdata(hex_block);
        if (!e.ok) return {};
        return format_eg_decoded(e);
    }
    std::vector<XdataField> field_defs() const override {
        return {
            {"battery_v", "배터리", "V", NAN, false, 2},
            {"internal_temp_c", "내부 온도", "°C", NAN, false, 2},
            {"voltage_v", "가스 센서 전압", "V", NAN, false, 6},
            {"gas_ppb", "가스 농도", "ppb", NAN, false, 1},
            {"sensor_temp_c", "센서 온도", "°C", NAN, false, 2},
        };
    }
    std::vector<XdataField> fields(const std::string& hex_block) const override {
        auto out = field_defs();
        const EgXdata e = parse_eg_xdata(hex_block);
        if (!e.ok) return out;
        auto set = [](XdataField& f, double v) {
            f.value = v;
            f.valid = std::isfinite(v);
        };
        set(out[0], e.battery_v);
        set(out[1], e.internal_temp_c);
        set(out[2], e.voltage_v);
        set(out[3], e.gas_ppb);
        set(out[4], e.sensor_temp_c);
        return out;
    }
};

inline bool register_builtin_xdata_decoders() {
    // 같은 프로세에서 한 번만 등록 (헤더가 여러 번역 단위에 포함되어도 inline 변수로 한 번)
    register_xdata_decoder(std::make_unique<EgXdataDecoder>());
    return true;
}

inline const bool kBuiltinXdataDecoders = register_builtin_xdata_decoders();

inline EgModule eg_module_from(const EgXdata& e, int index) {
    EgModule m;
    if (!e.ok) return m;
    m.has = true;
    m.index = index;
    m.daisy_index = e.daisy_index;
    m.count = e.count;
    m.battery_v = e.battery_v;
    m.internal_temp_c = e.internal_temp_c;
    m.voltage_v = e.voltage_v;
    m.gas_ppb = e.gas_ppb;
    m.sensor_temp_c = e.sensor_temp_c;
    fill_eg_gas_ppb(m);
    m.reserved = e.reserved;
    m.hex = e.hex;
    return m;
}

// 한 프레임의 0x4C 블록들을 모듈 1/2/3 슬롯에 넣는다.
// 구분: 2번째 바이트(daisy_index, 예: 4C01/4C02/4C03).
//   - 값이 모두 다르고 1..3 이면 그 번호를 슬롯으로 쓴다.
//   - 값이 모두 다르고 0..2 이면 0을 1번으로 보고 +1 한다 (0부터 세는 펌웨어 가정).
//   - 겹치거나 범위를 벗어나면 등장 순서대로 1, 2, 3 에 넣는다.
inline std::array<EgModule, kEgModuleCount> assign_eg_modules(const std::vector<XdataBlock>& blocks) {
    std::vector<EgXdata> raw;
    raw.reserve(blocks.size());
    for (const auto& b : blocks) {
        if (!b.has_id || b.id != 0x4C) continue;
        const EgXdata e = parse_eg_xdata(b.hex);
        if (e.ok) raw.push_back(e);
    }
    std::array<EgModule, kEgModuleCount> out{};
    if (raw.empty()) return out;

    auto unique_in = [&](int lo, int hi) -> bool {
        bool seen[kEgModuleCount] = {};
        for (const auto& e : raw) {
            if (e.daisy_index < lo || e.daisy_index > hi) return false;
            const int slot = e.daisy_index - lo;
            if (seen[slot]) return false;
            seen[slot] = true;
        }
        return true;
    };

    if (unique_in(1, kEgModuleCount)) {
        for (const auto& e : raw) out[static_cast<size_t>(e.daisy_index - 1)] = eg_module_from(e, e.daisy_index);
    } else if (unique_in(0, kEgModuleCount - 1)) {
        for (const auto& e : raw) out[static_cast<size_t>(e.daisy_index)] = eg_module_from(e, e.daisy_index + 1);
    } else {
        for (size_t i = 0; i < raw.size() && i < static_cast<size_t>(kEgModuleCount); ++i) {
            out[i] = eg_module_from(raw[i], static_cast<int>(i + 1));
        }
    }
    return out;
}

inline void apply_eg_fields(Telemetry& t, const EgXdata& e) {
    if (!e.ok) return;
    t.has_eg = true;
    t.eg_index = e.daisy_index;
    t.eg_count = e.count;
    t.eg_battery_v = e.battery_v;
    t.eg_internal_temp_c = e.internal_temp_c;
    t.eg_voltage_v = e.voltage_v;
    t.eg_gas_ppb = e.gas_ppb;
    t.eg_sensor_temp_c = e.sensor_temp_c;
    t.eg_reserved = e.reserved;
}

inline void fill_xdata_fields(Telemetry& t) {
    const auto blocks = parse_xdata(t.aux_data);
    t.xdata_ids = xdata_ids_column(blocks);
    t.eg = assign_eg_modules(blocks);
    apply_legacy_eg_from_modules(t);
    // aux 가 비어 있고 원본 문자열이 다른 필드에 온 경우는 호출 측에서 parse_eg_xdata 를 쓴다.
}

// 한 비행에서 변환기가 내보낸 숫자 시계열. 분석기 SVG/ASCII 와 웹 API 가 공유한다.
struct XdataFieldSeries {
    uint8_t instrument_id = 0;
    int module = 0;        // EG 모듈 1..3, 없으면 0
    std::string instrument_name;
    std::string key;       // battery_v
    std::string id_key;    // 0x4C.1.battery_v 또는 0x4C.battery_v
    std::string name;
    std::string unit;
    int precision = 3;
    std::vector<double> values;
    std::vector<double> alts;
    std::vector<double> times;  // unix seconds, 없으면 NAN
    std::vector<char> descent;  // 1 이면 버스트 이후
};

inline bool decoder_has_numeric_fields(uint8_t id) {
    const XdataDecoder* d = XdataRegistry::instance().find(id);
    return d && !d->field_defs().empty();
}

inline std::vector<XdataField> decoded_fields_for_hex(const std::string& hex) {
    const auto id = parse_instrument_id(hex);
    if (!id) return {};
    const XdataDecoder* d = XdataRegistry::instance().find(*id);
    if (!d) return {};
    return d->fields(hex);
}

// 변환기가 없는 ID 전용. 본문 헥스를 바이트(0–255)로 풀어 b00, b01, ... 필드를 만든다.
inline std::vector<XdataField> raw_byte_fields(const std::string& hex, int max_bytes = 8) {
    std::vector<XdataField> out;
    if (hex.size() < 4) return out;
    size_t pos = 2;  // 기기 ID 다음
    int idx = 0;
    while (pos + 1 < hex.size() && idx < max_bytes) {
        const int hi = hex_nibble(hex[pos]);
        const int lo = hex_nibble(hex[pos + 1]);
        if (hi < 0 || lo < 0) break;
        XdataField f;
        char key[16];
        std::snprintf(key, sizeof(key), "b%02d", idx);
        f.key = key;
        f.name = std::string("원시 바이트 ") + key;
        f.unit = "";
        f.value = static_cast<double>((hi << 4) | lo);
        f.valid = true;
        f.precision = 0;
        out.push_back(std::move(f));
        pos += 2;
        ++idx;
    }
    return out;
}

inline size_t burst_index_of(const std::vector<Telemetry>& rows) {
    size_t ib = 0;
    double best = -1e99;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (valid_alt(rows[i].alt) && rows[i].alt >= best) {
            best = rows[i].alt;
            ib = i;
        }
    }
    return ib;
}

inline void append_field_point(std::map<std::string, XdataFieldSeries>& m,
                               std::vector<std::string>& order,
                               uint8_t id, const std::string& inst_name,
                               const XdataField& f, const Telemetry& r, size_t i, size_t ib,
                               int module = 0) {
    if (!f.valid || !std::isfinite(f.value)) return;
    const std::string ik = (module > 0)
                               ? format_id_hex(id) + "." + std::to_string(module) + "." + f.key
                               : format_id_hex(id) + "." + f.key;
    auto it = m.find(ik);
    if (it == m.end()) {
        XdataFieldSeries s;
        s.instrument_id = id;
        s.module = module;
        s.instrument_name = inst_name;
        s.key = f.key;
        s.id_key = ik;
        s.name = (module > 0) ? ("EG " + std::to_string(module) + " " + f.name) : f.name;
        s.unit = f.unit;
        s.precision = f.precision;
        m.emplace(ik, std::move(s));
        order.push_back(ik);
        it = m.find(ik);
    }
    auto& s = it->second;
    s.values.push_back(f.value);
    s.alts.push_back(r.alt);
    const auto ts = parse_iso_unix(r.timestamp);
    s.times.push_back(ts ? *ts : NAN);
    s.descent.push_back(i > ib ? 1 : 0);
}

// 변환기가 내놓은 숫자 필드만 모은다 (기본 그래프).
inline std::vector<XdataFieldSeries> collect_decoded_series(const std::vector<Telemetry>& rows) {
    std::map<std::string, XdataFieldSeries> m;
    std::vector<std::string> order;
    const size_t ib = burst_index_of(rows);
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        const auto blocks = parse_xdata(r.aux_data);
        const auto mods = assign_eg_modules(blocks);
        for (const auto& b : blocks) {
            if (!b.has_id || b.id == 0x4C) continue;
            for (const auto& f : decoded_fields_for_hex(b.hex)) {
                append_field_point(m, order, b.id, b.instrument_name, f, r, i, ib, 0);
            }
        }
        for (int mi = 0; mi < kEgModuleCount; ++mi) {
            const auto& mod = mods[static_cast<size_t>(mi)];
            if (!mod.has) continue;
            const std::string inst = "EG Radiosonde";
            for (const auto& f : decoded_fields_for_hex(mod.hex)) {
                append_field_point(m, order, 0x4C, inst, f, r, i, ib, mi + 1);
            }
        }
    }
    std::vector<XdataFieldSeries> out;
    out.reserve(order.size());
    for (const auto& k : order) out.push_back(m[k]);
    return out;
}

// 변환기가 없는 ID 의 원시 바이트 시계열 (선택 폴백).
inline std::vector<XdataFieldSeries> collect_raw_series(const std::vector<Telemetry>& rows,
                                                        int max_bytes = 8) {
    std::map<std::string, XdataFieldSeries> m;
    std::vector<std::string> order;
    const size_t ib = burst_index_of(rows);
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        for (const auto& b : parse_xdata(r.aux_data)) {
            if (!b.has_id) continue;
            if (decoder_has_numeric_fields(b.id)) continue;
            const std::string inst = b.instrument_name.empty() ? "unknown" : b.instrument_name;
            for (const auto& f : raw_byte_fields(b.hex, max_bytes)) {
                append_field_point(m, order, b.id, inst, f, r, i, ib);
            }
        }
    }
    std::vector<XdataFieldSeries> out;
    out.reserve(order.size());
    for (const auto& k : order) out.push_back(m[k]);
    return out;
}

inline const XdataFieldSeries* find_series(const std::vector<XdataFieldSeries>& series,
                                           const std::string& query) {
    const std::string q = to_lower(trim(query));
    if (q.empty()) return nullptr;
    // 별칭: eg_battery_v -> battery_v, 0x4c.battery_v
    //       eg2_battery_v / eg_2_battery_v / 0x4c.2.battery_v -> 모듈 2
    std::string alias = q;
    int want_mod = 0;
    if (alias.rfind("eg_", 0) == 0) alias = alias.substr(3);
    if (alias.size() >= 2 && alias[0] == 'e' && alias[1] == 'g' && alias.size() > 2 &&
        std::isdigit(static_cast<unsigned char>(alias[2]))) {
        want_mod = alias[2] - '0';
        size_t skip = 3;
        if (skip < alias.size() && (alias[skip] == '_' || alias[skip] == '.')) ++skip;
        alias = alias.substr(skip);
    } else if (alias.size() >= 2 && std::isdigit(static_cast<unsigned char>(alias[0])) &&
               (alias[1] == '_' || alias[1] == '.')) {
        want_mod = alias[0] - '0';
        alias = alias.substr(2);
    }
    for (const auto& s : series) {
        const std::string k = to_lower(s.key);
        const std::string ik = to_lower(s.id_key);
        if (want_mod > 0 && s.module != want_mod) continue;
        if (q == k || q == ik || alias == k || alias == ik) return &s;
        if (q == to_lower(s.name)) return &s;
    }
    // 부분 일치 (한 건일 때만)
    const XdataFieldSeries* hit = nullptr;
    int n = 0;
    for (const auto& s : series) {
        const std::string k = to_lower(s.key);
        const std::string ik = to_lower(s.id_key);
        if (k.find(alias) != std::string::npos || ik.find(q) != std::string::npos ||
            to_lower(s.name).find(alias) != std::string::npos) {
            hit = &s;
            ++n;
        }
    }
    return n == 1 ? hit : nullptr;
}

// ---------------------------------------------------------------------------
// 변환기 추가 방법:
// 0x4C EG 는 위에 EgXdataDecoder 로 이미 등록되어 있다. 다른 기기도 같은 방식으로 추가한다.
//
// 1) 새 클래스에서 XdataDecoder 를 상속한다.
// 2) instrument_id() / name() / decode() 를 구현한다.
//    숫자 그래프를 쓰려면 field_defs() 와 fields() 도 구현한다 (name, unit, value).
// 3) 프로그램 시작 시 등록한다.
//
// 예 (아직 등록하지 말 것 — 변환 공식은 사용자가 채운다):
//
//   class EccOzonesondeDecoder : public rs41::XdataDecoder {
//   public:
//       uint8_t instrument_id() const override { return 0x01; }
//       const char* name() const override { return "EN-SCI ECC Ozonesonde"; }
//       std::string decode(const std::string& hex) const override {
//           // hex: ID(2) + 번호(2) + Icell(4) + Tpump(4) + Ipump(2) + Vbat(2)
//           // 변환 파서 TBD
//           return {};
//       }
//   };
//
//   // main() 또는 전용 .cpp 의 정적 초기화:
//   static const bool kReg = [] {
//       rs41::register_xdata_decoder(std::make_unique<EccOzonesondeDecoder>());
//       return true;
//   }();
//
// 새 .cpp 를 만들었으면 CMakeLists.txt 의 해당 실행 파일에 소스를 추가한다.
// ---------------------------------------------------------------------------

}  // namespace rs41
