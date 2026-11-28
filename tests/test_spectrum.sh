#!/usr/bin/env bash
# 스펙트럼 스캐너 시험 (하드웨어 불필요).
#  1) rs41_scan + 가짜 airspy_rx(합성 신호: CW, 4800 baud GFSK, DC 스퍼) → 피크/주파수/DC 제외/인자 확인, 오류 전달
#  2) 통합: rs41_receiver_pi(가짜 airspy_rx/rs41mod) + rs41_web
#     - 웹에서 스캔 요청 → 수신 파이프라인 정지 → 10 MSPS 캡처 2회 → 같은 주파수로 수신 재개, 결과 JSON
#     - 웹에서 주파수 변경 → 설정 파일 freq= 저장 + 수신 재시작, 400–406 MHz 밖은 거부
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${BUILD:-${ROOT}/build}"
TMP="${ROOT}/tests/_tmp/spectrum"
rm -rf "${TMP}"; mkdir -p "${TMP}"
fail=0
check() { if [[ "$2" == "1" ]]; then echo "  [OK] $1"; else echo "  [FAIL] $1"; fail=$((fail + 1)); fi; }
for f in rs41_scan gen_wideband_iq rs41_receiver_pi rs41_web rs41_iqdec test_spectrum; do
  [[ -x "${BUILD}/$f" ]] || { echo "빌드 필요: ${BUILD}/$f"; exit 1; }
done
FAKE="${ROOT}/tests/fake_airspy_scan.sh"
export FAKE_GEN="${BUILD}/gen_wideband_iq"
export FAKE_SIGNALS="--noise 30 --dc 600 --tone 400.7:800 --gfsk 405.3:3000 --tone 403.0:1500 --gfsk 404.05:500"

echo "== 단위 시험 =="
"${BUILD}/test_spectrum" > "${TMP}/unit.txt" 2>&1 && a=1 || a=0
check "test_spectrum (FFT 보정/합치기/피크/설정 치환)" "$a"
[[ "$a" == 1 ]] || cat "${TMP}/unit.txt"

echo "== rs41_scan + 가짜 airspy_rx (합성 신호) =="
export FAKE_ARGS_FILE="${TMP}/scan_args.txt"
"${BUILD}/rs41_scan" --airspy-rx "${FAKE}" --seconds 0.3 --gain 5 --serial 0x735863DC32680CE3 --rx-freq 403.5 \
  > "${TMP}/scan.json" 2> "${TMP}/scan.err" && a=1 || a=0
check "rs41_scan 종료 코드 0" "$a"
py() { python3 - "$@"; }
py "${TMP}/scan.json" << 'PY' > "${TMP}/scan_check.txt" 2>&1 && a=1 || a=0
import json, sys
d = json.load(open(sys.argv[1]))
assert d["ok"], d
peaks = d["peaks"]
want = [400.7, 403.0, 404.05, 405.3]
print("peaks:", [(p["freq_mhz"], p["above_db"], p["bw_khz"]) for p in peaks])
assert len(peaks) == 4, "peak count %d" % len(peaks)
for p, w in zip(peaks, want):
    assert abs(p["freq_mhz"] - w) < 0.004, (p, w)
# DC 스퍼(중심 401.5 / 404.5) 에는 피크가 없어야 한다
assert d["centers_mhz"] == [401.5, 404.5], d["centers_mhz"]
for p in peaks:
    for c in d["centers_mhz"]:
        assert abs(p["freq_mhz"] - c) > 0.05, ("DC spur reported", p)
