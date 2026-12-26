#include "correction_memory.h"

#include <iostream>
#include <iterator>

#define CHECK(test) do { if (!(test)) { \
    std::cerr << "Line " << __LINE__ << " failed: " #test "\n"; return 1; \
} } while (false)

namespace fs = std::filesystem;

static std::string contents(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

int main() {
    using namespace typevoice;
    // CTest runs in the build tree. Never touch the current user's memory.
    auto dir = fs::current_path() / (L"correction-test-" + std::to_wstring(GetCurrentProcessId())
                                  + L"-" + std::to_wstring(GetTickCount64()));
    CHECK(fs::create_directory(dir));
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { std::error_code ec; fs::remove_all(dir, ec); }
    } cleanup{dir};
    CHECK(_wputenv_s(L"LOCALAPPDATA", dir.c_str()) == 0);
    CHECK(data_directory() == dir / L"Typevoice");
    auto file = data_directory() / L"corrections" / L"corrections.jsonl";
    CHECK(read_corrections().empty() && !fs::exists(file));

    Correction zh{"99", "请打开历史记录员查看转写内容", "请打开历史记录员，查看转写内容。",
                  "请打开\"历史记录页\"，\r\n查看转写内容。\t🎤\\", "Chinese"};
    CHECK(save_correction(zh));
    auto data = read_corrections();
    CHECK(data.size() == 1);
    const auto& row = data.at(zh.id);
    CHECK(row.id == zh.id && row.raw == zh.raw && row.polished == zh.polished);
    CHECK(row.language == zh.language && row.corrected == zh.corrected && row.remember);
    CHECK(exact_correction(zh.raw) == zh.corrected);
    CHECK(exact_correction(zh.raw + "！").empty());
    const std::string similar = "打开历史记录员查看转写内容";
    auto prompt = correction_context(similar);
    CHECK(prompt.find(zh.raw) != std::string::npos);
    CHECK(prompt.find(json_escape(zh.corrected)) != std::string::npos);
    CHECK(prompt.find(zh.polished) == std::string::npos);
    CHECK(correction_context("请打开视频软件查看今天的天气").empty());
    CHECK(correction_context("历史记录").empty());

    Correction other = zh;
    other.id = "1"; // IDs are not in edit order.
    other.corrected = "新定稿";
    CHECK(save_correction(other));
    CHECK(exact_correction(zh.raw) == other.corrected);
    CHECK(correction_context(similar).find("历史记录页") == std::string::npos);
    zh.corrected = "再修改一次。";
    CHECK(save_correction(zh));
    CHECK(read_corrections().size() == 2 && exact_correction(zh.raw) == zh.corrected);
    zh.remember = false;
    CHECK(save_correction(zh));
    CHECK(!read_corrections().at(zh.id).remember);
    CHECK(exact_correction(zh.raw).empty() && correction_context(similar).empty());

    CHECK(save_correction({"short", "好的", "好的。", "收到！", "Chinese"}));
    CHECK(exact_correction("好的").empty() && correction_context("好的").empty());
    CHECK(save_correction({"old", "", "请打开会议纪要文档", "请打开会议纪要。", ""}));
    CHECK(exact_correction("请打开会议纪要文档") == "请打开会议纪要。");

    Correction en{"en", "please review the Type Voice release notes", "language", "Use Typevoice.", "English"};
    CHECK(save_correction(en));
    const std::string query = "Please review the TYPE VOICE release notes today";
    CHECK(exact_correction(query).empty());
    CHECK(correction_context(query).find(en.corrected) != std::string::npos);
    CHECK(correction_context("Please review the agenda with the team today").empty());
    CHECK(correction_context("Reviewers typed voiceless releases notepad").empty());
    CHECK(save_correction({"en2", en.raw + " later", "", "Second choice", ""}));
    CHECK(save_correction({"en3", en.raw + " tomorrow", "", "Third choice", ""}));
    CHECK(save_correction({"en4", en.raw + " today", "", std::string(481, 'x'), ""}));
    prompt = correction_context(query);
    CHECK(prompt.find("Second choice") != std::string::npos && prompt.find("Third choice") != std::string::npos);
    CHECK(prompt.find(en.corrected) == std::string::npos && prompt.find("xxxx") == std::string::npos);

    auto original = contents(file);
    CHECK(!save_correction({"empty", "test", "", " \n\t", ""}));
    CHECK(!save_correction({"invalid", "test", "", "\xff", ""}));
    HANDLE held = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE);
    CHECK(!save_correction(zh)); // Cannot replace a file that denies delete sharing.
    CloseHandle(held);
    CHECK(contents(file) == original);
    CHECK(std::distance(fs::directory_iterator(file.parent_path()), fs::directory_iterator{}) == 1);

    std::ofstream(file, std::ios::binary | std::ios::app) << "{\"id\":\"partial\"";
    auto damaged = contents(file);
    CHECK(damaged != original && read_corrections().contains(en.id));
    CHECK(!save_correction(en) && contents(file) == damaged);
    CHECK(exact_correction(en.raw).empty() && correction_context(query).empty());

    auto style_dir = dir / L"style";
    CHECK(_wputenv_s(L"LOCALAPPDATA", style_dir.c_str()) == 0);
    CHECK(data_directory() == style_dir / L"Typevoice");
    Correction sample{"1", "核实内部项目甲", "接下来我想请你抽时间详细核实内部项目甲的情况啊。", "请核实内部项目甲。", "Chinese"};
    CHECK(save_correction(sample));
    sample.id = "2";
    sample.raw = "核实内部项目乙";
    CHECK(save_correction(sample));
    CHECK(correction_style().empty());
    sample.id = "3";
    sample.raw = "核实内部项目丙";
    CHECK(save_correction(sample));
    auto style = correction_style();
    CHECK(style.find("精简") != std::string::npos && style.find("书面") != std::string::npos);
    CHECK(style.find("句号") != std::string::npos && style.find("项目") == std::string::npos);
    sample.remember = false;
    CHECK(save_correction(sample) && correction_style().empty());
    sample.remember = true;
    CHECK(save_correction(sample));
    // A two-thirds majority in the most recent 30, but not in the full file.
    for (int i = 0; i < 30; ++i) {
        auto id = "new" + std::to_string(i);
        CHECK(save_correction({id, "核实保密事项" + id, "", i < 20 ? "看看保密事项呀" : "核实好了吗？", "Chinese"}));
    }
    style = correction_style();
    CHECK(style.find("自然口语") != std::string::npos && style.find("省略") != std::string::npos);
    CHECK(style.find("保密") == std::string::npos && style.find("书面") == std::string::npos);
    std::cout << "Correction storage and retrieval checks passed.\n";
    return 0;
}
