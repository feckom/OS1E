#include "lyrics.h"
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

using Microsoft::WRL::ComPtr;

namespace os1e {

namespace {

constexpr size_t kRate = 16000;
constexpr size_t kChunk = kRate * 30; // Whisper's window

std::string Wav(const std::vector<int16_t>& pcm) {
    std::string w = "RIFF....WAVEfmt ";
    auto put = [&](uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) w += static_cast<char>(v >> (8 * i)); };
    put(16, 4); put(1, 2); put(1, 2); put(kRate, 4); put(kRate * 2, 4); put(2, 2); put(16, 2);
    w += "data";
    put(static_cast<uint32_t>(pcm.size() * 2), 4);
    w.append(reinterpret_cast<const char*>(pcm.data()), pcm.size() * 2);
    const uint32_t riff = static_cast<uint32_t>(w.size() - 8);
    for (int i = 0; i < 4; ++i) w[4 + i] = static_cast<char>(riff >> (8 * i));
    return w;
}

ComPtr<IMFSourceReader> OpenMono(const std::wstring& path) {
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFMediaType> type;
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader)) || FAILED(MFCreateMediaType(&type))) return nullptr;
    type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kRate);
    type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 1);
    if (FAILED(reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, type.Get()))) {
        return nullptr;
    }
    return reader;
}

} // namespace

bool Lyrics::NeedsLyrics(const std::wstring& track) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(LrcPath(track).c_str(), GetFileExInfoStandard, &data)) {
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    return data.nFileSizeHigh == 0 && data.nFileSizeLow == 0;
}

void Lyrics::Queue(const std::wstring& track) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (asked_.insert(track).second) {
        queue_.push_back(track);
        cv_.notify_all();
    }
}

void Lyrics::ScanFolder() {
    std::vector<std::wstring> folders{ folder_ };
    std::set<std::wstring> tracks;
    while (!folders.empty() && tracks.size() < 5000 && !quit_.load()) {
        const std::wstring folder = folders.back();
        folders.pop_back();
        WIN32_FIND_DATAW data{};
        const HANDLE find = FindFirstFileW((folder + L"\\*").c_str(), &data);
        if (find == INVALID_HANDLE_VALUE) continue;
        do {
            const std::wstring name = data.cFileName, path = folder + L"\\" + name;
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (name != L"." && name != L".." && !(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                    folders.push_back(path);
                }
                continue;
            }
            const size_t dot = name.rfind(L'.');
            if (dot == std::wstring::npos) continue;
            const wchar_t* ext = name.c_str() + dot;
            if (name.size() > 8 && !_wcsicmp(name.c_str() + name.size() - 8, L".lrc.tmp")) {
                DeleteFileW(path.c_str()); // interrupted last time
                continue;
            }
            for (const wchar_t* audio : { L".mp3", L".wav", L".m4a", L".flac", L".wma", L".aac" }) {
                if (!_wcsicmp(ext, audio)) tracks.insert(path);
            }
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
    for (const std::wstring& track : tracks) {
        if (NeedsLyrics(track)) Queue(track);
    }
}

void Lyrics::Start(std::function<bool()> idle, std::wstring folder, ServerProcess* shared_whisper) {
    if (worker_.joinable()) return;
    idle_ = std::move(idle);
    folder_ = std::move(folder);
    shared_whisper_ = shared_whisper;
    quit_.store(false);
    worker_ = std::thread(&Lyrics::WorkerProc, this);
}

void Lyrics::RequestStop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_.store(true);
    }
    cv_.notify_all();
}

void Lyrics::Shutdown() {
    RequestStop();
    whisper_.Kill(); // unblocks a pending request
    if (worker_.joinable()) worker_.join();
    whisper_.Stop();
}

std::string Lyrics::Status() {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

std::string Lyrics::Line(const std::wstring& track, double position) {
    bool reload = track != track_;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        reload = reload || written_ != seen_;
        seen_ = written_;
    }
    if (reload) {
        track_ = track;
        lines_.clear();
        if (!track.empty()) {
            const std::wstring lrc = LrcPath(track);
            std::ifstream in(lrc.c_str(), std::ios::binary);
            if (in) {
                lines_ = ParseLrc(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()));
            }
            if (NeedsLyrics(track)) Queue(track);
        }
    }
    return LyricAt(lines_, position);
}

