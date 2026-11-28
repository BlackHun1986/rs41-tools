#!/usr/bin/env bash
# 시험용 가짜 airspy_rx (스캐너 시험용). 호출을 $FAKE_ARGS_FILE 에 기록한다 (START/STOP 순서 확인용).
#  - -n 이 있으면 (rs41_scan 의 캡처): gen_wideband_iq 로 $FAKE_SIGNALS 신호가 든 광대역 IQ 를 정확히 n 샘플 낸다.
#  - -n 이 없으면 (수신 파이프라인): 0 샘플을 천천히 계속 낸다. SIGTERM 으로 끝난다.
#  - FAKE_FAIL=1 이면 장치 없음 오류로 종료. FAKE_GEN 에 gen_wideband_iq 경로.
now() { date +%s.%N; }
echo "START $(now) $*" >> "${FAKE_ARGS_FILE:-/dev/null}"
if [[ "${FAKE_FAIL:-0}" == "1" ]]; then
  echo "airspy_open() failed: AIRSPY_ERROR_NOT_FOUND (-5)" >&2
  echo "EXIT-FAIL $(now)" >> "${FAKE_ARGS_FILE:-/dev/null}"
  exit 1
fi
OPTIND=1
while getopts "r:ws:p:f:a:t:b:v:m:l:g:h:n:d" o; do
  case "$o" in
    f) got_f="$OPTARG" ;;
    a) got_a="$OPTARG" ;;
    n) got_n="$OPTARG" ;;
    t) got_t="$OPTARG" ;;
    \?) echo "unknown argument" >&2; exit 1 ;;
  esac
done
[[ -n "${got_f:-}" && -n "${got_a:-}" && "${got_t:-}" == "2" ]] || { echo "필수 인자 누락" >&2; exit 1; }
trap 'echo "STOP $(now) f=${got_f}" >> "${FAKE_ARGS_FILE:-/dev/null}"; exit 0' TERM INT
echo "Streaming at ${got_a} SPS" >&2
if [[ -n "${got_n:-}" ]]; then
  secs=$(awk -v n="$got_n" -v a="$got_a" 'BEGIN{printf "%.4f", n/a}')
  # shellcheck disable=SC2086
  "${FAKE_GEN}" --center "${got_f}" --rate "${got_a}" --seconds "${secs}" ${FAKE_SIGNALS:-}
  echo "DONE $(now) f=${got_f}" >> "${FAKE_ARGS_FILE:-/dev/null}"
else
  while true; do head -c 20000 /dev/zero; sleep 0.05; done
fi
