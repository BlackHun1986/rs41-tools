// rs41_receiver_pi.cpp
// Raspberry Pi 용 RS41 수신 데몬 (C++17).
// 기본은 IQ 파이프라인(rtl_fm -M raw -F9 -s 48k, sox 불필요)으로 CPU 부하를 낮춘다.
// systemd 포그라운드 실행, 설정 파일, 일별 CSV 순환, 주파수 스캔, UDP, GPIO LED, XDATA 지원.
//
// 사용 예:
//   rs41_receiver_pi --config /etc/rs41-tools/rs41_receiver.conf
//   rs41_receiver_pi --freq 403.5 --output-dir /var/log/rs41-tools
//   rs41_receiver_pi --json-file samples/sample_rs41mod.jsonl --output-dir /tmp/rs41

#include "rs41_control.hpp"
#include "rs41_rx_runtime.hpp"

#include <chrono>
#include <iostream>

using rs41rx::Options;
using rs41rx::Logger;
using rs41rx::RotatingCsv;
using rs41rx::UdpSender;
using rs41rx::GpioLed;
using rs41rx::ProcPipe;
using rs41rx::FrameHandlers;
using rs41rx::g_stop;

static void print_usage(const char* argv0) {
    std::cout
        << "사용법: " << argv0 << " [옵션]\n"
        << "\n"
        << "Raspberry Pi 에서 Vaisala RS41 (400–406 MHz) 을 수신하는 데몬입니다.\n"
        << "기본 파이프라인은 sox 없는 IQ 모드입니다 (rtl_fm -M raw -F9 -s 48k | rs41mod --IQ).\n"
        << "XDATA 는 데스크톱 수신기와 동일한 파서/레지스트리를 사용합니다.\n"
        << "\n"
        << "옵션:\n"
        << "  --config FILE        키=값 설정 파일 (CLI 가 설정보다 우선)\n"
        << "  --freq FREQ          수신 주파수 400–406 MHz\n"
        << "  --scan LIST          쉼표로 구분한 주파수 목록. 예: 403.0,403.5,404.0\n"
        << "  --scan-dwell N       스캔 시 주파수당 대기 초 (기본 20)\n"
        << "  --lock-timeout N     잠금 후 프레임이 없으면 스캔 재개 (초, 기본 45)\n"
        << "  --ppm N              RTL-SDR ppm 보정\n"
        << "  --gain G             이득 dB, -1 이면 AGC\n"
        << "  --device N           장치 번호/시리얼\n"
        << "  --decoder PATH       rs41mod 경로\n"
        << "  --model M            존데 모델 rs41(기본)|m10|m20|imet54|imet4 (설정 model=, decoder_m10= 등)\n"
        << "  --rtl-fm PATH        rtl_fm 경로\n"
        << "  --sdr rtlsdr|airspy  SDR 백엔드 (기본 rtlsdr). airspy: airspy_rx | rs41_iqdec | rs41mod\n"
        << "  --airspy-rate HZ     2500000 (기본) 또는 10000000 (Airspy R2)\n"
        << "  --airspy-gain-mode sensitivity|linearity|manual   (기본 sensitivity)\n"
        << "  --airspy-gain N      sensitivity/linearity 이득 0..21 (기본 12)\n"
        << "  --airspy-lna N / --airspy-mixer N / --airspy-vga N   manual 이득 (0..14 / 0..15 / 0..15)\n"
        << "  --airspy-bias-tee    바이어스 티 켜기 (기본 꺼짐, --airspy-serial 필요)\n"
        << "  --airspy-serial HEX  장치 시리얼 (airspy_info). 여러 대일 때 선택용\n"
        << "  --airspy-rx PATH / --iqdec PATH   airspy_rx / rs41_iqdec 경로\n"
        << "                       (--ppm 은 Airspy 에서는 rs41_iqdec 가 소프트웨어로 보정)\n"
        << "  --iq / --no-sox      IQ 모드 (기본)\n"
        << "  --use-sox            auto_rx 스타일 FM+sox 파이프라인\n"
        << "  --output-dir DIR     CSV 출력 디렉터리 (일별 순환: SERIAL_YYYYMMDD.csv)\n"
        << "  --csv FILE           고정 CSV 경로 (순환 없이 이 파일만 사용하려면 함께 --csv-rotate none)\n"
        << "  --csv-rotate daily|none\n"
        << "  --udp-host HOST      디코딩된 프레임을 UDP 로 전송 (기본 포트 50000, json)\n"
        << "  --udp-port PORT\n"
        << "  --udp-format json|csv\n"
        << "  --gpio-led PIN       BCM 핀 번호. pinctrl/raspi-gpio/gpioset/sysfs 가 있으면 사용\n"
        << "  --log-file FILE      파일 로그 (stderr 에도 출력)\n"
        << "  --json-file FILE     rs41mod JSON 줄 파일 파싱 (시험용, SDR 불필요)\n"
        << "  --file WAV           녹음 WAV 디코딩\n"
        << "  --jsnsubfrm          rs41mod --jsnsubfrm1\n"
        << "  --invert             rs41mod -i\n"
        << "  --daemon             systemd 가 아닐 때 백그라운드로 전환 (Type=simple 에서는 불필요)\n"
        << "  --dry-run            파이프라인만 출력\n"
        << "  -h, --help\n"
        << "\n"
        << "종료: SIGINT/SIGTERM (systemctl stop, Ctrl+C) 이 자식 프로세스를 정리합니다.\n";
}

