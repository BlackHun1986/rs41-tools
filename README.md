# rs41-tools

Vaisala **RS41** 라디오존데 로그 분석기와 RTL-SDR 수신 래퍼입니다. C++17 로 작성되었고, 무거운 외부 라이브러리 없이 빌드됩니다(표준 라이브러리만 사용).

| 프로그램 | 역할 |
| --- | --- |
| `rs41_analyzer` | auto_rx / 일반 CSV 를 읽어 요약 출력, 고도-온도·고도-습도 프로파일(SVG) 저장, XDATA 덤프 |
| `rs41_receiver` | `rtl_fm` + (선택 `sox`) + `rs41mod` 파이프라인을 실행해 실시간 디코딩. 결과를 분석기가 읽는 CSV 로 저장 |

두 프로그램은 **같은 auto_rx CSV 형식**으로 연결됩니다. 수신기가 쓴 CSV 를 분석기에 그대로 넣으면 됩니다.

> 이 저장소의 `samples/` 데이터는 모두 **합성(SYNTHETIC)** 이며 실제 비행이 아닙니다.

## 요구 사항

- C++17 컴파일러: GCC 9+, Clang 10+, MSVC 2019+(Visual Studio 2019/2022), 또는 MinGW-w64
- CMake 3.10+
- 분석기: 추가 의존성 없음 (그래프는 SVG 로 직접 기록). 선택적으로 [gnuplot](http://www.gnuplot.info/) (`--gnuplot`)
- 수신기(실시간):
  - [rtl-sdr](https://osmocom.org/projects/rtl-sdr/wiki) (`rtl_fm`)
  - [SoX](https://sox.sourceforge.net/) (FM 파이프라인; 없으면 `--iq` 로 전환)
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
# 실행 파일: build/rs41_analyzer , build/rs41_receiver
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

# XDATA 프레임별 덤프 (시각, 고도, 기기 ID, 원시 헥스)
./rs41_analyzer samples/sample_autorx.csv --xdata output/xdata_dump.csv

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

### 값 변환 파서는 아직 없습니다 (TBD)

부분압·전류·온도 등으로 바꾸는 **변환 파서는 포함하지 않았습니다.** 기본 구현은 `RawHexDecoder`(원시 헥스)입니다. 아래 인터페이스로 나중에 직접 추가하면 됩니다.

### 변환기를 추가하는 방법

1. `src/xdata.hpp` 의 `rs41::XdataDecoder` 를 상속합니다.
2. `instrument_id()`, `name()`, `decode(const std::string& hex_block)` 를 구현합니다. `hex_block` 은 ID 바이트를 포함한 한 블록의 헥스입니다.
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

## 시험

Linux:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
bash tests/smoke.sh
```

스크립트는 합성 샘플로 분석기·JSON 파싱·CSV 왕복·주파수 검증·XDATA 덤프를 확인합니다. 실제 RTL-SDR 과 라디오존데 신호는 필요하지 않습니다.

## 법적 안내

기상 라디오존데 텔레메트리(보통 400–406 MHz, 암호화되지 않은 공용 기상 데이터)를 **수신**하는 것은 많은 나라에서 아마추어·연구 목적으로 허용됩니다. 다만 **지역 전파·감청 관련 법령은 직접 확인**해야 합니다. 이 도구는 수신·기록·분석만 하며, 송신하거나 다른 통신을 방해하는 기능은 없습니다.

## 한계

- `rs41_receiver` 는 래퍼입니다. 프레임 복조/복호는 `rs41mod` 에 의존합니다.
- 온도·습도 값은 디코더가 복원한 것이며, 공식 기상 분석용 보정을 보장하지 않습니다(auto_rx 와 같은 취지).
- XDATA 물리량 변환은 TBD 입니다.
- SVG 한글 레이블은 `Malgun Gothic` / `Noto Sans CJK KR` 등이 있는 환경에서 잘 보입니다. 글꼴이 없으면 영문 축 제목은 그대로 읽을 수 있습니다.
- Windows 에서 실시간 파이프라인은 `cmd.exe` 와 PATH 상의 `rtl_fm`/`sox`/`rs41mod` 가 필요합니다.

## 라이선스

MIT License. 자세한 내용은 [LICENSE](LICENSE) 를 참고하세요.
`rs41mod` 와 rtl-sdr, SoX 는 각각의 라이선스를 따릅니다.
