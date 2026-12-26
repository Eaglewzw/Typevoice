<p align="center">
  <img src="../assets/icon.png" alt="Typevoice" width="76"/>
</p>

<h1 align="center">Typevoice · Windows 使用指南</h1>

<p align="center">轻按右 Alt 开始听写，再按一次结束。语音识别和文字润色都在本机完成。</p>

<p align="center">
  <a href="#准备环境"><strong>从源码构建</strong></a>　·　<a href="#安装与更新"><strong>安装已有程序</strong></a>　·　<a href="#下载模型"><strong>下载模型</strong></a>　·　<a href="#首次听写"><strong>首次听写</strong></a>
</p>

<p align="center">
  <a href="#gpu-加速">GPU 加速</a> · <a href="#资源监控与内存优化">资源监控与内存优化</a> · <a href="#自动润色">自动润色</a> · <a href="#高校简称的数字转换">数字转换</a> · <a href="#纠错和个人记忆">个人纠错记忆</a> · <a href="#录音提示音">提示音方案</a> · <a href="#测试与命令行转写">命令行与测试</a> · <a href="#常见问题">常见问题</a> · <a href="https://github.com/Eaglewzw/Typevoice/blob/main/GUIDE.md">Linux 版指南</a>
</p>

## 准备环境

`feat/windows-native` 分支提供 Windows 源码和构建脚本。首次使用请先编译，再下载模型。已有安装包或完整程序目录的用户可直接跳到[安装与更新](#安装与更新)。

**运行程序**需要 Windows 10 1903 或更高版本的 x64 系统，处理器支持 AVX2、BMI2、FMA 和 F16C。桌面界面需要 Microsoft Edge WebView2 运行时，内置 llama.cpp 需要 Microsoft Visual C++ 2015–2022 x64 运行库。使用 GPU 时，请安装支持 Vulkan 的显卡驱动。

**从源码编译**还需 Git、PowerShell 5.1 或更高版本、`curl.exe`、CMake 3.21+，以及下列一套 C++20 工具链。两种方式都能构建 CPU 版。

| 工具链 | 需要准备 | 构建 GPU 版时 |
| --- | --- | --- |
| MinGW-w64 | 64 位 GCC、G++ 和 Ninja，均加入 `PATH` | 脚本下载并校验 Vulkan 编译工具，CMake 需能解压 zstd |
| Visual Studio 2022 | 工作负载“使用 C++ 的桌面开发”和 Windows SDK | 安装 x64 Vulkan SDK，重新打开 PowerShell，确认 `$env:VULKAN_SDK` 指向 SDK 目录 |

首次构建需要联网获取固定版本的 qwen3-asr.cpp、ggml、WebView2 SDK 及 llama.cpp b13718 运行时。首次下载两份模型另需约 6.78 GB 磁盘空间。仅运行现有程序无需安装编译器或 Vulkan SDK。

## 编译

打开 PowerShell，将 Windows 分支克隆到独立目录。已有该分支源码时，进入仓库根目录即可。后续以 `.\packaging` 或 `.\dist` 开头的命令都从这里运行。

```powershell
git clone --branch feat/windows-native --single-branch https://github.com/Eaglewzw/Typevoice.git Typevoice-Windows
Set-Location .\Typevoice-Windows
git branch --show-current
cmake --version
```

**任选一种构建方式**。下列命令中的 `-ExecutionPolicy Bypass` 只对本次 PowerShell 进程生效。

### MinGW-w64 和 Vulkan

```powershell
gcc.exe -dumpmachine
g++.exe -dumpmachine
ninja --version
```

前两行结果都应以 `x86_64-w64-mingw32` 开头。若显示 `i686`，先将 64 位工具链的 `bin` 目录移到 `PATH` 前面。

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\packaging\build_windows.ps1 -MinGW -Vulkan
```

### Visual Studio 2022 和 Vulkan

```powershell
$env:VULKAN_SDK
Test-Path "$env:VULKAN_SDK\Bin\glslc.exe"
```

确认第二条命令返回 `True`，再运行构建。

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\packaging\build_windows.ps1 -Vulkan
```

### 仅用 CPU

从所选构建命令中去掉 `-Vulkan` 即可。MinGW-w64 需保留 `-MinGW`，Visual Studio 2022 无需额外参数。CPU 版也能使用本地润色。

### 检查构建结果

```powershell
ctest --test-dir build/windows -C Release --output-on-failure
Get-ChildItem .\dist\windows-x64
```

五项测试无需模型。最终程序在 `dist\windows-x64`，该目录包含桌面应用、CPU 识别服务、WebView2 加载器、样例、下载脚本和 `llama` 子目录。GPU 构建还会生成 `typevoice-server-vulkan.exe`。请从这个目录启动程序，避免漏掉运行时文件。

## 安装与更新

**直接运行**。先[下载模型](#下载模型)，再执行 `Start-Process .\dist\windows-x64\typevoice.exe`。复制到另一台电脑时需要整个 `windows-x64` 目录，并在目标电脑上另行准备模型。

**制作安装包**。构建成功后在仓库根目录运行以下命令。`-DownloadNSIS` 会下载并校验 NSIS 3.13。已有 NSIS 时，可将该参数换成 `-MakeNSIS 'C:\Program Files (x86)\NSIS\makensis.exe'`，路径按实际位置填写。

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\packaging\windows\build_installer.ps1 -DownloadNSIS
Start-Process .\dist\Typevoice-Setup-x64.exe -Wait
```

**安装或升级**。已有 `Typevoice-Setup-x64.exe` 时直接双击即可。升级前右键托盘图标选择 **退出**，关闭主窗口只会将应用收到托盘。程序安装到 `%LOCALAPPDATA%\Programs\Typevoice`，为当前用户添加开始菜单快捷方式，无需管理员权限。安装包不含模型。升级和卸载都会保留用户数据与模型。

## 下载模型

| 用途 | 权重文件 | 约占空间 | 何时需要 |
| --- | --- | --- | --- |
| [Qwen3-ASR 语音识别](https://huggingface.co/Jaffe2718/Qwen3-ASR-GGUF) | `qwen3-asr-1.7b-q4_1.gguf` | 2.50 GB | 所有听写和音频转写 |
| [Qwen3 语言润色](https://huggingface.co/Qwen/Qwen3-4B-GGUF) | `Qwen3-4B-Q8_0.gguf` | 4.28 GB | 内置 llama.cpp 自动润色 |

在同一个 PowerShell 窗口中，先按安装方式选择一行设置 `$scriptPath`，再运行下面的下载命令。

| 使用方式 | 设置脚本路径 |
| --- | --- |
| 开始菜单安装版 | `$scriptPath = "$env:LOCALAPPDATA\Programs\Typevoice\download_model.ps1"` |
| 源码版，当前目录为仓库根目录 | `$scriptPath = ".\packaging\download_model.ps1"` |
| 便携版，当前目录为程序目录 | `$scriptPath = ".\download_model.ps1"` |

**首次使用**运行第一条命令即可。**从旧版升级**时，先更新程序，再用第三条命令补装 Qwen3-4B。原 1.7B 润色模型可保留，语音识别仍使用 Qwen3-ASR-1.7B。若曾用环境变量 `TYPEVOICE_POLISH_MODEL` 指定旧模型，请移除该设置或改为新路径，然后从托盘退出并重新启动应用。

```powershell
# 下载并校验两个模型
powershell.exe -NoProfile -ExecutionPolicy Bypass -File $scriptPath -Component Both

# 只下载识别模型
powershell.exe -NoProfile -ExecutionPolicy Bypass -File $scriptPath -Component Asr

# 已有识别模型，只补装润色模型
powershell.exe -NoProfile -ExecutionPolicy Bypass -File $scriptPath -Component Polish
```

脚本默认写入 `%LOCALAPPDATA%\Typevoice\models`，通过 SHA-256 校验后才会将 `.part` 文件改为正式文件名。中断后重新运行同一条命令即可续传。已有同名文件会先校验，校验通过后直接复用。下载完成后启动 Typevoice，或在 **偏好设置 → 本地模型服务** 点击 **重启服务**。仅下载识别模型时可关闭 **自动润色**。

### 自定义模型目录

默认先查找用户数据目录的 `models`，再查找程序旁的 `models`。识别模型在每个目录中依次查找 `qwen3-asr-1.7b-f16.gguf`、`qwen3-asr-1.7b-q4_1.gguf` 和 `qwen3-asr-0.6b-q8_0.gguf`。

`-ModelDirectory` 只改变下载位置。使用其他位置时，先从托盘退出应用，再在同一 PowerShell 窗口中指定模型完整路径并启动。下面以安装版和 D 盘为例，变量只对该窗口及其启动的进程生效。

```powershell
$program = "$env:LOCALAPPDATA\Programs\Typevoice"
$models = "D:\Typevoice\models"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$program\download_model.ps1" -ModelDirectory $models
$env:QWEN3_ASR_MODEL = "$models\qwen3-asr-1.7b-q4_1.gguf"
$env:TYPEVOICE_POLISH_MODEL = "$models\Qwen3-4B-Q8_0.gguf"
Start-Process "$program\typevoice.exe"
```

## GPU 加速

1. 启动 **Typevoice**，进入 **偏好设置 → GPU 加速**，打开开关。默认优先使用 GPU。切换模式会自动重启服务。
2. 等待“本地引擎就绪”。首次启动时识别和润色服务会并行预热，预热内容不会写入历史。
3. 在设置中查看显卡名称，再分别核对侧栏的两行状态。

| 侧栏显示 | 含义 |
| --- | --- |
| **Qwen3-ASR · GPU · Vulkan** | 语音识别服务已使用 Vulkan |
| **Qwen3-4B · GPU · 润色** | 内置 llama.cpp 的 GPU 润色服务已就绪 |
| **CPU** | 对应模型正在使用处理器。关闭 GPU 加速后，两个内置模型均使用 CPU |
| **润色未就绪** | 即使语音识别可用，当前也可能只输出识别文本 |

GPU 识别服务启动失败或退出时，客户端会尝试启动 CPU 服务。内置 llama.cpp 使用 `Vulkan0`。如需检查驱动能否枚举显卡，进入 `typevoice.exe` 所在目录运行以下命令。能列出显卡说明 llama.cpp 能识别设备，实际运行状态以侧栏为准。

```powershell
.\llama\llama-server.exe --list-devices
```

## 资源监控与内存优化

打开 **偏好设置 → 资源监控**，可以分别查看识别和润色服务的运行后端、系统内存、专用显存和共享 GPU 内存。面板每两秒更新一次，离开设置页或将窗口收到托盘后停止采样。将鼠标放在对应行上可查看进程 ID。合计只统计内置模型进程，外部服务或无法读取的指标显示为“—”。

### 显存优化

更新到 Windows Vulkan 版并[开启 GPU 加速](#gpu-加速)后，优化自动生效。已有的模型可以继续使用，无需重新下载。

Qwen3-ASR 的音频编码器和文本解码器共用一个模型文件。编码器现在会跳过解码器专用的权重，避免重复分配显存。权重复制到 GPU 后，识别服务会释放对应的只读文件映射。解码时，程序用 x64 向量指令分组比较候选词分数，最高分并列时仍选取第一个。

内置 Qwen3-4B 由 llama.cpp 直接加载，词嵌入也放在 GPU 上。此次优化保留了两个模型的权重精度和润色模型的 8,192 个词元上下文。CPU 模式和自定义润色模型沿用原有加载方式。

下表是 RTX 5070 Ti 上的两轮对照结果。识别使用 Qwen3-ASR-1.7B Q4_1，润色使用 Qwen3-4B Q8_0。数值为两个模型进程的专用显存合计。

| 采样时机 | 优化前 | 优化后 |
| --- | ---: | ---: |
| 模型预热完成后 | 8.83 GiB | 7.06 GiB |
| 完成同一组听写后 | 8.93 GiB | 7.15 GiB |

四段中文音频共进行了 144 对测试，覆盖单独识别、单独润色以及识别后自动润色。两版在这些样例上的文本输出一致。实际显存用量随设备、模型和音频长度而变。

### 如何查看显存占用

| 面板指标 | 如何理解 |
| --- | --- |
| 系统内存 | 进程工作集，包含可共享的文件页。工作集减少的数值与整机可用内存的增幅可能不同 |
| 专用显存 | 在独立显卡上，指模型服务使用的板载显存。听写间隔内服务保持运行，GPU 利用率接近零时权重仍可能留在显存中 |
| 共享 GPU 内存 | GPU 使用的系统内存，不能直接与工作集相加 |

比较新旧版本时，请使用相同的模型、音频和加速设置，等预热完成并转写同一段音频后，再查看两项服务的合计。实际显存驻留由 Windows 和显卡驱动管理。

打开 **任务管理器 → 详细信息**，右键单击列标题，点击 **选择列**，勾选 **专用 GPU 内存**、**共享 GPU 内存** 和 **GPU 引擎**。分别查看语音识别进程 `typevoice-server-vulkan.exe` 和润色进程 `llama-server.exe`。主程序 `typevoice.exe` 负责桌面交互。

更多指标定义见[微软对任务管理器 GPU 指标的说明](https://devblogs.microsoft.com/directx/gpus-in-the-task-manager/)。

## 自动润色

在 **偏好设置 → 自动润色** 打开开关，等待服务重启。此功能默认开启。Typevoice 会自动启动 `llama\llama-server.exe`，通过本机回环地址处理识别文本，无需手动启动模型服务或提供云端 API 密钥。

语音识别完成后，程序应用词典规则，再由 Qwen3-4B 整理语序、合并口头重复，保留说话人的语气。比如连续叫了两遍“李姐”，输出时保留一次称呼。如果润色疑似漏掉称呼、请求、否定、条件，或改变时间和数量，程序会根据原文再校对一次。复核仍有风险时保留原文，可能已合并重复称呼或应用词典。自动校对不能保证每次都理解复杂的上下文，发出重要消息前请核对。

| 示例 | 内容 |
| --- | --- |
| 识别原文 | 嗯，那个，我我明天上午九点，不对，明天下午三点开会。 |
| 润色示例 | 我明天下午三点开会。 |

在 **历史记录** 中查看每条结果的状态。**已润色** 表示模型已返回可用结果，文字可能与原文相同。文字有变化时，可展开 **查看识别原文** 核对人名、时间和数字。极短文本会跳过润色。长录音可能分段处理，某段超时或返回空内容时会保留该段识别结果。

如果只需要语音识别，可关闭 **自动润色**。已有兼容服务的用户也可在启动前设置 `TYPEVOICE_POLISH_PORT`，程序会改用本机指定端口上的 `/v1/chat/completions`。值为 `0` 会禁用润色。要恢复内置服务，请移除该变量并完全退出后重启程序。

## 高校简称的数字转换

听写高校简称时，Windows 版会根据上下文把“九八五”写成“985”，把“二幺幺”或“二一一”写成“211”。这条本地规则默认生效，关闭 **自动润色** 后也能使用。

| 识别原文 | 转换结果 |
| --- | --- |
| 九八五二幺幺双一流 | 985、211、双一流 |
| 九八五大学和二一一高校 | 985大学和211高校 |
| 二幺幺工程 | 211工程 |

“双一流”保留中文写法。单独出现的纯数字编号 `985211` 会保持原样。转换后可以在 **历史记录 → 查看识别原文** 中核对识别结果。

## 纠错和个人记忆

1. 在首页最近记录或 **历史记录** 中点击 **纠错**。可以同时核对原始识别、首次输出和可编辑的定稿。
2. 若首次润色漏了内容，点击 **从原文润色**。自己动笔修改后，**重新润色** 会按编辑框当前内容处理。预览可以撤销，也可以随时 **还原原文**。
3. 修改为你平时会说的话。保留 **用于个人纠错记忆** 可以让后续听写参考这条定稿。若只是这一次要改，取消勾选即可。固定的术语误识别可另选 **同时加入词典**，核对替换词对。
4. 点击 **保存纠错** 或按 **Ctrl+Enter**，按 **Esc** 取消。保存更新历史记录，不改动已经输入到其他软件的内容。要使用修正版，可从历史记录复制。

自动润色开启且服务可用时，足够具体的整句原文完全相同，可直接复用最近的人工定稿。短句不会直接套用。相似表达最多参考两条相关示例。系统从最近最多 30 条有效记忆中统计精简程度、句尾语气和标点偏好，有至少三条且占三分之二时才采用该偏好。模型权重不会被改写。

纠错对照以明文保存在 `%LOCALAPPDATA%\Typevoice\corrections\corrections.jsonl`，与原始历史分开。重新打开某条纠错，取消记忆选项并保存，可停止将其用作纠错示例，仍会保留历史修正版。如曾另外加入词典，需要在 **词典** 页面单独移除对应规则。

## 首次听写

1. 等待引擎就绪，在首页点击 **测试中文样例**。预期结果类似“甚至出现交易几乎停滞的情况。”样例和导入的 WAV 只在应用内显示结果。
2. 在 **偏好设置 → 录音设备** 选择麦克风。确认首页的 **自动输入到光标处** 已开启，然后在记事本中放好光标。
3. 轻按一次 **右 Alt**，出现带红点和七根音量条的小窗后开始说话。再按一次结束，小窗立即消失。等待识别和润色完成，期间保持原输入框的焦点。按 **Esc** 可取消录音。
4. 在 **历史记录** 核对结果。如果遇到目标应用拦截模拟输入，可从这里复制文字。

默认小窗仅在录音时出现，白色胶囊为 88 × 34 逻辑像素。**偏好设置** 中可开启常驻悬浮窗，改用左 Alt 或左右 Alt 均可，也可将触发方式切换为 **按住说话**。

快捷键输入保留原剪贴板。多行结果通过 Unicode 行分隔符 U+2028 输入，避免触发聊天窗口的发送键。录音在内存中处理。识别原文和最终文本以明文存入 `%LOCALAPPDATA%\Typevoice\history.tsv`，界面显示最近 500 条。设置和词典分别位于同一目录的 `settings.ini` 和 `persona`。

## 录音提示音

在 **偏好设置 → 提示音方案** 中选择内置提示音或本机的自定义方案。切换后立即生效，Typevoice 会记住你的选择。点击 **试听开始音** 或 **试听结束音** 可以分别试听，不会打开麦克风或写入历史记录。

关闭 **录音提示音** 后，开始、结束或取消录音时都不再自动播放提示音，仍可手动试听。

### 添加自定义方案

1. 在 **偏好设置 → 本机数据** 中点击 **打开目录**，新建 `sounds` 文件夹。
2. 每套方案建一个子文件夹，文件夹名就是方案名。放入两段你有权使用的短音频，建议使用 16 位 PCM WAV 格式。以 `MyChime` 为例，目录结构如下。

   ```text
   %LOCALAPPDATA%\Typevoice\sounds\MyChime\
   ├── start.wav    开始录音
   └── stop.wav     结束或取消录音
   ```

3. 右键单击系统托盘中的 Typevoice 图标，选择 **退出**。重新启动后，在 **提示音方案** 中选择 **MyChime**。

Typevoice 启动时只列出同时包含这两个文件的方案。已选方案缺失或自定义提示音无法播放时，会自动使用内置提示音。自定义音频只保存在本机，不随程序分发。

## 测试与命令行转写

下列测试从仓库根目录运行，默认使用 `dist\windows-x64` 中的程序。两项测试均不打开麦克风，也不向当前窗口输入文字。

```powershell
# 使用项目附带的中文 WAV 检查转写
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\packaging\windows\test_transcription.ps1

# 使用 Windows 简体中文 SAPI 桌面语音合成一句含自我纠正的话，对比开关润色的结果
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\packaging\windows\test_polish.ps1
```

验证安装版时，在测试命令末尾加 `-ProgramDirectory "$env:LOCALAPPDATA\Programs\Typevoice"`。润色测试需要两份模型和简体中文 SAPI 桌面语音。

命令行模式将结果写入新的 UTF-8 文本文件，不自动上屏或追加听写历史。输入支持 16 位 PCM WAV、单声道或双声道、8 至 96 kHz。录音和文件时长范围均为 0.2 至 180 秒。

```powershell
& .\dist\windows-x64\typevoice.exe --transcribe .\assets\samples\asr_zh.wav .\result.txt | Out-Null
$LASTEXITCODE
```

退出码 0 表示成功，1 表示服务或模型启动失败，2 表示音频无效，3 表示识别失败或无语音，4 表示输出文件已存在或写入失败，5 表示参数错误，6 表示界面或 COM 初始化失败。

## 常见问题

| 现象 | 排查步骤 |
| --- | --- |
| 切换编译器后 CMake 报错，或引擎版本不符 | 在新目录重新克隆 Windows 分支并构建，保留旧工作树和本地改动。脚本会核对 qwen3-asr.cpp 和 ggml 版本 |
| 下载中断或校验失败 | 重新执行相同的下载命令。若已有正式文件校验失败，先将该文件移到备份目录，再重新下载 |
| GPU 开关已开，侧栏仍显示 CPU | 检查是否使用 `-Vulkan` 构建、程序旁是否有 `typevoice-server-vulkan.exe`，再检查显卡驱动、可用显存和设备列表 |
| 能转写但没有润色 | 检查自动润色开关、润色权重、`llama` 子目录、Visual C++ x64 运行库和 `TYPEVOICE_POLISH_PORT`。补齐文件后重启服务 |
| 样例正常，按键录音没有声音 | 检查 Windows 麦克风隐私设置是否允许桌面应用访问。重新插拔后点击 **刷新设备** 并选择麦克风 |
| 右 Alt 无响应或输入框没有文字 | AltGr 键盘可改用左 Alt。检查自动输入开关，松开修饰键并保持输入框焦点。先用普通权限的记事本测试，部分管理员权限程序和自绘输入框会拦截模拟输入 |