# 스펙트럼: 400–406 MHz 전체 (격자 2.44 kHz), 덮이지 않은 구간(-200) 없음
n = len(d["db"]); step = d["step_khz"]
assert abs(d["f_start_mhz"] - 400.0) < 1e-6 and abs((n - 1) * step / 1000 - 6.0) < 0.005, (n, step)
assert min(d["db"]) > -190, "uncovered bins"
# GFSK 405.3 (진폭 3000/32768 → -20.8 dBFS), 약한 404.05 (500 → -36.3 dBFS)
by = {round(p["freq_mhz"], 2): p for p in peaks}
assert abs(by[403.0]["dbfs"] - 20*__import__("math").log10(1500/32768)) < 2.0, by[403.0]
assert by[405.3]["above_db"] > by[404.05]["above_db"] + 10
assert 4 < by[405.3]["bw_khz"] < 40, by[405.3]
assert "rx_freq_mhz" in d and d["gain"] == "sensitivity 5"
assert d["clip_pct"] == 0
print("floor_dbfs", d["floor_dbfs"], "OK")
PY
check "피크 4개(CW 2 + GFSK 2), 주파수 ±4 kHz, DC 스퍼 제외, 400–406 MHz 전 구간, 레벨" "$a"
[[ "$a" == 1 ]] || cat "${TMP}/scan_check.txt"
cat "${TMP}/scan_check.txt" | head -2
grep -c '^START' "${FAKE_ARGS_FILE}" | grep -qx 2 && a=1 || a=0
check "airspy_rx 2회 캡처" "$a"
grep '^START' "${FAKE_ARGS_FILE}" | head -1 | grep -q -- '-f 401.500000 -a 10000000 -t 2 -n [0-9]* -s 0x735863DC32680CE3 -h 5' && a=1 || a=0
check "airspy_rx 인자: -f 401.5 -a 10000000 -t 2 -n N -s <serial> -h 5" "$a"
grep '^START' "${FAKE_ARGS_FILE}" | tail -1 | grep -q -- '-f 404.500000' && a=1 || a=0
check "두 번째 캡처 중심 404.5 MHz" "$a"
# 오류 전달
: > "${FAKE_ARGS_FILE}"
FAKE_FAIL=1 "${BUILD}/rs41_scan" --airspy-rx "${FAKE}" --seconds 0.3 > "${TMP}/scan_fail.json" 2>/dev/null && a=0 || a=1
grep -q '"ok":false' "${TMP}/scan_fail.json" && grep -q 'AIRSPY_ERROR_NOT_FOUND' "${TMP}/scan_fail.json" && b=1 || b=0
check "장치 오류: 종료 코드 1 + JSON 에 airspy_rx 메시지" "$((a & b))"
"${BUILD}/rs41_scan" --airspy-rx "${FAKE}" --gain 40 > "${TMP}/scan_badgain.json" 2>/dev/null && a=0 || a=1
check "잘못된 gain 거부" "$a"
# ADC 포화 경고
FAKE_SIGNALS="--noise 30 --tone 402.0:40000" "${BUILD}/rs41_scan" --airspy-rx "${FAKE}" --seconds 0.3 > "${TMP}/scan_clip.json" 2>/dev/null
grep -q '클리핑' "${TMP}/scan_clip.json" && a=1 || a=0
check "ADC 포화 경고" "$a"

echo "== 통합: 수신 데몬 + 웹 (가짜 airspy_rx/rs41mod) =="
RX_OUT="${TMP}/rx"; mkdir -p "${RX_OUT}"
# 같은 머신의 다른 시험과 겹치지 않도록 빈 포트를 고른다
WEB_PORT_T="$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1])')"
CONF="${TMP}/rx.conf"
cat > "${CONF}" << CONF
# 시험용 설정
freq=403.5
scan=
sdr=airspy
airspy_rx=${FAKE}
iqdec=${BUILD}/rs41_iqdec
decoder=${ROOT}/tests/fake_rs41mod.sh
airspy_serial=0x735863DC32680CE3
airspy_gain=12
iq=1
output_dir=${RX_OUT}
csv_rotate=daily
udp_host=
spectrum_tool=${BUILD}/rs41_scan
spectrum_capture_s=0.3
spectrum_gain=5
web_port=${WEB_PORT_T}
web_bind=127.0.0.1
udp_listen_port=0
CONF
# 'scan=' 빈 값은 허용되는지 (설정 예제는 주석이지만 빈 값도 무해해야 함)
export FAKE_ARGS_FILE="${TMP}/rx_args.txt"; : > "${FAKE_ARGS_FILE}"
"${BUILD}/rs41_receiver_pi" --config "${CONF}" --log-file "${TMP}/rx.log" > "${TMP}/rx_stdout.txt" 2>&1 &
RX_PID=$!
"${BUILD}/rs41_web" --config "${CONF}" --web-root "${ROOT}/web" --log-file "${TMP}/web.log" > "${TMP}/web_stdout.txt" 2>&1 &
WEB_PID=$!
cleanup() {
  kill "${RX_PID}" "${WEB_PID}" 2>/dev/null || true
  sleep 0.5
  kill -9 "${RX_PID}" "${WEB_PID}" 2>/dev/null || true
  pkill -f "${FAKE}" 2>/dev/null || true
}
trap cleanup EXIT
U="http://127.0.0.1:${WEB_PORT_T}"
H='X-Requested-With: rs41'
wait_for() { # 조건(명령) 최대 초
  local n=$(( $2 * 5 )); for ((i = 0; i < n; i++)); do eval "$1" && return 0; sleep 0.2; done; return 1
}
wait_for "curl -fsS ${U}/api/spectrum >/dev/null 2>&1 && grep -q '\"state\":\"rx\"' '${RX_OUT}/ctl/rx.json' 2>/dev/null" 15 && a=1 || a=0
check "수신 데몬 + 웹 시작, rx.json state=rx" "$a"
wait_for "grep -q 'START .* -f 403.500000 -a 2500000 -t 2 -s 0x735863DC32680CE3 -h 12' '${FAKE_ARGS_FILE}'" 10 && a=1 || a=0
check "수신 파이프라인: airspy_rx 2.5 MSPS 403.5 MHz gain 12" "$a"
curl -fsS "${U}/api/spectrum" > "${TMP}/api_spec0.json"
py "${TMP}/api_spec0.json" << 'PY' && a=1 || a=0
import json, sys
d = json.load(open(sys.argv[1]))
assert d["ok"] and d["enabled"] and not d["pending"] and d["result"] is None and d["rx"]["freq_mhz"] == 403.5, d
PY
check "GET /api/spectrum (스캔 전: result=null, rx.freq=403.5)" "$a"

