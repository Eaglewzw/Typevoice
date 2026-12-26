#requires -Version 5.1
# Download the selected speech and polishing weights once per user. Run again to resume an interrupted transfer.
param(
    [string]$ModelDirectory = (Join-Path $env:LOCALAPPDATA 'Typevoice\models'),
    [ValidateSet('Both','Asr','Polish')][string]$Component = 'Both'
)

$ErrorActionPreference = 'Stop'
function Install-TypevoiceModel([string]$name, [string]$source, [string]$sha256, [long]$size) {
    $url = $source + $name + '?download=true'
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
}

if ($Component -ne 'Asr') {
    Install-TypevoiceModel 'Qwen3-4B-Q8_0.gguf' `
        'https://huggingface.co/Qwen/Qwen3-4B-GGUF/resolve/bc640142c66e1fdd12af0bd68f40445458f3869b/' `
        '8c2f07f26af9747e41988551106f149b03eb9b5cb6df636027b6bf6278473300' 4280404704L
}
if ($Component -ne 'Polish') {
    Install-TypevoiceModel 'qwen3-asr-1.7b-q4_1.gguf' `
        'https://huggingface.co/Jaffe2718/Qwen3-ASR-GGUF/resolve/96fa8ec808ce00bca68fa835209fc8c74424ccb9/' `
        '0abf26e10bab574b5271abc87c539c995834726413de6bff84cfb79bbc14f34f' 2498644288L
}
