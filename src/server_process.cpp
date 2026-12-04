#include <winsock2.h>
#include <ws2tcpip.h>
#include "server_process.h"
#include <winhttp.h>
#include <algorithm>
#include <vector>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "winhttp.lib")

namespace os1e {

namespace {
int FreeLoopbackPort() {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 0;
    int port = 0;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int len = sizeof(addr);
    if (s != INVALID_SOCKET && bind(s, reinterpret_cast<sockaddr*>(&addr), len) == 0 &&
        getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) == 0) {
        port = ntohs(addr.sin_port);
    }
    if (s != INVALID_SOCKET) closesocket(s);
    WSACleanup();
    return port;
}
} // namespace

bool ServerProcess::Start(const std::wstring& exe, const std::wstring& args, const std::wstring& log_path) {
    Stop();
    std::lock_guard<std::mutex> lock(handles_);
    port_ = FreeLoopbackPort();
    if (!port_) return false;

    job_ = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    auto fail = [this] { // no job handle is left behind by a failed start
        if (job_) CloseHandle(job_);
        job_ = nullptr;
        return false;
    };
    if (!job_ || !SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) return fail();

    SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
    HANDLE log = CreateFileW(log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, 0, nullptr);

    // The child inherits the log handle and nothing else.
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<char> storage(bytes);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    bool listed = log != INVALID_HANDLE_VALUE && InitializeProcThreadAttributeList(list, 1, 0, &bytes);
    const bool restricted = listed && UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        &log, sizeof(log), nullptr, nullptr);
    if (restricted) {
        si.lpAttributeList = list;
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = log;
    }
    std::wstring command = L"\"" + exe + L"\" " + args + L" --host 127.0.0.1 --port " + std::to_wstring(port_);
    PROCESS_INFORMATION pi{};
    // Suspended until it is inside the job, so it can never be orphaned.
    const BOOL ok = CreateProcessW(nullptr, &command[0], nullptr, nullptr, restricted ? TRUE : FALSE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &si.StartupInfo, &pi);
    if (listed) DeleteProcThreadAttributeList(list);
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
    if (!ok) return fail();
    if (!AssignProcessToJobObject(job_, pi.hProcess)) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return fail();
    }
    process_ = pi.hProcess;
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    return true;
}

bool ServerProcess::StartAndWait(const std::wstring& exe, const std::wstring& args, const std::wstring& log_path,
                                 const wchar_t* health_path, int timeout_ms, const std::function<bool()>& cancelled) {
    std::string response;
    for (int attempt = 0; attempt < 2 && !cancelled(); ++attempt) {
        if (!Start(exe, args, log_path)) continue;
        const ULONGLONG start = GetTickCount64();
        while (!cancelled() && Running() && GetTickCount64() - start < static_cast<ULONGLONG>(timeout_ms)) {
            if (Request(L"GET", health_path, "", "", response, 2000) == 200) return true;
            Sleep(200);
        }
        // Only an early exit is worth a second try.
        if (Running() || GetTickCount64() - start > 5000) break;
    }
    return false;
}

void ServerProcess::Kill() {
    std::lock_guard<std::mutex> lock(handles_);
    if (job_) TerminateJobObject(job_, 0);
}

void ServerProcess::Stop() {
    std::lock_guard<std::mutex> lock(handles_);
    if (job_) {
        TerminateJobObject(job_, 0);
        CloseHandle(job_);
        job_ = nullptr;
    }
    if (process_) {
        WaitForSingleObject(process_, 3000);
        CloseHandle(process_);
        process_ = nullptr;
    }
}

bool ServerProcess::Running() const {
    std::lock_guard<std::mutex> lock(handles_);
    return process_ && WaitForSingleObject(process_, 0) == WAIT_TIMEOUT;
}

