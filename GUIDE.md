# 安装与构建指南

Windows 用户请参阅 [Windows x64 安装、测试与源码构建](windows/README.md)。以下步骤适用于 Linux。

## 1. 目录结构

```text
Typevoice/
├── app/                # C++17 桌面客户端（主界面、托盘选麦菜单、悬浮胶囊、录音、热键、提示音）
├── server_cpp/         # C++20 本地推理服务（基于 qwen3-asr.cpp / GGML，CUDA + CPU 自动回退）
├── assets/             # 图标、预览图与测试样例音频
├── packaging/          # Debian (.deb) 打包脚本
├── engine/             # 外部推理引擎 qwen3-asr.cpp（按需克隆，不入库）
├── models/             # 本地 GGUF 模型权重（qwen3-asr-1.7b-f16.gguf，不入库）
└── dist/               # 构建生成的 .deb 安装包输出目录（不入库）
```

## 2. 一键安装（纯 C++，零 Python 运行环境）

安装 `.deb` 后执行一次初始化即可（有 NVIDIA 显卡自动走 CUDA 加速，无显卡自动切 CPU 运行）：

```bash
sudo apt install ./dist/typevoice_1.0.0_amd64.deb
typevoice-setup
```

- 屏幕右上角系统托盘会出现 Typevoice 图标，支持直接展开「选择麦克风」二级菜单切换外设。
- 任意应用中**轻按 `Right Alt` 开始说话（提示音），再按一次自动上屏（提示音）**；录音中按 `Esc` 取消。

## 3. 从源码构建

安装编译依赖（Ubuntu / Debian X11）：

```bash
sudo apt install g++ cmake ninja-build pkg-config libgtk-3-dev libx11-dev libxi-dev libxtst-dev libpulse-dev libasound2-dev libcurl4-openssl-dev
```

克隆并编译 GGML 推理引擎（有 CUDA 工具链时加 `-DGGML_CUDA=ON`，纯 CPU 则去掉该参数）：

```bash
git clone --recursive https://github.com/predict-woo/qwen3-asr.cpp.git engine/qwen3-asr.cpp
cmake -S engine/qwen3-asr.cpp -B engine/qwen3-asr.cpp/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGGML_CUDA=ON -DQWEN3_ASR_TEST=OFF
cmake --build engine/qwen3-asr.cpp/build -j$(nproc)
```

编译客户端、纯 C++ 服务端并打包 `.deb`：

```bash
make -C app
make -C server_cpp
bash packaging/build_deb.sh
```

## 4. 偏好设置

点击右上角托盘图标 → **偏好设置**（或直接在托盘「选择麦克风」二级菜单切换）：
- **录音设备**：自动枚举 PulseAudio 与 ALSA 硬件麦克风
- **全局快捷键**：`Right Alt` / `Right Ctrl` / `F9` / `F8` / `Right Super`
- **触发方式**：`按一下切换`（默认） / `按住说话`
- **识别语言**：自动识别 52 种语言/方言，或强制指定语种
- **提示音**：手机水滴/玻璃质感开始与结束提示音开关
