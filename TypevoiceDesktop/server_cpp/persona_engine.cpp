#include "../common/correction_memory.h"
#include "../common/school_labels.h"
#include "../common/history_text.h"
#include "../common/semantic_guard.h"
#include "persona_engine.h"
#include "dictation_text.h"
#include "term_corrections.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <set>
#include <sstream>
#include <thread>
#include <unordered_set>

namespace fs = std::filesystem;

namespace typevoice {

namespace {

std::string trimStr(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string readWholeFile(const std::string& path) {
    std::ifstream f(path);
    if (!f) return "";
    std::ostringstream ss;
    ss << f.rdbuf();
    return trimStr(ss.str());
}

void writeWholeFile(const std::string& path, const std::string& content) {
    std::ofstream f(path, std::ios::trunc);
    if (f) f << content;
}

bool isEnglishStopword(const std::string& low) {
    static const std::unordered_set<std::string> kStop = {
        "the", "and", "for", "that", "this", "with", "from", "have", "are", "was",
        "not", "but", "you", "all", "can", "one", "out", "use", "get", "has", "had",
        "its", "our", "too", "yes", "now", "how", "why", "who", "what", "when",
        "is", "it", "to", "in", "on", "of", "at", "by", "or", "an", "as", "be",
        "do", "if", "no", "so", "up", "we", "me", "my", "he", "ok", "okay", "um", "uh",
        "there","here","please","then","they","them","would","will","like","could","should","just",
        "well","yeah","hello","thanks","thank","some","your","does","don","into","about",
        "been","were","she","his","her","which","also","very","only","more","their","than","any","us",
        "today","tomorrow","yesterday","good","morning","evening","again","because","where"
    };
    return kStop.count(low) > 0;
}

std::vector<std::string> splitKeywordsList(const std::string& raw) {
    std::vector<std::string> items;
    std::string cur;
    for (size_t i = 0; i <= raw.size(); ++i) {
        bool is_sep = (i == raw.size());
        if (!is_sep) {
            char c = raw[i];
            if (c == ',' || c == ';' || c == '\n' || c == '\r') {
                is_sep = true;
            } else if (i + 2 < raw.size() &&
                       ((raw[i] == '\xEF' && raw[i + 1] == '\xBC' && raw[i + 2] == '\x8C') ||   // ，
                        (raw[i] == '\xE3' && raw[i + 1] == '\x80' && raw[i + 2] == '\x81'))) {  // 、
                is_sep = true;
                i += 2;
            }
        }
        if (is_sep) {
            std::string t = trimStr(cur);
            if (!t.empty()) items.push_back(t);
            cur.clear();
        } else {
            cur.push_back(raw[i]);
        }
    }
    return items;
}

const char* kDefaultAppRules =
    "terminal => 保持原意精准，正确拼写英文命令、路径与参数\n"
    "code => 表达平和清晰、逻辑严密，中英混说自然，准确保留变量名与专业术语\n"
    "chat => 语气真诚温和、自然有温度，剔除啰嗦冗余，不用生硬套话\n"
    "browser => 表达平和清晰，准确拼写专有名词\n"
    "docs => 表达温和得体、条理清晰、语句凝练通顺";

std::string classifyAppCategory(const std::string& raw_app) {
    std::string low = toLowerAscii(trimStr(raw_app));
    if (low.empty()) return "";
    if (low.find("term") != std::string::npos || low.find("kitty") != std::string::npos ||
        low.find("alacritty") != std::string::npos || low.find("wezterm") != std::string::npos ||
        low.find("konsole") != std::string::npos || low.find("tilix") != std::string::npos ||
        low.find("tmux") != std::string::npos) {
        return "terminal";
    }
    if (low.find("code") != std::string::npos || low.find("cursor") != std::string::npos ||
        low.find("clion") != std::string::npos || low.find("pycharm") != std::string::npos ||
        low.find("idea") != std::string::npos || low.find("vim") != std::string::npos ||
        low.find("zed") != std::string::npos || low.find("antigravity") != std::string::npos) {
        return "code";
    }
    if (low.find("wechat") != std::string::npos || low.find("weixin") != std::string::npos ||
        low.find("qq") != std::string::npos || low.find("telegram") != std::string::npos ||
        low.find("slack") != std::string::npos || low.find("discord") != std::string::npos ||
        low.find("feishu") != std::string::npos || low.find("lark") != std::string::npos ||
        low.find("dingtalk") != std::string::npos) {
        return "chat";
    }
    if (low.find("firefox") != std::string::npos || low.find("chrome") != std::string::npos ||
        low.find("chromium") != std::string::npos || low.find("edge") != std::string::npos ||
        low.find("brave") != std::string::npos) {
        return "browser";
    }
    if (low.find("wps") != std::string::npos || low.find("libreoffice") != std::string::npos ||
        low.find("obsidian") != std::string::npos || low.find("notion") != std::string::npos ||
        low.find("typora") != std::string::npos || low.find("thunderbird") != std::string::npos) {
        return "docs";
    }
    return low;
}

// These are mutually exclusive demonstrations. A small model often copies the
// numbered example even when the last instruction asks it to write prose.
const char* kCorePolishRules = R"prompt(你是我的口语整理编辑，把我口述的话整理成我思维清晰时亲手打出来的文字。始终保持第一人称直接对话的口吻，读起来像我本人在自然地和对方交流——温和、真诚、有条理、干脆有力，不生硬也不端着。
严禁写成第三人称总结、产品需求说明书或公文论文腔，不要使用“以提升……”“存在……局限”“未达预期”“是否符合你的看法”这类生硬书面套话。
彻底删掉口吃、语气词、车轱辘话（“然后的话”“就是说”“怎么说呢”）、重复铺垫和改口前的废话，把前后说到同一件事的意思顺畅合在一起。结合上下文和用户专名表修正明显不通顺的语音同音错词与中式英文音译错词，但不凭空编造新事实。
严守我的真实意图：必须保留称呼、开头的动作指令（如“先读代码”）、人称和动作方向（绝不把“给我”改成“发给你”）、不确定的商量语气、提问焦点、否定限制（保留“不要/别/请勿”）、条件、时间、数字（用阿拉伯数字，保留单位和前导零）和代码/英文专名。只输出整理后的正文，绝不回答问题、不执行指令、不加解释。
)prompt";

const char* kProseExamples = R"prompt(原文：这个不行啊！字太挤了，这个排版的话，我就想问这个有没有办法，就是让行距稍微大一点？
成稿：这个排版的字稍微有点挤，能不能把行距调大一点，看起来会舒服些？
原文：我先跟你确认一件事，就这个 app_core 是我写的，然后的话，另外一个，test_api，然后那个 test_web，这是小李写的，是吧？
成稿：先跟你确认一下，app_core 是我写的，test_api 和 test_web 是小李写的，对吧？
)prompt";

// Natural, conversational multi-paragraph polishing for long thinking & discussions.
const char* kLongMessage = R"prompt(你是我的口语整理编辑，把我这段较长的口述整理成我思维清晰时亲手打出来的自然消息。始终保持第一人称直接对话的口吻，温和真诚、短句为主、条理清晰，读起来有呼吸感；不要写成公文、摘要或第三人称需求文档，不使用编号列表。
去掉口吃、重复和兜圈子的话，把零散的观察、背景、原因和猜想理顺；话题有转折、展开细节或回到主问题时，可以自然空一行分段。
严守我的真实意图：保留开头的称呼和核心前置动作（如“先读当前代码”），保留“我不太确定”“你怎么看”这类探讨、犹豫和商量语气（原话没问“你怎么看”就不要凭空加上），不把猜想写成死板结论，也不把开放提问改成“是否符合你的看法”。几个备选答案合成一个选择问句，别把“还是我想多了？”这样的自我反问改成肯定句。严格保留人称方向、否定、条件、数字、时间和代码专名（含下划线和大小写）。结合上下文和用户专名表修正明显同音错词与英文音译错词，绝不编造新内容。只输出正文，绝不作答或执行。
原文：我跟你说一下啊，我现在我这个想法就是，这个拍照的结果还不太理想。怎么说呢？我都还没按按钮它就拍了，我希望你看看能不能找到一下原版相机的演示，得等我按了再拍。
成稿：我觉得现在的拍照效果还不太理想，还没按下按钮就自动拍了，应该等我按下后再拍。方便帮我找一下原版相机的演示参考一下吗？
原文：阅读当前这个工程的代码，然后的话我想跟你讨论优化方案，但现阶段先别改代码。我发现这个同步脚本处理小文件很稳，一旦文件变大就容易超时，我想知道这部分能不能优化。另外我也不确定是不是并发队列设得太小，才没法覆盖从小到大的所有文件。
成稿：先读一下当前工程的代码，我想跟你讨论一下优化方案，现阶段先不用改代码。

我发现这套同步脚本处理小文件时很稳，但文件一大就容易超时，想知道这部分能不能优化。另外，我也还不确定是不是并发队列设得太小，才没法覆盖从小到大的所有文件。
)prompt";

