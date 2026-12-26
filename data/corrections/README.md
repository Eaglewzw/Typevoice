# Typevoice 人工纠错微调数据集（`data/corrections/`）

当你在 Typevoice「历史记录」页面点击任意条目的 **「纠错」** 并修改正文保存后，系统会自动将完整的三元组对照数据追加到本目录的 `corrections.jsonl` 中（每行一条标准 JSONL）。

客户端优先使用环境变量 `TYPEVOICE_CORRECTIONS_DIR` 指定的目录。未指定时，如果 `~/Python/Qwen3-ASR/` 存在且可写，则使用其中的 `data/corrections/`。其他安装默认写入 `~/.local/share/typevoice/corrections/`。用于个人纠错记忆的 `memory.jsonl` 与训练样本分开保存。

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
