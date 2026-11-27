// rs41_receiver.cpp
// RTL-SDR + rtl_fm + (sox) + rs41mod 를 묶는 Vaisala RS41 실시간 수신 래퍼.
//
// RS41 은 400–406 MHz 기상관측 대역의 4800 baud GFSK 텔레메트리다.
// 이 프로그램은 디코더를 직접 구현하지 않고, rs1729 의 rs41mod 와 기존 파이프라인을 실행한다.
//
// 권장 파이프라인 출처:
//   1) projecthorus/radiosonde_auto_rx auto_rx/autorx/sdr_wrappers.py get_sdr_fm_cmd
//      + decode.py (RS41):
//        rtl_fm -M fm -F9 -p <ppm> -d <dev> [-g gain] -s 15000 -f <Hz>
//        | sox -t raw -r 15000 -e s -b 16 -c 1 - -r 48000 -b 16 -t wav - highpass 20 lowpass 2600
//        | rs41mod --ptu2 --json [--jsnsubfrm1]
//      (--json 은 rs41mod 소스에서 ecc=2, crc=1 을 함께 켠다)
//   2) rs1729/RS#31 권장 IQ (sox 불필요, 약신호에 유리):
//        rtl_fm -p <ppm> -M raw -s 48000 -f <freq> | rs41mod --ptu2 --json --IQ 0.0 --lpIQ - 48000 16
//   3) rs1729/RS#31 FM+sox:
//        rtl_fm -p 0 -M fm -s 12k -f 402.0M | sox -t raw -r 12k -e s -b 16 -c 1 - -r 48000 -t wav -
//        | rs41mod -v --ptu2
//
// XDATA: rs41mod --json 의 "aux" 필드(0x7E AUX 블록의 ASCII 헥스, 여러 개는 # 구분).
//        실시간 줄에 기기 ID/원시 헥스를 표시하고, auto_rx 호환 CSV 의 aux_data 열에 저장한다.
//
// 사용 예:
//   rs41_receiver --freq 403.5 --csv sonde.csv
//   rs41_receiver --freq 401.5 --iq --ppm 1 --gain 40
//   rs41_receiver --file capture.wav --csv decoded.csv
//   rs41_receiver --json-file samples/sample_rs41mod.jsonl --csv out.csv

#include "rs41_common.hpp"
#include "xdata.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <iomanip>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <process.h>
#else
#include <csignal>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <errno.h>
#endif

