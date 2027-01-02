# Typevoice 人工纠错微调数据集（`data/corrections/`）

这里的 `corrections.jsonl` 是润色修改日志。每次在 **历史记录 → 润色纠错** 修改并保存正文，程序都会追加一条记录。**识别纠错** 只用于标注逐字稿，不会写入这份日志或个人记忆。

微调时建议从 **文档 → Typevoice → 训练数据** 取用最新的 `asr_sft.jsonl` 和 `polish_sft.jsonl`。详见[两种训练数据的格式](../../GUIDE.md#6-训练数据)。

客户端优先使用环境变量 `TYPEVOICE_CORRECTIONS_DIR` 指定的目录。未指定时，如果 `~/Python/Qwen3-ASR/TypevoiceDesktop/` 存在且可写，则使用其中的 `data/corrections/`。其他安装默认写入 `~/.local/share/typevoice/corrections/`。用于个人纠错记忆的 `memory.jsonl` 与训练样本分开保存。

## 字段说明

| 字段 | 说明 |
| :--- | :--- |
| `timestamp` | 纠错时间 |
| `language` | 识别语言 |
| `raw_text` | 语音识别（ASR）原始输出文本 |
| `polished_text` | 润色模型初次整理后的文本 |
| `corrected_text` | 人工纠正后的标准参考文本 |
| `messages` | 直接兼容 Qwen3 / LLaMA-Factory / Unsloth SFT 微调的对话格式 |

> 注：`*.jsonl` 已加入 `.gitignore`，仅保存在本地，不会随代码推送到公开仓库。
