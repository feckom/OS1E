# Changelog

All notable changes to **OS1E (OS1 Emulator)** are documented here.
`scripts/auto_commit.ps1` appends one line per commit at the end; versioning started at 0.2.0.

## [0.3.42] - 2026-12-06
### Changed
- With shuffle off, the announced track is the one playing; beat analysis starts fresh for each track.
- No request is sent without a running model server; invalid GPU memory counters are ignored.
- Settings read the changelog when loaded, not every second.

## [0.3.41] - 2026-12-05
### Changed
- A name without "Hey" needs a pause after it; coughs and weather remarks no longer trigger replies.

## [0.3.41] - 2026-12-05
### Changed
- The speech model download is checked, retried and reported when it fails.

## [0.3.41] - 2026-12-05
### Changed
- Dates such as 9/11 are no longer calculated.

## [0.3.40] - 2026-12-05
### Changed
- The weather report names tomorrow.

## [0.3.40] - 2026-12-05
### Changed
- Hesitations such as "uh" are ignored; "let me look it up" now really searches.

## [0.3.40] - 2026-12-05
### Changed
- Simple arithmetic is computed by the app and is not stored as a memory fact.

## [0.3.39] - 2026-12-05
### Changed
- Wake word tones mark the start and end of listening; no double tone, none for unaddressed speech.

## [0.3.38] - 2026-12-05
### Changed
- A weather question always calls the weather tool instead of only promising to.

## [0.3.37] - 2026-12-05
### Changed
- Island: the camera icon sits right after the speaker.

## [0.3.36] - 2026-12-05
### Changed
- Island: one icon cycles repeat and shuffle.

## [0.3.35] - 2026-12-05
### Changed
- The wake word is more forgiving, and a bare call is confirmed by a sound.

## [0.3.35] - 2026-12-05
### Changed
- Lyrics no longer show a leftover bracket.

## [0.3.34] - 2026-12-05
### Changed
- Island: play/pause icon; the captions icon cycles off, captions, lyrics, both; text cursor icon for typing.

## [0.3.33] - 2026-12-05
### Changed
- Lyrics and captions commands accept more wordings.

## [0.3.33] - 2026-12-05
### Changed
- With the wake word on, speech without the name lowers music only halfway.

## [0.3.32] - 2026-12-05
### Changed
- The top wave follows the music: tempo, beats, bass, voice and treble.

## [0.3.31] - 2026-12-05
### Changed
- Optional wake word "Hey <assistant name>" (Settings > Audio).

## [0.3.30] - 2026-12-05
### Changed
- Speech to text and lyrics use Whisper large-v3-turbo; the app downloads it when it is missing.

## [0.3.29] - 2026-12-05
### Changed
- Repeat and shuffle always cover the whole music folder; repeat one is gone.

## [0.3.28] - 2026-12-05
### Changed
- Shuffle and repeat are remembered between starts.

## [0.3.27] - 2026-12-05
### Changed
- The About page lists the changes of recent versions, as many as fit.

## [0.3.26] - 2026-12-05
### Changed
- Switching captions or muting the microphone by key or icon is confirmed on screen.

## [0.3.25] - 2026-12-05
### Changed
- The lyrics switch on Settings > Screen is labelled Show lyrics.

## [0.3.24] - 2026-12-05
### Changed
- Captions and song lyrics are switched independently (L key, "show lyrics" / "hide lyrics", Settings > Screen), and generating missing lyrics has its own switch.

## [0.3.23] - 2026-12-05
### Changed
- The echo canceller diagnostics no longer count silence as missing reference audio.

## [0.3.22] - 2026-12-05
### Changed
- The voice model is loaded at startup, so the first reply starts sooner.

## [0.3.21] - 2026-12-05
### Changed
- 8 GB cards that report slightly less no longer get the low-VRAM warning.

## [0.3.20] - 2026-12-05
### Changed
- After asking for a particular track, the rest of the folder follows it.

## [0.3.19] - 2026-12-05
### Changed
- Settings > Audio has separate volumes for the assistant and the music; the Settings window has no minimise button.

## [0.3.18] - 2026-12-05
### Changed
- README: current music commands and the right place of the night dimming switch.

## [0.3.17] - 2026-12-05
### Changed
- Larger text on the Settings pages.

## [0.3.16] - 2026-12-05
### Changed
- The Settings side panel text is larger still.

## [0.3.15] - 2026-12-05
### Changed
- Larger text in the Settings side panel.

## [0.3.14] - 2026-12-05
### Changed
- "Play music" and more ways of asking for the next track work directly; a tool call written as plain text is run instead of read aloud.

## [0.3.13] - 2026-12-05
### Changed
- The build compiles source files in parallel.

## [0.3.12] - 2026-12-05
### Changed
- Speech recognition uses Whisper small.en again on every card; base.en is no longer used.

## [0.3.11] - 2026-12-05
### Changed
- Build fix for the VRAM reading (missing header).

## [0.3.10] - 2026-12-05
### Changed
- The VRAM bar under Advanced shows the memory used by all processes, the model servers included.

## [0.3.9] - 2026-12-05
### Changed
- The About page has the changelog built in and shows the release date; release archives include CHANGELOG.md.

## [0.3.8] - 2026-12-05
### Changed
- The Settings side tabs are more compact.

## [0.3.7] - 2026-12-05
### Changed
- The About page lists what is new in the running version, from CHANGELOG.md.

