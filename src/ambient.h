#pragma once

// Colour palettes, plainly worded commands and audio cues. No state, so all of it is testable.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace os1e {

// Colours only (0xRRGGBB): background centre and edge, and the ink of waves, captions and text.
struct Palette {
    const char* id;
    const wchar_t* label;
    uint32_t center, edge, ink;
};

constexpr int kPaletteCount = 4;
inline const Palette* Palettes() {
    static const Palette all[kPaletteCount] = {
        { "default", L"Terracotta (default)", 0xC94E30, 0xA8391E, 0xF3DFD2 },
        { "night", L"Night / Late", 0x1B2238, 0x0D1120, 0xC3CDEB },
        { "focus", L"Focus", 0x1F3D38, 0x122522, 0xD3EADD },
        { "calm", L"Calm", 0x6B5A7E, 0x463A56, 0xEFE4F2 },
    };
    return all;
}
inline int PaletteIndex(const std::string& id) {
    for (int i = 0; i < kPaletteCount; ++i) {
        if (id == Palettes()[i].id) return i;
    }
    return 0;
}

struct Command {
    enum Kind { None, Note, Reminder, Quiet, Theme, Music, Clock, Captions, Cues, Volume, Tasks, Done, LastNote, Backup, Dim, Mute, CueVolume };
    Kind kind = None;
    std::string text; // note or reminder text, theme id, music action, time | date | both, on | off (captions, cues, mute), volume up | down | percent, or task text
    int minutes = 0;  // quiet
};

