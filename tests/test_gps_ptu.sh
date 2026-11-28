#!/usr/bin/env bash
# GPS 픽스가 있을 때 JSON 경로에서 온도/습도/위성이 빠지지 않는지 시험 (하드웨어 불필요).
# tests/data/gps_rs41mod_vv.txt : 실제 W2350483 (GPS 있음) 을 rs41mod -vv --json --ptu2 로 받은 출력.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${BUILD:-${ROOT}/build}"
TMP="${ROOT}/tests/_tmp/gps_ptu"
rm -rf "${TMP}"; mkdir -p "${TMP}"
PI="${BUILD}/rs41_receiver_pi"
fail=0
check() { if [[ "$2" == "1" ]]; then echo "  [OK] $1"; else echo "  [FAIL] $1"; fail=$((fail + 1)); fi; }
[[ -x "${PI}" ]] || { echo "빌드 필요: ${PI}"; exit 1; }
csv_of() { ls "$1"/*.csv 2>/dev/null | head -1; }

echo "== 실제 GPS 있는 존데 JSON → CSV (temp/humidity/sats 유지) =="
mkdir -p "${TMP}/real"
"${PI}" --freq 405.3 --json-file "${ROOT}/tests/data/gps_rs41mod_vv.txt" --output-dir "${TMP}/real" \
  --log-file "${TMP}/real.log" >/dev/null 2>&1
C="$(csv_of "${TMP}/real")"
rows=$(grep -c '^20' "${C}" 2>/dev/null || true)
check "프레임 2개" "$([[ "${rows}" == "2" ]] && echo 1 || echo 0)"
head -1 "${C}" >/dev/null
# last row: frame 2546, lat, temp 22.0, hum 39.4, sats 4, batt 3.0
last="$(grep '^20' "${C}" | tail -n 1)"
echo "${last}" | awk -F, '{ exit !($2=="W2350483" && $3==2546 && $4=="36.38888" && $5=="127.36985" && $10==22.0 && $11==39.4 && $17=="4" && $18=="3.0") }' && a=1 || a=0
check "마지막 프레임: lat/lon, T=22.0, RH=39.4, sats=4, batt=3.0" "$a"
echo "${last}" | awk -F, '{ exit !($13=="RS41-SG" && $14=="405.300") }' && a=1 || a=0
check "subtype RS41-SG, tx_frequency → 405.300 MHz" "$a"

if [[ -x "${BUILD}/rs41_web" ]]; then
  "${BUILD}/rs41_web" --output-dir "${TMP}/real" --port 18083 --bind 127.0.0.1 --web-root "${ROOT}/web" \
    --udp-listen 0 --log-file "${TMP}/web.log" >/dev/null 2>&1 &
  WP=$!
  for i in 1 2 3 4 5 6 7 8 9 10; do curl -fsS http://127.0.0.1:18083/api/status -o "${TMP}/status.json" 2>/dev/null && break; sleep 0.3; done
  grep -q '"gps_valid":true' "${TMP}/status.json" && grep -q '"sats":4' "${TMP}/status.json" && \
    grep -q '"temp":22.0' "${TMP}/status.json" && grep -q '"humidity":39.4' "${TMP}/status.json" && \
    grep -q '"lat":36.38888' "${TMP}/status.json" && a=1 || a=0
  check "/api/status: gps_valid=true, sats=4, temp, humidity, lat" "$a"
  kill "${WP}" 2>/dev/null; sleep 0.3; kill -9 "${WP}" 2>/dev/null; wait "${WP}" 2>/dev/null || true
fi

echo "== JSON 에 PTU 가 없어도 텍스트 줄(T=/RH2=/sats:) 으로 채움 =="
mkdir -p "${TMP}/merge"
{
  echo '[ 3001] (W2350483) (3.0 V)  Sat 2026-11-28 08:47:02.995 (W 2446)  lat: 36.38889  lon: 127.36985  alt: 121.16   vH:  0.1  D: 171.9  vV: 0.3  sats: 04   T=22.1C  RH2=39%'
  echo '{ "type": "RS41", "frame": 3001, "id": "W2350483", "datetime": "2026-11-28T08:47:02.995Z", "lat": 36.38889, "lon": 127.36985, "alt": 121.16, "vel_h": 0.08, "heading": 171.9, "vel_v": 0.3, "sats": 0, "bt": 65535, "batt": 3.00, "subtype": "RS41-SG", "tx_frequency": 405300 }'
} > "${TMP}/merge.txt"
"${PI}" --freq 405.3 --json-file "${TMP}/merge.txt" --output-dir "${TMP}/merge" --log-file "${TMP}/merge.log" >/dev/null 2>&1
M="$(csv_of "${TMP}/merge")"
cnt=$(grep -c '^20' "${M}" 2>/dev/null || true)
check "텍스트+JSON 이 한 프레임만" "$([[ "${cnt}" == "1" ]] && echo 1 || echo 0)"
grep '^20' "${M}" | awk -F, '{ exit !($3==3001 && $4=="36.38889" && $10==22.1 && $11==39.0 && $17=="4" && $18=="3.0") }' && a=1 || a=0
check "JSON 에 없는 T/RH 와 sats: 04 를 텍스트에서 채움 (sats JSON=0 → 4)" "$a"

echo "== 자리 표시 GPS (lat 0,0 / 1980-01-06) 는 픽스로 보지 않음 =="
mkdir -p "${TMP}/ph"
{
  echo '[ 4001] (W2350483) (3.0 V)  Sun 1980-01-06 00:00:00.000 (W 0)   T=23.4C  RH2=36%'
  echo '{ "type": "RS41", "frame": 4001, "id": "W2350483", "datetime": "1980-01-06T00:00:00.000Z", "lat": 0.00000, "lon": 0.00000, "alt": 0.00000, "vel_h": 0.0, "heading": 0.0, "vel_v": 0.0, "sats": 0, "bt": 65535, "batt": 3.00, "temp": 23.4, "humidity": 36.0, "subtype": "RS41-SG" }'
} > "${TMP}/ph.txt"
"${PI}" --freq 405.3 --json-file "${TMP}/ph.txt" --output-dir "${TMP}/ph" --log-file "${TMP}/ph.log" >/dev/null 2>&1
P="$(csv_of "${TMP}/ph")"
grep 'W2350483,4001,' "${P}" | awk -F, '{ exit !($4=="" && $5=="" && $6=="" && $10==23.4 && $11==36.0 && $1 !~ /^1980/) }' && a=1 || a=0
check "0,0 / 1980 은 lat/lon/alt 비움, PTU 는 유지, 시각은 수신 시각" "$a"
grep -q "GPS 없음" "${TMP}/ph.log" && a=1 || a=0
check "로그에 [GPS 없음]" "$a"

echo "== 직전 프레임 PTU 를 이어 씀 (JSON 이 한 프레임 생략) =="
mkdir -p "${TMP}/carry"
{
  echo '{ "type": "RS41", "frame": 5001, "id": "W2350483", "datetime": "2026-11-28T08:47:02.995Z", "lat": 36.38889, "lon": 127.36985, "alt": 121.16, "sats": 4, "batt": 3.00, "temp": 22.1, "humidity": 39.3, "subtype": "RS41-SG", "tx_frequency": 405300 }'
  echo '{ "type": "RS41", "frame": 5002, "id": "W2350483", "datetime": "2026-11-28T08:47:03.995Z", "lat": 36.38888, "lon": 127.36985, "alt": 119.93, "sats": 0, "batt": 3.00, "subtype": "RS41-SG", "tx_frequency": 405300 }'
} > "${TMP}/carry.txt"
"${PI}" --freq 405.3 --json-file "${TMP}/carry.txt" --output-dir "${TMP}/carry" --log-file "${TMP}/carry.log" >/dev/null 2>&1
K="$(csv_of "${TMP}/carry")"
grep '^20' "${K}" | tail -n 1 | awk -F, '{ exit !($3==5002 && $10==22.1 && $11==39.3 && $17=="4") }' && a=1 || a=0
check "다음 프레임이 생략한 T/RH/sats 를 직전 값으로 채움" "$a"

echo
if [[ "${fail}" -eq 0 ]]; then echo "GPS PTU 시험 통과."; exit 0; else echo "실패한 검사: ${fail}"; exit 1; fi