## [0.3.6] - 2026-12-05
### Changed
- Settings tabs are called Audio and Vision.

## [0.3.5] - 2026-12-05
### Changed
- Settings has an About page with the name, version and author.

## [0.3.4] - 2026-12-05
### Changed
- The Settings window is 18 percent smaller.

## [0.3.3] - 2026-12-05
### Changed
- The vision server stays loaded for 2 minutes when enough VRAM is free, so a second look is faster.

## [0.3.2] - 2026-12-05
### Changed
- The first sentence of a reply may start speaking at a comma.

## [0.3.1] - 2026-12-05
### Changed
- The date, memory facts and tasks follow the earlier turns, so the model can reuse its prompt cache.

## [0.3.0] - 2026-12-05
### Changed
- The model gets the last 8 exchanges instead of 14.

## [0.2.99] - 2026-12-05
### Changed
- Speech recognition uses Whisper base.en below 10 GB of VRAM when the model is present.

## [0.2.98] - 2026-12-05
### Changed
- The pause that ends an utterance is 600 ms instead of 900 ms.

## [0.2.97] - 2026-12-05
### Changed
- Versioning: after x.y.99 comes x.(y+1).0.

## [0.2.96] - 2026-12-05
### Fixed
- Slower replies on older hardware: no extra llama-server flags below 10 GB VRAM, the unquantized Whisper model is preferred when present, vision runs on the GPU again, lyrics use their own Whisper server, and the post-speech cooldown is 150 ms.

## [0.2.95] - 2026-12-05
### Changed
- The microphone line is another 40 percent shorter.

## [0.2.94] - 2026-12-05
### Changed
- The microphone line is 40 percent shorter and stays centred.

## [0.2.93] - 2026-12-05
### Fixed
- A settings read interrupted by a locked database is retried instead of leaving defaults until restart.
- Lyrics no longer start a second Whisper server while the shared one is loading or the app is closing.
- The output device is watched off the window thread, and a momentary gap during a device switch is ignored.

### Changed
- Live speech is transcribed without Whisper's higher-temperature retries.

## [0.2.92] - 2026-12-05
### Added
- Without any audio output device, captions turn on by themselves and replies are shown only as captions.

### Changed
- Third-party notices and the portable archive list WebRTC Audio Processing instead of SpeexDSP.

### Removed
- The "Trigger mode" and "Automatic milestone commits" settings, which did nothing.

## [0.2.90] - 2026-12-05
### Fixed
- A spoken city keeps its location when the model adds the country.
- Unterminated search results are skipped safely, Wikipedia text is no longer cut at "<", and a place without a country has no stray comma.

## [0.2.88] - 2026-12-05
### Fixed
- The name question is asked once per run and answered only by the next thing said.
- Interrupted or failed turns no longer leave the conversation unanswered in the model context.
- Split or unusable tool-call tags are not spoken or run, skipped tool-call indexes are ignored, and a successful web search clears an earlier failure.

## [0.2.87] - 2026-12-05
### Fixed
- "Download missing models" fetches the vision models also without a camera.
- Esc, Tab and Enter on the text pill no longer stop the reply by themselves.
- The island highlight stays on the island after a resize, the camera preview moves below the open island, and a replaced pasted image is deleted.
- Settings shows current free VRAM, reloads after a memory restore, and lays out the audio rows without overlap; echo cancellation sits next to barge-in.
- The Models tab requires the Kokoro config.json, asks for a restart after a download and no longer reads the disk while painting.

## [0.2.81] - 2026-12-05
### Changed
- When nothing is happening the window redraws about 30 times a second instead of continuously.
- The weather location is no longer read from the database on every frame.

## [0.2.80] - 2026-12-05
### Fixed
- A track that opens but yields no audio no longer loops forever.
- A language model connection that breaks mid-reply counts as a failure.
- A lost microphone is reported as failed and retried after a pause.
- Deleting a pasted image with Backspace removes its file; long input and log lines never split a character.
- Settings no longer repositions unmoved text fields; free VRAM and repeated database opening report correctly.

## [0.2.79] - 2026-12-05
### Fixed
- Clearing or deleting sessions no longer stops later conversation from being stored.
- The microphone wave shows its whole history, not only the last 10 ms.
- A tool deadline can no longer turn into an unlimited network timeout.
- A camera preview that closes early no longer stalls a capture for 4 s; an open preview counts as a busy camera.
- A model server that never becomes ready is stopped.
- Muting while words are being transcribed keeps that state and resets the voice detector.
- Two-line subtitles stay whole, a failed lyrics write never replaces the file, and dots in folder names are not extensions.
- Exit from the island closes the window properly; guards for GPU enumeration, damaged voice archives, cue playback and concurrent fact saves.

## [0.2.78] - 2026-12-05
### Changed
- Utterances under 1.5 s need at least 420 ms of voice to be transcribed, and punctuation-only transcripts are dropped.
- `--debug-log` records echo canceller state, resets and microphone level before and after cancellation.

## [0.2.77] - 2026-12-05
### Fixed
- Without voice barge-in (or echo cancellation) the microphone is now strictly half duplex: frames are dropped before the VAD while OS1E speaks and for `audio.post_tts_cooldown_ms` (400) afterwards, and an utterance in progress is discarded.

## [0.2.76] - 2026-12-05
### Added
- Settings > Audio & Voice > "Voice interruption (barge-in)" switch. With it or echo cancellation off, the microphone is ignored while OS1E speaks; Esc / Space still stop it.

