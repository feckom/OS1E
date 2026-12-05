#pragma once

// Plain spoken arithmetic ("how much is 578 times 758") is computed here: the model guesses.

#include <cmath>
#include <cstdio>
#include <regex>
#include <string>

namespace os1e {

// False unless the whole utterance is one operation on two numbers.
inline bool Calculate(const std::string& said, std::string& reply) {
    std::string s;
    for (size_t i = 0; i < said.size(); ++i) {
        char c = said[i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        const bool between_digits = i && i + 1 < said.size() && std::isdigit(static_cast<unsigned char>(said[i - 1])) &&
            std::isdigit(static_cast<unsigned char>(said[i + 1]));
        if (c == ',' && between_digits) continue; // 1,000
        if (c == '?' || c == '!' || c == ',' || (c == '.' && !between_digits)) continue;
        s += c;
    }
    static const std::regex question(
        "\\s*(?:(?:uh|um|okay|ok|so|and) )*(?:(?:how much is|what is|what's|whats|calculate|compute) )?"
        "(-?\\d{1,12}(?:\\.\\d{1,6})?) ?(times|multiplied by|x|\\*|\xC3\x97|plus|\\+|minus|-|divided by|over|/|percent of|% of) ?"
        "(-?\\d{1,12}(?:\\.\\d{1,6})?)\\s*");
    std::smatch m;
    if (!std::regex_match(s, m, question)) return false;
    const double a = std::stod(m[1].str()), b = std::stod(m[3].str());
    const std::string op = m[2].str();
    // "9/11", "24/7" and "9-11" are names, not sums: these signs need spaces around them.
    const size_t at = static_cast<size_t>(m.position(2));
    if ((op == "-" || op == "/") && (s[at - 1] != ' ' || at + 1 >= s.size() || s[at + 1] != ' ')) return false;
    double value = 0.0;
    if (op == "plus" || op == "+") value = a + b;
    else if (op == "minus" || op == "-") value = a - b;
    else if (op == "percent of" || op == "% of") value = a * b / 100.0;
    else if (op == "divided by" || op == "over" || op == "/") {
        if (b == 0.0) {
            reply = "You cannot divide by zero.";
            return true;
        }
        value = a / b;
    } else value = a * b;
    if (std::fabs(value) >= 1e15) return false;
    char text[40]{};
    sprintf_s(text, "%.6f", value);
    std::string number = text;
    number.erase(number.find_last_not_of('0') + 1);
    if (number.back() == '.') number.pop_back();
    reply = "That is " + number + ".";
    return true;
}

} // namespace os1e
