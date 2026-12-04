#Requires -Version 5.1
# Downloads pinned native dependencies into bin/<name>/ (nothing is installed system-wide).
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$Deps = Join-Path $Root "bin"
$Cache = Join-Path $Root ".cache\deps"
New-Item -ItemType Directory -Force -Path $Deps, $Cache | Out-Null

function Get-File([string]$Url, [string]$Name = (Split-Path -Leaf $Url)) {
    $dest = Join-Path $Cache $Name
    if (-not (Test-Path $dest)) {
        Write-Host "[Downloading] $Url"
        & curl.exe -sS -L --fail --retry 3 -C - -o "$dest.part" $Url
        if ($LASTEXITCODE -ne 0) { throw "Download failed: $Url" }
        Move-Item "$dest.part" $dest -Force
    }
    return $dest
}
function Expand-Dep([string]$Name, [string[]]$Urls) {
    $dir = Join-Path $Deps $Name
    if (Test-Path (Join-Path $dir ".ok")) { return }
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    foreach ($u in $Urls) { Expand-Archive -Path (Get-File $u) -DestinationPath $dir -Force }
    New-Item -ItemType File -Path (Join-Path $dir ".ok") -Force | Out-Null
}

Expand-Dep "sqlite" @("https://sqlite.org/2025/sqlite-amalgamation-3500400.zip")
$ort = Join-Path $Deps "onnxruntime"
if (-not (Test-Path (Join-Path $ort ".ok"))) {
    $pkg = Get-File "https://www.nuget.org/api/v2/package/Microsoft.ML.OnnxRuntime/1.22.0" "onnxruntime-1.22.0.zip"
    Expand-Archive -Path $pkg -DestinationPath $ort -Force
    New-Item -ItemType File -Path (Join-Path $ort ".ok") -Force | Out-Null
}
$llama = "https://github.com/ggml-org/llama.cpp/releases/download/b12973"
Expand-Dep "llama" @("$llama/llama-b12973-bin-win-cuda-12.4-x64.zip", "$llama/cudart-llama-bin-win-cuda-12.4-x64.zip")
Expand-Dep "whisper" @("https://github.com/ggml-org/whisper.cpp/releases/download/b5907/whisper-bin-win-cuda-12.4.0-x64.zip")

$speex = Join-Path $Deps "speexdsp"
if (-not (Test-Path (Join-Path $speex ".ok"))) {
    $zip = Get-File "https://github.com/xiph/speexdsp/archive/refs/tags/SpeexDSP-1.2.1.zip" "speexdsp-1.2.1.zip"
    Expand-Archive -Path $zip -DestinationPath $speex -Force
    Set-Content -Encoding ASCII -Path (Join-Path $speex "speexdsp-SpeexDSP-1.2.1\include\speex\speexdsp_config_types.h") -Value @(
        "#pragma once", "#include <stdint.h>", "typedef int16_t spx_int16_t;", "typedef uint16_t spx_uint16_t;",
        "typedef int32_t spx_int32_t;", "typedef uint32_t spx_uint32_t;")
    New-Item -ItemType File -Path (Join-Path $speex ".ok") -Force | Out-Null
}
$espeak = Join-Path $Deps "espeak"
if (-not (Test-Path (Join-Path $espeak ".ok"))) {
    $msi = Get-File "https://github.com/espeak-ng/espeak-ng/releases/download/1.52.0/espeak-ng.msi"
    # Administrative extract: unpacks files without installing.
    $p = Start-Process msiexec.exe -ArgumentList "/a `"$msi`" /qn TARGETDIR=`"$espeak`"" -Wait -PassThru
    if ($p.ExitCode -ne 0) { throw "espeak-ng extraction failed ($($p.ExitCode))" }
    New-Item -ItemType File -Path (Join-Path $espeak ".ok") -Force | Out-Null
}
Write-Host "Dependencies ready in $Deps" -ForegroundColor Green