static const char* install_hints() {
    return "도구 설치는 raspberrypi/install.sh 를 사용하거나 README 의 라즈베리파이 절을 참고하세요.\n";
}

static int process_offline(Options& opt, FrameHandlers& h, Logger& log) {
    if (!opt.json_file.empty()) {
        std::ifstream in(opt.json_file);
        if (!in) {
            log.error("JSON 파일을 열 수 없습니다: " + opt.json_file);
            return 1;
        }
        std::string line;
        while (!g_stop && std::getline(in, line)) {
            rs41rx::handle_decoder_line(line, h);
        }
        rs41rx::flush_nogps(h, true);
        log.info("수신 종료. 디코딩된 프레임: " + std::to_string(h.decoded));
        return h.decoded > 0 ? 0 : 1;
    }
    return 2;
}


// ---------------- 웹 뷰어 요청 처리 (스펙트럼 스캔 / 주파수 변경) ----------------
// 웹 뷰어는 Airspy 를 직접 열 수 없으므로(한 번에 한 프로세스) 이 데몬이 수신 파이프라인을 멈춘 뒤
// rs41_scan 을 실행하고, 끝나면 새 세션으로 수신을 재개한다. 새 세션이므로 잠금/스캔 타이머는 처음부터 다시 센다.
static rs41ctl::Paths g_ctl;
static std::string g_model = "rs41";  // rx.json 에 보여 줄 현재 모델
static const int kPausedForControl = 3;

static bool control_pending() {
    return g_ctl.enabled() && (rs41ctl::exists(g_ctl.scan_req()) || rs41ctl::exists(g_ctl.tune_req()));
}

static void write_rx_state(double freq_mhz, const char* state) {
    if (!g_ctl.enabled()) return;
    std::ostringstream o;
    o << "{\"freq_mhz\":" << rs41ctl::fmt_freq(freq_mhz) << ",\"model\":\"" << g_model << "\",\"state\":\"" << state << "\",\"epoch\":"
      << static_cast<long long>(std::time(nullptr)) << "}";
    rs41ctl::write_atomic(g_ctl.rx_json(), o.str());
}

static std::string json_q(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"') o += "\\\"";
        else if (c == '\\') o += "\\\\";
        else if (c < 0x20) o += ' ';
        else o += static_cast<char>(c);
    }
    return o + "\"";
}

static void write_status(const char* state, const std::string& id, const std::string& msg) {
    rs41ctl::write_atomic(g_ctl.scan_status(),
                          std::string("{\"state\":\"") + state + "\",\"id\":" + json_q(id) +
                              ",\"msg\":" + json_q(msg) + ",\"epoch\":" +
                              std::to_string(static_cast<long long>(std::time(nullptr))) + "}");
}

