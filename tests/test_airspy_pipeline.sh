#!/usr/bin/env bash
# Airspy 파이프라인 시험 (하드웨어 불필요).
#  - 합성 RS41 신호(GFSK 4800 baud, 2.5/10 MSPS int16 IQ) → rs41_iqdec → rs41mod -r 로 프레임이 그대로 복원되는지
#  - rs41_iqdec 의 `-- 명령` 실행 모드(가짜 airspy_rx), 오류 전달, "Streaming at" 필터
#  - rs41_receiver_pi --sdr airspy 의 파이프라인 명령/검증, RTL-SDR 기본값 불변
# rs41mod 가 필요한 부분은 RS41MOD 환경변수 또는 PATH//usr/local/bin 의 rs41mod 가 없으면 건너뜁니다.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${BUILD:-${ROOT}/build}"
TMP="${ROOT}/tests/_tmp/airspy"
mkdir -p "${TMP}"
fail=0
check() { if [[ "$2" == "1" ]]; then echo "  [OK] $1"; else echo "  [FAIL] $1"; fail=$((fail + 1)); fi; }

IQDEC="${BUILD}/rs41_iqdec"; GEN="${BUILD}/gen_rs41_iq"; PI="${BUILD}/rs41_receiver_pi"
FAKE="${ROOT}/tests/fake_airspy_rx.sh"
for f in "${IQDEC}" "${GEN}"; do [[ -x "$f" ]] || { echo "빌드 필요: $f"; exit 1; }; done

RS41MOD="${RS41MOD:-$(command -v rs41mod || true)}"
[[ -z "${RS41MOD}" && -x /usr/local/bin/rs41mod ]] && RS41MOD=/usr/local/bin/rs41mod

echo "== rs41_iqdec: 단위 시험 =="
if [[ -x "${BUILD}/test_iqdec" ]]; then
  "${BUILD}/test_iqdec" >"${TMP}/unit.txt" 2>&1 && a=1 || a=0
  check "test_iqdec (필터/데시메이션/청크 독립성)" "$a"
fi
"${IQDEC}" --in-rate 2500000 --print-rate | grep -qx 48077 && a=1 || a=0
check "--print-rate 2.5 MSPS = 48077" "$a"
"${IQDEC}" --in-rate 10000000 --print-rate | grep -qx 48077 && a=1 || a=0
check "--print-rate 10 MSPS = 48077" "$a"

if [[ -n "${RS41MOD}" ]]; then
  echo "== 합성 신호 → rs41_iqdec → rs41mod (${RS41MOD}) =="
  e2e() { # 이름 샘플율 기대프레임수 [gen 옵션...] -- [iqdec 옵션...]
    local name="$1" rate="$2" want="$3"; shift 3
    local gen=(); while [[ "$1" != "--" ]]; do gen+=("$1"); shift; done; shift
    "${GEN}" --rate "${rate}" --expect "${TMP}/exp.hex" "${gen[@]}" \
      | "${IQDEC}" --in-rate "${rate}" "$@" 2>/dev/null \
      | "${RS41MOD}" -r --IQ 0.0 --lpIQ - 48077 32 2>/dev/null >"${TMP}/dec.txt" || true
    local n; n=$(awk -v e="$(cat "${TMP}/exp.hex")" '{ if (substr($1,1,640)==e) c++ } END{print c+0}' "${TMP}/dec.txt")
    check "${name}: 일치 프레임 ${n}/2 (기대 ${want})" "$([[ "${n}" -eq "${want}" ]] && echo 1 || echo 0)"
  }
  e2e "2.5 MSPS, +20 kHz 이동 보정, 잡음 포함" 2500000 2 --offset 20000 --noise 8000 -- --shift 20000
  e2e "10 MSPS, -35 kHz 이동 보정, 잡음 포함" 10000000 2 --offset -35000 --noise 8000 -- --shift -35000
  e2e "2.5 MSPS, 약한 신호" 2500000 2 --amp 4000 --noise 12000 --
  e2e "2.5 MSPS, +300 kHz 강한 간섭 (30 dB 위)" 2500000 2 --offset 5000 --noise 4000 --interferer 300000 --interferer-amp 100000 -- --shift 5000
  e2e "2.5 MSPS, 클럭 +5 ppm 오차 → --ppm 5 보정" 2500000 2 --clock-ppm 5 --center-mhz 403.5 -- --ppm 5 --center-mhz 403.5
  e2e "(음성 대조) 이동 보정 없이는 복호 실패" 2500000 0 --offset 20000 --
  e2e "(음성 대조) ppm 부호가 반대면 복호 실패" 2500000 0 --clock-ppm 5 --center-mhz 403.5 -- --ppm -5 --center-mhz 403.5
