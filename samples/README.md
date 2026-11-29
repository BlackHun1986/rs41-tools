# 샘플 데이터 (합성 / SYNTHETIC)

이 폴더의 모든 로그·JSON·XDATA 는 **실제 비행이 아닙니다.**
소프트웨어 시험용으로 만든 가상 프로파일입니다. 일련번호는 `SYNTH001` 입니다.

| 파일 | 설명 |
| --- | --- |
| `sample_autorx.csv` | 현재 auto_rx 헤더(pressure, aux_data, xdata_ids) + 가상 상승/하강, XDATA 포함 |
| `sample_generic.csv` | 일반 열 이름(`time`, `altitude`, `temperature`, `rh` 등) |
| `sample_autorx_legacy19.csv` | 헤더 없는 구형 19열 auto_rx (pressure 없음) |
| `sample_rs41mod.jsonl` | rs41mod `--json` 한 줄 형식 예시 (`aux`, `freq`는 kHz) |
| `sample_xdata_blocks.txt` | XDATA 원시 헥스 예시 (0x01, 0x05, 0x08, 다중 블록) |

XDATA 값의 물리량 변환 파서는 아직 없습니다(TBD).

| `eg_xdata_4C01_reference.csv` | EG(0x4C) 변환 참조표 (16행, 실제 샘플 값) |
| `sample_eg_flight.csv` | 위 XDATA 를 넣은 합성 비행 로그 (고도 등은 가상) |
| `sample_eg3_flight.csv` | EG 모듈 3세트 체인(`4C01#4C02#4C03`) 합성 비행 로그 |
