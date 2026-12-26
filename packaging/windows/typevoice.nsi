Unicode true
RequestExecutionLevel user
ManifestDPIAware true
SetCompressor /SOLID lzma
Name "Typevoice"
OutFile "..\..\dist\Typevoice-Setup-x64.exe"
InstallDir "$LOCALAPPDATA\Programs\Typevoice"
!define Source "..\..\dist\windows-x64"
!define UninstallKey "Software\Microsoft\Windows\CurrentVersion\Uninstall\Typevoice"

!include MUI2.nsh
!include WinVer.nsh
!include x64.nsh
!define MUI_ICON "..\..\windows\typevoice.ico"
!define MUI_UNICON "..\..\windows\typevoice.ico"
!define MUI_WELCOMEPAGE_TITLE "安装 Typevoice"
!define MUI_WELCOMEPAGE_TEXT "将为当前用户安装 Typevoice 本地语音输入工具，并在开始菜单中添加快捷方式。$\r$\n$\r$\n安装目录为 $INSTDIR。$\r$\n$\r$\n已下载的模型会保留。新电脑可运行安装目录中的 download_model.ps1，或将兼容的 GGUF 权重放入 $LOCALAPPDATA\Typevoice\models。"
!define MUI_WELCOMEPAGE_BUTTON "安装"
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "SimpChinese"

!macro CheckRunning
    System::Call 'kernel32::OpenMutexW(i 0x100000, i 0, w "Local\Typevoice.Desktop") p.r0'
    ${If} $0 P<> 0
        System::Call 'kernel32::CloseHandle(p r0)'
        MessageBox MB_OK|MB_ICONSTOP "请先从系统托盘退出 Typevoice，再重试。" /SD IDOK
        SetErrorLevel 1
        Abort
    ${EndIf}
!macroend

Function .onInit
    ${IfNot} ${IsNativeAMD64}
    ${OrIfNot} ${AtLeastBuild} 18362
        MessageBox MB_OK|MB_ICONSTOP "需要 Windows 10 1903 或更高版本的 x64 系统。" /SD IDOK
        SetErrorLevel 1
        Abort
    ${EndIf}
    !insertmacro CheckRunning
FunctionEnd

Function un.onInit
    !insertmacro CheckRunning
FunctionEnd

# Install and remove exactly the pinned server files, leaving user files untouched.
!macro LlamaRuntime action dir
    ${action} "${dir}\ggml-base.dll"
    ${action} "${dir}\ggml-cpu-alderlake.dll"
    ${action} "${dir}\ggml-cpu-cannonlake.dll"
    ${action} "${dir}\ggml-cpu-cascadelake.dll"
    ${action} "${dir}\ggml-cpu-cooperlake.dll"
    ${action} "${dir}\ggml-cpu-haswell.dll"
    ${action} "${dir}\ggml-cpu-icelake.dll"
    ${action} "${dir}\ggml-cpu-ivybridge.dll"
    ${action} "${dir}\ggml-cpu-piledriver.dll"
    ${action} "${dir}\ggml-cpu-sandybridge.dll"
    ${action} "${dir}\ggml-cpu-sapphirerapids.dll"
    ${action} "${dir}\ggml-cpu-skylakex.dll"
    ${action} "${dir}\ggml-cpu-sse42.dll"
    ${action} "${dir}\ggml-cpu-x64.dll"
    ${action} "${dir}\ggml-cpu-zen4.dll"
    ${action} "${dir}\ggml-vulkan.dll"
    ${action} "${dir}\ggml.dll"
    ${action} "${dir}\libomp.dll"
    ${action} "${dir}\LICENSE-llama.cpp"
    ${action} "${dir}\LICENSE-LLVM-OpenMP"
    ${action} "${dir}\llama-common.dll"
    ${action} "${dir}\llama-server-impl.dll"
    ${action} "${dir}\llama-server.exe"
    ${action} "${dir}\llama.dll"
    ${action} "${dir}\mtmd.dll"
!macroend

Section "Typevoice"
    SetShellVarContext current
    SetRegView 64
    SetOutPath "$INSTDIR"
    File "${Source}\typevoice.exe"
    File "${Source}\asr_zh.wav"
    File "${Source}\download_model.ps1"
    File "${Source}\typevoice-server.exe"
    File "${Source}\WebView2Loader.dll"
    File "${Source}\WebView2-LICENSE.txt"
    !if /FileExists "${Source}\typevoice-server-vulkan.exe"
        File "${Source}\typevoice-server-vulkan.exe"
    !else
        Delete "$INSTDIR\typevoice-server-vulkan.exe"
    !endif
    File "${Source}\THIRD_PARTY_NOTICES.txt"
    SetOutPath "$INSTDIR\llama"
    !insertmacro LlamaRuntime File "${Source}\llama"
    SetOutPath "$INSTDIR"
    WriteUninstaller "$INSTDIR\Uninstall.exe"
    CreateShortcut "$SMPROGRAMS\Typevoice.lnk" "$INSTDIR\typevoice.exe"
    WriteRegStr HKCU "${UninstallKey}" "DisplayName" "Typevoice"
    WriteRegStr HKCU "${UninstallKey}" "DisplayIcon" "$INSTDIR\typevoice.exe"
    WriteRegStr HKCU "${UninstallKey}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "${UninstallKey}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKCU "${UninstallKey}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
    WriteRegDWORD HKCU "${UninstallKey}" "NoModify" 1
    WriteRegDWORD HKCU "${UninstallKey}" "NoRepair" 1
SectionEnd

Section "Uninstall"
    SetShellVarContext current
    SetRegView 64
    Delete "$INSTDIR\typevoice.exe"
    Delete "$INSTDIR\asr_zh.wav"
    Delete "$INSTDIR\download_model.ps1"
    Delete "$INSTDIR\typevoice-server.exe"
    Delete "$INSTDIR\typevoice-server-vulkan.exe"
    Delete "$INSTDIR\WebView2Loader.dll"
    Delete "$INSTDIR\WebView2-LICENSE.txt"
    Delete "$INSTDIR\THIRD_PARTY_NOTICES.txt"
    !insertmacro LlamaRuntime Delete "$INSTDIR\llama"
    RMDir "$INSTDIR\llama"
    Delete "$SMPROGRAMS\Typevoice.lnk"
    DeleteRegKey HKCU "${UninstallKey}"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir "$INSTDIR"
SectionEnd