## [0.2.75] - 2026-12-05
### Added
- `--debug-log` writes a detailed trace of startup, hardware, audio/VAD and model communication to `.cache/debug_log.txt`.

## [0.2.74] - 2026-12-05
### Changed
- A more compact list of local models on the Models tab.

## [0.2.73] - 2026-12-05
### Added
- The Models tab shows the RAM and VRAM in use now, per process that runs models.

## [0.2.71] - 2026-12-04
### Added
- "What do you see?" and other camera looks show a live preview in the top-right corner with a 3-second countdown. Any key, speaking, typing or minimising cancels it; a camera that is off is never opened; a minimised window is asked to be restored first.

## [0.2.70] - 2026-12-04
### Changed
- The on-screen time and date sit lower.

## [0.2.69] - 2026-12-04
### Changed
- Smaller on-screen date, weather icon and temperature; time and date a little lower.

## [0.2.68] - 2026-12-04
### Changed
- The on-screen clock is 20 percent smaller.

## [0.2.67] - 2026-12-04
### Fixed
- The Appearance & ambience card on the Screen tab holds its last hint.

## [0.2.66] - 2026-12-04
### Added
- Live camera preview under Camera & Vision.
- CPU frequency and load under Advanced > Hardware.

## [0.2.65] - 2026-12-04
### Added
- CPU type and RAM use under Advanced > Hardware.

## [0.2.64] - 2026-12-04
### Changed
- Appearance & ambience moved from Advanced to the Screen tab.

## [0.2.63] - 2026-12-04
### Changed
- The "Captions (T)" switch is now labelled "Captions".

## [0.2.62] - 2026-12-04
### Changed
- Captions and idle quotes moved to the Screen tab; quotes never start from 20:00 to 06:00.

## [0.2.61] - 2026-12-04
### Changed
- Memory settings moved from Advanced to the top of the Memory tab.

## [0.2.60] - 2026-12-04
### Added
- Persistent time, date and weather above the wave, with "show/hide time, date, weather" commands and a Screen settings tab.

## [0.2.59] - 2026-12-04
### Fixed
- Speech follows a change of output device during playback (committed together with 0.2.60).

## [0.2.58] - 2026-12-04
### Fixed
- An echoed `<tools>` block in a model reply is no longer read aloud; if nothing else is left for an
  attached image, the description is spoken. A reply that is only a tool name is dropped the same way.

## [0.2.57] - 2026-12-04
### Changed
- The mic line hides about a second into OS1E's speech and returns as soon as you speak.
- With audio cues on, the end-of-listening cue also sounds when a spoken reply finishes.

## [0.2.56] - 2026-12-04
### Changed
- A longer pause (0.9 s, adjustable in Audio & Voice) ends what you say. If you go on talking before
  the reply is heard, both parts are answered as one; a reply waits while you speak.

## [0.2.55] - 2026-12-04
### Changed
- The screen is always terracotta; the other colour themes and the theme setting are gone.
- From 20:00 to 06:00 the screen dims after 90 seconds without activity (can be turned off in Settings).

## [0.2.53] - 2026-12-04
### Added
- Slow tools have time limits, stop when interrupted, are logged as completed, failed or cancelled,
  and say a short "Still searching." after three seconds.

## [0.2.52] - 2026-12-04
### Added
- Optional expressive speech (Settings, off by default): pauses and a rare discourse marker.

## [0.2.51] - 2026-12-04
### Added
- Facts have a category and state; replaced values are kept as history until the fact is deleted;
  guesses never overwrite stated facts; Memory Explorer shows and changes them.

## [0.2.50] - 2026-12-04
### Changed
- Less per-frame and per-sentence allocation; timing of transcription, first sentence, synthesis and
  output opening in the Debug log.

## [0.2.49] - 2026-12-04
### Added
- Memory snapshots are .zip files written by the app, and can be restored from Settings > Memory.

## [0.2.48] - 2026-12-04
### Changed
- TODO list: the Wikipedia search fallback was already in place since 0.2.43.

## [0.2.47] - 2026-12-04
### Changed
- Speech keeps one event-driven output stream across sentences, reopened after a device change.

## [0.2.46] - 2026-12-04
### Fixed
- Camera presence is not re-enumerated for every model round; unreadable search pages are logged;
  database setup errors and a missing schema are reported.

## [0.2.45] - 2026-12-04
### Changed
- Stronger repetition penalties; a sentence repeated at once also ends the reply.

## [0.2.44] - 2026-12-04
### Fixed
- "What do you see?" is answered once as "I see: ..."; reasoning tags are no longer read aloud and a
  repeating reply is cut off.

## [0.2.43] - 2026-12-04
### Added
- Web search falls back to Wikipedia when DuckDuckGo refuses or fails.

## [0.2.42] - 2026-12-04
### Fixed
- Stopping a reply no longer closes a network handle another thread is using; exit cuts a reply short.
- Caption turns stay in step after an interruption; half downloaded answers are discarded.
- No busy loop while minimised; bounded speech queue; safer microphone restart, clipboard bitmaps,
  failed snapshots, lost graphics device and DPI changes.

## [0.2.40] - 2026-12-04
### Changed
- Memory Explorer and Debug log text can be selected by dragging across lines and copied.

