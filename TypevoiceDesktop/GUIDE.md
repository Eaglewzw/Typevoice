# Linux 安装与构建指南

## 1. 下载模型

Typevoice 面向 x86-64 Linux 的 X11 会话。默认使用与 [Windows 分支](https://github.com/Eaglewzw/Typevoice/tree/feat/windows-native) 相同的两份 GGUF，下载约 6.78 GB。权重独立于安装包，下载完成后可离线听写。

| 用途 | 权重 | 下载大小 |
| --- | --- | --- |
| 语音识别 | [qwen3-asr-1.7b-q4_1.gguf](https://huggingface.co/Jaffe2718/Qwen3-ASR-GGUF) | 2.50 GB |
| 文本润色 | [Qwen3-4B-Q8_0.gguf](https://huggingface.co/Qwen/Qwen3-4B-GGUF) | 4.28 GB |

下文的命令均在仓库的 `TypevoiceDesktop/` 目录内执行。请先在仓库根目录运行 `cd TypevoiceDesktop`。脚本支持断点续传，按固定版本校验 SHA-256。重复执行时会校验已有文件。

```bash
bash packaging/download_models.sh
```

下载脚本和安装版默认使用 `~/.local/share/typevoice/models/`。两份模型和可选的个人 LoRA 均可放在这里，移动源码目录不影响加载。服务还支持安装目录下的 `usr/models/` 和 `/opt/typevoice/models/`。如需自定义目录，请在下载脚本和两个推理服务中设置相同的 `TYPEVOICE_MODEL_DIR` 绝对路径。也可用 `QWEN3_ASR_MODEL` 和 `TYPEVOICE_POLISH_MODEL` 分别指定文件。

从旧版迁移时，请先将 GGUF 文件移至上述用户目录，用 `systemctl --user cat qwen3-asr-server typevoice-polisher qwen3-typeless` 检查旧的环境变量覆盖配置。移除指向工程的模型和纠错目录设置，并更新 LoRA 的路径。执行 `systemctl --user daemon-reload` 和 `systemctl --user restart qwen3-typeless` 后生效。

### 可选的高精度识别权重

默认下载仍为 Q4_1 和润色模型。要单独下载另一份 1.7B 识别权重，可任选下面一条。中断后重新执行同一条命令，会从 `.part` 文件续传，校验成功才改名。

```bash
bash packaging/download_models.sh --asr q8_0 --asr-only    # 约 3.20 GB
bash packaging/download_models.sh --asr f16 --asr-only     # 约 4.71 GB
```

服务启动时优先使用 `-m` 或 `--model` 指定的路径，其次是 `QWEN3_ASR_MODEL`。自动查找按 F16、Q8_0、Q4_1 的顺序选择 1.7B 权重，最后兼容 0.6B Q8_0。已有进程需要重新启动才会换模型。指定文件时请确保文件可用，显存不足或权重损坏不会自动重试另一份模型。

## 2. 安装与验证

使用与本机 CPU、显卡和运行库兼容的包。CUDA 构建需要对应的驱动和 CUDA 运行库。没有 CUDA 运行库时可以按下节构建 CPU 版本。

```bash
sudo apt install ./dist/typevoice_1.1.0_amd64.deb
typevoice-setup
systemctl --user status qwen3-typeless qwen3-asr-server typevoice-polisher
curl -fsS http://127.0.0.1:8000/health
```

在首页点击 **测试中文样例**。正常情况下，最近记录会显示“甚至出现交易几乎停滞的情况。”导入的音频和测试样例只写入历史。导入支持 16 位 PCM WAV、单声道或双声道、8–96 kHz，时长上限为 180 秒。

## 3. 从源码构建

Ubuntu / Debian 上需要 C++20、GNU Make 4.3 及以上、CMake 及 WebKitGTK 4.1 开发包。安装依赖后，在 `TypevoiceDesktop/` 内运行以下命令。已克隆引擎时跳过对应的 clone 命令。

```bash
sudo apt install git curl build-essential cmake ninja-build pkg-config libgtk-3-dev libwebkit2gtk-4.1-dev nlohmann-json3-dev libx11-dev libxi-dev libxtst-dev libpulse-dev libasound2-dev libcurl4-openssl-dev

git clone https://github.com/predict-woo/qwen3-asr.cpp.git engine/qwen3-asr.cpp
git -C engine/qwen3-asr.cpp checkout 6dcc586e5073fd6e85ee5728e75f0903d6c70c6c
git -C engine/qwen3-asr.cpp submodule update --init --recursive
git clone https://github.com/ggml-org/llama.cpp.git engine/llama.cpp
git -C engine/llama.cpp checkout cd2112da81ab533ee19315bb1dc94c128f368a44

# 已安装 CUDA 工具链时可将 OFF 改为 ON
cuda=OFF
cmake -S engine/qwen3-asr.cpp -B engine/qwen3-asr.cpp/build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DGGML_CUDA="$cuda" -DQWEN3_ASR_TEST=OFF
cmake --build engine/qwen3-asr.cpp/build --target ggml -j4
cmake -S engine/llama.cpp -B engine/llama.cpp/build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DGGML_CUDA="$cuda" -DBUILD_SHARED_LIBS=OFF \
  -DLLAMA_BUILD_SERVER=ON -DLLAMA_BUILD_UI=OFF
cmake --build engine/llama.cpp/build --target llama-server -j4

make -C app -j4 test
make -C server_cpp -j4 test
bash packaging/build_deb.sh
```

客户端将界面、图标、提示音与样音编入可执行文件。识别服务从固定版本的引擎源码生成加载器，以免重复分配解码器权重。GPU 同步上传完成后释放文件映射，CPU 模式保留映射。升级引擎时需要复查 `server_cpp/vram_loaders.cmake` 的匹配条件。

### 单独验证识别

从 `TypevoiceDesktop/` 启动一个临时服务，使用独立端口并关闭润色。测试前确保显存足够。用 Ctrl+C 结束实例后再切换配置。

```bash
server_cpp/typevoice-server --port 18080 --polish-port 0 --beam-size 3
```

另开一个终端执行以下命令。将 `wav` 换成自己的录音路径即可对比。ffmpeg 只用于将 WAV 转为接口要求的单声道 16 kHz 有符号小端 PCM。

```bash
curl -fsS http://127.0.0.1:18080/health
wav=assets/samples/asr_zh.wav
ffmpeg -v error -i "$wav" -ac 1 -ar 16000 -f s16le - | \
  curl -fsS -H 'Content-Type: application/octet-stream' --data-binary @- \
  'http://127.0.0.1:18080/transcribe?sample_rate=16000&polish=0'
nvidia-smi --query-compute-apps=pid,used_memory --format=csv
```

- `/health` 的 `asr_quantization` 按实际 GGUF 解码层中数量最多的投影矩阵类型报告，`asr_embedding` 单独报告词嵌入精度。可用 `pid` 核对进程显存。
- 默认 `beam_size=3`，选项范围 1–4。命令行优先于 `TYPEVOICE_ASR_BEAM_SIZE`。设置为 1 使用原始贪心解码。宽度大于 1 时，最高分与次高分相差不超过 1.8 才展开候选，每次比较最多 4 个生成位置，用累积对数概率除以候选长度的 0.65 次方排序。所有候选共用音频前缀和一份 KV 缓存。
- 对比首遍解码时加 `--no-count-retry`，再用 `--no-auto-terms` 单独关闭自动热词。保持模型、语种和录音一致，比较 `raw_text`。默认自动识别语种，强制中文可在请求中追加 `&language=Chinese`。
- `decode_ms` 累计各段文本解码和重听的解码时间，`elapsed_ms` 是本次服务端处理耗时。比较热机性能时跳过首次请求。`count_retries` 记录次数缺失检查触发的重听次数。

## 4. 偏好设置

- 默认轻按右 Alt 开始录音，再按一次结束。Esc 取消。支持左 Alt、任意 Alt、右 Ctrl、F8、F9、右 Super 和 Caps Lock，也可选按住说话。
- 托盘和偏好设置都能切换麦克风。默认只在录音时显示悬浮窗，也可以开启常驻模式。
- 开启自动输入后，识别结束时若焦点已切换，结果只保存在历史记录中。可选择粘贴后恢复剪贴板文本。
- 可试听内置提示音。自定义音效请放在 `~/.local/share/typevoice/sounds/<名称>/` 下，每组包括 `start.wav` 和 `stop.wav`。
- 切换 GPU 或自动润色会重启受管的本机推理服务。关闭自动润色可卸载 4B 模型。资源监控按进程显示常驻内存，通过 `nvidia-smi` 获取显存。无法取得的数值显示为破折号。

## 5. 历史和隐私

历史页和首页最近记录都提供两个纠错入口。同一条记录可以分别校对，顺序不限。

- **识别纠错**　点击播放按钮回听，按录音实际内容修改逐字稿，保留口头语、重复和停顿处的用词。识别完全正确时也可以直接点 **确认逐字稿**。再次打开可以修改，也可以点 **撤销标注 → 确认撤销** 移除识别训练样本。这个操作保留录音和润色定稿。没有录音或识别原文时，识别纠错不可用。
- **润色纠错**　将文本改成希望最终输入的样子，点 **保存润色**。可以先重新润色、撤销预览或还原原文。这只会更改历史正文，不会覆盖逐字稿，也不会改动其他应用中已输入的文字。没有录音的历史也能做润色纠错。

例如，录音中说的是“我我想换一块主板”，识别成了“我我想换一块主版”。逐字稿应保留“我我”，只把“版”改为“板”。润色定稿可以写成“我想换一块主板”。

成功识别并写入历史的听写、导入文件和样音会以识别器收到的 16 kHz 单声道 PCM 保存到 `~/.local/share/typevoice/recordings/<记录编号>.wav`，每分钟约 1.9 MB。按 Esc 取消、识别失败或未写入历史时不会保存。录音只保存在本机，直到删除对应记录，导出 Markdown 和追加纠错训练样本都不会附带音频。在“偏好设置”关闭“保存历史录音”即可停止保存此后的新录音。关闭开关不删除旧录音。

配置保存在 `~/.config/qwen3-typeless/config`，历史列表和逐字稿在 `~/.local/share/typevoice/history.tsv`。修改润色正文并保存时还会追加一条[润色修改日志](data/corrections/README.md)。勾选“用于个人纠错记忆”后，内容相同的整句可复用定稿，话题相近的新句也能参考已确认的短术语。取消勾选并保存后，该条不再用于匹配。词典里的显式替换需单独维护。识别纠错不会更改这些设置和日志。

### 查看润色对比

在历史记录中点击 **查看润色对比**，可以一次展开这条听写已有的全部版本。识别原文和人工识别纠错稿并排展示，首次输出和基于识别原文的新版润色可以直接对照。基于已确认逐字稿的本地润色与教师稿另起一行。已保存的人工润色定稿在最后。缺少的版本自动隐藏。搜索也会查找对比稿，匹配到折叠内容时会自动展开。

对比稿分别保存在 `~/.local/share/typevoice/` 下的 `raw-polish-comparisons/`（识别原文）、`polish-comparisons/`（逐字稿）和 `teacher-comparisons/`（教师稿）。每份文件按记录编号关联，并核对当时的输入文本。修改逐字稿后，基于旧逐字稿的结果会隐藏，基于原文的新版结果仍可查看。对比稿不会改写历史正文或训练标注。删除该条历史时，会同步清理对应的对比稿。

### 自动排版和本地词表

单个问题、改口和围绕同一件事的解释通常保留自然段。多个独立需求、理由或步骤可以自动编号，口述“不要分条”时优先保留自然段。具体规则和测试方法见[本地听写与润色规范](prompts/default_polish_prompt.md)。

个人术语可放在 `~/Documents/Typevoice/教师示范/`。服务启动时读取可选的 `识别提示.tsv` 与 `润色提示.tsv`。前者让识别模型在特定语境下重听，后者帮助润色模型区分相近的短词。缺少词表时仍可正常听写。此目录独立于人工标注，不会随着删除历史而清空。

### 可选的个人润色 LoRA

使用与 Qwen3-4B-Q8_0 匹配的 Typevoice 润色适配器时，在 `typevoice-polisher.service` 和 `qwen3-asr-server.service` 的用户级 systemd 配置中，将 `TYPEVOICE_POLISH_LORA` 设为同一个 GGUF 适配器的绝对路径。重新加载 systemd 用户配置并重启 Typevoice 后生效。移除这两处设置并重启即可恢复原模型。应用不会自动下载或上传个人适配器。

适配器只用于听写润色初稿，强度为 0.7。全局加载强度为 0，排版判断、偏好提取和回退仍由基座处理。`/health` 的 `polish_lora_configured` 只表示服务端已找到配置文件所指的权重。可在本机查看 `http://127.0.0.1:8001/lora-adapters` 确认实际加载的路径，再向 `/repolish` 提交测试文字。`lora_used` 为真时，最终文本采用了微调稿。命中纠错参考或初稿未通过校验时，可能仍走原流程。

微调权重、分词后的训练样本和测试报告都可能包含个人信息，请保存在本机私有目录，勿随源码或安装包分发。

## 6. 训练数据

点击 **历史记录 → 训练数据** 可以直接打开 **文档 → Typevoice → 训练数据**。程序使用系统的文档目录，默认路径为 `~/Documents/Typevoice/训练数据/`。启动、保存录音、纠错或删除历史时，程序会自动同步以下三个 UTF-8 JSONL 文件。同一条历史在每份文件中最多出现一次，反复修改只保留各自的最新版本。

| 文件 | 收录条件 | 微调用途 |
| --- | --- | --- |
| `asr_sft.jsonl` | 有录音、识别原文和人工确认的逐字稿 | 识别模型，`audio` 指向 WAV，`text` 为带语言前缀的逐字稿 |
| `polish_sft.jsonl` | 已保存的人工定稿与首次输出不同，无需录音 | 润色模型，`messages` 中的 `user` 为原始识别文本，`assistant` 为润色定稿 |
| `manifest.jsonl` | 有录音和识别原文，包括未润色或润色失败的记录 | 对照检查两次模型输出和两种人工标注 |

识别样本采用 [Qwen3-ASR 微调格式](https://github.com/QwenLM/Qwen3-ASR/tree/main/finetuning)。例如中文样本的 `text` 为 `language Chinese<asr_text>我我想换一块主板`。音频路径相对于训练数据目录，运行训练脚本时请以该目录的副本为工作目录。原有的润色纠错只进入润色训练集。仅重新润色预览、取消编辑或切换个人记忆选项不会新增标注。

**总清单字段**

| 字段 | 内容 |
| --- | --- |
| `audio` | 录音路径 `audio/<记录编号>.wav`，16 kHz、单声道、16 位 PCM |
| `raw_text` | 识别原文，人工修改不会覆盖 |
| `asr_corrected_text` | 已确认的逐字稿，未确认或已撤销时为 `null` |
| `polished_text` | 首次完整润色输出，未取得完整结果时为 `null` |
| `corrected_text` | 润色定稿，未修改或已还原至首次输出时为 `null` |

删除历史会一并删除关联录音和上述文件中的对应样本。独立的润色修改日志和个人记忆仍会保留。录音通过硬链接与历史共用磁盘空间。清洗或训练前，请把整个 `训练数据/` 目录复制到独立位置。直接修改原目录的 WAV 会同时改变历史录音，应用下次同步也会重建清单。
