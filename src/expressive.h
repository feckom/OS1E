#pragma once

// An optional, restrained layer between the reply and the voice. It only touches punctuation and,
// rarely, puts one discourse marker in front of a reply. Words, numbers and instructions stay.

#include <cctype>
#include <string>

namespace os1e {

class ExpressiveSpeech {
public:
    static constexpr int kCooldown = 5; // replies between two markers

    // `first`: the first sentence of a reply.
    std::string Shape(const std::string& sentence, bool first) {
        if (first) ++since_marker_;
        if (!IsPlainEnglish(sentence)) return sentence;
        std::string out = sentence;
        for (size_t at; (at = out.find(" - ")) != std::string::npos;) out.replace(at, 3, ", ");
        for (const std::string lead : { "However", "For example", "In short", "Of course" }) {
            if (out.size() > lead.size() + 1 && out.compare(0, lead.size() + 1, lead + " ") == 0) {
                out.insert(lead.size(), ",");
            }
        }
        // Only before an unhurried explanation, and only before words that may lose their capital.
        if (first && since_marker_ > kCooldown && out.size() >= 70 && out.back() == '.') {
            for (const std::string word : { "The ", "It ", "That ", "This ", "There ", "They ", "We ", "A ", "An " }) {
                if (out.compare(0, word.size(), word) != 0) continue;
                out[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(out[0])));
                out.insert(0, next_ ? "So, " : "Well, ");
                next_ = !next_;
                since_marker_ = 0;
                break;
            }
        }
        return out;
    }

    // English prose: not another language, and nothing technical, numeric or quoted.
    static bool IsPlainEnglish(const std::string& text) {
        std::string padded = " ";
        for (unsigned char c : text) {
            if (c >= 0x80 || std::isdigit(c) || std::string("\\/_=<>{}[]\"@#$%").find(c) != std::string::npos) return false;
            padded += static_cast<char>(std::tolower(c));
        }
        padded += ' ';
        for (const char* word : { " press ", " click ", " type ", " run ", " install ", " select ", " open ", " settings ",
                 " command ", " file " }) {
            if (padded.find(word) != std::string::npos) return false;
        }
        for (const char* word : { " the ", " is ", " are ", " a ", " you ", " it ", " and ", " of " }) {
            if (padded.find(word) != std::string::npos) return true;
        }
        return false;
    }

private:
    int since_marker_ = 0;
    bool next_ = false;
};

} // namespace os1e