code=$(curl -s -o /dev/null -w '%{http_code}' -X POST "${U}/api/spectrum/scan")
check "스캔 POST: X-Requested-With 헤더 없으면 403 (${code})" "$([[ ${code} == 403 ]] && echo 1 || echo 0)"
code=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "${H}" "${U}/api/spectrum/scan?gain=99")
check "스캔 POST: gain=99 거부 400 (${code})" "$([[ ${code} == 400 ]] && echo 1 || echo 0)"
code=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "${H}" "${U}/api/spectrum/scan?gain=abc")
check "스캔 POST: gain=abc 거부 400 (${code})" "$([[ ${code} == 400 ]] && echo 1 || echo 0)"
sleep 1
: > "${FAKE_ARGS_FILE}"
curl -fsS -X POST -H "${H}" "${U}/api/spectrum/scan?gain=5" > "${TMP}/scan_post.json"
grep -q '"ok":true' "${TMP}/scan_post.json" && a=1 || a=0
check "스캔 POST 수락" "$a"
wait_for "curl -fsS '${U}/api/spectrum' | grep -q '\"state\":\"done\"'" 40 && a=1 || a=0
check "스캔 완료 (status=done)" "$a"
curl -fsS "${U}/api/spectrum" > "${TMP}/api_spec1.json"
py "${TMP}/api_spec1.json" << 'PY' > "${TMP}/api_spec1_check.txt" 2>&1 && a=1 || a=0
import json, sys
d = json.load(open(sys.argv[1]))
r = d["result"]
assert r and r["ok"] and len(r["peaks"]) == 4, d
assert [round(p["freq_mhz"], 2) for p in r["peaks"]] == [400.7, 403.0, 404.05, 405.3], r["peaks"]
assert r["gain"] == "sensitivity 5" and abs(r["rx_freq_mhz"] - 403.5) < 1e-6
assert d["rx"]["state"] == "rx" and d["rx"]["freq_mhz"] == 403.5 and not d["pending"]
print("OK")
PY
check "GET /api/spectrum 결과: 피크 4개, gain 5, 수신 상태 rx 로 복귀" "$a"
[[ "$a" == 1 ]] || cat "${TMP}/api_spec1_check.txt"
# 호출 순서 (각 프로세스는 STOP 이 기록된 뒤에야 다음 airspy_rx 가 START 되어야 한다 = 장치를 동시에 열지 않음):
#   stop rx(403.5) → scan 401.5 → stop → scan 404.5 → stop → rx 403.5 (같은 주파수, 2.5 MSPS 수신 재개)
scan_resumed() { [[ "$(grep -c '^START' "${FAKE_ARGS_FILE}")" -ge 3 ]]; }
wait_for scan_resumed 10
mapfile -t seq < <(awk '{ if ($1=="START") { for(i=1;i<=NF;i++) if ($i=="-f") f=$(i+1); n="rx"; r=""; for(i=1;i<=NF;i++) { if ($i=="-n") n="scan"; if ($i=="-a") r=$(i+1) } print n "@" f "@" r } else if ($1=="STOP") print "stop@" substr($3,3) }' "${FAKE_ARGS_FILE}" | grep -v '^$')
printf '  순서: %s\n' "${seq[*]}"
want_seq="stop@403.500000 scan@401.500000@10000000 stop@401.500000 scan@404.500000@10000000 stop@404.500000 rx@403.500000@2500000"
[[ "${seq[*]}" == "${want_seq}" ]] && a=1 || a=0
check "순서: 수신 정지 → 10 MSPS 캡처 401.5·404.5 (각각 이전 프로세스 종료 후) → 같은 주파수 403.5 · 2.5 MSPS 로 수신 재개" "$a"
[[ "$(grep -c '^START' "${FAKE_ARGS_FILE}")" -eq 3 ]] && a=1 || a=0
check "airspy_rx 호출은 정확히 3회 (캡처 2 + 재개 1; 수신용이 캡처와 겹쳐 실행되지 않음)" "$a"
grep -q -- '-h 5' <(grep 'START.*-n ' "${FAKE_ARGS_FILE}") && a=1 || a=0
check "스캔 캡처는 gain 5 (수신 gain 12 와 별개)" "$a"
ls "${RX_OUT}/ctl/" | grep -q 'scan.req' && a=0 || a=1
check "scan.req 소비됨" "$a"

