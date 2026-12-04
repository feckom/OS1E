#Requires -Version 5.1
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $PSScriptRoot
$CacheBuild = Join-Path $Root ".cache\build"
$BinDir = Join-Path $Root "bin"
New-Item -ItemType Directory -Force -Path $CacheBuild | Out-Null
New-Item -ItemType Directory -Force -Path $BinDir | Out-Null

$VcVars = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
$SqliteInc = "C:\Users\Operator\AppData\Local\Programs\Miniconda3\Library\include"
$SqliteLib = "C:\Users\Operator\AppData\Local\Programs\Miniconda3\Library\lib\sqlite3.lib"
$SqliteDll = "C:\Users\Operator\AppData\Local\Programs\Miniconda3\Library\bin\sqlite3.dll"

if (Test-Path $SqliteDll) {
    Copy-Item -Path $SqliteDll -Destination (Join-Path $BinDir "sqlite3.dll") -Force
}

$Version = (Get-Content (Join-Path $Root "VERSION") -Raw).Trim()
Set-Content -Path (Join-Path $CacheBuild "version.h") -Encoding ASCII -Value @(
    "#pragma once",
    "#define OS1E_NAME L`"OS1E`"",
    "#define OS1E_VERSION L`"$Version`""
)

$SrcFiles = @(
    (Join-Path $Root "src\main.cpp"),
    (Join-Path $Root "src\gpu_info.cpp"),
    (Join-Path $Root "src\db.cpp"),
    (Join-Path $Root "src\audio_wasapi.cpp"),
    (Join-Path $Root "src\settings_window.cpp"),
    (Join-Path $Root "src\tools.cpp")
) -join '" "'

$OutExe = Join-Path $BinDir "os1e.exe"
$ResFile = Join-Path $CacheBuild "os1e.res"
$ResSrc = Join-Path $Root "res\os1e.rc"
$Cmd = "`"$VcVars`" && rc.exe /nologo /fo`"$ResFile`" `"$ResSrc`" && cl.exe /nologo /utf-8 /std:c++17 /O2 /EHsc /DUNICODE /D_UNICODE /I`"$SqliteInc`" /I`"$CacheBuild`" /Fo`"$CacheBuild\\`" /Fe`"$OutExe`" `"$SrcFiles`" /link `"$SqliteLib`" `"$ResFile`" /SUBSYSTEM:WINDOWS"

cmd.exe /c $Cmd
if ($LASTEXITCODE -ne 0) {
    throw "Build failed with exit code $LASTEXITCODE"
}
Write-Host "Built $OutExe successfully." -ForegroundColor Green
