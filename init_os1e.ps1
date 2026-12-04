#Requires -Version 5.1
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

# These templates are from v0.1: they only fill gaps and never replace newer files.
function Write-IfMissing([string]$Path, [string]$Content) {
    if (Test-Path $Path) { Write-Host "Keeping existing $Path" -ForegroundColor DarkGray }
    else { Set-Content -Path $Path -Value $Content -Encoding UTF8 }
}

$ProjectRoot = if ($args.Count -gt 0 -and -not [string]::IsNullOrWhiteSpace($args[0])) {
    $args[0]
} else {
    Join-Path -Path (Get-Location).Path -ChildPath "os1e"
}

Write-Host "Initializing OS1E (OS1 Emulator) workspace at: $ProjectRoot" -ForegroundColor Cyan

# 1. Portable Directory Layout
$Dirs = @(
    "bin",
    "models\llm",
    "models\vad",
    "models\whisper",
    "models\visual",
    "memory",
    "scripts",
    "src",
    ".cache"
)

foreach ($d in $Dirs) {
    $fullPath = Join-Path -Path $ProjectRoot -ChildPath $d
    New-Item -ItemType Directory -Force -Path $fullPath | Out-Null
}

# 2. .gitignore
$GitIgnorePath = Join-Path -Path $ProjectRoot -ChildPath ".gitignore"
$GitIgnoreContent = @"
# Local cache, venvs, temp files
.cache/
*.tmp
*.log

# Heavy binaries, CUDA/runtime DLLs, and model weights
bin/*.exe
bin/*.dll
models/llm/*
models/vad/*
models/whisper/*
models/visual/*
!models/**/.gitkeep
!bin/.gitkeep