echo "  -- 주파수 변경 (Tune) --"
for bad in 399.9 406.5 abc ""; do
  code=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "${H}" "${U}/api/tune?freq=${bad}")
  check "tune freq='${bad}' 거부 (${code})" "$([[ ${code} == 400 ]] && echo 1 || echo 0)"
done
code=$(curl -s -o /dev/null -w '%{http_code}' -X POST "${U}/api/tune?freq=405.3")
check "tune: 헤더 없으면 403 (${code})" "$([[ ${code} == 403 ]] && echo 1 || echo 0)"
grep -q '^freq=403.5' "${CONF}" && a=1 || a=0
check "거부된 요청은 설정 파일을 바꾸지 않음" "$a"
: > "${FAKE_ARGS_FILE}"
curl -fsS -X POST -H "${H}" "${U}/api/tune?freq=405.3" > "${TMP}/tune.json"
grep -q '"ok":true' "${TMP}/tune.json" && grep -q '"persisted":true' "${TMP}/tune.json" && grep -q '"freq_mhz":405.300' "${TMP}/tune.json" && a=1 || a=0
check "tune 405.3: 응답 ok/persisted" "$a"
grep -q '^freq=405.300$' "${CONF}" && grep -q '^# #\?.*scan=\|^scan=' "${CONF}" && a=1 || a=0
grep -c '^freq=' "${CONF}" | grep -qx 1 && b=1 || b=0
grep -q '^freq=405.300$' "${CONF}" && grep -q '^sdr=airspy$' "${CONF}" && grep -q '^airspy_gain=12$' "${CONF}" && c=1 || c=0
check "설정 파일 freq=405.300 저장, 다른 키 유지" "$((b & c))"
wait_for "grep -q 'START .* -f 405.300000 -a 2500000' '${FAKE_ARGS_FILE}'" 10 && a=1 || a=0
check "수신 파이프라인이 405.3 MHz 로 재시작" "$a"
wait_for "grep -q '\"freq_mhz\":405.300,\"state\":\"rx\"' '${RX_OUT}/ctl/rx.json'" 5 && a=1 || a=0
check "rx.json freq 405.300" "$a"
# 설정 파일 round-trip: 수신기가 저장된 설정을 그대로 읽는다
"${BUILD}/rs41_receiver_pi" --config "${CONF}" --dry-run --log-file "${TMP}/dry.log" > "${TMP}/dry.txt" 2>&1
grep -q '405.3' "${TMP}/dry.txt" && ! grep -q '알 수 없는 설정 키' "${TMP}/dry.txt" && a=1 || a=0
check "저장된 설정을 수신기가 다시 읽음 (dry-run 405.3)" "$a"

echo "  -- 수신 데몬이 없을 때 --"
kill "${RX_PID}" 2>/dev/null; sleep 1; pkill -f "${FAKE}" 2>/dev/null || true
code=$(curl -s -m 20 -o "${TMP}/tune_dead.json" -w '%{http_code}' -X POST -H "${H}" "${U}/api/tune?freq=404.0")
check "tune: 수신 데몬 없으면 504 + 안내 (${code})" "$([[ ${code} == 504 ]] && grep -q '응답하지 않습니다' "${TMP}/tune_dead.json" && echo 1 || echo 0)"
ls "${RX_OUT}/ctl/" | grep -q 'tune.req' && a=0 || a=1
check "응답 없는 요청 파일은 정리됨" "$a"
grep -q '^freq=405.300$' "${CONF}" && a=1 || a=0
check "데몬이 없을 때 설정 파일은 그대로" "$a"

echo "  -- 종료 신호 --"
kill -TERM "${WEB_PID}" 2>/dev/null
wait_for "! kill -0 ${WEB_PID} 2>/dev/null" 5 && a=1 || a=0
check "rs41_web 이 SIGTERM 에 5초 안에 종료 (systemd restart 지연 방지)" "$a"

echo
if [[ "${fail}" -eq 0 ]]; then echo "스펙트럼 스캐너 시험 통과."; exit 0; else echo "실패한 검사: ${fail}"; exit 1; fi