namespace {

std::atomic<bool> g_stop{false};

void setup_utf8_console() {
#ifdef _WIN32
    SetConsoleOutputCP(65001);
    SetConsoleCP(65001);
#endif
}

void print_usage(const char* argv0) {
    std::cout
        << "사용법: " << argv0 << " [옵션]\n"
        << "\n"
        << "RTL-SDR 로 Vaisala RS41 (400–406 MHz, GFSK 4800 baud) 신호를 받아\n"
        << "rs41mod 로 디코딩하고, 분석기가 읽는 auto_rx 형식 CSV 로 저장합니다.\n"
        << "완전한 디코더는 포함하지 않습니다. rs41mod 가 필요합니다.\n"
        << "\n"
        << "옵션:\n"
        << "  --freq FREQ          수신 주파수 (400–406 MHz). 예: 403.5  또는  403500000\n"
        << "  --ppm N              RTL-SDR 주파수 보정 (ppm, 기본 0)\n"
        << "  --gain G             수신 이득 dB. 생략 또는 -1 이면 AGC\n"
        << "  --device N           RTL-SDR 장치 번호/시리얼 (기본 0)\n"
        << "  --decoder PATH       rs41mod 실행 파일 경로 (기본: rs41mod)\n"
        << "  --rtl-fm PATH        rtl_fm 경로 (기본: rtl_fm)\n"
        << "  --sox PATH           sox 경로 (기본: sox)\n"
        << "  --use-sox            FM 파이프라인에 sox 를 사용 (기본, sox 가 있을 때)\n"
        << "  --no-sox             sox 를 쓰지 않음. sox 가 없으면 --iq 로 전환하거나 안내\n"
        << "  --iq                 IQ 파이프라인 (rtl_fm -M raw + rs41mod --IQ 0.0 --lpIQ)\n"
        << "  --csv FILE           auto_rx 형식 CSV 로 저장/추가\n"
        << "  --wav FILE           FM 오디오를 WAV 로도 저장 (sox tee, Linux/msys)\n"
        << "  --raw-iq FILE        IQ 원본을 파일로 저장 (--iq 일 때)\n"
        << "  --file WAV           녹음된 WAV 를 rs41mod 로 디코딩 (실시간 SDR 불필요)\n"
        << "  --json-file FILE     rs41mod JSON 줄이 있는 파일을 파싱 (테스트용)\n"
        << "  --jsnsubfrm          rs41mod 에 --jsnsubfrm1 추가 (교정 필드, 기본 꺼짐)\n"
        << "  --invert             rs41mod -i (스펙트럼 반전)\n"
        << "  --dry-run            파이프라인만 출력하고 실행하지 않음\n"
        << "  -h, --help           이 도움말\n"
        << "\n"
        << "종료: Ctrl+C 로 자식 프로세스(rtl_fm, sox, rs41mod)를 정리합니다.\n";
}

std::string install_hints() {
    return std::string(
        "도구 설치 안내:\n"
        "  Linux:\n"
        "    sudo apt install rtl-sdr sox build-essential\n"
        "    git clone https://github.com/rs1729/RS.git\n"
        "    cd RS/demod/mod\n"
        "    gcc -c demod_mod.c\n"
        "    gcc -c bch_ecc_mod.c\n"
        "    gcc rs41mod.c demod_mod.o bch_ecc_mod.o -lm -o rs41mod\n"
        "    sudo cp rs41mod /usr/local/bin/\n"
        "  Windows:\n"
        "    - rtl_fm: osmocom/rtl-sdr 또는 RTL-SDR Blog 배포 바이너리를 PATH 에 추가\n"
        "    - sox: https://sox.sourceforge.net/ 또는 MSYS2 (pacman -S sox)\n"
        "    - rs41mod: MSYS2/MinGW 에서 위와 같이 gcc 로 빌드하거나 WSL 을 사용\n");
}

#ifdef _WIN32
BOOL WINAPI console_handler(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
        g_stop = true;
        return TRUE;
    }
    return FALSE;
}
#else
void on_signal(int) { g_stop = true; }
#endif

void install_stop_handler() {
#ifdef _WIN32
    SetConsoleCtrlHandler(console_handler, TRUE);
#else
    struct sigaction sa{};
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    // 파이프가 끊겨도 죽지 않게
    signal(SIGPIPE, SIG_IGN);
#endif
}

bool file_on_path(const std::string& name) {
#ifdef _WIN32
    std::string cmd = "where " + name + " >NUL 2>&1";
#else
    std::string cmd = "command -v " + name + " >/dev/null 2>&1";
#endif
    return std::system(cmd.c_str()) == 0;
}

// 주파수 문자열을 MHz 로. 400–406 MHz 만 허용.
// 1e7 보다 크면 Hz, 1000–1e7 이면 kHz, 그 외는 MHz 로 본다.
bool parse_freq_mhz(const std::string& s, double& mhz, std::string& err) {
    try {
        size_t idx = 0;
        double v = std::stod(s, &idx);
        if (idx == 0) {
            err = "주파수를 해석할 수 없습니다.";
            return false;
        }
        std::string unit = rs41::trim(s.substr(idx));
        unit = rs41::to_lower(unit);
        if (unit == "hz") v = v / 1e6;
        else if (unit == "khz" || unit == "k") v = v / 1e3;
        else if (unit == "mhz" || unit == "m" || unit.empty()) {
            if (v > 1e7) v = v / 1e6;       // 403500000 Hz
            else if (v > 1000.0) v = v / 1e3;  // 403500 kHz
        } else {
            err = "알 수 없는 주파수 단위: " + unit;
            return false;
        }
        if (v < 400.0 || v > 406.0) {
            err = "주파수는 400–406 MHz 범위여야 합니다 (RS41 기상관측 대역). 입력: " +
                  rs41::fmt_num(v, 6) + " MHz";
            return false;
        }
        mhz = v;
        return true;
    } catch (...) {
        err = "주파수를 해석할 수 없습니다.";
        return false;
    }
}

