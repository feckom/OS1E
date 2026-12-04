# Changelog

All notable changes to **OS1E (OS1 Emulator)** are documented here.
`scripts/auto_commit.ps1` appends one line per commit at the end; versioning started at 0.2.0.

## [0.2.4] - 2026-12-04
### Added
- Silero VAD speech segmentation on the capture thread (`vad.threshold`, `vad.trailing_silence_ms`).
- Whisper speech-to-text on CUDA through a hidden `whisper-server` bound to 127.0.0.1, killed with the app (job object).
- Voice barge-in with a heuristic echo gate (not true echo cancellation).
- Debug overlay (D): listener state, VAD level, STT time, last 3 heard, last 3 spoken, modules used.
- `tests/listen_smoke.cpp`: transcription, barge-in and echo gate on synthesized audio.

### Fixed
- Microphone ring buffer filled once and then stalled, freezing the bottom waveform.

### Verified
- Live transcription, bottom waveform and voice barge-in confirmed by the user.

## [0.2.3] - 2026-12-04
### Added
- Kokoro text-to-speech (CPU) with a local eSpeak-NG phonemizer and WASAPI playback.
- Test Voice button, speech speed slider, live output volume, output wave driven by playback.
- Esc / Space stop speech and drop queued sentences.
- `scripts/fetch_deps.ps1`; speech smoke test (`scripts/build.ps1 -Test`).

### Changed
- Build locates MSVC with `vswhere` and compiles SQLite from the amalgamation.
- Native dependencies live in `bin/<name>/`.

## [0.2.2] - 2026-12-04
### Added
- F toggles fullscreen; D toggles the debug overlay; both are in the right-click menu.

### Fixed
- Right-click handling on the window's drag area.

## [0.2.1] - 2026-12-04
### Added
- One session record per app run, listed in Memory Explorer.
- Automatic patch versioning on commit; name and version shown in both windows.

### Changed
- `memory/assistant.db` is no longer tracked; it is created from `memory/schema.sql`.

## Before versioning - 2026-12-04
### Added
- Portable workspace (`bin/`, `models/`, `memory/`, `scripts/`, `src/`, `.cache/`).
- SQLite schema: `settings`, `sessions`, `episodes`, `facts`, `tasks_reminders`, `tool_logs`.
- Rectangular Direct2D main window, GPU check, WASAPI microphone capture.
- Settings and Memory Explorer, later redesigned as a custom Direct2D window.
- Model download script with startup check; `build.bat` and `run.bat`.
- App icon matching the output wave.

### Fixed
- Vision download fetched SmolVLM under the VisionPsy2 name; it now fetches VisionPsy2-850M.
- `models/tts/` was not ignored by git.

### Correction
- Early commit messages list barge-in and built-in tools as added. That overstated them: barge-in first
  worked in 0.2.3, and the tools in `src/tools.cpp` are still unconnected, several of them stubs.

## Commit log
- [2026-12-04 05:16] v0.2.4 (Added) feat: Silero VAD, CUDA Whisper speech-to-text and voice barge-in
