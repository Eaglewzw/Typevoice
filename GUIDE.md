# 安装与构建指南

## 1. 一键安装（推荐）

安装 `.deb` 包后执行一次初始化，自动完成环境准备与后台服务启动（有 NVIDIA GPU 自动走 CUDA 加速，无显卡自动切 CPU 运行）：

```bash
sudo apt install ./typevoice_1.0.0_amd64.deb
typevoice-setup
```

安装完成后：
- **屏幕右上角系统托盘**会出现 Typevoice 图标，左键点击即可打开或隐藏主窗口。
- 在任意应用中**轻按 `Right Alt` 开始说话，再按一次自动识别并上屏**；录音中按 `Esc` 取消。

## 2. 从源码构建

安装系统编译依赖（Ubuntu / Debian X11）：

```bash
sudo apt install g++ pkg-config libgtk-3-dev libx11-dev libxi-dev libxtst-dev libpulse-dev libasound2-dev libcurl4-openssl-dev
```

编译客户端并打包 `.deb`：

```bash
make -C cpp_typeless
make -C cpp_realtime
bash packaging/build_deb.sh
```

## 3. 服务管理

```bash
# 查看状态 / 重启
systemctl --user status qwen3-asr-server qwen3-typeless
systemctl --user restart qwen3-typeless

# 手动唤起主界面
typevoice
```

## 4. 个性化配置

可直接在 **Typevoice 主窗口 → 设置与外设** 页面中可视化修改（自动保存到 `~/.config/qwen3-typeless/config`）：
- **触发模式**：`按一下切换`（默认） / `按住说话`
- **全局热键**：`Right Alt` / `Right Ctrl` / `F9` / `F8` / `Right Super`
- **录音外设**：自动枚举 PulseAudio 与 ALSA 麦克风（如 USB 摄像头麦 `plughw:2,0`），支持一键刷新
- **识别语种**：自动识别 52 种语言与方言，或强制指定中文/英文/粤语/日语/韩语等

## 5. 可选：开启 AI 口语润色

启动服务端时传入任意 OpenAI 兼容接口（如本地 Ollama），自动去除口癖与句中口误：

```bash
qwen3-asr-server --llm-url http://127.0.0.1:11434/v1/chat/completions --llm-model qwen2.5:3b
```
