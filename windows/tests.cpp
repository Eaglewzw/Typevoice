#include "wav.h"
#include "../common/history_text.h"
#include "../common/json_string.h"

#include <windows.h>
#include <fstream>
#include <iostream>
#include <numeric>

// Keep checks enabled in Release builds.
#define CHECK(test) do { if (!(test)) { \
    std::cerr << "Line " << __LINE__ << " failed: " #test "\n"; return 1; \
} } while (false)

int main(int argc, char** argv) {
    using namespace typevoice;
    CHECK(argc == 2);
    std::wstring error;
    std::vector<int16_t> pcm;
    CHECK(read_wav(argv[1], pcm, error));
    CHECK(error.empty() && pcm.size() == 67263);
    CHECK(pcm.front() == 37 && pcm.back() == -8);
    CHECK(std::accumulate(pcm.begin(), pcm.end(), 0LL) == -75227);

    // Three stereo frames at 8 kHz. Verify downmix, interpolation and final frame.
    wchar_t dir[MAX_PATH]{};
    struct TempFile {
        wchar_t path[MAX_PATH]{};
        ~TempFile() { if (*path) DeleteFileW(path); }
    } temp;
    DWORD length = GetTempPathW(MAX_PATH, dir);
    CHECK(length && length < MAX_PATH && GetTempFileNameW(dir, L"tva", 0, temp.path));
    const char header[] =
        "RIFF\x30\0\0\0WAVEfmt \x10\0\0\0\x01\0\x02\0"
        "\x40\x1f\0\0\0\x7d\0\0\x04\0\x10\0data\x0c\0\0\0";
    const int16_t stereo[] = {200, -100, 200, 500, -300, -300};
    {
        std::ofstream file(std::filesystem::path(temp.path), std::ios::binary);
        CHECK(file.write(header, sizeof(header) - 1));
        CHECK(file.write(reinterpret_cast<const char*>(stereo), sizeof(stereo)));
    }
    CHECK(read_wav(temp.path, pcm, error));
    CHECK(pcm == std::vector<int16_t>({50, 200, 350, 25, -300, -300}));
    std::filesystem::resize_file(temp.path, sizeof(header));
    CHECK(!read_wav(temp.path, pcm, error) && pcm.empty() && !error.empty());

    const std::string json = R"({"text":"\u4e2d\u6587\n\"ASR\"\n\ud83c\udfa4"})";
    const auto text = extract_json_string_field(json, "text");
    CHECK(text == "中文\n\"ASR\"\n\U0001f3a4");
    CHECK(extract_json_string_field(json, "missing").empty());
    const auto encoded = encode_history_text(text);
    CHECK(encoded.find_first_of("\t\n\r") == std::string::npos);
    CHECK(decode_history_text(encoded) == text);
    CHECK(sanitize_tsv_field("a\tb\rc\nd") == "a b c d");
    std::cout << "WAV, JSON and history checks passed.\n";
    return 0;
}
