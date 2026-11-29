#!/usr/bin/env bash
# rs41-tools 스모크 테스트 (하드웨어 불필요, 합성 샘플만 사용)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${ROOT}/build"
TMP="${ROOT}/tests/_tmp"
mkdir -p "${TMP}"

if [[ ! -x "${BUILD}/rs41_analyzer" || ! -x "${BUILD}/rs41_receiver" ]]; then
  echo "빌드가 없습니다. 다음을 먼저 실행하세요:"
  echo "  cmake -S \"${ROOT}\" -B \"${BUILD}\" -DCMAKE_BUILD_TYPE=Release && cmake --build \"${BUILD}\" -j"
  exit 1
fi

ANALYZER="${BUILD}/rs41_analyzer"
RECEIVER="${BUILD}/rs41_receiver"
fail=0

check() {
  local name="$1"
  local ok="$2"
  if [[ "${ok}" == "1" ]]; then
    echo "  [OK] ${name}"
  else
    echo "  [FAIL] ${name}"
    fail=$((fail + 1))
  fi
}

echo "== 도움말 =="
"${ANALYZER}" --help >/dev/null 2>&1
"${RECEIVER}" --help >/dev/null 2>&1
check "analyzer --help" 1
check "receiver --help" 1

echo "== 분석기: auto_rx 합성 샘플 =="
"${ANALYZER}" "${ROOT}/samples/sample_autorx.csv" \
  -o "${TMP}/autorx_profile.svg" \
  --xdata "${TMP}/autorx_xdata.csv" \
  --export-csv "${TMP}/autorx_export.csv" \
  --show > "${TMP}/autorx_summary.txt"
grep -q "SYNTH001" "${TMP}/autorx_summary.txt" && a=1 || a=0
check "일련번호 SYNTH001" "${a}"
grep -q "최대 고도" "${TMP}/autorx_summary.txt" && a=1 || a=0
check "최대 고도 출력" "${a}"
# 버스트는 약 31240 m
grep -E "312[0-9]{2}" "${TMP}/autorx_summary.txt" >/dev/null && a=1 || a=0
check "최대 고도 약 312xx m" "${a}"
grep -q "0x01" "${TMP}/autorx_summary.txt" && a=1 || a=0
check "XDATA 기기 ID 0x01 요약" "${a}"
grep -q "0x05" "${TMP}/autorx_summary.txt" && a=1 || a=0
check "XDATA 기기 ID 0x05 요약" "${a}"
[[ -s "${TMP}/autorx_profile.svg" ]] && grep -q "<svg" "${TMP}/autorx_profile.svg" && a=1 || a=0
check "SVG 생성" "${a}"
[[ -s "${TMP}/autorx_xdata.csv" ]] && grep -q "raw_hex" "${TMP}/autorx_xdata.csv" && a=1 || a=0
check "XDATA 덤프 헤더" "${a}"
# 덤프에 기기 ID 와 헥스가 있어야 함
grep -q "0x01" "${TMP}/autorx_xdata.csv" && grep -q "0101" "${TMP}/autorx_xdata.csv" && a=1 || a=0
check "XDATA 덤프 내용" "${a}"

echo "== 분석기: 일반 CSV =="
"${ANALYZER}" "${ROOT}/samples/sample_generic.csv" \
  -o "${TMP}/generic_profile.svg" --no-split > "${TMP}/generic_summary.txt"
grep -q "일반 CSV" "${TMP}/generic_summary.txt" && a=1 || a=0
check "일반 CSV 형식 감지" "${a}"
grep -q "SYNTH001" "${TMP}/generic_summary.txt" && a=1 || a=0
check "일반 CSV 일련번호" "${a}"
[[ -s "${TMP}/generic_profile.svg" ]] && a=1 || a=0
check "일반 CSV SVG" "${a}"

echo "== 분석기: 구형 19열 auto_rx =="
"${ANALYZER}" "${ROOT}/samples/sample_autorx_legacy19.csv" \
  -o "${TMP}/legacy_profile.svg" > "${TMP}/legacy_summary.txt"
grep -q "19열" "${TMP}/legacy_summary.txt" && a=1 || a=0
check "구형 19열 감지" "${a}"
grep -q "SYNTH001" "${TMP}/legacy_summary.txt" && a=1 || a=0
check "구형 로그 일련번호" "${a}"

echo "== 수신기: 주파수 검증 =="
if "${RECEIVER}" --freq 399.9 --dry-run >"${TMP}/freq_low.txt" 2>&1; then
  check "399.9 MHz 거부(실패해야 함)" 0
