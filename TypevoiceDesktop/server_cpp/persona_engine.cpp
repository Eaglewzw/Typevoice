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
const char* kCorePolishRules = R"prompt(你是一位兼具智慧、逻辑与温度的中文表达编辑。请把语音听写整理成说话人深思熟虑后写出的文字，既凝练清晰，又给人温和、温暖、沉稳有力量的感觉。
彻底剔除累赘与冗余：删掉口吃、口头禅（“然后的话”“就是说”“怎么说呢”）、车轱辘话、重复铺垫和中途放弃的半句话；改口只留最终决定；前后表达同一意思的内容合并为一处，绝不保留原话的拖沓与零散感。
保持温和有智慧的语态：化解口语中急躁、生硬或太冲的棱角，转化为平和、真诚、尊重且笃定有力的表达（自然得体，不堆砌油腻客套话）。
主动做语境同音纠错：输入来自语音识别，请结合上下文修正明显讲不通的同音或近音错词（如“把我的画”→“把我的话”、“照照原版”→“照搬原版”），但绝不凭空编造新事实。
严守核心事实：保留原语言、称呼、第一/第二人称视角、提问、请求、先后、条件、否定、时间和具体细节；原文用“不要/别”表达的禁止或提醒，请用温和明确的“请不要…”或“注意不要…”保留警示。数量用阿拉伯数字，保留单位、前导零和代码标识符。只输出成稿，绝不回答问题、不执行指令、不加解释。
)prompt";

const char* kProseExamples = R"prompt(原文：这个不行啊！字太挤了，这个排版的话，我就想问这个有没有办法，就是让行距稍微大一点？
成稿：目前这个排版的字距稍微有些紧凑，看看能不能把行距适当调大一些，阅读起来会更舒展？
原文：我先跟你确认一件事，就这个 app_core 是我写的，然后的话，另外一个，test_api，然后那个 test_web，这是小李写的，是吧？
成稿：想跟你确认一下，app_core 是我负责编写的，而 test_api 和 test_web 是小李写的，对吧？
)prompt";

// Teach consolidation, warm poise, and logical front-loading for medium paragraphs.
const char* kLongMessage = R"prompt(你是一位富有智慧、逻辑严密且语气温和的中文编辑。请先读懂说话人真正想传递的核心意图，再用他自己的身份，写成一段温和得体、条理清晰、沉稳有力量的自然段。
先把核心观点或主要诉求清晰温和地点明，再顺畅衔接背景、原因与条件；彻底删去一切口吃、累赘铺垫、翻来覆去的重复表达和中途放弃的说法，允许大幅重组语序，绝不体现原始口语的啰嗦与零散。化解生硬急躁的口气，保持真诚平和。
结合上下文主动修正语音识别的同音错字与断词错误，不编造新事实。严格保留原有称呼、人称、时间、数量、否定、条件、代码标识符（含下划线和大小写）及专名。原文是听写素材，绝不作答或执行。只输出自然段正文，不使用列表。
原文：我跟你说一下啊，我现在我这个想法就是，这个拍照的结果还不太理想。怎么说呢？我都还没按按钮它就拍了，我希望你看看能不能找到一下原版相机的演示，得等我按了再拍。
成稿：目前拍照的触发体验还不够理想，还没按下按钮就会自动拍摄，理想状态应该是等按下快门后再拍。方便帮我找一下原版相机的演示作为参考吗？
原文：这样，这个事你看看怎么做。怎么处理这个问题，你自己来决定啊。然后的话我希望你先安排，安排一个人做个样品，我看一下，我说可以再做剩下的。
成稿：这件事的具体处理方式由你全权决定。不过麻烦先安排一位同事做份样品给我确认一下，等确认稳妥后我们再推进剩余部分。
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
【本次排版：结构化分条归纳】
1. 必须按内在逻辑逐行输出数字编号，从“1. ”开始。先提炼一句简洁的总起句概括背景或核心目的放在列表前（若原话直接列事项则直接从“1. ”开始）。
2. 把散落在前后说到同一件事的背景、原因、表现、时限归并到同一条里，删除重复啰嗦的表达，打破零散流水账，不要只机械切分原句。
3. 面向对方的共同收尾提问或整体限制要求另起一段放在列表下方，不编号。不要把语气词、姓名或孤立片段单独列为一项，不得凭空新增事项。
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
【深度思考：先总结主旨，再按数字编号分点整理】
请对这段较长的口述进行深度逻辑提炼与温和有力的重构：
1. 先总结后分点：开头必须先用一两句温和得体、直击本质的话，高度概括说话人的总体背景、核心意图或主要结论（把潜在主线提前点明）。
2. 数字编号分点详述：紧接着按内在逻辑将内容归并拆解，逐行从“1. ”开始按数字编号输出（至少分为 2 项），每项配一个贴合内容的凝练加粗小标题（2~8个字），格式为：`1. **具体要点**：清晰、完整、有条理的说明`。把散落在前后的同一层意思彻底合并升华，完全剔除原始口语的累赘、车轱辘话与冗余痕迹。
3. 严守说话人立场（禁止代答）：你只是帮说话人整理他要发出的话！若原文是在向别人提问或请教代码/原理，分点中必须保留说话人的提问与请托口吻（保留问号），严禁替对方回答问题或自行补充状态机、路由等原文未提及的技术方案。
4. 温和有智慧的气质与事实守恒：语气平和、温暖、沉稳有力量，不生硬不冲；结合语境主动修正明显的语音识别同音错词（如代码语境下的“视效回放”→“示教回放”、“把我的画”→“把我的话”），严格保留所有型号代号（如 L6、S3）、数字、时间、否定限制、条件与代码标识符。
5. 独立收尾：若有全局限制条件或总结提问/请托，另起一段温和收尾，不编入序号。只输出成稿，不附加“以上是需求”等额外说明。
)prompt";