namespace command_detail {

inline bool Strip(std::string& s, const char* lead) {
    if (s.rfind(lead, 0) != 0) return false;
    s.erase(0, std::strlen(lead));
    return true;
}
inline std::string Trimmed(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
inline int Number(const std::string& s) {
    if (!s.empty() && s.size() < 5 && s.find_first_not_of("0123456789") == std::string::npos) return std::atoi(s.c_str());
    static const struct { const char* word; int value; } words[] = { { "a", 1 }, { "an", 1 }, { "one", 1 },
        { "two", 2 }, { "three", 3 }, { "four", 4 }, { "five", 5 }, { "ten", 10 }, { "fifteen", 15 },
        { "twenty", 20 }, { "thirty", 30 }, { "forty five", 45 }, { "sixty", 60 }, { "half an", -30 } };
    for (const auto& w : words) {
        if (s == w.word) return w.value;
    }
    return 0;
}

} // namespace command_detail

// Only whole requests count: "I could not sleep in night mode" stays ordinary conversation.
inline Command ParseCommand(const std::string& utterance) {
    using namespace command_detail;
    Command command;
    std::string original = Trimmed(utterance), s = original;
    for (char& c : s) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    auto skip = [&](const char* lead) {
        if (!Strip(s, lead)) return false;
        original.erase(0, std::strlen(lead));
        return true;
    };
    for (const char* lead : { "please ", "please, ", "can you ", "could you " }) skip(lead);

    // Capture keeps the user's own capitals and wording.
    for (const char* lead : { "note: ", "note, ", "note - ", "take a note: ", "take a note, ", "take a note that ",
                              "remind me to " }) {
        if (!skip(lead)) continue;
        command.text = Trimmed(original);
        while (!command.text.empty() && std::strchr(".!", command.text.back())) command.text.pop_back();
        if (!command.text.empty()) command.kind = std::strcmp(lead, "remind me to ") ? Command::Note : Command::Reminder;
        return command;
    }

    std::string plain;
    for (char c : s) {
        if (std::strchr(".!?,", c)) continue;
        plain += c == '-' ? ' ' : c;
    }
    s = Trimmed(plain);
    if (s.size() > 7 && s.compare(s.size() - 7, 7, " please") == 0) s.erase(s.size() - 7);

    // Whole phrases only.
    static const struct { const char* said; Command::Kind kind; const char* text; } fixed[] = {
        { "turn on audio cues", Command::Cues, "on" }, { "turn audio cues on", Command::Cues, "on" },
        { "turn off audio cues", Command::Cues, "off" }, { "turn audio cues off", Command::Cues, "off" },
        { "louder cues", Command::CueVolume, "up" }, { "softer cues", Command::CueVolume, "down" },
        { "what's playing", Command::Music, "status" }, { "what is playing", Command::Music, "status" },
        { "what song is this", Command::Music, "status" },
        { "next track", Command::Music, "next" }, { "next song", Command::Music, "next" },
        { "skip", Command::Music, "next" }, { "previous track", Command::Music, "previous" },
        { "previous song", Command::Music, "previous" }, { "restart song", Command::Music, "restart" },
        { "restart the song", Command::Music, "restart" },
        { "repeat on", Command::Music, "repeat_on" }, { "repeat off", Command::Music, "repeat_off" },
        { "repeat one", Command::Music, "repeat_on" },
        { "louder", Command::Volume, "up" }, { "softer", Command::Volume, "down" },
        { "what are my tasks", Command::Tasks, "" }, { "what tasks do i have", Command::Tasks, "" },
        { "what are my reminders", Command::Tasks, "" }, { "read my reminders", Command::Tasks, "" },
        { "read my tasks", Command::Tasks, "" }, { "read my last note", Command::LastNote, "" },
        { "back up memory", Command::Backup, "" }, { "backup memory", Command::Backup, "" },
        { "back up your memory", Command::Backup, "" }, { "dim screen", Command::Dim, "" },
        { "dim the screen", Command::Dim, "" }, { "go dark", Command::Dim, "" },
        { "mute", Command::Mute, "on" }, { "unmute", Command::Mute, "off" } };
    for (const auto& f : fixed) {
        if (s == f.said) {
            command.kind = f.kind;
            command.text = f.text;
            return command;
        }
    }
    std::string cue = s;
    if (Strip(cue, "cue volume ") || Strip(cue, "set cue volume to ")) {
        Strip(cue, "to ");
        for (const char* tail : { " percent", "%" }) {
            const size_t n = std::strlen(tail);
            if (cue.size() > n && cue.compare(cue.size() - n, n, tail) == 0) cue.erase(cue.size() - n);
        }
        if (!cue.empty() && cue.size() <= 3 && cue.find_first_not_of("0123456789") == std::string::npos) {
            command.kind = Command::CueVolume;
            command.text = std::to_string((std::min)(100, std::atoi(cue.c_str())));
        }
        return command;
    }
    std::string value = s;
    if (Strip(value, "music volume ") || Strip(value, "set music volume to ") || Strip(value, "set the music volume to ")) {
        Strip(value, "to ");
        for (const char* tail : { " percent", "%" }) {
            const size_t n = std::strlen(tail);
            if (value.size() > n && value.compare(value.size() - n, n, tail) == 0) value.erase(value.size() - n);
        }
        if (!value.empty() && value.size() <= 3 && value.find_first_not_of("0123456789") == std::string::npos) {
            command.kind = Command::Volume;
            command.text = std::to_string((std::min)(100, std::atoi(value.c_str())));
        }
        return command;
    }
    value = s;
    if (Strip(value, "done with ") || Strip(value, "complete ")) {
        Strip(value, "the task ");
        Strip(value, "the ");
        Strip(value, "my ");
        if (value.size() >= 3) { // carried out only if an open task matches
            command.kind = Command::Done;
            command.text = value;
        }
        return command;
    }

    std::string rest = s;
    Strip(rest, "be ");
    if (Strip(rest, "quiet for ")) {
        const size_t space = rest.rfind(' ');
        if (space == std::string::npos) return command;
        const std::string unit = rest.substr(space + 1);
        const bool hours = unit == "hour" || unit == "hours";
        if (!hours && unit != "minute" && unit != "minutes") return command;
        const int n = Number(rest.substr(0, space));
        const int minutes = n < 0 ? (hours ? -n : 0) : n * (hours ? 60 : 1);
        if (minutes > 0) {
            command.kind = Command::Quiet;
            command.minutes = (std::min)(minutes, 480);
        }
        return command;
    }

    rest = s;
    for (const char* lead : { "switch to ", "change to ", "go to ", "set ", "use " }) {
        if (Strip(rest, lead)) break;
    }
    Strip(rest, "the ");
    for (const char* noun : { " mode", " mood", " theme", " colors", " colours" }) {
        const size_t n = std::strlen(noun);
        if (rest.size() <= n || rest.compare(rest.size() - n, n, noun) != 0) continue;
        const std::string name = rest.substr(0, rest.size() - n);
        const std::string id = name == "late" ? "night" : name == "normal" ? "default" : name;
        if (id == Palettes()[PaletteIndex(id)].id) {
            command.kind = Command::Theme;
            command.text = id;
        }
        return command;
    }

    static const struct { const char* said; const char* state; } captions[] = {
        { "turn on captions", "on" }, { "turn on the captions", "on" }, { "turn captions on", "on" },
        { "show captions", "on" }, { "show the captions", "on" }, { "enable captions", "on" }, { "captions on", "on" },
        { "turn off captions", "off" }, { "turn off the captions", "off" }, { "turn captions off", "off" },
        { "hide captions", "off" }, { "hide the captions", "off" }, { "disable captions", "off" },
        { "captions off", "off" } };
    for (const auto& c : captions) {
        if (s == c.said) {
            command.kind = Command::Captions;
            command.text = c.state;
            return command;
        }
    }

    // Plain clock questions, so the answer holds exactly what was asked.
    rest = s;
    for (const char* tail : { " right now", " now", " today" }) {
        const size_t n = std::strlen(tail);
        if (rest.size() > n && rest.compare(rest.size() - n, n, tail) == 0) rest.erase(rest.size() - n);
    }
    Strip(rest, "tell me ");
    for (const char* lead : { "what is ", "what's ", "whats " }) {
        if (Strip(rest, lead)) rest = "what " + rest;
    }
    static const struct { const char* said; const char* part; } clock[] = {
        { "what time is it", "time" }, { "what the time is", "time" }, { "what the time", "time" },
        { "what time it is", "time" }, { "the time", "time" },
        { "what the date", "date" }, { "what todays date", "date" }, { "what today's date", "date" },
        { "what date is it", "date" }, { "what day is it", "date" }, { "what day of the week is it", "date" },
        { "what the day", "date" }, { "what the date is", "date" }, { "the date", "date" },
        { "what the date and time", "both" }, { "what the time and date", "both" },
        { "the date and time", "both" }, { "what day and time is it", "both" } };
    for (const auto& c : clock) {
        if (rest == c.said) {
            command.kind = Command::Clock;
            command.text = c.part;
            return command;
        }
    }

    rest = s;
    Strip(rest, "turn ");
    static const struct { const char* said; const char* action; } music[] = {
        { "shuffle on", "shuffle_on" }, { "on shuffle", "shuffle_on" }, { "shuffle off", "shuffle_off" },
        { "off shuffle", "shuffle_off" }, { "repeat one on", "repeat_on" }, { "on repeat one", "repeat_on" },
        { "repeat one off", "repeat_off" }, { "off repeat one", "repeat_off" } };
    for (const auto& m : music) {
        if (rest == m.said) {
            command.kind = Command::Music;
            command.text = m.action;
        }
    }
    return command;
}

// A short soft tone as a WAV file in memory. level is 0..1 of an already quiet peak.
inline std::vector<uint8_t> CueWav(float from_hz, float to_hz, float level) {
    constexpr uint32_t rate = 22050, samples = rate * 9 / 100; // 90 ms
    std::vector<uint8_t> wav(44 + samples * 2);
    auto put = [&](size_t at, uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) wav[at + i] = static_cast<uint8_t>(value >> (8 * i));
    };
    std::memcpy(&wav[0], "RIFF", 4);
    put(4, 36 + samples * 2, 4);
    std::memcpy(&wav[8], "WAVEfmt ", 8);
    put(16, 16, 4); put(20, 1, 2); put(22, 1, 2); put(24, rate, 4); put(28, rate * 2, 4); put(32, 2, 2); put(34, 16, 2);
    std::memcpy(&wav[36], "data", 4);
    put(40, samples * 2, 4);
    float phase = 0.0f;
    for (uint32_t i = 0; i < samples; ++i) {
        const float u = static_cast<float>(i) / samples, envelope = std::sin(u * 3.14159265f);
        phase += 6.2831853f * (from_hz + (to_hz - from_hz) * u) / rate;
        const auto value = static_cast<int16_t>(std::sin(phase) * envelope * envelope * level * 9000.0f);
        put(44 + i * 2, static_cast<uint16_t>(value), 2);
    }
    return wav;
}

