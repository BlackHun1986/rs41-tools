// 합성 RS41 신호 생성기 (시험용): GFSK 4800 baud, ±2.4 kHz 편이의 광대역 int16 IQ 를 stdout 으로 낸다.
// airspy_rx -t 2 출력(int16 인터리브 IQ)과 같은 형식이다.
//   gen_rs41_iq --rate 2500000 --offset 20000 --noise 8000 --expect frame.hex > iq.s16
// 프레임: 헤더(0x10B6CA11229612F8) + 마스크 XOR 된 320 바이트 데이터. rs41mod -r 로 풀면 expect 파일과 같아야 한다.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

static const uint8_t kMask[64] = {
    0x96, 0x83, 0x3E, 0x51, 0xB1, 0x49, 0x08, 0x98, 0x32, 0x05, 0x59, 0x0E, 0xF9, 0x44, 0xC6, 0x26,
    0x21, 0x60, 0xC2, 0xEA, 0x79, 0x5D, 0x6D, 0xA1, 0x54, 0x69, 0x47, 0x0C, 0xDC, 0xE8, 0x5C, 0xF1,
    0xF7, 0x76, 0x82, 0x7F, 0x07, 0x99, 0xA2, 0x2C, 0x93, 0x7C, 0x30, 0x63, 0xF5, 0x10, 0x2E, 0x61,
    0xD0, 0xBC, 0xB4, 0xB6, 0x06, 0xAA, 0xF4, 0x23, 0x78, 0x6E, 0x3B, 0xAE, 0xBF, 0x7B, 0x4C, 0xC1};

