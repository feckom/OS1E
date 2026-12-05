#Requires -Version 5.1
# Clean build, tests, then an uncompressed portable .7z in the project root.
# Only files listed here are staged, so personal data cannot slip in.
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot

$SevenZip = Get-Command "7z" -ErrorAction SilentlyContinue
if (-not $SevenZip) {
    Write-Host "ERROR: 7z was not found in PATH. Install 7-Zip and add its folder to PATH." -ForegroundColor Red
    exit 1
}

# Clean Release build plus smoke tests.
foreach ($old in ".cache\build", "bin\os1e.exe") {
    $path = Join-Path $Root $old
    if (Test-Path $path) { Remove-Item $path -Recurse -Force }
}
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "build.ps1") -Test
if ($LASTEXITCODE -ne 0) {
    Write-Host "ERROR: build or tests failed; no archive was made." -ForegroundColor Red
    exit 1
}

$Version = (Get-Content (Join-Path $Root "VERSION") -Raw).Trim()
$Name = "os1e_v$($Version.Replace('.', '_'))_$(Get-Date -Format yyMMdd_HH).7z"
$Archive = Join-Path $Root $Name
$Stage = Join-Path ([IO.Path]::GetTempPath()) "os1e-dist-$([guid]::NewGuid().ToString('N'))"
$Dist = Join-Path $Stage "OS1E"

function Copy-Into([string]$From, [string]$Folder) {
    $to = Join-Path $Dist $Folder
    New-Item -ItemType Directory -Force -Path $to | Out-Null
    Copy-Item (Join-Path $Root $From) $to -Recurse -Force
}
function Add-Note([string]$Folder, [string]$Text) {
    $to = Join-Path $Dist $Folder
    New-Item -ItemType Directory -Force -Path $to | Out-Null
    Set-Content -Path (Join-Path $to "README.txt") -Value $Text -Encoding ASCII
}

try {
    foreach ($f in "run.bat", "README.md", "LICENSE", "THIRD_PARTY_NOTICES.md", "CHANGELOG.md", "VERSION") { Copy-Into $f "" }
    foreach ($f in "bin\os1e.exe", "bin\onnxruntime.dll", "bin\onnxruntime_providers_shared.dll",
                   "bin\libespeak-ng.dll", "bin\espeak-ng-data") { Copy-Into $f "bin" }
    Copy-Into "bin\llama\llama-server.exe" "bin\llama"
    Copy-Into "bin\llama\*.dll" "bin\llama"
    Copy-Into "bin\whisper\Release\whisper-server.exe" "bin\whisper\Release"
    Copy-Into "bin\whisper\Release\*.dll" "bin\whisper\Release"

    # Visual C++ runtime next to every executable that needs it.
    $VsWhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    $VsPath = & $VsWhere -latest -products * -property installationPath
    $Crt = Get-ChildItem (Join-Path $VsPath "VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT") -Directory |
        Sort-Object FullName | Select-Object -Last 1
    if (-not $Crt) { throw "Visual C++ redistributable files were not found." }
    foreach ($folder in "bin", "bin\llama", "bin\whisper\Release") {
        Copy-Item (Join-Path $Crt.FullName "*.dll") (Join-Path $Dist $folder) -Force
    }

    Copy-Into "memory\schema.sql" "memory"
    Copy-Into "memorybout.md" "memory"
    Copy-Into "scripts\download_models.ps1" "scripts"
    foreach ($m in "llm", "vad", "whisper", "tts", "visual") {
        New-Item -ItemType Directory -Force -Path (Join-Path $Dist "models\$m") | Out-Null
    }
    Add-Note "models" "Models are not included. Run once:  powershell -ExecutionPolicy Bypass -File scripts\download_models.ps1"
    Add-Note "music" "Put your own mp3, wav, m4a, flac, wma or aac files here."

    Copy-Into "bin\onnxruntime\LICENSE" "licenses\onnxruntime"
    Copy-Into "bin\onnxruntime\ThirdPartyNotices.txt" "licenses\onnxruntime"
    Copy-Into "bin\llama\LICENSE-LLVM-OpenMP" "licenses\llama"
    Copy-Into "licenses\webrtc\LICENSE" "licenses\webrtc"
    Copy-Into "licenses\webrtc\PATENTS" "licenses\webrtc"
    Copy-Into "licensesbseil\LICENSE" "licensesbseil"

    # Last line of defence against personal data.
    $private = Get-ChildItem $Dist -Recurse -File |
        Where-Object { $_.Name -match '\.(db|db-wal|db-shm|log|mp3|m4a|flac|bmp)$|^quotes\.md$' }
    if ($private) { throw "Personal or temporary files in the staging folder: $($private.Name -join ', ')" }

    if (Test-Path $Archive) { Remove-Item $Archive -Force }
    Push-Location $Stage
    try { & $SevenZip.Source a -t7z -mx=0 -bd $Archive "OS1E" | Out-Null } finally { Pop-Location }
    if ($LASTEXITCODE -ne 0) { throw "7z failed with exit code $LASTEXITCODE" }
    Write-Host ("Created {0} ({1:N0} MB)" -f $Archive, ((Get-Item $Archive).Length / 1MB)) -ForegroundColor Green
} finally {
    if (Test-Path $Stage) { Remove-Item $Stage -Recurse -Force }
}
