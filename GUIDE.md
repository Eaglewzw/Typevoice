# 安装与构建指南

## 1. 目录结构

```text
Typevoice/
├── app/                # C++17 桌面客户端（主界面、托盘图标、悬浮胶囊、录音、全局热键）
├── server/             # Python 本地推理服务（GPU/CPU 自动适配 + 可选口语整理）
├── assets/             # 图标、预览图与测试样例音频
├── packaging/          # Debian (.deb) 打包脚本
├── models/             # 模型权重目录（本地存放 Qwen3-ASR-1.7B，不入库）
└── dist/               # 构建生成的 .deb 安装包输出目录（不入库）
```

## 2. 一键安装（推荐）

安装 `.deb` 后执行一次初始化即可（有 NVIDIA 显卡自动走 CUDA，无显卡自动切 CPU）：

```bash
sudo apt install ./dist/typevoice_1.0.0_amd64.deb
typevoice-setup
```

- 屏幕右上角系统托盘会出现 Typevoice 图标，点击即可打开或隐藏主窗口。
- 任意应用中**轻按 `Right Alt` 开始说话，再按一次自动上屏**；录音中按 `Esc` 取消。

## 3. 从源码构建

安装编译依赖（Ubuntu / Debian X11）：

```bash
sudo apt install g++ pkg-config libgtk-3-dev libx11-dev libxi-dev libxtst-dev libpulse-dev libasound2-dev libcurl4-openssl-dev
```

编译并生成 `.deb`（输出在 `dist/typevoice_1.0.0_amd64.deb`）：

```bash
make -C app
bash packaging/build_deb.sh
```

## 4. 偏好设置

点击右上角托盘图标打开主窗口 → **偏好设置**，可直接修改并自动保存：
- **录音设备**：自动枚举 PulseAudio 与 ALSA 硬件麦克风（支持刷新）
- **全局快捷键**：`Right Alt` / `Right Ctrl` / `F9` / `F8` / `Right Super`
- **触发方式**：`按一下切换`（默认） / `按住说话`
- **识别语言**：自动识别 52 种语言/方言，或强制指定语种

## 5. 可选：口语整理

启动服务端时传入任意 OpenAI 兼容接口（如本地 Ollama），自动去除口癖与句中口误：

```bash
qwen3-asr-server --llm-url http://127.0.0.1:11434/v1/chat/completions --llm-model qwen2.5:3b
```