# SQLite runtime / journal files
memory/*.db-wal
memory/*.db-shm
memory/*.db-journal

# Build artifacts
build/
out/
*.obj
*.ilk
*.pdb
"@
Write-IfMissing $GitIgnorePath $GitIgnoreContent

foreach ($keepDir in @("bin", "models\llm", "models\vad", "models\whisper", "models\visual", "memory", "scripts", "src")) {
    $keepFile = Join-Path -Path $ProjectRoot -ChildPath "$keepDir\.gitkeep"
    if (-not (Test-Path $keepFile)) {
        New-Item -ItemType File -Path $keepFile -Force | Out-Null
    }
}

# 3. CHANGELOG.md
$ChangelogPath = Join-Path -Path $ProjectRoot -ChildPath "CHANGELOG.md"
if (-not (Test-Path $ChangelogPath)) {
    $Today = (Get-Date).ToString("yyyy-MM-dd")
    $ChangelogContent = @"
# Changelog

All notable changes to **OS1E (OS1 Emulator)** will be documented in this file.

## [Unreleased]

## [0.1.0] - $Today
### Added
- Initialized portable OS1E workspace (`bin/`, `models/`, `memory/`, `scripts/`, `src/`, `.cache/`).
- Configured SQLite3 schema (`settings`, `sessions`, `episodes`, `facts`, `tasks_reminders`, `tool_logs`) with default rectangular UI, voice-linked persona identity, AEC, and camera-optional settings.
- Added automated changelog and local `.git` commit helper (`scripts/auto_commit.ps1`).
"@
    Set-Content -Path $ChangelogPath -Value $ChangelogContent -Encoding UTF8
}

# 4. AGENTS.md (Project Memory & Architectural Rules)
$AgentsPath = Join-Path -Path $ProjectRoot -ChildPath "AGENTS.md"
$AgentsContent = @"
# OS1E (OS1 Emulator) — Project Memory & Architecture

## Identity & Dynamic Persona
- **Platform**: OS1E (OS1 Emulator) — Native C++ / Win32 + Direct2D + DWM application for Windows 11.
- **Dynamic Assistant Name**: Automatically maps active Kokoro voice ID (`af_heart` -> Heart, `af_sky` -> Sky, `bf_emma` -> Emma, `am_michael` -> Michael, `bm_george` -> George) unless overridden by user custom name in `settings`/`facts`.

## Hardware & Camera-Optional Policy
- **GPU Requirement**: NVIDIA GPU with >= 8 GB VRAM (CUDA acceleration for `llama.cpp`, `whisper.cpp`, and ONNX Runtime). Check VRAM at startup and report status in Settings.
- **Camera-Optional**: Must run cleanly with zero cameras connected or when vision is disabled in Settings. Unload VisionPsy2 and omit `capture_and_analyze_image` tool when no camera is active.

## Hyper-Modern Rectangular UI
- **Main Window**: Sleek widescreen rectangular borderless Win32 window (`760x440` default DIPs, DWM shadow, 1px hairline border, draggable via `HTCAPTION`) on a warm terracotta background (`#B84326` / `#C4492B`).
- **Dual Wave Analyzers**:
  - Top: Output analyzer driven by Kokoro TTS ring buffer.
  - Bottom: Mic analyzer driven by WASAPI capture + Silero VAD.
- **Right-Click Settings & Memory Explorer**: Opens custom dark UI (`#121316`) for Audio/Devices/Volume/AEC, Optional Camera, SQLite3 Memory Explorer (search, granular & bulk delete + `VACUUM`), and Advanced/Hardware telemetry.

## Local Pipeline & Tools (English Voice Pipeline)
- **VAD**: Silero VAD (`models/vad/`)
- **STT**: CUDA Whisper (`models/whisper/`)
- **LLM**: CUDA Qwen3-4B GGUF (`models/llm/`, default `/no_think`, plain spoken text without Markdown/emojis)
- **Vision**: Optional VisionPsy2 GGUF + mmproj (`models/visual/`) invoked on-demand
- **TTS**: Kokoro TTS streaming sentence-by-sentence with instant `barge-in`
- **Built-in Tools**: `get_current_datetime`, `get_weather` (Open-Meteo), `web_search`, `capture_and_analyze_image` (conditional), `memory_upsert_fact`, `memory_manage_task`

## Workflow & Portability Rules
- Keep all build caches, temporary files, and virtual environments inside `.cache/`.
- Update `CHANGELOG.md` and run `scripts/auto_commit.ps1` after every verified milestone.
"@
Write-IfMissing $AgentsPath $AgentsContent

# 5. Automated Changelog + Git Commit Helper Script
$AutoCommitPath = Join-Path -Path $ProjectRoot -ChildPath "scripts\auto_commit.ps1"
$AutoCommitContent = @"
#Requires -Version 5.1
param(
    [Parameter(Mandatory = `$true)]
    [string]`$Message,
    [string]`$Section = "Changed"
)

Set-StrictMode -Version Latest
`$ErrorActionPreference = "Stop"

`$RepoRoot = Split-Path -Parent `$PSScriptRoot
Push-Location `$RepoRoot
try {
    `$Changelog = Join-Path `$RepoRoot "CHANGELOG.md"
    `$Timestamp = (Get-Date).ToString("yyyy-MM-dd HH:mm")
    if (Test-Path `$Changelog) {
        `$Entry = "- [`$Timestamp] (`$Section) `$Message"
        Add-Content -Path `$Changelog -Value `$Entry -Encoding UTF8
    }

    git add -A
    `$status = git status --porcelain
    if (-not [string]::IsNullOrWhiteSpace(`$status)) {
        git commit -m `$Message
        Write-Host "Committed milestone: `$Message" -ForegroundColor Green
    } else {
        Write-Host "No changes to commit." -ForegroundColor Yellow
    }
} finally {
    Pop-Location
}
"@
Write-IfMissing $AutoCommitPath $AutoCommitContent

# 6. Initial SQLite3 Schema & Default Settings
$SchemaPath = Join-Path -Path $ProjectRoot -ChildPath "memory\schema.sql"
$DbPath = Join-Path -Path $ProjectRoot -ChildPath "memory\assistant.db"

$SchemaSql = @"
PRAGMA journal_mode = WAL;
PRAGMA foreign_keys = ON;

CREATE TABLE IF NOT EXISTS settings (
    setting_key TEXT PRIMARY KEY,
    setting_value TEXT NOT NULL,
    updated_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
);

CREATE TABLE IF NOT EXISTS sessions (
    session_id TEXT PRIMARY KEY,
    started_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
    ended_at TEXT,
    summary TEXT
);

CREATE TABLE IF NOT EXISTS episodes (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    session_id TEXT NOT NULL REFERENCES sessions(session_id) ON DELETE CASCADE,
    role TEXT NOT NULL CHECK(role IN ('user', 'assistant', 'system', 'vision', 'tool')),
    transcript TEXT NOT NULL,
    vision_summary TEXT,
    created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
);

CREATE TABLE IF NOT EXISTS facts (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    fact_key TEXT NOT NULL UNIQUE,
    fact_value TEXT NOT NULL,
    confidence REAL NOT NULL DEFAULT 1.0,
    source_episode_id INTEGER REFERENCES episodes(id) ON DELETE SET NULL,
    updated_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
);

CREATE TABLE IF NOT EXISTS tasks_reminders (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    content TEXT NOT NULL,
    status TEXT NOT NULL DEFAULT 'open' CHECK(status IN ('open', 'done', 'cancelled')),
    due_at TEXT,
    created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
);

CREATE TABLE IF NOT EXISTS tool_logs (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    session_id TEXT,
    tool_name TEXT NOT NULL,
    input_json TEXT,
    latency_ms INTEGER,
    status TEXT NOT NULL DEFAULT 'ok',
    created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
);

CREATE INDEX IF NOT EXISTS idx_episodes_session_time ON episodes(session_id, created_at);
CREATE INDEX IF NOT EXISTS idx_facts_key ON facts(fact_key);
CREATE INDEX IF NOT EXISTS idx_tasks_status ON tasks_reminders(status);

-- Default OS1E Settings
INSERT OR IGNORE INTO settings (setting_key, setting_value) VALUES
    ('window.width', '760'),
    ('window.height', '440'),
    ('window.always_on_top', '1'),
    ('ui.bg_primary', '#B84326'),
    ('ui.bg_secondary', '#C4492B'),
    ('ui.wave_color', '#F3DFD2'),
    ('audio.input_device_id', 'default'),
    ('audio.output_device_id', 'default'),
    ('audio.input_gain', '1.0'),
    ('audio.output_volume', '0.85'),
    ('audio.aec_enabled', '1'),
    ('vad.threshold', '0.50'),
    ('vad.trailing_silence_ms', '500'),
    ('tts.voice_id', 'af_sky'),
    ('tts.speed', '1.0'),
    ('identity.mode', 'auto_from_voice'),
    ('identity.custom_name', ''),
    ('vision.enabled', '1'),
    ('vision.device_id', 'auto'),
    ('vision.trigger_mode', 'on_demand'),
    ('llm.think_mode', '0'),
    ('llm.context_size', '8192'),
    ('llm.gpu_layers', '99'),
    ('gpu.min_vram_mb', '8192'),
    ('weather.default_location', ''),
    ('git.auto_commit', '1');
"@
Write-IfMissing $SchemaPath $SchemaSql

$SqliteCmd = Get-Command "sqlite3" -ErrorAction SilentlyContinue
$PythonCmd = Get-Command "python" -ErrorAction SilentlyContinue

if ($SqliteCmd) {
    Get-Content -Path $SchemaPath -Raw | & $SqliteCmd.Source $DbPath
    Write-Host "SQLite database initialized via sqlite3: $DbPath" -ForegroundColor Green
} elseif ($PythonCmd) {
    $pyCode = @"
import sqlite3, sys
conn = sqlite3.connect(sys.argv[1])
with open(sys.argv[2], 'r', encoding='utf-8') as f:
    conn.executescript(f.read())
conn.commit()
conn.close()
"@
    & $PythonCmd.Source -c $pyCode $DbPath $SchemaPath
    Write-Host "SQLite database initialized via Python sqlite3: $DbPath" -ForegroundColor Green
} else {
    Write-Warning "Neither 'sqlite3' nor 'python' was found in PATH. Schema saved to $SchemaPath."
}

# 7. Initialize local Git repository
$GitCmd = Get-Command "git" -ErrorAction SilentlyContinue
if ($GitCmd) {
    Push-Location $ProjectRoot
    try {
        if (-not (Test-Path ".git")) {
            & $GitCmd.Source init | Out-Null
        }
        $hasHead = $true
        try {
            & $GitCmd.Source rev-parse --verify HEAD 2>$null | Out-Null
        } catch {
            $hasHead = $false
        }
        & $GitCmd.Source rev-parse --verify --quiet HEAD | Out-Null
        if ($LASTEXITCODE -ne 0) { $hasHead = $false }
        if (-not $hasHead) {
            & $GitCmd.Source add . | Out-Null
            & $GitCmd.Source commit -m "chore: initialize OS1E workspace, SQLite settings/memory schema, and changelog" | Out-Null
            Write-Host "Local .git repository initialized with initial commit." -ForegroundColor Green
        } else {
            Write-Host "Local .git repository already has commits; nothing staged or committed." -ForegroundColor Yellow
        }
    } finally {
        Pop-Location
    }
} else {
    Write-Warning "'git' was not found in PATH. Skipping .git initialization."
}

Write-Host "OS1E workspace ready at $ProjectRoot" -ForegroundColor Cyan
