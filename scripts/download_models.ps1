#Requires -Version 5.1
param(
    [switch]$SkipVision,
    [switch]$Force
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $PSScriptRoot
$CacheDir = Join-Path $Root ".cache\models"
New-Item -ItemType Directory -Force -Path $CacheDir | Out-Null

$ModelDirs = @("models\llm", "models\vad", "models\whisper", "models\tts", "models\visual")
foreach ($d in $ModelDirs) {
    New-Item -ItemType Directory -Force -Path (Join-Path $Root $d) | Out-Null
}

function Download-Resumable {
    param(
        [string]$Url,
        [string]$DestPath,
        [string]$Label
    )
    if ((Test-Path $DestPath) -and -not $Force) {
        Write-Host "[OK] $Label already exists: $DestPath" -ForegroundColor Green
        return
    }

    $FileName = Split-Path -Leaf $DestPath
    $StagePath = Join-Path $CacheDir "$FileName.part"
    Write-Host "[Downloading] $Label -> $DestPath" -ForegroundColor Cyan

    & curl.exe -L --fail -C - --retry 3 --retry-delay 2 -o $StagePath $Url
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to download $Label from $Url (exit code $LASTEXITCODE)"
    }

    Move-Item -Path $StagePath -Destination $DestPath -Force
    Write-Host "[Done] $Label" -ForegroundColor Green
}

# 1. Silero VAD
Download-Resumable `
    -Url "https://github.com/snakers4/silero-vad/raw/master/src/silero_vad/data/silero_vad.onnx" `
    -DestPath (Join-Path $Root "models\vad\silero_vad.onnx") `
    -Label "Silero VAD (silero_vad.onnx)"

# 2. Whisper English (ggml-small.en-q5_1.bin)
Download-Resumable `
    -Url "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-small.en-q5_1.bin" `
    -DestPath (Join-Path $Root "models\whisper\ggml-small.en-q5_1.bin") `
    -Label "Whisper Small EN Q5_1 (ggml-small.en-q5_1.bin)"

# Smaller Whisper, used for speech on cards below 10 GB
Download-Resumable `
    -Url "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-base.en.bin" `
    -DestPath (Join-Path $Root "models\whisper\ggml-base.en.bin") `
    -Label "Whisper Base EN (ggml-base.en.bin)"

# 3. Kokoro TTS ONNX + Voices
Download-Resumable `
    -Url "https://github.com/thewh1teagle/kokoro-onnx/releases/download/model-files-v1.0/kokoro-v1.0.onnx" `
    -DestPath (Join-Path $Root "models\tts\kokoro-v1.0.onnx") `
    -Label "Kokoro TTS (kokoro-v1.0.onnx)"

Download-Resumable `
    -Url "https://github.com/thewh1teagle/kokoro-onnx/releases/download/model-files-v1.0/voices-v1.0.bin" `
    -DestPath (Join-Path $Root "models\tts\voices-v1.0.bin") `
    -Label "Kokoro Voices (voices-v1.0.bin)"

Download-Resumable `
    -Url "https://huggingface.co/hexgrad/Kokoro-82M/resolve/main/config.json" `
    -DestPath (Join-Path $Root "models\tts\config.json") `
    -Label "Kokoro phoneme vocabulary (config.json)"

# 4. Qwen3-4B Instruct GGUF (Q4_K_M)
Download-Resumable `
    -Url "https://huggingface.co/Qwen/Qwen3-4B-GGUF/resolve/main/Qwen3-4B-Q4_K_M.gguf" `
    -DestPath (Join-Path $Root "models\llm\Qwen3-4B-Q4_K_M.gguf") `
    -Label "Qwen3-4B GGUF (Q4_K_M)"

# 5. Optional VisionPsy2-850M GGUF + mmproj
if (-not $SkipVision) {
    Write-Host "[Info] Vision provisioning enabled. Use -SkipVision to skip." -ForegroundColor Yellow
    Download-Resumable `
        -Url "https://huggingface.co/qvac/VisionPsy2-850M-GGUF/resolve/main/VisionPsy2-850M-q8_0.gguf" `
        -DestPath (Join-Path $Root "models\visual\VisionPsy2-850M-q8_0.gguf") `
        -Label "Vision Model GGUF"
    Download-Resumable `
        -Url "https://huggingface.co/qvac/VisionPsy2-850M-GGUF/resolve/main/mmproj-VisionPsy2-850M-q8.gguf" `
        -DestPath (Join-Path $Root "models\visual\mmproj-VisionPsy2-850M-q8.gguf") `
        -Label "Vision mmproj GGUF"
} else {
    Write-Host "[Skipped] Optional Vision models (-SkipVision)." -ForegroundColor DarkGray
}

Write-Host "All requested models are provisioned." -ForegroundColor Cyan
