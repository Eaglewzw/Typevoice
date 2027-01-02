#include "semantic_guard.h"
#include "school_labels.h"

#include <iostream>

// Run in Release builds too.
#define CHECK(test) do { if (!(test)) { \
    std::cerr << "Line " << __LINE__ << " failed: " #test "\n"; ++failures; \
} } while (false)

int main() {
    using typevoice::collapse_address;
    using typevoice::semantic_risk;
    int failures = 0;
    CHECK(semantic_risk("我想买一台电脑。", "用户计划买一台电脑。"));
    CHECK(semantic_risk("这个这个项目先等一下。", "这个项目先等一下。\n（注：原文中重复表达已修正）"));
    CHECK(semantic_risk("需要在文档说明旧接口后续要删除。", "需要在文档删除旧接口。"));
    CHECK(!semantic_risk("需要在文档说明旧接口后续要删除。", "请在文档说明旧接口后续将废除。"));
    using typevoice::format_school_labels;
    const std::string labels = "985、211、双一流";
    CHECK(format_school_labels("请介绍一下九八五二幺幺双一流的区别。") ==
          "请介绍一下985、211、双一流的区别。");
    for (auto text : {"九八五二一一双一流", "985211双一流", "985 二幺幺 双一流",
                      "九八五，211，双一流", "985、211、双一流", "985二幺一双1流"})
        CHECK(format_school_labels(text) == labels);
    CHECK(format_school_labels("九八五二幺幺") == "985、211");
    CHECK(format_school_labels("九八五、二幺幺和双一流") == "985、211和双一流");
    CHECK(format_school_labels("只有九八五二幺幺才能申请。") == "只有985、211才能申请。");
    CHECK(format_school_labels("九八五大学和二一一高校") == "985大学和211高校");
    CHECK(format_school_labels("二幺幺工程") == "211工程");
    for (const std::string text : {"双一流", "一九八五年", "验证码九八五二幺幺", "编号985211",
                                   "电话13998521100", "985211", "验证码985 211", "共985,211元", "第一，一起看一下。"})
        CHECK(format_school_labels(text) == text);
    CHECK(semantic_risk(labels, "211、双一流"));
    CHECK(semantic_risk(labels, "985、双一流"));
    const std::string example = "林姐，林姐，帮我展示下这个月用了多少流量吧。";
    CHECK(collapse_address(example) == "林姐，帮我展示下这个月用了多少流量吧。");
    CHECK(collapse_address("林姐林姐，展示下。") == "林姐，展示下。");
    CHECK(collapse_address("嗯，林姐，林姐，展示下。") == "林姐，展示下。");
    CHECK(collapse_address("李总, 李总, 请确认。") == "李总, 请确认。");
    CHECK(collapse_address("王经理王经理你好") == "王经理你好");
    CHECK(collapse_address("我觉得，我觉得可以。") == "我觉得，我觉得可以。");
    CHECK(collapse_address("那个，我我想看看。") == "那个，我我想看看。");
    CHECK(collapse_address("嗯，老师，您好。") == "嗯，老师，您好。");
    CHECK(collapse_address("先联系老王，老王说可以。") == "先联系老王，老王说可以。");
    CHECK(collapse_address("").empty());
    CHECK(!semantic_risk(example, "林姐，展示一下这个月用了多少流量吧。"));
    CHECK(!semantic_risk(example, "林姐，帮我展示下这个月用了多少流量吧。"));
    CHECK(!semantic_risk(example, "林姐，给我看看这个月用了多少流量。"));
    CHECK(semantic_risk(example, "这个月用了多少流量吧。"));
    CHECK(semantic_risk(example, "林姐，这个月用了多少流量？"));
    CHECK(semantic_risk(example, "展示一下这个月用了多少流量吧。"));
    CHECK(semantic_risk(example, "王哥，展示一下这个月用了多少流量吧。"));
    CHECK(semantic_risk(example, "林姐，展示一下这个月还剩多少流量吧。"));
    CHECK(semantic_risk(example, "林姐，展示一下这个月的流量吧。"));
    CHECK(semantic_risk("请核对还剩多少预算。", "请核对已用多少预算。"));
    CHECK(semantic_risk("这个方案，咱们明天再讨论吧。", "我明天再讨论这个方案吧。"));
    CHECK(!semantic_risk("我想啊，这个方案的话，咱们明天再讨论吧。", "这个方案，咱们明天再讨论吧。"));
    CHECK(semantic_risk("你们可以先回去。", "你可以先回去。"));
    CHECK(semantic_risk("先别提交代码。", "别提交代码。"));
    CHECK(semantic_risk("帮我翻译一下，他在说什么？", "帮你翻译一下他说什么？"));
    CHECK(semantic_risk("你帮我看看这个问题。", "我来帮你看看这个问题。"));
    CHECK(semantic_risk("我帮你联系小王。", "帮我联系小王。"));
    CHECK(semantic_risk("原来的双摄像头方案明天测试。", "明天测试原来的方案。"));
    CHECK(semantic_risk("点击纠错后能重新润色。", "纠错功能支持点击润色。"));
    CHECK(!semantic_risk("点击纠错后能重新润色。", "点击“纠错”后可以重新润色。"));
    CHECK(semantic_risk("点击“保留原文”后回去。", "点击关闭后返回。"));
    CHECK(semantic_risk("把 alpha_dev 与 alpha_sim 比较。", "把 alpha_sim 与 alpha_dev 比较。"));
    CHECK(semantic_risk("用 HTML 展示结果。", "展示结果。"));
    CHECK(semantic_risk("请确认这个接口。", "小李，请确认这个接口。"));
    CHECK(!semantic_risk("考虑周全一些。", "考虑全面一些。"));
    CHECK(!semantic_risk("先导出若干文件。", "先导出文件。"));
    CHECK(!semantic_risk("这主要是配色问题。", "这是配色问题。"));
    CHECK(!semantic_risk("我觉得这是一个错误。", "我觉得这是错误。"));
    CHECK(semantic_risk("只剩一个小时。", "只剩几分钟。"));
    CHECK(semantic_risk("给我加一个接口。", "给我加接口。"));
    CHECK(semantic_risk("请发一个文件给小张。", "请发2个文件给小张。"));
    CHECK(!semantic_risk("我明天上午8点，啊不对，9点半有事。", "我明天上午9点半有事。"));
    CHECK(semantic_risk("我明天上午8点，啊不对，9点半有事。", "我明天上午8点有事。"));
    CHECK(semantic_risk("有2个问题，第一，修图片。第二，改标题。", "1. 修图片。", true));
    CHECK(!semantic_risk("有2个问题，第一，修图片。第二，改标题。", "1. 修图片。\n2. 改标题。", true));
    CHECK(typevoice::prepare_dictation("那个就是我我想说啊，这个方案咱们明天再讨论吧。") == "这个方案咱们明天再讨论吧。");
    CHECK(typevoice::prepare_dictation("我想说，但不知道该怎么说。") == "我想说，但不知道该怎么说。");
    CHECK(typevoice::prepare_dictation("我觉得还是第一个好。") == "我觉得还是第一个好。");
    for (std::string name : {"李总","老师","老王","小李","王经理","张伟","王小明"}) {
        auto raw = name + name + "，请确认一下。";
        CHECK(!semantic_risk(raw, name + "，请确认。"));
        CHECK(semantic_risk(raw, "请确认。"));
    }

    CHECK(semantic_risk("这件事先暂缓。", "取消这件事。"));
    CHECK(semantic_risk("这件事先暂缓。", "现在就做这件事。"));
    CHECK(semantic_risk("不要发送邮件。", "发送邮件。"));
    CHECK(semantic_risk("发送邮件。", "不要发送邮件。"));
    CHECK(!semantic_risk("请别发给他。", "请不要发给他。"));
    CHECK(semantic_risk("如果下雨就改期。", "改期。"));
    CHECK(!semantic_risk("如果下雨就改期。", "若下雨，则改期。"));
    CHECK(semantic_risk("先备份再删除。", "先删除，再备份。"));
    CHECK(semantic_risk("先 A 再 B。", "先 B，再 A。"));
    CHECK(semantic_risk("先备份再删除。", "备份和删除。"));
    CHECK(!semantic_risk("先备份再删除。", "备份后再删除。"));
    CHECK(semantic_risk("下周三出发。", "下周四出发。"));
    CHECK(semantic_risk("明天三点开会。", "后天三点开会。"));
    CHECK(semantic_risk("明天下午三点开会。", "明天上午三点开会。"));
    CHECK(!semantic_risk("明天上午九点，不对，明天下午三点开会。", "明天15:00开会。"));
    const std::string alarm = "我明天上午9点，不对，10点半吧，有个会，你帮我定个闹钟行不行啊？";
    CHECK(!semantic_risk(alarm, "我明天上午10点半有个会，你帮我定个闹钟行不行？"));
    CHECK(semantic_risk(alarm, "我上午10点半有个会，你帮我定个闹钟行不行？"));
    CHECK(semantic_risk(alarm, "我明天下午10点半有个会，你帮我定个闹钟行不行？"));
    CHECK(semantic_risk(alarm, "我明天上午9点有个会，你帮我定个闹钟行不行？"));
    CHECK(!semantic_risk("明天下午5点，呃不对，是6点见。", "明天下午6点见。"));
    CHECK(!semantic_risk("我明天上午9点，不对，下午3点见。", "我明天下午3点见。"));
    CHECK(!semantic_risk("东哥，那一版，那一版配图更好。", "东哥，那版配图更好。"));
    CHECK(semantic_risk("东哥，那一版配图更好。", "那版配图更好。"));
    CHECK(semantic_risk("要第一版的图。", "要第二版的图。"));
    CHECK(!semantic_risk("明天给客户发一下报价单，确认交期。", "1. 明天给客户发报价单。\n2. 确认交期。", true));
    CHECK(semantic_risk("明天给客户发一下报价单，确认交期。", "1. 明天看报价单。\n2. 确认交期。", true));
    CHECK(semantic_risk("明天上午九点，不对，明天下午三点开会。", "明天上午9点开会。"));
    CHECK(!semantic_risk("明天上午九点不对明天下午三点开会", "明天下午3点开会。"));
    CHECK(!semantic_risk("带两份材料，明天上午九点，不对，下午三点开会。", "带2份材料，明天下午3点开会。"));
    CHECK(semantic_risk("带两份材料，明天上午九点，不对，下午三点开会。", "明天下午3点开会。"));
    CHECK(!semantic_risk("结果不对，需要重试。", "结果不对，请重试。"));
    CHECK(!semantic_risk("明早九点开会", "明天09:00开会。"));
    CHECK(!semantic_risk("周三，下午三点半。", "星期三，15:30。"));
    CHECK(semantic_risk("周日开会。", "周五开会。"));
    CHECK(!semantic_risk("来两份，不对，三份。", "来3份。"));
    CHECK(!semantic_risk("约周三，改成周五。", "约周五。"));
    CHECK(semantic_risk("把周三改成周五。", "把周五改成周三。"));
    CHECK(!semantic_risk("二〇二六年十二月二十六日", "2026年12月26日"));
    CHECK(!semantic_risk("四G显存，GPT 六点三，一点七B，百分之八十。", "4G 显存，GPT 6.3，1.7B，80%。"));
    CHECK(semantic_risk("预算三千五百元。", "预算350元。"));
    CHECK(!semantic_risk("预算三千五百元。", "预算3500元。"));
    CHECK(!semantic_risk("总重五千克。", "总重5 kg。"));
    CHECK(!semantic_risk("功耗十二瓦，电压五伏，容量两千毫安时。", "功耗12W，电压5V，容量2000mAh。"));
    CHECK(semantic_risk("输入电压5伏。", "输入电压5瓦。"));
    CHECK(semantic_risk("功率5千瓦。", "功率5瓦。"));
    CHECK(semantic_risk("内存16GB。", "内存16MB。"));
    CHECK(semantic_risk("编号07。", "编号7。"));
    CHECK(semantic_risk("编号：07。", "编号：7。"));
    CHECK(semantic_risk("还要两三天。", "还要23天。"));
    CHECK(semantic_risk("总价七八十元。", "总价780元。"));
    CHECK(semantic_risk("预算一千五。", "预算1005。"));
    CHECK(!semantic_risk("原本计划做32块主板，不对，改成24块，先不要发货。", "计划做24块主板，先不要发货。"));
    CHECK(semantic_risk("精度0.05毫米。", "精度0.5毫米。"));
    CHECK(!semantic_risk("精度零点零五毫米。", "精度0.05mm。"));
    CHECK(!semantic_risk("上午九点零五分。", "上午09:05。"));
    CHECK(!semantic_risk("十分满意，十分钟后再看一下。", "非常满意，10分钟后再看一下。"));
    CHECK(semantic_risk("十分满意。", "10分满意。"));
    CHECK(semantic_risk("10分钟后再看一下。", "10分钟后在看。"));
    CHECK(!semantic_risk("10分钟后再看一下。", "等10分钟再看。"));
    CHECK(!semantic_risk("10分钟后在门口见。", "10分钟后在门口碰面。"));
    CHECK(semantic_risk("满分十分。", "满分9分。"));
    CHECK(semantic_risk("等三分钟。", "等3小时。"));
    CHECK(semantic_risk("发两份报告。", "发3份报告。"));
    CHECK(semantic_risk("发两份报告。", "发报告。"));
    CHECK(semantic_risk("发报告。", "发3份报告。"));
    CHECK(semantic_risk("Do not send three copies.", "Send three copies."));
    CHECK(semantic_risk("Send twenty-five copies.", "Send 26 copies."));
    CHECK(!semantic_risk("Send twenty-five copies.", "Send 25 copies."));
    CHECK(!semantic_risk("嗯，呃，我我想看一下那个历史记录员。", "我想看一下历史记录页。"));
    CHECK(!semantic_risk("我注意到，我注意到我我重复一句话。", "我注意到我重复一句话。"));
    CHECK(!semantic_risk("改配色，优化文档。", "1. **改配色**\n2. **优化文档**"));
    CHECK(!semantic_risk("C加加和Type Voice", "C++ 和 Typevoice"));
    CHECK(!semantic_risk("第一，要讲架构；第二，要放一个链接。", "1. **架构**：说明架构。\n2. **链接**：附上链接。", true));
    CHECK(semantic_risk("第一，明天清除第二次实验。", "1. 清除第二次实验。", true));
    CHECK(semantic_risk("请清除第二次实验。", "1. 请清除第三次实验。", true));
    CHECK(semantic_risk("第一，创建两个分支。", "1. 创建三个分支。", true));
    CHECK(!semantic_risk("纠错整段话，然后重新润色。", "1. 整段纠错。\n2. 对同一段文本重新润色。", true));
    CHECK(semantic_risk("纠错整段话，然后重新润色。", "1. 整段纠错。\n2. 对两段文本重新润色。", true));
    CHECK(semantic_risk("第二，等待一个小时。", "2. 等待两小时。", true));
    CHECK(semantic_risk("第一，不要删文件。", "1. 删文件。", true));
    CHECK(!semantic_risk("第一个，训练。第二个模型的架构，第三个是结果。", "1. 训练\n2. 模型架构\n3. 结果", true));
    CHECK(!semantic_risk("我对结果不满意。", "结果未达预期。", true));
    CHECK(semantic_risk("先复述我的要求。", "开始执行。", true));
    CHECK(semantic_risk("先做一组实验。明天再做一组实验。", "明天做一组实验。", true));
    CHECK(semantic_risk("再核对一下我的纠错记录。", "Please review my corrections."));
    CHECK(semantic_risk("Please review my corrections.", "请检查我的纠错。"));
    CHECK(semantic_risk("打开设置。", "Open Settings."));
    CHECK(semantic_risk("我很满意。", "I agree."));
    CHECK(!semantic_risk("我用FreeCAD修改图纸。", "我用 FreeCAD 修改图纸。"));
    CHECK(!semantic_risk("Use the SPI port.", "Use the SPI port!"));
    CHECK(semantic_risk("请打开FreeCAD。","请打开CAD。"));
    CHECK(semantic_risk("使用FPC排线。","使用PC排线。"));
    CHECK(!semantic_risk("用CUDA测试。","用 CUDA 测试。"));
    CHECK(semantic_risk("芯片用S3。", "芯片用H3。"));
    CHECK(semantic_risk("MCU，负责通信。", "负责通信。"));
    CHECK(semantic_risk("我想知道发货时间。", "我知道发货时间。"));
    CHECK(!semantic_risk("显示那一块尽量清晰。", "显示部分尽量清晰。"));
    CHECK(!semantic_risk("我这里有一个问题，要再等3天吗？", "我有个问题，要再等3天吗？"));
    CHECK(!semantic_risk("它应该像正常的一个键盘一样。", "它应该像正常的键盘一样。"));
    CHECK(semantic_risk("那一块电池请留下。", "电池部分请留下。"));
    CHECK(semantic_risk("我这里有一个问题，报价一块。", "我有个问题，报价呢？"));
    CHECK(!semantic_risk("第一个API是搜索，第二个API是导出。",
                         "1. 第一个 API 是搜索。\n2. 第二个 API 是导出。", true));
    CHECK(semantic_risk("第一个API是搜索，第二个API是导出。",
                        "1. 第一个 API 是搜索。\n2. 第三个 API 是导出。", true));
    CHECK(semantic_risk("我要求你导出文件，然后发给客户。", "我要求你导出文件，然后我会发给客户。"));
    CHECK(!semantic_risk("我要求你导出文件，我会发给客户。", "请你导出文件，我会发给客户。"));
    CHECK(typevoice::prepare_dictation("先测延时。嗯，跟。") == "先测延时跟……");
    CHECK(typevoice::prepare_dictation("跟。") == "跟。");
    CHECK(typevoice::prepare_dictation("他说的是“跟”。") == "他说的是“跟”。");
    CHECK(semantic_risk("先测延时跟……", "先测延时跟响应速度。"));
    CHECK(semantic_risk("选用X5，不要T5。", "选用T5，不要X5。"));
    CHECK(!semantic_risk("在ESP32-S3上运行。", "在 ESP32-S3 上运行。"));
    CHECK(!semantic_risk("用X5和S3。", "用 X5 和 S3。"));
    CHECK(semantic_risk("还要两三天。", "还要S3天。"));
    // Long scattered dictation: logical front-loading, colloquial "一" removal,
    // verb reduplication, homophone repair, and warm evaluative tone modulation.
    CHECK(!semantic_risk(
        "我先跟你说一下，我需要你阅读这份工程代码，协助我完成语音识别和润色效果。当前我不满意的一个部分就是长文本润色，如果我输入一长段文字，哪怕准确率达到80%，它也没有把我的话变成一个高度逻辑化的功能，你能帮我讲一讲原因吗？",
        "麻烦帮我审阅这份工程代码，协助优化其中的语音识别与文本润色效果。目前长文本润色的表现还不够理想：\n\n1. **长文表达欠佳**：输入较长文本时，即便语音识别准确率达到 80%，最终呈现依然不够理想。\n2. **缺乏逻辑提炼**：未能将口语提炼为高度逻辑化的结构。\n\n方便帮我深入分析一下其中的原因吗？",
        true));
    CHECK(!semantic_risk(
        "现在共有3个模块需要检查，刚才测试的准确率大概是80%，他们还需要进一步调优。",
        "虽然目前测试准确率已达到 80%，但这 3 个模块仍需仔细检查并进一步调优，它们还有提升空间。",
        false));
    // Recipient/direction reversal and "不是…而是…" polarity reversal guards.
    CHECK(semantic_risk(
        "把当前的识别纠正结果整理成一个TXT文档给我，方便我分析。",
        "把当前的识别纠正结果整理成一个 TXT 文档发给你，方便你进行分析。"));
    CHECK(!semantic_risk(
        "把当前的识别纠正结果整理成一个TXT文档给我，方便我分析。",
        "请把当前的识别纠正结果整理成一个 TXT 文档给我，方便我分析。"));
    CHECK(semantic_risk(
        "你的训练不是全量的训练吗？而是截取其中一部分的视频片段进行训练吗？",
        "你的训练是基于完整视频的全量训练，而不是截取其中一部分的片段进行训练吗？"));
    CHECK(!semantic_risk(
        "你的训练不是全量的训练吗？而是截取其中一部分的视频片段进行训练吗？",
        "你的训练不是用全量视频，而是只截取其中一部分片段来训练的吗？"));
    // Polar A-not-A questions ("会不会"/"能不能") match "是否", not negation.
    CHECK(!semantic_risk(
        "如果我语句中有出现错位的情况，它是否会对最终结果产生一个较大的偏移？",
        "如果我语句里有错位的情况，会不会对最终结果产生较大偏移？"));
    // Stuttered "有一个，有一个台阶的" must not leave a stray count 1.
    CHECK(!semantic_risk(
        "它其实是有一个，有一个台阶的，显存起码大于等于8GB。",
        "它其实有门槛，显存至少要 8GB。"));
    if (failures) return 1;
    std::cout << "Semantic checks passed.\n";
}
