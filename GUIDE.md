# Linux 安装与构建指南

## 1. 下载模型

Typevoice 面向 x86-64 Linux 的 X11 会话。默认使用与 [Windows 分支](https://github.com/Eaglewzw/Typevoice/tree/feat/windows-native) 相同的两份 GGUF，下载约 6.78 GB。权重独立于安装包，下载完成后可离线听写。

| 用途 | 权重 | 下载大小 |
| --- | --- | --- |
| 语音识别 | [qwen3-asr-1.7b-q4_1.gguf](https://huggingface.co/Jaffe2718/Qwen3-ASR-GGUF) | 2.50 GB |
| 文本润色 | [Qwen3-4B-Q8_0.gguf](https://huggingface.co/Qwen/Qwen3-4B-GGUF) | 4.28 GB |

在仓库根目录执行以下命令。脚本支持断点续传，按固定版本校验 SHA-256。重复执行时会校验已有文件。

```bash
TYPEVOICE_MODEL_DIR="$HOME/.local/share/typevoice/models" bash packaging/download_models.sh
```

也可以在工程内执行 `bash packaging/download_models.sh`，文件保存在 `models/`。安装后的服务会搜索用户模型目录、安装目录下的 `usr/models/`、`/opt/typevoice/models/` 和 `~/Python/Qwen3-ASR/models/`。其他路径可在两个推理服务的 systemd 环境中设置 `TYPEVOICE_MODEL_DIR`，也可分别指定 `QWEN3_ASR_MODEL` 和 `TYPEVOICE_POLISH_MODEL` 的绝对路径。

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

Ubuntu / Debian 上需要 C++20、GNU Make 4.3 及以上、CMake 及 WebKitGTK 4.1 开发包。安装依赖后，在仓库根目录运行以下命令。已克隆引擎时跳过对应的 clone 命令。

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
