#include <winsock2.h>
#include <ws2tcpip.h>
#include "server_process.h"
#include <winhttp.h>
#include <algorithm>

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
    port_ = FreeLoopbackPort();
    if (!port_) return false;

    job_ = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job_ || !SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        Stop();
        return false;
    }

    SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
    HANDLE log = CreateFileW(log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    if (log != INVALID_HANDLE_VALUE) {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = si.hStdError = log;
    }
    std::wstring command = L"\"" + exe + L"\" " + args + L" --host 127.0.0.1 --port " + std::to_wstring(port_);
    PROCESS_INFORMATION pi{};
    // Suspended until it is inside the job, so it can never be orphaned.
    const BOOL ok = CreateProcessW(nullptr, &command[0], nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi);
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
    if (!ok) {
        Stop();
        return false;
    }
    process_ = pi.hProcess;
    if (!AssignProcessToJobObject(job_, process_)) {
        TerminateProcess(process_, 1);
        CloseHandle(pi.hThread);
        Stop();
        return false;
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    return true;
}

void ServerProcess::Stop() {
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

int ServerProcess::Stream(const wchar_t* path, const std::string& body,
                          const std::function<bool(const std::string&)>& on_line) const {
    DWORD status = 0, size = sizeof(status);
    HINTERNET session = WinHttpOpen(L"OS1E", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
    HINTERNET connect = session ? WinHttpConnect(session, L"127.0.0.1", static_cast<INTERNET_PORT>(port_), 0) : nullptr;
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"POST", path, nullptr, nullptr, nullptr, 0) : nullptr;
    if (request) {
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
            while (keep && WinHttpQueryDataAvailable(request, &available) && available) {
                if (!WinHttpReadData(request, chunk, (std::min)(available, static_cast<DWORD>(sizeof(chunk))), &read)) break;
                buffer.append(chunk, read);
                for (size_t nl; keep && (nl = buffer.find('\n')) != std::string::npos; buffer.erase(0, nl + 1)) {
                    keep = on_line(buffer.substr(0, nl));
                }
            }
        }
        WinHttpCloseHandle(request); // closing early makes the server stop generating
    }
    if (connect) WinHttpCloseHandle(connect);
    if (session) WinHttpCloseHandle(session);
    return static_cast<int>(status);
}

} // namespace os1e
