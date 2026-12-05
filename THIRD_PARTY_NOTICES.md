# Third-party notices

Check each project's own license text before redistributing.

## Included in the portable archive

| Component | Used for | License |
|---|---|---|
| llama.cpp (llama-server) | Language and vision models | MIT |
| whisper.cpp (whisper-server) | Speech to text | MIT |
| ONNX Runtime | Voice detection, speech synthesis | MIT |
| eSpeak NG (`libespeak-ng.dll`, data) | Phonemes for speech synthesis | **GPL-3.0-or-later** (source: https://github.com/espeak-ng/espeak-ng) |
| WebRTC Audio Processing M124 (linked into `os1e.exe`; prebuilt by https://github.com/get-wrecked/webrtc-audioprocessing) | Echo cancellation | BSD-3-Clause with patent grant (`licenses/webrtc`) |
| Abseil, and other code inside that WebRTC library (such as PFFFT, Ooura FFT) | Used by WebRTC | Apache-2.0 (Abseil, `licenses/abseil`); each part's own terms |
| SQLite | Memory | Public domain |
| NVIDIA CUDA runtime DLLs | GPU acceleration | NVIDIA CUDA Toolkit EULA (redistributable components) |
| LLVM OpenMP, SDL2 | Used by the model servers | Apache-2.0 with LLVM exception; zlib |
| Microsoft Visual C++ runtime | C++ runtime | Microsoft Visual Studio redistributable terms |

eSpeak NG is copyleft: distributing OS1E together with it can place GPL obligations on the whole
distribution. Resolve this before publishing an archive.

## Downloaded by the user (not included)

Qwen3, Whisper, Silero VAD, Kokoro and VisionPsy2 models, each under the license on its model page.

## Services contacted by tools

Open-Meteo, wttr.in, DuckDuckGo, Cloudflare (connectivity check).
