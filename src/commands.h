#pragma once

// The one registry of keyboard shortcuts and voice/text commands. The parser (ambient.h), the
// key handling (main.cpp) and the H overlay all read it, so help cannot drift from behaviour.

#include <algorithm>
#include <string>
#include <vector>

namespace os1e {

struct Command {
    enum Kind { None, Note, Reminder, Quiet, Music, Clock, Captions, Cues, Volume, Tasks, Done, LastNote,
                Backup, Dim, Mute, CueVolume, Overlay, About, Camera, Mic, Screen, Lyrics, KindCount };
    Kind kind = None;
    // note or reminder text, music action, time | date | both, on | off (captions, cues, mute),
    // volume up | down | percent, time_on | weather_off and the like (screen), task text, or help_on | help_off | debug_on | debug_off
    std::string text;
    int minutes = 0; // quiet
};

// ---- keyboard

enum class Action { None, Help, Debug, Captions, Fullscreen, TextInput, SoundMute, Camera, MuteMic, Stop, Paste,
                    SeekBack, SeekForward, VolumeUp, VolumeDown, Lyrics, Count };

struct Shortcut {
    Action action;
    int key, other; // virtual-key codes; 0 = none (TextInput arrives as a typed character)
    const char* label;
    const char* what;
};

inline const std::vector<Shortcut>& Shortcuts() {
    static const std::vector<Shortcut> all = {
        { Action::Help, 'H', 0, "H", "this help (Esc closes)" },
        { Action::Debug, 'D', 0, "D", "debug information" },
        { Action::Captions, 'T', 0, "T", "captions" },
        { Action::Lyrics, 'L', 0, "L", "song lyrics" },
        { Action::Fullscreen, 'F', 0, "F", "fullscreen" },
        { Action::TextInput, 0, 0, "I", "type or attach an image (then Ctrl+H, D, T, F)" },
        { Action::Paste, 'V', 0, "Ctrl+V", "paste text or image while typing" },
        { Action::SoundMute, 'M', 0, "M", "mute OS1E sound (Ctrl+M while typing)" },
        { Action::Camera, 'C', 0, "C", "camera off or on" },
        { Action::MuteMic, 0, 0, "Shift+M", "mute the microphone" },
        { Action::Fullscreen, 0, 0, "Double-click", "fullscreen" },
        { Action::VolumeUp, 0, 0, "Mouse wheel", "music volume while playing" },
        { Action::Stop, 0x1B, 0x20, "Esc / Space", "stop speaking" },
        { Action::SeekBack, 0x25, 0, "Left", "music back 5 s" },
        { Action::SeekForward, 0x27, 0, "Right", "music forward 5 s" },
        { Action::VolumeUp, 0x26, 0, "Up", "music louder" },
        { Action::VolumeDown, 0x28, 0, "Down", "music softer" },
    };
    return all;
}

inline Action KeyAction(int key) {
    for (const Shortcut& s : Shortcuts()) {
        if (key && (s.key == key || s.other == key)) return s.action;
    }
    return Action::None;
}

// ---- voice and typed commands

struct Phrase {
    const char* category;
    Command::Kind kind; // None: handled by the language model, listed for help only
    const char* text;   // what the command carries; empty when it comes from the words
    // '|' separated. "…" stands for free text, "#" for a number.
    const char* forms;
    int shown; // how many forms the help lists
    const char* what;
};

inline const std::vector<Phrase>& Phrases() {
    using C = Command;
    static const std::vector<Phrase> all = {
        { "Captions & Cues", C::Captions, "on", "show captions|turn on captions|turn on the captions|turn captions on|show the captions|enable captions|captions on", 1, "captions" },
        { "Captions & Cues", C::Captions, "off", "hide captions|turn off captions|turn off the captions|turn captions off|hide the captions|disable captions|captions off", 1, "captions" },
        { "Captions & Cues", C::Lyrics, "on", "show lyrics|show the lyrics|turn on lyrics|turn lyrics on|lyrics on", 1, "song lyrics" },
        { "Captions & Cues", C::Lyrics, "off", "hide lyrics|hide the lyrics|turn off lyrics|turn lyrics off|lyrics off", 1, "song lyrics" },
        { "Captions & Cues", C::Cues, "on", "turn on audio cues|turn audio cues on", 1, "audio cues" },
        { "Captions & Cues", C::Cues, "off", "turn off audio cues|turn audio cues off", 1, "audio cues" },
        { "Captions & Cues", C::CueVolume, "up", "louder cues", 1, "cue volume" },
        { "Captions & Cues", C::CueVolume, "down", "softer cues", 1, "cue volume" },
        { "Captions & Cues", C::CueVolume, "", "cue volume #%|set cue volume to #", 1, "cue volume" },

        { "Music", C::Music, "play", "play music|play some music|play the music", 1, "playback" },
        { "Music", C::None, "", "pause|resume|stop the music", 3, "playback" },
        { "Music", C::Music, "status", "what's playing|what is playing|what song is this", 1, "current track" },
        { "Music", C::Music, "next", "next track|next song|skip|next|next one|play next|play the next song|play the next one|another song|play another song", 3, "change track" },
        { "Music", C::Music, "previous", "previous track|previous song", 1, "change track" },
        { "Music", C::Music, "restart", "restart song|restart the song", 1, "change track" },
        { "Music", C::Volume, "up", "louder", 1, "music volume" },
        { "Music", C::Volume, "down", "softer", 1, "music volume" },
        { "Music", C::Volume, "", "music volume #%|set music volume to #", 1, "music volume" },
        { "Music", C::Music, "shuffle_on", "shuffle on|on shuffle", 1, "shuffle" },
        { "Music", C::Music, "shuffle_off", "shuffle off|off shuffle", 1, "shuffle" },
        { "Music", C::Music, "repeat_on", "repeat on|repeat one|repeat one on|on repeat one", 2, "repeat one track" },
        { "Music", C::Music, "repeat_off", "repeat off|repeat one off|off repeat one", 1, "repeat one track" },

        { "Tasks, Notes & Backup", C::Note, "", "note: …|note, …|note - …|take a note: …|take a note, …|take a note that …", 1, "save a note" },
        { "Tasks, Notes & Backup", C::Reminder, "", "remind me to …", 1, "save a reminder (no alarm)" },
        { "Tasks, Notes & Backup", C::Tasks, "", "what are my tasks|read my reminders|what tasks do i have|what are my reminders|read my tasks", 2, "list open tasks" },
        { "Tasks, Notes & Backup", C::Done, "", "done with …|complete …", 2, "finish a matching task" },
        { "Tasks, Notes & Backup", C::LastNote, "", "read my last note", 1, "latest note" },
        { "Tasks, Notes & Backup", C::Backup, "", "back up memory|backup memory|back up your memory|make a memory snapshot|create a memory backup|save memory snapshot|snapshot memory", 2, "snapshot to memory/snapshots" },
        { "Tasks, Notes & Backup", C::None, "", "forget that|forget everything about …", 2, "delete memories (asks first)" },

        { "Screen & Audio", C::Dim, "", "dim screen|go dark|dim the screen", 2, "dim until you return" },
        { "Screen & Audio", C::Quiet, "", "quiet for # minutes|be quiet for # minutes", 1, "no unprompted speech" },
        { "Screen & Audio", C::Mute, "on", "mute|mute sound|mute the sound|go silent", 2, "OS1E sound" },
        { "Screen & Audio", C::Mute, "off", "unmute|unmute sound|unmute the sound|turn on sound|turn sound on|turn the sound on", 2, "OS1E sound" },
        { "Screen & Audio", C::Camera, "off", "turn off camera|turn off the camera|turn camera off|turn the camera off|disable camera|disable the camera|camera off", 1, "camera" },
        { "Screen & Audio", C::Camera, "on", "turn on camera|turn on the camera|turn camera on|turn the camera on|enable camera|enable the camera|camera on", 1, "camera" },
        { "Screen & Audio", C::Mic, "off", "mute mic|mute the mic|mute microphone|mute the microphone|turn off mic|turn off the mic|turn off microphone|turn off the microphone|disable microphone", 1, "microphone (unmute by hand)" },
        { "Screen & Audio", C::Screen, "time_on", "show time|show the time", 1, "time on screen" },
        { "Screen & Audio", C::Screen, "time_off", "hide time|hide the time", 1, "time on screen" },
        { "Screen & Audio", C::Screen, "date_on", "show date|show the date", 1, "date on screen" },
        { "Screen & Audio", C::Screen, "date_off", "hide date|hide the date", 1, "date on screen" },
        { "Screen & Audio", C::Screen, "weather_on", "show weather|show the weather", 1, "weather on screen" },
        { "Screen & Audio", C::Screen, "weather_off", "hide weather|hide the weather", 1, "weather on screen" },
        // Recognised so the model cannot claim to have done it; only typed text can reach this.
        { "Screen & Audio", C::Mic, "on", "unmute mic|unmute the mic|unmute microphone|unmute the microphone|turn on mic|turn on the mic|turn on microphone|turn on the microphone|enable microphone", 0, "microphone (unmute by hand)" },

        { "Screen & Audio", C::Overlay, "help_on", "show help|help on|open help", 1, "help overlay" },
        { "Screen & Audio", C::Overlay, "help_off", "hide help|help off|close help", 1, "help overlay" },
        { "Screen & Audio", C::Overlay, "debug_on", "show debug|debug on|open debug", 1, "debug overlay" },
        { "Screen & Audio", C::Overlay, "debug_off", "hide debug|debug off|close debug", 1, "debug overlay" },

        { "Ask", C::About, "", "who are you|what are you|what is os1e|what's os1e|tell me about yourself|introduce yourself", 2, "about OS1E" },
        { "Ask", C::Clock, "time", "what time is it|what the time is|what the time|what time it is|the time", 1, "time only" },
        { "Ask", C::Clock, "date", "what's the date|what day is it|what the date|what todays date|what today's date|what date is it|what day of the week is it|what the day|what the date is|the date", 2, "date only" },
        { "Ask", C::Clock, "both", "what's the date and time|what the date and time|what the time and date|the date and time|what day and time is it", 1, "both" },
        { "Ask", C::None, "", "weather, web search, quotes, remember …", 1, "just ask" },
        { "Ask", C::None, "", "what do you see|what's on my screen", 2, "camera or screen" },
    };
    return all;
}

inline std::vector<std::string> Forms(const char* forms) {
    std::vector<std::string> out(1);
    for (const char* c = forms; *c; ++c) {
        if (*c == '|') out.emplace_back();
        else out.back() += *c;
    }
    return out;
}

// ---- the H overlay

struct HelpLine {
    bool heading = false;
    std::string keys, what;
};

// Neighbouring entries about the same thing share a line.
inline std::vector<HelpLine> HelpLines() {
    std::vector<HelpLine> lines{ { true, "Keyboard", "" } };
    for (const Shortcut& s : Shortcuts()) lines.push_back({ false, s.label, s.what });
    std::string category;
    for (const Phrase& p : Phrases()) {
        if (category != p.category) {
            category = p.category;
            lines.push_back({ true, category, "" });
        }
        const std::vector<std::string> forms = Forms(p.forms);
        if (p.shown == 0) continue;
        std::string said;
        for (int i = 0; i < p.shown && i < static_cast<int>(forms.size()); ++i) {
            said += (said.empty() ? "\"" : ", \"") + forms[i] + "\"";
        }
        if (!lines.back().heading && lines.back().what == p.what) lines.back().keys += ", " + said;
        else lines.push_back({ false, said, p.what });
    }
    return lines;
}

} // namespace os1e
