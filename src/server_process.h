#pragma once

#include <windows.h>
#include <functional>
#include <mutex>
#include <string>

namespace os1e {

// A hidden child server bound to 127.0.0.1. A kill-on-close job object guarantees
// it dies with this process, even after a crash.
class ServerProcess {
public:
    ~ServerProcess() { Stop(); }
    // `args` must not contain --host/--port; they are appended here.
    bool Start(const std::wstring& exe, const std::wstring& args, const std::wstring& log_path);
    // Start() plus waiting for GET health_path to answer 200. Retries once with a new port
    // if the child exits early (for example because the port was taken meanwhile).
    bool StartAndWait(const std::wstring& exe, const std::wstring& args, const std::wstring& log_path,
                      const wchar_t* health_path, int timeout_ms, const std::function<bool()>& cancelled);
    void Kill(); // safe from another thread: ends the child so blocked requests return
    void Stop();
    bool Running() const;
    int Port() const { return port_; }
    // Blocking request to the child; returns the HTTP status, or 0 if unreachable.
    int Request(const wchar_t* method, const wchar_t* path, const std::string& content_type,
                const std::string& body, std::string& response, int timeout_ms = 60000) const;
    // POSTs JSON and delivers the response line by line; returning false aborts.
    int Stream(const wchar_t* path, const std::string& body,
               const std::function<bool(const std::string&)>& on_line) const;

private:
    std::mutex handles_; // Kill() against Start()/Stop()
    HANDLE job_ = nullptr;
    HANDLE process_ = nullptr;
    int port_ = 0;
};

} // namespace os1e