static void handle_tune(Options& opt, Logger& log, size_t& idx) {
    const auto kv = rs41ctl::parse_kv(rs41ctl::read_file(g_ctl.tune_req()));
    rs41ctl::remove_file(g_ctl.tune_req());
    const std::string id = kv.count("id") ? kv.at("id") : "";
    double f = 0;
    std::string err;
    if (!kv.count("freq_mhz") || !rs41rx::parse_freq_mhz(kv.at("freq_mhz"), f, err)) {
        if (err.empty()) err = "freq_mhz 가 없습니다.";
        rs41ctl::write_atomic(g_ctl.tune_res(), "{\"ok\":false,\"id\":" + json_q(id) + ",\"msg\":" + json_q(err) + "}");
        log.warn("웹 주파수 변경 거부: " + err);
        return;
    }
    f = std::round(f * 1000.0) / 1000.0;  // 1 kHz 단위
    // T-16: 스캐너에서 고른 피크의 모델 (없으면 지금 모델 유지). 디코더가 없으면 거부.
    std::string model = opt.model;
    if (kv.count("model") && !kv.at("model").empty()) {
        const sonde::Model* md = sonde::find(kv.at("model"));
        if (!md) {
            rs41ctl::write_atomic(g_ctl.tune_res(), "{\"ok\":false,\"id\":" + json_q(id) +
                                                        ",\"msg\":" + json_q("알 수 없는 모델: " + kv.at("model")) + "}");
            return;
        }
        model = md->key;
        const std::string dec = rs41rx::decoder_for_model(opt, model);
        if (!rs41rx::file_on_path(dec) && !rs41rx::exists_file(dec)) {
            rs41ctl::write_atomic(g_ctl.tune_res(), "{\"ok\":false,\"id\":" + json_q(id) + ",\"msg\":" +
                                                        json_q(std::string(md->label) + " 디코더를 찾을 수 없습니다: " + dec) + "}");
            log.warn("웹 주파수 변경 거부: 디코더 없음 " + dec);
            return;
        }
    }
    const std::string old_model = opt.model;
    opt.model = model;
    const double old = opt.freq_mhz;
    opt.freq_mhz = f;
    opt.scan.assign(1, f);
    idx = 0;
    std::string perr;
    bool persisted = rs41ctl::persist_freq(opt.config_path, f, perr);
    if (persisted && !rs41ctl::persist_model(opt.config_path, model, perr)) persisted = false;
    std::string msg = persisted ? "설정 파일 freq= 를 저장하고 수신기를 다시 시작했습니다."
                                : "수신기를 다시 시작했지만 설정 파일에는 저장하지 못했습니다: " + perr;
    log.info("웹 주파수 변경: " + rs41::fmt_num(old, 3) + " → " + rs41ctl::fmt_freq(f) + " MHz, 모델 " + old_model +
             " → " + model + "  " + msg);
    rs41ctl::write_atomic(g_ctl.tune_res(), "{\"ok\":true,\"id\":" + json_q(id) + ",\"freq_mhz\":" +
                                                rs41ctl::fmt_freq(f) + ",\"model\":" + json_q(model) + ",\"persisted\":" +
                                                (persisted ? "true" : "false") + ",\"msg\":" + json_q(msg) + "}");
}