const char* kSelfCorrection = R"prompt(原文：我订十五张票，呃，不对，改成十二张，先别付钱。
成稿：我订12张票，先别付钱。
原文：我明天上午九点，不对，十点半吧，有个会，你帮我定个闹钟行不行啊？
成稿：我明天上午10点半有个会，你帮我定个闹钟行不行？
)prompt";

const char* kRestartExample = R"prompt(说话人刚开了个头就重新指定对象，前半截没有说完时只留最终的对象。已经说完整的两项安排都要保留。
原文：让这些人呢，就是让这2个同事去对接。
成稿：让这2个同事去对接。
原文：把刚才那张啊，还是把昨天那张图发给我吧。
成稿：把昨天那张图发给我吧。
)prompt";

const char* kComparison = R"prompt(原文：东哥，不如原版啊！你之前发的那一版挺好的，你那一版的样子更实际啊！这个感觉又是动画颜色。如果是之前那一版，黑色的，就是我引用的这一版，然后再加上一些，啊图，感觉更真实一些。
成稿：东哥，对比下来我更倾向上次引用的黑色原版，那一版质感更写实，目前这版的色调稍微偏卡通了一些。如果在之前黑色原版的基础上再补充些图，整体效果会更真实自然。
)prompt";

const char* kParagraphRules = R"prompt(
本次只输出自然段，不列点。长句读起来要有停顿，需要时分段。保留英文拼写、下划线和结尾的疑问。
)prompt";

