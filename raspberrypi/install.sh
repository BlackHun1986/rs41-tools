#!/usr/bin/env bash
# Raspberry Pi 에 rs41_receiver_pi, rs41_web, rs41mod 을 설치합니다.
# 사용: sudo bash raspberrypi/install.sh [--enable] [--sdr rtlsdr|airspy|both]
#   --enable        서비스를 enable 만 하고, 설정 확인 전에는 start 하지 않습니다.
#   --sdr rtlsdr    (기본) RTL-SDR 도구(rtl-sdr, sox)를 설치합니다. 기존 동작과 같습니다.
#   --sdr airspy    Airspy R2 용 도구(apt 의 airspy 패키지 = airspy_rx, airspy_info)와 udev 규칙을 설치하고,
#                   새로 만드는 설정 파일에 sdr=airspy 를 넣습니다.
#   --sdr both      둘 다 설치 (설정 파일 기본값은 rtlsdr).
set -euo pipefail

ENABLE=0
SDR=rtlsdr
while [[ $# -gt 0 ]]; do
  case "$1" in
    --enable) ENABLE=1 ;;
    --sdr)
      shift
      SDR="${1:-}"
      ;;
    --sdr=*) SDR="${1#--sdr=}" ;;
    -h|--help)
      echo "사용: sudo bash $0 [--enable] [--sdr rtlsdr|airspy|both]"
      exit 0
      ;;
    *)
      echo "알 수 없는 옵션: $1  (사용: sudo bash $0 [--enable] [--sdr rtlsdr|airspy|both])"
      exit 2
      ;;
  esac
  shift
done
case "${SDR}" in
  rtlsdr|airspy|both) ;;
  *) echo "--sdr 은 rtlsdr, airspy, both 중 하나여야 합니다 (입력: '${SDR}')"; exit 2 ;;
esac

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
PKGS="build-essential cmake git pkg-config"
if [[ "${SDR}" != "airspy" ]]; then PKGS="${PKGS} rtl-sdr sox"; fi
if [[ "${SDR}" != "rtlsdr" ]]; then PKGS="${PKGS} airspy"; fi
# shellcheck disable=SC2086
apt-get install -y -qq ${PKGS} || apt-get install -y ${PKGS}

if [[ "${SDR}" != "rtlsdr" ]]; then
  echo "== Airspy 도구 확인 =="
  if command -v airspy_rx >/dev/null 2>&1; then
    echo "airspy_rx: $(command -v airspy_rx)"
  else
    echo "경고: airspy_rx 를 찾을 수 없습니다. apt 의 airspy 패키지를 설치하지 못했다면"
    echo "      https://github.com/airspy/airspyone_host 를 직접 빌드해 PATH 에 두세요."
  fi
  # libairspy0 패키지가 udev 규칙(60-libairspy0.rules: GROUP=plugdev, uaccess)을 설치합니다.
  # 없으면 같은 내용의 규칙을 직접 만듭니다 (Airspy USB ID 1d50:60a1).
  if ! ls /usr/lib/udev/rules.d/*airspy*.rules /lib/udev/rules.d/*airspy*.rules /etc/udev/rules.d/*airspy*.rules >/dev/null 2>&1; then
    cat > /etc/udev/rules.d/52-airspy.rules << 'UDEV'
SUBSYSTEM=="usb", ATTR{idVendor}=="1d50", ATTR{idProduct}=="60a1", SYMLINK+="airspy-%k", GROUP="plugdev", MODE="0660"
UDEV
    echo "작성: /etc/udev/rules.d/52-airspy.rules"
  fi
  udevadm control --reload-rules 2>/dev/null || true
  udevadm trigger --subsystem-match=usb --attr-match=idVendor=1d50 --attr-match=idProduct=60a1 2>/dev/null || true
  echo "참고: udev 규칙이 적용되려면 Airspy 를 한 번 뽑았다가 다시 꽂아 주세요."
fi

if [[ "${SDR}" != "airspy" ]]; then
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
mkdir -p /var/log/rs41-tools/ctl
chown rs41:rs41 /var/log/rs41-tools/ctl

CONF=/etc/rs41-tools/rs41_receiver.conf
if [[ ! -f "${CONF}" ]]; then
  install -m 0644 "${SCRIPT_DIR}/rs41_receiver.conf.example" "${CONF}"
  if [[ "${SDR}" == "airspy" ]]; then
    sed -i 's/^sdr=.*/sdr=airspy/' "${CONF}"
  fi
  echo "설정 파일 생성: ${CONF}  (주파수를 확인해 주세요; sdr=$(sed -n 's/^sdr=//p' "${CONF}" | head -1))"
else
  echo "기존 설정 유지: ${CONF}"
  if [[ "${SDR}" != "rtlsdr" ]]; then
    echo "  → Airspy 를 쓰려면 ${CONF} 에 sdr=airspy 를 넣으세요."
  fi
fi

# 웹 뷰어의 "이 주파수로 수신" 이 freq= 를 저장할 수 있도록, 수신 데몬(rs41)이 설정 파일에 쓸 수 있게 한다.
chgrp rs41 "${CONF}" && chmod 0664 "${CONF}" || true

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
Airspy 확인:  airspy_info   (Airspy R2 의 시리얼/펌웨어가 보이면 정상)

MSG
