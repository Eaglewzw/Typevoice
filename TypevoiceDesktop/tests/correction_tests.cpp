#include "correction_memory.h"
#include "term_corrections.h"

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
    auto dir = fs::temp_directory_path() / ("tv-test-" + std::to_string(getpid()));
    CHECK(fs::create_directory(dir));
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { std::error_code ec; fs::remove_all(dir, ec); }
    } cleanup{dir};
    CHECK(setenv("HOME", dir.c_str(), 1) == 0);
    CHECK(data_directory() == dir / ".local/share/typevoice");
    auto file = data_directory() / L"corrections" / "memory.jsonl";
    CHECK(read_corrections().empty() && !fs::exists(file));
    CHECK(correct_terminology("在 GitHub 上踢英雄，解了2个英雄。") == "在 GitHub 上提 issue，解了2个 issue。");
    CHECK(correct_terminology("GitHub 上的游戏角色有2个英雄。") == "GitHub 上的游戏角色有2个英雄。");
    CHECK(correct_terminology("PCB 板子边缘的卧室的坐姿。") == "PCB 板子边缘的卧式座子。");
    CHECK(correct_terminology("卧室里的椅子能改善坐姿吗？") == "卧室里的椅子能改善坐姿吗？");
    CHECK(correct_terminology("PCB 设计的轴线要合理。") == "PCB 设计的走线要合理。");
    CHECK(correct_terminology("请检查 PCB 图里的对称轴和设计的轴线。") == "请检查 PCB 图里的对称轴和设计的轴线。");
    CHECK(correct_terminology("语音识别和论述模型。") == "语音识别和润色模型。");
    CHECK(correct_terminology("这篇论文的论述模型。") == "这篇论文的论述模型。");
    const auto glossary = dir / "polish.tsv";
    CHECK(load_local_terms(glossary).empty());
    std::ofstream(glossary) << "# comment\n缺少列\n3\tabc\txyz\n"
                                "界面\t画版\t画板\n绘画\t画版\t画布\n"
                                "设备\t12V\t24V\n设备\t不要\t确定\n"
                                "关键词\t关键词\t其他词\n";
    const auto terms = load_local_terms(glossary);
    CHECK(terms.size() == 2);
    CHECK(correct_terminology("界面里的画版。", terms) == "界面里的画板。");
    CHECK(correct_terminology("绘画界面里的画版。", terms) == "绘画界面里的画版。");
    CHECK(correct_terminology("打开画版。", terms) == "打开画版。");
    CHECK(correct_terminology("界面原文“画版”。", terms) == "界面原文“画版”。");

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

    // The previous sentence need not match. A shared project topic and a
    // compact, unambiguous edit should work even without a full-sentence hit.
    Correction name{"custom", "键盘固件使用青风库。", "键盘固件使用青风库。", "键盘固件使用清风库。", "Chinese"};
    CHECK(save_correction(name));
    const std::string unseen = "帮我更新键盘的青风库并运行测试。";
    CHECK(correction_context(unseen).empty());
    CHECK(correct_terminology(unseen) == "帮我更新键盘的清风库并运行测试。");
    CHECK(correct_terminology("青风吹过山谷。") == "青风吹过山谷。");
    name.remember = false;
    CHECK(save_correction(name));
    CHECK(correct_terminology(unseen) == unseen);
    name.remember = true;
    CHECK(save_correction(name));
    CHECK(save_correction({"conflict","键盘装青风库。","键盘装青风库。","键盘装轻风库。","Chinese"}));
    CHECK(correct_terminology(unseen) == unseen);
    CHECK(save_correction({"chip","主板使用H3。","主板使用H3。","主板使用S3。","Chinese"}));
    CHECK(correct_terminology("请使用H3主板。") == "请使用H3主板。");
    CHECK(save_correction({"number","我有12块主板。","我有12块主板。","我有24块主板。","Chinese"}));
    CHECK(correct_terminology("需要12块主板。") == "需要12块主板。");
    CHECK(save_correction({"alias","键盘图纸在云桥里。","键盘图纸在云桥里。","键盘图纸在SkyBridge里。","Chinese"}));
    CHECK(correct_terminology("请把键盘的云桥打开。") == "请把键盘的SkyBridge打开。");
    CHECK(correct_terminology("房间靠近云桥。") == "房间靠近云桥。");
    CHECK(correct_terminology("卧室的灯打开。") == "卧室的灯打开。");
    CHECK(correct_terminology("用卧室的连接器和PC排线。") == "用卧式的连接器和FPC排线。");
    CHECK(correct_terminology("用贴片替代自插元件。") == "用贴片替代直插元件。");
    CHECK(correct_terminology("亲自插入元件。") == "亲自插入元件。");
    CHECK(correct_terminology("仓库里保存了分子式。") == "仓库里保存了分子式。");
    CHECK(correct_terminology("用集群集中计算矩阵乘法。") == "用集群集中计算矩阵乘法。");
    CHECK(correct_terminology("分子和分母的比值。") == "分子和分母的比值。");
    CHECK(correct_terminology("请推送这个Git分子。") == "请推送这个Git分支。");
    CHECK(correct_terminology("请检查导热性能和MCU芯片。") == "请检查导热性能和MCU芯片。");
    CHECK(correct_terminology("粉丝们看球。") == "粉丝们看球。");
    const Replacements dict = {{"PC排线","FPC排线"},{"CAD","FreeCAD"},{"接口","USB接口"}};
    for (std::string s : {"FPC排线","FreeCAD","USB接口","“PC排线”","CADENCE","RPC排线"})
        CHECK(replace_terms(s,dict)==s);
    CHECK(replace_terms("pc排线、CAD和接口",dict)=="FPC排线、FreeCAD和USB接口");
    auto original = contents(file);
    CHECK(!save_correction({"empty", "test", "", " \n\t", ""}));
    CHECK(!save_correction({"invalid", "test", "", "\xff", ""}));
    int held = open(file.parent_path().c_str(), O_RDONLY | O_DIRECTORY);
    CHECK(held >= 0 && flock(held, LOCK_EX) == 0);
    CHECK(!save_correction(zh));
    close(held);
    CHECK(contents(file) == original);
    CHECK(std::distance(fs::directory_iterator(file.parent_path()), fs::directory_iterator{}) == 1);

    std::ofstream(file, std::ios::binary | std::ios::app) << "{\"id\":\"partial\"";
    auto damaged = contents(file);
    CHECK(damaged != original && read_corrections().contains(en.id));
    CHECK(!save_correction(en) && contents(file) == damaged);
    CHECK(exact_correction(en.raw).empty() && correction_context(query).empty());

    auto style_dir = dir / L"style";
    CHECK(setenv("HOME", style_dir.c_str(), 1) == 0);
    CHECK(data_directory() == style_dir / ".local/share/typevoice");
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
