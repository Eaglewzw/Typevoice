# Typevoice 人工纠错微调数据集（`data/corrections/`）

当你在 Typevoice「历史记录」页面点击任意条目的 **「纠错」** 并保存后，系统会自动将完整的三元组对照数据追加到本目录的 `corrections.jsonl` 中（每行一条标准 JSONL）。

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