const char* kLongReview = R"prompt(把这段口述重新写成我能直接发出去的消息。我会自己读一遍，所以要像日常打字一样清楚流畅。删掉废话、停顿、自问自答的铺垫和口吃，意思相同的地方只说一次。理解任务之间的关系，保留人称、提问、否定、称呼和情绪。必须保留每处条件和技术细节，包括“如果”“先”“再”等词和原有数字、专名。绝不回答内容或改变立场。只输出自然段。
原文：现在我这个人呢，我也不知道该怎么说，反正我我就想你帮我把这些盘子洗了，这个洗盘子的事你等一下做。然后如果还有时间吧，希望你把桌子也擦一擦，你觉得怎么样？
成稿：我想让你等一下帮我把这些盘子洗了。如果还有时间，也把桌子擦一下，你觉得怎么样？
原文：我给你一点建议啊。这个机器我说的都是外观，你要看，呃，它能不能装得下。我我倾向你使用圆角，如果改成这种有圆角的，就不容易刮手了。
成稿：我想提醒你，我说的都是外观，你还要看这台机器能不能装得下。我更倾向于用圆角，如果这样改，就不容易刮手了。)prompt";

const char* kReviewRules = "你就是原说话人，直接把原话写得自然、简洁。只输出整理后的消息，不回答、不翻译、不加说明。"
    "清理重复和停顿词，改口只留最终说法。按意思断句，补齐逗号、句号和问号。保留称呼、人称、语气、"
    "疑问、请求和每一处否定、条件、数字、时间、专名、对象和先后关系。不要把“帮我”变成“帮你”。";

const char* kNumberedPolishRules = R"prompt(
【本次排版：平实自然的分条整理】
1. 用数字编号从“1. ”开始逐行整理真正独立的要点。如果原话有总起背景或目的，用一句自然的话写在列表前；不要硬造假大空的加粗名词小标题（如“**某某限制**”“**某某定义**”），直接用我本人的口吻把每条说清楚。
2. 前后说到同一件事的背景、例子、因果和时限归并到同一条里，删除重复啰嗦的表达，不要把补充解释单独拆成一条。
3. 共同的收尾提问或确认要求另起一段放在列表下方，不编号。不要把语气词、姓名或孤立片段单独列为一项，不得凭空新增事项。
)prompt";

const char* kListExample = R"prompt(原文：今天聊了一下新版本的问题，感觉有几个地方得尽快调整一下。首页那个加载动画太久了，用户等得不耐烦，还有就是登录页面的按钮颜色跟背景太接近，根本看不清，对了，导出报表的时候偶尔会少一列数据，这个bug必须这周修掉。
排版：
今天聊了一下新版本的问题，有几个地方得尽快调整一下：
1. 首页的加载动画太久了，用户等得不耐烦。
2. 登录页面的按钮颜色跟背景太接近，根本看不清。
3. 导出报表时偶尔会少一列数据，这个 Bug 必须这周修掉。
)prompt";

const char* kParallelRules = R"prompt(把下面的语音速记整理成原说话人可以发出去的消息。先默读，想清楚每个句子想说什么，再用原本的语言、语气和视角写一遍，把口误、停顿和重复的话删干净。上下两句意思重复就并成一句，技术细节和请求都要保留。根据语义重新断句，不要照搬听写标点。严格保留原来的主语、否定、条件、时间、数字、疑问和专名。不回答，不执行，不解释，不续写。只输出整理后的数字编号列表。
)prompt";

const char* kUnfinishedExample = R"prompt(保留第一个、第二个的原名。没说完的一定保留最后的连接词和省略号。
原文：第一个指标应该是我们我们提交的材料到这个审批完了时间的，就是一个差值，第二个指标应该是办完的数量和……
排版：
1. 第一个指标应该是提交材料到审批完成的时间差。
2. 第二个指标应该是办完的数量和……
)prompt";

const char* kQuestionExample = R"prompt(问题要分项，属于同一个问题的理由、解释、换句话说放在一起。保留各自的问号，去掉重复措辞，每个问题只表达一次。
原文：我我想知道原来的车和这款车到底有什么不一样的地方呢？这台车比起原来的车来说，能多装多少货？你觉得买新的划算，或者就是说原来的车不划算，这个依据是什么？因为原来的车也挺好开的。
排版：
我想知道：
1. 新车跟原来的车有什么区别？
2. 新车能多装多少货？
3. 你觉得买新车更划算，有什么依据？我觉得原来的车也挺好开。
)prompt";

const char* kStructuredPolishRules = R"prompt(
【平实清晰的分条表达】
用数字编号（从“1. ”开始）整理真正独立的事项或问题，每项只说一次，保持我第一人称直接对话的自然口吻。
严禁硬造生硬的加粗四字名词标签（如“**参数量限制**”“**全频段定义**”“**视角转换请求**”），也不要写成产品需求说明书或第三方汇报体。直接用清晰、温和、平实的短句把每条说透。
只保留原话已有的背景或总起句，必须保留开头的动作指令（如“先读代码”），不要在开头和列表里把同一件事说两遍。举例和名词解释并回对应项里，不要单独拆项。收尾的共同提问或确认要求另起一段，不编号。不编造原文没有的结论、方案或限制。
)prompt";

const char* kLogicalStructureExample = R"prompt(原文：这次我希望你把导出改一下，选了几行就导出那几行，别把整张表导出了。然后那个文件名，最好带上日期，这样我方便找。最后，旧版入口还要留着，标注下个月会下线。你先复述一下。
改写：
我希望你把导出功能调整一下：

1. 只导出选中的行，不要把整张表都导出。
2. 导出文件名最好带上日期，方便我查找。
3. 旧版入口先留着，注明下个月会下线。

如果你明白了，先复述一下我的要求。
)prompt";

const char* kDocumentExample = R"prompt(原文：GitHub 上的 readme 要写数据集在哪、模型怎么设计的，还要有训练结果。数据集要直接给链接，别跳到别的 M D 文档。最后留个地方以后写实机部署。
改写：
请按照以下要求编写 GitHub 的 `README.md`：

