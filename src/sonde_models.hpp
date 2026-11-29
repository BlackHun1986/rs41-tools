// 지원하는 존데 모델과 rs1729 디코더 인자 (수신기 파이프라인과 스캐너 모델 판별이 같이 쓴다).
//   rs41   Vaisala RS41      rs41mod     (기본)
//   m10    Meteomodem M10    m10mod
//   m20    Meteomodem M20    m20mod      (rs1729 mXXmod.c)
//   imet54 InterMet iMet-54  imet54mod
//   imet4  InterMet iMet-4   imet4iq     (rs1729 imet/imet4iq.c, iMet-1-RS 아님)
// 입력은 rs41_iqdec 가 만든 float32 IQ (stdin, "- <sr> 32").
#pragma once
#include <cctype>
#include <regex>
#include <string>
#include <vector>

namespace sonde {

struct Model {
    const char* key;       // 설정/요청에 쓰는 이름
    const char* label;     // 화면 표시
    const char* bin;       // 기본 실행 파일 이름 (PATH 에서 찾음)
    double out_rate;       // rs41_iqdec 목표 출력율 (M10/M20 은 9600 baud 라 96 kHz)
    double passband_hz;    // rs41_iqdec 통과 대역 (한쪽)
    const char* args;      // "- <sr> 32" 앞에 붙는 디코더 인자 (수신/판별 공용)
};

inline const std::vector<Model>& models() {
    static const std::vector<Model> m = {
        {"rs41", "RS41", "rs41mod", 48000, 10000, "--ptu2 --json -vv --IQ 0.0 --lpIQ"},
        {"m10", "M10", "m10mod", 96000, 16000, "--json --ptu -v --IQ 0.0 --lpIQ --dc"},
        {"m20", "M20", "m20mod", 96000, 16000, "--json --ptu -v --IQ 0.0 --lpIQ --dc"},
        {"imet54", "iMet-54", "imet54mod", 48000, 10000, "--json --ptu -v --IQ 0.0 --lpIQ --dc"},
        {"imet4", "iMet-4", "imet4iq", 48000, 12000, "--json -v --iq 0.0 --lpIQ --dc"},
    };
    return m;
}

inline const Model* find(const std::string& key) {
    std::string k;
    for (char c : key) k += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (k.empty()) k = "rs41";
    for (const auto& m : models()) if (k == m.key) return &m;
    return nullptr;
}

// 디코더 출력 한 줄이 "유효한 프레임" 인지 (모델 판별 점수). 유효하면 true, serial 을 알면 채운다.
// JSON 은 rs1729 디코더가 CRC/체크섬이 맞을 때만 낸다. 텍스트 줄은 체크섬 표시([OK])나 RS41 시리얼로 본다.
inline bool valid_frame_line(const Model& m, const std::string& line, std::string& serial) {
    const std::string key = m.key;
    if (!line.empty() && line[0] == '{') {
        static const std::regex id_re("\"id\"\\s*:\\s*\"([^\"]+)\"");
        static const std::regex type_re("\"type\"\\s*:\\s*\"([^\"]+)\"");
        std::smatch t;
        if (!std::regex_search(line, t, type_re)) return false;
        const std::string ty = t[1];
        const bool match = (key == "rs41" && ty == "RS41") || (key == "m10" && ty == "M10") ||
                           (key == "m20" && ty == "M20") || (key == "imet54" && ty == "IMET5") ||
                           (key == "imet4" && ty == "IMET");
        if (!match) return false;
        std::smatch s;
        if (std::regex_search(line, s, id_re)) serial = s[1];
        return true;
    }
    if (key == "rs41") {
        static const std::regex re("^\\[\\s*\\d+\\]\\s*\\(([A-Z][0-9]{7})\\)");
        std::smatch s;
        if (std::regex_search(line, s, re)) { serial = s[1]; return true; }
        return false;
    }
    // m10/m20/imet: 체크섬 표시
    return line.find("[OK]") != std::string::npos || (key == "imet54" && line.find("[oo]") != std::string::npos);
}

}  // namespace sonde