std::string format_hz(double mhz) {
    std::ostringstream oss;
    oss << static_cast<long long>(std::llround(mhz * 1e6));
    return oss.str();
}

std::string quote_arg(const std::string& s) {
#ifdef _WIN32
    if (s.find_first_of(" \t\"") == std::string::npos) return s;
    std::string o = "\"";
    o += s;
    o += "\"";
    return o;
#else
    if (s.find_first_of(" \t\"'\\$&;|*?<>()[]{}") == std::string::npos) return s;
    std::string o = "'";
    for (char c : s) {
        if (c == '\'') o += "'\\''";
        else o += c;
    }
    o += "'";
    return o;
#endif
}

struct Options {
    double freq_mhz = NAN;
    int ppm = 0;
    double gain = -1;
    std::string device = "0";
    std::string decoder = "rs41mod";
    std::string rtl_fm = "rtl_fm";
    std::string sox = "sox";
    bool force_sox = false;
    bool no_sox = false;
    bool iq = false;
    bool jsnsubfrm = false;
    bool invert = false;
    bool dry_run = false;
    std::string csv;
    std::string wav;
    std::string raw_iq;
    std::string wav_in;
    std::string json_file;
};

std::string decoder_args(const Options& opt) {
    std::string a = "--ptu2 --json";
    if (opt.jsnsubfrm) a += " --jsnsubfrm1";
    if (opt.invert) a += " -i";
    return a;
}

std::string build_pipeline(const Options& opt, bool sox_available, std::string& mode_note) {
    const std::string dec = quote_arg(opt.decoder) + " " + decoder_args(opt);
    std::string rtl_common = quote_arg(opt.rtl_fm) + " -p " + std::to_string(opt.ppm) +
                             " -d " + quote_arg(opt.device);
    if (opt.gain >= 0) {
        std::ostringstream g;
        g << std::fixed << std::setprecision(1) << opt.gain;
        rtl_common += " -g " + g.str();
    }

    if (!opt.wav_in.empty()) {
        mode_note = "파일 모드 (WAV → rs41mod)";
        return dec + " " + quote_arg(opt.wav_in);
    }

    if (opt.iq || (opt.no_sox && !sox_available)) {
        mode_note = "IQ 파이프라인 (rs1729/RS#31: rtl_fm -M raw | rs41mod --IQ 0.0 --lpIQ)";
        std::string cmd = rtl_common + " -M raw -s 48000 -F9 -f " + format_hz(opt.freq_mhz);
#ifndef _WIN32
        cmd += " 2>/dev/null";
#endif
        if (!opt.raw_iq.empty()) {
#ifdef _WIN32
            cmd += " | tee " + quote_arg(opt.raw_iq);
#else
            cmd += " | tee " + quote_arg(opt.raw_iq);
#endif
        }
        cmd += " | " + quote_arg(opt.decoder) + " " + decoder_args(opt) + " --IQ 0.0 --lpIQ - 48000 16";
        return cmd;
    }

    // auto_rx 스타일 FM: rtl_fm -s 15000 | sox resample+filter 48k wav | rs41mod
    mode_note = "FM 파이프라인 (auto_rx: rtl_fm -M fm -F9 -s 15k | sox 48k highpass 20 lowpass 2600 | rs41mod)";
    std::string cmd = rtl_common + " -M fm -F9 -s 15000 -f " + format_hz(opt.freq_mhz);
#ifndef _WIN32
    cmd += " 2>/dev/null";
#endif
    cmd += " | " + quote_arg(opt.sox) +
           " -t raw -r 15000 -e s -b 16 -c 1 - -r 48000 -b 16 -t wav - highpass 20 lowpass 2600";
#ifndef _WIN32
    cmd += " 2>/dev/null";
#endif
    if (!opt.wav.empty()) {
        cmd += " | tee " + quote_arg(opt.wav);
    }
    cmd += " | " + dec;
    return cmd;
}

#ifdef _WIN32
struct ProcPipe {
    FILE* fp = nullptr;
    PROCESS_INFORMATION pi{};
    bool use_popen = true;

