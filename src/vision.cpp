#include "vision.h"
#include "db.h"
#include "server_process.h"
#include <windows.h>
#include <fstream>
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

} // namespace

std::string DescribeImage(const std::wstring& image_path, const std::string& question) {
    std::ifstream file(image_path.c_str(), std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (bytes.empty() || bytes.size() > 40u * 1024 * 1024) return "";

    ServerProcess server;
    if (!server.Start(L"bin\\llama\\llama-server.exe",
            L"-m models\\visual\\VisionPsy2-850M-q8_0.gguf --mmproj models\\visual\\mmproj-VisionPsy2-850M-q8.gguf "
            L"-ngl 99 -c 4096 -np 1 --jinja --reasoning off --no-webui", L".cache\\vision-server.log")) {
        return "";
    }
    std::string response;
    bool ready = false;
    for (int i = 0; i < 240 && server.Running() && !ready; ++i) {
        ready = server.Request(L"GET", L"/health", "", "", response) == 200;
        if (!ready) Sleep(250);
    }
    if (!ready) return "";

    Database json; // in-memory SQLite, used only for its JSON functions
    if (!json.Open(":memory:")) return "";
    const std::string prompt = question.empty() ? "Describe this image." : "Describe this image, then answer: " + question;
    const std::string body = json.Json(
        "SELECT json_object('temperature', 0.1, 'max_tokens', 500, 'messages', json_array(json_object('role','user',"
        "'content', json_array(json_object('type','image_url','image_url', json_object('url', ?)),"
        "json_object('type','text','text', ?)))));",
        { "data:image/png;base64," + Base64(bytes), prompt }); // the decoder sniffs the real format
    if (server.Request(L"POST", L"/v1/chat/completions", "application/json", body, response) != 200) return "";
    return json.Json("SELECT json_extract(?, '$.choices[0].message.content');", { response });
}

} // namespace os1e
