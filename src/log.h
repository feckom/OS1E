#pragma once

// The debug log of this run: a bounded, thread-safe ring in memory. It reaches the disk only with
// --debug-log, and never SQLite. Header-only, so every module can add to it.

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <regex>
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

// The --debug-log file. Closed (the default) means nothing is ever written to disk. Each entry
// goes straight to Windows with WriteFile, so it survives a crash of this process.
class TraceFile {
public:
    static TraceFile& Instance() {
        static TraceFile file;
        return file;
    }
    ~TraceFile() { Close(); }
    bool Open(const wchar_t* path) { // truncates an earlier run
        std::lock_guard<std::mutex> lock(mutex_);
        CloseLocked();
        file_ = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        on_.store(file_ != INVALID_HANDLE_VALUE);
        return on_.load();
    }
    void Close() {
        std::lock_guard<std::mutex> lock(mutex_);
        CloseLocked();
    }
    bool On() const { return on_.load(std::memory_order_relaxed); }
    void Write(const char* tag, const std::string& message) {
        if (!On()) return;
        SYSTEMTIME t{};
        GetLocalTime(&t);
        char head[80]{};
        sprintf_s(head, "%04u-%02u-%02u %02u:%02u:%02u.%03u [t%05lu] [%s] ", t.wYear, t.wMonth, t.wDay, t.wHour,
            t.wMinute, t.wSecond, t.wMilliseconds, GetCurrentThreadId(), tag);
        std::string line = head;
        for (char c : Redact(message)) { // one entry per line
            if (c == '\n') line += "\\n";
            else if (c != '\r') line += c;
        }
        line += "\r\n";
        std::lock_guard<std::mutex> lock(mutex_);
        DWORD written = 0;
        if (file_ != INVALID_HANDLE_VALUE) WriteFile(file_, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    }
    // Hides the value after anything that looks like a credential.
    static std::string Redact(const std::string& text) {
        static const std::regex secret(
            "((?:authorization|api[_-]?key|access[_-]?token|password|secret)[\"']?\\s*[:=]\\s*[\"']?(?:bearer\\s+)?)"
            "[^\\s\"'&,}]+", std::regex::icase);
        std::string lower = text;
        for (char& c : lower) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
        for (const char* word : { "authorization", "api", "token", "password", "secret" }) {
            if (lower.find(word) != std::string::npos) {
                return text.size() < 4000 ? std::regex_replace(text, secret, "$1[redacted]") : text;
            }
        }
        return text;
    }

private:
    void CloseLocked() {
        on_.store(false);
        if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
        file_ = INVALID_HANDLE_VALUE;
    }
    std::mutex mutex_;
    HANDLE file_ = INVALID_HANDLE_VALUE;
    std::atomic<bool> on_{ false };
};

// File only, never the in-memory log. Check Tracing() before building an expensive message.
inline bool Tracing() { return TraceFile::Instance().On(); }
inline void Trace(const char* tag, const std::string& message) { TraceFile::Instance().Write(tag, message); }

// For ASCII paths, hosts and command lines in the trace.
inline std::string Ascii(const std::wstring& w) {
    std::string s;
    for (wchar_t c : w) s += c < 128 ? static_cast<char>(c) : '?';
    return s;
}

inline bool DebugLogRequested(int argc, wchar_t** argv) {
    for (int i = 1; i < argc; ++i) {
        if (!wcscmp(argv[i], L"--debug-log")) return true;
    }
    return false;
}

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
        size_t end = (std::min)(message.size(), kMaxMessage); // never inside a UTF-8 character
        while (end > 0 && end < message.size() && (static_cast<unsigned char>(message[end]) & 0xC0) == 0x80) --end;
        std::string text = head + message.substr(0, end);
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

inline void Debug(const char* tag, const std::string& message) {
    SessionLog::Instance().Add(tag, message);
    Trace(tag, message);
}

} // namespace os1e
