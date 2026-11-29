# rs41-tools

Vaisala **RS41** 라디오존데 로그 분석기와 RTL-SDR 수신 래퍼입니다. C++17 로 작성되었고, 무거운 외부 라이브러리 없이 빌드됩니다(표준 라이브러리만 사용).

| 프로그램 | 역할 |
| --- | --- |
| `rs41_analyzer` | auto_rx / 일반 CSV 를 읽어 요약 출력, 고도-온도·고도-습도 프로파일과 XDATA 변환값 그래프(SVG) 저장, XDATA 덤프 |
| `rs41_receiver` | `rtl_fm` + (선택 `sox`) + `rs41mod` 파이프라인을 실행해 실시간 디코딩. 결과를 분석기가 읽는 CSV 로 저장 |
| `rs41_receiver_pi` | 라즈베리파이 데몬: IQ 기본, 설정 파일, 일별 CSV, 주파수 스캔, UDP, GPIO LED. SDR 은 RTL-SDR(기본) 또는 **Airspy R2** (`sdr=airspy`) |
| `rs41_iqdec` | Airspy 의 광대역 IQ(2.5/10 MSPS)를 `rs41mod` 가 받는 약 48 kHz IQ 로 낮추는 데시메이터 (`airspy_rx` 와 `rs41mod` 사이) |
| `rs41_scan` | 400–406 MHz 스펙트럼 스캐너: Airspy 를 10 MSPS 로 잠깐 캡처해 평균 FFT 와 신호(피크) 목록을 JSON 한 줄로 출력. 웹 뷰어의 “스펙트럼 스캐너”가 `rs41_receiver_pi` 를 통해 호출 |
| `rs41_web` | 파이에서 돌아가는 웹 뷰어. 같은 LAN 의 PC 브라우저에서 `http://<파이IP>:8080` |

두 프로그램은 **같은 auto_rx CSV 형식**으로 연결됩니다. 수신기가 쓴 CSV 를 분석기에 그대로 넣으면 됩니다.

> 이 저장소의 `samples/` 데이터는 모두 **합성(SYNTHETIC)** 이며 실제 비행이 아닙니다.

## 요구 사항