int ServerProcess::Request(const wchar_t* method, const wchar_t* path, const std::string& content_type,
                           const std::string& body, std::string& response, int timeout_ms) const {
    response.clear();
    DWORD status = 0, size = sizeof(status);
    HINTERNET session = WinHttpOpen(L"OS1E", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
    HINTERNET connect = session ? WinHttpConnect(session, L"127.0.0.1", static_cast<INTERNET_PORT>(port_), 0) : nullptr;
    HINTERNET request = connect ? WinHttpOpenRequest(connect, method, path, nullptr, nullptr, nullptr, 0) : nullptr;
    if (request) {
        WinHttpSetTimeouts(request, (std::min)(2000, timeout_ms), (std::min)(2000, timeout_ms),
            (std::min)(30000, timeout_ms), timeout_ms);
        const std::wstring header = content_type.empty() ? L""
            : L"Content-Type: " + std::wstring(content_type.begin(), content_type.end());
        if (WinHttpSendRequest(request, header.empty() ? nullptr : header.c_str(), static_cast<DWORD>(-1L),
                const_cast<char*>(body.data()), static_cast<DWORD>(body.size()),
                static_cast<DWORD>(body.size()), 0) &&
            WinHttpReceiveResponse(request, nullptr)) {
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr,
                &status, &size, nullptr);
            DWORD available = 0, read = 0;
            while (WinHttpQueryDataAvailable(request, &available) && available) {
                const size_t at = response.size();
                response.resize(at + available);
                if (!WinHttpReadData(request, &response[at], available, &read)) break;
                response.resize(at + read);
            }
        }
        WinHttpCloseHandle(request);
    }
    if (connect) WinHttpCloseHandle(connect);
    if (session) WinHttpCloseHandle(session);
    return static_cast<int>(status);
}

void ServerProcess::AbortActiveStream() const {
    HINTERNET req = nullptr;
    {
        std::lock_guard<std::mutex> lock(handles_);
        req = static_cast<HINTERNET>(active_request_);
        active_request_ = nullptr;
    }
    if (req) WinHttpCloseHandle(req);
}

int ServerProcess::Stream(const wchar_t* path, const std::string& body,
                          const std::function<bool(const std::string&)>& on_line) const {
    DWORD status = 0, size = sizeof(status);
    HINTERNET session = WinHttpOpen(L"OS1E", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
    HINTERNET connect = session ? WinHttpConnect(session, L"127.0.0.1", static_cast<INTERNET_PORT>(port_), 0) : nullptr;
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"POST", path, nullptr, nullptr, nullptr, 0) : nullptr;
    if (request) {
        {
            std::lock_guard<std::mutex> lock(handles_);
            active_request_ = request;
        }
        WinHttpSetTimeouts(request, 2000, 2000, 30000, 60000);
        if (WinHttpSendRequest(request, L"Content-Type: application/json", static_cast<DWORD>(-1L),
                const_cast<char*>(body.data()), static_cast<DWORD>(body.size()),
                static_cast<DWORD>(body.size()), 0) &&
            WinHttpReceiveResponse(request, nullptr)) {
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr,
                &status, &size, nullptr);
            std::string buffer;
            char chunk[4096];
            DWORD available = 0, read = 0;
            bool keep = true;
            bool finished = false; // the reply ended by itself, not by an error or by us
            while (keep) {
                if (!WinHttpQueryDataAvailable(request, &available)) break;
                if (!available) {
                    finished = true;
                    break;
                }
                if (!WinHttpReadData(request, chunk, (std::min)(available, static_cast<DWORD>(sizeof(chunk))), &read)) break;
                buffer.append(chunk, read);
                keep = DeliverLines(buffer, false, on_line);
            }
            if (keep && finished) DeliverLines(buffer, true, on_line);
        }
        HINTERNET to_close = nullptr;
        {
            std::lock_guard<std::mutex> lock(handles_);
            if (active_request_ == request) {
                to_close = request;
                active_request_ = nullptr;
            }
        }
        if (to_close) WinHttpCloseHandle(to_close); // closing early makes the server stop generating
    }
    if (connect) WinHttpCloseHandle(connect);
    if (session) WinHttpCloseHandle(session);
    return static_cast<int>(status);
}

} // namespace os1e