else
  echo "  (rs41mod 없음 — 합성 복호 시험 생략. RS41MOD=/path/to/rs41mod 로 지정)"
fi

echo "== rs41_iqdec: -- 명령 실행 모드 (가짜 airspy_rx) =="
"${GEN}" --rate 2500000 --offset 3000 --noise 4000 --expect "${TMP}/exp2.hex" > "${TMP}/iq.s16"
"${IQDEC}" --in-rate 2500000 < "${TMP}/iq.s16" > "${TMP}/via_stdin.f32" 2>/dev/null
FAKE_IQ="${TMP}/iq.s16" FAKE_ARGS_FILE="${TMP}/fake_args.txt" \
  "${IQDEC}" --in-rate 2500000 -- "${FAKE}" -r - -f 403.5 -a 2500000 -t 2 -h 12 \
  > "${TMP}/via_spawn.f32" 2> "${TMP}/spawn_err.txt"
rc=$?
check "종료 코드 0" "$([[ $rc -eq 0 ]] && echo 1 || echo 0)"
cmp -s "${TMP}/via_stdin.f32" "${TMP}/via_spawn.f32" && a=1 || a=0
check "stdin 파이프와 -- 모드 출력이 동일" "$a"
grep -q "Streaming at" "${TMP}/spawn_err.txt" && a=0 || a=1
check "\"Streaming at\" 줄은 걸러짐" "$a"
FAKE_FAIL=1 FAKE_IQ=/dev/null FAKE_ARGS_FILE=/dev/null \
  "${IQDEC}" --in-rate 2500000 -- "${FAKE}" -r - -f 403.5 -a 2500000 -t 2 > "${TMP}/fail_out.f32" 2> "${TMP}/fail_err.txt"
rc=$?
check "장치 오류: 종료 코드 != 0" "$([[ $rc -ne 0 ]] && echo 1 || echo 0)"
grep -q "AIRSPY_ERROR_NOT_FOUND" "${TMP}/fail_err.txt" && a=1 || a=0
check "장치 오류 메시지가 stderr 로 전달됨" "$a"
"${IQDEC}" --in-rate 2500000 -- /nonexistent/airspy_rx > /dev/null 2> "${TMP}/nx_err.txt"
rc=$?
check "없는 명령: 오류 + 종료 코드 != 0" "$([[ $rc -ne 0 ]] && grep -q "실행할 수 없습니다" "${TMP}/nx_err.txt" && echo 1 || echo 0)"

echo "== rs41_receiver_pi: --sdr airspy =="
if [[ -x "${PI}" ]]; then
  dry() { "${PI}" --dry-run --freq 403.5 "$@" 2>&1; }
  out=$(dry --sdr airspy --iqdec "${IQDEC}" --airspy-rx "${FAKE}")
  echo "${out}" | grep -q -- "--in-rate 2500000" && echo "${out}" | grep -q -- "-r - -f 403.500000 -a 2500000 -t 2 -h 12" \
    && echo "${out}" | grep -q -- "--IQ 0.0 --lpIQ - 48077 32" && echo "${out}" | grep -q "rs41mod --ptu2 --json" && a=1 || a=0
  check "기본 airspy 파이프라인 (2.5 MSPS, sensitivity 12)" "$a"
  echo "${out}" | grep -q "rtl_fm" && a=0 || a=1
  check "airspy 선택 시 rtl_fm 미사용" "$a"
  out=$(dry --sdr airspy --iqdec "${IQDEC}" --airspy-rx "${FAKE}" --airspy-rate 10000000 --airspy-gain-mode linearity --airspy-gain 8 --ppm 3)
  echo "${out}" | grep -q -- "--in-rate 10000000" && echo "${out}" | grep -q -- "-a 10000000 -t 2 -g 8" && echo "${out}" | grep -q -- "--ppm 3" && a=1 || a=0
  check "10 MSPS + linearity 8 + ppm 3" "$a"
  out=$(dry --sdr airspy --iqdec "${IQDEC}" --airspy-rx "${FAKE}" --airspy-gain-mode manual --airspy-lna 12 --airspy-mixer 9 --airspy-vga 7)
  echo "${out}" | grep -q -- "-l 12 -m 9 -v 7" && a=1 || a=0
  check "manual 이득 -l/-m/-v" "$a"
  out=$(dry --sdr airspy --iqdec "${IQDEC}" --airspy-rx "${FAKE}" --airspy-bias-tee --airspy-serial 0x1234567890ABCDEF)
  echo "${out}" | grep -q -- "-s 0x1234567890ABCDEF -b 1" && a=1 || a=0
  check "바이어스 티 + 시리얼 (-s … -b 1)" "$a"
  out=$(dry --sdr airspy --iqdec "${IQDEC}" --airspy-rx "${FAKE}")
  echo "${out}" | grep -q -- " -b " && a=0 || a=1
  check "바이어스 티 기본 꺼짐 (-b 를 아예 넘기지 않음)" "$a"
  dry --sdr airspy --iqdec "${IQDEC}" --airspy-rx "${FAKE}" --airspy-bias-tee >/dev/null; rc=$?
  check "바이어스 티는 시리얼 없으면 거부" "$([[ $rc -ne 0 ]] && echo 1 || echo 0)"
  dry --sdr airspy --iqdec "${IQDEC}" --airspy-rx "${FAKE}" --airspy-rate 3000000 >/dev/null; rc=$?
  check "지원하지 않는 샘플율 거부" "$([[ $rc -ne 0 ]] && echo 1 || echo 0)"
  dry --sdr hackrf >/dev/null; rc=$?
  check "알 수 없는 sdr 거부" "$([[ $rc -ne 0 ]] && echo 1 || echo 0)"
  out=$(dry)
  echo "${out}" | grep -q "rtl_fm .* -M raw -s 48000 -F9 -f 403500000" && echo "${out}" | grep -q -- "--IQ 0.0 --lpIQ - 48000 16" && a=1 || a=0
  check "기본(rtlsdr) 파이프라인 변화 없음" "$a"
  # 설정 파일 키
  cat > "${TMP}/airspy.conf" << CONF