static void handle_scan(Options& opt, Logger& log) {
    const auto kv = rs41ctl::parse_kv(rs41ctl::read_file(g_ctl.scan_req()));
    rs41ctl::remove_file(g_ctl.scan_req());
    const std::string id = kv.count("id") ? kv.at("id") : "";
    if (opt.sdr != "airspy") {
        write_status("error", id, "스펙트럼 스캐너는 sdr=airspy 일 때만 지원합니다.");
        return;
    }
    int gain = opt.spectrum_gain;
    if (kv.count("gain")) {
        try { gain = std::stoi(kv.at("gain")); } catch (...) { gain = -1; }
    }
    if (gain < 0 || gain > 21) {
        write_status("error", id, "gain 은 0..21 이어야 합니다.");
        return;
    }
    const bool have_tool = rs41rx::file_on_path(opt.spectrum_tool) || rs41rx::exists_file(opt.spectrum_tool);
    if (!have_tool) {
        write_status("error", id, "rs41_scan 을 찾을 수 없습니다 (" + opt.spectrum_tool + "). 다시 빌드/설치하세요.");
        log.error("rs41_scan 을 찾을 수 없습니다: " + opt.spectrum_tool);
        return;
    }
    using rs41rx::quote_arg;
    std::string cmd = quote_arg(opt.spectrum_tool) + " --airspy-rx " + quote_arg(opt.airspy_rx) +
                      " --rate " + std::to_string(opt.spectrum_rate) +
                      " --range 400:406 --seconds " + rs41::fmt_num(opt.spectrum_capture_s, 2) +
                      " --threshold " + rs41::fmt_num(opt.spectrum_threshold_db, 1) +
                      " --gain-mode " + opt.airspy_gain_mode + " --gain " + std::to_string(gain) +
                      " --lna " + std::to_string(opt.airspy_lna) + " --mixer " + std::to_string(opt.airspy_mixer) +
                      " --vga " + std::to_string(opt.airspy_vga) +
                      " --rx-freq " + rs41ctl::fmt_freq(opt.freq_mhz);
    if (!opt.airspy_serial.empty()) cmd += " --serial " + quote_arg(opt.airspy_serial);
    if (opt.airspy_bias_tee) cmd += " --bias-tee";
    // T-16: 1회 스캔(identify=1)이면 피크별 모델 판별 (캡처만 조금 길어지고, 디코딩은 수신 재개 후 백그라운드)
    const bool identify = kv.count("identify") && kv.at("identify") == "1" && opt.spectrum_identify_s > 0;
    if (identify) {
        cmd += " --identify-out " + quote_arg(g_ctl.scan_ident()) + " --identify-seconds " +
               rs41::fmt_num(opt.spectrum_identify_s, 1);
        for (const auto& m : sonde::models())
            cmd += " --id-decoder " + quote_arg(std::string(m.key) + "=" + rs41rx::decoder_for_model(opt, m.key));
    }
    log.info("스펙트럼 스캔: 수신을 잠시 멈추고 " + std::to_string(opt.spectrum_rate / 1000) + " kS/s, gain " +
             std::to_string(gain) + " 로 400–406 MHz 를 캡처합니다.");
    write_status("running", id, "수신 일시 중지, 스캔 중");
    write_rx_state(opt.freq_mhz, "scan");

    ProcPipe proc;
    std::string json_line, last_err;
    if (!proc.start(cmd)) {
        write_status("error", id, "rs41_scan 을 시작하지 못했습니다.");
    } else {
        using clock = std::chrono::steady_clock;
        const auto t0 = clock::now();
        while (!g_stop) {
            std::string line;
            bool to = false;
            if (proc.read_line_timeout(line, 200, to)) {
                const std::string t = rs41::trim(line);
                if (!t.empty() && t[0] == '{') json_line = t;
                continue;
            }
            if (!to) break;  // EOF
            if (std::chrono::duration<double>(clock::now() - t0).count() > 90.0) {
                last_err = "스캔 시간 초과 (90초)";
                break;
            }
        }
        proc.stop();
        if (json_line.empty()) {
            write_status("error", id, last_err.empty() ? "rs41_scan 이 결과를 내지 않았습니다." : last_err);
            log.warn("스펙트럼 스캔 실패: " + (last_err.empty() ? std::string("결과 없음") : last_err));
        } else if (json_line.compare(0, 11, "{\"ok\":true,") == 0) {
            rs41ctl::write_atomic(g_ctl.scan_json(), json_line);
            write_status("done", id, "");
            log.info("스펙트럼 스캔 완료.");
        } else {
            // {"ok":false,"error":"..."}
            std::string em = json_line;
            const auto p = em.find("\"error\":");
            if (p != std::string::npos) em = em.substr(p + 8);
            write_status("error", id, em);
            log.warn("스펙트럼 스캔 실패: " + em);
        }
    }
    write_rx_state(opt.freq_mhz, "rx");
#ifndef _WIN32
    usleep(500000);  // Airspy 가 완전히 닫힌 뒤 수신 파이프라인이 다시 열도록
#endif
}

// 대기 중인 요청을 처리. 처리했으면 true. (파이프라인이 멈춰 있을 때만 호출)
static bool service_control(Options& opt, Logger& log, size_t& idx) {
    if (!g_ctl.enabled()) return false;
    bool did = false;
    if (rs41ctl::exists(g_ctl.tune_req())) { handle_tune(opt, log, idx); did = true; }
    if (rs41ctl::exists(g_ctl.scan_req())) { handle_scan(opt, log); did = true; }
    return did;
}

