#!/usr/bin/env bash
# GPS 없이 복호되는 RS41 프레임 시험 (하드웨어 불필요).
#  - tests/data/nogps_rs41mod_vv.txt : 실제 RS41 (GPS 미수신, 실내) 를 rs41mod -vv --json --ptu2 로 받은 출력
#  - rs41_receiver_pi 가 그 텍스트에서 프레임을 복원해 CSV/UDP 로 내보내는지
#  - GPS 있는 프레임(JSON)은 텍스트와 중복되지 않는지, XDATA 줄이 붙는지, CRC 오류 프레임은 버리는지
#  - 디코더가 한 줄을 여러 조각으로 써도(rs41mod 는 stdout 을 버퍼링하지 않는다) 파이프라인이 끊기지 않는지
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${BUILD:-${ROOT}/build}"
TMP="${ROOT}/tests/_tmp/nogps"
rm -rf "${TMP}"; mkdir -p "${TMP}"
PI="${BUILD}/rs41_receiver_pi"
fail=0
check() { if [[ "$2" == "1" ]]; then echo "  [OK] $1"; else echo "  [FAIL] $1"; fail=$((fail + 1)); fi; }
[[ -x "${PI}" ]] || { echo "빌드 필요: ${PI}"; exit 1; }

csv_of() { ls "$1"/*.csv 2>/dev/null | head -1; }

echo "== 실제 GPS 없는 존데 출력 → CSV =="
mkdir -p "${TMP}/real"
"${PI}" --freq 405.3 --json-file "${ROOT}/tests/data/nogps_rs41mod_vv.txt" --output-dir "${TMP}/real" \
  --log-file "${TMP}/real.log" >/dev/null 2>&1
C="$(csv_of "${TMP}/real")"
rows=$(grep -c '^20' "${C}" 2>/dev/null || true)
check "프레임 61개 복원 (630..690)" "$([[ "${rows}" == "61" ]] && echo 1 || echo 0)"
awk -F, 'NR>1{ if ($4!=""||$5!=""||$6!="") bad++ } END{exit bad?1:0}' "${C}" && a=1 || a=0
check "lat/lon/alt 가 비어 있음" "$a"
awk -F, 'NR>1{ if ($2!="W2350483" || $17!="0") bad++ } END{exit bad?1:0}' "${C}" && a=1 || a=0
check "일련번호 W2350483, sats=0" "$a"
last="$(tail -n 1 "${C}")"
echo "${last}" | awk -F, '{ exit !($3==690 && $10==23.2 && $11==37.0 && $18=="3.0" && $13=="RS41-SG" && $14=="405.300") }' && a=1 || a=0
check "마지막 프레임 값: T=23.2 RH=37 배터리 3.0 V, RS41-SG, 405.300 MHz" "$a"
grep -q "GPS 없음" "${TMP}/real.log" && a=1 || a=0
check "로그에 [GPS 없음] 표시" "$a"
grep -q "0x[0-9a-f][0-9a-f]:" "${TMP}/real.log" && a=0 || a=1
check "서브프레임 덤프 줄을 저널/로그에 쏟아내지 않음" "$a"

echo "== 분석기/웹이 CSV 를 읽음 =="
if [[ -x "${BUILD}/rs41_analyzer" ]]; then
  "${BUILD}/rs41_analyzer" "${C}" -o "${TMP}/an.svg" --show > "${TMP}/an.txt" 2>&1 && a=1 || a=0
  grep -q "W2350483" "${TMP}/an.txt" && b=1 || b=0
  check "분석기가 GPS 없는 CSV 를 읽음" "$([[ $a == 1 && $b == 1 ]] && echo 1 || echo 0)"
fi
if [[ -x "${BUILD}/rs41_web" ]]; then
  "${BUILD}/rs41_web" --output-dir "${TMP}/real" --port 18082 --bind 127.0.0.1 --web-root "${ROOT}/web" \
    --udp-listen 0 --log-file "${TMP}/web.log" >/dev/null 2>&1 &
  WP=$!
  for i in 1 2 3 4 5 6 7 8 9 10; do curl -fsS http://127.0.0.1:18082/api/status -o "${TMP}/status.json" 2>/dev/null && break; sleep 0.3; done
  grep -q '"gps_valid":false' "${TMP}/status.json" && grep -q '"sats":0' "${TMP}/status.json" && \
    grep -q '"temp":23.2' "${TMP}/status.json" && grep -q '"batt":3.00' "${TMP}/status.json" && grep -q '"has_data":true' "${TMP}/status.json" && a=1 || a=0
  check "/api/status: gps_valid=false, sats=0, temp, batt" "$a"
  curl -fsS "http://127.0.0.1:18082/api/flight" -o "${TMP}/flight.json" 2>/dev/null
  grep -q '"gps_valid":false' "${TMP}/flight.json" && grep -q '"batt":3.00' "${TMP}/flight.json" && a=1 || a=0
  check "/api/flight 점에 gps_valid/batt" "$a"
  grep -q "GPS 수신 안 됨" "${ROOT}/web/app.js" && a=1 || a=0
  check "웹 UI 에 'GPS 수신 안 됨' 안내 문구" "$a"
  kill "${WP}" 2>/dev/null; sleep 0.5; kill -9 "${WP}" 2>/dev/null; wait "${WP}" 2>/dev/null || true
fi

echo "== GPS 있는 프레임(JSON)은 텍스트와 중복되지 않음, XDATA, CRC 오류 =="
mkdir -p "${TMP}/mix"
J1="$(sed -n 2p "${ROOT}/samples/sample_rs41mod.jsonl")"
{
  echo "[ 1074] (SYNTH001) (2.9 V)  Sun 2026-03-15 00:06:10.000 (W 2400)  lat: 37.21935  lon: 127.08294  alt: 2008.30   vH:  9.6  D:  62.1  vV:  5.3  sats: 10  T=2.0C  RH2=67%"
  echo "${J1}"
  echo "[ 2001] (NOGPS001) (3.1 V)  Sun 1980-01-06 00:00:00.000 (W 0)   T=21.5C  RH2=40%"
  echo "[ 2001]  0x00: e6 81 80 84 03 00 00 0e 00 00 00 00 00 57 32 33  : fq 405300"
  echo " # xdata = 010103EF08554296 # 0501AB"
  echo "[ 2002] (NOGPS001) (3.1 V)  Sun 1980-01-06 00:00:00.000 (W 0)   T=21.6C [01010]"
  echo "[ 2003] (NOGPS001) (3.1 V)  Sun 1980-01-06 00:00:00.000 (W 0)   T=21.7C"
  echo "[ 2004] () (3.1 V)  Sun 1980-01-06 00:00:00.000 (W 0)"
} > "${TMP}/mix.txt"
"${PI}" --freq 403.5 --json-file "${TMP}/mix.txt" --output-dir "${TMP}/mix" --log-file "${TMP}/mix.log" >/dev/null 2>&1
M="$(csv_of "${TMP}/mix")"
cnt_s=$(cat "${TMP}"/mix/SYNTH001*.csv 2>/dev/null | grep -c '^20' || true)
cnt_n=$(cat "${TMP}"/mix/NOGPS001*.csv 2>/dev/null | grep -c '^20' || true)
check "GPS 있는 프레임은 1번만 (JSON, 텍스트 중복 없음)" "$([[ "${cnt_s}" == "1" ]] && echo 1 || echo 0)"
grep -h '^20' "${TMP}"/mix/SYNTH001*.csv | awk -F, '{exit !($4=="37.21935" && $17=="10")}' && a=1 || a=0
check "GPS 프레임은 lat/lon/sats 유지" "$a"
check "CRC 오류([01010]) 프레임과 ID 없는 프레임은 버림 (2001, 2003 만)" "$([[ "${cnt_n}" == "2" ]] && echo 1 || echo 0)"
grep -h '^20' "${TMP}"/mix/NOGPS001*.csv | head -1 | awk -F, '{exit !($3==2001 && $10==21.5 && $11==40.0 && $14=="405.300" && $20=="010103EF08554296#0501AB")}' && a=1 || a=0
check "XDATA 줄이 프레임에 붙고(# 구분), fq 로 주파수 설정" "$a"
grep -h '^20' "${TMP}"/mix/NOGPS001*.csv | head -1 | grep -q '"0x01,0x05"' && a=1 || a=0
check "XDATA ID 추출 (0x01, 0x05)" "$a"

echo "== nogps_frames=0 이면 예전처럼 JSON 만 =="
mkdir -p "${TMP}/off"
printf 'nogps_frames=0\noutput_dir=%s/off\nudp_host=\n' "${TMP}" > "${TMP}/off.conf"
"${PI}" --config "${TMP}/off.conf" --json-file "${TMP}/mix.txt" --log-file "${TMP}/off.log" >/dev/null 2>&1
n_off=$(cat "${TMP}"/off/*.csv 2>/dev/null | grep -c '^20' || true)
check "끄면 GPS 있는 프레임 1개만" "$([[ "${n_off}" == "1" ]] && echo 1 || echo 0)"

echo "== 한 줄이 조각으로 와도 파이프라인이 끊기지 않음 (실시간 경로) =="
cat > "${TMP}/fake_rtl.sh" << 'S'
#!/usr/bin/env bash
sleep 6
S
cat > "${TMP}/fake_dec.sh" << 'S'
#!/usr/bin/env bash
# rs41mod 처럼 stdout 을 버퍼링하지 않고 한 줄을 여러 번에 나눠 쓴다.
for n in 3001 3002 3003 3004; do
  printf '[ %s] ' "$n"; sleep 0.05
  printf '(LIVE0001) '; sleep 0.05
  printf '(3.0 V)  Sun 1980-01-06 00:00:00.000 (W 0)  '; sleep 0.05
  printf ' T=22.0C  RH2=45%%\n'; sleep 0.3
done
sleep 5
S
chmod +x "${TMP}/fake_rtl.sh" "${TMP}/fake_dec.sh"
mkdir -p "${TMP}/live"
timeout 5 "${PI}" --freq 403.5 --iq --rtl-fm "${TMP}/fake_rtl.sh" --decoder "${TMP}/fake_dec.sh" \
  --output-dir "${TMP}/live" --log-file "${TMP}/live.log" >/dev/null 2>&1 || true
nl=$(cat "${TMP}"/live/*.csv 2>/dev/null | grep -c '^20' || true)
check "조각난 줄에서 프레임 복원 (${nl}/4, 마지막 1개는 다음 줄이 와야 확정)" "$([[ "${nl}" -ge 3 ]] && echo 1 || echo 0)"
grep -q "파이프라인이 종료" "${TMP}/live.log" && a=0 || a=1
check "조각난 출력을 EOF 로 오인해 재시작하지 않음" "$a"

echo
if [[ "${fail}" -eq 0 ]]; then echo "GPS 없음 시험 통과."; exit 0; else echo "실패한 검사: ${fail}"; exit 1; fi
