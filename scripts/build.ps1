#Requires -Version 5.1
param([switch]$Test)
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $PSScriptRoot
$Build = Join-Path $Root ".cache\build"
$BinDir = Join-Path $Root "bin"
New-Item -ItemType Directory -Force -Path $Build, $BinDir | Out-Null

& (Join-Path $PSScriptRoot "fetch_deps.ps1")

# Locate MSVC through vswhere (works for any edition and install path).
$VsWhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $VsWhere)) { throw "Visual Studio Build Tools not found (vswhere.exe missing)." }
$VsPath = & $VsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $VsPath) { throw "No MSVC x64 toolset installed." }
$VcVars = Join-Path $VsPath "VC\Auxiliary\Build\vcvars64.bat"
$env:PATH = "$(Split-Path -Parent $VsWhere);$env:PATH"

$Version = (Get-Content (Join-Path $Root "VERSION") -Raw).Trim()
$Commit = (git -C $Root rev-parse --short HEAD)
Set-Content -Path (Join-Path $Build "version.h") -Encoding ASCII -Value @(
    "#pragma once",
    "#define OS1E_NAME L`"OS1E`"",
    "#define OS1E_VERSION L`"$Version`""
    "#define OS1E_COMMIT `"$Commit`""
)

$Sqlite = (Get-ChildItem (Join-Path $BinDir "sqlite") -Directory | Select-Object -First 1).FullName
$Ort = Join-Path $BinDir "onnxruntime"
$OrtInc = Join-Path $Ort "build\native\include"
$OrtLib = Join-Path $Ort "runtimes\win-x64\native"

# Runtime files next to the executable.
# A running app locks its DLLs; copy only when missing or changed.
foreach ($dll in Get-ChildItem (Join-Path $OrtLib "*.dll")) {
    $to = Join-Path $BinDir $dll.Name
    if (-not (Test-Path $to) -or (Get-Item $to).Length -ne $dll.Length) { Copy-Item $dll.FullName $to -Force }
}
$Espeak = Join-Path $BinDir "espeak\eSpeak NG"
if (-not (Test-Path (Join-Path $BinDir "libespeak-ng.dll"))) { Copy-Item (Join-Path $Espeak "libespeak-ng.dll") $BinDir }
if (-not (Test-Path (Join-Path $BinDir "espeak-ng-data"))) {
    Copy-Item (Join-Path $Espeak "espeak-ng-data") $BinDir -Recurse
}

function Invoke-Msvc([string]$Command) {
    cmd.exe /c "`"$VcVars`" >nul && $Command"
    if ($LASTEXITCODE -ne 0) { throw "Build failed with exit code $LASTEXITCODE" }
}

