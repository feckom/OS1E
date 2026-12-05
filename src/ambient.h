#pragma once

// The screen colours, plainly worded commands and audio cues. No state, so all of it is testable.

#include "commands.h"
#include <regex>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace os1e {

// Terracotta (0xRRGGBB): background centre and edge, and the ink of waves, captions and text.
constexpr uint32_t kScreenCenter = 0xC94E30, kScreenEdge = 0xA8391E, kScreenInk = 0xF3DFD2;

// 20:00 to 05:59: the screen may dim sooner.
inline bool IsNight(int hour) { return hour >= 20 || hour < 6; }
constexpr float kNightDimSeconds = 90.0f;

// Whole percent steps for a wheel movement: 5 per notch (120). `rest` keeps what is left over,
// so touchpads and high-resolution wheels sending small deltas add up exactly.
inline int WheelPercent(int delta, int& rest) {
    rest += delta * 5;
    const int percent = rest / 120;
    rest -= percent * 120;
    return percent;
}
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

// The registry entry of `kind` that has exactly these words.
inline bool Lookup(const std::string& said, Command::Kind kind, Command& command) {
    for (const Phrase& p : Phrases()) {
        if (p.kind != kind) continue;
        for (const std::string& form : Forms(p.forms)) {
            if (form != said) continue;
            command.kind = p.kind;
            command.text = p.text;
            return true;
        }
    }
    return false;
}

} // namespace command_detail

// Only whole requests count: "I had to skip lunch" stays ordinary conversation.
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
    for (const Phrase& p : Phrases()) {
        if (p.kind != Command::Note && p.kind != Command::Reminder) continue;
        for (std::string form : Forms(p.forms)) {
            form.erase(form.size() - 3); // the "…"
            if (!skip(form.c_str())) continue;
            command.text = Trimmed(original);
            while (!command.text.empty() && std::strchr(".!", command.text.back())) command.text.pop_back();
            if (!command.text.empty()) command.kind = p.kind;
            return command;
        }
    }

    std::string plain;
    for (char c : s) {
        if (std::strchr(".!?,", c)) continue;
        plain += c == '-' ? ' ' : c;
    }
    s = Trimmed(plain);
    if (s.size() > 7 && s.compare(s.size() - 7, 7, " please") == 0) s.erase(s.size() - 7);

    // A snapshot request is said in many ways, often after "uh" or "can you". Left to the model
    // it gets remembered as a fact and nothing is saved.
    {
        std::string asked = s;
        for (bool more = true; more;) {
            more = false;
            for (const char* filler : { "uh ", "uhm ", "um ", "ah ", "ahh ", "hmm ", "okay ", "ok ", "hey ", "so ",
                                        "please ", "can you ", "could you ", "would you " }) {
                if (Strip(asked, filler)) more = true;
            }
        }
        static const std::regex backup(
            "((make|create|save|take|do) ((a|an|the|another) )?(new )?"
            "(memory (backup|back up|snapshot)|(backup|back up|snapshot) of ((my|your|the) )?memory)"
            "|(back up|backup|snapshot) ((my|your|the) )?memory"
            "|memory (backup|snapshot))( now)?( please)?");
        if (std::regex_match(asked, backup)) {
            command.kind = Command::Backup;
            return command;
        }

        // Lyrics and captions, with the wordings and mishearings Whisper produces ("lyrics of").
        static const std::regex text_switch(
            "(?:(show|display|enable|hide|disable|remove|close|turn on|turn off|turn of|switch on|switch off) "
            "(?:me )?(?:(?:the|these|song) )?(lyrics|lyric|lyrix|captions|caption|subtitles)"
            "|(?:(?:turn|switch) )?(?:(?:the|song) )?(lyrics|lyric|lyrix|captions|caption|subtitles) (on|off|of))"
            "(?: now)?(?: please)?");
        std::smatch found;
        if (std::regex_match(asked, found, text_switch)) {
            const std::string verb = found[1].matched ? found[1].str() : found[4].str();
            const std::string what = found[2].matched ? found[2].str() : found[3].str();
            command.kind = what[0] == 'l' ? Command::Lyrics : Command::Captions;
            const bool off = verb == "hide" || verb == "disable" || verb == "remove" || verb == "close" ||
                verb.find("of") != std::string::npos;
            command.text = off ? "off" : "on";
            return command;
        }
    }

    // Whole phrases only.
    for (Command::Kind kind : { Command::Captions, Command::Cues, Command::CueVolume, Command::Music, Command::Volume,
                                Command::Tasks, Command::LastNote, Command::Backup, Command::Dim, Command::Mute,
                                Command::Overlay, Command::About, Command::Camera, Command::Mic,
                                Command::Screen, Command::Lyrics }) {
        if (Lookup(s, kind, command)) return command;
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
    for (const Phrase& p : Phrases()) {
        if (p.kind != Command::Done) continue;
        for (std::string form : Forms(p.forms)) {
            form.erase(form.size() - 3);
            std::string task = s;
            if (!Strip(task, form.c_str())) continue;
            Strip(task, "the task ");
            Strip(task, "the ");
            Strip(task, "my ");
            if (task.size() >= 3) { // carried out only if an open task matches
                command.kind = Command::Done;
                command.text = task;
            }
            return command;
        }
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
    // The registry spells "what's ..." as people say it; compare in the same normal form.
    for (const Phrase& p : Phrases()) {
        if (p.kind != Command::Clock) continue;
        for (std::string form : Forms(p.forms)) {
            if (Strip(form, "what's ")) form = "what " + form;
            if (form == rest) {
                command.kind = p.kind;
                command.text = p.text;
                return command;
            }
        }
    }

    rest = s;
    Strip(rest, "turn ");
    Lookup(rest, Command::Music, command);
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
