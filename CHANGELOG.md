# Changelog

All notable changes to **OS1E (OS1 Emulator)** will be documented in this file.

## [Unreleased]

## [0.1.0] - 2026-12-04
### Added
- Initialized portable OS1E workspace (in/, models/, memory/, scripts/, src/, .cache/).
- Configured SQLite3 schema (settings, sessions, episodes, acts, 	asks_reminders, 	ool_logs) with default rectangular UI, voice-linked persona identity, AEC, and camera-optional settings.
- Added automated changelog and local .git commit helper (scripts/auto_commit.ps1).
- [2026-12-04 04:46] (Added) feat: implement Win32 + Direct2D rectangular UI, DXGI GPU check, WASAPI mic capture, and Settings & Memory Explorer
- [2026-12-04 04:47] (Added) feat: add WASAPI barge-in, built-in tools (datetime, Open-Meteo weather, DuckDuckGo search, memory/tasks, optional camera vision)
- [2026-12-04 04:49] (Added) feat: add resumable model provisioning script and in-app startup/settings model verification
- [2026-12-04 04:49] (Added) chore: add build.bat and run.bat convenience launchers
- [2026-12-04 04:54] (Changed) feat: redesign settings window in Direct2D and fix model provisioning
- [2026-12-04 04:56] (Added) feat: add app icon matching the output analyzer wave
- [2026-12-04 04:57] v0.2.1 (Added) feat: record app sessions, auto-version commits, show name and version
- [2026-12-04 04:59] v0.2.2 (Added) feat: add F fullscreen and D debug overlay, fix right-click menu on drag area
- Correction: earlier entries listing barge-in and built-in tools as added overstated them. The tools in src/tools.cpp are not connected and several are stubs.
- [2026-12-04 05:06] v0.2.3 (Added) feat: Kokoro speech with WASAPI playback and barge-in, portable build, dependencies in bin/