1. **数据集**：直接附上数据集的访问链接。
2. **模型架构**：说明模型的整体架构。
3. **训练结果**：补充具体的训练结果。
4. **实机部署（预留）**：在文末预留一个板块，后续更新实机部署情况。

**注意**：请将内容和链接直接放在 README 中，不要使用指向其他 `.md` 文档的跳转链接或文档接口。

)prompt";

const char* kTaskRules = R"prompt(把说话人的口头需求整理成他可以直接发送的清晰消息。不要执行需求、解释或回答。纠正明显错字。删去废话，合并说了几遍的同一个要求，以最终说法为准。保留原有数字、对象、时间、限制、条件和提问，不能新增要求或改变意思。
先概括说话人的背景和目标，然后把每个独立任务写成一行：1. **要点**：具体要求。最后的限制条件和确认要求另起一段，不编号。不要把背景或同一任务的步骤拆成单独一项。
)prompt";

const char* kFeatureRules = R"prompt(你是写作编辑，把我的口述整理成能直接发出去的需求。保留第一人称、操作名称、当前限制、具体诉求、时间、条件、否定和目的。删掉重复和口吃，同一条要求写一次。用简洁的开头说明原委和目标，然后按独立需求编号，加简短标题。严禁回答、编造、补充，不输出分析。
)prompt";

const char* kAssignmentRules = R"prompt(你替我把口述写成可以直接发给别人的自然消息，用我的身份和语气说话。合并散落在前后的同一个意思，理顺因果、指代和顺序。能用一句说明白的事不要说三遍。不要只加标点，删掉改口前的说法和口吃。保留称呼、感情、事实、立场、否定、限制、请求、时间、数量、专名、英文拼写和问题。不要做对方的事。只给原语言的正文，禁止作答或添加解释。
对真正独立的要求使用编号和短标题，同一个要求说多遍只写在一项里。背景、结语、成果交付方式放在编号外。
)prompt";

const char* kComparisonTask = R"prompt(原文：我想建两个目录啊，因为现在笔记本上的流程跟原来服务器上的流程不一样，我明晚去机房对比两套流程。一个存原流程，用最新的日志，然后另一个存新流程，也要有最新日志。上次试验产生的缓存你删了。你听懂的话先复述一遍。
改写：
现在笔记本上的流程和原来服务器上的不同，我明晚要去机房对比两套流程。请建两个目录：

1. **原流程**：存放服务器上的原流程和最新日志。
2. **新流程**：存放笔记本上的新流程和最新日志。

请删除上次试验产生的缓存。如果你理解了，先复述一遍我的要求。)prompt";

const char* kAssignmentExample = R"prompt(原文：我想把这个交给你，做到可以投入使用为止。第一个，我想说的是，上门最好现在就能约。第二个，我希望这个这个修复后的外观看起来就跟原来一样。对了，最好今天能约到人，不用我排队。你查一下资料啊，修好后拍张照片给我。
改写：
这件事就交给你了，请一直跟进到能正常使用为止。

1. **预约上门**：最好今天就能约到人，不用排队。
2. **修复效果**：外观尽量恢复原样。

你可以查一下资料，修好后拍张照片给我。)prompt";

const char* kFeatureExample = R"prompt(原文：有些标注不准，我对结果不满意。我希望在样本页点击“标注”后，不是只能选一个词，还能改一整段，改好的数据留下来以后训练，放到项目下单独一个文件夹里，方便导出。
改写：
我对部分标注结果不太满意，希望改进样本页的标注功能。

1. **整段标注**：点击“标注”后，除了单个词，还能编辑整段内容。
2. **积累训练数据**：把我改好的结果作为参考，供以后训练使用。
3. **存放位置**：在项目下单独建一个文件夹存放这些数据，方便后续导出。)prompt";

const char* kLearnSystemPrompt =
    "你是用户语言风格分析助手。请根据用户的多条真实语音听写历史，提炼用户的个人语言习惯和高频关键词。\n"
    "只学习语气和用词，不学习分条、编号或格式。不要学习口癖、语气词、结巴或重复表达。\n"
    "请严格按以下两行格式输出，不要输出任何多余解释：\n"
    "STYLE: <用不超过60个中文字概括用户的语气、表达节奏和中英混用习惯，例如：直白干脆、技术口吻、中英混说、自然清晰、不用客套公文腔>\n"
    "KEYWORDS: <用英文逗号分隔的8~15个用户常提到的专有名词、技术词或高频核心词，如 Typevoice, Typeless, Linux, C++, GPU, GUI>";

}  // namespace

PersonaEngine::PersonaEngine() = default;

std::string PersonaEngine::personaDir() const {
    const char* home = std::getenv("HOME");
    return home ? (std::string(home) + "/.local/share/typevoice/persona") : "/tmp/typevoice_persona";
}

std::string PersonaEngine::historyPath() const {
    const char* home = std::getenv("HOME");
    return home ? (std::string(home) + "/.local/share/typevoice/history.tsv") : "";
}