// What Whisper writes for a sound that is not speech, e.g. "[cough]" or "(laughs)":
// "cough", "sneeze", "laughter", "sigh", "gasp" or empty.
inline std::string NonSpeech(const std::string& transcript) {
    std::string inside;
    int depth = 0;
    bool starred = false;
    for (char c : transcript) {
        if (c == '[' || c == '(') ++depth;
        else if ((c == ']' || c == ')') && depth) { --depth; inside += ' '; }
        else if (c == '*') { starred = !starred; inside += ' '; }
        else if (depth || starred) inside += c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    }
    static const struct { const char* word; const char* kind; } sounds[] = { { "cough", "cough" },
        { "sneez", "sneeze" }, { "laugh", "laughter" }, { "chuckl", "laughter" }, { "sigh", "sigh" },
        { "gasp", "gasp" } };
    for (const auto& sound : sounds) {
        if (inside.find(sound.word) != std::string::npos) return sound.kind;
    }
    return "";
}

// Keeps "what you said" and the reply in order. Turns are numbered as they are submitted.
class CaptionGate {
public:
    static constexpr float kHold = 1.3f, kLinger = 4.0f; // seconds

    // Voice input of `turn`; ignored if that turn or a later one was already answered on screen.
    void Heard(unsigned long long turn, const std::string& line) {
        if (turn <= shown_) return;
        turn_ = turn;
        input_ = line;
        age_ = 0.0f;
    }
    void Clear() { input_.clear(); } // typed input needs no echo