int main(int argc, char** argv) {
    double rate = 2500000, offset = 0, amp = 8000, noise = 0, interf_off = 0, interf_amp = 0;
    double dev = 2400, ppm = 0, center_mhz = 403.5;
    int seed = 1, invert = 0, reps = 2;
    std::string expect;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto val = [&]() { return (i + 1 < argc) ? std::atof(argv[++i]) : 0.0; };
        if (a == "--rate") rate = val();
        else if (a == "--offset") offset = val();
        else if (a == "--amp") amp = val();
        else if (a == "--noise") noise = val();
        else if (a == "--interferer") interf_off = val();
        else if (a == "--interferer-amp") interf_amp = val();
        else if (a == "--seed") seed = static_cast<int>(val());
        else if (a == "--invert") invert = 1;
        else if (a == "--reps") reps = static_cast<int>(val());
        else if (a == "--clock-ppm") ppm = val();      // SDR 클럭이 +ppm 빠르면 신호가 center*ppm 만큼 아래로 보임
        else if (a == "--center-mhz") center_mhz = val();
        else if (a == "--expect" && i + 1 < argc) expect = argv[++i];
        else { std::fprintf(stderr, "알 수 없는 옵션 %s\n", a.c_str()); return 2; }
    }
    offset -= center_mhz * ppm;  // ppm * MHz = Hz

    std::mt19937 rng(static_cast<unsigned>(seed));
    // 프레임 (복호 후 모습)
    uint8_t frame[320];
    const uint8_t hdr[8] = {0x86, 0x35, 0xf4, 0x40, 0x93, 0xdf, 0x1a, 0x60};
    for (int i = 0; i < 320; ++i) frame[i] = static_cast<uint8_t>(rng());
    std::memcpy(frame, hdr, 8);
    frame[0x38] = 0x0F;  // 프레임 형식: 320 바이트
    if (!expect.empty()) {
        std::ofstream f(expect);
        for (int i = 0; i < 320; ++i) {
            char b[4];
            std::snprintf(b, sizeof b, "%02x", frame[i]);
            f << b;
        }
        f << "\n";
    }
    // 전송 비트: 헤더(마스크 안 함) + 마스크 XOR 데이터, 바이트마다 LSB 먼저
    const uint8_t xh[8] = {0x10, 0xB6, 0xCA, 0x11, 0x22, 0x96, 0x12, 0xF8};
    std::vector<int> bits;
    for (int r = 0; r < reps; ++r) {
        for (int i = 0; i < 4; ++i) bits.push_back(i & 1);  // 짧은 앞부분
        for (int i = 0; i < 320; ++i) {
            const uint8_t b = (i < 8) ? xh[i] : static_cast<uint8_t>(frame[i] ^ kMask[i % 64]);
            for (int k = 0; k < 8; ++k) bits.push_back((b >> k) & 1);
        }
        for (int i = 0; i < 8 * 200; ++i) bits.push_back(rng() & 1);  // 프레임 사이 (rs41mod 는 518 바이트까지 읽는다)
    }
    // 주파수 파형: 심볼당 100 샘플 (480 kHz), 가우시안(BT=0.5) 평활
    const int os = 100;
    const double baud = 4800.0, lowfs = baud * os;
    std::vector<double> nrz;
    for (int i = 0; i < 20 * os; ++i) nrz.push_back(0.0);  // 앞 여백 (무신호가 아니라 중심 주파수)
    for (int b : bits) for (int k = 0; k < os; ++k) nrz.push_back(((b ^ invert) ? 1.0 : -1.0));
    for (int i = 0; i < 20 * os; ++i) nrz.push_back(0.0);
    const double sigma = std::sqrt(std::log(2.0)) / (2.0 * M_PI * 0.5 * baud) * lowfs;
    const int half = static_cast<int>(std::ceil(4 * sigma));
    std::vector<double> ker(2 * half + 1);
    double ks = 0;
    for (int i = -half; i <= half; ++i) { ker[i + half] = std::exp(-0.5 * i * i / (sigma * sigma)); ks += ker[i + half]; }
    for (auto& k : ker) k /= ks;
    std::vector<double> fw(nrz.size(), 0.0);
    for (size_t i = 0; i < nrz.size(); ++i) {
        double acc = 0;
        for (int j = -half; j <= half; ++j) {
            const long idx = static_cast<long>(i) + j;
            if (idx >= 0 && idx < static_cast<long>(nrz.size())) acc += ker[j + half] * nrz[idx];
        }
        fw[i] = acc;
    }
    const double dur = static_cast<double>(fw.size()) / lowfs;
    const size_t total = static_cast<size_t>(dur * rate);
    std::normal_distribution<double> nd(0.0, 1.0);
    double ph = 0, iph = 0;
    std::vector<int16_t> buf;
    buf.reserve(1 << 16);
    for (size_t n = 0; n < total; ++n) {
        const double t = static_cast<double>(n) / rate * lowfs;
        const size_t i0 = static_cast<size_t>(t);
        const double fr = t - static_cast<double>(i0);
        const double f = fw[i0] * (1 - fr) + fw[std::min(i0 + 1, fw.size() - 1)] * fr;
        ph += 2.0 * M_PI * (offset + dev * f) / rate;
        iph += 2.0 * M_PI * interf_off / rate;
        if (ph > 1e6) ph = std::fmod(ph, 2 * M_PI);
        if (iph > 1e6) iph = std::fmod(iph, 2 * M_PI);
        double re = amp * std::cos(ph) + interf_amp * std::cos(iph) + noise * nd(rng);
        double im = amp * std::sin(ph) + interf_amp * std::sin(iph) + noise * nd(rng);
        re = std::max(-32767.0, std::min(32767.0, re));
        im = std::max(-32767.0, std::min(32767.0, im));
        buf.push_back(static_cast<int16_t>(std::lrint(re)));
        buf.push_back(static_cast<int16_t>(std::lrint(im)));
        if (buf.size() >= (1 << 16)) {
            std::fwrite(buf.data(), sizeof(int16_t), buf.size(), stdout);
            buf.clear();
        }
    }
    std::fwrite(buf.data(), sizeof(int16_t), buf.size(), stdout);
    return 0;
}
