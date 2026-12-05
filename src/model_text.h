#pragma once

// Guards for model output: reasoning tags, repetition and echoed questions.

#include <algorithm>
#include <cctype>
#include <regex>
#include <set>
#include <string>

namespace os1e {

// Lower case letters and digits, single spaces: for comparing what was said.
inline std::string SpokenKey(const std::string& text) {
    std::string out;
    for (unsigned char c : text) {
        if (std::isalnum(c) || c >= 0x80) out += static_cast<char>(std::tolower(c));
        else if (c != '\'' && !out.empty() && out.back() != ' ') out += ' ';
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// Removes reasoning and tool-call blocks, and any tag left on its own.
inline std::string StripModelTags(std::string text) {
    for (const std::string name : { "think", "tool_call", "tools" }) {
        const std::string open = "<" + name + ">", close = "</" + name + ">";
        for (size_t from; (from = text.find(open)) != std::string::npos;) {
            const size_t to = text.find(close, from);
            if (to == std::string::npos) text.erase(from);
            else text.erase(from, to + close.size() - from);
        }
        // A closing tag without an opening one ends reasoning that started in the prompt template.
        const size_t stray = text.rfind(close);
        if (stray != std::string::npos) text.erase(0, stray + close.size());
    }
    return text;
}

// A reply that begins like music_control{...}: a tool call written without its tags.
inline bool StartsAsBareCall(const std::string& text) {
    const size_t from = text.find_first_not_of(" \r\n\t"), brace = text.find('{');
    if (from == std::string::npos || brace == std::string::npos || brace <= from) return false;
    std::string name = text.substr(from, brace - from);
    name.erase(name.find_last_not_of(" \r\n\t") + 1);
    return name.find('_') != std::string::npos &&
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyz_") == std::string::npos;
}

// Drops <think> and <tools> blocks from a reply that arrives in pieces; a tag may be split between them.
class ThinkFilter {
public:
    // Returns what may be shown. `drop_earlier`: a stray </think> arrived, so text returned
    // before and not yet spoken was reasoning too.
    std::string Feed(const std::string& piece, bool& drop_earlier) {
        drop_earlier = false;
        held_ += piece;
        std::string out;
        for (;;) {
            const size_t open = held_.find("<think>"), close = held_.find("</think>");
            const size_t list = held_.find("<tools>"), list_end = held_.find("</tools>");
            if (in_list_) { // an echoed tool definition, never meant to be heard
                if (list_end == std::string::npos) {
                    if (held_.size() > 8) held_.erase(0, held_.size() - 8);
                    return out;
                }
                held_.erase(0, list_end + 8);
                in_list_ = false;
            } else if (!inside_ && list < open && list < close) {
                out += held_.substr(0, list);
                held_.erase(0, list + 7);
                in_list_ = true;
            } else if (inside_) {
                if (close == std::string::npos) {
                    if (held_.size() > 8) held_.erase(0, held_.size() - 8); // keep a split closing tag
                    return out;
                }
                held_.erase(0, close + 8);
                inside_ = false;
            } else if (open < close) {
                out += held_.substr(0, open);
                held_.erase(0, open + 7);
                inside_ = true;
            } else if (close != std::string::npos) {
                out.clear();
                drop_earlier = true;
                held_.erase(0, close + 8);
            } else {
                break;
            }
        }
        // Hold back an ending that could be the start of a tag.
        size_t keep = 0;
        for (const std::string tag : { "<think>", "</think>", "<tools>" }) {
            for (size_t n = (std::min)(held_.size(), tag.size() - 1); n > keep; --n) {
                if (held_.compare(held_.size() - n, n, tag, 0, n) == 0) keep = n;
            }
        }
        out += held_.substr(0, held_.size() - keep);
        held_.erase(0, held_.size() - keep);
        return out;
    }
    std::string Finish() { return inside_ || in_list_ ? std::string() : held_; }

private:
    std::string held_;
    bool inside_ = false, in_list_ = false;
};

// A "sentence" that is only a tool's name, such as look_camera: written instead of calling it.
inline bool IsBareToolName(const std::string& text) {
    const size_t from = text.find_first_not_of(" \r\n\t"), to = text.find_last_not_of(" \r\n\t.()");
    if (from == std::string::npos || to == std::string::npos || to < from) return false;
    const std::string word = text.substr(from, to + 1 - from);
    return word.find('_') != std::string::npos &&
        word.find_first_not_of("abcdefghijklmnopqrstuvwxyz_") == std::string::npos;
}

// A plain "what do you see", with nothing particular asked about.
inline bool IsGenericLook(const std::string& question) {
    static const std::regex generic("\\b(what (do|can) you see|what (is|s|do you see) on (my|the) (screen|display|monitor)|"
        "whats on (my|the) (screen|display|monitor)|look at (my|the) (camera|screen|display|monitor)|take a look|"
        "describe (what you see|the (image|camera|screen)|this image)|what is in this image)\\b");
    static const std::regex filler("\\b(hey|ok|okay|so|and|please|now|can|could|you|through|in|on|the|my|camera|right)\\b| ");
    return std::regex_replace(std::regex_replace(SpokenKey(question), generic, ""), filler, "").empty();
}

inline std::string VisionPrompt(const std::string& question) {
    if (IsGenericLook(question)) return "Describe what is visible in this image in one or two concise sentences.";
    return "Look at the image and answer in one or two concise sentences, without repeating the question: " + question;
}

// A vision answer without tags, repeated sentences or the question said back.
inline std::string CleanDescription(const std::string& seen, const std::string& question) {
    const std::string text = StripModelTags(seen), asked = SpokenKey(question);
    std::set<std::string> used{ "", "i see", "what do you see" };
    if (!asked.empty()) used.insert(asked);
    std::string out;
    size_t from = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const bool end = i + 1 == text.size() || text[i] == '\n' ||
            (std::string(".!?").find(text[i]) != std::string::npos && std::isspace(static_cast<unsigned char>(text[i + 1])));
        if (!end) continue;
        std::string sentence = text.substr(from, i + 1 - from);
        from = i + 1;
        sentence.erase(0, sentence.find_first_not_of(" \r\n\t"));
        sentence.erase(sentence.find_last_not_of(" \r\n\t") + 1);
        if (sentence.compare(0, 6, "I see:") == 0) sentence.erase(0, (std::min)(sentence.size(), static_cast<size_t>(7)));
        if (!used.insert(SpokenKey(sentence)).second) continue;
        out += (out.empty() ? "" : " ") + sentence;
    }
    return out;
}

} // namespace os1e