    // reply: the speech caption now (may be empty); reply_turn: the turn it answers.
    std::string Compose(float dt, const std::string& reply, unsigned long long reply_turn) {
        if (!input_.empty()) {
            age_ += dt;
            const bool answered = reply_turn > turn_ || (reply_turn == turn_ && !reply.empty());
            if (age_ < kHold || (!answered && age_ < kLinger)) return input_;
            input_.clear();
        }
        if (!reply.empty() && reply_turn > shown_) shown_ = reply_turn;
        return reply;
    }

private:
    unsigned long long turn_ = 0, shown_ = 0;
    std::string input_;
    float age_ = 0.0f;
};

// Listening cues: two warm notes (sine with a little fifth and octave), each entering with a
// Hann fade and ringing out. Start rises (250 ms), end falls (500 ms).
inline std::vector<uint8_t> ListeningCueWav(bool start, float level) {
    constexpr uint32_t rate = 22050;
    const uint32_t samples = rate * (start ? 250 : 500) / 1000;
    const float total = static_cast<float>(samples) / rate;
    std::vector<uint8_t> wav = CueWav(0.0f, 0.0f, 0.0f); // reuse the header
    wav.resize(44 + samples * 2);
    auto put = [&](size_t at, uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) wav[at + i] = static_cast<uint8_t>(value >> (8 * i));
    };
    put(4, 36 + samples * 2, 4);
    put(40, samples * 2, 4);
    const float notes[2] = { start ? 330.0f : 440.0f, start ? 440.0f : 330.0f };
    const float second = total * 0.34f; // when the second note enters
    auto hann = [](float u) { return u >= 1.0f ? 1.0f : 0.5f - 0.5f * std::cos(3.14159265f * u); };
    for (uint32_t i = 0; i < samples; ++i) {
        const float t = static_cast<float>(i) / rate;
        float value = 0.0f;
        for (int n = 0; n < 2; ++n) {
            const float since = t - n * second;
            if (since < 0.0f) continue;
            const float envelope = hann(since / 0.02f) * std::exp(-since / (total * 0.28f));
            const float w = 6.2831853f * notes[n] * since;
            value += envelope * (std::sin(w) + 0.12f * std::sin(1.5f * w) + 0.18f * std::sin(2.0f * w));
        }
        value *= hann((total - t) / 0.04f); // ends in silence, without a click
        put(44 + i * 2, static_cast<uint16_t>(static_cast<int16_t>(value * level * 9000.0f)), 2);
    }
    return wav;
}

} // namespace os1e