    bool start(const std::string& cmdline) {
        // cmd.exe 파이프라인. Ctrl+C 시 콘솔 그룹에 전달되고, stop 때 taskkill /T 사용.
        std::string full = "cmd.exe /S /C \"" + cmdline + "\"";
        fp = _popen(full.c_str(), "r");
        return fp != nullptr;
    }

    bool read_line(std::string& line) {
        if (!fp) return false;
        char buf[4096];
        if (!fgets(buf, sizeof(buf), fp)) return false;
        line = buf;
        if (!line.empty() && line.back() == '\n') line.pop_back();
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return true;
    }

    void stop() {
        // 같은 콘솔의 파이프라인 정리를 시도
        if (fp) {
            _pclose(fp);
            fp = nullptr;
        }
    }
};
#else
struct ProcPipe {
    FILE* fp = nullptr;
    pid_t pgid = -1;
    int pipe_fd[2]{-1, -1};

    bool start(const std::string& cmdline) {
        if (pipe(pipe_fd) != 0) return false;
        pid_t pid = fork();
        if (pid < 0) {
            close(pipe_fd[0]);
            close(pipe_fd[1]);
            return false;
        }
        if (pid == 0) {
            // 자식: 새 프로세스 그룹
            setpgid(0, 0);
            dup2(pipe_fd[1], STDOUT_FILENO);
            close(pipe_fd[0]);
            close(pipe_fd[1]);
            // stderr 는 디코더 메시지를 볼 수 있게 유지
            execl("/bin/sh", "sh", "-c", cmdline.c_str(), (char*)nullptr);
            _exit(127);
        }
        setpgid(pid, pid);
        pgid = pid;
        close(pipe_fd[1]);
        fp = fdopen(pipe_fd[0], "r");
        return fp != nullptr;
    }

    bool read_line(std::string& line) {
        if (!fp) return false;
        char buf[8192];
        if (!fgets(buf, sizeof(buf), fp)) return false;
        line = buf;
        if (!line.empty() && line.back() == '\n') line.pop_back();
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return true;
    }

    void stop() {
        if (pgid > 0) {
            kill(-pgid, SIGTERM);
            // 짧게 기다린 뒤 강제 종료
            for (int i = 0; i < 10; ++i) {
                int status = 0;
                pid_t w = waitpid(-pgid, &status, WNOHANG);
                if (w < 0) break;
                usleep(50000);
            }
            kill(-pgid, SIGKILL);
            int status = 0;
            waitpid(-pgid, &status, 0);
            pgid = -1;
        }
        if (fp) {
            fclose(fp);
            fp = nullptr;
        }
    }
};
#endif

void print_live(const rs41::Telemetry& t) {
    std::cout << t.timestamp;
    if (t.timestamp.empty()) std::cout << "--------";
    std::cout << "  " << (t.serial.empty() ? "?" : t.serial);
    if (t.frame >= 0) std::cout << "  frame=" << t.frame;
    if (rs41::valid_lat(t.lat) && rs41::valid_lon(t.lon)) {
        std::cout << "  " << rs41::fmt_num(t.lat, 5) << "," << rs41::fmt_num(t.lon, 5);
    }
    if (rs41::valid_alt(t.alt)) std::cout << "  alt=" << rs41::fmt_num(t.alt, 1) << "m";
    if (rs41::valid_temp(t.temp)) std::cout << "  T=" << rs41::fmt_num(t.temp, 1) << "C";
    if (rs41::valid_humidity(t.humidity)) std::cout << "  RH=" << rs41::fmt_num(t.humidity, 1) << "%";
    if (rs41::valid_pressure(t.pressure)) std::cout << "  P=" << rs41::fmt_num(t.pressure, 1) << "hPa";
    if (rs41::valid_vel(t.vel_v)) std::cout << "  vz=" << rs41::fmt_num(t.vel_v, 1);
    auto blocks = rs41::parse_xdata(t.aux_data);
    if (!blocks.empty()) {
        std::cout << "  " << rs41::format_xdata_live(blocks);
    }
    std::cout << "\n";
    std::cout.flush();
}