## [0.2.39] - 2026-12-04
### Fixed
- Memory snapshot requests in more phrasings, also after "uh" or "can you", create one and say when.

## [0.2.38] - 2026-12-04
### Added
- "Debug log" view in Memory Explorer: this session only, searchable, copyable, never saved.

## [0.2.37] - 2026-12-04
### Changed
- Memory search is full-text: words in any order, prefixes, accents ignored, best match first.

## [0.2.36] - 2026-12-04
### Added
- Three silent startup wave animations, never the same twice in a row.

### Changed
- The mic line and version label stay hidden until you first speak or interact.

### Removed
- The optional spoken startup greeting and its setting.

## [0.2.35] - 2026-12-04
### Fixed
- A track that started could be answered with "I couldn't play it".

## [0.2.34] - 2026-12-04
### Fixed
- "Forget that" after a failed save could delete older memory.
- Server handle race, job handle leak and a lost final stream line.
- Tool calls without an id; malformed search links; `%` and `_` in memory search.

## [0.2.30] - 2026-12-04
### Added
- Voice commands for camera on/off, microphone mute and sound mute.

### Changed
- A muted microphone closes the capture device; voice cannot unmute it.
- While sound is muted, replies are captioned even with captions off.

## [0.2.29] - 2026-12-04
### Added
- The mouse wheel changes music volume while a track is playing.

## [0.2.28] - 2026-12-04
### Added
- Always-on-top pin in the icon bar, remembered between runs.

## [0.2.27] - 2026-12-04
### Added
- Camera privacy toggle (`C` and the icon bar); while off the webcam is never opened.

## [0.2.26] - 2026-12-04
### Changed
- An animated top icon bar replaces the right-click menu.

### Removed
- Menu entries for stop speaking, always on top, debug, help, shuffle, repeat one, lyrics generation and backup
  (keys and commands still cover most of them).

### Added
- Sound mute in the icon bar and on `M` (microphone mute moved to `Shift+M`); double-click toggles fullscreen.
- The icon bar uses inverted theme colours.

## [0.2.25] - 2026-12-04
### Changed
- The colour theme follows the time of day by default; a fixed theme can be chosen in Settings.

### Removed
- Theme voice and text commands.

## [0.2.24] - 2026-12-04
### Changed
- The mic line and version label hide whenever nothing is being said or typed, not only during music.

## [0.2.23] - 2026-12-04
### Fixed
- `---` separators in `memory/about.md` split entries; the same entry is not given twice in a row.

## [0.2.22] - 2026-12-04
### Added
- "Who are you?" is answered from `memory/about.md`.

## [0.2.21] - 2026-12-04
### Added
- `H` help overlay listing shortcuts and commands from the same registry the app uses.
- "Show/hide help" and "show/hide debug" by voice or text.

## [0.2.20] - 2026-12-04
### Fixed
- The listening cue plays only when speech capture ends, never at its start.

## [0.2.19] - 2026-12-04
### Fixed
- What you said always shows before its reply, for at least 1.3 seconds.

## [0.2.18] - 2026-12-04
### Added
- Voice and text commands for audio cues, track control, music volume, tasks, notes, backup, dim and mute.
- Audio cue volume slider and commands; heard text in the caption line; gentle reactions to non-speech sounds.

### Fixed
- Audio cues play on the selected output device and are louder.

## [0.2.17] - 2026-12-04
### Added
- "Turn on/off captions" and "Show/hide captions" by voice or text.

## [0.2.16] - 2026-12-04
### Changed
- Distinct warm listening cues: rising (250 ms) at the start, falling (500 ms) when capture closes.

## [0.2.15] - 2026-12-04
### Added
- Arrow keys seek (Left/Right, 5 s) and set the music volume (Up/Down, 5%) while music plays.
- Timed lyrics from `.lrc` files; missing ones are generated in the background with Whisper.

### Fixed
- Plain "what tasks do I have" requests always use the task tool.

## [0.2.14] - 2026-12-04
### Added
- Colour themes (terracotta, night, focus, calm), from Settings or by voice.
- Ambient idle state with gentle dimming and slower breathing; optional occasional quotes.
- Quiet timer, quick notes and reminders, shuffle and repeat one, optional soft audio cues.
- Memory backup to `memory/snapshots/`.

### Fixed
- Asking for the time gives only the time; asking for the date or day gives only the date.

## [0.2.13] - 2026-12-04
### Changed
- In fullscreen the pointer now hides only after 2.5 s without mouse use and returns on movement, typing,
  menus, other windows or leaving fullscreen.

## [0.2.12] - 2026-12-04
### Changed
- The mouse pointer is hidden over the window in fullscreen; it shows while the right-click menu is open.

## [0.2.11] - 2026-12-04
### Changed
- While music plays undisturbed, the mic line and version label fade out; they return as soon as you speak or
  type, or the assistant speaks.

## [0.2.10] - 2026-12-04
### Fixed
- Audit of v0.2.7: thread safety of audio buffers and device ids, no database access on audio threads, database
  errors surfaced, server shutdown and startup, device and timestamp error recovery, restricted handle inheritance,
  paths resolved from the executable, memory writes blocked after attached images, camera and temporary-file
  cleanup, whole-word tool phrases, UTF-8 and SQL LIKE edge cases, DPI and fullscreen handling, settings saving.
- `init_os1e.ps1` no longer overwrites existing files.

