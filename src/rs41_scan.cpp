// rs41_scan — 400–406 MHz 스펙트럼을 한 번 훑어 JSON 한 줄(stdout)로 낸다.
//
//   rs41_scan --airspy-rx airspy_rx --rate 10000000 --range 400:406 --gain 5 --seconds 0.5
//
// 동작: 범위를 덮는 중심 주파수마다 `airspy_rx -n <샘플수>` 를 실행해 int16 IQ 를 받아 평균 FFT 를 만들고,
//       캡처들을 하나의 스펙트럼으로 합친 뒤(DC 스퍼 구간은 다른 캡처로 대체) 잡음 바닥 대비 피크를 찾는다.
// Airspy 는 한 번에 한 프로세스만 열 수 있으므로, 수신 데몬(rs41_receiver_pi)이 파이프라인을 멈춘 뒤에만 실행한다.
// 오류는 {"ok":false,"error":"..."} 로 출력하고 종료 코드 1.
//
// 시험용: --from-file 중심MHz:경로 (int16 IQ 파일, 반복 가능) 이면 airspy_rx 를 실행하지 않는다.
#include "spectrum.hpp"

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iostream>

#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace rs41spec;

struct Args {
    std::string airspy_rx = "airspy_rx";
    double rate = 10e6;
    double lo_mhz = 400.0, hi_mhz = 406.0;
    std::vector<double> centers_mhz;
    double seconds = 0.5;
    std::string gain_mode = "sensitivity";
    int gain = 5, lna = 10, mixer = 10, vga = 10;
    std::string serial;
    bool bias_tee = false;
    double threshold_db = 8.0;
    double rx_freq_mhz = 0;
    std::vector<std::pair<double, std::string>> files;
};

static void fail(const std::string& msg) {
    std::printf("{\"ok\":false,\"error\":%s}\n", json_str(msg).c_str());
    std::fflush(stdout);
    std::exit(1);
}

struct CaptureResult {
    Capture cap;
    std::string err;
    bool ok = false;
};

static void feed_s16(Welch& w, const int16_t* v, size_t nsamp, double& clip_count, double& total) {
    std::vector<float> f(2 * 8192);
    size_t pos = 0;
    while (pos < nsamp) {
        const size_t take = std::min<size_t>(8192, nsamp - pos);
        for (size_t i = 0; i < 2 * take; ++i) {
            const int16_t s = v[2 * pos + i];
            f[i] = static_cast<float>(s) * (1.0f / 32768.0f);
            if (s >= 32000 || s <= -32000) clip_count += 1;
        }
        w.feed(f.data(), take);
        pos += take;
    }
    total += static_cast<double>(2 * nsamp);
}

static CaptureResult capture_file(double center_mhz, const std::string& path, double rate) {
    CaptureResult r;
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) { r.err = "파일을 열 수 없습니다: " + path; return r; }
    Welch w;
    std::vector<int16_t> buf(2 * 65536);
    double clip = 0, total = 0;
    size_t got;
    while ((got = std::fread(buf.data(), 4, 65536, fp)) > 0) feed_s16(w, buf.data(), got, clip, total);
    std::fclose(fp);
    r.cap.center_hz = center_mhz * 1e6;
    r.cap.rate_hz = rate;
    r.cap.power = w.power();
    r.cap.clip_fraction = total > 0 ? clip / total : 0;
    r.ok = w.blocks() > 4;
    if (!r.ok) r.err = "샘플이 너무 적습니다: " + path;
    return r;
}