static int run_pipeline_session(Options& opt, FrameHandlers& h, Logger& log, GpioLed& led,
                                bool scanning, int dwell_s, int lock_timeout_s) {
    const bool have_sox = rs41rx::file_on_path(opt.sox) || rs41rx::exists_file(opt.sox);
    std::string note;
    h.tracker.default_freq_mhz = opt.freq_mhz;
    h.model = opt.model;
    g_model = opt.model;
    h.nogps = opt.nogps_frames && opt.model == "rs41";  // GPS 없는 프레임 복원은 rs41mod 텍스트 전용
    const std::string cmd = rs41rx::build_pipeline(opt, have_sox && opt.force_sox, note);
    log.info(note);
    log.info("주파수 " + rs41::fmt_num(opt.freq_mhz, 6) + " MHz  명령: " + cmd);
    if (opt.dry_run) return 0;

    ProcPipe proc;
    write_rx_state(opt.freq_mhz, "rx");
    if (!proc.start(cmd)) {
        log.error("수신 파이프라인을 시작하지 못했습니다.");
        led.set_state(GpioLed::Error);
        return 1;
    }
    led.set_state(scanning ? GpioLed::Scan : GpioLed::Scan);

    using clock = std::chrono::steady_clock;
    const auto t0 = clock::now();
    auto last_frame = clock::time_point{};
    bool locked = false;
    bool got_eof = false;

    auto last_ctl_check = clock::now();
    while (!g_stop) {
        led.tick();
        if (g_ctl.enabled() && clock::now() - last_ctl_check > std::chrono::milliseconds(150)) {
            last_ctl_check = clock::now();
            if (control_pending()) {
                log.info("웹 요청(스캔/주파수 변경)을 위해 수신을 잠시 멈춥니다.");
                proc.stop();
                return kPausedForControl;
            }
        }
        std::string line;
        bool timed_out = false;
        const bool ok = proc.read_line_timeout(line, 200, timed_out);
        // GPS 없이 복호되는 프레임도 "잠김" 으로 센다 (스캔 중 주파수를 옮기거나 잠금 시간 초과로 끊지 않도록).
        const bool nogps_due = rs41rx::flush_nogps(h, false);
        if (nogps_due) {
            locked = true;
            last_frame = clock::now();
            led.set_state(GpioLed::Locked);
        }
        if (ok) {
            if (rs41rx::handle_decoder_line(line, h)) {
                locked = true;
                last_frame = clock::now();
                led.set_state(GpioLed::Locked);
            }
            continue;
        }
        if (!timed_out) {
            // EOF 또는 오류
            got_eof = true;
            break;
        }
        const auto now = clock::now();
        if (!locked && scanning) {
            const auto elapsed =
                std::chrono::duration_cast<std::chrono::seconds>(now - t0).count();
            if (elapsed >= dwell_s) {
                log.info("스캔 대기 시간 만료, 다음 주파수로 이동합니다.");
                break;
            }
        }
        if (locked && scanning) {
            const auto silent =
                std::chrono::duration_cast<std::chrono::seconds>(now - last_frame).count();
            if (silent >= lock_timeout_s) {
                log.info("잠금 시간 초과, 스캔을 재개합니다.");
                break;
            }
        }
    }
    rs41rx::flush_nogps(h, true);
    proc.stop();
    if (got_eof && !g_stop && !scanning) {
        log.warn("파이프라인이 종료되었습니다.");
        return 2;  // 호출자가 재시작
    }
    return 0;
}

