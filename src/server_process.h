#pragma once

#include <windows.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace os1e {

// A hidden child server bound to 127.0.0.1. A kill-on-close job object guarantees
// it dies with this process, even after a crash.
class ServerProcess {
public:
    ~ServerProcess() { Stop(); }
    // (process id, command line) of every child started and not yet stopped.
    static std::vector<std::pair<DWORD, std::wstring>> Children();
    // `args` must not contain --host/--port; they are appended here.
    bool Start(const std::wstring& exe, const std::wstring& args, const std::wstring& log_path);
    // Start() plus waiting for GET health_path to answer 200. Retries once with a new port
    // if the child exits early (for example because the port was taken meanwhile).
    bool StartAndWait(const std::wstring& exe, const std::wstring& args, const std::wstring& log_path,
                      const wchar_t* health_path, int timeout_ms, const std::function<bool()>& cancelled);
    void Kill(); // safe from another thread: ends the child so blocked requests return
    void Stop();
    bool Running() const;
    bool Ready() const { return ready_.load() && Running(); }
    // Hands every complete line in `buffer` to on_line and removes it; with `finished`, also a
    // last line that has no newline. Returns false once on_line asks to stop.
    static bool DeliverLines(std::string& buffer, bool finished, const std::function<bool(const std::string&)>& on_line) {
        for (size_t nl; (nl = buffer.find('\n')) != std::string::npos;) {
            const std::string line = buffer.substr(0, nl);
            buffer.erase(0, nl + 1);
            if (!on_line(line)) return false;
        }
        if (!finished || buffer.empty()) return true;
        const std::string last = std::move(buffer);
        buffer.clear();
        return on_line(last);
    }
    int Port() const { return port_.load(); }
    void Attach(int port) { port_.store(port); } // tests: talk to a server this object did not start
    // Blocking request to the child; returns the HTTP status, or 0 if unreachable.
    int Request(const wchar_t* method, const wchar_t* path, const std::string& content_type,
                const std::string& body, std::string& response, int timeout_ms = 60000) const;
    // POSTs JSON and delivers the response line by line; returning false aborts.
    int Stream(const wchar_t* path, const std::string& body,
               const std::function<bool(const std::string&)>& on_line) const;
    // Makes an in-flight Stream() return at once.
    void AbortActiveStream() const;

private:
    mutable std::mutex handles_; // Kill() and Running() against Start()/Stop()
    HANDLE job_ = nullptr;
    HANDLE process_ = nullptr;
    DWORD pid_ = 0;
    mutable HANDLE cancel_ = nullptr; // of the in-flight Stream()
    std::atomic<int> port_{ 0 };
    std::atomic<bool> ready_{ false };
};

} // namespace os1e