- C++17 컴파일러: GCC 9+, Clang 10+, MSVC 2019+(Visual Studio 2019/2022), 또는 MinGW-w64
- CMake 3.10+
- 분석기: 추가 의존성 없음 (그래프는 SVG 로 직접 기록). 선택적으로 [gnuplot](http://www.gnuplot.info/) (`--gnuplot`)
- 수신기(실시간):
  - [rtl-sdr](https://osmocom.org/projects/rtl-sdr/wiki) (`rtl_fm`)
  - [SoX](https://sox.sourceforge.net/) (FM 파이프라인; 없으면 `--iq` 로 전환)
  - (Airspy R2 를 쓸 때) `airspy_rx` — Debian/Raspberry Pi OS 의 `airspy` 패키지. RTL-SDR 은 필요 없습니다.
  - [rs1729/RS](https://github.com/rs1729/RS) 의 `rs41mod` (디코더). 이 도구는 RS41 디코더를 직접 구현하지 않습니다.

## 빌드

### Linux

```bash
sudo apt install build-essential cmake
# (선택) SVG→PNG, gnuplot
sudo apt install librsvg2-bin gnuplot

git clone https://github.com/BlackHun1986/rs41-tools.git
cd rs41-tools
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
# 실행 파일: build/rs41_analyzer , build/rs41_receiver , build/rs41_receiver_pi , build/rs41_web
```

### Windows — Visual Studio (MSVC)

1. [Visual Studio 2022](https://visualstudio.microsoft.com/) 에서 "C++를 사용한 데스크톱 개발" 워크로드를 설치합니다.
2. "x64 Native Tools Command Prompt for VS 2022" 를 엽니다.

```bat
git clone https://github.com/BlackHun1986/rs41-tools.git
cd rs41-tools
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
REM 실행 파일: build/Release/rs41_analyzer.exe , build/Release/rs41_receiver.exe
```

Visual Studio 2019 는 생성기 이름만 `Visual Studio 16 2019` 로 바꾸면 됩니다.

### Windows — MinGW-w64 / MSYS2

[MSYS2](https://www.msys2.org/) 설치 후 MINGW64 터미널에서:

```bash
pacman -S --needed mingw-w64-x86_64-gcc mingw-w64-x86_64-cmake mingw-w64-x86_64-ninja
git clone https://github.com/BlackHun1986/rs41-tools.git
cd rs41-tools
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

## 수신 도구 설치 (실시간 수신을 쓸 때)

### rtl-sdr, sox

- **Linux:** `sudo apt install rtl-sdr sox`
- **Windows:** [rtl-sdr 배포 바이너리](https://github.com/osmocom/rtl-sdr) 또는 RTL-SDR Blog 패키지의 `rtl_fm.exe` 를 PATH 에 넣습니다. SoX 는 [공식 빌드](https://sox.sourceforge.net/) 또는 `pacman -S sox` (MSYS2) 입니다.

장치 인식 확인: `rtl_test -t`

### rs41mod 빌드 (rs1729/RS)

Linux 또는 MSYS2/MinGW, WSL:

```bash
git clone https://github.com/rs1729/RS.git
cd RS/demod/mod
gcc -c demod_mod.c
gcc -c bch_ecc_mod.c
gcc rs41mod.c demod_mod.o bch_ecc_mod.o -lm -o rs41mod
# Linux 예: sudo cp rs41mod /usr/local/bin/
```

컴파일 방법은 [demod/mod/README.md](https://github.com/rs1729/RS/blob/master/demod/mod/README.md) 와 동일합니다.

## 사용법

### 분석기

```bash
# 기본: 요약 출력 + <입력>_profile.svg 저장
./rs41_analyzer samples/sample_autorx.csv

# 출력 경로, 터미널 ASCII 그래프, 상승/하강 색 구분 끄기
./rs41_analyzer samples/sample_generic.csv -o output/profile.svg --show --no-split

# XDATA 프레임별 덤프 (시각, 고도, 기기 ID, 원시 헥스, 변환 열)
./rs41_analyzer samples/sample_autorx.csv --xdata output/xdata_dump.csv

# XDATA 변환값 그래프(*_xdata.svg)는 기본 생성. ASCII 로 한 필드를 보려면:
./rs41_analyzer samples/sample_eg_flight.csv -o output/profile.svg --xdata-field battery_v

# gnuplot 이 있으면 PNG 도 추가 생성
./rs41_analyzer samples/sample_autorx.csv --gnuplot -o output/profile.svg
```

지원하는 CSV:

- **auto_rx** (`projecthorus/radiosonde_auto_rx` 의 `logger.py` `LOG_HEADER`):
  `timestamp,serial,frame,lat,lon,alt,vel_v,vel_h,heading,temp,humidity,pressure,type,freq_mhz,snr,f_error_hz,sats,batt_v,burst_timer,aux_data`
  헤더가 없어도 됩니다. 구형 19열(pressure 없음)도 인식합니다.
- **일반 CSV:** 열 이름으로 감지합니다. 예: `alt`/`altitude`/`height`/`gpsalt`, `temp`/`temperature`/`t`, `humidity`/`rh`/`hum`, `pressure`, `time`/`timestamp`.
- 결측과 센티널(`-273` 온도, `-1` 습도/기압, `-99` SNR 등)은 그래프·통계에서 제외하고, 시간이 있으면 시간순으로 정렬합니다.

### 수신기

```bash
# 실시간 (기본: auto_rx 와 같은 FM + sox 파이프라인)
./rs41_receiver --freq 403.5 --csv flight.csv

# IQ 파이프라인 (sox 불필요, 약신호에 유리 — rs1729 권장)
./rs41_receiver --freq 401.5 --iq --ppm 1 --gain 40 --csv flight.csv

# 녹음된 WAV 디코딩
./rs41_receiver --file capture.wav --csv decoded.csv

# 명령만 확인 (하드웨어 없이)
./rs41_receiver --freq 403.5 --iq --dry-run

# rs41mod JSON 줄을 파싱해 CSV 로 (테스트 / 오프라인)
./rs41_receiver --json-file samples/sample_rs41mod.jsonl --csv output/from_json.csv
```

주파수는 **400–406 MHz** 만 받습니다 (`403.5`, `403.5MHz`, `403500000` 등).

기본 디코더 인자는 `rs41mod --ptu2 --json` 입니다. `--json` 은 rs41mod 소스에서 Reed-Solomon(`ecc=2`) 과 CRC 검사도 함께 켭니다. auto_rx 의 `--jsnsubfrm1` 은 `--jsnsubfrm` 옵션으로 추가할 수 있습니다.

`rtl_fm` / `sox` / `rs41mod` 가 없으면 설치 방법을 안내하고 종료합니다. 디코더가 없을 때 완전한 RS41 디코더를 대신 구현하지는 않습니다.

Ctrl+C 로 자식 프로세스(`rtl_fm`, `sox`, `rs41mod`)를 정리합니다.

### 두 프로그램의 연결

```
RTL-SDR → rs41_receiver --csv flight.csv → rs41_analyzer flight.csv
```

수신기가 쓰는 CSV 헤더는 auto_rx 와 같고, 맨 뒤에 선택 열 `xdata_ids` 를 붙입니다. 분석기는 이 열이 없어도 `aux_data` 에서 기기 ID 를 뽑습니다.

## XDATA (보조 센서, AUX)

RS41 은 프레임의 **0x7E AUX 블록**(위치 0x12B, 가변 길이 + CRC16)으로 오존존데 등 보조 센서 데이터를 실을 수 있습니다.

`rs41mod`(rs1729/RS `demod/mod/rs41mod.c`) 동작:

- 0x7E 블록의 페이로드를 ASCII 헥스 문자열로 모읍니다.
- 블록이 여러 개이면 `#` 로 이어 붙입니다. 예: `01010349FDC54296#050108CA186A0750B637`
- `--json` 출력의 `"aux"` 필드가 이 문자열입니다. (`-vx` / `--aux` 는 터미널에 디코드 요약을 인쇄)
- 첫 1바이트(헥스 2자리)가 **기기(instrument) ID** 입니다.

이 도구는 `aux`/`aux_data` 에서 원시 헥스와 기기 ID 를 추출합니다.

- 수신기: 실시간 줄에 `XDATA [0x01 EN-SCI ECC Ozonesonde raw=...]` 형태로 표시하고, CSV `aux_data`(auto_rx 호환)와 `xdata_ids`(예: `0x01,0x05`)에 기록합니다.
- 분석기: 요약에 XDATA 가 있는 프레임 수, 본 기기 ID, 원시 값 예시를 넣고, `--xdata` 로 프레임별 덤프(시각, 고도, ID, 원시 헥스)를 저장합니다.

알려진 ID 이름(식별만, NOAA XDATA Allocation / SondeHub / rs41mod 주석 기준):

| ID | 기기 |
| --- | --- |
| 0x01–0x03, 0x06–0x07 | EN-SCI ECC Ozonesonde |
| 0x04 | Wendell OIF411 |
| 0x05 | Vaisala OIF411 |
| 0x08 | CFH (Cryogenic Frost Point Hygrometer) |
| 0x4C | EG Radiosonde (내장 변환기) |

**XDATA 는 그 프레임에 실제로 실려 온 것만 기록합니다.** (예전 수신기는 XDATA 가 빠진 프레임에 직전 XDATA 를 이어 써서, EG 가 멈춰도 마지막 값이 몇 시간씩 평평하게 남았습니다.) 그렇게 기록된 옛 CSV 는 그대로 두고, 뷰어가 같은 슬롯에서 직전과 헥스(카운트 포함)가 똑같은 EG 패킷을 반복으로 보고 그래프에서 뺍니다 (프레임 표에 “반복·제외”, EG 탭에 제외한 행 수). 시간 그래프는 30초보다 긴 빈틈을 선으로 잇지 않습니다.

### EG Radiosonde (기기 ID 0x4C, `4C01...`)

내장 `EgXdataDecoder` 가 이 ID 를 변환합니다. 입력은 `xdata=4C01` + 본문 20헥스이거나, 접두사 없는 `4C01...` 입니다(대소문자 무시).

본문 배치(`phy_uart_parser.c` 의 `send_EG_Data()`, 참조표 `samples/eg_xdata_4C01_reference.csv`). 모듈 3세트 합성 로그는 `samples/sample_eg3_flight.csv` 입니다:

| 필드 | 헥스 자리 | 변환 |
| --- | --- | --- |
| `d_cnt` (count) | 1 | 헥스 한 자리 |
| battery (V) | 3 | uint12 / 100  (예: `00C` → 0.12) |
| internal_temp (°C) | 4 | int16 signed / 100  (예: `CD67` → -129.53) |
| voltage (V) | 6 | int24 signed × 2.5 / 2²³  (가스 센서 전압, raw_adc. 예: `E0D1E9` → -0.608985) |
| gas_ppb | (계산) | `(-voltage_V - 0.825) × 30000` (가스 농도 ppb, 음수도 그대로) |
| sensor_temp (°C) | 4 | int16 signed / 100. **센서 보드 온도**이지 습도가 아닙니다 |
| reserved | 2 | 원시 헥스 |

수신기 실시간 줄에 변환값이 나오고, CSV 에는 레거시 열 `eg_count,eg_battery_v,eg_internal_temp_c,eg_voltage_v,eg_sensor_temp_c`(1번 모듈, 없으면 첫 모듈)와 모듈별 열 `eg1_*` / `eg2_*` / `eg3_*` 가 붙습니다. 분석기 요약에는 각 변환 필드의 최소/최대가 나옵니다.

여러 EG 모듈을 데이지체인으로 붙이면 rs41mod 는 `aux`/`# xdata =` 에 블록을 `#` 로 이어 줍니다(예: `4C01…#4C02…#4C03…`). 두 번째 바이트가 기기 번호입니다(`4C01`/`4C02`/`4C03` → 모듈 1/2/3). 번호가 모두 같거나 범위를 벗어나면 등장 순서대로 1/2/3 에 넣습니다. 웹 뷰어는 상단 탭 **기본 / EG 1 / EG 2 / EG 3 / 전체 EG / 스캐너** 로 나눠 보여 줍니다.

XDATA 그래프는 기본으로 만들어집니다(변환값이 있는 경우). 제목은 **XDATA (변환값)** 이며, 변환기가 내놓은 각 숫자 필드(배터리, 내부 온도, 전압, 센서 온도)를 **고도**와 **시간**에 대해 다중 패널 SVG(`*_xdata.svg`)로 저장합니다. `--xdata-field battery_v` 처럼 필드 이름을 주면 터미널 ASCII 그래프도 그립니다. `--no-xdata-plot` 으로 SVG 를 끌 수 있습니다. 변환기가 없는 기기 ID 는 `--raw-xdata-plot` 으로 원시 바이트 폴백 그래프를 넣을 수 있고, 변환값이 전혀 없으면 이 폴백이 기본으로 쓰입니다.

웹 뷰어에는 XDATA 그래프 영역이 있습니다. 필드를 고르고 고도/시간 축을 바꾸며, 여러 필드를 작은 그래프 여러 개로 보거나 겹쳐 그릴 수 있습니다. 실시간 갱신(SSE/폴링)을 따릅니다. 최신 블록 텍스트 패널에도 같은 변환이 표시됩니다.

단위 시험:

```bash
./build/test_eg_xdata samples/eg_xdata_4C01_reference.csv
```

### 다른 기기 변환기를 추가하는 방법

0x4C 이외의 ID 는 기본이 `RawHexDecoder`(원시 헥스)입니다. 아래 인터페이스로 추가합니다.

### 변환기를 추가하는 방법

1. `src/xdata.hpp` 의 `rs41::XdataDecoder` 를 상속합니다.
2. `instrument_id()`, `name()`, `decode(const std::string& hex_block)` 를 구현합니다. `hex_block` 은 ID 바이트를 포함한 한 블록의 헥스입니다.
   그래프·웹 선택기에 쓰려면 `field_defs()`(이름·단위)와 `fields(hex)`(숫자 값)도 구현합니다. 등록만 하면 분석기/웹이 자동으로 그립니다.
3. 프로그램 시작 시 `rs41::register_xdata_decoder(...)` 로 등록합니다.
4. 새 `.cpp` 를 만들었으면 `CMakeLists.txt` 의 `rs41_analyzer` / `rs41_receiver` 소스 목록에 추가합니다.

예시(등록하지 말 것 — 공식을 채운 뒤에 사용):

```cpp
#include "xdata.hpp"

class EccOzonesondeDecoder : public rs41::XdataDecoder {
public:
    uint8_t instrument_id() const override { return 0x01; }
    const char* name() const override { return "EN-SCI ECC Ozonesonde"; }
    std::string decode(const std::string& hex) const override {
        // 예: ID(2) + 번호(2) + Icell(4) + Tpump(4) + Ipump(2) + Vbat(2)
        // 변환 공식은 사용자가 채움 (TBD)
        return {};
    }
};

// main() 앞 또는 전용 .cpp 의 정적 초기화
static const bool kReg = [] {
    rs41::register_xdata_decoder(std::make_unique<EccOzonesondeDecoder>());
    return true;
}();
```

등록되지 않은 ID 는 자동으로 `RawHexDecoder` 가 처리합니다.


## 라즈베리파이

Pi 3/4/5, Raspberry Pi OS 64비트(권장) 또는 32비트에서 `rs41_receiver_pi` 와 `rs41_web` 을 헤드리스로 돌릴 수 있습니다. 기본 수신은 sox 없는 **IQ 파이프라인**(`rtl_fm -M raw -F9 -s 48k`)이라 CPU 부담이 적습니다.

### 하드웨어

- Raspberry Pi 3/4/5 + Raspberry Pi OS
- RTL-SDR 동글 (USB) **또는 Airspy R2** (아래 [Airspy R2](#airspy-r2) 절)
- 400–406 MHz 용 안테나
- 유선 이더넷 (PC 와 공유기, 또는 PC 와 직접 케이블)

### 설치

파이에서:

```bash
sudo apt update
sudo apt install git
git clone https://github.com/BlackHun1986/rs41-tools.git
cd rs41-tools
sudo bash raspberrypi/install.sh --enable
sudo nano /etc/rs41-tools/rs41_receiver.conf   # freq= 를 실제 주파수에 맞게
sudo systemctl start rs41-receiver rs41-web
```

스크립트가 하는 일: `build-essential cmake git rtl-sdr sox` 설치(Airspy 는 `--sdr airspy`, 아래 절), DVB 커널 드라이버 블랙리스트, `rs1729/RS` 에서 `rs41mod` 빌드, 이 저장소 빌드/설치, `rs41` 시스템 사용자, systemd 유닛.

### Airspy R2

RTL-SDR 대신 **Airspy R2** 로 받을 수 있습니다 (기본값은 계속 RTL-SDR 이라 기존 설정은 그대로 동작합니다).

> **Airspy HF+ 계열(HF+ Discovery, HF+ Dual 등)은 쓸 수 없습니다.** HF+ 는 HF(~31 MHz)와 VHF(60–260 MHz)만 받고, RS41 의 400–406 MHz 는 범위 밖입니다.
> R2 는 24–1700 MHz 를 받으므로 400 MHz 대를 받을 수 있습니다. (Airspy Mini 는 샘플율이 달라서 이번 버전에서는 지원 값에 넣지 않았습니다.)

**동작 방식**

```
airspy_rx -r - -f 403.5 -a 2500000 -t 2 -h 12   # int16 IQ, 2.5 MSPS, 표준출력
  | rs41_iqdec --in-rate 2500000 …               # 이동/ppm 보정 + FIR 데시메이션 → 약 48 kHz float32 IQ
  | rs41mod --ptu2 --json --IQ 0.0 --lpIQ - 48077 32
```

`rs41_iqdec` 는 이 저장소에 들어 있는 작은 C++ 도구입니다 (외부 DSP 도구 불필요). 2.5 MSPS 는 52 : 1(= 13×4), 10 MSPS 는 208 : 1(= 52×4)로 낮추고, 그래서 출력율은 정확히 48000 이 아니라 48076.92 Hz 입니다. `rs41mod` 에는 샘플율 `48077` 을 알려 줍니다. `airspy_rx` 는 stderr 로 1초마다 `Streaming at …` 를 찍기 때문에, `rs41_iqdec` 가 `airspy_rx` 를 직접 실행하면서 그 줄만 걸러 내고 **오류(예: 장치 없음)는 그대로 journal 에 전달**합니다.

**설치 (파이)**

```bash
git clone https://github.com/BlackHun1986/rs41-tools.git
cd rs41-tools
sudo bash raspberrypi/install.sh --sdr airspy --enable   # airspy 패키지 + udev 규칙 + 설정 파일에 sdr=airspy
airspy_info                                              # R2 를 꽂고, 시리얼/펌웨어가 보이면 정상
sudo nano /etc/rs41-tools/rs41_receiver.conf             # freq= 를 실제 주파수에 맞게
sudo systemctl start rs41-receiver rs41-web
journalctl -u rs41-receiver -f
```

- `--sdr airspy` 는 RTL-SDR 도구/DVB 블랙리스트를 건너뜁니다. 둘 다 쓰려면 `--sdr both`.
- Debian/Raspberry Pi OS 의 `libairspy0` 패키지가 udev 규칙(`60-libairspy0.rules`: USB `1d50:60a1`, 그룹 `plugdev`)을 설치합니다. 규칙이 없으면 스크립트가 `/etc/udev/rules.d/52-airspy.rules` 를 만들고, `rs41` 사용자는 `plugdev` 그룹입니다. **규칙 적용을 위해 R2 를 한 번 뽑았다 다시 꽂으세요.**
- 이미 설치했고 설정 파일이 있다면 `sdr=airspy` 한 줄만 넣으면 됩니다 (`install.sh` 가 기존 설정은 덮어쓰지 않습니다).

**설정 (`/etc/rs41-tools/rs41_receiver.conf`)**

```ini
freq=403.5
sdr=airspy

# 아래는 모두 기본값입니다. 바꿀 때만 쓰세요.
airspy_rate=2500000            # 2500000 (권장) 또는 10000000
airspy_gain_mode=sensitivity   # sensitivity | linearity | manual
airspy_gain=12                 # 0..21 (sensitivity/linearity)
# manual 일 때: airspy_lna=0..14  airspy_mixer=0..15  airspy_vga=0..15
ppm=0                          # Airspy R2 는 0.5 ppm 클럭이라 보통 0
airspy_bias_tee=0              # 켜기 전에 아래 주의 참고
# airspy_serial=0x…            # 여러 대일 때 선택, 바이어스 티를 켤 때는 필수
```

명령줄로 쓰려면:

```bash
rs41_receiver_pi --freq 403.5 --sdr airspy --output-dir /tmp/rs41 --dry-run   # 실행될 파이프라인만 출력
rs41_receiver_pi --freq 403.5 --sdr airspy --airspy-gain-mode linearity --airspy-gain 10
```

옵션: `--sdr`, `--airspy-rate`, `--airspy-gain-mode`, `--airspy-gain`, `--airspy-lna/--airspy-mixer/--airspy-vga`, `--airspy-bias-tee`, `--airspy-serial`, `--airspy-rx`, `--iqdec`. CLI 가 설정 파일보다 우선합니다. `--ppm` 은 Airspy 에서는 `rs41_iqdec` 가 소프트웨어로 보정합니다(`airspy_rx` 에 ppm 옵션이 없음). 양수는 “SDR 클럭이 빠름”입니다.

**알아 둘 점**

- **샘플율**: 제조사는 2.5 MSPS 를 "실험적, 저전력 장치(라즈베리파이 등)용" 으로 안내하고, 10 MSPS 가 표준입니다. 파이에서는 CPU 부담 때문에 기본을 2.5 MSPS 로 했습니다. 파이 4/5 에서 문제가 없으면 `airspy_rate=10000000` 도 시험해 볼 수 있습니다.
- **이득**: 기본 `sensitivity 12` 는 출발점일 뿐입니다. 발사 지점 근처처럼 신호가 아주 강하거나 FM 방송 등 강한 신호에 과부하가 걸리면 `linearity` 로 바꾸거나 값을 낮추고, 멀리 있는 존데가 약하면 올려 보세요.
- **바이어스 티**: 안테나 SMA 에 DC 전원을 실어 보내 LNA 에 전원을 공급하는 기능입니다. 기본은 **꺼짐**이며, DC 단락이 되는 안테나에 켜면 위험합니다. `airspy_rx` 는 `-b` 를 주면 내부적으로 시리얼 번호로 장치를 열기 때문에(`-s` 없이는 열기 실패), 설정에서 `airspy_bias_tee=1` 을 쓰려면 `airspy_serial` 이 반드시 필요합니다 (없으면 시작 전에 오류로 알려 줍니다).
- **주파수 스캔**: `scan=` 을 쓰면 주파수를 바꿀 때마다 `airspy_rx` 를 다시 시작합니다(장치를 다시 여는 시간이 듭니다).
- 위 파이프라인은 합성 신호와 가짜 `airspy_rx` 로만 시험했고, **실제 Airspy R2 하드웨어에서는 아직 검증되지 않았습니다** (아래 [시험](#시험)).

### 서비스

```bash
sudo systemctl enable --now rs41-receiver rs41-web
sudo systemctl status rs41-receiver rs41-web
journalctl -u rs41-receiver -f
journalctl -u rs41-web -f
```

CSV 와 로그는 `/var/log/rs41-tools/` 에 일별로 `SERIAL_YYYYMMDD.csv` 로 쌓입니다. GPIO LED(`gpio_led=`)는 `pinctrl` / `raspi-gpio` / `gpioset` / sysfs 가 있을 때만 쓰며, 없으면 그냥 건너뜁니다.

주파수 스캔 예 (`rs41_receiver.conf`):

```
scan=403.0,403.5,404.0
scan_dwell_s=20
lock_timeout_s=45
```

목록을 순회하다가 프레임이 나오면 잠그고, `lock_timeout_s` 동안 프레임이 없으면 스캔을 재개합니다.

PC 로 JSON 을 직접 보내고 싶으면 `udp_host` 를 PC 주소로 바꾸면 됩니다. 웹 뷰어만 쓸 때는 `127.0.0.1:50000` 으로 두는 것이 좋습니다.

교차 컴파일(개발 PC 에서 aarch64 바이너리):

```bash
sudo apt install g++-aarch64-linux-gnu
cmake -S . -B build-aarch64 -DCMAKE_TOOLCHAIN_FILE=raspberrypi/toolchain-aarch64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-aarch64 -j
```

### GPS 없이 받은 프레임 (실내 시험 등)

`rs41mod --json` 은 **GPS 위치·시각이 CRC 까지 맞을 때만** JSON 을 내보냅니다. 존데를 실내에 두면 센서값(온도·습도·배터리)은 복호돼도 GPS 가 잡히지 않아 JSON 이 하나도 나오지 않습니다. 그래서 수신기는 기본으로 rs41mod 에 `-vv` 를 붙이고, 텍스트 출력에서 프레임을 직접 복원합니다.

- 일련번호, 프레임 번호, 온도, 습도, 기압(있으면), 배터리 전압, 송신 주파수, 존데 종류, 버스트 타이머, XDATA(`# xdata =` 줄) 를 내보냅니다. `sats=0`, `gps_valid=false` 입니다.
- CSV 의 `lat`/`lon`/`alt` 는 비어 있습니다. 웹 뷰어는 상단에 주황색 **"GPS 수신 안 됨 (위성 0개)"** 안내와 `GPS 없음` 카드를 보여 주고, 온도·습도·배터리를 시간 축 그래프로 그립니다. GPS 가 잡히면 같은 자리에 녹색 **"GPS 수신 중 (위성 N개)"** 로 바뀌고 고도·위치 그래프가 채워집니다.
- GPS 가 잡힌 프레임은 JSON 을 쓰되, JSON 에 온도·습도·위성이 없으면(PTU 보정 전이나 해당 프레임 CRC 오류) 같은 프레임의 텍스트 줄(`T=`/`RH2=`/`sats:`)에서 채웁니다. 그래도 없으면 같은 존데의 직전 프레임 값을 잠시 이어 씁니다. CSV 와 `/api/status` 에 그대로 나갑니다.
- rs41mod 가 lat/lon 0, 시각 1980-01-06 (GPS 주 0) 인 JSON 을 내더라도 유효한 픽스로 보지 않습니다.
- GPS 가 잡힌 프레임의 JSON 은 한 번만 사용합니다(텍스트와 중복되지 않음). CRC 오류 프레임은 버립니다.
- 복호되는 프레임이 계속 들어오면 GPS 가 없어도 "잠금" 으로 봐서 파이프라인을 재시작하거나 스캔을 재개하지 않습니다.
- 끄려면 설정 파일에 `nogps_frames=0` (rs41mod 를 `-vv` 없이 실행하고 JSON 만 사용).
- 시험용 입력 `tests/data/nogps_rs41mod_vv.txt` 는 실제 RS41 (GPS 미수신, 실내) 을 `rs41mod -vv --json --ptu2` 로 받은 출력이고, `bash tests/test_nogps.sh` 가 이 파일과 조각난 출력 등을 확인합니다.

### 유선 LAN 에서 웹 뷰어 열기

1. 파이와 PC 를 **같은 공유기**에 이더넷으로 연결하거나, 교차/일반 기가비트 케이블로 **직접 연결**합니다.
2. 파이에서 IP 를 확인합니다: `hostname -I` 또는 `ip -4 addr`.
3. PC 브라우저에서 `http://<파이IP>:8080` 을 엽니다.
4. mDNS 가 되면 `http://raspberrypi.local:8080` 도 됩니다 (호스트 이름은 설정에 따라 다름).

고정 IP (선택):

- NetworkManager (최근 Raspberry Pi OS): `sudo nmcli connection modify "Wired connection 1" ipv4.addresses 192.168.1.50/24 ipv4.gateway 192.168.1.1 ipv4.method manual && sudo nmcli connection up "Wired connection 1"`
- dhcpcd (구버전): `/etc/dhcpcd.conf` 에 `interface eth0` / `static ip_address=192.168.1.50/24` / `static routers=192.168.1.1`

뷰어에는 **로그인/인증이 없습니다.** 방화면이나 공인 IP 에 포트를 열지 말고, 신뢰할 수 있는 로컬 유선망에서만 쓰세요. `web_bind=0.0.0.0` 이 기본이라 LAN 의 다른 기기도 접속할 수 있습니다.

웹에서 할 수 있는 것: 실시간 상태(일련번호, 주파수, 마지막 프레임, SNR, 위치/고도/PTU), 고도-온도·고도-습도·고도-시간 그래프, 오프라인 궤적 캔버스와 OpenStreetMap 링크, **XDATA 변환값 그래프**(필드 선택, 고도/시간, 작은 그래프 여러 개 또는 겹쳐 그리기, 실시간 갱신), XDATA 최신값 패널, 최근 프레임 표, 지난 CSV 선택, CSV 다운로드. 자동 새로고침은 SSE(+폴링 백업)입니다.

### 스펙트럼 스캐너 (웹 뷰어, Airspy 전용)

웹 뷰어 맨 위의 **스펙트럼 스캐너** 카드는 지금 400–406 MHz 에 어떤 신호가 있는지 보여 줍니다 (스펙트럼 선 그래프, 워터폴, 신호 표). 신호 옆의 **“이 주파수로 수신”** 버튼은 수신 주파수를 바꿉니다.

동작 방식 (Airspy 는 한 번에 한 프로세스만 열 수 있어서):

1. 웹은 Airspy 를 열지 않고, 제어 디렉터리(`control_dir`, 기본 `<output_dir>/ctl`)에 요청 파일만 씁니다.
2. SDR 을 쥐고 있는 `rs41_receiver_pi` 가 요청을 보고 수신 파이프라인을 **멈춘 뒤** `rs41_scan` 을 실행합니다.
3. `rs41_scan` 은 10 MSPS 로 중심 401.5, 404.5 MHz 를 차례로 0.5 초씩 캡처합니다 (한 번에 ±4 MHz 만 쓰므로 400–406 MHz 가 겹쳐서 덮이고, 각 캡처의 중심(DC) 스퍼 ±100 kHz 는 다른 캡처의 값으로 대체합니다). 4096점 Welch 평균 FFT (bin 2.44 kHz)로 합친 뒤, 중앙값을 잡음 바닥으로 보고 바닥 위 8 dB 이상이면서 주변보다 8 dB 이상 솟은 피크를 신호로 냅니다.
4. 끝나면 데몬이 **같은 주파수로 새 세션**을 시작합니다. 스캔 시간은 잠금(`lock_timeout_s`)/스캔 대기 타이머에 포함되지 않습니다 (세션이 새로 시작).

스캔은 수 초(보통 3–5초) 걸리고 그동안 수신이 멈춥니다. “연속 스캔”은 스캔 사이에 3초씩 수신을 재개하며 10분 뒤 자동으로 꺼집니다.

**스캔 이득은 수신 이득과 별개**입니다 (`spectrum_gain`, 기본 5, 웹에서 0–21 로 바꿀 수 있음). 강한 신호가 가까울 때 수신용 이득(예: 12)으로 보면 ADC 가 과부하되어 가짜 신호가 생길 수 있습니다. 결과에 클리핑이나 매우 강한 신호 경고가 나오면 이득을 낮추세요. `sdr=airspy` 에서만 동작합니다.

**주파수 변경**: 웹이 요청하면 데몬이 400–406 MHz 를 검증하고(1 kHz 단위로 반올림) 설정 파일의 `freq=` 를 고치고(`scan=` 목록이 있으면 주석 처리) 수신을 새 주파수로 다시 시작합니다 (서비스 재시작 불필요). 데몬 사용자(`rs41`)가 설정 파일에 쓸 수 있어야 저장됩니다: `install.sh` 가 `root:rs41 664` 로 맞춥니다. 쓸 수 없으면 현재 실행에만 적용하고 화면에 이유를 보여 줍니다.

설정 키 (모두 선택): `control_dir`, `spectrum_gain` (0–21), `spectrum_rate` (10000000 | 2500000), `spectrum_capture_s` (중심당 캡처 초, 기본 0.5), `spectrum_threshold_db` (기본 8), `spectrum_tool` (`rs41_scan` 경로).

`rs41_scan` 단독 실행 (수신 데몬을 먼저 멈춰야 합니다): `sudo systemctl stop rs41-receiver; rs41_scan --gain 5 --serial 0x... | python3 -m json.tool | head -40; sudo systemctl start rs41-receiver`

웹의 요청은 `X-Requested-With: rs41` 헤더가 있어야 처리됩니다 (다른 웹페이지가 LAN 에서 몰래 요청하는 것을 막는 최소 장치; 인증은 아닙니다).

#### 모델 판별 (RS41 / M10 / M20 / iMet-54 / iMet-4)

**1회 스캔**을 누르면 스펙트럼과 함께 피크마다 존데 모델을 판별해 그래프의 피크 위와 표의 **모델** 열에 표시합니다 (연속 스캔은 수신을 덜 끊도록 판별하지 않고 마지막 판별 결과를 ±10 kHz 안의 피크에 다시 씁니다).

- `rs41_scan` 이 중심당 캡처를 `spectrum_identify_s` (기본 2.5초, 프레임이 1초마다라 2–3개)로 늘려 IQ 를 메모리에 두고, 스펙트럼을 내자마자 끝납니다 → 수신은 곧바로 재개됩니다 (스캔 정지 시간이 약 4초 늘어남).
- 백그라운드(새 세션, nice 10)에서 피크마다 `rs41_iqdec` 와 같은 데시메이터로 채널을 잘라(RS41/iMet 48 kHz, M10/M20 96 kHz) `rs41mod`, `m10mod`, `m20mod`, `imet54mod`, `imet4iq` 에 각각 넣고, CRC/체크섬이 맞는 프레임(JSON 또는 `[OK]`, RS41 은 시리얼 줄)이 가장 많은 디코더를 그 피크의 모델로 `<control_dir>/scan_ident.json` 에 씁니다. 프레임이 하나도 없으면 “모델 미확인”.
- 표의 **“M10 로 수신”** 같은 버튼은 주파수와 함께 모델도 바꿉니다: 설정 파일에 `freq=` 와 `model=` 을 저장하고 해당 디코더로 수신합니다 (`airspy_rx → rs41_iqdec → m10mod --json ...`). 판별되지 않은 피크는 지금 모델 그대로 수신합니다. **RS41 이 기본**이며 `model=` 키가 없으면 rs41 입니다.
- CSV 는 존데마다 따로 생깁니다: `M10-xxx_날짜.csv`, `M20-xxx_...`, `IMET5-xxx_...`, iMet-4 는 시리얼을 보내지 않아 `IMET4-<주파수kHz>_...`. 뷰어 목록에 모델 이름이 같이 나오고 기본 값(위치/고도/온도/습도/기압이 있으면)과 지도는 같은 화면으로 봅니다.
- 디코더 설치: `sudo raspberrypi/build_rs1729_decoders.sh /usr/local/src/rs1729-RS` (m10mod, m20mod(=mXXmod.c), imet54mod, imet4iq).

## 비행 자동 감지와 EDT 파일

`rs41_web` 이 30초마다 바뀐 CSV 를 읽어 비행을 찾고, 비행마다 EDT 텍스트 파일을 CSV 옆(`output_dir`)에 `<serial>_<발사UTC YYYYMMDD_HHMMSS>.edt` 로 씁니다 (데이터 CSV 는 읽기만 함). 뷰어 왼쪽 **비행 EDT** 목록에서 내려받습니다 (`/api/edt`, `/api/download?file=...`, 인증 프록시 경유).

- **시작**: GPS 가 유효한 프레임만 세어, GPS 고도가 `flight_detect_frames` (기본 10) 프레임 연속으로 오르면 그 연속 구간의 첫 프레임(오르기 직전 프레임)을 발사로 봅니다.
- **끝**: 비행 중 고도가 N 프레임 연속으로 내려가면 그 시점(N 번째 하강 프레임)에서 끝 (`flight_end=peak` 이면 최고점). 아직 내려가지 않았으면 “기록 중” 으로 계속 갱신합니다.
- 위성 수가 0 인 프레임은 GPS 없음으로 봅니다 (실내에서 RS41 이 얼어붙은 옛 위치를 계속 보내는 경우가 있음).
- 발사 지점보다 `flight_min_ascent_m` (기본 100 m) 이상 오르지 않은 “비행” 은 버립니다 (실내 GPS 고도가 10번 연속 오르는 흔들림). 0 이면 끔.
- GPS 고도가 `flight_max_alt_m` (기본 50 km)보다 높으면 GPS 없음으로 봅니다.
- `flight_max_climb_ms` (기본 40 m/s)보다 빠른 상승은 세지 않습니다 (실내 RS41 GPS 가 혼자 초속 80 m 로 76 km 까지 “올라간” 기록이 실제로 있음).
- 비행 중 GPS 가 `flight_lost_s` (기본 600초) 넘게 끊기면 끊기기 직전에서 “신호 끊김” 으로 닫습니다.
- GPS 프레임 사이가 `flight_gap_s` (기본 60초)보다 벌어지면 연속 횟수를 다시 셉니다. GPS 없는 프레임도 비행 구간 안이면 EDT 에 넣고 위치/고도 칸은 `edt_missing` (기본 `-`).
- 형식은 Vaisala MW41 EDT 텍스트 내보내기를 본뜸: 머리말(`이름<탭>값`: 시리얼, 형식, 주파수, 발사 시각/위치, 최고 고도, 끝, 상태), 빈 줄, 열 이름 줄, 단위 줄, 데이터. 기본 열: `Elapsed time (s)`, `TimeUTC`, `P (hPa)`, `Temp (degC)`, `RH (%)`, `Dewp (degC, Magnus)`, `Speed (m/s)`, `Dir (deg, 바람이 불어오는 방향 = 진행 방향+180)`, `Ecomp`, `Ncomp (m/s)`, `HeightMSL (m, GPS)`, `GeoPot (gpm)`, `Lat`, `Lon`, `AscRate (m/s)`. 순서/선택은 `edt_columns=`, 구분자는 `edt_separator=`. 열 정의는 `src/rs41_flight.hpp` 의 `edt_columns()` 표 한 곳에 있습니다.
- RS41-SG 처럼 기압 센서가 없으면 `P` 는 비어 있습니다 (GPS 고도에서 계산하지 않음).

## 시험

Linux:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
./build/test_eg_xdata samples/eg_xdata_4C01_reference.csv
./build/test_xdata_stale   # 수신기가 XDATA 를 이어 쓰지 않는지 + 뷰어의 반복 XDATA 표시
./build/test_flight        # 비행 자동 감지 (연속 상승/하강)
bash tests/smoke.sh
```

스크립트는 합성 샘플로 분석기·JSON 파싱·CSV 왕복·주파수 검증·XDATA 덤프를 확인합니다. 실제 RTL-SDR 과 라디오존데 신호는 필요하지 않습니다.

GPS 없음 시험 (`tests/test_nogps.sh`, `smoke.sh` 가 함께 실행)은 위 "GPS 없이 받은 프레임" 절을 참고하세요.

Airspy 경로 시험 (`tests/test_airspy_pipeline.sh`, `smoke.sh` 가 함께 실행):

```bash
./build/test_iqdec                       # 데시메이터 단위 시험: 통과대역 이득, 대역 밖 억제(>70 dB), 주파수 이동, 청크 독립성
RS41MOD=/usr/local/bin/rs41mod bash tests/test_airspy_pipeline.sh
```

`gen_rs41_iq` 가 만든 합성 RS41 신호(GFSK 4800 baud, int16 IQ, 2.5/10 MSPS, 잡음·간섭·주파수 오프셋·클럭 ppm 오차 포함)를 `rs41_iqdec` → `rs41mod -r` 에 통과시켜 프레임 320 바이트가 그대로 복원되는지 확인하고, 가짜 `airspy_rx`(`tests/fake_airspy_rx.sh`)로 `rs41_receiver_pi --sdr airspy` 의 명령·오류 처리를 확인합니다. `rs41mod` 가 없으면 복호 부분만 건너뜁니다.

스펙트럼 스캐너 시험 (`tests/test_spectrum.sh`, `smoke.sh` 가 함께 실행):

```bash
./build/test_spectrum            # FFT 보정(풀스케일 톤 = 0 dBFS), 합치기, DC 스퍼 제외, 피크 검출, 설정 freq 치환
bash tests/test_spectrum.sh
```

`gen_wideband_iq` 가 만든 합성 광대역 IQ(10 MSPS: CW, 4800 baud GFSK, 잡음, DC 스퍼)를 가짜 `airspy_rx`(`tests/fake_airspy_scan.sh`)로 내보내 `rs41_scan` 의 피크 주파수/레벨/인자를 확인하고, 가짜 `airspy_rx`/`rs41mod` 와 함께 `rs41_receiver_pi` + `rs41_web` 을 띄워 웹 요청 → 수신 정지 → 10 MSPS 캡처 2회 → 같은 주파수로 수신 재개, 그리고 주파수 변경 저장·입력 검증을 확인합니다.

## 법적 안내

기상 라디오존데 텔레메트리(보통 400–406 MHz, 암호화되지 않은 공용 기상 데이터)를 **수신**하는 것은 많은 나라에서 아마추어·연구 목적으로 허용됩니다. 다만 **지역 전파·감청 관련 법령은 직접 확인**해야 합니다. 이 도구는 수신·기록·분석만 하며, 송신하거나 다른 통신을 방해하는 기능은 없습니다.

## 한계

- `rs41_receiver` 는 래퍼입니다. 프레임 복조/복호는 `rs41mod` 에 의존합니다.
- 온도·습도 값은 디코더가 복원한 것이며, 공식 기상 분석용 보정을 보장하지 않습니다(auto_rx 와 같은 취지).
- XDATA 중 EG(0x4C) 만 내장 변환기가 있습니다. 다른 기기 값은 원시 헥스로 남습니다.
- `rs41_web` 은 인증이 없으니 LAN 전용입니다.
- Airspy R2 경로는 합성 신호로만 시험했습니다. 실제 R2 + 파이에서의 수신 감도, CPU 사용량, USB 안정성(특히 2.5 MSPS 실험 모드)은 현장 확인이 필요합니다. 데스크톱용 `rs41_receiver` 는 아직 RTL-SDR 전용이고, Airspy 는 `rs41_receiver_pi` 에서만 지원합니다.
- SVG 한글 레이블은 `Malgun Gothic` / `Noto Sans CJK KR` 등이 있는 환경에서 잘 보입니다. 글꼴이 없으면 영문 축 제목은 그대로 읽을 수 있습니다.
- Windows 에서 실시간 파이프라인은 `cmd.exe` 와 PATH 상의 `rtl_fm`/`sox`/`rs41mod` 가 필요합니다.

## 라이선스

MIT License. 자세한 내용은 [LICENSE](LICENSE) 를 참고하세요.
`rs41mod` 와 rtl-sdr, SoX 는 각각의 라이선스를 따릅니다.
웹 뷰어는 [cpp-httplib](https://github.com/yhirose/cpp-httplib) (MIT, `third_party/`) 를 포함합니다.