int main(int argc, char** argv) {
    rs41rx::setup_utf8_console();
    rs41rx::install_stop_handler();

    Options opt;
    opt.iq = true;  // Pi 기본: IQ, sox 없음
    opt.no_sox = true;
    opt.csv_rotate_daily = true;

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
        } else if (a == "--config") {
            opt.config_path = need("--config");
        } else if (a == "--freq") {
            std::string err;
            if (!rs41rx::parse_freq_mhz(need("--freq"), opt.freq_mhz, err)) {
                std::cerr << err << "\n";
                return 2;
            }
        } else if (a == "--scan") {
            std::string err;
            if (!rs41rx::parse_scan_list(need("--scan"), opt.scan, err)) {
                std::cerr << err << "\n";
                return 2;
            }
        } else if (a == "--scan-dwell") {
            opt.scan_dwell_s = std::stoi(need("--scan-dwell"));
        } else if (a == "--lock-timeout") {
            opt.lock_timeout_s = std::stoi(need("--lock-timeout"));
        } else if (a == "--ppm") {
            opt.ppm = std::stoi(need("--ppm"));
        } else if (a == "--gain") {
            opt.gain = std::stod(need("--gain"));
        } else if (a == "--device") {
            opt.device = need("--device");
        } else if (a == "--decoder") {
            opt.decoder = need("--decoder");
        } else if (a == "--model") {
            const sonde::Model* md = sonde::find(need("--model"));
            if (!md) { std::cerr << "--model 은 rs41|m10|m20|imet54|imet4\n"; std::exit(2); }
            opt.model = md->key;
        } else if (a == "--rtl-fm") {
            opt.rtl_fm = need("--rtl-fm");
        } else if (a == "--sox") {
            opt.sox = need("--sox");
        } else if (a == "--iq" || a == "--no-sox") {
            opt.iq = true;
            opt.no_sox = true;
            opt.force_sox = false;
        } else if (a == "--use-sox") {
            opt.force_sox = true;
            opt.iq = false;
            opt.no_sox = false;
        } else if (a == "--output-dir") {
            opt.output_dir = need("--output-dir");
        } else if (a == "--csv") {
            opt.csv = need("--csv");
        } else if (a == "--csv-rotate") {
            const std::string v = rs41::to_lower(need("--csv-rotate"));
            opt.csv_rotate_daily = (v == "daily" || v == "day" || v == "on" || v == "true");
        } else if (a == "--udp-host") {
            opt.udp_host = need("--udp-host");
        } else if (a == "--udp-port") {
            opt.udp_port = std::stoi(need("--udp-port"));
        } else if (a == "--udp-format") {
            opt.udp_format = rs41::to_lower(need("--udp-format"));
        } else if (a == "--gpio-led") {
            opt.gpio_led = std::stoi(need("--gpio-led"));
        } else if (a == "--log-file") {
            opt.log_file = need("--log-file");
        } else if (a == "--json-file") {
            opt.json_file = need("--json-file");
        } else if (a == "--file") {
            opt.wav_in = need("--file");
        } else if (a == "--jsnsubfrm") {
            opt.jsnsubfrm = true;
        } else if (a == "--invert") {
            opt.invert = true;
        } else if (a == "--daemon") {
            opt.daemon = true;
        } else if (a == "--dry-run") {
            opt.dry_run = true;
        } else if (rs41rx::apply_cli_sdr_option(a, [&]() { return need(a.c_str()); }, opt)) {
            // --sdr, --airspy-* 처리됨
        } else {
            std::cerr << "알 수 없는 옵션: " << a << "\n";
            print_usage(argv[0]);
            return 2;
        }
    }

    // 설정 파일을 먼저 읽고, 위에서 파싱한 CLI 로 덮어쓴다.
    // (간단하게: 설정 먼저 로드하려면 경로만 미리 알고 있어야 한다. 이미 경로를 읽었음.
    //  문제: CLI 값이 설정에 덮인다. 두 단계로 처리한다.)
    if (!opt.config_path.empty()) {
        Options from_file;
        from_file.iq = true;
        from_file.no_sox = true;
        from_file.csv_rotate_daily = true;
        std::string err;
        if (!rs41rx::load_config_file(opt.config_path, from_file, err)) {
            std::cerr << err << "\n";
            return 2;
        }
        // CLI 로 명시된 항목만 유지하려고 argv 를 다시 적용한다.
        Options merged = from_file;
        merged.config_path = opt.config_path;
        // argv 재적용 (config 제외)
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            auto need = [&]() { return std::string(argv[++i]); };
            std::string dummy;
            if (a == "--config") {
                ++i;
            } else if (a == "--freq") {
                rs41rx::parse_freq_mhz(need(), merged.freq_mhz, dummy);
            } else if (a == "--scan") {
                rs41rx::parse_scan_list(need(), merged.scan, dummy);
            } else if (a == "--scan-dwell") {
                merged.scan_dwell_s = std::stoi(need());
            } else if (a == "--lock-timeout") {
                merged.lock_timeout_s = std::stoi(need());
            } else if (a == "--ppm") {
                merged.ppm = std::stoi(need());
            } else if (a == "--gain") {
                merged.gain = std::stod(need());
            } else if (a == "--device") {
                merged.device = need();
            } else if (a == "--decoder") {
                merged.decoder = need();
            } else if (a == "--model") {
                const sonde::Model* md = sonde::find(need());
                if (md) merged.model = md->key;
            } else if (a == "--rtl-fm") {
                merged.rtl_fm = need();
            } else if (a == "--sox") {
                merged.sox = need();
            } else if (a == "--iq" || a == "--no-sox") {
                merged.iq = true;
                merged.no_sox = true;
                merged.force_sox = false;
            } else if (a == "--use-sox") {
                merged.force_sox = true;
                merged.iq = false;
                merged.no_sox = false;
            } else if (a == "--output-dir") {
                merged.output_dir = need();
            } else if (a == "--csv") {
                merged.csv = need();
            } else if (a == "--csv-rotate") {
                const std::string v = rs41::to_lower(need());
                merged.csv_rotate_daily = (v == "daily" || v == "day" || v == "on" || v == "true");
            } else if (a == "--udp-host") {
                merged.udp_host = need();
            } else if (a == "--udp-port") {
                merged.udp_port = std::stoi(need());
            } else if (a == "--udp-format") {
                merged.udp_format = rs41::to_lower(need());
            } else if (a == "--gpio-led") {
                merged.gpio_led = std::stoi(need());
            } else if (a == "--log-file") {
                merged.log_file = need();
            } else if (a == "--json-file") {
                merged.json_file = need();
            } else if (a == "--file") {
                merged.wav_in = need();
            } else if (a == "--jsnsubfrm") {
                merged.jsnsubfrm = true;
            } else if (a == "--invert") {
                merged.invert = true;
            } else if (a == "--daemon") {
                merged.daemon = true;
            } else if (a == "--dry-run") {
                merged.dry_run = true;
            } else {
                rs41rx::apply_cli_sdr_option(a, need, merged);
            }
        }
        opt = merged;
    }

    Logger log;
    if (!opt.log_file.empty() && !log.open(opt.log_file)) {
        std::cerr << "로그 파일을 열 수 없습니다: " << opt.log_file << "\n";
        return 1;
    }
    if (!opt.config_path.empty()) log.info("설정 파일: " + opt.config_path);

