#include "log.h"
#include "speech.h"
#include "audio_wasapi.h"

#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <wrl/client.h>
#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>

namespace os1e {

namespace {

std::string ReadAll(const char* path) {
    std::ifstream f(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// Decodes one UTF-8 code point and advances i.
char32_t NextCodepoint(const std::string& s, size_t& i) {
    const unsigned char c = s[i++];
    int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    char32_t cp = extra == 3 ? (c & 0x07) : extra == 2 ? (c & 0x0F) : extra == 1 ? (c & 0x1F) : c;
    while (extra-- > 0 && i < s.size()) cp = (cp << 6) | (static_cast<unsigned char>(s[i++]) & 0x3F);
    return cp;
}

// Reads the "vocab" object of Kokoro's config.json: { "symbol": id, ... }
std::map<char32_t, int64_t> ParseVocab(const std::string& json) {
    std::map<char32_t, int64_t> vocab;
    size_t i = json.find("\"vocab\"");
    if (i == std::string::npos) return vocab;
    i = json.find('{', i);
    while (i != std::string::npos && i < json.size()) {
        const size_t open = json.find_first_of("\"}", i + 1);
        if (open == std::string::npos || json[open] == '}') break;
        size_t p = open + 1;
        char32_t symbol = 0;
        if (json[p] == '\\') {
            if (json[p + 1] == 'u') { symbol = std::stoul(json.substr(p + 2, 4), nullptr, 16); p += 6; }
            else { symbol = static_cast<unsigned char>(json[p + 1]); p += 2; }
        } else {
            symbol = NextCodepoint(json, p);
        }
        const size_t colon = json.find(':', p + 1);
        if (colon == std::string::npos) break;
        vocab[symbol] = std::stoll(json.substr(colon + 1, 12));
        i = json.find_first_of(",}", colon);
        if (i == std::string::npos || json[i] == '}') break;
    }
    return vocab;
}

using EspeakInit = int (*)(int, int, const char*, int);
using EspeakVoice = int (*)(const char*);
using EspeakPhonemes = const char* (*)(const void**, int, int);

} // namespace

struct KokoroTts::Impl {
    Ort::Env env{ ORT_LOGGING_LEVEL_ERROR, "os1e" };
    std::unique_ptr<Ort::Session> session;
    std::map<char32_t, int64_t> vocab;
    std::string voices; // voices-v1.0.bin: an uncompressed zip of .npy arrays
    std::map<std::string, std::vector<float>> styles;
    HMODULE espeak = nullptr;
    EspeakVoice set_voice = nullptr;
    EspeakPhonemes to_phonemes = nullptr;
    Ort::MemoryInfo memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    std::string out_name;
    std::vector<int64_t> tokens; // reused; Synthesize runs on one thread
    ~Impl() {
        if (espeak) FreeLibrary(espeak); // reference counted: another instance keeps it loaded
    }

    // 510 rows (one per token count) of 256 floats.
    const std::vector<float>* Style(const std::string& voice) {
        auto found = styles.find(voice);
        if (found != styles.end()) return &found->second;
        const std::string name = voice + ".npy";
        for (size_t p = voices.find(name); p != std::string::npos; p = voices.find(name, p + 1)) {
            if (p < 30 || voices.compare(p - 30, 4, "PK\x03\x04") != 0) continue; // local file header
            uint16_t extra = 0, header = 0;
            std::memcpy(&extra, &voices[p - 2], 2);
            const size_t npy = p + name.size() + extra;
            if (npy + 10 > voices.size()) return nullptr;
            std::memcpy(&header, &voices[npy + 8], 2);
            const size_t data = npy + 10 + header;
            std::vector<float> v(510 * 256);
            if (data + v.size() * 4 > voices.size()) return nullptr;
            std::memcpy(v.data(), &voices[data], v.size() * 4);
            return &(styles[voice] = std::move(v));
        }
        return nullptr;
    }
};

KokoroTts::KokoroTts() = default;
KokoroTts::~KokoroTts() = default;

bool KokoroTts::Load(std::string& error) {
    if (impl_) return true;
    Trace("TTS", "loading Kokoro");
    try {
        auto impl = std::make_unique<Impl>();
        impl->vocab = ParseVocab(ReadAll("models/tts/config.json"));
        impl->voices = ReadAll("models/tts/voices-v1.0.bin");
        if (impl->vocab.empty() || impl->voices.empty()) { error = "Kokoro config or voices missing."; return false; }

        impl->espeak = LoadLibraryW(L"libespeak-ng.dll");
        if (!impl->espeak) { error = "libespeak-ng.dll not found."; return false; }
        auto init = reinterpret_cast<EspeakInit>(GetProcAddress(impl->espeak, "espeak_Initialize"));
        impl->set_voice = reinterpret_cast<EspeakVoice>(GetProcAddress(impl->espeak, "espeak_SetVoiceByName"));
        impl->to_phonemes = reinterpret_cast<EspeakPhonemes>(GetProcAddress(impl->espeak, "espeak_TextToPhonemes"));
        // espeak-ng-data lives next to the executable.
        char exe[MAX_PATH]{};
        GetModuleFileNameA(nullptr, exe, MAX_PATH);
        std::string dir(exe);
        dir.resize(dir.find_last_of("\\/"));
        if (!init || !impl->set_voice || !impl->to_phonemes ||
            init(1 /*retrieval*/, 0, dir.c_str(), 0x8000 /*don't exit*/) <= 0) {
            error = "eSpeak-NG initialisation failed.";
            return false;
        }

        Ort::SessionOptions options;
        options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        impl->session = std::make_unique<Ort::Session>(impl->env, L"models/tts/kokoro-v1.0.onnx", options);
        Ort::AllocatorWithDefaultOptions allocator;
        impl->out_name = impl->session->GetOutputNameAllocated(0, allocator).get();
        impl_ = std::move(impl);
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

std::string KokoroTts::Phonemize(const std::string& text, bool british) {
    if (!impl_) return "";
    impl_->set_voice(british ? "en-gb" : "en-us");
    std::string out, clause;
    auto flush = [&](char punctuation) {
        const void* p = clause.c_str();
        while (p && !clause.empty()) {
            const char* ph = impl_->to_phonemes(&p, 1 /*UTF-8*/, 0x02 /*IPA*/);
            if (ph && *ph) {
                if (!out.empty() && out.back() != ' ') out += ' ';
                out += ph;
            }
        }
        clause.clear();
        if (punctuation && !out.empty()) out += punctuation;
    };
    // eSpeak drops punctuation, which Kokoro uses for prosody, so re-insert it.
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        const bool boundary = std::strchr(".,!?;:", c) && (i + 1 == text.size() || text[i + 1] == ' ');
        if (boundary) flush(c);
        else clause += c;
    }
    flush(0);
    return out;
}

std::vector<float> KokoroTts::Synthesize(const std::string& text, const std::string& voice, float speed) {
    std::vector<float> pcm;
    if (!impl_) return pcm;
    const std::vector<float>* style = impl_->Style(voice);
    if (!style) return pcm;

    const std::string phonemes = Phonemize(text, !voice.empty() && voice[0] == 'b');
    std::vector<int64_t>& tokens = impl_->tokens;
    tokens.assign(1, 0);
    for (size_t i = 0; i < phonemes.size() && tokens.size() < 510;) {
        auto it = impl_->vocab.find(NextCodepoint(phonemes, i));
        if (it != impl_->vocab.end()) tokens.push_back(it->second);
    }
    const size_t count = tokens.size() - 1;
    if (count == 0) return pcm;
    tokens.push_back(0);

    // The tensor only reads it.
    float* row = const_cast<float*>(style->data()) + (count - 1) * 256;
    float rate = (std::max)(0.5f, (std::min)(2.0f, speed));
    const int64_t token_shape[2] = { 1, static_cast<int64_t>(tokens.size()) };
    const int64_t style_shape[2] = { 1, 256 };
    const int64_t speed_shape[1] = { 1 };
    Ort::MemoryInfo& memory = impl_->memory;
    Ort::Value inputs[3] = {
        Ort::Value::CreateTensor<int64_t>(memory, tokens.data(), tokens.size(), token_shape, 2),
        Ort::Value::CreateTensor<float>(memory, row, 256, style_shape, 2),
        Ort::Value::CreateTensor<float>(memory, &rate, 1, speed_shape, 1),
    };
    const char* in_names[3] = { "tokens", "style", "speed" };
    const char* out_names[1] = { impl_->out_name.c_str() };
    auto result = impl_->session->Run(Ort::RunOptions{ nullptr }, in_names, inputs, 3, out_names, 1);
    const float* data = result[0].GetTensorData<float>();
    pcm.assign(data, data + result[0].GetTensorTypeAndShapeInfo().GetElementCount());
    return pcm;
}

SpeechEngine::SpeechEngine(WasapiAudioEngine& audio, std::function<bool()> output_probe)
    : output_probe_(std::move(output_probe)), audio_(audio) {
    wake_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    synth_worker_ = std::thread(&SpeechEngine::SynthProc, this);
    worker_ = std::thread(&SpeechEngine::WorkerProc, this);
    monitor_quit_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    monitor_ = std::thread(&SpeechEngine::MonitorProc, this);
}

SpeechEngine::~SpeechEngine() {
    quit_.store(true);
    Stop();
    cv_.notify_all();
    if (synth_worker_.joinable()) synth_worker_.join();
    if (worker_.joinable()) worker_.join();
    SetEvent(monitor_quit_);
    if (monitor_.joinable()) monitor_.join();
    CloseHandle(monitor_quit_);
    CloseHandle(wake_);
}

void SpeechEngine::Speak(const std::string& text, const std::string& voice, float speed, const std::wstring& device,
                         unsigned expected_generation) {
    // One job per sentence so playback starts early and stops promptly.
    std::lock_guard<std::mutex> lock(mutex_);
    if (expected_generation != 0 && expected_generation != generation_.load()) return;
    if (!busy_.load()) caption_.clear(); // a lingering sentence must not pass for the new reply
    spoken_.push_back(text);
    if (spoken_.size() > 3) spoken_.pop_front();
    std::string sentence;
    for (size_t i = 0; i < text.size(); ++i) {
        sentence += text[i];
        const bool end = std::strchr(".!?\n", text[i]) && (i + 1 == text.size() || text[i + 1] == ' ' || text[i] == '\n');
        if (end || (sentence.size() > 250 && text[i] == ' ') || i + 1 == text.size()) {
            jobs_.push_back({ sentence, voice, speed, device });
            sentence.clear();
        }
    }
    if (!jobs_.empty()) busy_.store(true);
    cv_.notify_all();
}

void SpeechEngine::Stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (busy_.load()) Trace("TTS", "stop (barge-in or cancel): " + std::to_string(jobs_.size() + ready_.size()) + " queued sentences dropped");
    generation_.fetch_add(1);
    jobs_.clear();
    ready_.clear();
    caption_.clear();
    busy_.store(false); // now, not when an in-flight synthesis finishes
    audio_.OutputRingBuffer().clear();
    SetEvent(wake_);
    cv_.notify_all();
}

std::string SpeechEngine::LastError() {
    std::lock_guard<std::mutex> lock(mutex_);
    return error_;
}

bool SpeechEngine::Silent() const {
    return no_output_.load() || audio_.GetOutputVolume() <= 0.001f;
}

bool SpeechEngine::IsSilentPacing() const {
    return busy_.load() && Silent();
}

std::string SpeechEngine::Caption() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (caption_until_ && GetTickCount64() > caption_until_) caption_.clear();
    return caption_;
}

std::deque<std::string> SpeechEngine::RecentSpoken() {
    std::lock_guard<std::mutex> lock(mutex_);
    return spoken_;
}

void SpeechEngine::SynthProc() {
    // Load the voice model now, so that the first reply does not wait for it. A failure is
    // reported by the first sentence, which tries again.
    try {
        std::string ignored;
        tts_.Load(ignored);
    } catch (const std::exception&) {
    }
    while (!quit_.load()) {
        Job job;
        unsigned generation = 0;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] {
                return quit_.load() || (!jobs_.empty() && ready_.size() < kMaxLookahead);
            });
            if (quit_.load()) break;
            job = std::move(jobs_.front());
            jobs_.pop_front();
            generation = generation_.load();
            synth_active_ = true;
        }
        // Silent reading needs no synthesis at all.
        const bool silent = Silent();
        std::string error;
        std::vector<float> pcm;
        const ULONGLONG began = GetTickCount64();
        if (!silent) {
            try {
                Trace("TTS", "synthesize voice " + job.voice + " speed " + std::to_string(job.speed) + ": " + job.text);
                if (tts_.Load(error)) pcm = tts_.Synthesize(job.text, job.voice, job.speed);
                Trace("TTS", "synthesis " + std::to_string(GetTickCount64() - began) + " ms, " + std::to_string(pcm.size()) +
                    " samples at " + std::to_string(KokoroTts::kSampleRate) + " Hz" + (error.empty() ? "" : ", error " + error));
            } catch (const std::exception& e) {
                error = e.what();
            }
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            synth_active_ = false;
            if (!silent) {
                Debug("AUDIO", "timing: synthesis " + std::to_string(GetTickCount64() - began) + " ms for " +
                    std::to_string(pcm.size() / (KokoroTts::kSampleRate / 1000)) + " ms of speech");
            }
            if (!error.empty()) {
                error_ = error;
                Debug("ERR", "speech: " + error);
            }
            if (!quit_.load() && generation == generation_.load()) {
                ready_.push_back({ std::move(job), std::move(pcm), silent, generation });
            }
            cv_.notify_all();
        }
    }
}

