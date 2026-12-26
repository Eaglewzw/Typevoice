#requires -Version 5.1
# Local MinGW-w64 build dependencies only. The Vulkan runtime comes from the GPU driver.
$ErrorActionPreference = 'Stop'
$root = Join-Path (Split-Path -Parent $PSScriptRoot) 'build/gputools'
$packages = @{
    'shaderc-2026.5-1' = '44a4d187c4bc5040ab69e0750af53acf620ea783b71d67bf7d720d590bbc1979'
    'spirv-headers-2~1.4.370.0-1' = 'c5659aba47b431a99f17bfa61ff210e90fced07f2d6b48f0315d1690b0100bf3'
    'vulkan-headers-1~1.4.370.0-1' = '898f750600b76e0315f2a99440c1e2c92fa968635031b371ce29fbe76d64a5d3'
    'vulkan-loader-1~1.4.370.0-1' = 'da83d84bfc81bc2399eb5e0b7f3db3a83a713f6cd079738dd2e2c3d14a771393'
}

New-Item -ItemType Directory -Force -Path $root | Out-Null
Push-Location -LiteralPath $root
try {
    foreach ($package in $packages.Keys) {
        $file = "mingw-w64-ucrt-x86_64-$package-any.pkg.tar.zst"
        if (-not (Test-Path -LiteralPath $file) -or
            (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $packages[$package]) {
            & curl.exe --fail --location --proto '=https' --retry 3 --output $file "https://repo.msys2.org/mingw/ucrt64/$file"
            if ($LASTEXITCODE -ne 0 -or (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $packages[$package]) {
                throw "Download or SHA-256 verification failed for $file"
            }
        }
        & cmake -E tar xf $file -- ucrt64
        if ($LASTEXITCODE -ne 0) { throw "Cannot extract $file. Use CMake with zstd support." }
    }
} finally {
    Pop-Location
}
