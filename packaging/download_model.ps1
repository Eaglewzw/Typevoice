#requires -Version 5.1
# Download the ASR model once per user. Run again to resume an interrupted transfer.
param([string]$ModelDirectory = (Join-Path $env:LOCALAPPDATA 'Typevoice\models'))

$ErrorActionPreference = 'Stop'
$name = 'qwen3-asr-1.7b-q4_1.gguf'
$url = 'https://huggingface.co/Jaffe2718/Qwen3-ASR-GGUF/resolve/96fa8ec808ce00bca68fa835209fc8c74424ccb9/' + $name + '?download=true'
$sha256 = '0abf26e10bab574b5271abc87c539c995834726413de6bff84cfb79bbc14f34f'
$size = 2498644288L

$folder = New-Item -ItemType Directory -Force -Path $ModelDirectory
$model = Join-Path $folder.FullName $name
$partial = "$model.part"
if (Test-Path -LiteralPath $model) {
    if ((Get-FileHash -LiteralPath $model -Algorithm SHA256).Hash -ne $sha256) {
        throw "Existing file failed SHA-256 verification. Move it aside before retrying: $model"
    }
    Write-Host "Model already verified at $model"
    return
}

if (-not (Test-Path -LiteralPath $partial) -or (Get-Item -LiteralPath $partial).Length -lt $size) {
    & curl.exe --fail --location --proto '=https' --retry 3 --connect-timeout 30 --speed-limit 1024 --speed-time 60 --continue-at - --output $partial $url
    if ($LASTEXITCODE -ne 0) {
        throw "Download failed (curl exit $LASTEXITCODE). Run this script again to resume."
    }
}

# Publish only a complete, verified file. Same-directory Move also refuses to overwrite.
if ((Get-FileHash -LiteralPath $partial -Algorithm SHA256).Hash -ne $sha256) {
    Remove-Item -LiteralPath $partial
    throw 'Downloaded model failed SHA-256 verification. Run this script again to retry.'
}
[System.IO.File]::Move($partial, $model)
Write-Host "Model verified and installed at $model"