else
  grep -q "400" "${TMP}/freq_low.txt" && a=1 || a=0
  check "399.9 MHz 거부" "${a}"
fi
if "${RECEIVER}" --freq 406.1 --dry-run >"${TMP}/freq_high.txt" 2>&1; then
  check "406.1 MHz 거부(실패해야 함)" 0
else
  check "406.1 MHz 거부" 1
fi
"${RECEIVER}" --freq 403.5 --iq --dry-run >"${TMP}/dry.txt" 2>&1 || true
grep -q "403.5" "${TMP}/dry.txt" && grep -qi "IQ" "${TMP}/dry.txt" && a=1 || a=0
check "403.5 MHz --iq dry-run" "${a}"
# Hz 단위
"${RECEIVER}" --freq 403500000 --iq --dry-run >"${TMP}/dry_hz.txt" 2>&1 || true
grep -q "403.5" "${TMP}/dry_hz.txt" && a=1 || a=0
check "403500000 Hz 해석" "${a}"

echo "== 수신기: JSON 파싱 → CSV → 분석기 =="
"${RECEIVER}" --json-file "${ROOT}/samples/sample_rs41mod.jsonl" \
  --csv "${TMP}/from_json.csv" > "${TMP}/json_live.txt"
grep -q "SYNTH001" "${TMP}/json_live.txt" && a=1 || a=0
check "JSON 실시간 줄에 일련번호" "${a}"
grep -q "XDATA" "${TMP}/json_live.txt" && a=1 || a=0
check "JSON 실시간 줄에 XDATA" "${a}"
head -1 "${TMP}/from_json.csv" | grep -q "aux_data" && a=1 || a=0
check "CSV 헤더 aux_data" "${a}"
head -1 "${TMP}/from_json.csv" | grep -q "xdata_ids" && a=1 || a=0
check "CSV 헤더 xdata_ids" "${a}"
# freq kHz → MHz
grep -q "403.500" "${TMP}/from_json.csv" && a=1 || a=0
check "freq kHz→MHz (403.500)" "${a}"
"${ANALYZER}" "${TMP}/from_json.csv" -o "${TMP}/from_json_profile.svg" \
  --xdata "${TMP}/from_json_xdata.csv" > "${TMP}/from_json_summary.txt"
grep -q "SYNTH001" "${TMP}/from_json_summary.txt" && a=1 || a=0
check "분석기가 수신 CSV 를 읽음" "${a}"

echo "== SVG → PNG (있으면) =="
if command -v rsvg-convert >/dev/null 2>&1; then
  rsvg-convert -o "${TMP}/autorx_profile.png" "${TMP}/autorx_profile.svg"
  [[ -s "${TMP}/autorx_profile.png" ]] && a=1 || a=0
  check "rsvg-convert PNG" "${a}"
  mkdir -p "${ROOT}/output"
  cp -f "${TMP}/autorx_profile.svg" "${ROOT}/output/sample_profile.svg"
  cp -f "${TMP}/autorx_profile.png" "${ROOT}/output/sample_profile.png"
  cp -f "${TMP}/autorx_summary.txt" "${ROOT}/output/sample_summary.txt"
else
  echo "  (rsvg-convert 없음, PNG 생략)"
  mkdir -p "${ROOT}/output"
  cp -f "${TMP}/autorx_profile.svg" "${ROOT}/output/sample_profile.svg"
  cp -f "${TMP}/autorx_summary.txt" "${ROOT}/output/sample_summary.txt"
fi


echo "== EG XDATA 단위 시험 =="
if [[ -x "${BUILD}/test_eg_xdata" ]]; then
  if "${BUILD}/test_eg_xdata" "${ROOT}/samples/eg_xdata_4C01_reference.csv" > "${TMP}/eg_unit.txt"; then
    check "EG 16행 참조표 단위 시험" 1
  else
    check "EG 16행 참조표 단위 시험" 0
    cat "${TMP}/eg_unit.txt" || true
  fi
else
  echo "  (test_eg_xdata 없음)"
  fail=$((fail + 1))
fi

echo "== 분석기: XDATA 변환값 그래프 (합성 비행) =="
"${ANALYZER}" "${ROOT}/samples/sample_eg_flight.csv" \
  -o "${TMP}/eg_profile.svg" --xdata "${TMP}/eg_xdata.csv" \
  --xdata-field battery_v \
  > "${TMP}/eg_summary.txt"