freq=403.5
sdr=airspy
airspy_rate=10000000
airspy_gain_mode=linearity
airspy_gain=9
airspy_rx=${FAKE}
iqdec=${IQDEC}
CONF
  out=$("${PI}" --config "${TMP}/airspy.conf" --dry-run 2>&1)
  echo "${out}" | grep -q -- "-a 10000000 -t 2 -g 9" && a=1 || a=0
  check "설정 파일 sdr=airspy 키" "$a"
  out=$("${PI}" --config "${TMP}/airspy.conf" --sdr rtlsdr --dry-run 2>&1)
  echo "${out}" | grep -q "rtl_fm" && a=1 || a=0
  check "CLI --sdr 이 설정 파일보다 우선" "$a"

  if [[ -n "${RS41MOD}" ]]; then
    echo "== 수신기 전체 실행 (가짜 airspy_rx → rs41_iqdec → 진짜 rs41mod) =="
    # rs41mod 는 --json 모드에서 CRC 가 맞는 프레임만 내므로, 인자 검증용 래퍼로 -r 모드 출력을 확인한다.
    cat > "${TMP}/decoder_wrap.sh" << WRAP
#!/usr/bin/env bash
echo "\$*" > "${TMP}/decoder_args.txt"
shift 2   # --ptu2 --json 제거
exec "${RS41MOD}" -r "\$@" | tee "${TMP}/decoded_raw.txt"
WRAP
    chmod +x "${TMP}/decoder_wrap.sh"
    "${GEN}" --rate 2500000 --offset 0 --noise 6000 --expect "${TMP}/exp3.hex" > "${TMP}/iq3.s16"
    rm -f "${TMP}/decoded_raw.txt"
    FAKE_IQ="${TMP}/iq3.s16" FAKE_ARGS_FILE="${TMP}/fake_args3.txt" FAKE_LINGER=30 \
      timeout 8 "${PI}" --freq 403.5 --sdr airspy --iqdec "${IQDEC}" --airspy-rx "${FAKE}" \
      --decoder "${TMP}/decoder_wrap.sh" >"${TMP}/pi_run.txt" 2>&1 || true
    n=$(awk -v e="$(cat "${TMP}/exp3.hex")" '{ if (substr($1,1,640)==e) c++ } END{print c+0}' "${TMP}/decoded_raw.txt" 2>/dev/null)
    check "수신기가 만든 파이프라인으로 합성 프레임 복원 (${n}/2)" "$([[ "${n}" -ge 1 ]] && echo 1 || echo 0)"
    grep -q -- "-f 403.500000 -a 2500000 -t 2 -h 12" "${TMP}/fake_args3.txt" && a=1 || a=0
    check "airspy_rx 가 받은 실제 인자 확인" "$a"
  fi
else
  echo "  (rs41_receiver_pi 없음)"
fi

echo
[[ ${fail} -eq 0 ]] && { echo "Airspy 파이프라인 시험 통과."; exit 0; } || { echo "실패: ${fail}"; exit 1; }