#ifndef _WIN32
    if (opt.daemon && !rs41rx::maybe_daemonize(opt, log)) return 1;
#endif

    const bool offline = !opt.json_file.empty() || !opt.wav_in.empty();
    if (!offline && opt.scan.empty() && !std::isfinite(opt.freq_mhz)) {
        std::cerr << "--freq 또는 --scan (또는 설정 파일)이 필요합니다.\n";
        print_usage(argv[0]);
        return 2;
    }
    if (opt.scan.empty() && std::isfinite(opt.freq_mhz)) {
        opt.scan.push_back(opt.freq_mhz);
    }
    for (double f : opt.scan) {
        if (f < 400.0 || f > 406.0) {
            std::cerr << "스캔 주파수가 400–406 MHz 를 벗어납니다.\n";
            return 2;
        }
    }

    if (!offline) {
        g_ctl.dir = rs41ctl::default_control_dir(opt.control_dir, opt.output_dir);
        if (g_ctl.enabled()) {
            if (!rs41rx::mkdir_p(g_ctl.dir)) {
                log.warn("제어 디렉터리를 만들 수 없어 웹 스캐너/주파수 변경을 끕니다: " + g_ctl.dir);
                g_ctl.dir.clear();
            } else {
                // 이전 실행에서 남은 요청은 버린다 (오래된 스캔/주파수 변경이 재시작 때 실행되지 않도록)
                rs41ctl::remove_file(g_ctl.scan_req());
                rs41ctl::remove_file(g_ctl.tune_req());
                log.info("웹 제어 디렉터리: " + g_ctl.dir);
            }
        }
    }

    RotatingCsv csv;
    if (!opt.output_dir.empty() || !opt.csv.empty()) {
        if (!csv.configure(opt.csv, opt.output_dir, opt.csv_rotate_daily && !opt.output_dir.empty())) {
            log.error("CSV 출력 경로를 준비할 수 없습니다.");
            return 1;
        }
        log.info(std::string("CSV 출력: ") +
                 (opt.output_dir.empty() ? opt.csv : opt.output_dir) +
                 (opt.csv_rotate_daily && !opt.output_dir.empty() ? " (일별 순환)" : ""));
    }

    UdpSender udp;
    if (!opt.udp_host.empty()) {
        std::string err;
        if (!udp.configure(opt.udp_host, opt.udp_port, opt.udp_format, err)) {
            log.error(err);
            return 1;
        }
        log.info("UDP " + opt.udp_format + " → " + opt.udp_host + ":" +
                 std::to_string(opt.udp_port));
    }

    GpioLed led;
    led.configure(opt.gpio_led, log);

    FrameHandlers h;
    h.csv = (!opt.output_dir.empty() || !opt.csv.empty()) ? &csv : nullptr;
    h.udp = udp.ready() ? &udp : nullptr;
    h.log = &log;
    h.echo_live = true;
    h.nogps = opt.nogps_frames && opt.model == "rs41";
    h.model = opt.model;
    h.tracker.default_freq_mhz = opt.freq_mhz;

    if (!opt.json_file.empty()) {
        return process_offline(opt, h, log);
    }

    const bool decoder_ok =
        rs41rx::file_on_path(opt.decoder) || rs41rx::exists_file(opt.decoder);