void SpeechEngine::WorkerProc() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    while (!quit_.load()) {
        PreparedJob prepared;
        {
            // Nothing more to say: let the device rest, but keep it initialised.
            bool idle = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                idle = jobs_.empty() && ready_.empty() && !synth_active_;
            }
            if (idle) PauseOutput();
            std::unique_lock<std::mutex> lock(mutex_);
            if (jobs_.empty() && ready_.empty() && !synth_active_) busy_.store(false);
            cv_.wait(lock, [this] {
                return quit_.load() || !ready_.empty() ||
                       (busy_.load() && jobs_.empty() && ready_.empty() && !synth_active_);
            });
            if (quit_.load()) break;
            if (ready_.empty()) continue;
            prepared = std::move(ready_.front());
            ready_.pop_front();
            if (prepared.generation != generation_.load()) {
                cv_.notify_all();
                continue; // cancelled while queued
            }
            caption_ = prepared.job.text;
            caption_until_ = 0;
            cv_.notify_all(); // free a lookahead slot for SynthProc
        }
        bool unheard = prepared.silent || !OutputPresent(); // it may have gone since synthesis
        if (!unheard && !prepared.pcm.empty()) {
            Play(prepared.pcm, prepared.job.device, prepared.generation);
            unheard = !OutputPresent();
        }
        // Not heard: leave the sentence up long enough to be read.
        if (unheard) {
            const ULONGLONG until = GetTickCount64() + ReadingMs(prepared.job.text.size());
            while (GetTickCount64() < until && prepared.generation == generation_.load() && !quit_.load()) Sleep(20);
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (prepared.generation == generation_.load()) caption_until_ = GetTickCount64() + 2500;
    }
    CloseOutput();
    CoUninitialize();
}