class CsvWriter {
public:
    bool open(const std::string& path) {
        path_ = path;
        std::ifstream probe(path);
        const bool exists = probe.good() && probe.peek() != std::ifstream::traits_type::eof();
        probe.close();
        out_.open(path, std::ios::app);
        if (!out_) return false;
        if (!exists) {
            out_ << rs41::csv_header_line(true);
            out_.flush();
        }
        return true;
    }

    void write(const rs41::Telemetry& t) {
        if (!out_) return;
        out_ << rs41::telemetry_to_csv_line(t, true);
        out_.flush();
        ++n_;
    }

    int count() const { return n_; }

private:
    std::string path_;
    std::ofstream out_;
    int n_ = 0;
};

int process_json_stream(std::function<bool(std::string&)> next_line, CsvWriter* csv) {
    std::string line;
    int decoded = 0, ignored = 0;
    while (!g_stop && next_line(line)) {
        const std::string tline = rs41::trim(line);
        if (tline.empty()) continue;
        // JSON 이 아닌 디코더 로그는 표준에러처럼 보여 주고 건너뛴다
        if (tline[0] != '{') {
            std::cerr << tline << "\n";
            continue;
        }
        rs41::Telemetry tel;
        if (!rs41::telemetry_from_rs41mod_json(tline, tel)) {
            ++ignored;
            continue;
        }
        rs41::fill_xdata_fields(tel);
        print_live(tel);
        if (csv) csv->write(tel);
        ++decoded;
    }
    std::cerr << "수신 종료. 디코딩된 프레임: " << decoded;
    if (ignored) std::cerr << ", 무시: " << ignored;
    std::cerr << "\n";
    return decoded > 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    setup_utf8_console();
    install_stop_handler();

    Options opt;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto need = [&](const char* name) -> std::string {
            if (i + 1 >= argc) {
                std::cerr << name << " 에 값이 필요합니다.\n";
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "-h" || a == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (a == "--freq") {
            std::string err;
            if (!parse_freq_mhz(need("--freq"), opt.freq_mhz, err)) {
                std::cerr << err << "\n";
                return 2;
            }
        } else if (a == "--ppm") {
            opt.ppm = std::stoi(need("--ppm"));
        } else if (a == "--gain") {
            opt.gain = std::stod(need("--gain"));
        } else if (a == "--device") {
            opt.device = need("--device");
        } else if (a == "--decoder") {
            opt.decoder = need("--decoder");
        } else if (a == "--rtl-fm") {
            opt.rtl_fm = need("--rtl-fm");
        } else if (a == "--sox") {
            opt.sox = need("--sox");
        } else if (a == "--use-sox") {
            opt.force_sox = true;
        } else if (a == "--no-sox") {
            opt.no_sox = true;
        } else if (a == "--iq") {
            opt.iq = true;
        } else if (a == "--csv") {
            opt.csv = need("--csv");
        } else if (a == "--wav") {
            opt.wav = need("--wav");
        } else if (a == "--raw-iq") {
            opt.raw_iq = need("--raw-iq");
        } else if (a == "--file") {
            opt.wav_in = need("--file");
        } else if (a == "--json-file") {
            opt.json_file = need("--json-file");
        } else if (a == "--jsnsubfrm") {
            opt.jsnsubfrm = true;
        } else if (a == "--invert") {
            opt.invert = true;
        } else if (a == "--dry-run") {
            opt.dry_run = true;
        } else {
            std::cerr << "알 수 없는 옵션: " << a << "\n";
            print_usage(argv[0]);
            return 2;
        }
    }

    const bool offline = !opt.json_file.empty() || !opt.wav_in.empty();
    if (!offline && !std::isfinite(opt.freq_mhz)) {
        std::cerr << "--freq 가 필요합니다 (또는 --file / --json-file).\n";
        print_usage(argv[0]);
        return 2;
    }

    CsvWriter writer;
    CsvWriter* csv = nullptr;
    if (!opt.csv.empty()) {
        if (!writer.open(opt.csv)) {
            std::cerr << "CSV 를 열 수 없습니다: " << opt.csv << "\n";
            return 1;
        }
        csv = &writer;
        std::cerr << "CSV 저장: " << opt.csv << "\n";
    }

    // 테스트: JSON 줄 파일
    if (!opt.json_file.empty()) {
        std::ifstream in(opt.json_file);
        if (!in) {
            std::cerr << "JSON 파일을 열 수 없습니다: " << opt.json_file << "\n";
            return 1;
        }
        auto next = [&](std::string& line) -> bool { return static_cast<bool>(std::getline(in, line)); };
        return process_json_stream(next, csv);
    }

    const bool have_decoder = file_on_path(opt.decoder) ||
#ifdef _WIN32
                              file_on_path(opt.decoder + ".exe");
#else
                              false;
#endif
    // file_on_path 는 PATH 만 본다. 절대/상대 경로는 파일 존재로 확인.
    auto exists_file = [](const std::string& p) {
        std::ifstream f(p);
        return f.good();
    };
    const bool decoder_ok = have_decoder || exists_file(opt.decoder);

    if (!opt.wav_in.empty()) {
        if (!exists_file(opt.wav_in)) {
            std::cerr << "WAV 파일을 찾을 수 없습니다: " << opt.wav_in << "\n";
            return 1;
        }
        if (!decoder_ok) {
            std::cerr << "디코더를 찾을 수 없습니다: " << opt.decoder << "\n";
            std::cerr << install_hints();
            return 1;
        }
        std::string note;
        const std::string cmd = build_pipeline(opt, true, note);
        std::cerr << note << "\n명령: " << cmd << "\n";
        if (opt.dry_run) return 0;
        ProcPipe proc;
        if (!proc.start(cmd)) {
            std::cerr << "프로세스를 시작하지 못했습니다.\n";
            return 1;
        }
        auto next = [&](std::string& line) -> bool {
            if (g_stop) return false;
            return proc.read_line(line);
        };
        const int rc = process_json_stream(next, csv);
        proc.stop();
        return rc;
    }

    // 실시간 수신
    const bool have_rtl = file_on_path(opt.rtl_fm) || exists_file(opt.rtl_fm);
    const bool have_sox = file_on_path(opt.sox) || exists_file(opt.sox);

    if (!have_rtl) {
        std::cerr << "rtl_fm 을 찾을 수 없습니다 (" << opt.rtl_fm << ").\n";
        std::cerr << install_hints();
        if (opt.dry_run) {
            // dry-run 은 명령을 보여 주기만 한다
        } else {
            return 1;
        }
    }
    if (!decoder_ok) {
        std::cerr << "rs41mod 디코더를 찾을 수 없습니다 (" << opt.decoder << ").\n";
        std::cerr << "오디오만 저장하거나, 아래 파이프라인을 수동으로 실행할 수 있습니다.\n";
        std::cerr << install_hints();
        if (!opt.dry_run && opt.wav.empty() && opt.raw_iq.empty()) return 1;
    }

    bool sox_ok = have_sox;
    if (opt.no_sox) sox_ok = false;
    if (!opt.iq && !opt.no_sox && !have_sox) {
        std::cerr << "sox 가 없어 IQ 파이프라인(--iq, sox 불필요)으로 전환합니다.\n";
        opt.iq = true;
    }
    if (opt.force_sox && !have_sox) {
        std::cerr << "sox 를 찾을 수 없습니다.\n";
        std::cerr << install_hints();
        if (!opt.dry_run) return 1;
    }

    std::string note;
    const std::string cmd = build_pipeline(opt, sox_ok || have_sox, note);
    std::cerr << note << "\n";
    std::cerr << "주파수: " << rs41::fmt_num(opt.freq_mhz, 6) << " MHz\n";
    std::cerr << "명령: " << cmd << "\n";
    if (opt.dry_run) return 0;

    if (!decoder_ok) {
        std::cerr << "디코더가 없어 실행을 중단합니다. --dry-run 으로 명령만 확인할 수 있습니다.\n";
        return 1;
    }

    ProcPipe proc;
    if (!proc.start(cmd)) {
        std::cerr << "수신 파이프라인을 시작하지 못했습니다.\n";
        return 1;
    }
    auto next = [&](std::string& line) -> bool {
        if (g_stop) return false;
        return proc.read_line(line);
    };
    const int rc = process_json_stream(next, csv);
    proc.stop();
    return rc;
}
