#include "log.h"
#include "model_text.h"
#include "vision.h"
#include "db.h"
#include "gpu_info.h"
#include <mutex>
#include "server_process.h"
#include <atomic>
#include <thread>
#include <windows.h>
#include <atomic>
#include <fstream>
#include <thread>
#include <iterator>

namespace os1e {

namespace {

std::string Base64(const std::string& in) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    for (size_t i = 0; i < in.size(); i += 3) {
        unsigned v = static_cast<unsigned char>(in[i]) << 16;
        if (i + 1 < in.size()) v |= static_cast<unsigned char>(in[i + 1]) << 8;
        if (i + 2 < in.size()) v |= static_cast<unsigned char>(in[i + 2]);
        out += t[v >> 18];
        out += t[(v >> 12) & 63];
        out += i + 1 < in.size() ? t[(v >> 6) & 63] : '=';
        out += i + 2 < in.size() ? t[v & 63] : '=';
    }
    return out;
}

std::atomic<bool> aborting{ false };

constexpr ULONGLONG kKeepMs = 120000;  // how long an unused server stays loaded
constexpr uint64_t kSpareVramMb = 1024; // it is only kept when this much stays free

std::mutex vision_mutex; // one description at a time
ULONGLONG used_at = 0;

// Never destroyed: its job object ends the child with the process.
ServerProcess& VisionServer() {
    static ServerProcess* server = new ServerProcess;
    return *server;
}

} // namespace

void AbortVision() { aborting.store(true); }

void TrimVision(bool now) {
    std::unique_lock<std::mutex> lock(vision_mutex, std::try_to_lock);
    if (lock && VisionServer().Running() && (now || GetTickCount64() - used_at >= kKeepMs)) VisionServer().Stop();
}

std::string DescribeImage(const std::wstring& image_path, const std::string& question,
                          const std::function<bool()>& stop) {
    std::ifstream file(image_path.c_str(), std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (aborting.load() || bytes.empty() || bytes.size() > 40u * 1024 * 1024) return "";

    Debug("VISION", "describing an image (" + std::to_string(bytes.size()) + " bytes)");
    if (Tracing()) {
        auto number = [&](size_t at) { // BMP header fields
            int v = 0;
            if (bytes.size() > at + 4) memcpy(&v, &bytes[at], 4);
            return v < 0 ? -v : v;
        };
        Trace("VISION", "image " + Ascii(image_path) +
            (bytes.rfind("BM", 0) == 0 ? ", " + std::to_string(number(18)) + "x" + std::to_string(number(22)) : ", not a BMP") +
            ", prompt: " + VisionPrompt(question));
    }
    const ULONGLONG began = GetTickCount64();
    std::lock_guard<std::mutex> lock(vision_mutex);
    ServerProcess& server = VisionServer();
    auto stopped = [&stop] { return aborting.load() || (stop && stop()); };
    // Ends the child if the app closes or the answer is no longer wanted, which unblocks the request below.
    std::atomic<bool> done{ false };
    std::thread watchdog([&] {
        while (!done.load() && !stopped()) Sleep(50);
        if (!done.load()) server.Kill();
    });
    // Declared before the lock is released: stops the server unless there is VRAM to spare.
    struct Join {
        std::atomic<bool>& done;
        std::thread& thread;
        ServerProcess& server;
        bool keep = false;
        ~Join() {
            done.store(true);
            thread.join();
            used_at = GetTickCount64();
            if (!keep || !server.Ready() || QueryGpuTelemetry().free_vram_mb < kSpareVramMb) server.Stop();
        }
    } join{ done, watchdog, server };

    std::string response;
    const std::wstring vision_args =
        L"-m models\\visual\\VisionPsy2-850M-q8_0.gguf --mmproj models\\visual\\mmproj-VisionPsy2-850M-q8.gguf "
        L"-ngl 99 -c 2048 -np 1 --jinja --reasoning off --no-webui";
    if (!(server.Running() && server.Ready()) && !server.StartAndWait(L"bin\\llama\\llama-server.exe", vision_args, L".cache\\vision-server.log", L"/health",
            60000, stopped)) {
        Debug("ERR", "vision server did not start");
        return "";
    }

    Database json; // in-memory SQLite, used only for its JSON functions
    if (!json.Open(":memory:")) return "";
    const std::string prompt = VisionPrompt(question);
    const std::string body = json.Json(
        "SELECT json_object('temperature', 0.1, 'max_tokens', 200, 'repeat_penalty', 1.15, 'presence_penalty', 0.5, 'messages', json_array(json_object('role','user',"
        "'content', json_array(json_object('type','image_url','image_url', json_object('url', ?)),"
        "json_object('type','text','text', ?)))));",
        { "data:image/png;base64," + Base64(bytes), prompt }); // the decoder sniffs the real format
    if (server.Request(L"POST", L"/v1/chat/completions", "application/json", body, response) != 200) {
        Debug("ERR", "vision request failed");
        return "";
    }
    join.keep = true;
    Debug("VISION", "image described");
    const std::string seen = json.Json("SELECT json_extract(?, '$.choices[0].message.content');", { response });
    Trace("VISION", "inference " + std::to_string(GetTickCount64() - began) + " ms, raw: " + seen);
    return seen;
}

} // namespace os1e
