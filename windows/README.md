# Typevoice for Windows

适用于 Windows 10 1903 及以上版本和 Windows 11 的 x64 电脑。需要支持 AVX2、BMI2、FMA 和 F16C 的处理器，以及 Microsoft Edge WebView2 运行时。GPU 构建优先使用 Vulkan。C++ 与 GGML 负责本地识别，录音、热键、浮窗和模型推理均无需 Python 或 WSL。

## 安装与首次运行

1. 运行 `Typevoice-Setup-x64.exe`。安装程序只为当前用户添加应用和开始菜单快捷方式，不需要管理员权限。便携版请完整解压，保留所有 EXE、WebView2Loader.dll 和样例文件。
2. 模型需单独下载。已有兼容模型的用户可跳过下载。首次安装可在 PowerShell 中执行以下命令，下载约 2.50 GB 的 [Qwen3-ASR-1.7B Q4_1](https://huggingface.co/Jaffe2718/Qwen3-ASR-GGUF) 并校验 SHA-256。中断后重新执行可续传。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File "$env:LOCALAPPDATA\Programs\Typevoice\download_model.ps1"
```

3. 从开始菜单打开 **Typevoice**，等待“本地引擎就绪”。点击 **测试中文样例**，应看到与“甚至出现交易几乎停滞的情况。”相近的文字。模型就绪后可离线运行。

模型搜索顺序为环境变量 `QWEN3_ASR_MODEL` 指定的文件、`%LOCALAPPDATA%\Typevoice\models`、程序同目录的 `models`。设置该变量后需重启客户端。目录内依次查找 `qwen3-asr-1.7b-f16.gguf`、`qwen3-asr-1.7b-q4_1.gguf`、`qwen3-asr-0.6b-q8_0.gguf`。使用与 qwen3-asr.cpp 兼容的权重。

## 听写

- 在记事本中放好光标。默认轻按 **右 Alt** 开始，再按一次结束。若选了 **按住说话**，请按住右 Alt 说话，松开识别。按 **Esc** 取消录音。偏好设置可选择左 Alt、右 Alt 或任意一侧。使用 AltGr 键盘布局时，右 Alt 可能同时触发 Ctrl，建议选择左 Alt。
- 默认仅在录音期间显示悬浮窗，显示时长和麦克风音量。再次轻按 Alt 或按 Esc 时立即隐藏，识别在后台完成。主窗口收到托盘后仍能使用。需要常驻按钮时，可在偏好设置中开启“常驻悬浮窗”。
- 快捷键录音默认使用 Unicode 键盘输入，保留原剪贴板。切换窗口或焦点、按着修饰键、遇到多行文本时，请在主窗口复制结果。某些游戏、管理员权限程序和自绘输入框可能忽略模拟输入。
- 主窗口的录音按钮、中文样例和 WAV 文件只在窗口显示结果。录音和文件均限制为 0.2 至 180 秒。WAV 支持 16 位 PCM、单声道或双声道、8 至 96 kHz。
- 在 **偏好设置 → 录音设备** 或托盘右键菜单中切换麦克风，插拔后点击 **刷新设备** 重新选择。如录音失败，请检查 Windows 麦克风隐私设置中的桌面应用访问权限。热键冲突时可换键。
- 点击关闭按钮会收到托盘。左键托盘图标恢复窗口，右键选择 **退出** 结束客户端和它启动的识别进程。

## GPU 加速

在 **偏好设置 → GPU 加速** 中查看当前后端和显卡名称。GPU 版会启动同目录下的 `typevoice-server-vulkan.exe`，通过 GGML 的 Vulkan 后端把模型权重和计算放到支持的 GPU。启动时使用一段内存中的静音进行预热，耗时与显卡、驱动有关，预热内容不会进入历史。驱动需提供 Vulkan 运行库。GPU 服务不可用、退出或超时，客户端会尝试启动 CPU 服务。若界面显示 CPU，请检查驱动、加速开关和 GPU 版服务端是否齐全。

## 存储与服务

Windows 客户端使用 WinMM 录音、WinHTTP 连接自带的 GPU 或 CPU 服务，服务只监听本机回环地址的动态端口。服务端与 Linux 共享语音识别、长音频分段、中文数字规范化和词典逻辑。默认关闭大模型润色。如另行部署了兼容的本机润色服务，可在启动客户端前设置 `TYPEVOICE_POLISH_PORT`。词典页可以保存专有名词及“误识别 → 正确写法”的替换规则。安装包没有附带润色模型或 Linux 的纠错编辑界面。

录音在内存中处理。识别结果和原始文本以明文存入 `%LOCALAPPDATA%\Typevoice\history.tsv`，界面可查看最近 500 条。设置和词典分别在同目录的 `settings.ini` 和 `persona`。卸载会保留模型及个人数据。

## 源码构建

在仓库根目录运行。需 Git、CMake 3.21+，以及 Visual Studio 2022 的“使用 C++ 的桌面开发”组件和 Windows SDK，或带 Ninja 的 x64 MinGW-w64。脚本获取指定版本的 WebView2 SDK、qwen3-asr.cpp 和 ggml，遇到不同版本的本地检出会停止。更换编译器时请使用新的构建目录或干净的工作树。

```powershell
# x64 MinGW-w64 + Ninja，自动下载并校验项目内的 Vulkan 编译工具
.\packaging\build_windows.ps1 -MinGW -Vulkan

# 或使用 Visual Studio 2022，需先安装 x64 Vulkan SDK 并配置 VULKAN_SDK
.\packaging\build_windows.ps1 -Vulkan
```

省略 `-Vulkan` 可仅构建 CPU 版。GPU 构建同时保留 CPU 版作为后备。构建产物在 `dist\windows-x64`。以下步骤分别执行单元测试、获取模型、验证真实音频转写和制作安装包。

```powershell
ctest --test-dir build/windows -C Release --output-on-failure
.\packaging\download_model.ps1
.\packaging\windows\test_transcription.ps1
.\packaging\windows\build_installer.ps1 -DownloadNSIS
```

已有 NSIS 时，可用 `-MakeNSIS 'C:\path\to\makensis.exe'` 指定编译器。安装包输出为 `dist\Typevoice-Setup-x64.exe`。GitHub Actions 的 Windows 任务会编译并运行无需权重的测试。

## 命令行转写

`typevoice.exe --transcribe input.wav output.txt` 生成 UTF-8 文本，不自动输入或追加历史。输出文件必须不存在。PowerShell 调用图形程序可使用以下写法等待完成。

```powershell
& .\dist\windows-x64\typevoice.exe --transcribe .\assets\samples\asr_zh.wav .\result.txt | Out-Null
$LASTEXITCODE
```

退出码 0 表示成功，1 表示服务或模型启动失败，2 表示音频无效，3 表示识别失败或无语音，4 表示输出文件已存在或写入失败，5 表示参数错误，6 表示界面或 COM 初始化失败。
