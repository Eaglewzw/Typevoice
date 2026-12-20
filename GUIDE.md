# 安装与构建指南

## 1. 下载模型权重

将 `Qwen/Qwen3-ASR-1.7B` 下载到项目根目录：

```bash
# Hugging Face
HF_HUB_DISABLE_XET=1 hf download Qwen/Qwen3-ASR-1.7B --local-dir ./Qwen3-ASR-1.7B

# 或 ModelScope（国内直连）
modelscope download --model Qwen/Qwen3-ASR-1.7B --local_dir ./Qwen3-ASR-1.7B
```

## 2. 安装 Python 推理环境

```bash
uv venv --python 3.12 .venv
uv pip install --python .venv/bin/python -r requirements.txt
```

## 3. 编译 C++ 客户端

安装系统依赖（Ubuntu / Debian X11）：

```bash
sudo apt install g++ pkg-config libgtk-3-dev libx11-dev libxi-dev libxtst-dev libpulse-dev libasound2-dev libcurl4-openssl-dev
```

编译客户端与 `.deb` 包：

```bash
make -C cpp_typeless
make -C cpp_realtime
bash packaging/build_deb.sh
```

## 4. 安装与后台常驻

```bash
sudo dpkg -i qwen3-typeless_1.0.0_amd64.deb
systemctl --user daemon-reload
systemctl --user enable --now qwen3-asr-server qwen3-typeless
```

## 5. 个性化配置

创建 `~/.config/qwen3-typeless/config`（按需修改）：

```ini
# 触发热键: ralt / rctrl / f9 / f8 / super_r / caps
hotkey=ralt
# 模式: toggle（按一下开始，再按一下结束上屏）或 ptt（按住说话）
mode=toggle
# 音频后端: pulse（推荐）或 alsa
backend=pulse
# 指定录音设备（如 ALSA USB 麦克风: backend=alsa + device=plughw:2,0）
device=
# 强制指定语种（留空自动识别 52 种语言/方言）
language=
```

修改配置后重启生效：

```bash
systemctl --user restart qwen3-typeless
```

## 6. 可选：开启 AI 口语润色

启动服务端时传入任意 OpenAI 兼容接口（如本地 Ollama），自动去除口癖与句中口误：

```bash
qwen3-asr-server --llm-url http://127.0.0.1:11434/v1/chat/completions --llm-model qwen2.5:3b
```
