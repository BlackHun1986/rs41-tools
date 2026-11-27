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

echo
if [[ "${fail}" -eq 0 ]]; then
  echo "모든 스모크 테스트 통과."
  exit 0
else
  echo "실패한 검사: ${fail}"
  exit 1
fi