$SqliteObj = Join-Path $Build "sqlite3.obj"
if (-not (Test-Path $SqliteObj)) {
    Invoke-Msvc "cl.exe /nologo /c /O2 /MD /DSQLITE_ENABLE_FTS5 /Fo`"$SqliteObj`" `"$Sqlite\sqlite3.c`""
}
$Speex = Join-Path $BinDir "speexdsp\speexdsp-SpeexDSP-1.2.1"
$SpeexLib = Join-Path $Build "speexdsp.lib"
if (-not (Test-Path $SpeexLib)) {
    $SpeexOut = Join-Path $Build "speex"
    New-Item -ItemType Directory -Force -Path $SpeexOut | Out-Null
    $Files = ("mdf", "preprocess", "filterbank", "fftwrap", "kiss_fft", "kiss_fftr" |
        ForEach-Object { "`"$Speex\libspeexdsp\$_.c`"" }) -join " "
    Invoke-Msvc "cl.exe /nologo /c /O2 /MD /DFLOATING_POINT /DUSE_KISS_FFT /DEXPORT= /I`"$Speex\include`" /I`"$Speex\libspeexdsp`" /Fo`"$SpeexOut\\`" $Files && lib.exe /nologo /OUT:`"$SpeexLib`" `"$SpeexOut\*.obj`""
}
$Common = "/I`"$Speex\include`" /nologo /utf-8 /std:c++17 /O2 /MD /EHsc /DUNICODE /D_UNICODE /DNOMINMAX /I`"$Sqlite`" /I`"$OrtInc`" /I`"$Build`" /I`"$Root\src`" /Fo`"$Build\\`""
$Libs = "`"$SpeexLib`" `"$SqliteObj`" `"$OrtLib\onnxruntime.lib`" ole32.lib user32.lib gdi32.lib"
$Res = Join-Path $Build "os1e.res"
# A running instance locks the exe; Windows still allows renaming it out of the way.
$Exe = Join-Path $BinDir "os1e.exe"
if (Test-Path $Exe) {
    try { [IO.File]::OpenWrite($Exe).Close() }
    catch { Move-Item $Exe (Join-Path $BinDir "os1e.old-$(Get-Date -Format HHmmss).exe") -Force }
}
Get-ChildItem $BinDir -Filter "os1e.old*.exe" | Remove-Item -ErrorAction SilentlyContinue
$Src = (Get-ChildItem (Join-Path $Root "src\*.cpp") | ForEach-Object { "`"$($_.FullName)`"" }) -join " "
Invoke-Msvc "rc.exe /nologo /fo`"$Res`" `"$Root\res\os1e.rc`" && cl.exe $Common /Fe`"$BinDir\os1e.exe`" $Src /link $Libs `"$Res`" /SUBSYSTEM:WINDOWS"
Write-Host "Built $BinDir\os1e.exe" -ForegroundColor Green

if ($Test) {
    Invoke-Msvc "cl.exe $Common /Fe`"$BinDir\tts_smoke.exe`" `"$Root\tests\tts_smoke.cpp`" `"$Root\src\speech.cpp`" `"$Root\src\audio_wasapi.cpp`" /link $Libs"
    Invoke-Msvc "cl.exe $Common /Fe`"$BinDir\listen_smoke.exe`" `"$Root\tests\listen_smoke.cpp`" `"$Root\src\listener.cpp`" `"$Root\src\server_process.cpp`" /link $Libs"
    $BrainSrc = (@("tests\brain_smoke.cpp", "src\brain.cpp", "src\db.cpp", "src\listener.cpp", "src\speech.cpp",
        "src\audio_wasapi.cpp", "src\server_process.cpp", "src\vision.cpp", "src\tools.cpp") | ForEach-Object { "`"$Root\$_`"" }) -join " "
    Invoke-Msvc "cl.exe $Common /Fe`"$BinDir\brain_smoke.exe`" $BrainSrc /link $Libs"
    Invoke-Msvc "cl.exe $Common /Fe`"$BinDir\tools_smoke.exe`" `"$Root\tests\tools_smoke.cpp`" `"$Root\src\tools.cpp`" `"$Root\src\db.cpp`" `"$Root\src\server_process.cpp`" /link $Libs"
    Invoke-Msvc "cl.exe $Common /Fe`"$BinDir\music_smoke.exe`" `"$Root\tests\music_smoke.cpp`" `"$Root\src\music.cpp`" /link $Libs"
    Invoke-Msvc "cl.exe $Common /Fe`"$BinDir\vision_smoke.exe`" `"$Root\tests\vision_smoke.cpp`" `"$Root\src\echo.cpp`" `"$Root\src\capture.cpp`" /link $Libs"
    Invoke-Msvc "cl.exe $Common /Fe`"$BinDir\caption_smoke.exe`" `"$Root\tests\caption_smoke.cpp`" `"$Root\src\speech.cpp`" `"$Root\src\audio_wasapi.cpp`" /link $Libs"
    $WebSearchSrc = (@("tests\web_search_loop_smoke.cpp", "src\brain.cpp", "src\db.cpp",
        "src\server_process.cpp", "src\vision.cpp", "src\tools.cpp") | ForEach-Object { "`"$Root\$_`"" }) -join " "
    Invoke-Msvc "cl.exe $Common /Fe`"$BinDir\web_search_loop_smoke.exe`" $WebSearchSrc /link $Libs"
    Push-Location $Root
    try {
        & "$BinDir\web_search_loop_smoke.exe"; if ($LASTEXITCODE -ne 0) { throw "web_search_loop_smoke failed" }
        & "$BinDir\music_smoke.exe"; if ($LASTEXITCODE -ne 0) { throw "music_smoke failed" }
        & "$BinDir\vision_smoke.exe"; if ($LASTEXITCODE -ne 0) { throw "vision_smoke failed" }
        & "$BinDir\caption_smoke.exe"; if ($LASTEXITCODE -ne 0) { throw "caption_smoke failed" }
        & "$BinDir\tools_smoke.exe"; if ($LASTEXITCODE -ne 0) { throw "tools_smoke failed" }
        & "$BinDir\tts_smoke.exe"; if ($LASTEXITCODE -ne 0) { throw "tts_smoke failed" }
        & "$BinDir\listen_smoke.exe"; if ($LASTEXITCODE -ne 0) { throw "listen_smoke failed" }
        & "$BinDir\brain_smoke.exe"; if ($LASTEXITCODE -ne 0) { throw "brain_smoke failed" }
    }
    finally { Pop-Location }
}