#ifdef _WIN32
    const bool decoder_ok_win = rs41rx::file_on_path(opt.decoder + ".exe");
#else
    const bool decoder_ok_win = false;
#endif
    const bool have_decoder = decoder_ok || decoder_ok_win;
    const bool have_rtl = rs41rx::file_on_path(opt.rtl_fm) || rs41rx::exists_file(opt.rtl_fm);
    {
        std::string verr;
        if (!rs41rx::validate_sdr_options(opt, verr)) {
            log.error(verr);
            return 2;
        }
    }
    const bool use_airspy = opt.sdr == "airspy";
    const bool have_airspy_tools =
        (rs41rx::file_on_path(opt.airspy_rx) || rs41rx::exists_file(opt.airspy_rx)) &&
        (rs41rx::file_on_path(opt.iqdec) || rs41rx::exists_file(opt.iqdec));

    if (!opt.wav_in.empty()) {
        if (!rs41rx::exists_file(opt.wav_in)) {
            log.error("WAV 파일을 찾을 수 없습니다: " + opt.wav_in);
            return 1;
        }
        if (!have_decoder) {
            log.error("디코더를 찾을 수 없습니다: " + opt.decoder);
            std::cerr << install_hints();
            return 1;
        }
        opt.freq_mhz = std::isfinite(opt.freq_mhz) ? opt.freq_mhz : 403.0;
        return run_pipeline_session(opt, h, log, led, false, 0, 0);
    }

    if (use_airspy && !have_airspy_tools && !opt.dry_run) {
        log.error("airspy_rx (" + opt.airspy_rx + ") 또는 rs41_iqdec (" + opt.iqdec +
                  ") 를 찾을 수 없습니다. `sudo apt install airspy` 후 install.sh --sdr airspy 를 확인하세요.");
        std::cerr << install_hints();
        return 1;
    }
    if (!use_airspy && !have_rtl && !opt.dry_run) {
        log.error("rtl_fm 을 찾을 수 없습니다 (" + opt.rtl_fm + ").");
        std::cerr << install_hints();
        return 1;
    }
    if (!have_decoder && !opt.dry_run) {
        log.error("rs41mod 를 찾을 수 없습니다 (" + opt.decoder + ").");
        std::cerr << install_hints();
        return 1;
    }

    const bool scanning = opt.scan.size() > 1;
    if (opt.dry_run) {
        for (double f : opt.scan) {
            opt.freq_mhz = f;
            run_pipeline_session(opt, h, log, led, scanning, opt.scan_dwell_s, opt.lock_timeout_s);
        }
        return 0;
    }

    log.info(scanning ? "주파수 스캔을 시작합니다." : "단일 주파수 수신을 시작합니다.");
    size_t idx = 0;
    while (!g_stop) {
        // 웹 요청 처리: 파이프라인이 멈춰 있는 지금이 Airspy 를 쓸 수 있는 유일한 때다.
        service_control(opt, log, idx);
        if (g_stop) break;
        opt.freq_mhz = opt.scan[idx % opt.scan.size()];
        const bool scanning_now = opt.scan.size() > 1;
        const int rc =
            run_pipeline_session(opt, h, log, led, scanning_now, opt.scan_dwell_s, opt.lock_timeout_s);
        if (g_stop) break;
        if (rc == kPausedForControl) continue;  // 같은 주파수를 새 세션으로 재개 (idx 유지)
        if (scanning_now) {
            idx = (idx + 1) % opt.scan.size();
        } else {
            // 파이프라인 사망 시 잠시 후 재시작 (systemd 도 Restart=always)
            if (rc != 0) {
                led.set_state(GpioLed::Error);
                log.warn("5초 후 수신을 다시 시작합니다.");
#ifndef _WIN32
                for (int i = 0; i < 50 && !g_stop && !control_pending(); ++i) usleep(100000);
#endif
            }
        }
    }
    led.set_state(GpioLed::Off);
    log.info("종료. 디코딩된 프레임: " + std::to_string(h.decoded) +
             (csv.last_path().empty() ? "" : "  CSV=" + csv.last_path()));
    return 0;
}
