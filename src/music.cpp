#include "log.h"
#include "music.h"
#include <windows.h>
#include <audioclient.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <deque>
#include <random>
#include <sstream>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

using Microsoft::WRL::ComPtr;

namespace os1e {

namespace {

constexpr UINT32 kRate = 48000, kChannels = 2;

std::string Utf8(const std::wstring& w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

// Lower case with separators as spaces, for names and queries.
std::string Words(std::string s) {
    for (char& c : s) {
        if (c == '_' || c == '-' || c == '.' || c == '\\' || c == '/') c = ' ';
        else c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::mt19937& Random() {
    static std::mt19937 random{ std::random_device{}() };
    return random;
}

ComPtr<IMFSourceReader> OpenTrack(const std::wstring& path) {
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFMediaType> type;
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader)) || FAILED(MFCreateMediaType(&type))) return nullptr;
    type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
    type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kRate);
    type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, kChannels);
    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);
    if (FAILED(reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, type.Get()))) {
        return nullptr;
    }
    return reader;
}

// Appends the next decoded block; false at the end of the track.
bool Decode(IMFSourceReader* reader, std::deque<float>& pcm) {
    DWORD flags = 0;
    ComPtr<IMFSample> sample;
    if (FAILED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr, &flags, nullptr,
            &sample)) || (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR))) {
        return false;
    }
    ComPtr<IMFMediaBuffer> buffer;
    BYTE* data = nullptr;
    DWORD length = 0;
    if (sample && SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)) && SUCCEEDED(buffer->Lock(&data, nullptr, &length))) {
        const float* f = reinterpret_cast<const float*>(data);
        pcm.insert(pcm.end(), f, f + length / sizeof(float));
        buffer->Unlock();
    }
    return true;
}

ComPtr<IAudioClient> OpenOutput(const std::wstring& id, ComPtr<IAudioRenderClient>& render) {
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> client;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices)))) return nullptr;
    if (id.empty() || id == L"default" || FAILED(devices->GetDevice(id.c_str(), &device))) {
        if (FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device))) return nullptr;
    }
    if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client))) return nullptr;
    WAVEFORMATEX format{ WAVE_FORMAT_IEEE_FLOAT, kChannels, kRate, kRate * kChannels * 4, kChannels * 4, 32, 0 };
    // 100 ms buffer: short enough for the duck to be heard promptly.
    if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 1000000, 0, &format, nullptr)) ||
        FAILED(client->GetService(IID_PPV_ARGS(&render))) || FAILED(client->Start())) {
        return nullptr;
    }
    return client;
}

} // namespace

void MusicPlayer::Start(std::function<bool()> should_duck, std::function<float()> volume,
                        std::wstring folder) {
    if (thread_.joinable()) return;
    should_duck_ = std::move(should_duck);
    volume_ = std::move(volume);
    folder_ = std::move(folder);
    CreateDirectoryW(folder_.c_str(), nullptr);
    quit_.store(false);
    thread_ = std::thread(&MusicPlayer::ThreadProc, this);
}

void MusicPlayer::Shutdown() {
    quit_.store(true);
    if (thread_.joinable()) thread_.join();
}

std::vector<MusicPlayer::Track> MusicPlayer::Scan() {
    std::vector<Track> found;
    std::vector<std::wstring> folders{ L"" };
    while (!folders.empty() && found.size() < 5000) {
        const std::wstring sub = folders.back();
        folders.pop_back();
        WIN32_FIND_DATAW data{};
        const HANDLE find = FindFirstFileW((folder_ + L"\\" + sub + L"*").c_str(), &data);
        if (find == INVALID_HANDLE_VALUE) continue;
        do {
            const std::wstring name = data.cFileName;
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (name != L"." && name != L".." && !(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                    folders.push_back(sub + name + L"\\");
                }
                continue;
            }
            const size_t dot = name.rfind(L'.');
            if (dot == std::wstring::npos) continue;
            std::wstring ext = name.substr(dot);
            for (auto& c : ext) c = towlower(c);
            if (ext != L".mp3" && ext != L".wav" && ext != L".m4a" && ext != L".flac" && ext != L".wma" && ext != L".aac") continue;
            std::string title = Utf8(sub + name.substr(0, dot));
            std::replace(title.begin(), title.end(), '_', ' ');
            std::replace(title.begin(), title.end(), '\\', ' ');
            found.push_back({ folder_ + L"\\" + sub + name, title });
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
    return found;
}

bool MusicPlayer::Seek(double seconds, double& position, double& duration) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!playing_ || duration_ <= 0.0) return false;
    // Stop just short of the end so the track still finishes by itself.
    position_ = (std::max)(0.0, (std::min)(position_ + seconds, duration_ - 0.2));
    seek_to_ = position_;
    position = position_;
    duration = duration_;
    return true;
}

