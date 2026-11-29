// rs41_iqdec — 광대역 IQ 스트림(Airspy R2 등)을 rs41mod 용 ~48 kHz float32 IQ 로 낮춘다.
//
//   airspy_rx -r - -f 403.5 -a 2500000 -t 2 -h 12 | rs41_iqdec --in-rate 2500000 |
//     rs41mod --ptu2 --json --IQ 0.0 --lpIQ - 48077 32
//
// 또는 airspy_rx 를 직접 실행시키고(stderr 의 1초마다 나오는 "Streaming at" 줄은 걸러서 전달):
//   rs41_iqdec --in-rate 2500000 --center-mhz 403.5 -- airspy_rx -r - -f 403.5 -a 2500000 -t 2 -h 12
//
// 입력: stdin (또는 `--` 뒤 명령의 stdout). s16 = int16 인터리브 IQ (airspy_rx -t 2),
//       f32 = float32 인터리브 IQ (airspy_rx -t 0). 출력: float32 인터리브 IQ (stdout).
#include "iq_decimator.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static volatile std::sig_atomic_t g_stop = 0;
static void on_signal(int) { g_stop = 1; }

static void usage(const char* a0) {
    std::cerr
        << "사용법: " << a0 << " --in-rate HZ [옵션] [-- 명령 인자...]\n"
        << "  --in-rate HZ        입력 샘플율 (Airspy R2: 2500000 또는 10000000) [필수]\n"
        << "  --in-format s16|f32 입력 형식 (기본 s16 = airspy_rx -t 2)\n"
        << "  --out-rate HZ       목표 출력율 (기본 48000; 실제는 입력율/정수)\n"
        << "  --passband HZ       통과 대역 한쪽 폭 (기본 10000; M10/M20 은 16000)\n"
        << "  --shift HZ          신호가 입력 중심보다 위(+)/아래(-)로 벗어난 양 (기본 0)\n"
        << "  --ppm N             SDR 수정 발진기 오차 ppm (+ = 클럭이 빠름). --center-mhz 와 함께 사용\n"
        << "  --center-mhz F      SDR 중심 주파수 (ppm 보정 계산용)\n"
        << "  --print-rate        실제 출력 샘플율(정수)을 출력하고 종료\n"
        << "  --                  이후 명령을 직접 실행하고 그 stdout 을 입력으로 사용\n"
        << "출력: float32 인터리브 IQ → rs41mod ... --IQ 0.0 --lpIQ - <출력율> 32\n";
}

static bool parse_double(const char* s, double& v) {
    char* end = nullptr;
    v = std::strtod(s, &end);
    return end && end != s && *end == '\0';
}

// 입력 바이트 → float 인터리브 IQ 변환 + 처리 + 출력. 샘플 경계의 남은 바이트는 carry 에 보관.
struct Pump {
    rs41iq::Decimator* dec;
    bool f32;
    std::string carry;
    std::vector<float> in, out;

    bool feed(const char* data, size_t n) {
        carry.append(data, n);
        const size_t bps = f32 ? 8 : 4;  // 복소 샘플 1개 바이트 수
        const size_t usable = (carry.size() / bps) * bps;
        if (usable == 0) return true;
        const size_t ns = usable / bps;
        in.resize(2 * ns);
        if (f32) {
            std::memcpy(in.data(), carry.data(), usable);
        } else {
            for (size_t i = 0; i < 2 * ns; ++i) {
                const uint8_t* b = reinterpret_cast<const uint8_t*>(carry.data()) + 2 * i;
                const int16_t v = static_cast<int16_t>(static_cast<uint16_t>(b[0] | (b[1] << 8)));
                in[i] = static_cast<float>(v) * (1.0f / 32768.0f);
            }
        }
        carry.erase(0, usable);
        out.clear();
        dec->process(in.data(), ns, out);
        if (!out.empty()) {
            if (std::fwrite(out.data(), sizeof(float), out.size(), stdout) != out.size()) return false;
            std::fflush(stdout);
        }
        return true;
    }
};

int main(int argc, char** argv) {
    double in_rate = 0, out_rate = rs41iq::kTargetOutRate, shift = 0, ppm = 0, center_mhz = 0;
    double passband = rs41iq::kPassbandHz;
    bool f32 = false, print_rate = false;
    int cmd_start = -1;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto need = [&](double& v) {
            if (i + 1 >= argc || !parse_double(argv[++i], v)) {
                std::cerr << a << " 에 숫자 값이 필요합니다.\n";
                std::exit(2);
            }
        };
        if (a == "-h" || a == "--help") { usage(argv[0]); return 0; }
        else if (a == "--in-rate") need(in_rate);
        else if (a == "--out-rate") need(out_rate);
        else if (a == "--passband") need(passband);
        else if (a == "--shift") need(shift);
        else if (a == "--ppm") need(ppm);
        else if (a == "--center-mhz") need(center_mhz);
        else if (a == "--in-format") {
            if (i + 1 >= argc) { usage(argv[0]); return 2; }
            const std::string v = argv[++i];
            if (v == "s16") f32 = false;
            else if (v == "f32") f32 = true;
            else { std::cerr << "--in-format 은 s16 또는 f32\n"; return 2; }
        }
        else if (a == "--print-rate") print_rate = true;
        else if (a == "--") { cmd_start = i + 1; break; }
        else { std::cerr << "알 수 없는 옵션: " << a << "\n"; usage(argv[0]); return 2; }
    }
    if (in_rate < 100000.0) {
        std::cerr << "--in-rate 가 필요합니다 (>= 100000).\n";
        usage(argv[0]);
        return 2;
    }
    if (ppm != 0.0 && center_mhz <= 0.0) {
        std::cerr << "--ppm 을 쓰려면 --center-mhz 도 필요합니다.\n";
        return 2;
    }
    // 클럭이 ppm 만큼 빠르면 LO 가 f*(1+e) 가 되어 신호가 f*e 만큼 아래로 보인다 → 그만큼 올려준다.
    const double shift_total = shift - center_mhz * 1e6 * ppm * 1e-6;
    rs41iq::Decimator dec(in_rate, shift_total, out_rate, passband);
    const auto& pl = dec.plan();
    if (print_rate) {
        std::printf("%ld\n", pl.out_rate_int());
        return 0;
    }
    std::fprintf(stderr, "rs41_iqdec: %.0f Hz %s → %.3f Hz float32 IQ (D=%d%s), 이동 %.1f Hz\n", in_rate,
                 f32 ? "f32" : "s16", pl.out_rate, pl.total,
                 pl.stage2 > 1 ? (" = " + std::to_string(pl.stage1) + "x" + std::to_string(pl.stage2)).c_str() : "",
                 shift_total);