struct SpeechEngine::Output {
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    Microsoft::WRL::ComPtr<IAudioClient> client;
    Microsoft::WRL::ComPtr<IAudioRenderClient> render;
    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr); // the device wants more
    std::wstring requested, endpoint; // as asked for, and the device actually opened
    UINT32 capacity = 0;
    bool started = false;
    ~Output() {
        if (client && started) client->Stop();
        CloseHandle(ready);
    }
};

namespace {
Microsoft::WRL::ComPtr<IMMDevice> ResolveOutput(IMMDeviceEnumerator* enumerator, const std::wstring& id) {
    Microsoft::WRL::ComPtr<IMMDevice> device;
    if (id.empty() || id == L"default" || FAILED(enumerator->GetDevice(id.c_str(), &device))) {
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device))) return nullptr;
    }
    return device;
}

std::wstring EndpointId(IMMDevice* device) {
    LPWSTR id = nullptr;
    if (!device || FAILED(device->GetId(&id))) return L"";
    const std::wstring out = id;
    CoTaskMemFree(id);
    return out;
}
} // namespace

// Reuses the open stream unless another device was chosen or the default one changed.
bool SpeechEngine::OpenOutput(const std::wstring& device_id) {
    if (output_ && output_->requested == device_id &&
        EndpointId(ResolveOutput(output_->enumerator.Get(), device_id).Get()) == output_->endpoint) {
        return true;
    }
    CloseOutput();
    const ULONGLONG began = GetTickCount64();
    auto next = std::make_unique<Output>();
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&next->enumerator)))) {
        return false;
    }
    const auto device = ResolveOutput(next->enumerator.Get(), device_id);
    if (!device || FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &next->client))) return false;

    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    format.nChannels = 1;
    format.nSamplesPerSec = KokoroTts::kSampleRate;
    format.wBitsPerSample = 32;
    format.nBlockAlign = 4;
    format.nAvgBytesPerSec = KokoroTts::kSampleRate * 4;
    const DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY |
        AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
    if (FAILED(next->client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 1000000 /*100 ms*/, 0, &format, nullptr)) ||
        FAILED(next->client->SetEventHandle(next->ready)) || FAILED(next->client->GetBufferSize(&next->capacity)) ||
        FAILED(next->client->GetService(IID_PPV_ARGS(&next->render)))) {
        return false;
    }
    next->requested = device_id;
    next->endpoint = EndpointId(device.Get());
    output_ = std::move(next);
    opens_.fetch_add(1);
    Debug("AUDIO", "timing: output opened in " + std::to_string(GetTickCount64() - began) + " ms");
    return true;
}