void MusicPlayer::Reorder() {
    if (playlist_.empty()) return;
    const std::wstring current = playlist_[index_].path;
    if (shuffle_.load()) {
        std::shuffle(playlist_.begin(), playlist_.end(), Random());
        for (size_t i = 0; i < playlist_.size(); ++i) {
            if (playlist_[i].path == current) std::swap(playlist_[0], playlist_[i]);
        }
    } else {
        std::sort(playlist_.begin(), playlist_.end(), [](const Track& a, const Track& b) { return a.path < b.path; });
    }
    for (size_t i = 0; i < playlist_.size(); ++i) {
        if (playlist_[i].path == current) index_ = i;
    }
}

bool MusicPlayer::Control(const std::string& action, const std::string& query, std::string& out) {
    // Walk the folder before taking the lock the UI and audio threads use.
    struct Note { // logged however this returns
        const std::string& action;
        const std::string& out;
        ~Note() { Debug("MUSIC", action + ": " + out); }
    } note{ action, out };
    std::vector<Track> found;
    if (action == "play" || action == "status") found = Scan();
    std::lock_guard<std::mutex> lock(mutex_);
    if (action == "play") {
        std::vector<Track> tracks = std::move(found);
        const std::vector<Track> all = tracks;
        if (tracks.empty()) {
            out = "empty: there are no audio files in the music folder.";
            return false; // nothing started
        }
        std::istringstream words(Words(query));
        for (std::string word; words >> word;) {
            if (word == "music" || word == "song" || word == "some" || word == "the" || word == "a") continue;
            tracks.erase(std::remove_if(tracks.begin(), tracks.end(),
                [&](const Track& t) { return Words(t.name).find(word) == std::string::npos; }), tracks.end());
        }
        if (tracks.empty()) {
            out = "No track matches " + query + ".";
            return false;
        }
        std::sort(tracks.begin(), tracks.end(), [](const Track& a, const Track& b) { return a.path < b.path; });
        const size_t pick = shuffle_.load() ? std::uniform_int_distribution<size_t>(0, tracks.size() - 1)(Random()) : 0;
        const std::wstring first = tracks[pick].path; // one of the requested tracks
        playlist_ = all;
        std::sort(playlist_.begin(), playlist_.end(), [](const Track& a, const Track& b) { return a.path < b.path; });
        index_ = 0;
        for (size_t i = 0; i < playlist_.size(); ++i) {
            if (playlist_[i].path == first) index_ = i;
        }
        if (shuffle_.load()) Reorder();
        playing_ = true;
        paused_ = false;
        ++change_;
        out = "Now playing: " + playlist_[index_].name + ".";
    } else if (action == "shuffle_on" || action == "shuffle_off") {
        shuffle_.store(action == "shuffle_on");
        Reorder();
        out = shuffle_.load() ? "Shuffle is on." : "Shuffle is off.";
    } else if (action == "repeat_on" || action == "repeat_off") {
        repeat_.store(action == "repeat_on");
        out = repeat_.load() ? "Repeat is on." : "Repeat is off.";
    } else if (action == "status") {
        const size_t count = found.size();
        if (!count) out = "empty: there are no audio files in the music folder.";
        else if (!playing_) out = "Nothing is playing. " + std::to_string(count) + " tracks are available.";
        else out = (paused_ ? "Paused: " : "Playing: ") + playlist_[index_].name;
    } else if (action != "next" && action != "previous" && action != "restart" && action != "pause" && action != "resume" && action != "stop") {
        out = "Unknown music action.";
        return false;
    } else if (!playing_) {
        out = "Nothing is playing.";
        return false;
    } else if (action == "next") {
        index_ = (index_ + 1) % playlist_.size();
        paused_ = false;
        ++change_;
        out = "Now playing: " + playlist_[index_].name + ".";
    } else if (action == "previous" || action == "restart") {
        if (action == "previous") index_ = (index_ + playlist_.size() - 1) % playlist_.size();
        paused_ = false;
        ++change_; // reopens the file from the start
        out = "Now playing: " + playlist_[index_].name + ".";
    } else if (action == "stop") {
        playing_ = paused_ = false;
        ++change_;
        out = "Music stopped.";
    } else {
        paused_ = action == "pause";
        out = paused_ ? "Music paused." : "Music resumed.";
    }
    return true;
}

std::string MusicPlayer::StatusText() {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string modes = std::string(", shuffle ") + (shuffle_.load() ? "on" : "off") + ", repeat " +
        (repeat_.load() ? "on" : "off");
    if (!playing_) return "stopped" + modes;
    const std::wstring& path = playlist_[index_].path;
    return (paused_ ? "paused " : "playing ") + Utf8(path.substr(path.find_last_of(L'\\') + 1)) + "  (gain " +
        std::to_string(static_cast<int>(gain_.load() * 100.0f + 0.5f)) + "%)" + modes;
}

