#include "persona_engine.h"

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
        {"保留“X五”和`S三`。", "保留“X五”和`S三`。"},
        {"关于主主主板和那个MCU这部分", "关于主板和那个MCU这部分"},
        {"关于主主板和主主控的设计", "关于主板和主控的设计"},
        {"我我我想看看这个这个这个设计。", "我想看看这个设计。"},
        {"首先我我建议把这这这个接口留下。", "首先我建议把这个接口留下。"},
        {"然后然后我们我们试试。", "然后我们试试。"},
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
    };

    int failed = 0;
    using typevoice::PolishLayout;
    const struct { const char* spoken; PolishLayout route; } layouts[] = {
        {"东哥，你看一下配图行不行？", PolishLayout::Paragraph},
        {"不要分点，今天有几个问题，页面打开得很慢，登录的时候还经常报错。", PolishLayout::Paragraph},
        {"昨天试了一下，图片有点模糊，页面打开也太慢，导出的报告还少了一列。", PolishLayout::Adaptive},
        {"东哥，之前那一版更真实，尤其是之前的颜色，换成现在这个色调就太像动画了。", PolishLayout::Adaptive},
        {"第一，先把文件复制过来；第二，确认备份完成再修改。", PolishLayout::Numbered},
        {"请帮我分条列出先备份，再升级。", PolishLayout::Numbered},
        {"我需要你修改 README，第一，附上数据集链接；第二，展示模型架构。", PolishLayout::Requirements},
    };
    for (const auto& [spoken, route] : layouts) {
        if (typevoice::polishLayout(spoken) != route) {
            std::cerr << "Unexpected layout: " << spoken << "\n";
            ++failed;
        }
        const auto prompt = persona.buildSystemPrompt(spoken);
        auto missing = [&](const char* text) { return prompt.find(text) == std::string::npos; };
        if (missing("【自适应分点排版规则（核心）】") || missing("东哥、贴图、配图、Typeless、Qwen3") ||
            missing("我明天上午十点半有个会") || missing("导出报表时偶尔会少一列数据") ||
            missing("这版感觉不如之前引用的黑色原版")) {
            std::cerr << "Missing shared rules or examples.\n";
            ++failed;
        }
    }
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
    const auto total = std::size(cases) + 1 + std::size(layouts) * 2;
    std::cout << total - failed << "/" << total << " dictation checks passed.\n";
    return failed != 0;
}
