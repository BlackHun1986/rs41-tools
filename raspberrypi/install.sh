#!/usr/bin/env bash
# Raspberry Pi 에 rs41_receiver_pi, rs41_web, rs41mod 을 설치합니다.
# 사용: sudo bash raspberrypi/install.sh [--enable]
#   --enable  을 주면 서비스를 enable 만 하고, 설정 확인 전에는 start 하지 않습니다.
set -euo pipefail

ENABLE=0
for a in "$@"; do
  case "$a" in
    --enable) ENABLE=1 ;;
    -h|--help)
      echo "사용: sudo bash $0 [--enable]"
      exit 0
      ;;
  esac
done

if [[ "${EUID}" -ne 0 ]]; then
  echo "root 로 실행해 주세요: sudo bash $0"
  exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
PREFIX="${PREFIX:-/usr/local}"

echo "== 패키지 설치 =="
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq build-essential cmake git rtl-sdr sox pkg-config || \
  apt-get install -y build-essential cmake git rtl-sdr sox pkg-config

echo "== RTL-SDR 커널 드라이버 블랙리스트 =="
BLACKLIST=/etc/modprobe.d/rtl-sdr-blacklist.conf
if [[ ! -f "${BLACKLIST}" ]]; then
  cat > "${BLACKLIST}" << 'BL'
# rtl-sdr 가 커널 DVB 드라이버 대신 사용되도록 합니다.
blacklist dvb_usb_rtl28xxu
blacklist dvb_usb_rtl2832u
blacklist rtl2832
blacklist rtl2830
blacklist dvb_usb_v2
BL
  echo "작성: ${BLACKLIST}"
  rmmod dvb_usb_rtl28xxu rtl2832 dvb_usb_v2 2>/dev/null || true
else
  echo "이미 있음: ${BLACKLIST}"
fi

echo "== rs41mod (rs1729/RS) 빌드 =="
RS_SRC="${RS_SRC:-/usr/local/src/rs1729-RS}"
if [[ ! -d "${RS_SRC}/.git" ]]; then
  mkdir -p "$(dirname "${RS_SRC}")"
  git clone --depth 1 https://github.com/rs1729/RS.git "${RS_SRC}"
else
  git -C "${RS_SRC}" pull --ff-only || true
fi
make_dir="${RS_SRC}/demod/mod"
(
  cd "${make_dir}"
  gcc -O2 -c demod_mod.c
  gcc -O2 -c bch_ecc_mod.c
  gcc -O2 rs41mod.c demod_mod.o bch_ecc_mod.o -lm -o rs41mod
)
install -m 0755 "${make_dir}/rs41mod" "${PREFIX}/bin/rs41mod"
echo "설치: ${PREFIX}/bin/rs41mod"

echo "== rs41-tools 빌드 =="
BUILD="${ROOT}/build-pi"
cmake -S "${ROOT}" -B "${BUILD}" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="${PREFIX}"
cmake --build "${BUILD}" -j"$(nproc 2>/dev/null || echo 2)"
cmake --install "${BUILD}"

echo "== 사용자/디렉터리 =="
if ! getent passwd rs41 >/dev/null; then
  adduser --system --group --home /var/lib/rs41 --no-create-home --disabled-password --gecos "RS41 receiver" rs41
fi
# USB RTL-SDR 접근
if getent group plugdev >/dev/null; then
  usermod -aG plugdev rs41 || true
fi
mkdir -p /var/log/rs41-tools /etc/rs41-tools
chown -R rs41:rs41 /var/log/rs41-tools
chmod 0755 /var/log/rs41-tools

CONF=/etc/rs41-tools/rs41_receiver.conf
if [[ ! -f "${CONF}" ]]; then
  install -m 0644 "${SCRIPT_DIR}/rs41_receiver.conf.example" "${CONF}"
  echo "설정 파일 생성: ${CONF}  (주파수를 확인해 주세요)"
else
  echo "기존 설정 유지: ${CONF}"
fi

echo "== systemd 유닛 =="
install -m 0644 "${SCRIPT_DIR}/rs41-receiver.service" /etc/systemd/system/rs41-receiver.service
install -m 0644 "${SCRIPT_DIR}/rs41-web.service" /etc/systemd/system/rs41-web.service
systemctl daemon-reload

if [[ "${ENABLE}" -eq 1 ]]; then
  systemctl enable rs41-receiver.service rs41-web.service
  echo "서비스를 enable 했습니다. 주파수 확인 후 시작:"
else
  echo "서비스 파일만 설치했습니다. 사용하려면:"
fi
cat << 'MSG'

  sudo nano /etc/rs41-tools/rs41_receiver.conf   # freq= 확인
  sudo systemctl enable --now rs41-receiver rs41-web
  sudo systemctl status rs41-receiver rs41-web
  journalctl -u rs41-receiver -f
  journalctl -u rs41-web -f

웹 뷰어: 같은 유선 LAN 의 PC 브라우저에서
  http://<파이IP>:8080
  또는 http://raspberrypi.local:8080

IP 확인: hostname -I
RTL-SDR 확인: rtl_test -t

MSG