void SpeechEngine::CloseOutput() { output_.reset(); }

bool SpeechEngine::OutputPresent() const {
    if (output_probe_) return output_probe_();
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    // When the lookup itself fails, playback reports the problem.
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) return true;
    return ResolveOutput(enumerator.Get(), L"default") != nullptr;
}

// Off the UI thread, since the audio service can be slow while devices change. A device has to be
// missing twice in a row, so a moment during a switch does not count.
void SpeechEngine::MonitorProc() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    int misses = 1; // at startup one look is enough
    do {
        misses = OutputPresent() ? 0 : misses + 1;
        const bool none = misses >= 2;
        if (no_output_.exchange(none) != none) {
            Debug("AUDIO", none ? "no output device: replies are captions only" : "output device available");
        }
    } while (WaitForSingleObject(monitor_quit_, 1000) == WAIT_TIMEOUT);
    CoUninitialize();
}

void SpeechEngine::PauseOutput() {
    if (!output_ || !output_->started) return;
    output_->started = false;
    if (FAILED(output_->client->Stop()) || FAILED(output_->client->Reset())) CloseOutput();
}

void SpeechEngine::Play(const std::vector<float>& pcm, const std::wstring& device_id, unsigned generation) {
    auto cancelled = [&] { return generation != generation_.load() || quit_.load(); };
    ResetEvent(wake_); // before the check, so a Stop() from here on is seen
    if (cancelled()) return;
    Trace("TTS", "playback start, " + std::to_string(pcm.size() / (KokoroTts::kSampleRate / 1000)) + " ms");
    auto& meter = audio_.OutputRingBuffer();
    size_t pos = 0;
    int failures = 0;
    ULONGLONG progress = GetTickCount64();
    OpenOutput(device_id);
    while (!cancelled()) {
        UINT32 padding = 0;
        bool ok = (output_ && output_->client ? true : OpenOutput(device_id)) &&
                  SUCCEEDED(output_->client->GetCurrentPadding(&padding));
        if (ok && pos >= pcm.size() && padding == 0) break;
        const UINT32 frames = ok ? static_cast<UINT32>(
            (std::min)(static_cast<size_t>(output_->capacity - padding), pcm.size() - pos)) : 0;
        if (frames) {
            BYTE* data = nullptr;
            ok = SUCCEEDED(output_->render->GetBuffer(frames, &data));
            if (ok) {
                const float volume = audio_.GetOutputVolume();
                float* out = reinterpret_cast<float*>(data);
                for (UINT32 i = 0; i < frames; ++i) out[i] = pcm[pos + i] * volume;
                meter.write(out, frames);
                ok = SUCCEEDED(output_->render->ReleaseBuffer(frames, 0));
                pos += frames;
                progress = GetTickCount64();
            }
        }
        if (ok && !output_->started) ok = output_->started = SUCCEEDED(output_->client->Start());
        if (ok && GetTickCount64() - progress > 2000) ok = false; // a stream that stopped moving
        if (!ok) { // unplugged or taken away: open again, a few times at most
            CloseOutput();
            if (++failures > 2) {
                std::lock_guard<std::mutex> lock(mutex_);
                error_ = "Could not open the output device.";
                Debug("ERR", "speech: " + error_);
                break;
            }
            progress = GetTickCount64();
            WaitForSingleObject(wake_, 100);
            continue;
        }
        const HANDLE events[2] = { wake_, output_->ready };
        WaitForMultipleObjects(2, events, FALSE, 100);
    }
    Trace("TTS", std::string(cancelled() ? "playback cancelled" : "playback end") + " at sample " + std::to_string(pos));
    if (cancelled()) PauseOutput(); // barge-in: whatever is still buffered is discarded
    const float silence[128]{};
    meter.clear();
    meter.write(silence, 128);
}

} // namespace os1e
