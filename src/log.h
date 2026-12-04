#pragma once

// The debug log of this run: a bounded, thread-safe ring in memory. It is never written to disk
// or to SQLite. Header-only, so every module can add to it.

#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace os1e {

struct LogEntry {
    unsigned long long id = 0; // counts up; stays with the entry while others are evicted
    std::wstring line;         // "[HH:MM:SS.mmm] [TAG] message", one line
};

class SessionLog {
public:
    static constexpr size_t kCapacity = 3000, kMaxMessage = 600;

    explicit SessionLog(size_t capacity = kCapacity) : capacity_(capacity) {}
    static SessionLog& Instance() {
        static SessionLog log;
        return log;
    }

    // tag: VAD, STT, LLM, TOOL, AUDIO, MUSIC, VISION, SYS or ERR. message is UTF-8.
    void Add(const char* tag, const std::string& message) {
        SYSTEMTIME t{};
        GetLocalTime(&t);
        char head[48]{};
        sprintf_s(head, "[%02u:%02u:%02u.%03u] [%s] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, tag);
        std::string text = head + message.substr(0, kMaxMessage);
        for (char& c : text) {
            if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        }
        std::wstring wide(MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0), 0);
        if (!wide.empty()) {
            MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &wide[0],
                static_cast<int>(wide.size()));
        }
        std::lock_guard<std::mutex> lock(mutex_);
        entries_.push_back({ ++last_id_, std::move(wide) });
        if (entries_.size() > capacity_) entries_.pop_front();
        ++version_;
    }
    void Clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        entries_.clear();
        ++version_;
    }
    unsigned long long Version() const { // changes whenever the contents do
        std::lock_guard<std::mutex> lock(mutex_);
        return version_;
    }
    size_t Size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return entries_.size();
    }
    // Entries holding every word of `query` (any case, any order), oldest first.
    std::vector<LogEntry> Filter(const std::wstring& query) const {
        const std::vector<std::wstring> words = Words(query);
        std::vector<LogEntry> out;
        std::lock_guard<std::mutex> lock(mutex_);
        for (const LogEntry& entry : entries_) {
            const std::wstring lower = Lower(entry.line);
            bool all = true;
            for (const std::wstring& word : words) all = all && lower.find(word) != std::wstring::npos;
            if (all) out.push_back(entry);
        }
        return out;
    }
    // {start, length} of every matched stretch of `line`, in order, overlaps merged.
    static std::vector<std::pair<size_t, size_t>> Highlights(const std::wstring& line, const std::wstring& query) {
        const std::wstring lower = Lower(line);
        std::vector<std::pair<size_t, size_t>> found, merged;
        for (const std::wstring& word : Words(query)) {
            for (size_t at = lower.find(word); at != std::wstring::npos; at = lower.find(word, at + 1)) {
                found.push_back({ at, word.size() });
            }
        }
        std::sort(found.begin(), found.end());
        for (const auto& range : found) {
            if (!merged.empty() && range.first <= merged.back().first + merged.back().second) {
                merged.back().second = (std::max)(merged.back().second, range.first + range.second - merged.back().first);
            } else {
                merged.push_back(range);
            }
        }
        return merged;
    }
    static std::wstring ClipboardText(const std::vector<LogEntry>& entries) {
        std::wstring out;
        for (const LogEntry& entry : entries) out += (out.empty() ? L"" : L"\r\n") + entry.line;
        return out;
    }

private:
    static std::wstring Lower(std::wstring s) {
        if (!s.empty()) CharLowerBuffW(&s[0], static_cast<DWORD>(s.size()));
        return s;
    }
    static std::vector<std::wstring> Words(const std::wstring& query) {
        std::vector<std::wstring> words(1);
        for (wchar_t c : Lower(query)) {
            if (c == L' ' || c == L'\t') words.emplace_back();
            else words.back() += c;
        }
        words.erase(std::remove(words.begin(), words.end(), std::wstring()), words.end());
        return words;
    }

    const size_t capacity_;
    mutable std::mutex mutex_;
    std::deque<LogEntry> entries_;
    unsigned long long last_id_ = 0, version_ = 0;
};

inline void Debug(const char* tag, const std::string& message) { SessionLog::Instance().Add(tag, message); }

} // namespace os1e
