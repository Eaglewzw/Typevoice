#requires -Version 5.1
# Stage only the local server and its CPU / Vulkan backends, without the CLI,
# benchmark tools or RPC service. Reuse verified archives for offline builds.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$cache = Join-Path $root 'build'
$stage = Join-Path $root 'dist\windows-x64\llama'
New-Item -ItemType Directory -Force -Path $cache, $stage | Out-Null

function Get-TypevoiceRuntimeFile([string]$Path, [string]$Url, [string]$Hash) {
    if (Test-Path -LiteralPath $Path -PathType Leaf) {
        if ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $Hash) {
            throw "Cached file failed SHA-256 verification. Move it aside before retrying: $Path"
        }
        return
    }
    curl.exe -fsSL --proto '=https' --retry 3 --connect-timeout 30 --max-time 300 -o "$Path.part" $Url
    if ($LASTEXITCODE -ne 0) { throw "Download failed: $Url (curl exit $LASTEXITCODE)" }
    if ((Get-FileHash -LiteralPath "$Path.part" -Algorithm SHA256).Hash -ne $Hash) {
        throw "Downloaded file failed SHA-256 verification: $Url"
    }
    Move-Item -LiteralPath "$Path.part" -Destination $Path
}

$archive = Join-Path $cache 'llama.zip'
$license = Join-Path $cache 'llama-b13718-LICENSE'
Get-TypevoiceRuntimeFile $archive `
    'https://github.com/ggml-org/llama.cpp/releases/download/b13718/llama-b13718-bin-win-vulkan-x64.zip' `
    '5d23e70dfc05201518b05ec7d5b3f475c8a068febf9faf86e79d6d717597f5af'
Get-TypevoiceRuntimeFile $license `
    'https://raw.githubusercontent.com/ggml-org/llama.cpp/b13718/LICENSE' `
    '94f29bbed6a22c35b992c5c6ebf0e7c92f13b836b90f36f461c9cf2f0f1d010d'

Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::OpenRead($archive)
try {
    $files = @('llama-server.exe', 'llama-server-impl.dll', 'llama-common.dll', 'llama.dll',
               'ggml.dll', 'ggml-base.dll', 'ggml-vulkan.dll', 'libomp.dll', 'mtmd.dll',
               'LICENSE-LLVM-OpenMP')
    $files += $zip.Entries.FullName -like 'ggml-cpu-*.dll'
    foreach ($name in $files) {
        $entry = $zip.GetEntry($name)
        if (-not $entry) { throw "Missing runtime file in archive: $name" }
        [System.IO.Compression.ZipFileExtensions]::ExtractToFile($entry, (Join-Path $stage $name), $true)
    }
} finally {
    $zip.Dispose()
}
Copy-Item -LiteralPath $license -Destination "$stage\LICENSE-llama.cpp" -Force
Write-Host "llama.cpp b13718 staged in $stage"