#ifndef _WIN32
static CaptureResult capture_airspy(const Args& a, double center_mhz) {
    CaptureResult r;
    const size_t discard = static_cast<size_t>(a.rate * 0.1);  // 시작 직후 과도 구간 버림
    const size_t want = discard + static_cast<size_t>(a.rate * a.seconds);

    std::vector<std::string> argv_s;
    argv_s.push_back(a.airspy_rx);
    auto add = [&](const std::string& x) { argv_s.push_back(x); };
    add("-r"); add("-");
    add("-f"); { char b[32]; std::snprintf(b, sizeof b, "%.6f", center_mhz); add(b); }
    add("-a"); add(std::to_string(static_cast<long>(a.rate)));
    add("-t"); add("2");
    add("-n"); add(std::to_string(want));
    if (!a.serial.empty()) { add("-s"); add(a.serial); }
    if (a.bias_tee) { add("-b"); add("1"); }
    if (a.gain_mode == "manual") {
        add("-l"); add(std::to_string(a.lna));
        add("-m"); add(std::to_string(a.mixer));
        add("-v"); add(std::to_string(a.vga));
    } else {
        add(a.gain_mode == "linearity" ? "-g" : "-h");  // airspy_rx 의 -h 는 도움말이 아니라 sensitivity gain
        add(std::to_string(a.gain));
    }
    std::vector<char*> av;
    for (auto& s : argv_s) av.push_back(const_cast<char*>(s.c_str()));
    av.push_back(nullptr);

    int po[2], pe[2];
    if (pipe(po) != 0 || pipe(pe) != 0) { r.err = "pipe 실패"; return r; }
    const pid_t pid = fork();
    if (pid < 0) { r.err = "fork 실패"; return r; }
    if (pid == 0) {
        dup2(po[1], STDOUT_FILENO);
        dup2(pe[1], STDERR_FILENO);
        close(po[0]); close(po[1]); close(pe[0]); close(pe[1]);
        execvp(av[0], av.data());
        std::fprintf(stderr, "%s 를 실행할 수 없습니다: %s\n", av[0], std::strerror(errno));
        _exit(127);
    }
    close(po[1]); close(pe[1]);
    Welch w;
    std::vector<char> buf(1 << 16);
    std::string carry, errtxt;
    size_t seen = 0;
    double clip = 0, total = 0;
    bool eof_out = false, eof_err = false;
    const auto t0 = std::chrono::steady_clock::now();
    const double deadline_s = a.seconds * 3 + 10;  // 장치가 없거나 멈춘 경우
    std::vector<int16_t> tmp;
    while (!eof_out && seen < want) {
        pollfd fds[2] = {{po[0], POLLIN, 0}, {pe[0], POLLIN, 0}};
        const int pr = poll(fds, eof_err ? 1 : 2, 500);
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > deadline_s) {
            r.err = "airspy_rx 가 제때 데이터를 주지 않았습니다 (" + std::to_string(static_cast<int>(deadline_s)) + "초)";
            break;
        }
        if (pr < 0) { if (errno == EINTR) continue; break; }
        if (pr == 0) continue;
        if (!eof_err && (fds[1].revents & (POLLIN | POLLHUP))) {
            const ssize_t n = read(pe[0], buf.data(), buf.size());
            if (n > 0) { errtxt.append(buf.data(), static_cast<size_t>(n)); if (errtxt.size() > 2000) errtxt.erase(0, errtxt.size() - 2000); }
            else eof_err = true;
        }
        if (fds[0].revents & (POLLIN | POLLHUP)) {
            const ssize_t n = read(po[0], buf.data(), buf.size());
            if (n <= 0) { eof_out = true; continue; }
            carry.append(buf.data(), static_cast<size_t>(n));
            const size_t ns = carry.size() / 4;
            if (!ns) continue;
            tmp.resize(2 * ns);
            std::memcpy(tmp.data(), carry.data(), ns * 4);  // little-endian int16 (Pi/x86)
            carry.erase(0, ns * 4);
            size_t from = 0;
            if (seen < discard) from = std::min(ns, discard - seen);
            seen += ns;
            if (from < ns) {
                size_t cnt = ns - from;
                if (seen > want) cnt -= std::min(cnt, seen - want);
                feed_s16(w, tmp.data() + 2 * from, cnt, clip, total);
            }
        }
    }
    kill(pid, SIGTERM);
    close(po[0]);
    // 남은 stderr 읽기 (오류 원인)
    fcntl(pe[0], F_SETFL, O_NONBLOCK);
    ssize_t n;
    while ((n = read(pe[0], buf.data(), buf.size())) > 0) errtxt.append(buf.data(), static_cast<size_t>(n));
    close(pe[0]);
    int status = 0;
    waitpid(pid, &status, 0);

    r.cap.center_hz = center_mhz * 1e6;
    r.cap.rate_hz = a.rate;
    r.cap.power = w.power();
    r.cap.clip_fraction = total > 0 ? clip / total : 0;
    r.ok = w.blocks() > 4;
    if (!r.ok && r.err.empty()) {
        // 마지막 의미 있는 줄
        std::string last;
        std::istringstream is(errtxt);
        std::string line;
        while (std::getline(is, line)) if (!line.empty() && line.compare(0, 12, "Streaming at") != 0) last = line;
        r.err = "airspy_rx 에서 샘플을 받지 못했습니다" + (last.empty() ? std::string() : ": " + last);
    }
    return r;
}
#endif

