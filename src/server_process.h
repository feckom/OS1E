#pragma once

#include <windows.h>
#include <functional>
#include <string>

namespace os1e {

// A hidden child server bound to 127.0.0.1. A kill-on-close job object guarantees
// it dies with this process, even after a crash.
class ServerProcess {
public:
    ~ServerProcess() { Stop(); }
    // `args` must not contain --host/--port; they are appended here.
    bool Start(const std::wstring& exe, const std::wstring& args, const std::wstring& log_path);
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
    HANDLE job_ = nullptr;
    HANDLE process_ = nullptr;
    int port_ = 0;
};

} // namespace os1e
