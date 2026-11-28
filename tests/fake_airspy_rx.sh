#!/usr/bin/env bash
# 시험용 가짜 airspy_rx: 인자를 검증/기록하고 $FAKE_IQ 파일(int16 IQ)을 stdout 으로 낸다.
# 실제 airspy_rx 처럼 stderr 에 "Streaming at ..." 를 찍는다. FAKE_FAIL=1 이면 장치 없음 오류로 종료.
echo "$*" >> "${FAKE_ARGS_FILE:-/dev/null}"
if [[ "${FAKE_FAIL:-0}" == "1" ]]; then
  echo "airspy_open() failed: AIRSPY_ERROR_NOT_FOUND (-5)" >&2
  exit 1
fi
# 실제 airspy_rx 의 getopt 문자열과 같은 것만 허용 (airspy_rx.c: "r:ws:p:f:a:t:b:v:m:l:g:h:n:d")
OPTIND=1
while getopts "r:ws:p:f:a:t:b:v:m:l:g:h:n:d" o; do
  case "$o" in
    r) [[ "$OPTARG" == "-" ]] && got_r=1 ;;
    f) got_f="$OPTARG" ;;
    a) got_a="$OPTARG" ;;
    t) got_t="$OPTARG" ;;
    \?) echo "unknown argument" >&2; exit 1 ;;
  esac
done
[[ -n "${got_r:-}" && -n "${got_f:-}" && -n "${got_a:-}" && "${got_t:-}" == "2" ]] || { echo "필수 인자 누락" >&2; exit 1; }
echo "Streaming at 2.500 MSPS" >&2
cat "${FAKE_IQ}"
sleep "${FAKE_LINGER:-0}"
