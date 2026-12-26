#requires -Version 5.1
# Offline smoke test with a spoken self-correction. No microphone or active input field.
param([string]$ProgramDirectory = "$PSScriptRoot\..\..\dist\windows-x64")
$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path -LiteralPath "$ProgramDirectory\typevoice.exe").Path
$voice = New-Object -ComObject SAPI.SpVoice
$voices = $voice.GetVoices('Language=804')
if ($voices.Count -eq 0) { throw 'Install a Simplified Chinese SAPI desktop voice to run this test.' }
$voice.Voice = $voices.Item(0)
$work = Join-Path ([IO.Path]::GetTempPath()) ("Typevoice-" + [guid]::NewGuid())
$wav = Join-Path $work 'test.wav'
$original = $env:LOCALAPPDATA
$port = $env:TYPEVOICE_POLISH_PORT
$asr = $env:QWEN3_ASR_MODEL
$polish = $env:TYPEVOICE_POLISH_MODEL
New-Item -ItemType Directory -Path $work | Out-Null
function Invoke-TypevoiceSample([string]$name) {
    $file = Join-Path $work $name
    $argsList = '--transcribe "{0}" "{1}"' -f $wav, $file
    $process = Start-Process -WindowStyle Hidden -FilePath $exe -ArgumentList $argsList -PassThru -Wait
    if ($process.ExitCode -ne 0) { throw "Transcription failed (exit $($process.ExitCode))." }
    Get-Content -LiteralPath $file -Raw -Encoding UTF8
}
try {
    $stream = New-Object -ComObject SAPI.SpFileStream
    $stream.Format.Type = 18
    $stream.Open($wav, 3, $false)
    try {
        $voice.AudioOutputStream = $stream
        [void]$voice.Speak('嗯，那个，我我明天上午九点，不对，明天下午三点开会。')
    } finally { $stream.Close() }

    # Isolate settings, persona and history while reusing only the installed models.
    if (!$asr) { $env:QWEN3_ASR_MODEL = "$original\Typevoice\models\qwen3-asr-1.7b-q4_1.gguf" }
    if (!$polish) { $env:TYPEVOICE_POLISH_MODEL = "$original\Typevoice\models\Qwen3-1.7B-Q8_0.gguf" }
    $env:LOCALAPPDATA = $work
    $env:TYPEVOICE_POLISH_PORT = '0'
    $raw = Invoke-TypevoiceSample 'raw.txt'
    $env:TYPEVOICE_POLISH_PORT = $null
    $result = Invoke-TypevoiceSample 'result.txt'
    Write-Output "ASR: $raw" "Polished: $result"
    if ($raw -notmatch '上午' -or $raw -eq $result -or $result -match '上午|不对' -or
        $result -notmatch '下午(三|3)' -or $result -notmatch '开会') {
        throw 'Expected polishing to retain the corrected meeting time.'
    }
} finally {
    $env:LOCALAPPDATA = $original
    $env:TYPEVOICE_POLISH_PORT = $port
    $env:QWEN3_ASR_MODEL = $asr
    $env:TYPEVOICE_POLISH_MODEL = $polish
    foreach ($name in 'test.wav', 'raw.txt', 'result.txt', 'Typevoice\persona\app_rules.txt') {
        $file = Join-Path $work $name
        if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file }
    }
    foreach ($name in 'Typevoice\persona', 'Typevoice\models', 'Typevoice',
                      'Microsoft\Windows\Caches', 'Microsoft\Windows', 'Microsoft', '.') {
        $dir = [IO.Path]::GetFullPath((Join-Path $work $name))
        if ((Test-Path -LiteralPath $dir -PathType Container) -and !(Get-ChildItem -LiteralPath $dir -Force)) {
            Remove-Item -LiteralPath $dir
        }
    }
}