### Changed
- Debug overlay covers the whole window: recent activity on top, telemetry below.
- No personal email or location in the shipped defaults.

### Added
- `clean_build_archive.bat`: clean build, tests and an uncompressed portable `.7z` with empty memory.
- `LICENSE` (no license chosen yet) and `THIRD_PARTY_NOTICES.md`.

## [0.2.9] - 2026-12-04
### Added
- The main visualizer follows `music/` while it plays and nobody is talking or typing, then returns to the
  assistant's voice. Typing also ducks the music. Debug shows the visualizer source.

## [0.2.7] - 2026-12-04
### Added
- `look_camera` and `look_screen` tools: one image, described by VisionPsy2, deleted; the description is kept.
- Test Camera button in Settings.
- Echo cancellation (SpeexDSP) with a loopback reference, controlled by the Settings toggle.
- Camera, AEC and vision source in the debug view. Audio streams reopen after sleep and device changes.
- `README.md` with `-f` startup instructions.
- Captions (`T`, `Ctrl+T` while typing, menu, Settings); paced by reading time when the volume is 0%.

### Changed
- Input level meter shows the level after gain and echo cancellation.

### Fixed
- Plain "what do you see", "what is on my screen" and "read me a quote" requests now require the tool call.

### Verified
- Automated tests: echo cancellation on a synthetic echo (24 dB), camera and screen capture, silent captions,
  vision tools with a stand-in image, music ducking, tools and conversation.
- Not yet tried by the user: real camera descriptions, echo cancellation over speakers, sleep and wake.

## [0.2.6] - 2026-12-04
### Added
- Tool calling between Qwen3 and `src/tools.cpp`: date and time, Open-Meteo forecast, web search
  (titles, links, snippets), facts, tasks (add, update, list), quotes.
- Quote library `memory/quotes.md` (user-editable, not tracked) with `get_quote` and `add_quote`.
- Tool calls recorded in `tool_logs` and shown in the debug view.
- Weather falls back from Open-Meteo to wttr.in; the provider is logged. `check_online` tool.
- `-f` / `--fullscreen` starts in fullscreen without a flash.
- Music from `music/` (ignored by git) with the `music_control` tool; ducks to 15% in ~180 ms while the user or
  assistant talks and returns in ~700 ms. Loud music raises the speech detection threshold.

### Changed
- Weather is never stored as a fact; summaries keep topics and preferences.
- Memory-writing tools are blocked in a turn after a web search.

### Verified
- Automated tool, music and conversation tests with the real models; live Open-Meteo and web search.
- `-f` startup shows only the fullscreen size; `F` returns to the window.
- Not yet tried by the user: spoken tool requests and ducking with a real microphone and speakers.

## [0.2.5] - 2026-12-04
### Added
- Qwen3-4B on a hidden CUDA `llama-server` bound to 127.0.0.1; replies stream to Kokoro sentence by sentence.
- Persona prompt with plain spoken English; replies are stripped of Markdown and emoji.
- Memory: recent turns, per-session recap, automatic facts, FTS5 search, open tasks in the prompt.
- Voice commands "forget what I just said" and "forget everything about <topic>"; both ask "are you sure"
  and delete only on an explicit yes within 30 s. Delete selected in Memory Explorer also confirms.
- Test Voice button moved beside the voice list.
- Quiet start; the first reply asks the user's name if unknown. Optional greeting (`audio.greet_on_startup`, off).
- Without a microphone (or input "None"), a text pill replaces the mic waveform; voice returns on hot-plug.
- `I` (or the right-click menu) opens the same input pill with a mic present, muting the mic until closed.
- Image attach (`+`, Ctrl+V, drag and drop), described on demand by VisionPsy2.
- Retention setting and pruning, delete-older-than in Memory Explorer, wipe with WAL checkpoint and VACUUM.
- Exit and Windows shutdown write the recap within 4 s; unfinished recaps are redone at next start.
- Author (`app.author`) shown in Settings; `auto_commit.ps1` versions the changelog and rebuilds.
- `tests/brain_smoke.cpp`.

### Verified
- Confirmed by the user: spoken Q&A with follow-up, name recall across restart, forget confirmation,
  `I` input toggle and image recognition.
