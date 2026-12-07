# OS1E

![OS1E window](docs/screenshot.png)

OS1E is a native Windows 11 voice assistant written in C++ (Win32, Direct2D, DWM). It runs entirely on your PC: Silero VAD, CUDA Whisper for speech recognition, a local Qwen3 GGUF model for replies, and Kokoro TTS for speech. Optional camera vision and built-in tools (weather, web search, memory and tasks) work offline-first. Requires an NVIDIA GPU with 8 GB VRAM or more.

Local English voice assistant for Windows 11 (NVIDIA GPU with 8 GB VRAM or more).

## Screenshots

![Manual figure 1](docs/manual/manual-01.png)

![Manual figure 2](docs/manual/manual-02.png)

![Manual figure 3](docs/manual/manual-03.png)

![Manual figure 4](docs/manual/manual-04.png)

![Manual figure 5](docs/manual/manual-05.png)

![Manual figure 6](docs/manual/manual-06.png)

![Manual figure 7](docs/manual/manual-07.png)

![Manual figure 8](docs/manual/manual-08.png)

![Manual figure 9](docs/manual/manual-09.png)

## Run

    scripts\download_models.ps1    (once)
    run.bat                        (builds on first use, then starts)
    run.bat --debug-log                    (full trace in .cache\debug_log.txt, overwritten each start;
                                            it contains what you say and what OS1E answers)
    run.bat -f                     (start directly in fullscreen, idle pointer hides; also --fullscreen)

## Voice commands

Say them on their own, or type them. Press `H` (Ctrl+H while typing) for the full list, generated from `src/commands.h`.

| Area | Say | Does |
|---|---|---|
| Notes and tasks | "Note: ..." | Saves a note |
| | "Remind me to ..." | Stores a task (no alarm is raised) |
| | "What are my tasks" / "Done with <task>" | Lists or closes tasks |
| | "Read my last note" | Reads the last note aloud |
| Memory | "Back up memory" | Saves database and quotes to `memory/snapshots/` (restore in Settings > Memory) |
| Music | "Play music" / "What's playing" | Plays the music folder / names the track |
| | "Next", "Previous track", "Restart song" | Track control |
| | "Shuffle on\|off", "Repeat on\|off" | Shuffle or repeat the whole folder |
| | "Louder", "Softer", "Music volume 40%" | Music volume |
| Captions and lyrics | "Show captions" / "Hide captions" (or `T`) | Shows or hides captions |
| | "Show lyrics" / "Hide lyrics" (or `L`) | Shows or hides timed lyrics |
| Screen and mic | "Dim screen" / "Go dark" | Dims the screen |
| | "Mute sound" / "Unmute sound" | Mutes OS1E's output (not Windows volume) |
| | "Mute mic" | Mutes the mic (unmute by hand) |
| | "Turn off camera" / "Turn on camera" | Camera on or off |
| Cues | "Turn on\|off audio cues" | Cue sounds on or off |
| | "Louder cues" / "Softer cues" / "Cue volume 60%" | Cue volume |
| Timing | "Quiet for 20 minutes" | Stays quiet for the given time |
| Other | "Who are you?" | Answered from `memory/about.md` |

Wake word (Settings > Audio, off by default): say "Hey <name>", e.g. "Hey Sky, next".

### Behaviour notes

- "Back up memory" saves the database and quotes as a `.zip` in `memory/snapshots/`. Restoring one keeps the present memory first. Forgetting something does not remove it from older snapshots.
- After a reply you can go on for 8 seconds without the wake word, except while music plays.
- The screen is terracotta. From 20:00 to 05:59 it dims after 90 seconds without activity (Settings > Screen).
- "Who are you?" is answered from `memory/about.md`: plain sentences, with alternatives separated by a `---` line; one is picked each time.
- Commands must be said on their own. With captions on, what you said shows briefly before the reply.
- A cough or sneeze may get "You okay?" or "Bless you." (at most every 12 minutes). Laughter ripples the wave; a sigh slows it.
- Idle dimming, idle quotes (off by default) and audio cues (off by default) are set in Settings; cues play on the speaker chosen there.
- While music plays and you are not typing, Left/Right seek 5 seconds and Up/Down change the music volume.
- Timed lyrics come from `<track>.lrc` next to the audio file and show when lyrics are on. Missing files are generated with Whisper while nobody is talking (`lyrics.generate = 0` turns this off). Work goes to `.lrc.tmp` and is renamed when complete; an interrupted track starts over. Existing non-empty `.lrc` files are never replaced. The model is English only and singing is hard for it, so expect mistakes; a track with almost no words gets an "instrumental" marker. Delete the `.lrc` to generate it again.

    clean_build_archive.bat        (clean build, tests, portable .7z in this folder; needs 7z on PATH)

## Start in fullscreen with Windows

1. Press Win+R, type `shell:startup`, press Enter.
2. Create a shortcut there with the target `C:\path\to\OS1E\bin\os1e.exe -f`.

Models, memory and music are found from the location of `os1e.exe`, so **Start in** does not matter.

## Keys

| Key | Action |
|---|---|
| F | Fullscreen on/off |
| D | Debug overlay |
| I | Keyboard and image input |
| T | Captions: replies as text, one sentence at a time |
| L | Song lyrics on/off |
| Esc / Space | Stop speech |

While typing, use Ctrl+F, Ctrl+D and Ctrl+T. With output volume at 0%, captions advance by reading time. Right-click opens the icon bar (see below).

## Camera and screen

"What do you see?" shows a live preview in the top-right corner with a 3-second countdown, takes one camera frame
and releases the camera at once. Any key, speaking, typing or minimising the window cancels it. "What's on my screen?"
captures the primary display. Both images are described locally and then deleted; only the text
description is kept in memory. Turn this off with **Enable vision** in Settings.

## Personal data (never committed)

`memory/assistant.db`, `memory/quotes.md`, `music/`, `.cache/`

## Startup

OS1E starts silently with one of three wave animations. The mic line and version label appear once
you first speak or interact.

## Icon bar

Right-click, or move the pointer to the top edge, for the icon bar: microphone, typing, captions,
sound, camera, always on top, fullscreen, Memory Explorer, Settings and exit. `Esc` or a click elsewhere closes it.

`M` mutes OS1E sound and `Shift+M` the microphone. Double-click the window to toggle fullscreen.
`C` (or the camera icon) switches the camera off; the choice is remembered and screen description still works.
While music is playing, the mouse wheel changes its volume.
A muted microphone is closed, not just ignored. While sound is muted, replies appear as captions.

## Debug log

Settings > Memory, filter **Debug log**: events of this run, kept in memory only. In any Memory view,
drag to select text across lines (Shift+click extends, double-click picks a word, Ctrl+A all) and copy
with Ctrl+C. "Forget" and "Clear all" empty it too.