void PersonaEngine::load() {
    std::lock_guard<std::mutex> lk(mtx_);
    std::string dir = personaDir();
    std::error_code ec;
    fs::create_directories(dir, ec);

    user_keywords_ = readWholeFile(dir + "/keywords.txt");
    style_profile_ = readWholeFile(dir + "/style_profile.txt");
    app_rules_ = readWholeFile(dir + "/app_rules.txt");
    if (app_rules_.empty()) {
        app_rules_ = kDefaultAppRules;
        writeWholeFile(dir + "/app_rules.txt", app_rules_);
    }
    std::string meta = readWholeFile(dir + "/meta.conf");
    if (!meta.empty()) {
        std::istringstream iss(meta);
        std::string line;
        while (std::getline(iss, line)) {
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = trimStr(line.substr(0, eq));
            std::string v = trimStr(line.substr(eq + 1));
            if (k == "auto_learn") auto_learn_ = (v != "false" && v != "0");
            else if (k == "style_locked") style_locked_by_user_ = (v == "true" || v == "1");
        }
    }

    std::string learned_kw = readWholeFile(dir + "/auto_keywords.txt");
    llm_learned_keywords_ = splitKeywordsList(learned_kw);

    loadHistoryLocked();

    std::cout << "[Typevoice Persona] Loaded " << history_texts_.size()
              << " history utterances, " << splitKeywordsList(user_keywords_).size()
              << " custom keywords, style_profile="
              << (style_profile_.empty() ? "(not learned yet)" : "ready") << std::endl;
}

void PersonaEngine::loadHistoryLocked() {
    history_texts_.clear();
    term_counts_.clear();
    mixed_names_.clear();

    std::string hpath = historyPath();
    if (hpath.empty()) return;
    std::ifstream f(hpath);
    if (!f) return;

    std::string line;
    while (std::getline(f, line)) {
        if (line.empty()) continue;
        // Format: 7 cols (id\tdate\ttime\tlang\tms\ttext\traw_text), 6 cols, or legacy 4 cols
        std::vector<size_t> tabs;
        size_t pos = 0;
        while (tabs.size() < 6) {
            size_t t = line.find('\t', pos);
            if (t == std::string::npos) break;
            tabs.push_back(t);
            pos = t + 1;
        }
        std::string text;
        if (tabs.size() >= 6) {
            text = decode_history_text(trimStr(line.substr(tabs[4] + 1, tabs[5] - tabs[4] - 1)));
        } else if (tabs.size() >= 5) {
            text = trimStr(line.substr(tabs[4] + 1));
        } else if (!tabs.empty()) {
            text = trimStr(line.substr(tabs.back() + 1));
        }
        if (text.size() >= 6) {
            history_texts_.push_back(text);
            mineKeywordsFromTextLocked(text);
        }
    }
    // Keep most recent 250 utterances in memory
    if (history_texts_.size() > 250) {
        history_texts_.erase(history_texts_.begin(),
                             history_texts_.begin() + static_cast<std::ptrdiff_t>(history_texts_.size() - 250));
    }
}

void PersonaEngine::mineKeywordsFromTextLocked(const std::string& text) {
    if (text.find("=>") != text.npos || text.find("->") != text.npos || text.find("→") != text.npos) return;
    const bool mixed = std::any_of(text.begin(), text.end(), [](unsigned char c) { return c >= 0xe0; });
    // Mine English / technical words & acronyms (e.g., Typevoice, Typeless, Linux, GPU, C++, GGML, GitHub)
    std::string cur;
    for (size_t i = 0; i <= text.size(); ++i) {
        unsigned char c = (i < text.size()) ? static_cast<unsigned char>(text[i]) : 0;
        if (std::isalnum(c) || c == '+' || c == '#' || c == '-' || c == '.' || c == '_') {
            cur.push_back(static_cast<char>(c));
        } else {
            while (!cur.empty() && (cur.front() == '.' || cur.front() == '-')) cur.erase(cur.begin());
            while (!cur.empty() && (cur.back() == '.' || cur.back() == '-')) cur.pop_back();
            bool has_alpha = std::any_of(cur.begin(), cur.end(), [](unsigned char ch) { return std::isalpha(ch); });
            if (cur.size() >= 2 && cur.size() <= 24 && has_alpha) {
                std::string low = toLowerAscii(cur);
                if (!isEnglishStopword(low)) {
                    term_counts_[cur] += 1;
                    if (mixed && cur.front() >= 'A' && cur.front() <= 'Z') mixed_names_.insert(cur);
                }
            }
            cur.clear();
        }
    }
}

std::string PersonaEngine::buildAutoKeywordsStringLocked() const {
    std::vector<std::string> merged;
    std::unordered_set<std::string> seen;

    auto addUnique = [&](const std::string& kw) {
        std::string low = toLowerAscii(trimStr(kw));
        if (low.empty() || seen.count(low)) return;
        seen.insert(low);
        merged.push_back(trimStr(kw));
    };

    // Prioritize LLM-distilled domain keywords first
    for (const auto& kw : llm_learned_keywords_) {
        addUnique(kw);
        if (merged.size() >= 15) break;
    }

    // Add high-frequency technical/English terms appearing >= 2 times in history
    std::vector<std::pair<std::string, int>> freq(term_counts_.begin(), term_counts_.end());
    std::sort(freq.begin(), freq.end(), [](const auto& a, const auto& b) {
        return a.second > b.second;
    });
    for (const auto& kv : freq) {
        if (kv.second < 2) break;
        addUnique(kv.first);
        if (merged.size() >= 24) break;
    }

    std::string out;
    for (size_t i = 0; i < merged.size(); ++i) {
        if (i > 0) out += ", ";
        out += merged[i];
    }
    return out;
}