void MusicPlayer::ThreadProc() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    {
        ComPtr<IMFSourceReader> reader;
        ComPtr<IAudioClient> client;
        ComPtr<IAudioRenderClient> render;
        std::deque<float> pcm;
        std::wstring device;
        unsigned opened = 0;
        UINT32 buffer_frames = 0;
        int failures = 0;
        bool decoded = false; // the open track has given some audio
        float gain = 1.0f;
    ULONGLONG soft_until = 0;
        ULONGLONG hold_until = 0;

        BeatAnalyzer analyzer;
    while (!quit_.load()) {
            std::wstring path;
            bool active = false;
            unsigned change = 0;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                active = playing_ && !paused_;
                change = change_.load();
                if (playing_) path = playlist_[index_].path;
            }
            if (change != opened) {
                opened = change;
                decoded = false;
                reader.Reset();
                pcm.clear();
                analyzer.Reset(); // nothing of the last track carries over
                if (!path.empty()) reader = OpenTrack(path);
                double length = 0.0;
                PROPVARIANT value;
                PropVariantInit(&value);
                if (reader && SUCCEEDED(reader->GetPresentationAttribute(
                        static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &value)) && value.vt == VT_UI8) {
                    length = value.uhVal.QuadPart / 1e7;
                }
                PropVariantClear(&value);
                std::lock_guard<std::mutex> lock(mutex_);
                position_ = 0.0;
                duration_ = length;
                seek_to_ = -1.0;
            }
            double seek = -1.0;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                std::swap(seek, seek_to_);
            }
            if (seek >= 0.0 && reader) {
                PROPVARIANT to;
                PropVariantInit(&to);
                to.vt = VT_I8;
                to.hVal.QuadPart = static_cast<LONGLONG>(seek * 1e7);
                if (SUCCEEDED(reader->SetCurrentPosition(GUID_NULL, to))) pcm.clear();
            }
            std::wstring wanted = device;
            if (active) {
                std::lock_guard<std::mutex> lock(device_mutex_);
                wanted = device_;
            }
            if (!active || wanted != device || reopen_.exchange(false)) {
                if (client) client->Stop();
                client.Reset();
                render.Reset();
                device = wanted;
                rms_.store(0.0f);
                if (!active) { Sleep(30); continue; }
            }
            if (!client) {
                client = OpenOutput(device, render);
                if (!client) { Sleep(500); continue; }
                client->GetBufferSize(&buffer_frames);
            }

            UINT32 padding = 0;
            if (FAILED(client->GetCurrentPadding(&padding))) { client.Reset(); render.Reset(); continue; }
            const UINT32 frames = (std::min)(buffer_frames - padding, kRate / 100); // 10 ms steps
            if (!frames || padding > kRate / 25) { Sleep(5); continue; }

            bool ended = !reader;
            while (!ended && pcm.size() < frames * kChannels) ended = !Decode(reader.Get(), pcm);
            decoded = decoded || !pcm.empty();

            const ULONGLONG now = GetTickCount64();
            if (should_duck_()) hold_until = now + kHoldMs;
            else if (soft_duck_ && soft_duck_()) soft_until = now + kHoldMs;
            const float target = now < hold_until ? kDuckGain : now < soft_until ? kSoftDuckGain : 1.0f;
            const float down = (1.0f - kDuckGain) / (kFadeDownMs * kRate / 1000.0f);
            const float up = (1.0f - kDuckGain) / (kFadeUpMs * kRate / 1000.0f);

            const UINT32 take = static_cast<UINT32>((std::min<size_t>)(frames, pcm.size() / kChannels));
            if (take) {
                BYTE* data = nullptr;
                if (SUCCEEDED(render->GetBuffer(take, &data))) {
                    float* out = reinterpret_cast<float*>(data);
                    const float volume = volume_();
                    float energy = 0.0f;
                    bool analysed = false;
                    for (UINT32 f = 0; f < take; ++f) {
                        analysed = analyzer.Add((pcm[0] + pcm[1]) * 0.5f) || analysed;
                        gain = gain > target ? (std::max)(target, gain - down) : (std::min)(target, gain + up);
                        for (UINT32 c = 0; c < kChannels; ++c) {
                            const float s = pcm.front() * gain * volume;
                            pcm.pop_front();
                            *out++ = s;
                            energy += s * s;
                        }
                    }
                    render->ReleaseBuffer(take, 0);
                    rms_.store(std::sqrt(energy / (take * kChannels)));
                    gain_.store(gain);
                    failures = 0;
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (analysed) beats_ = analyzer.Levels();
                    if (seek_to_ < 0.0 && change == change_.load()) position_ += static_cast<double>(take) / kRate;
                } else {
                    client.Reset(); // reopen on the next pass
                    render.Reset();
                    Sleep(100);
                }
            }
            if (ended && pcm.size() < kChannels) { // next track
                std::lock_guard<std::mutex> lock(mutex_);
                if (change == change_.load() && playing_) {
                    if (!decoded && ++failures >= static_cast<int>(playlist_.size())) playing_ = false; // nothing decodes
                    else if (decoded && !repeat_.load() && index_ + 1 >= playlist_.size()) playing_ = false; // folder done
                    else index_ = (index_ + 1) % playlist_.size();
                    ++change_;
                }
            }
        }
        if (client) client->Stop();
    }
    MFShutdown();
    CoUninitialize();
}

} // namespace os1e
