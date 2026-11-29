#!/usr/bin/env bash
# rs1729/RS 의 다른 모델 디코더를 빌드해 /usr/local/bin 에 설치한다 (T-16 다중 모델 스캐너).
#   m10mod   (Meteomodem M10)       demod/mod/m10mod.c
#   m20mod   (Meteomodem M20)       demod/mod/mXXmod.c  (이름만 m20mod 로 설치)
#   imet54mod (InterMet iMet-54)    demod/mod/imet54mod.c
#   imet4iq  (InterMet iMet-4)      imet/imet4iq.c
# rs41mod 는 건드리지 않는다. 사용: sudo ./build_rs1729_decoders.sh [/usr/local/src/rs1729-RS]
set -euo pipefail
SRC="${1:-/usr/local/src/rs1729-RS}"
[ -d "$SRC/demod/mod" ] || { echo "rs1729 소스가 없습니다: $SRC (git clone https://github.com/rs1729/RS.git $SRC)"; exit 1; }
cd "$SRC/demod/mod"
make m10mod mXXmod imet54mod
gcc -O3 "$SRC/imet/imet4iq.c" -lm -o "$SRC/imet/imet4iq"
install -m 755 m10mod /usr/local/bin/m10mod
install -m 755 mXXmod /usr/local/bin/m20mod
install -m 755 imet54mod /usr/local/bin/imet54mod
install -m 755 "$SRC/imet/imet4iq" /usr/local/bin/imet4iq
ls -la /usr/local/bin/m10mod /usr/local/bin/m20mod /usr/local/bin/imet54mod /usr/local/bin/imet4iq