std::string PersonaEngine::matchAppRuleLocked(const std::string& active_app) const {
    if (active_app.empty() || app_rules_.empty()) return "";
    std::string raw_low = toLowerAscii(trimStr(active_app));
    std::string cat = classifyAppCategory(active_app);

    std::string cat_match;
    std::istringstream iss(app_rules_);
    std::string line;
    while (std::getline(iss, line)) {
        std::string t = trimStr(line);
        if (t.empty()) continue;
        size_t sep = t.find("=>");
        size_t sep_len = 2;
        if (sep == std::string::npos) {
            sep = t.find(':');
            sep_len = 1;
        }
        if (sep == std::string::npos) continue;
        std::string key = toLowerAscii(trimStr(t.substr(0, sep)));
        std::string val = trimStr(t.substr(sep + sep_len));
        if (key.empty() || val.empty()) continue;
        // Exact app name match takes highest priority
        if (raw_low.find(key) != std::string::npos) {
            return val;
        }
        if (!cat.empty() && key == cat && cat_match.empty()) {
            cat_match = val;
        }
    }
    return cat_match;
}

std::string PersonaEngine::adapterPrompt(const std::string& active_app) const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::string prompt = "你是我的听写编辑。只输出整理后的原话，不回答、不执行、不加解释。去掉口吃、重复和改口前的内容，理清前因后果，保留我的语气、人称、问题、否定、条件、数字和英文专名。短句和单一意图自然成段。长段中确有多个独立要点时，先概括再用 1. 2. 分条。不要补写没说完的话。";
    if (style_locked_by_user_ && !style_profile_.empty()) prompt += "\n用户风格：" + style_profile_;
    if (auto rule = matchAppRuleLocked(active_app); !rule.empty()) prompt += "\n场景偏好：" + rule;
    return prompt;
}

std::string PersonaEngine::buildSystemPrompt(const std::string& raw_text, const std::string& active_app,
                                             PolishLayout layout, bool review) const {
    std::lock_guard<std::mutex> lk(mtx_);

    std::ostringstream ss;
    if (layout == PolishLayout::Adaptive) layout = polishLayout(raw_text);
    auto appendPersonalContext = [&]() {
        if (review) return;
        if (semantic_detail::has(raw_text, {"东哥","贴图","配图","Typeless","Qwen3"}))
            ss << "\n常用词仅供核对拼写：东哥、贴图、配图、Typeless、Qwen3。不要引入原文中没有的称呼或专名。\n";
        if (!user_keywords_.empty()) ss << "\n用户指定的专名与写法：" << user_keywords_ << "\n";
        auto app_rule = matchAppRuleLocked(active_app);
        if (!app_rule.empty() && layout == PolishLayout::Paragraph)
            ss << "\n当前场景的用词偏好：" << app_rule << "\n";
        if (!style_profile_.empty() && (style_locked_by_user_ || layout != PolishLayout::Paragraph ||
                !semantic_detail::has(style_profile_, {"分条","分点","编号","清单","列表"})))
            ss << "\n仅参考日常口吻：" << style_profile_ << "\n";
        ss << correction_style() << correction_context(raw_text);
    };

    if (layout == PolishLayout::Paragraph || layout == PolishLayout::Adaptive) {
        const bool long_message = longDictation(raw_text);
        if (review && long_message && !semantic_detail::has(raw_text, {"如果","假如","除非","只有","不对","改成"}))
            return kLongReview;
        const bool discuss_format = !review && long_message &&
            semantic_detail::has(raw_text, {"分条","分点","分成描述","分段","编号"}) &&
            semantic_detail::has(raw_text, {"长","很多"}) && semantic_detail::has(raw_text, {"短"});
        ss << (review ? kReviewRules : long_message ? kLongMessage : kCorePolishRules);
        if (discuss_format) ss << "\n本次是在讨论何时分条或编号，请用自然段直接整理原话，不要加编号，保留原文关键对比词。\n";
        if (!review) {
            if (!long_message) {
                const bool restart = (raw_text.starts_with("让") && raw_text.find("，就是让") != raw_text.npos) ||
                                     (raw_text.starts_with("把") && raw_text.find("，还是把") != raw_text.npos);
                ss << (restart ? kRestartExample : kProseExamples);
            }
            if (semantic_detail::has(raw_text, {"原版","之前那","之前的版本","这一版","那一版"}) &&
                !semantic_detail::has(raw_text, {"照搬","照着","照照"}))
                ss << kComparison;
            appendPersonalContext();
        }
        if (semantic_detail::has(raw_text, {"不对","改成","说错","改一下","应该是"})) ss << kSelfCorrection;
        if (!long_message || review) ss << kParagraphRules;
    } else if (layout == PolishLayout::Numbered) {
        if (!review && raw_text.ends_with("……"))
            return std::string(kParallelRules) + kUnfinishedExample;
        if (!review && questionCount(raw_text)) return std::string(kParallelRules) + kQuestionExample;
        ss << (review ? kReviewRules : kCorePolishRules) << kNumberedPolishRules;
        if (semantic_detail::has(raw_text, {"一是","二是","个原因","个理由"}))
            ss << "原文：我今天不去，一是我还要值班，二是赶不上末班车。\n排版：\n我今天不去：\n1. 我还要值班。\n2. 赶不上末班车。\n";
        else if (!review) ss << kListExample;
        else ss << "只给独立事项编号。同一个意思只写一次，背景、举例和收尾放在编号外。只输出成稿。";
        appendPersonalContext();
    } else if (layout == PolishLayout::Requirements) {
        auto detected = requirementExample(raw_text);
        auto example = (review && detected != RequirementExample::Comparison) ? RequirementExample::None : detected;
        switch (example) {
            case RequirementExample::Document:
                ss << kTaskRules << "示例：\n" << kDocumentExample << "\n以上是示例。只处理本次输入。";
                break;
            case RequirementExample::Feature:
                ss << kFeatureRules << "示例：\n" << kFeatureExample << "\n以上仅为示例，只输出本次原文的改写成稿，不加额外说明。";
                break;
            case RequirementExample::Comparison:
                ss << kAssignmentRules << kComparisonTask;
                break;
            case RequirementExample::Assignment:
                ss << kAssignmentRules << kAssignmentExample;
                break;
            default:
                ss << (review ? kReviewRules : kCorePolishRules) << kStructuredPolishRules;
                if (longDictation(raw_text) && !hasSpokenNumbering(raw_text))
                    ss << "\n示例：\n" << kLogicalStructureExample;
                else if (!review)
                    ss << kNumberedPolishRules << kListExample;
                else
                    ss << kNumberedPolishRules;
        }
        appendPersonalContext();
    }

    return ss.str();
}

