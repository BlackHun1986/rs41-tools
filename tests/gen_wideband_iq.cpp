// 시험용 광대역 합성 IQ 생성기: 여러 개의 연속파(CW)/GFSK 4800 baud 신호 + 잡음 + DC 스퍼를
// airspy_rx -t 2 형식(int16 인터리브 IQ)으로 stdout 에 낸다. 신호 주파수는 절대 MHz 로 주고,
// 캡처 중심(--center)을 기준으로 오프셋을 계산한다 (중심에서 샘플율/2 밖이면 무시).
//   gen_wideband_iq --center 401.5 --rate 10000000 --seconds 0.6 --noise 30 --dc 400
//                   --tone 400.7:800 --gfsk 405.3:3000 > iq.s16
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

struct Sig { double offset_hz; double amp; bool gfsk; double ph = 0; double y = 0; double nrz = 1; double bit_phase = 0; };

int main(int argc, char** argv) {
    double center = 403.0, rate = 10e6, seconds = 0.5, noise = 20, dc = 0;
    int seed = 1;
    std::vector<std::pair<double, std::pair<double, bool>>> specs;  // f_mhz, (amp, gfsk)
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto val = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--center") center = std::atof(val().c_str());
        else if (a == "--rate") rate = std::atof(val().c_str());
        else if (a == "--seconds") seconds = std::atof(val().c_str());
        else if (a == "--noise") noise = std::atof(val().c_str());
        else if (a == "--dc") dc = std::atof(val().c_str());
        else if (a == "--seed") seed = std::atoi(val().c_str());
        else if (a == "--tone" || a == "--gfsk") {
            const std::string v = val();
            const auto c = v.find(':');
            specs.push_back({std::atof(v.substr(0, c).c_str()), {std::atof(v.substr(c + 1).c_str()), a == "--gfsk"}});
        } else { std::fprintf(stderr, "알 수 없는 옵션 %s\n", a.c_str()); return 2; }
    }
    std::vector<Sig> sigs;
    for (auto& s : specs) {
        const double off = (s.first - center) * 1e6;
        if (std::fabs(off) >= rate / 2) continue;
        sigs.push_back({off, s.second.first, s.second.second});
    }
    std::mt19937 rng(static_cast<unsigned>(seed));
    std::normal_distribution<double> nd(0.0, 1.0);
    std::uniform_int_distribution<int> bit(0, 1);
    const size_t total = static_cast<size_t>(seconds * rate);
    const double alpha = 1.0 - std::exp(-2.0 * M_PI * 3000.0 / rate);
    const double bit_step = 4800.0 / rate;
    std::vector<int16_t> buf;
    buf.reserve(1 << 16);
    for (size_t n = 0; n < total; ++n) {
        double re = dc, im = dc;
        for (auto& s : sigs) {
            double f = s.offset_hz;
            if (s.gfsk) {
                s.bit_phase += bit_step;
                if (s.bit_phase >= 1.0) { s.bit_phase -= 1.0; s.nrz = bit(rng) ? 1.0 : -1.0; }
                s.y += alpha * (s.nrz - s.y);
                f += 2400.0 * s.y;
            }
            s.ph += 2.0 * M_PI * f / rate;
            if (s.ph > 1e5) s.ph = std::fmod(s.ph, 2 * M_PI);
            if (s.ph < -1e5) s.ph = std::fmod(s.ph, 2 * M_PI);
            re += s.amp * std::cos(s.ph);
            im += s.amp * std::sin(s.ph);
        }
        re += noise * nd(rng);
        im += noise * nd(rng);
        re = std::fmax(-32767.0, std::fmin(32767.0, re));
        im = std::fmax(-32767.0, std::fmin(32767.0, im));
        buf.push_back(static_cast<int16_t>(std::lrint(re)));
        buf.push_back(static_cast<int16_t>(std::lrint(im)));
        if (buf.size() >= (1 << 16)) { std::fwrite(buf.data(), 2, buf.size(), stdout); buf.clear(); }
    }
    std::fwrite(buf.data(), 2, buf.size(), stdout);
    return 0;
}