- Automated, with synthesized speech: question to reply, follow-up, restart recall, forget, pruning,
  barge-in abort and shutdown timing.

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
- [2026-12-04 05:39] v0.2.5 (Added) feat: Qwen3 conversation with multi-tier memory, text and image input
- [2026-12-04 05:56] v0.2.6 (Added) feat: Qwen3 tools, quote library, music with ducking, -f fullscreen
- [2026-12-04 06:13] v0.2.7 (Added) feat: camera and screen vision, echo cancellation, captions, sleep recovery
- [2026-12-04 06:18] v0.2.8 (Changed) fix: caption text uses the visualizer colour
- [2026-12-04 06:24] v0.2.9 (Added) feat: visualizer follows music, switches to the assistant on input
- [2026-12-04 06:43] v0.2.10 (Fixed) fix: v0.2.7 audit findings, full-window debug overlay, portable archive script
- [2026-12-04 06:58] v0.2.11 (Changed) feat: hide mic line and version label during undisturbed music
- [2026-12-04 07:03] v0.2.12 (Changed) feat: hide the mouse pointer in fullscreen
- [2026-12-04 07:06] v0.2.13 (Changed) feat: fullscreen pointer hides only when the mouse is idle
- [2026-12-04 07:18] v0.2.14 (Added) feat: themes, ambient idle, quiet timer, notes, music toggles, cues, backup, time/date only
- [2026-12-04 07:37] v0.2.15 (Added) feat: arrow-key seek and volume, local lrc lyrics with Whisper
- [2026-12-04 07:41] v0.2.16 (Changed) feat: distinct warm start and end listening cues
- [2026-12-04 07:47] v0.2.17 (Added) feat: voice and text command to toggle captions
- [2026-12-04 07:54] v0.2.18 (Added) feat: natural commands, heard captions, non-speech reactions, routed audio cues with volume
- [2026-12-04 07:58] v0.2.19 (Fixed) fix: caption order between user input and reply
- [2026-12-04 08:02] v0.2.20 (Fixed) fix: listening cue plays only when capture ends
- [2026-12-04 08:14] v0.2.21 (Added) feat: H help overlay from a shared command registry, with voice toggles for help and debug
- [2026-12-04 08:19] v0.2.22 (Added) feat: answer who-are-you from memory/about.md
- [2026-12-04 08:23] v0.2.23 (Fixed) fix: split about.md entries correctly and never repeat the last one
- [2026-12-04 08:36] v0.2.24 (Changed) feat: hide mic line and version label while the mic is idle
- [2026-12-04 08:43] v0.2.25 (Changed) feat: automatic time-of-day colour theme; remove theme voice commands
- [2026-12-04 08:57] v0.2.26 (Changed) feat: animated icon bar with inverted colours, sound mute on M, double-click fullscreen
- [2026-12-04 09:01] v0.2.27 (Added) feat: camera privacy toggle on C and in the icon bar
- [2026-12-04 09:05] v0.2.28 (Added) feat: always-on-top pin in the icon bar
- [2026-12-04 09:08] v0.2.29 (Added) feat: mouse wheel changes music volume while playing
- [2026-12-04 09:16] v0.2.30 (Added) feat: camera, microphone and sound privacy voice commands
- [2026-12-04 09:24] v0.2.31 (Changed) Fix Memory type filter crash, session cleanup/timestamps, and Shift+M repeat toggle
- [2026-12-04 09:25] v0.2.32 (Changed) Fix Memory type filter crash, session cleanup/timestamps, and Shift+M repeat toggle
- [2026-12-04 09:41] v0.2.33 (Changed) Fix empty lookup promises and incomplete web_search tool-call loop
- [2026-12-04 09:59] v0.2.34 (Fixed) fix: forget data loss, server handle race and leak, tool ids, search parsing and LIKE escaping
- [2026-12-04 11:41] v0.2.35 (Fixed) fix: confirm started music instead of claiming it could not play
- [2026-12-04 11:56] v0.2.36 (Added) feat: silent random startup wave morphs; hide mic line until first activity
- [2026-12-04 12:20] v0.2.37 (Changed) feat: full-text memory search with substring fallback
- [2026-12-04 12:32] v0.2.38 (Added) feat: in-memory debug log view in Memory Explorer
- [2026-12-04 12:37] v0.2.39 (Fixed) fix: carry out memory snapshot requests in natural phrasing
- [2026-12-04 12:46] v0.2.40 (Changed) feat: text-area selection and copy in Memory Explorer
- [2026-12-04 12:57] v0.2.41 (Changed) Guaranteed priority user interruption for voice barge-in and instant typing preemption
- [2026-12-04 13:14] v0.2.42 (Fixed) fix: audit findings in stream abort, threading, bounds and cleanup
- [2026-12-04 14:06] v0.2.43 (Added) feat: Wikipedia fallback when web search is refused or fails
- [2026-12-04 14:19] v0.2.44 (Fixed) fix: vision repetition loop, think-tag leak and spoken I see answers
- [2026-12-04 14:35] v0.2.45 (Changed) feat: bounded lookahead sentence synthesis in SpeechEngine
- [2026-12-04 14:44] v0.2.46 (Fixed) fix: cache camera presence, log unreadable search pages, report database setup errors
- [2026-12-04 15:22] v0.2.47 (Changed) feat: persistent event-driven speech output stream
- [2026-12-04 15:26] v0.2.48 (Changed) docs: mark Wikipedia fallback done in TODO
- [2026-12-04 15:33] v0.2.49 (Added) feat: native zip memory snapshots with safe restore
- [2026-12-04 15:38] v0.2.50 (Changed) perf: reuse tensors and Direct2D resources, log latency timings
- [2026-12-04 15:45] v0.2.51 (Added) feat: memory categories, lifecycle states and fact history
- [2026-12-04 15:54] v0.2.52 (Added) feat: optional restrained expressive speech
- [2026-12-04 16:00] v0.2.53 (Added) feat: tool time limits, cancellation and progress status
- [2026-12-04 19:43] v0.2.54 (Changed) Force get_current_datetime tool on time and date questions to prevent hallucinated times
- [2026-12-04 19:51] v0.2.55 (Changed) feat: terracotta only, dim after 90 s at night
- [2026-12-04 20:10] v0.2.56 (Changed) feat: longer pause and joining of continued speech
- [2026-12-04 20:25] v0.2.57 (Changed) feat: hide mic line during speech, cue after replies
- [2026-12-04 21:18] v0.2.58 (Fixed) fix: never speak echoed tool blocks or bare tool names
- [2026-12-04 22:14] v0.2.59 (Changed) Fix TTS output device switching in SpeechEngine::Play
- [2026-12-04 22:43] v0.2.60 (Added) feat: persistent time, date and weather on screen (show/hide commands, Screen settings tab); reopen the output device when it changes during playback
- [2026-12-04 22:47] v0.2.61 (Changed) ui: move Memory settings from Advanced to the top of the Memory tab
- [2026-12-04 22:52] v0.2.62 (Changed) ui: move captions and idle quotes to the Screen tab; no quotes at night
- [2026-12-04 22:54] v0.2.63 (Changed) ui: rename the Captions (T) switch to Captions
- [2026-12-04 22:56] v0.2.64 (Changed) ui: move Appearance & ambience from Advanced to the Screen tab
- [2026-12-04 22:59] v0.2.65 (Added) ui: show CPU type and RAM use under Advanced > Hardware
- [2026-12-04 23:10] v0.2.66 (Added) ui: live camera preview; CPU frequency and load under Advanced > Hardware; fix stray NUL in the CPU line
- [2026-12-04 23:26] v0.2.67 (Fixed) fix: Appearance card on the Screen tab holds its last hint
- [2026-12-04 23:34] v0.2.68 (Changed) ui: on-screen clock 20 percent smaller
- [2026-12-04 23:35] v0.2.69 (Changed) ui: smaller on-screen date and weather; time and date a little lower
- [2026-12-04 23:36] v0.2.70 (Changed) ui: on-screen time and date lower
- [2026-12-04 23:48] v0.2.71 (Added) feat: 3-second top-right camera preview before look_camera, cancellable
- [2026-12-04 23:53] v0.2.72 (Changed) docs: bring the changelog up to date; log only the first line of commit messages
- [2026-12-05 00:01] v0.2.73 (Added) ui: RAM and VRAM in use on the Models tab
- [2026-12-05 00:05] v0.2.74 (Changed) ui: compact local model list on the Models tab
- [2026-12-05 00:56] v0.2.75 (Added) feat: --debug-log writes a full diagnostic trace to .cache/debug_log.txt
- [2026-12-05 01:14] v0.2.76 (Added) feat: Settings switch to disable voice barge-in
- [2026-12-05 01:28] v0.2.77 (Fixed) fix: strict half duplex with a post-TTS cooldown when voice barge-in is off
- [2026-12-05 01:51] v0.2.78 (Changed) feat: short-segment filter and echo canceller diagnostics
- [2026-12-05 02:16] v0.2.79 (Fixed) fix: bugs from project review (sessions after delete, mic ring buffer, tool timeout, camera, server cleanup, subtitles)
- [2026-12-05 02:28] v0.2.80 (Fixed) fix: second review round (undecodable track loop, broken LLM stream, lost microphone, text pill, UTF-8, settings fields)
- [2026-12-05 02:42] v0.2.81 (Changed) perf: calm frame rate when idle, weather location read once a second
- [2026-12-05 03:04] v0.2.82 (Changed) perf: improve AEC with event-driven loopback, high-pass filter, drift nudge, and ERLE diagnostics
- [2026-12-05 03:10] v0.2.83 (Changed) feat: replace SpeexDSP with WebRTC AEC3 (M124)
- [2026-12-05 03:20] v0.2.84 (Changed) chore: stop tracking manual.* and ignore them
- [2026-12-05 03:28] v0.2.85 (Changed) perf: switch Whisper to small.en-q5_1 and add automatic VRAM profiles for LLM and Vision
- [2026-12-05 03:31] v0.2.86 (Changed) fix: apply 12288 context size on high-VRAM GPUs when llm.context_size is at schema default 8192
- [2026-12-05 03:47] v0.2.87 (Fixed) fix: settings and main window bugs, vision models downloaded without a camera
- [2026-12-05 03:53] v0.2.88 (Fixed) fix: name question, unanswered turns, tool-call tags and indexes in the reply loop
- [2026-12-05 03:53] v0.2.89 (Changed) perf: reuse Listener's whisper-server in Lyrics instead of spawning a second instance
- [2026-12-05 03:58] v0.2.90 (Fixed) fix: weather location with country, search result parsing, Wikipedia text, place name
- [2026-12-05 04:04] v0.2.91 (Changed) fix+perf: shared whisper concurrency, DB settings cache & indexes, event-driven WASAPI capture, SpeechEngine render loop, WinHTTP keep-alive
- [2026-12-05 04:42] v0.2.92 (Changed) feat: captions-only replies without an output device, drop dead settings, update third-party notices
- [2026-12-05 09:56] v0.2.93 (Fixed) fix: settings cache retry, no second Whisper for lyrics, output device watched off the UI thread, no STT temperature retries
- [2026-12-05 11:40] v0.2.94 (Changed) ui: microphone line 40 percent shorter
- [2026-12-05 11:45] v0.2.95 (Changed) ui: microphone line another 40 percent shorter
- [2026-12-05 17:43] v0.2.96 (Fixed) fix: slower replies on older hardware (LLM, Whisper and vision flags, own lyrics Whisper, 150 ms cooldown)
- [2026-12-05 18:12] v0.2.97 (Changed) chore: version rolls over to the next minor after .99
- [2026-12-05 18:13] v0.2.98 (Changed) perf: 600 ms end-of-speech pause
- [2026-12-05 18:14] v0.2.99 (Changed) perf: Whisper base.en below 10 GB VRAM
- [2026-12-05 18:15] v0.3.0 (Changed) perf: 8-turn history
- [2026-12-05 18:16] v0.3.1 (Changed) perf: keep the LLM prompt cache valid across turns
- [2026-12-05 18:17] v0.3.2 (Changed) perf: start speaking at the first comma
- [2026-12-05 18:18] v0.3.3 (Changed) perf: keep the vision server loaded briefly when VRAM allows
- [2026-12-05 18:19] v0.3.4 (Changed) ui: smaller Settings window
- [2026-12-05 18:19] v0.3.5 (Changed) feat: About page in Settings
- [2026-12-05 18:20] v0.3.6 (Changed) ui: Settings tabs renamed to Audio and Vision
- [2026-12-05 18:21] v0.3.7 (Changed) feat: changelog on the About page
- [2026-12-05 18:30] v0.3.8 (Changed) ui: compact Settings side tabs
- [2026-12-05 18:31] v0.3.9 (Changed) fix: About page changelog works without CHANGELOG.md and shows the date
- [2026-12-05 18:32] v0.3.10 (Changed) fix: VRAM bar shows memory used by all processes
- [2026-12-05 18:34] v0.3.11 (Changed) fix: include pdhmsg.h for the VRAM reading
- [2026-12-05 18:38] v0.3.12 (Changed) fix: back to Whisper small.en for speech recognition
- [2026-12-05 18:42] v0.3.13 (Changed) build: compile in parallel with /MP
- [2026-12-05 18:43] v0.3.14 (Changed) fix: run tool calls written as text, direct play and next commands
- [2026-12-05 18:44] v0.3.15 (Changed) ui: larger text in the Settings side panel
- [2026-12-05 18:45] v0.3.16 (Changed) ui: Settings side panel text larger still
- [2026-12-05 18:48] v0.3.17 (Changed) ui: larger text on the Settings pages
- [2026-12-05 18:58] v0.3.18 (Changed) docs: README music commands and dimming setting
- [2026-12-05 19:02] v0.3.19 (Changed) feat: separate assistant and music volume, no minimise button in Settings
- [2026-12-05 19:02] v0.3.20 (Changed) fix: the rest of the music folder follows a requested track
- [2026-12-05 19:02] v0.3.21 (Changed) fix: no low-VRAM warning on 8 GB cards
- [2026-12-05 19:06] v0.3.22 (Changed) perf: load the voice model at startup
- [2026-12-05 19:06] v0.3.23 (Changed) fix: AEC underrun counter ignores silence
- [2026-12-05 19:16] v0.3.24 (Changed) feat: independent captions and lyrics switches
- [2026-12-05 19:20] v0.3.25 (Changed) ui: label the lyrics switch Show lyrics
- [2026-12-05 19:26] v0.3.26 (Changed) ui: confirm captions and microphone toggles on screen
- [2026-12-05 19:29] v0.3.27 (Changed) feat: About page shows recent changes of several versions
- [2026-12-05 19:33] v0.3.28 (Changed) feat: remember shuffle and repeat
- [2026-12-05 19:41] v0.3.29 (Changed) fix: repeat and shuffle cover the whole music folder
- [2026-12-05 21:12] v0.3.30 (Changed) feat: Whisper large-v3-turbo, downloaded automatically
- [2026-12-05 21:15] v0.3.31 (Changed) feat: optional wake word Hey <assistant name>
- [2026-12-05 21:18] v0.3.32 (Changed) feat: top wave follows the beat, bass and voice of the music
- [2026-12-05 21:30] v0.3.33 (Changed) fix: more lyrics and captions wordings; halfway ducking without the wake word
- [2026-12-05 21:41] v0.3.34 (Changed) feat: island play/pause, captions and lyrics cycle, cursor icon
- [2026-12-05 21:45] v0.3.35 (Changed) fix: stray bracket in lyrics, more forgiving wake word
- [2026-12-05 21:54] v0.3.36 (Changed) feat: island icon cycles repeat and shuffle
- [2026-12-05 22:04] v0.3.37 (Changed) ui: camera icon next to the speaker in the island
- [2026-12-05 22:07] v0.3.38 (Changed) fix: weather questions always call the weather tool
- [2026-12-05 22:27] v0.3.39 (Changed) fix: wake word tones at the start and end of listening, no double tone
- [2026-12-05 22:47] v0.3.40 (Changed) fix: local arithmetic, ignore hesitations, more lookup promises, tomorrow in weather
- [2026-12-05 23:16] v0.3.41 (Changed) fix: sums versus dates, model download checks, stricter wake word and triggers
- [2026-12-06 01:48] v0.3.42 (Changed) fix: unshuffled track name, beat reset, server port check, PDH status, changelog reload
- [2026-12-07 23:58] v0.3.43 (Changed) docs: add screenshot and project description to README
- [2026-12-08 00:05] v0.3.44 (Changed) docs: voice commands table in README
- [2026-12-08 00:06] v0.3.45 (Changed) docs: replace README command prose with table and behaviour notes
- [2026-12-08 00:09] v0.3.46 (Changed) docs: add manual screenshots to README
- [2026-12-08 00:14] v0.3.47 (Changed) chore: license under MIT
- [2026-12-08 00:24] v0.3.48 (Changed) docs: refresh manual screenshots for 0.3.47
- [2026-12-08 00:30] v0.3.49 (Changed) docs: remove memory screenshot from README
