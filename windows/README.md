# Typevoice for Windows

适用于 Windows 10 1903 及以上版本和 Windows 11 的 x64 电脑。需要支持 AVX2、BMI2、FMA 和 F16C 的处理器，以及 Microsoft Edge WebView2 运行时。llama.cpp 需要 Microsoft Visual C++ 2015–2022 x64 运行库。GPU 构建优先使用 Vulkan。C++ 与 GGML 负责本地识别，录音、热键、浮窗和模型推理均无需 Python 或 WSL。

## 安装与首次运行

1. 运行 `Typevoice-Setup-x64.exe`。安装程序只为当前用户添加应用和开始菜单快捷方式，不需要管理员权限。便携版请完整解压，保留所有 EXE、WebView2Loader.dll、样例文件和 `llama` 子目录。
2. 首次安装请在 PowerShell 中执行以下命令。脚本分别下载约 2.50 GB 的 [Qwen3-ASR-1.7B Q4_1](https://huggingface.co/Jaffe2718/Qwen3-ASR-GGUF) 识别模型和 1.83 GB 的 [Qwen3-1.7B Q8_0](https://huggingface.co/Qwen/Qwen3-1.7B-GGUF) 润色模型，校验 SHA-256 并复用已有文件。中断后重新执行可续传。已有识别模型时可在命令末尾加 `-Component Polish`。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File "$env:LOCALAPPDATA\Programs\Typevoice\download_model.ps1"
```

3. 从开始菜单打开 **Typevoice**，等待“本地引擎就绪”。点击 **测试中文样例**，应看到与“甚至出现交易几乎停滞的情况。”相近的文字。侧栏显示 “Qwen3-1.7B · GPU · 润色” 时，本地 GPU 润色服务已就绪。模型就绪后可离线运行。

识别模型搜索顺序为环境变量 `QWEN3_ASR_MODEL` 指定的文件、`%LOCALAPPDATA%\Typevoice\models`、程序同目录的 `models`。设置该变量后需重启客户端。目录内依次查找 `qwen3-asr-1.7b-f16.gguf`、`qwen3-asr-1.7b-q4_1.gguf`、`qwen3-asr-0.6b-q8_0.gguf`。使用与 qwen3-asr.cpp 兼容的权重。

## 听写

- 在记事本中放好光标。默认轻按 **右 Alt** 开始，再按一次结束。若选了 **按住说话**，请按住右 Alt 说话，松开识别。按 **Esc** 取消录音。偏好设置可选择左 Alt、右 Alt 或任意一侧。使用 AltGr 键盘布局时，右 Alt 可能同时触发 Ctrl，建议选择左 Alt。
- 默认仅在录音期间显示 88 × 34 的白色胶囊，红点旁的七根音量条随声音变化。再次轻按 Alt 或按 Esc 时立即隐藏，识别和润色在后台完成。主窗口收到托盘后仍能使用。需要常驻按钮时，可在偏好设置中开启“常驻悬浮窗”。
- 快捷键录音默认使用 Unicode 键盘输入，保留原剪贴板。为避免在聊天或终端中触发回车，多行文本使用 Unicode 行分隔符 U+2028。若应用不支持该字符，或听写中切换窗口、焦点或按住修饰键，请在主窗口复制结果。某些游戏、管理员权限程序和自绘输入框可能忽略模拟输入。
- 主窗口的录音按钮、中文样例和 WAV 文件只在窗口显示结果。录音和文件均限制为 0.2 至 180 秒。WAV 支持 16 位 PCM、单声道或双声道、8 至 96 kHz。
- 在 **偏好设置 → 录音设备** 或托盘右键菜单中切换麦克风，插拔后点击 **刷新设备** 重新选择。如录音失败，请检查 Windows 麦克风隐私设置中的桌面应用访问权限。热键冲突时可换键。
- 点击关闭按钮会收到托盘。左键托盘图标恢复窗口，右键选择 **退出** 结束客户端和它启动的识别、润色进程。

## 自动润色

默认开启 **偏好设置 → 自动润色**。识别后，Typevoice 使用与 Linux 相同的提示词、词典和场景规则，通过 llama.cpp 清理口头语、重复和自我纠正，只输入最终结果。例如说“嗯，那个，我我明天上午九点，不对，明天下午三点开会”，可得到“明天下午三点开会。”

每条新记录都会标明润色状态。文字有变化时，可展开 **查看识别原文** 核对人名、数字等关键信息。极短文本会跳过润色。模型缺失、服务未就绪、请求超时或返回空文本时，保留相应的识别结果。请在偏好设置中检查状态，补全权重后点击 **重启服务**。

默认从数据目录和程序目录的 `models` 子目录依次查找 `Qwen3-1.7B-Q8_0.gguf`，也可用 `TYPEVOICE_POLISH_MODEL` 指定兼容模型的完整路径。若已有兼容的本机 OpenAI 接口，可设置 `TYPEVOICE_POLISH_PORT` 指向该端口，值为 0 时禁用润色。更改环境变量后需要重启客户端。

## GPU 加速

在 **偏好设置 → GPU 加速** 中查看当前后端和显卡名称。GPU 版会启动同目录下的 `typevoice-server-vulkan.exe`，通过 GGML 的 Vulkan 后端把模型权重和计算放到支持的 GPU。内置 `llama\llama-server.exe` 使用 Vulkan0 卸载润色模型。启动时两个引擎并行预热，耗时与显卡、驱动有关，预热内容不会进入历史。驱动需提供 Vulkan 运行库。GPU 识别服务不可用、退出或超时，客户端会尝试启动 CPU 服务。关闭 GPU 加速后两个模型都使用 CPU。若界面显示 CPU，请检查驱动、加速开关和 GPU 版服务端是否齐全。

## 存储与服务

Windows 客户端使用 WinMM 录音、WinHTTP 连接自带的 GPU 或 CPU 服务，服务只监听本机回环地址的动态端口。服务端与 Linux 共享语音识别、长音频分段、中文数字规范化和词典逻辑。内置 llama.cpp 以离线模式运行，使用每次启动生成的访问密钥。词典页可以保存专有名词及“误识别 → 正确写法”的替换规则。安装包包含 llama.cpp 运行时，两份模型权重由下载脚本单独安装。

录音在内存中处理。识别结果和原始文本以明文存入 `%LOCALAPPDATA%\Typevoice\history.tsv`，界面可查看最近 500 条。设置和词典分别在同目录的 `settings.ini` 和 `persona`。卸载会保留模型及个人数据。

## 源码构建

在仓库根目录运行。需 Git、CMake 3.21+，以及 Visual Studio 2022 的“使用 C++ 的桌面开发”组件和 Windows SDK，或带 Ninja 的 x64 MinGW-w64。脚本获取指定版本的 WebView2 SDK、qwen3-asr.cpp、ggml 和 llama.cpp b13718 Windows x64 运行时，遇到不同版本的本地检出会停止。更换编译器时请使用新的构建目录或干净的工作树。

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
# 需要系统安装简体中文 SAPI 桌面语音，对比同一音频开启与关闭润色的输出
.\packaging\windows\test_polish.ps1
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