#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    Pump pump{&dec, f32, {}, {}, {}};
    std::vector<char> buf(1 << 16);

#ifndef _WIN32
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    int in_fd = STDIN_FILENO, err_fd = -1;
    pid_t child = -1;
    if (cmd_start >= 0) {
        if (cmd_start >= argc) { std::cerr << "-- 뒤에 실행할 명령이 필요합니다.\n"; return 2; }
        int po[2], pe[2];
        if (pipe(po) != 0 || pipe(pe) != 0) { std::perror("pipe"); return 1; }
        child = fork();
        if (child < 0) { std::perror("fork"); return 1; }
        if (child == 0) {
            dup2(po[1], STDOUT_FILENO);
            dup2(pe[1], STDERR_FILENO);
            close(po[0]); close(po[1]); close(pe[0]); close(pe[1]);
            execvp(argv[cmd_start], &argv[cmd_start]);
            std::fprintf(stderr, "%s 를 실행할 수 없습니다: %s\n", argv[cmd_start], std::strerror(errno));
            _exit(127);
        }
        close(po[1]); close(pe[1]);
        in_fd = po[0];
        err_fd = pe[0];
    }
    std::string errbuf;
    auto flush_err = [&](bool final_flush) {
        size_t pos;
        while ((pos = errbuf.find('\n')) != std::string::npos) {
            const std::string line = errbuf.substr(0, pos);
            errbuf.erase(0, pos + 1);
            // airspy_rx 는 1초마다 "Streaming at 2.500 MSPS" 를 찍는다 — 저널 도배 방지
            if (line.compare(0, 12, "Streaming at") == 0 || line.empty()) continue;
            std::fprintf(stderr, "[%s] %s\n", argv[cmd_start], line.c_str());
        }
        if (final_flush && !errbuf.empty()) {
            std::fprintf(stderr, "[%s] %s\n", argv[cmd_start], errbuf.c_str());
            errbuf.clear();
        }
    };
    bool ok = true;
    bool eof = false;
    while (!g_stop && ok && !eof) {
        pollfd fds[2];
        int nf = 0;
        fds[nf++] = {in_fd, POLLIN, 0};
        if (err_fd >= 0) fds[nf++] = {err_fd, POLLIN, 0};
        const int r = poll(fds, nf, 500);
        if (r < 0) { if (errno == EINTR) continue; break; }
        if (r == 0) continue;
        if (err_fd >= 0 && (fds[1].revents & (POLLIN | POLLHUP))) {
            const ssize_t n = read(err_fd, buf.data(), buf.size());
            if (n > 0) { errbuf.append(buf.data(), static_cast<size_t>(n)); flush_err(false); }
            else if (n == 0) { close(err_fd); err_fd = -1; }
        }
        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            const ssize_t n = read(in_fd, buf.data(), buf.size());
            if (n > 0) ok = pump.feed(buf.data(), static_cast<size_t>(n));
            else if (n == 0) eof = true;
            else if (errno != EINTR && errno != EAGAIN) eof = true;
        }
    }
    int rc = 0;
    if (child > 0) {
        kill(child, SIGTERM);  // 이미 끝났다면 무해
        // 남은 stderr 비우기 (오류 원인 보존)
        if (err_fd >= 0) {
            fcntl(err_fd, F_SETFL, O_NONBLOCK);
            ssize_t n;
            while ((n = read(err_fd, buf.data(), buf.size())) > 0) errbuf.append(buf.data(), static_cast<size_t>(n));
            close(err_fd);
        }
        flush_err(true);
        int status = 0;
        waitpid(child, &status, 0);
        if (WIFEXITED(status)) rc = WEXITSTATUS(status);
        else rc = 1;
        if (rc != 0 && !g_stop)
            std::fprintf(stderr, "rs41_iqdec: %s 가 종료 코드 %d 로 끝났습니다.\n", argv[cmd_start], rc);
    }
    return ok ? rc : 1;
#else
    if (cmd_start >= 0) { std::cerr << "Windows 에서는 -- 명령 실행을 지원하지 않습니다. 파이프를 사용하세요.\n"; return 2; }
    size_t got;
    while ((got = std::fread(buf.data(), 1, buf.size(), stdin)) > 0) {
        if (!pump.feed(buf.data(), got)) return 1;
    }
    return 0;
#endif
}