grep -q "EGDEMO01" "${TMP}/eg_summary.txt" && a=1 || a=0
check "EG 비행 일련번호" "${a}"
grep -q "0x4C" "${TMP}/eg_summary.txt" && a=1 || a=0
check "XDATA ID 0x4C 요약" "${a}"
grep -q "XDATA 변환값" "${TMP}/eg_summary.txt" && a=1 || a=0
check "XDATA 변환값 범위" "${a}"
grep -q "센서 온도" "${TMP}/eg_summary.txt" && a=1 || a=0
check "센서 온도 범위" "${a}"
grep -q "eg_voltage_v" "${TMP}/eg_xdata.csv" && grep -q "\-0.608" "${TMP}/eg_xdata.csv" && a=1 || a=0
check "XDATA 덤프 전압 열" "${a}"
[[ -s "${TMP}/eg_profile_xdata.svg" ]] && grep -q "<svg" "${TMP}/eg_profile_xdata.svg" && a=1 || a=0
check "XDATA 변환값 SVG" "${a}"
grep -q "XDATA (변환값)" "${TMP}/eg_profile_xdata.svg" && a=1 || a=0
check "SVG 제목이 XDATA (변환값)" "${a}"
grep -q "배터리" "${TMP}/eg_profile_xdata.svg" && grep -q "전압" "${TMP}/eg_profile_xdata.svg" && a=1 || a=0
check "SVG 에 배터리·전압 패널" "${a}"
grep -q "고도" "${TMP}/eg_profile_xdata.svg" && grep -q "시각" "${TMP}/eg_profile_xdata.svg" && a=1 || a=0
check "SVG 고도·시간 축" "${a}"
# 제목에 EG 브랜딩이 기본 UI 로 쓰이지 않을 것
if grep -q "EG XDATA" "${TMP}/eg_profile_xdata.svg"; then a=0; else a=1; fi
check "SVG 제목에 EG 브랜딩 없음" "${a}"
grep -q "XDATA 고도" "${TMP}/eg_summary.txt" && grep -q "battery_v\|배터리" "${TMP}/eg_summary.txt" && a=1 || a=0
check "ASCII --xdata-field battery_v" "${a}"

echo "== 파이 수신기 =="
if [[ -x "${BUILD}/rs41_receiver_pi" ]]; then
  PI="${BUILD}/rs41_receiver_pi"
  "${PI}" --help >/dev/null 2>&1 && a=1 || a=0
  check "rs41_receiver_pi --help" "${a}"
  mkdir -p "${TMP}/pi_out"
  cat > "${TMP}/pi.conf" << CONF