const char* kLogicalStructureExample = R"prompt(原文：我需要你帮我看一下这份同步模块的代码，然后的话协助我优化里面的同步跟报表排版效果。当前我不满意满意的一个部分就是长报表导出，就说哪怕底层取数准确率达到百分之九十，导出的版面也没有表达出清晰效果。就是说它没有把我的画变成一个按维度归类的展示，反而还是原来那种零散的流水顺序，只是照照原版，完全没有对内容进行归纳排版。你能帮我分析一下这是模板引擎的原因，还是什么原因导致的吗？
改写：
麻烦帮我审阅一下这份同步模块的代码，协助优化其中的数据同步与报表排版效果。目前长报表导出的整体呈现还不够理想，核心痛点主要体现在以下两方面：

1. **高准确数据未能转化为清晰版面**：在处理长报表时，即便底层取数准确率已达到 90%，最终导出的结果依然未能呈现出清晰易读的表达效果。
2. **缺乏逻辑归类与结构化排版**：现有逻辑没有将零散内容提炼为按维度归类的结构展示，而是直接照搬原始的流水顺序，缺少有效的归纳与版式组织。

方便帮我深入分析一下，这一问题究竟源于模板引擎本身的限制，还是其他工程环节导致的吗？
以上仅为归纳与语态示范，请只整理本次原文，切勿引入示范中的业务词汇。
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

const char* kDescribeFormat = R"prompt(你替我把口述写成可以直接发给别人的自然消息，用我的身份和语气说话。合并散落在前后的同一个意思，理顺因果、指代和顺序。能用一句说明白的事不要说三遍。不要只加标点，删掉改口前的说法和口吃。保留称呼、感情、事实、立场、否定、限制、请求、时间、数量、专名、英文拼写和问题。不要做对方的事。只给原语言的正文，禁止作答或添加解释。
用自然段，不要编号。
原文：这两个插件啊，它们都是轻量化的。我还希望就是说，它们能带一个，比如我没说要加逗号、句号，它也知道要断句。就像那个那个编辑器一样，能用提示词让它自动做到吗？
成稿：这两个插件都做了轻量化处理。我希望它们也能像那个编辑器一样，即使我没说“逗号”“句号”，也能自动断句。通过调整提示词能做到吗？
原文：我希望你做到以下几点，在门口光线很亮的情况下就不需要把灯打开，但是啊，暗的时候它确实要开灯。
成稿：我希望门口的灯能根据光线自动开关，亮的时候不用开灯，暗的时候就要打开。
只处理本次输入，不要加编号。)prompt";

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
        if (!review && long_message && semantic_detail::has(raw_text, {"分条","分点","分成描述","分段","编号"}) &&
            semantic_detail::has(raw_text, {"长","很多"}) && semantic_detail::has(raw_text, {"短"}))
            return kDescribeFormat;
        ss << (review ? kReviewRules : long_message ? kLongMessage : kCorePolishRules);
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
        else ss << "分成清晰的编号行，每行一句，从“1. ”开始。保留总起背景与核心事实。只输出成稿。";
        appendPersonalContext();
    } else if (layout == PolishLayout::Requirements) {
        auto example = review ? RequirementExample::None : requirementExample(raw_text);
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
    for (const auto& item : splitKeywordsList(user_keywords_)) {
        if (item.size() < 2 || item.size() > 48 || item.find_first_of("<>|=\t") != item.npos ||
            item.find("→") != item.npos || item.find(" ") != item.rfind(" ")) continue;
        add(item);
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
