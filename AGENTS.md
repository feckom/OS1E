# OS1E (OS1 Emulator) — Project Memory & Architecture

## Identity & Dynamic Persona
- **Platform**: OS1E (OS1 Emulator) — Native C++ / Win32 + Direct2D + DWM application for Windows 11.
- **Dynamic Assistant Name**: Automatically maps active Kokoro voice ID (f_heart -> Heart, f_sky -> Sky, f_emma -> Emma, m_michael -> Michael, m_george -> George) unless overridden by user custom name in settings/acts.

## Hardware & Camera-Optional Policy
- **GPU Requirement**: NVIDIA GPU with >= 8 GB VRAM (CUDA acceleration for llama.cpp, whisper.cpp, and ONNX Runtime). Check VRAM at startup and report status in Settings.
- **Camera-Optional**: Must run cleanly with zero cameras connected or when vision is disabled in Settings. Unload VisionPsy2 and omit capture_and_analyze_image tool when no camera is active.

## Hyper-Modern Rectangular UI
- **Main Window**: Sleek widescreen rectangular borderless Win32 window (760x440 default DIPs, DWM shadow, 1px hairline border, draggable via HTCAPTION) on a warm terracotta background (#B84326 / #C4492B).
- **Dual Wave Analyzers**:
  - Top: Output analyzer driven by Kokoro TTS ring buffer.
  - Bottom: Mic analyzer driven by WASAPI capture + Silero VAD.
- **Right-Click Settings & Memory Explorer**: Opens custom dark UI (#121316) for Audio/Devices/Volume/AEC, Optional Camera, SQLite3 Memory Explorer (search, granular & bulk delete + VACUUM), and Advanced/Hardware telemetry.

## Local Pipeline & Tools (English Voice Pipeline)
- **VAD**: Silero VAD (models/vad/)
- **STT**: CUDA Whisper (models/whisper/)
- **LLM**: CUDA Qwen3-4B GGUF (models/llm/, default /no_think, plain spoken text without Markdown/emojis)
- **Reply guards** (src/model_text.h): repeat/presence penalties and bounded max_tokens; <think>, <tools> and tool-call tags never reach TTS; a repeated sentence ends generation; a successful look is spoken directly as "I see: ..." with no second LLM round
- **Vision**: Optional VisionPsy2 GGUF + mmproj (models/visual/) invoked on-demand, kept loaded for 2 minutes only if >= 1 GB VRAM stays free
- **TTS**: Kokoro TTS streaming sentence-by-sentence with bounded lookahead synthesis (`kMaxLookahead = 2` via `SynthProc` + `WorkerProc` in `src/speech.cpp`) and instant barge-in (generation guards + `Stop()` immediately discard in-flight/pre-synthesized audio)
- **Built-in Tools**: get_current_datetime, get_weather (Open-Meteo), web_search, capture_and_analyze_image (conditional), memory_upsert_fact, memory_manage_task

## Workflow & Portability Rules
- Keep all build caches, temporary files, and virtual environments inside .cache/.
- Native dependencies live in bin/<name>/ (fetched by scripts/fetch_deps.ps1, never committed); there is no third_party/ directory.
- After every verified change, run scripts/auto_commit.ps1 -Message "..." (it bumps VERSION, going from x.y.99 to x.(y+1).0, appends to CHANGELOG.md and commits), then rebuild so the exe shows the new version.
- memory/assistant.db is personal data and stays out of git; the app creates it from memory/schema.sql.