iq=1
output_dir=${TMP}/pi_out
csv_rotate=daily
udp_host=
CONF
  "${PI}" --config "${TMP}/pi.conf" --json-file "${ROOT}/samples/sample_rs41mod.jsonl" \
    --output-dir "${TMP}/pi_out" > "${TMP}/pi_live.txt" 2>"${TMP}/pi_log.txt" || true
  ls "${TMP}/pi_out"/*.csv >/dev/null 2>&1 && a=1 || a=0
  check "파이 수신기 JSON→일별 CSV" "${a}"
  grep -q "XDATA" "${TMP}/pi_live.txt" && a=1 || a=0
  check "파이 수신기 실시간 XDATA" "${a}"
  if "${PI}" --scan 399.0,403.5 --dry-run >"${TMP}/pi_scan_bad.txt" 2>&1; then
    check "잘못된 스캔 주파수 거부" 0
  else
    check "잘못된 스캔 주파수 거부" 1
  fi
  "${PI}" --scan 403.0,403.5,404.0 --iq --dry-run >"${TMP}/pi_scan.txt" 2>&1 || true
  grep -c "403.0" "${TMP}/pi_scan.txt" >/dev/null && grep -q "IQ" "${TMP}/pi_scan.txt" && a=1 || a=0
  check "스캔 dry-run IQ 파이프라인" "${a}"
  # 예제 설정에는 웹 전용 키(web_port 등)가 들어 있다. 수신기가 거부하면 안 된다.
  if "${PI}" --config "${ROOT}/raspberrypi/rs41_receiver.conf.example" --log-file "${TMP}/pi_example.log" --output-dir "${TMP}/pi_example_out" --dry-run >"${TMP}/pi_example.txt" 2>&1; then
    if grep -q "알 수 없는 설정 키" "${TMP}/pi_example.txt"; then a=0; else a=1; fi
  else
    a=0
  fi
  check "예제 설정 파일(웹 키 포함) dry-run" "${a}"
  cat > "${TMP}/pi_bad.conf" << CONF
freq=403.5
bogus_key=1
CONF
  if "${PI}" --config "${TMP}/pi_bad.conf" --dry-run >"${TMP}/pi_bad.txt" 2>&1; then
    a=0
  else
    grep -q "알 수 없는 설정 키: bogus_key" "${TMP}/pi_bad.txt" && a=1 || a=0
  fi
  check "알 수 없는 설정 키는 계속 거부" "${a}"
else
  echo "  (rs41_receiver_pi 없음 — Windows 빌드일 수 있음)"
fi

echo "== GPS 없는 프레임 (실제 존데 캡처) =="
if [[ -x "${BUILD}/rs41_receiver_pi" ]]; then
  if BUILD="${BUILD}" bash "${ROOT}/tests/test_nogps.sh" > "${TMP}/nogps_test.txt" 2>&1; then
    check "GPS 없음 폴백 시험 (tests/test_nogps.sh)" 1
  else
    check "GPS 없음 폴백 시험 (tests/test_nogps.sh)" 0
    cat "${TMP}/nogps_test.txt"
  fi
fi

echo "== GPS 있는 프레임의 PTU/위성 =="
if [[ -x "${BUILD}/rs41_receiver_pi" ]]; then
  if BUILD="${BUILD}" bash "${ROOT}/tests/test_gps_ptu.sh" > "${TMP}/gps_ptu_test.txt" 2>&1; then
    check "GPS JSON PTU 시험 (tests/test_gps_ptu.sh)" 1
  else
    check "GPS JSON PTU 시험 (tests/test_gps_ptu.sh)" 0
    cat "${TMP}/gps_ptu_test.txt"
  fi
fi

echo "== Airspy 경로 (합성 신호, 가짜 airspy_rx) =="
if [[ -x "${BUILD}/rs41_iqdec" && -x "${BUILD}/gen_rs41_iq" ]]; then
  if BUILD="${BUILD}" bash "${ROOT}/tests/test_airspy_pipeline.sh" > "${TMP}/airspy_pipeline.txt" 2>&1; then
    check "Airspy 파이프라인 시험 (tests/test_airspy_pipeline.sh)" 1
  else
    check "Airspy 파이프라인 시험 (tests/test_airspy_pipeline.sh)" 0
    cat "${TMP}/airspy_pipeline.txt"
  fi
else
  echo "  (rs41_iqdec/gen_rs41_iq 없음 — 빌드 필요)"
  fail=$((fail + 1))
fi

echo "== 스펙트럼 스캐너 (합성 광대역 IQ, 가짜 airspy_rx) =="
if [[ -x "${BUILD}/rs41_scan" && -x "${BUILD}/gen_wideband_iq" && -x "${BUILD}/test_spectrum" ]]; then
  if BUILD="${BUILD}" bash "${ROOT}/tests/test_spectrum.sh" > "${TMP}/spectrum_test.txt" 2>&1; then
    check "스펙트럼 스캐너 시험 (tests/test_spectrum.sh)" 1
  else
    check "스펙트럼 스캐너 시험 (tests/test_spectrum.sh)" 0
    cat "${TMP}/spectrum_test.txt"
  fi
else
  echo "  (rs41_scan/gen_wideband_iq/test_spectrum 없음 — 빌드 필요)"
  fail=$((fail + 1))
fi

echo "== 웹 뷰어 =="
if [[ -x "${BUILD}/rs41_web" ]]; then
  WEB_DIR="${TMP}/webcsv"
  mkdir -p "${WEB_DIR}"
  cp -f "${ROOT}/samples/sample_autorx.csv" "${WEB_DIR}/SYNTH001_20260315.csv"
  cp -f "${ROOT}/samples/sample_eg_flight.csv" "${WEB_DIR}/EGDEMO01_20260315.csv"
  cp -f "${ROOT}/samples/sample_eg3_flight.csv" "${WEB_DIR}/EG3CHAIN_20261129.csv"
  WEB_PORT=18080
  "${BUILD}/rs41_web" --output-dir "${WEB_DIR}" --port "${WEB_PORT}" --bind 127.0.0.1 \
    --web-root "${ROOT}/web" --udp-listen 0 --log-file "${TMP}/web.log" \
    >"${TMP}/web_stdout.txt" 2>"${TMP}/web_stderr.txt" &
  WEB_PID=$!
  # wait for listen
  ok_listen=0
  for i in 1 2 3 4 5 6 7 8 9 10; do
    if curl -fsS "http://127.0.0.1:${WEB_PORT}/" >/tmp/rs41_web_index.html 2>/dev/null; then
      ok_listen=1
      break
    fi
    sleep 0.3
  done
  check "웹 서버 시작" "${ok_listen}"
  if [[ "${ok_listen}" -eq 1 ]]; then
    curl -fsS "http://127.0.0.1:${WEB_PORT}/" | grep -q "RS41" && a=1 || a=0
    check "GET / 페이지" "${a}"
    curl -fsS "http://127.0.0.1:${WEB_PORT}/api/flights" -o "${TMP}/api_flights.json"
    grep -q "EGDEMO01" "${TMP}/api_flights.json" && grep -q "SYNTH001" "${TMP}/api_flights.json" && a=1 || a=0
    check "GET /api/flights" "${a}"
    curl -fsS "http://127.0.0.1:${WEB_PORT}/api/status" -o "${TMP}/api_status.json"
    grep -q "serial" "${TMP}/api_status.json" && a=1 || a=0
    check "GET /api/status" "${a}"
    curl -fsS "http://127.0.0.1:${WEB_PORT}/api/flight?file=EGDEMO01_20260315.csv" -o "${TMP}/api_flight.json"
    grep -q "0x4C" "${TMP}/api_flight.json" && grep -q "batt=" "${TMP}/api_flight.json" && a=1 || a=0
    check "GET /api/flight XDATA 변환 텍스트" "${a}"
    grep -q "xdata_fields" "${TMP}/api_flight.json" && grep -q "battery_v" "${TMP}/api_flight.json" && a=1 || a=0
    check "GET /api/flight XDATA 그래프 필드" "${a}"
    curl -fsS "http://127.0.0.1:${WEB_PORT}/api/download?file=EGDEMO01_20260315.csv" -o "${TMP}/dl.csv"
    grep -q "EGDEMO01" "${TMP}/dl.csv" && a=1 || a=0
    check "GET /api/download" "${a}"
    curl -fsS "http://127.0.0.1:${WEB_PORT}/" | grep -q 'data-tab="eg1"' && a=1 || a=0
    check "GET / EG 탭 버튼" "${a}"
    curl -fsS "http://127.0.0.1:${WEB_PORT}/api/flight?file=EG3CHAIN_20261129.csv" -o "${TMP}/api_eg3.json"
    grep -q "eg_modules" "${TMP}/api_eg3.json" && grep -q "EG3CHAIN" "${TMP}/api_eg3.json" && a=1 || a=0
    check "GET /api/flight 3모듈 eg_modules" "${a}"
    if python3 "${ROOT}/tests/check_eg3_api.py" "${TMP}/api_eg3.json"; then a=1; else a=0; fi
    check "3모듈 값이 슬롯 1/2/3 에 분리" "${a}"
    mkdir -p "${ROOT}/output"
    if command -v google-chrome >/dev/null 2>&1 || command -v google-chrome-stable >/dev/null 2>&1; then
      CHROME="$(command -v google-chrome-stable || command -v google-chrome)"
      mkdir -p "${ROOT}/output"
      CHROME="${CHROME}" timeout --kill-after=5s 40s python3 "${ROOT}/tests/cdp_screenshot.py" \
        --chrome "${CHROME}" --wait-ms 2000 \
        -o "${ROOT}/output/web_viewer.png" \
        "http://127.0.0.1:${WEB_PORT}/?static=1&file=EGDEMO01_20260315.csv" \
        >/dev/null 2>&1 || true
      rm -rf "${ROOT}/output/web_viewer.png.chrome-profile"
      [[ -s "${ROOT}/output/web_viewer.png" ]] && a=1 || a=0
      check "웹 뷰어 스크린샷" "${a}"
    else
      echo "  (chrome 없음, 스크린샷 생략)"
    fi
  fi
  kill "${WEB_PID}" 2>/dev/null || true
  sleep 0.3
  kill -9 "${WEB_PID}" 2>/dev/null || true
  wait "${WEB_PID}" 2>/dev/null || true
else
  echo "  (rs41_web 없음)"
  fail=$((fail + 1))
fi

echo
if [[ "${fail}" -eq 0 ]]; then
  echo "모든 스모크 테스트 통과."
  exit 0
else
  echo "실패한 검사: ${fail}"
  exit 1
fi
