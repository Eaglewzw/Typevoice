#requires -Version 5.1
# Usage: .\packaging\build_windows.ps1 [-MinGW]
param([switch]$MinGW)

$ErrorActionPreference = 'Stop'
$engine = 'engine/qwen3-asr.cpp'
$revision = '6dcc586e5073fd6e85ee5728e75f0903d6c70c6c'
$build = 'build/windows'
$dist = 'dist/windows-x64'

function Invoke-TypevoiceBuildTool([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Program $Arguments failed (exit $LASTEXITCODE)."
    }
}

Push-Location -LiteralPath (Split-Path -Parent $PSScriptRoot)
try {
    if ($MinGW) {
        foreach ($compiler in 'gcc.exe', 'g++.exe') {
            $target = Invoke-TypevoiceBuildTool $compiler @('-dumpmachine')
            if ($target -notmatch '^x86_64-w64-mingw32') {
                throw "$compiler targets $target. Put 64-bit MinGW-w64 first on PATH."
            }
        }
        $options = @('-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release')
        if (-not (Test-Path "$build/CMakeCache.txt")) {
            $options += @('-DCMAKE_C_COMPILER=gcc.exe', '-DCMAKE_CXX_COMPILER=g++.exe')
        }
        $bin = "$build/bin"
    } else {
        $options = @('-G', 'Visual Studio 17 2022', '-A', 'x64')
        $bin = "$build/bin/Release"
    }

    # Never switch revisions or reset files in an existing engine checkout.
    if (-not (Test-Path $engine)) {
        Invoke-TypevoiceBuildTool git @('clone', '--no-checkout', 'https://github.com/predict-woo/qwen3-asr.cpp.git', $engine)
        Invoke-TypevoiceBuildTool git @('-C', $engine, 'checkout', '--detach', $revision)
    }
    if (-not (Test-Path "$engine/.git") -or
        (Invoke-TypevoiceBuildTool git @('-C', $engine, 'rev-parse', 'HEAD')) -ne $revision) {
        throw "Expected $engine at $revision. Keep your local changes and build Typevoice in a fresh checkout."
    }
    if (-not (Test-Path "$engine/ggml/.git")) {
        Invoke-TypevoiceBuildTool git @('-C', $engine, 'submodule', 'update', '--init', '--depth', '1', '--', 'ggml')
    }
    $ggmlRevision = Invoke-TypevoiceBuildTool git @('-C', $engine, 'rev-parse', 'HEAD:ggml')
    if ((Invoke-TypevoiceBuildTool git @('-C', "$engine/ggml", 'rev-parse', 'HEAD')) -ne $ggmlRevision) {
        throw "Existing ggml checkout differs from $ggmlRevision. Build Typevoice in a fresh checkout."
    }

    Invoke-TypevoiceBuildTool cmake (@('-S', 'windows', '-B', $build) + $options)
    Invoke-TypevoiceBuildTool cmake @('--build', $build, '--config', 'Release', '--parallel')
    New-Item -ItemType Directory -Force -Path $dist | Out-Null
    Copy-Item -LiteralPath "$bin/typevoice.exe", "$bin/typevoice-server.exe", "assets/samples/asr_zh.wav", "packaging/download_model.ps1" -Destination $dist -Force
    Write-Host "Windows x64 binaries ready in $dist"
} finally {
    Pop-Location
}
