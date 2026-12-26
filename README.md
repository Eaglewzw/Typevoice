<p align="center">
  <img src="assets/icon.png" alt="Typevoice" width="76"/>
</p>

# Typevoice · Windows x64

轻按 **右 Alt** 开始听写，再按一次结束。Typevoice 用 Qwen3-ASR 识别语音，再通过 llama.cpp 运行 Qwen3 清理重复和口头语，最后将文字输入原来的光标位置。两个模型都支持 Vulkan GPU 加速，下载完成后可离线使用，无需 Python 或 WSL。

**这是 `feat/windows-native` 源码分支。** Windows 安装包在本地生成，仓库和 CI 均不分发 EXE 或模型。Linux 用户请前往 [main 分支](https://github.com/Eaglewzw/Typevoice/tree/main)。

[完整 Windows 指南](windows/README.md) · [安装已有程序](windows/README.md#安装与更新) · [下载模型](windows/README.md#下载模型) · [GPU 加速](windows/README.md#gpu-加速) · [自动润色](windows/README.md#自动润色) · [常见问题](windows/README.md#常见问题)

## 从源码运行

需要 Windows 10 1903 或更高版本的 x64 系统、WebView2 运行时和 Visual C++ x64 运行库。以下命令使用 **64 位 MinGW-w64、Ninja、Git 和 CMake 3.21+**。显卡驱动需支持 Vulkan。使用 Visual Studio 2022 或只想用 CPU 时，请看[其他编译方式](windows/README.md#编译)。

在 PowerShell 中逐步执行，每步成功后再继续。首次构建会联网获取依赖，两份模型合计约 4.33 GB。

```powershell
git clone --branch feat/windows-native --single-branch https://github.com/Eaglewzw/Typevoice.git Typevoice-Windows
Set-Location .\Typevoice-Windows

# 构建 GPU 版和备用 CPU 服务，运行无需模型的测试
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\packaging\build_windows.ps1 -MinGW -Vulkan
ctest --test-dir build/windows -C Release --output-on-failure

# 下载并校验识别、润色模型，启动桌面应用
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\packaging\download_model.ps1
Start-Process .\dist\windows-x64\typevoice.exe
```

程序目录为 `dist\windows-x64`，移动时请保留整个目录。模型保存在 `%LOCALAPPDATA%\Typevoice\models`，安装版也可复用。

## 安装到开始菜单

如需安装，先从托盘退出 Typevoice。在刚才的仓库根目录执行以下命令，下载 NSIS、制作安装包并启动安装向导。

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\packaging\windows\build_installer.ps1 -DownloadNSIS
Start-Process .\dist\Typevoice-Setup-x64.exe -Wait
```

安装完成后，从开始菜单打开 **Typevoice**。如果已有安装包，直接运行并按[安装版模型下载说明](windows/README.md#下载模型)操作即可。

## 验证 GPU 和自动润色

1. 打开 **偏好设置**，确认 **GPU 加速** 和 **自动润色** 均已开启。更改开关会自动重启服务，请等待“本地引擎就绪”。
2. 侧栏显示 **Qwen3-ASR · GPU · Vulkan** 和 **Qwen3-1.7B · GPU · 润色** 时，两项服务均已就绪。点击 **测试中文样例** 可先验证模型，无需麦克风。
3. 在记事本中放好光标，轻按一次 **右 Alt**，看到红点和音量条后说“嗯，那个，我我明天上午九点，不对，明天下午三点开会”。再按一次结束，录音小窗会立即消失。按 **Esc** 可取消。
4. 预期输入类似“明天下午三点开会。”打开 **历史记录** 检查“已润色”标记。内容有变化时，可展开 **查看识别原文** 对照。润色不可用时会保留识别结果。

## 源码与测试

[Windows 客户端](windows/) · [共享推理服务](server_cpp/) · [构建与安装脚本](packaging/) · [测试和命令行转写](windows/README.md#测试与命令行转写)