// False when interrupted or failed: nothing is written and a later run tries again.
bool Lyrics::Transcribe(const std::wstring& track, std::string& lrc) {
    ComPtr<IMFSourceReader> reader = OpenMono(track);
    if (!reader) return false;
    std::vector<int16_t> pcm;
    std::vector<LyricLine> lines;
    double offset = 0.0;
    bool ended = false;
    while (!ended || !pcm.empty()) {
        while (!ended && pcm.size() < kChunk) {
            DWORD flags = 0, length = 0;
            ComPtr<IMFSample> sample;
            ComPtr<IMFMediaBuffer> buffer;
            BYTE* data = nullptr;
            if (FAILED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr, &flags,
                    nullptr, &sample)) || (flags & MF_SOURCE_READERF_ERROR)) {
                return false;
            }
            ended = (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0;
            if (sample && SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)) &&
                SUCCEEDED(buffer->Lock(&data, nullptr, &length))) {
                const int16_t* s = reinterpret_cast<const int16_t*>(data);
                pcm.insert(pcm.end(), s, s + length / 2);
                buffer->Unlock();
            }
        }
        // Low priority: yield before each chunk and carry on once the assistant is idle again.
        while (!quit_.load() && (!idle_() || !generate_.load())) Sleep(250);
        if (quit_.load() || offset > 1200.0) return false; // longer than 20 minutes: not a song
        const size_t take = (std::min)(pcm.size(), kChunk);
        if (take < kRate) break;
        const std::vector<int16_t> chunk(pcm.begin(), pcm.begin() + take);
        pcm.erase(pcm.begin(), pcm.begin() + take);

        const std::string boundary = "----os1e";
        const std::string body = "--" + boundary + "\r\nContent-Disposition: form-data; name=\"file\"; "
            "filename=\"track.wav\"\r\nContent-Type: audio/wav\r\n\r\n" + Wav(chunk) +
            "\r\n--" + boundary + "\r\nContent-Disposition: form-data; name=\"response_format\"\r\n\r\nsrt\r\n--" +
            boundary + "--\r\n";
        std::string response;
        // A shared server that is still loading is worth waiting for: a second one would take VRAM.
        while (!quit_.load() && shared_whisper_ && shared_whisper_->Running() && !shared_whisper_->Ready()) Sleep(100);
        if (quit_.load()) return false;
        ServerProcess* srv = (shared_whisper_ && shared_whisper_->Ready()) ? shared_whisper_ : &whisper_;
        if (srv == shared_whisper_) whisper_.Stop(); // the shared one is back: free the memory
        if (srv == &whisper_ && !whisper_.Running()) {
            const wchar_t* whisper_model = (GetFileAttributesW(L"models\\whisper\\ggml-small.en-q5_1.bin") != INVALID_FILE_ATTRIBUTES)
                ? L"-m models\\whisper\\ggml-small.en-q5_1.bin"
                : L"-m models\\whisper\\ggml-small.en.bin";
            if (!whisper_.StartAndWait(L"bin\\whisper\\Release\\whisper-server.exe",
                    whisper_model, L".cache\\whisper-lyrics.log", L"/", 60000,
                    [this] { return quit_.load(); })) {
                return false;
            }
        }
        if (srv->Request(L"POST", L"/inference", "multipart/form-data; boundary=" + boundary, body, response) != 200) {
            return false;
        }
        for (LyricLine& line : ParseSrt(response, offset)) lines.push_back(std::move(line));
        offset += static_cast<double>(take) / kRate;
    }
    lrc = BuildLrc(lines);
    return true;
}

void Lyrics::WorkerProc() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    auto say = [this](const char* status) {
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = status;
    };
    if (!folder_.empty()) ScanFolder();
    while (!quit_.load()) {
        std::wstring track;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] { return quit_.load() || !queue_.empty(); });
            if (quit_.load()) break;
            track = std::move(queue_.front());
            queue_.pop_front();
        }
        while (!quit_.load() && (!idle_() || !generate_.load())) Sleep(500);
        if (quit_.load()) break;
        if (!NeedsLyrics(track)) continue;
        say("transcribing");
        // Running but not ready yet: Transcribe() waits for it.
        const bool reuse_shared = shared_whisper_ && shared_whisper_->Running();
        if (!reuse_shared) {
            const wchar_t* whisper_model = (GetFileAttributesW(L"models\\whisper\\ggml-small.en-q5_1.bin") != INVALID_FILE_ATTRIBUTES)
                ? L"-m models\\whisper\\ggml-small.en-q5_1.bin"
                : L"-m models\\whisper\\ggml-small.en.bin";
            if (!whisper_.Running() && !whisper_.StartAndWait(L"bin\\whisper\\Release\\whisper-server.exe",
                    whisper_model, L".cache\\whisper-lyrics.log", L"/", 60000,
                    [this] { return quit_.load(); })) {
                say("Whisper failed");
                continue;
            }
        }
        std::string lrc;
        bool ok = Transcribe(track, lrc);
        const std::wstring path = LrcPath(track), part = path + L".tmp";
        if (ok && NeedsLyrics(track)) { // never replace a file the user put there meanwhile
            std::ofstream out(part.c_str(), std::ios::binary);
            out << lrc;
            out.close(); // flush errors, such as a full disk, show up here
            ok = !out.fail() && MoveFileExW(part.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
            if (!ok) DeleteFileW(part.c_str());
        }
        bool more;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (ok) ++written_;
            status_ = ok ? "saved" : "failed";
            more = !queue_.empty();
        }
        if (!more) whisper_.Stop(); // give the GPU memory back
    }
    MFShutdown();
    CoUninitialize();
}

} // namespace os1e
