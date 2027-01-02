#include "persona_engine.h"
#include "dictation_text.h"

#include <cstdlib>
#include <iostream>

int main() {
    // Keep prompt checks independent of the user's private correction memory.
    if (setenv("HOME", "/dev/null", 1) != 0) return 1;
    typevoice::PersonaEngine persona;
    const struct { const char* spoken; const char* expected; } cases[] = {
        {"请用S三控制X五。", "请用S3控制X5。"},
        {"保留H三和T五的名称。", "保留H3和T5的名称。"},
        {"S三、X五、ESP三十二和RK三五八八。", "S3、X5、ESP32和RK3588。"},
        {"第一版S三芯片，先测两三天。", "第一版S3芯片，先测两三天。"},
        {"第一步先检查两项指标，第二轮再跑十六步。", "第一步先检查2项指标，第二轮再跑16步。"},
        {"4乘以一个未知数。", "4乘以一个未知数。"},
        {"保留“X五”和`S三`。", "保留“X五”和`S三`。"},
        {"关于主主主板和那个MCU这部分", "关于主板和那个MCU这部分"},
        {"关于主主板和主主控的设计", "关于主板和主控的设计"},
        {"我我我想看看这个这个这个设计。", "我想看看这个设计。"},
        {"首先我我建议把这这这个接口留下。", "首先我建议把这个接口留下。"},
        {"然后然后我们我们试试。", "然后我们试试。"},
        {"把原原文整理成一个一个文档。", "把原文整理成一个文档。"},
        {"这些编号一个一个来。", "这些编号一个一个来。"},
        {"没有就是没有。", "没有就是没有。"},
        {"哈哈哈，谢谢，慢慢想想，好好看看。", "哈哈哈，谢谢，慢慢想想，好好看看。"},
        {"我说的是“主主主板”和`主主主板`。", "我说的是“主主主板”和`主主主板`。"},
        {"周三一起看一下第一版，等一会儿。", "周三一起看一下第一版，等一会儿。"},
        {"第一个和第二个一样，再来一个。", "第一个和第二个一样，再来一个。"},
        {"一点儿也不贵，再大一点。", "一点儿也不贵，再大一点。"},
        {"一一对应，两三天，三四个人，七八十块钱。", "一一对应，两三天，三四个人，七八十块钱。"},
        {"这里有十二块主板、二十四个接口和三十二个按键。", "这里有12块主板、24个接口和32个按键。"},
        {"主板上留两个接口，另外再加三个按键。", "主板上留2个接口，另外再加3个按键。"},
        {"明天下午三点半开会，预算三千五百元。", "明天下午3点半开会，预算3500元。"},
        {"二〇二六年十二月二十六日上午九点零五分", "2026年12月26日上午9点05分"},
        {"下午六点三十分，等十五分钟。", "下午6点30分，等15分钟。"},
        {"显示屏七点九英寸，内存十六G，完成了百分之八十。", "显示屏7.9英寸，内存16G，完成了80%。"},
        {"版本二点五点一，功耗十二瓦，电压五伏，电流两安。", "版本2.5.1，功耗12瓦，电压5伏，电流2安。"},
        {"百分之零点零五，六十FPS，五千克，四百毫秒。", "0.05%，60FPS，5千克，400毫秒。"},
        {"瑞芯微三五八八，分辨率是一千二百八十乘四百。", "瑞芯微3588，分辨率是1280×400。"},
        {"RK三五八八S，编号零零三三，型号二零四零。", "RK3588S，编号0033，型号2040。"},
        {"验证码幺幺幺零零八，数字三三三。", "验证码111008，数字333。"},
        {"电话一三八零零一三八零零零。", "电话13800138000。"},
        {"一万二千三百四十五元，三百零五台设备。", "12345元，305台设备。"},
        {"九八五、二幺幺和双一流", "985、211和双一流"},
        {"一个接口、第一代、第三次实验、三思而后行。", "一个接口、第一代、第三次实验、三思而后行。"},
        {"双十一活动，五一假期，十一月。", "双十一活动，五一假期，11月。"},
        {"1280×400，Qwen3-4B，16GB，V2.5.1，007。", "1280×400，Qwen3-4B，16GB，V2.5.1，007。"},
        {"这是一份文件，一段文字，等一下。", "这是一份文件，一段文字，等一下。"},
        {"先别发，看看这两个版本。", "先别发，看看这2个版本。"},
        {"这个版本一定要和上个版本一样。", "这个版本一定要和上个版本一样。"},
        {"十分满意，十分钟后再看。", "十分满意，10分钟后再看。"},
        {"三分之一、三位一体、二次元、一点一滴。", "三分之一、三位一体、二次元、一点一滴。"},
        {"明天下午三点三十开会。", "明天下午3点30开会。"},
        {"再等一刻钟，四点一刻开始。", "再等一刻钟，4点一刻开始。"},
        {"额定功率五千瓦，电池两千毫安时。", "额定功率5千瓦，电池2000毫安时。"},
        {"扣除一百二，预算一千五。", "扣除一百二，预算一千五。"},
        {"两三块钱，七八十元，三四GB。", "两三块钱，七八十元，三四GB。"},
        {"预算两三千元，数量三四个。", "预算两三千元，数量三四个。"},
        {"型号为零七，编号为零零五。", "型号为07，编号为005。"},
        {"分辨率一千二百八十乘以四百。", "分辨率1280×400。"},
        {"这个这个数字是十二，数量是二十四。", "这个数字是12，数量是24。"},
        {"这很很很好，太太太好了！", "这很好，太好了！"},
        {"谢谢谢谢，哈哈哈好好玩。", "谢谢谢谢，哈哈哈好好玩。"},
        {"修改C 加加和c加加的推理代码，别动“C 加加”。", "修改C++和C++的推理代码，别动“C 加加”。"},
        {"是否可以用 F P G A 而不是 N P U，再给我一个 T X T 文档，R A 你怎么看？", "是否可以用 FPGA 而不是 NPU，再给我一个 TXT 文档，RA 你怎么看？"},
        {"A B 测试和 D V 包别乱合。", "A B 测试和 D V 包别乱合。"},
    };

    int failed = 0;
    using typevoice::PolishLayout;
    const struct { const char* spoken; PolishLayout route; } layouts[] = {
        {"东哥，你看一下配图行不行？", PolishLayout::Paragraph},
        {"不要分点，今天有几个问题，页面打开得很慢，登录的时候还经常报错。", PolishLayout::Paragraph},
        {"昨天试了一下，图片有点模糊，页面打开也太慢，导出的报告还少了一列。", PolishLayout::Paragraph},
        {"东哥，之前那一版更真实，尤其是之前的颜色，换成现在这个色调就太像动画了。", PolishLayout::Paragraph},
        {"我先确认一件事情，仓库里的 client_windows 是官方的，剩下的 demo_ros_1 和 demo_ros_2 都是我们写的，对吗？", PolishLayout::Paragraph},
        {"小张，能不能把文件发给小陈、小王、小刘，明天上午开会用？", PolishLayout::Paragraph},
        {"我希望这条很长的话不要分条，第一，别拆开，第二，把几个要求写成一段。", PolishLayout::Paragraph},
        {"提交后出现问题是因为没有更新缓存，清掉就可以了吗？", PolishLayout::Paragraph},
        {"第一版和第二版你觉得哪个好？", PolishLayout::Paragraph},
        {"第一个指标和第二个指标有什么关系？", PolishLayout::Paragraph},
        {"第一个指标是统计界面打开前的等待时间，第二个指标是统计打开后的平均帧率。", PolishLayout::Numbered},
        {"第一个 score 应该是判断图片里有没有人，第二个 score 应该是判断人物有没有移动。", PolishLayout::Numbered},
        {"第一个模块负责生成每天的计划，第二个程序负责把计划分发给负责执行的同事。", PolishLayout::Requirements},
        {"我想问一个问题，以前我从来没想过要换工作，最近开始对别的行业有兴趣。究竟该继续深耕，还是说，换个方向试试？我一直认为坚持很重要，但又觉得自己喜欢新鲜事物。你怎么看？", PolishLayout::Paragraph},
        {"我想知道为什么这句话会被分条？其实只是句子有点长，分条不合适。你能解释一下为什么它会被分条吗？", PolishLayout::Paragraph},
        {"我想聊聊这个设计。昨天我看了原来的效果，也试了一下今天的版本，前者看起来更有层次，后者看起来更简单，但是我更喜欢之前的质感，因为它用的留白比较多，读起来也很舒服。", PolishLayout::Adaptive},
        {"今天的测试发现几个问题。打开主页总是白屏，切换到登录页时按钮又点不了，导出最近的记录时日期那列会变成空白，另外还需要检查保存时会不会覆盖昨天的内容。", PolishLayout::Adaptive},
        {"我想知道厂房预计要到什么时候交付？仓库的使用面积究竟有多大？将来我们的设备应该怎么运到二楼？因为过道太窄了。", PolishLayout::Numbered},
        {"周一是开会，周二是出差，我能不能周三再过去？", PolishLayout::Paragraph},
        {"一、安装环境。二、检查版本。三、启动服务。", PolishLayout::Numbered},
        {"有两个地方要改，首页图片很久才出来需要压缩，另外登录按钮的颜色要调深一点。", PolishLayout::Numbered},
        {"导出压缩包时目录结构丢了好几层，登录页面的按钮看不清字，编辑器里给代码加注释的快捷键和系统快捷键冲突。", PolishLayout::Adaptive},
        {"第一，先把文件复制过来；第二，确认备份完成再修改。", PolishLayout::Numbered},
        {"请帮我分条列出先备份，再升级。", PolishLayout::Numbered},
        {"我需要你修改 README，第一，附上数据集链接；第二，展示模型架构。", PolishLayout::Requirements},
        {"我希望你对这个文件夹做一个分类，一个是当前电脑上运行的软件，一个是原理图和PCB在一起的文件夹，还有一个是键盘固件的文件夹。", PolishLayout::Requirements},
        {"我需要你阅读这份工程单，然后的话协助我完成这里面的语音识别和润色的效果。当前我不满意满意的一个部分就是这个润色的效果，如果我输入一长段文字，哪怕语音识别的准确率达到80%，但是润色它并没有表达出好的效果，没有把我的画变成高度逻辑化或者分条展示的功能，反而只是照照你的版。你能帮我分析一下这是为什么吗？", PolishLayout::Adaptive},
        {"阅读当前的一个工程文件代码，我希望你对这个工程文件代码做一些优化，但现阶段我不要求你对它进行修改，是跟我讨论方案，我发现它只能检测远距离小目标，我不能确定是否是由于参数量小导致它无法覆盖全频段。", PolishLayout::Paragraph},
        {"另外，我不知道你这个模型的参数量上限是否决定了它只能做远距离目标的检测，如果需要的话，你可以增加参数量，让它从远到近都能识别到。", PolishLayout::Paragraph},
    };
    for (const auto& [spoken, route] : layouts) {
        if (typevoice::polishLayout(spoken) != route) {
            std::cerr << "Unexpected layout: " << spoken << "\n";
            ++failed;
        }
        const auto prompt = persona.buildSystemPrompt(spoken);
        const bool numbered = route == PolishLayout::Numbered || route == PolishLayout::Requirements;
        if ((prompt.find("数字编号") != prompt.npos) != numbered ||
            (!numbered && prompt.find("\n1. ") != prompt.npos)) {
            std::cerr << "Cross-contaminated prompt: " << spoken << "\n";
            ++failed;
        }
    }
    size_t extra = 0;
    auto check = [&](bool ok, const char* msg) {
        ++extra;
        if (!ok) { std::cerr << msg << "\n"; ++failed; }
    };
    auto shortPrompt = persona.buildSystemPrompt("我明天上午9点，不对，10点半开会。");
    check(shortPrompt.find("10点半有个会") != shortPrompt.npos, "Missing correction demonstration");
    check(persona.buildSystemPrompt("东哥，之前那版更真实。").find("黑色原版") != shortPrompt.npos,
          "Missing comparison demonstration");
    check(persona.buildSystemPrompt("请把几项任务分条列出。").find("导出报表时") != shortPrompt.npos,
          "Missing list demonstration");
    check(persona.buildSystemPrompt("文档第一，型号，第二，链接，第三，参数。").find(".md") == shortPrompt.npos,
          "Unrelated link constraint");
    using typevoice::layoutMatches;
    using typevoice::spokenList;
    check(spokenList("有两个地方要改，首页图片需要压缩，另外，登录按钮颜色要调深。") ==
          "有两个地方要改：\n1. 首页图片需要压缩。\n2. 登录按钮颜色要调深。", "Declared pair with a boundary");
    check(spokenList("有两个问题，等大家都到了我们再聊。").empty(), "Unexpanded pair");
    check(typevoice::parallelIntent("请把表头对齐，另外还需要检查导出文件的编码。"), "Separate actions");
    check(!typevoice::parallelIntent("我在想，这个问题，你怎么看，然后，我也想听听你的意见。"), "Pauses aren't actions");
    check(typevoice::groupListContext("1. 备份文档。\n2. 例如，先保存合同。\n3. 核对账单。\n4. 你怎么看？")
          == "1. 备份文档。例如，先保存合同。\n2. 核对账单。\n\n你怎么看？", "Keep examples and closing outside the count");
    check(typevoice::groupListContext("1. 备份文档。\n2. 例如，先保存合同。") ==
          "1. 备份文档。\n2. 例如，先保存合同。", "Do not turn an inferred list into a one-item list");
    std::string longThought = "最初我是想在空闲时间学一门乐器，试过很多办法，也听过不少朋友的意见，一直觉得每天抽一点时间坚持下去就可以了。"
                              "但我发现最近自己越来越关注练习的时间，反而忘了弹琴本身的乐趣，有点担心是不是太在意进度了。我想听听你的建议。";
    auto broken = typevoice::paragraphBreaks(longThought);
    check(broken.find("。\n\n但我") != broken.npos &&
          typevoice::paragraphBreaks(broken) == broken, "Natural paragraph at a change of perspective");
    auto choice = typevoice::prepare_choices("该早点出发，还是说？晚点走，还说改天呢？但我又觉得大家想早点走，还说我是太着急了。");
    check(typevoice::reflectiveAlternative(choice),
          "Keep a reflective question after a broken spoken choice");
    check(typevoice::prepare_choices("他说今天出发，还说我是领队。") == "他说今天出发，还说我是领队。",
          "Keep reported speech intact");
    check(typevoice::reflectiveAlternative("大家都这么想，还是说，只有我这样？") &&
          !typevoice::reflectiveAlternative("我还是我。你怎么看？"), "Distinguish reflection from assertion");
    check(typevoice::fixListHeading("1. 两件事：\n2. 检查电源。\n3. 核对尺寸。\n\n你觉得呢？", 2)
          == "两件事：\n1. 检查电源。\n2. 核对尺寸。\n\n你觉得呢？", "Heading with shared closing question");
    check(!typevoice::adapter_keeps_details("我倾向在本地运行。", "只能在本地运行。"), "Invented restriction");
    check(!typevoice::adapter_keeps_details("你在做仿真。", "我在做仿真。"), "Task owner changed");
    check(!typevoice::adapter_keeps_details("在你下载时，先看日志。", "我在下载时先看日志。"), "Time clause owner changed");
    check(!typevoice::adapter_keeps_details("请替换 vision detector。", "请替换旧模型。"), "Lost technical term");
    check(typevoice::adapter_keeps_details("用 data loader。", "用 DataLoader。"), "English word joining");
    check(typevoice::adapter_keeps_details("只能本地运行。", "只能在本地运行。"), "Explicit limitation");
    check(!typevoice::adapter_keeps_details("用了多少条数据？", "用了什么数据？"), "Lost quantity question");
    check(typevoice::adapter_keeps_details("用了多少条数据？", "用了几条数据？"), "Quantity paraphrase");
    check(!typevoice::adapter_keeps_details("把红色方块放上去", "把方块放上去"), "Lost color");
    check(!typevoice::adapter_keeps_details("看看坐姿", "看看座子"), "Learned homophone substitution");
    check(typevoice::finish_dictation("主板上有 2 个接口，测 10 次。") ==
          "主板上有 2个接口，测 10次。", "Spaces inside Chinese counts");
    check(typevoice::finish_dictation("保留“2 个”和`10 次`，S3 个性设置。") ==
          "保留“2 个”和`10 次`，S3 个性设置。", "Quoted spaces and model names");
    check(persona.adapterPrompt("").find("不回答") != std::string::npos &&
          persona.adapterPrompt("").find("独立要点") != std::string::npos, "Adapter dictation prompt");
    check(typevoice::finish_dictation("打开GitHub查看demo_core的README。") ==
          "打开 GitHub 查看 demo_core 的 README。", "Chinese-English boundaries");
    check(typevoice::finish_dictation("文件是/app/新建目录/README.md，原话“打开GitHub”。") ==
          "文件是/app/新建目录/README.md，原话“打开GitHub”。", "Path and quoted speech");
    check(typevoice::finish_dictation("16GB内存，芯片RK3588，功耗12W。") ==
          "16GB内存，芯片 RK3588，功耗12W。", "Units and model numbers");
    check(typevoice::finish_dictation("分条时别硬分1234。") ==
          "分条时别硬分成 1、2、3、4。", "Numbering discussed as an example");
    check(typevoice::finish_dictation("编号1234，要分成123个组。") ==
          "编号1234，要分成123个组。", "Literal ID or measured count");
    check(!layoutMatches("1.导出文件。\n2.更新数据。", PolishLayout::Paragraph), "Unspaced markers");
    check(!layoutMatches("1. 查看项目。\n2. 对吗？", PolishLayout::Numbered), "Orphan question");
    check(!layoutMatches("1. 查看项目。\n2. 然后，demo_core。", PolishLayout::Numbered), "Identifier fragment");
    check(!layoutMatches("1. 查看项目。\n3. 看下进度。", PolishLayout::Numbered), "Broken numbering");
    check(!layoutMatches("1. 说明用途。\n2. 展示结果。", PolishLayout::Numbered, false, 3), "Missing task");
    check(!layoutMatches("1. 查明原因。", PolishLayout::Paragraph), "Unexpected numbering");
    check(!layoutMatches("比较一下：\n- 甲\n- 乙", PolishLayout::Paragraph), "Unexpected bullets");
    check(layoutMatches("1.2 版本什么时间发布？", PolishLayout::Paragraph), "Decimal mistaken for marker");
    check(layoutMatches("1. 米\n2. 油", PolishLayout::Numbered, true), "Explicit grocery list");
    check(layoutMatches("两件事：\n1. 给客户发邮件。\n2. 核对上周的账单。\n\n这样可以吗？", PolishLayout::Numbered), "Valid list");
    check(typevoice::fixListHeading("1. 要改的地方：  \n2. 修复登录。\n3. 替换图片。", 2)
            == "要改的地方：\n1. 修复登录。\n2. 替换图片。", "Heading counted as a task");
    check(typevoice::normalizeListFormat("核心问题如下：\n- **加载慢**：需要压缩图片。\n- **按钮浅**：深色模式下看不清。")
            == "核心问题如下：\n1. **加载慢**：需要压缩图片。\n2. **按钮浅**：深色模式下看不清。", "Bullet list normalization");
    check(typevoice::normalizeListFormat("1、先备份数据。\n2、重启新服务。")
            == "1. 先备份数据。\n2. 重启新服务。", "Chinese index normalization");
    check(spokenList("第一版很好看，第二版更清晰。").empty(), "Ordinal versions");
    check(spokenList("第一个指标和第二个指标都要保留。").empty(), "A pair is not necessarily two items");
    check(spokenList("第一个指标是等待时间，第二个指标是运行时间跟……") ==
          "1. 第一个指标是等待时间。\n2. 第二个指标是运行时间跟……", "Cut-off list");
    auto questions = "我想知道设备现在每小时到底能生产多少台？日常维护的成本一般是多少？运输途中应该怎么避免外壳损伤？因为外壳很薄。";
    check(typevoice::questionCount(questions) == 3 &&
          typevoice::numberedQuestions(spokenList(questions), 3), "Questions with an explanation");
    check(!typevoice::numberedQuestions("1. 你觉得呢？\n2. 已经处理好了。", 2), "Question answered");
    check(!typevoice::questionCount("这个工具到底是什么时候开发的？这个工具到底是什么时候开发的？这个工具到底是什么时候开发的？"),
          "Repeated question");
    check(!typevoice::questionCount("你觉得图片用什么颜色好？用蓝色？对吧？"), "Conversational follow-up");
    check(spokenList("第一，导出日志。第二，保存备份。这样可以吗？") ==
          "1. 导出日志。\n2. 保存备份。\n\n这样可以吗？", "Tail question moved into the list");
    check(spokenList("步骤是，先关掉电源，然后更换电池，最后重新通电。", 3) ==
          "步骤是：\n1. 关掉电源。\n2. 更换电池。\n3. 重新通电。", "Lost step");
    for (auto [raw, expected] : cases) {
        auto result = persona.applyUserReplacements(raw);
        if (result != expected || persona.applyUserReplacements(result) != result) {
            std::cerr << raw << " -> " << result << " (expected " << expected << ")\n";
            ++failed;
        }
    }
    if (persona.applyUserReplacements("主主主板有十二个接口，十六G，百分之八十。", false)
            != "主主主板有十二个接口，16G，80%。") {
        std::cerr << "Disabled polishing changed dictation or lost basic formatting.\n";
        ++failed;
    }
    const auto total = std::size(cases) + extra + 1 + std::size(layouts) * 2;
    std::cout << total - failed << "/" << total << " dictation checks passed.\n";
    return failed != 0;
}