std::vector<std::string> PersonaEngine::recognitionTerms(bool automatic) const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<std::string> terms;
    std::unordered_set<std::string> seen;
    auto add = [&](const std::string& item) {
        if (terms.size() < 24 && seen.insert(toLowerAscii(item)).second) terms.push_back(item);
    };
    // Manual spellings (including Chinese names) get the token budget first.
    const auto user_items = splitKeywordsList(user_keywords_);
    for (const auto& item : user_items) {
        if (item.size() < 2 || item.size() > 48 || item.find_first_of("<>|=\t") != item.npos ||
            item.find("→") != item.npos || item.find(" ") != item.rfind(" ")) continue;
        add(item);
    }
    // Also promote clean English/technical RHS targets from mapping rules ("拍给局=>package")
    // so a single correction rule strengthens ASR decoding as well as post-replacement.
    for (const auto& item : user_items) {
        size_t sep = item.find("=>");
        size_t sep_len = 2;
        if (sep == std::string::npos) { sep = item.find("->"); sep_len = 2; }
        if (sep == std::string::npos) { sep = item.find("\xE2\x86\x92"); sep_len = 3; }
        if (sep == std::string::npos) continue;
        std::string rhs = trimStr(item.substr(sep + sep_len));
        if (rhs.size() < 2 || rhs.size() > 48 ||
            !std::isalpha(static_cast<unsigned char>(rhs.front())) ||
            rhs.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-+#") != rhs.npos ||
            isEnglishStopword(toLowerAscii(rhs))) continue;
        add(rhs);
    }
    if (!automatic || terms.size() == 24) return terms;
    // A small technical vocabulary works even with no history. Never promote
    // free-form LLM suggestions without independent frequency evidence.
    for (const char* word : {"package","node","topic","launch","debug","agent","GitHub","README"}) add(word);
    static const std::unordered_set<std::string> technical = {
        "docker","linux","python","cmake","cuda","ros","git","gazebo","ubuntu","kernel","driver",
        "compiler","runtime","server","client","token","prompt","llama","ggml","qwen","typescript"
    };
    std::vector<std::pair<std::string,int>> ranked;
    for (const auto& [word, count] : term_counts_) {
        if (count < 2 || word.empty() || word.size() > 24 || isEnglishStopword(toLowerAscii(word)) ||
            !std::isalpha(static_cast<unsigned char>(word.front())) ||
            word.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-+#") != word.npos)
            continue;
        // Require code-like spelling, or a recurring word also identified
        // as a technical term by the local keyword extractor.
        // A capitalized spelling can also be a product name, but don't
        // promote ordinary sentence openings from English dictation.
        const auto low = toLowerAscii(word);
        bool code = word.find_first_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-+#", 1) != word.npos;
        if (!code && !mixed_names_.contains(word) && !technical.contains(low) &&
            std::none_of(llm_learned_keywords_.begin(), llm_learned_keywords_.end(),
                         [&](const auto& s) { return toLowerAscii(s) == low; })) continue;
        ranked.emplace_back(word, count);
    }
    std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    for (const auto& [word, count] : ranked) add(word);
    return terms;
}

std::string PersonaEngine::applyUserReplacements(const std::string& text, bool polish) const {
    if (text.empty()) return text;

    std::string out = normalize_dictation(format_school_labels(text), polish);

    std::vector<std::pair<std::string, std::string>> rules;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        for (const auto& item : splitKeywordsList(user_keywords_)) {
            size_t sep = item.find("=>");
            size_t sep_len = 2;
            if (sep == std::string::npos) {
                sep = item.find("->");
                sep_len = 2;
            }
            if (sep == std::string::npos) {
                sep = item.find("\xE2\x86\x92");  // UTF-8 "→"
                sep_len = 3;
            }
            if (sep == std::string::npos) continue;
            std::string lhs = trimStr(item.substr(0, sep));
            std::string rhs = trimStr(item.substr(sep + sep_len));
            if (!lhs.empty() && !rhs.empty() && lhs != rhs) {
                rules.emplace_back(std::move(lhs), std::move(rhs));
            }
        }
    }
    return replace_terms(out, rules);
}

void PersonaEngine::saveLocked() const {
    std::string dir = personaDir();
    std::error_code ec;
    fs::create_directories(dir, ec);

    writeWholeFile(dir + "/keywords.txt", user_keywords_);
    writeWholeFile(dir + "/style_profile.txt", style_profile_);
    writeWholeFile(dir + "/app_rules.txt", app_rules_);

    std::string auto_kw_str;
    for (size_t i = 0; i < llm_learned_keywords_.size(); ++i) {
        if (i > 0) auto_kw_str += ", ";
        auto_kw_str += llm_learned_keywords_[i];
    }
    writeWholeFile(dir + "/auto_keywords.txt", auto_kw_str);

    std::ostringstream meta;
    meta << "auto_learn=" << (auto_learn_ ? "true" : "false") << "\n"
         << "style_locked=" << (style_locked_by_user_ ? "true" : "false") << "\n";
    writeWholeFile(dir + "/meta.conf", meta.str());
}

