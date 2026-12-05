#Requires -Version 5.1
param(
    [Parameter(Mandatory = $true)]
    [string]$Message,
    [string]$Section = "Changed",
    [switch]$NoBuild
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$RepoRoot = Split-Path -Parent $PSScriptRoot
Push-Location $RepoRoot
try {
    if ([string]::IsNullOrWhiteSpace((git status --porcelain | Out-String))) {
        Write-Host "No changes to commit." -ForegroundColor Yellow
        return
    }

    # Auto versioning: every commit bumps the patch number in VERSION; after x.y.99 comes x.(y+1).0.
    $VersionFile = Join-Path $RepoRoot "VERSION"
    $v = [version](Get-Content $VersionFile -Raw).Trim()
    $Version = if ($v.Build -ge 99) { "{0}.{1}.0" -f $v.Major, ($v.Minor + 1) }
        else { "{0}.{1}.{2}" -f $v.Major, $v.Minor, ($v.Build + 1) }
    Set-Content -Path $VersionFile -Value $Version -Encoding ASCII

    $Changelog = Join-Path $RepoRoot "CHANGELOG.md"
    # The pending changelog section takes the new version number.
    $text = [IO.File]::ReadAllText($Changelog)
    $text = $text.Replace("## [Unreleased]", "## [$Version] - $((Get-Date).ToString('yyyy-MM-dd'))")
    [IO.File]::WriteAllText($Changelog, $text)
    $Timestamp = (Get-Date).ToString("yyyy-MM-dd HH:mm")
    if (Test-Path $Changelog) {
        $Entry = "- [$Timestamp] v$Version ($Section) $(($Message -split "`n")[0].Trim())"
        Add-Content -Path $Changelog -Value $Entry -Encoding UTF8
    }

    git add -A
    git commit -m $Message
    if ($LASTEXITCODE -ne 0) { throw "git commit failed" }
    Write-Host "Committed v${Version}: $Message" -ForegroundColor Green

    # Rebuild so the version shown in the app always matches the changelog.
    if (-not $NoBuild) { & (Join-Path $PSScriptRoot "build.ps1") }
} finally {
    Pop-Location
}
