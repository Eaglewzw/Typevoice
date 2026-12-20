# Typevoice

**Typevoice** 是一款基于 **Qwen3-ASR-1.7B** 的全本地、低延迟、Typeless 风格 Linux 桌面语音听写工具（支持 52 种语言与方言）。

- **全本地私有化**：基于本地 GPU 常驻的 `Qwen3-ASR-1.7B`（RTX 5070 Ti 实测稳态延迟 ~170ms，显存占用 ~4.4GB）。
- **Typeless 操作逻辑**：
  - **按住说话（Push-to-Talk）**：在任意应用输入框按住 `Right Alt` 说话，松开自动识别并粘贴到当前光标处。
  - **双击免提（Hands-Free）**：快速双击 `Right Alt` 锁定持续录音，再按一次停止上屏；按 `Esc` 随时取消。
  - **悬浮胶囊 HUD**：底部居中圆角悬浮提示（不抢焦点），实时显示录音脉冲与动态音浪。
  - **智能终端适配**：自动识别终端窗口（使用 `Ctrl+Shift+V`）与普通应用（使用 `Ctrl+V`），粘贴后自动恢复原剪贴板。
  - **可选 AI 润色**：服务端支持接入 OpenAI 兼容接口（如本地 Ollama），自动去除口癖与句中口误。

---

## 目录结构

```text
Typevoice/
├── asr_server.py            # 本地 GPU 常驻 FastAPI 推理服务（含可选 AI 润色）
├── test_asr.py              # 本地离线音频命令行推理测试脚本
├── cpp_typeless/            # C++17 (X11 XInput2 + XTest + GTK3) Typeless 客户端
├── cpp_realtime/            # C++17 实时麦克风 + VAD 命令行识别客户端
├── packaging/build_deb.sh   # Debian (.deb) 安装包构建脚本
├── samples/asr_zh.wav       # 测试用 16kHz 中文样例音频
└── requirements.txt         # Python 服务端依赖
```

---

## 快速开始

### 1. 下载模型权重
推荐使用 Hugging Face 或 ModelScope 下载 `Qwen/Qwen3-ASR-1.7B` 到项目根目录：
```bash
# Hugging Face
HF_HUB_DISABLE_XET=1 hf download Qwen/Qwen3-ASR-1.7B --local-dir ./Qwen3-ASR-1.7B

# 或 ModelScope（国内直连）
modelscope download --model Qwen/Qwen3-ASR-1.7B --local_dir ./Qwen3-ASR-1.7B
```

### 2. 安装 Python 推理环境
```bash
uv venv --python 3.12 .venv
uv pip install --python .venv/bin/python -r requirements.txt
```

### 3. 编译 C++ 客户端
确保已安装系统依赖：
```bash
sudo apt install g++ pkg-config libgtk-3-dev libx11-dev libxi-dev libxtst-dev libpulse-dev libasound2-dev libcurl4-openssl-dev
```
编译：
```bash
make -C cpp_typeless
make -C cpp_realtime
```

### 4. 运行
```bash
# 终端 1：启动本地 GPU 推理服务
.venv/bin/python asr_server.py --host 127.0.0.1 --port 8000

# 终端 2：启动 Typeless 风格全局听写（默认 Right Alt + PulseAudio）
./cpp_typeless/qwen3-typeless

# 或指定 ALSA USB 麦克风（如 plughw:2,0）
./cpp_typeless/qwen3-typeless --backend alsa --device plughw:2,0
```

### 5. 构建与安装 `.deb` 包
```bash
bash packaging/build_deb.sh
sudo dpkg -i qwen3-typeless_1.0.0_amd64.deb

# 启用用户级后台常驻服务
systemctl --user enable --now qwen3-asr-server qwen3-typeless
```

## License

Apache-2.0