int main(int argc, char** argv) {
    Args a;
    for (int i = 1; i < argc; ++i) {
        const std::string k = argv[i];
        auto val = [&]() -> std::string {
            if (i + 1 >= argc) { std::fprintf(stderr, "%s 에 값이 필요합니다.\n", k.c_str()); std::exit(2); }
            return argv[++i];
        };
        if (k == "-h" || k == "--help") {
            std::printf("사용법: %s [--airspy-rx PATH] [--rate HZ] [--range LO:HI(MHz)] [--centers a,b] [--seconds S]\n"
                        "        [--gain-mode sensitivity|linearity|manual] [--gain N] [--lna N --mixer N --vga N]\n"
                        "        [--serial HEX] [--bias-tee] [--threshold DB] [--rx-freq MHz] [--from-file 중심MHz:경로]\n"
                        "출력: JSON 한 줄 (stdout)\n", argv[0]);
            return 0;
        } else if (k == "--airspy-rx") a.airspy_rx = val();
        else if (k == "--rate") a.rate = std::atof(val().c_str());
        else if (k == "--range") {
            const std::string v = val();
            const auto c = v.find(':');
            if (c == std::string::npos) fail("--range 는 LO:HI 형식");
            a.lo_mhz = std::atof(v.substr(0, c).c_str());
            a.hi_mhz = std::atof(v.substr(c + 1).c_str());
        } else if (k == "--centers") {
            std::string v = val(), cur;
            for (char ch : v + ",") { if (ch == ',') { if (!cur.empty()) a.centers_mhz.push_back(std::atof(cur.c_str())); cur.clear(); } else cur.push_back(ch); }
        } else if (k == "--seconds") a.seconds = std::atof(val().c_str());
        else if (k == "--gain-mode") a.gain_mode = val();
        else if (k == "--gain") a.gain = std::atoi(val().c_str());
        else if (k == "--lna") a.lna = std::atoi(val().c_str());
        else if (k == "--mixer") a.mixer = std::atoi(val().c_str());
        else if (k == "--vga") a.vga = std::atoi(val().c_str());
        else if (k == "--serial") a.serial = val();
        else if (k == "--bias-tee") a.bias_tee = true;
        else if (k == "--threshold") a.threshold_db = std::atof(val().c_str());
        else if (k == "--rx-freq") a.rx_freq_mhz = std::atof(val().c_str());
        else if (k == "--from-file") {
            const std::string v = val();
            const auto c = v.find(':');
            if (c == std::string::npos) fail("--from-file 은 중심MHz:경로 형식");
            a.files.push_back({std::atof(v.substr(0, c).c_str()), v.substr(c + 1)});
        } else {
            std::fprintf(stderr, "알 수 없는 옵션: %s\n", k.c_str());
            return 2;
        }
    }
    if (a.lo_mhz < 399.0 || a.hi_mhz > 407.0 || a.hi_mhz <= a.lo_mhz) fail("--range 는 399–407 MHz 안이어야 합니다");
    if (a.rate < 2e6 || a.rate > 10.1e6) fail("--rate 는 2.5 또는 10 MSPS (Airspy R2)");
    if (a.seconds < 0.1 || a.seconds > 10) fail("--seconds 는 0.1–10");
    if (a.gain < 0 || a.gain > 21 || a.lna < 0 || a.lna > 14 || a.mixer < 0 || a.mixer > 15 || a.vga < 0 || a.vga > 15)
        fail("이득 범위 오류 (gain 0..21, lna 0..14, mixer 0..15, vga 0..15)");
    if (a.gain_mode != "sensitivity" && a.gain_mode != "linearity" && a.gain_mode != "manual") fail("--gain-mode 오류");

    std::vector<CaptureResult> results;
    std::vector<double> centers_used;
    if (!a.files.empty()) {
        for (auto& f : a.files) {
            results.push_back(capture_file(f.first, f.second, a.rate));
            centers_used.push_back(f.first);
        }
    } else {
#ifdef _WIN32
        fail("Windows 에서는 --from-file 만 지원합니다");
#else
        if (a.centers_mhz.empty()) {
            for (double c : plan_centers(a.lo_mhz * 1e6, a.hi_mhz * 1e6, a.rate)) a.centers_mhz.push_back(c / 1e6);
        }
        for (double c : a.centers_mhz) {
            results.push_back(capture_airspy(a, c));
            centers_used.push_back(c);
            if (!results.back().ok) break;
            usleep(250000);  // 장치가 완전히 닫히길 잠깐 기다림
        }
#endif
    }
    std::vector<Capture> caps;
    double max_clip = 0;
    for (auto& r : results) {
        if (!r.ok) fail(r.err);
        max_clip = std::max(max_clip, r.cap.clip_fraction);
        caps.push_back(std::move(r.cap));
    }
    const Combined sp = combine(caps, a.lo_mhz * 1e6, a.hi_mhz * 1e6);
    const Analysis an = find_peaks(sp, a.threshold_db);

    ScanMeta m;
    const std::time_t now = std::time(nullptr);
    char tb[64];
    std::strftime(tb, sizeof tb, "%Y-%m-%d %H:%M:%S", std::localtime(&now));
    m.time_iso = tb;
    m.epoch = static_cast<double>(now);
    m.gain_desc = a.gain_mode == "manual"
                      ? "manual lna=" + std::to_string(a.lna) + " mixer=" + std::to_string(a.mixer) + " vga=" + std::to_string(a.vga)
                      : a.gain_mode + " " + std::to_string(a.gain);
    m.rx_freq_mhz = a.rx_freq_mhz;
    m.max_clip = max_clip;
    m.centers_mhz = centers_used;
    m.rate_hz = a.rate;
    m.seconds_per_capture = a.seconds;
    if (max_clip > 0.001) m.warnings.push_back("ADC 포화(클리핑)가 감지되었습니다. 이득을 낮추세요 (가짜 스퍼가 생길 수 있음).");
    for (const auto& p : an.peaks)
        if (p.dbfs > -12.0) {
            m.warnings.push_back("매우 강한 신호가 있습니다 (" + fixed(p.freq_hz / 1e6, 3) + " MHz, " + fixed(p.dbfs, 0) +
                                 " dBFS). 수신기 과부하 가능성: 이득을 낮추세요.");
            break;
        }
    std::printf("%s\n", to_json(sp, an, m).c_str());
    return 0;
}
