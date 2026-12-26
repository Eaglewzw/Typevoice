# Build from the staged x64 applications. Supply -MakeNSIS for an existing toolchain
# or -DownloadNSIS to fetch a project-local, checksum-verified compiler.
[CmdletBinding()]
param(
    [string]$MakeNSIS = 'makensis.exe',
    [switch]$DownloadNSIS
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$stage = Join-Path $root 'dist\windows-x64'
$engine = Join-Path $root 'engine\qwen3-asr.cpp'
foreach ($name in 'typevoice.exe', 'typevoice-server.exe', 'WebView2Loader.dll', 'WebView2-LICENSE.txt', 'asr_zh.wav', 'download_model.ps1',
                  'llama\llama-server.exe', 'llama\LICENSE-llama.cpp', 'llama\LICENSE-LLVM-OpenMP') {
    if (-not (Test-Path -LiteralPath "$stage\$name" -PathType Leaf)) {
        throw "Missing $stage\$name. Run packaging\build_windows.ps1 first."
    }
}

if ($DownloadNSIS) {
    $tools = Join-Path $root 'build\installer'
    New-Item -ItemType Directory -Force -Path $tools | Out-Null
    $archive = Join-Path $tools 'nsis-3.13.zip'
    $expected = 'ba63dffc4410ee89193e1cb5a41989991bd77c61068da17e3156d136b7b0b3d8'
    if (-not (Test-Path -LiteralPath $archive)) {
        $url = 'https://downloads.sourceforge.net/project/nsis/NSIS%203/3.13/nsis-3.13.zip'
        curl.exe -fLsS --retry 2 --connect-timeout 15 --max-time 120 -o "$archive.part" $url
        if ($LASTEXITCODE -ne 0) { throw 'Failed to download NSIS. Supply -MakeNSIS instead.' }
        if ((Get-FileHash -LiteralPath "$archive.part").Hash -ne $expected) { throw 'NSIS checksum mismatch' }
        Move-Item -LiteralPath "$archive.part" -Destination $archive
    }
    if ((Get-FileHash -LiteralPath $archive).Hash -ne $expected) { throw "Checksum mismatch: $archive" }
    Expand-Archive -LiteralPath $archive -DestinationPath $tools -Force
    $MakeNSIS = Join-Path $tools 'nsis-3.13\makensis.exe'
}

# These three libraries use the MIT license. Keep each project's attribution.
$qwen = Get-Content -Raw -Encoding UTF8 -LiteralPath "$engine\LICENSE"
$ggml = Get-Content -Raw -Encoding UTF8 -LiteralPath "$engine\ggml\LICENSE"
$copyright = Get-Content -Encoding UTF8 -LiteralPath "$engine\third_party\httplib.h" -TotalCount 8 |
    Where-Object { $_ -match 'Copyright \(c\)' } | Select-Object -First 1
if (-not $copyright -or $qwen -notmatch 'MIT License') { throw 'Check third-party licenses before bundling.' }
$http = $qwen -replace 'Copyright \(c\)[^\r\n]+', ($copyright -replace '^//\s*', '')
@('qwen3-asr.cpp', $qwen, 'ggml', $ggml, 'cpp-httplib', $http,
  'llama.cpp b13718: see llama\LICENSE-llama.cpp and llama\LICENSE-LLVM-OpenMP') |
    Set-Content -Encoding UTF8 -LiteralPath "$stage\THIRD_PARTY_NOTICES.txt"

& $MakeNSIS /V3 /WX "$PSScriptRoot\typevoice.nsi"
if ($LASTEXITCODE -ne 0) { throw "NSIS failed with exit code $LASTEXITCODE" }
Get-Item -LiteralPath "$root\dist\Typevoice-Setup-x64.exe"
