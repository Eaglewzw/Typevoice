#requires -Version 5.1
# Real-model smoke test. This never opens a microphone or sends keyboard input.
param([string]$ProgramDirectory = "$PSScriptRoot\..\..\dist\windows-x64")

$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path -LiteralPath "$ProgramDirectory\typevoice.exe").Path
$sample = (Resolve-Path -LiteralPath "$ProgramDirectory\asr_zh.wav").Path
$output = Join-Path ([IO.Path]::GetTempPath()) ("Typevoice-" + [guid]::NewGuid() + ".txt")
try {
    $arguments = '--transcribe "{0}" "{1}"' -f $sample, $output
    $process = Start-Process -WindowStyle Hidden -FilePath $exe -ArgumentList $arguments -PassThru -Wait
    if ($process.ExitCode -ne 0) { throw "Transcription failed (exit $($process.ExitCode))." }
    $text = Get-Content -Raw -Encoding UTF8 -LiteralPath $output
    if ($text -notmatch '[\u4e00-\u9fff]{4}') { throw 'Expected Chinese transcription.' }
    Write-Output $text
} finally {
    if (Test-Path -LiteralPath $output) { Remove-Item -LiteralPath $output }
}
