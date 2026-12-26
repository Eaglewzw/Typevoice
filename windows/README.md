# Typevoice for Windows

适用于 Windows 10 1903 及以上版本和 Windows 11 的 x64 电脑。默认构建使用 CPU，要求支持 AVX2、BMI2、FMA 和 F16C。无需 WSL、Python 或独立显卡。

## 安装与首次运行

1. 运行 `Typevoice-Setup-x64.exe`。安装程序只为当前用户添加应用和开始菜单快捷方式，不需要管理员权限。便携版请完整解压，保留两个 EXE 和样例文件。
2. 模型需单独下载。已有兼容模型的用户可跳过下载。首次安装可在 PowerShell 中执行以下命令，下载约 2.50 GB 的 [Qwen3-ASR-1.7B Q4_1](https://huggingface.co/Jaffe2718/Qwen3-ASR-GGUF) 并校验 SHA-256。中断后重新执行可续传。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File "$env:LOCALAPPDATA\Programs\Typevoice\download_model.ps1"
```

3. 从开始菜单打开 **Typevoice**，等待“本地模型就绪”。点击 **测试中文样例**，应看到与“甚至出现交易几乎停滞的情况。”相近的文字。模型就绪后可离线运行。

模型搜索顺序为环境变量 `QWEN3_ASR_MODEL` 指定的文件、`%LOCALAPPDATA%\Typevoice\models`、程序同目录的 `models`。设置该变量后需重启客户端。目录内依次查找 `qwen3-asr-1.7b-f16.gguf`、`qwen3-asr-1.7b-q4_1.gguf`、`qwen3-asr-0.6b-q8_0.gguf`。使用与 qwen3-asr.cpp 兼容的权重。

## 听写

- 在记事本中放好光标，轻按 **F9** 开始说话，再按一次结束。录音时按 **Esc** 取消。可改用 F8 或 F10，勾选 **按住说话** 可在松开按键时结束。
- 快捷键录音默认使用 Unicode 键盘输入，保留原剪贴板。切换窗口或焦点、按着修饰键、遇到多行文本时，请在主窗口复制结果。某些游戏、管理员权限程序和自绘输入框可能忽略模拟输入。
- 主窗口的录音按钮、中文样例和 WAV 文件只在窗口显示结果。录音和文件均限制为 0.2 至 180 秒。WAV 支持 16 位 PCM、单声道或双声道、8 至 96 kHz。
- 在 **麦克风** 中切换设备，插拔后点击 **刷新设备** 重新选择。如录音失败，请检查 Windows 麦克风隐私设置中的桌面应用访问权限。热键冲突时可换键。
- 点击关闭按钮会收到托盘。左键托盘图标恢复窗口，右键选择 **退出** 结束客户端和它启动的识别进程。

## 存储与服务

Windows 客户端使用 WinMM 录音、WinHTTP 连接自带的 `typevoice-server.exe`，服务只监听本机回环地址的动态端口。服务端与 Linux 共享语音识别、长音频分段、中文数字规范化和词典逻辑。默认关闭大模型润色。如另行部署了兼容的本机润色服务，可在启动客户端前设置 `TYPEVOICE_POLISH_PORT`。安装包没有附带润色模型或 Linux 的词典、纠错编辑界面。

录音在内存中处理。识别结果和原始文本以明文存入 `%LOCALAPPDATA%\Typevoice\history.tsv`，界面可查看最近 50 条。设置和词典分别在同目录的 `settings.ini` 和 `persona`。卸载会保留模型及个人数据。

## 源码构建

在仓库根目录运行。需 Git、CMake 3.21+，以及 Visual Studio 2022 的“使用 C++ 的桌面开发”组件和 Windows SDK，或带 Ninja 的 x64 MinGW-w64。脚本获取指定版本的 qwen3-asr.cpp 和 ggml，遇到不同版本的本地检出会停止。更换编译器时请使用新的构建目录或干净的工作树。

```powershell
# Visual Studio 2022
.\packaging\build_windows.ps1

# 或在 x64 MinGW-w64 和 Ninja 已加入 PATH 时使用
.\packaging\build_windows.ps1 -MinGW
```

构建产物在 `dist\windows-x64`。以下步骤分别执行单元测试、获取模型、验证真实音频转写和制作安装包。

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

退出码 0 表示成功，1 表示服务或模型启动失败，2 表示音频无效，3 表示识别失败或无语音，4 表示输出文件已存在或写入失败，5 表示参数错误。