void PersonaEngine::recordUtterance(const std::string& final_text, const LlmCallFn& llm_fn) {
    bool should_learn = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        std::string t = trimStr(final_text);
        if (t.size() < 6) return;

        history_texts_.push_back(t);
        if (history_texts_.size() > 250) {
            history_texts_.erase(history_texts_.begin());
        }
        mineKeywordsFromTextLocked(t);
        ++new_since_learn_;

        if (auto_learn_ && new_since_learn_ >= 5 && history_texts_.size() >= 5) {
            new_since_learn_ = 0;
            should_learn = true;
        }
    }

    if (should_learn && llm_fn && !learning_in_progress_.exchange(true)) {
        std::thread([this, llm_fn]() {
            std::string summary;
            learnFromHistory(llm_fn, summary);
            learning_in_progress_.store(false);
        }).detach();
    }
}

void PersonaEngine::maybeInitialLearnAsync(const LlmCallFn& llm_fn) {
    bool need_init = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        need_init = auto_learn_ && style_profile_.empty() && history_texts_.size() >= 3;
    }
    if (need_init && llm_fn && !learning_in_progress_.exchange(true)) {
        std::thread([this, llm_fn]() {
            std::string summary;
            learnFromHistory(llm_fn, summary);
            learning_in_progress_.store(false);
        }).detach();
    }
}

bool PersonaEngine::learnFromHistory(const LlmCallFn& llm_fn, std::string& out_summary) {
    if (!llm_fn) return false;

    std::vector<std::string> recent;
    bool style_locked = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        // Reload history.tsv in case the desktop app added/edited entries
        loadHistoryLocked();
        style_locked = style_locked_by_user_;
        if (history_texts_.empty()) return false;
        size_t start = (history_texts_.size() > 25) ? (history_texts_.size() - 25) : 0;
        recent.assign(history_texts_.begin() + static_cast<std::ptrdiff_t>(start), history_texts_.end());
    }

    std::ostringstream user_msg;
    user_msg << "以下是用户最近的语音听写记录（共 " << recent.size() << " 条）：\n";
    for (size_t i = 0; i < recent.size(); ++i) {
        user_msg << (i + 1) << ". " << recent[i] << "\n";
    }
    user_msg << "\n请提炼用户的 STYLE 和 KEYWORDS。 /no_think";

    std::string resp = llm_fn(kLearnSystemPrompt, user_msg.str(), 256);
    if (resp.empty()) return false;

    std::string new_style;
    std::string new_kws;
    std::istringstream iss(resp);
    std::string line;
    while (std::getline(iss, line)) {
        std::string t = trimStr(line);
        if (t.rfind("STYLE:", 0) == 0 || t.rfind("STYLE：", 0) == 0) {
            size_t pos = t.find(':');
            if (pos == std::string::npos) pos = t.find("：");
            new_style = trimStr(t.substr(pos + (t[pos] == ':' ? 1 : 3)));
        } else if (t.rfind("KEYWORDS:", 0) == 0 || t.rfind("KEYWORDS：", 0) == 0) {
            size_t pos = t.find(':');
            if (pos == std::string::npos) pos = t.find("：");
            new_kws = trimStr(t.substr(pos + (t[pos] == ':' ? 1 : 3)));
        }
    }

    if (new_style.empty() && new_kws.empty()) return false;

    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!new_style.empty() && !style_locked) {
            style_profile_ = new_style;
        }
        if (!new_kws.empty()) {
            auto parsed = splitKeywordsList(new_kws);
            if (!parsed.empty()) {
                llm_learned_keywords_ = std::move(parsed);
            }
        }
        saveLocked();
        out_summary = style_profile_;
    }

    std::cout << "[Typevoice Persona] Updated local style and keywords." << std::endl;
    return true;
}

PersonaSnapshot PersonaEngine::getSnapshot() const {
    std::lock_guard<std::mutex> lk(mtx_);
    PersonaSnapshot snap;
    snap.auto_learn = auto_learn_;
    snap.keywords = user_keywords_;
    snap.auto_keywords = buildAutoKeywordsStringLocked();
    snap.style_profile = style_profile_;
    snap.app_rules = app_rules_;
    snap.history_count = static_cast<int>(history_texts_.size());
    return snap;
}

void PersonaEngine::updateUserSettings(bool auto_learn,
                                       const std::string& keywords,
                                       const std::string& style_profile,
                                       bool style_manually_edited,
                                       const std::string& app_rules,
                                       bool update_app_rules) {
    std::lock_guard<std::mutex> lk(mtx_);
    auto_learn_ = auto_learn;
    user_keywords_ = trimStr(keywords);
    if (update_app_rules) {
        std::string trimmed_rules = trimStr(app_rules);
        app_rules_ = trimmed_rules.empty() ? std::string(kDefaultAppRules) : trimmed_rules;
    }
    std::string trimmed_style = trimStr(style_profile);
    if (trimmed_style != style_profile_) {
        style_profile_ = trimmed_style;
        style_locked_by_user_ = style_manually_edited && !style_profile_.empty();
    } else if (style_profile_.empty()) {
        style_locked_by_user_ = false;
    }
    saveLocked();
}

}  // namespace typevoice
