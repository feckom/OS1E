#Requires -Version 5.1
param(
    [Parameter(Mandatory = $true)]
    [string]$Message,
    [string]$Section = "Changed"
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$RepoRoot = Split-Path -Parent $PSScriptRoot
Push-Location $RepoRoot
try {
    $Changelog = Join-Path $RepoRoot "CHANGELOG.md"
    $Timestamp = (Get-Date).ToString("yyyy-MM-dd HH:mm")
    if (Test-Path $Changelog) {
        $Entry = "- [$Timestamp] ($Section) $Message"
        Add-Content -Path $Changelog -Value $Entry -Encoding UTF8
    }

    git add -A
    $status = git status --porcelain
    if (-not [string]::IsNullOrWhiteSpace($status)) {
        git commit -m $Message
        Write-Host "Committed milestone: $Message" -ForegroundColor Green
    } else {
        Write-Host "No changes to commit." -ForegroundColor Yellow
    }
} finally {
    Pop-Location
}
