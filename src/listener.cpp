#include "log.h"
#include "listener.h"
#include "ambient.h"
#include <onnxruntime_cxx_api.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace os1e {

namespace {
constexpr size_t kFrame = 512;   // 32 ms at 16 kHz
constexpr size_t kContext = 64;  // Silero v5 wants the previous 64 samples prepended
constexpr int kFrameMs = 32;

std::string Wav16k(const std::vector<float>& pcm) {
    std::string w = "RIFF....WAVEfmt ";
    w.reserve(44 + pcm.size() * 2);
    auto put = [&](uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) w += static_cast<char>(v >> (8 * i)); };
    put(16, 4); put(1, 2); put(1, 2); put(16000, 4); put(32000, 4); put(2, 2); put(16, 2);
    w += "data";
    put(static_cast<uint32_t>(pcm.size() * 2), 4);
    for (float s : pcm) put(static_cast<uint16_t>(static_cast<int16_t>((std::max)(-1.0f, (std::min)(1.0f, s)) * 32767)), 2);
    const uint32_t riff = static_cast<uint32_t>(w.size() - 8);
    for (int i = 0; i < 4; ++i) w[4 + i] = static_cast<char>(riff >> (8 * i));
    return w;
}

// Trims, joins lines and drops non-speech markers such as [BLANK_AUDIO] or (music).
std::string Clean(const std::string& raw) {
    std::string out;
    int depth = 0;
    bool starred = false; // *cough* style markers
    for (char c : raw) {
        if (c == '*') starred = !starred;
        else if (starred) continue;
        else if (c == '[' || c == '(') ++depth;
        else if ((c == ']' || c == ')') && depth) --depth;
        else if (!depth) {
            const char d = (c == '\n' || c == '\r') ? ' ' : c;
            if (d != ' ' || (!out.empty() && out.back() != ' ')) out += d;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}
} // namespace

struct Listener::Vad {
    Ort::Env env{ ORT_LOGGING_LEVEL_ERROR, "vad" };
    std::unique_ptr<Ort::Session> session;
    std::vector<float> state = std::vector<float>(2 * 1 * 128, 0.0f);
    std::vector<float> input = std::vector<float>(kContext + kFrame, 0.0f);

    // The tensors are views of the buffers above and are made once; the buffers never move.
    Ort::MemoryInfo memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    int64_t rate = 16000;
    std::vector<Ort::Value> values;

    float Run(const std::vector<float>& frame) {
        std::copy(input.end() - kContext, input.end(), input.begin());
        std::copy(frame.begin(), frame.end(), input.begin() + kContext);
        if (values.empty()) {
            const int64_t in_shape[2] = { 1, static_cast<int64_t>(input.size()) };
            const int64_t state_shape[3] = { 2, 1, 128 };
            values.push_back(Ort::Value::CreateTensor<float>(memory, input.data(), input.size(), in_shape, 2));
            values.push_back(Ort::Value::CreateTensor<float>(memory, state.data(), state.size(), state_shape, 3));
            values.push_back(Ort::Value::CreateTensor<int64_t>(memory, &rate, 1, nullptr, 0));
        }
        const char* in_names[3] = { "input", "state", "sr" };
        const char* out_names[2] = { "output", "stateN" };
        auto out = session->Run(Ort::RunOptions{ nullptr }, in_names, values.data(), 3, out_names, 2);
        const float* next = out[1].GetTensorData<float>();
        std::copy(next, next + state.size(), state.begin());
        return out[0].GetTensorData<float>()[0];
    }
};

Listener::Listener() = default;
Listener::~Listener() { Stop(); }

void Listener::Start(Hooks hooks, float threshold, int trailing_silence_ms) {
    if (running_.load()) return;
    if (worker_.joinable()) worker_.join();
    std::lock_guard<std::mutex> feeding(feed_mutex_);
    hooks_ = std::move(hooks);
    Configure(threshold, trailing_silence_ms);
    // Restartable: a microphone can come and go.
    frame_.clear();
    segment_.clear();
    preroll_.clear();
    in_speech_ = false;
    voiced_run_ = playback_tail_ = 0;
    coupling_ = 0.0f;
    echo_rms_ = 0.0f;
    deaf_ = false;
    cooldown_left_ = 0;
    queue_.clear();
    try {
        auto vad = std::make_unique<Vad>();
        Ort::SessionOptions options;
        options.SetIntraOpNumThreads(1);
        vad->session = std::make_unique<Ort::Session>(vad->env, L"models/vad/silero_vad.onnx", options);
        vad_ = std::move(vad);
        Trace("VAD", "Silero VAD loaded, threshold " + std::to_string(threshold) + ", pause " + std::to_string(trailing_silence_ms) + " ms");
    } catch (const std::exception& e) {
        SetState("VAD failed to load");
        Log(e.what());
        return;
    }
    running_.store(true);
    worker_ = std::thread(&Listener::WorkerProc, this);
}

void Listener::Stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        running_.store(false);
    }
    { std::lock_guard<std::mutex> feeding(feed_mutex_); } // a Feed() in progress finishes first
    cv_.notify_all();
    whisper_.Kill(); // unblocks a pending health check or transcription
    if (worker_.joinable()) worker_.join();
    whisper_.Stop();
}

void Listener::Configure(float threshold, int trailing_silence_ms) {
    threshold_.store((std::max)(0.1f, (std::min)(0.9f, threshold)));
    silence_ms_.store((std::max)(100, trailing_silence_ms));
}

void Listener::SetBargeIn(bool on, int cooldown_ms) {
    cooldown_ms = (std::max)(0, (std::min)(10000, cooldown_ms));
    const bool changed = cooldown_ms_.exchange(cooldown_ms) != cooldown_ms;
    if (barge_in_.exchange(on) != on || changed) {
        Trace("VAD", std::string("barge_in=") + (on ? "1" : "0") + " post_tts_cooldown_ms=" + std::to_string(cooldown_ms));
    }
}

void Listener::ForgetSpeech() {
    in_speech_ = false;
    voiced_run_ = silent_frames_ = voiced_frames_ = playback_tail_ = 0;
    echo_rms_ = 0.0f;
    segment_.clear();
    preroll_.clear();
    std::fill(vad_->state.begin(), vad_->state.end(), 0.0f);
    std::fill(vad_->input.begin(), vad_->input.end(), 0.0f);
    std::lock_guard<std::mutex> lock(mutex_);
    status_.probability = 0.0f;
    if (status_.state == "hearing speech") status_.state = "listening";
}

Listener::Status Listener::GetStatus() {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

bool Listener::UserActive() {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_.state == "hearing speech" || status_.state == "transcribing";
}

void Listener::SetState(const char* state) {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state = state;
}

// Transcripts are personal data: only written to disk when OS1E_LOG is set.
void Listener::Log(const std::string& line) {
    Debug(line.rfind("speech ", 0) == 0 ? "VAD" : line.rfind("transcript", 0) == 0 || line.rfind("whisper", 0) == 0 ? "STT" : "ERR",
        line);
    static const bool to_disk = GetEnvironmentVariableA("OS1E_LOG", nullptr, 0) != 0;
    if (!to_disk) return;
    FILE* f = nullptr;
    if (!fopen_s(&f, ".cache/listener.log", "a") && f) {
        fprintf(f, "%s\n", line.c_str());
        fclose(f);
    }
}

void Listener::Feed(const float* samples, size_t count) {
    if (!running_.load()) return;
    std::lock_guard<std::mutex> feeding(feed_mutex_);
    if (!running_.load()) return;
    if (!count) { // capture closed: forget what was being collected
        // Words already handed to Whisper stay "transcribing".
        ForgetSpeech();
        frame_.clear();
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        frame_.push_back(samples[i]);
        if (frame_.size() == kFrame) {
            try { ProcessFrame(); } catch (const std::exception& e) { Log(e.what()); }
            frame_.clear();
        }
    }
}

void Listener::ProcessFrame() {
    const bool speaking = hooks_.is_speaking && hooks_.is_speaking();
    // Half duplex (no voice barge-in): while OS1E speaks, and for a cooldown afterwards while the
    // speakers and the room ring out, frames are dropped before the VAD ever sees them.
    if (!barge_in_.load()) {
        if (speaking) cooldown_left_ = (cooldown_ms_.load() + kFrameMs - 1) / kFrameMs;
        if (speaking || cooldown_left_ > 0) {
            if (!speaking) --cooldown_left_;
            if (!deaf_) {
                deaf_ = true;
                ForgetSpeech();
                Trace("VAD", "playback started: microphone ignored (voice barge-in is disabled)");
            }
            return;
        }
    }
    if (deaf_) {
        deaf_ = false;
        cooldown_left_ = 0;
        ForgetSpeech();
        Trace("VAD", "microphone heard again after the playback cooldown");
    }

    const float p = vad_->Run(frame_);
    float energy = 0.0f;
    for (float s : frame_) energy += s * s;
    const float mic = std::sqrt(energy / kFrame);

    // Echo gate. There is no echo canceller yet, so while the assistant talks, the user
    // must be clearly louder than the leakage learned from the speakers.
    if (speaking) playback_tail_ = 400 / kFrameMs;
    else if (playback_tail_) --playback_tail_;
    const bool playing = playback_tail_ > 0;
    const float threshold = threshold_.load();
    // Loud music raises the bar for starting speech, so it does not duck itself.
    const float music = !in_speech_ && hooks_.music_rms ? hooks_.music_rms() : 0.0f;
    const bool cancelled = hooks_.echo_cancelled && hooks_.echo_cancelled();
    const float boost = (std::min)(0.3f, music * (cancelled ? 1.0f : 2.0f));
    bool voiced = p >= (in_speech_ ? threshold - 0.15f : (std::min)(0.9f, threshold + boost));
    if (playing && !in_speech_) {
        const float out = hooks_.output_rms ? hooks_.output_rms() : 0.0f;
        echo_rms_ = (std::max)(out, echo_rms_ * 0.85f); // covers speaker-to-mic delay
        // Learn speaker-to-mic leakage only during active playback when VAD sees no speech,
        // using a clamped EMA so brief pauses or user speech onset never latch coupling_ high.
        if (out > 0.02f && p < threshold && echo_rms_ > 0.01f) {
            const float ratio = (std::min)(cancelled ? 0.25f : 0.8f, mic / echo_rms_);
            coupling_ = coupling_ == 0.0f ? ratio : coupling_ * 0.92f + ratio * 0.08f;
        }
        const float margin = cancelled ? 1.35f : 1.6f;
        const float floor_rms = cancelled ? 0.008f : 0.012f;
        const bool loud = mic > coupling_ * echo_rms_ * margin + floor_rms;
        voiced = p >= (std::max)(threshold, cancelled ? 0.55f : 0.65f) && loud;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_.probability = p;
    }

    if (!in_speech_) {
        preroll_.insert(preroll_.end(), frame_.begin(), frame_.end());
        while (preroll_.size() > 16000 * 4 / 10) preroll_.pop_front();
        voiced_run_ = voiced ? voiced_run_ + 1 : 0;
        // Speech heard over playback but held back by the echo gate: at most one line a second.
        if (Tracing() && playing && !voiced && p >= threshold) {
            static ULONGLONG last = 0;
            if (GetTickCount64() - last >= 1000) {
                last = GetTickCount64();
                Trace("VAD", "barge-in suppressed (echo gate): probability " + std::to_string(p) + " mic rms " +
                    std::to_string(mic) + " needed " + std::to_string(coupling_ * echo_rms_ * (cancelled ? 1.35f : 1.6f) +
                    (cancelled ? 0.008f : 0.012f)) + " echo cancelled " + std::to_string(cancelled));
            }
        }
        // Interrupting needs a slightly longer run (~160 ms) than starting from silence (~96 ms).
        if (voiced_run_ >= (playing ? 5 : 3)) {
            in_speech_ = true;
            segment_.assign(preroll_.begin(), preroll_.end());
            voiced_frames_ = voiced_run_;
            silent_frames_ = 0;
            if (playing && hooks_.barge_in) {
                hooks_.barge_in();
                playback_tail_ = 0;
                echo_rms_ = 0.0f;
                std::lock_guard<std::mutex> lock(mutex_);
                ++status_.barge_ins;
            }
            if (Tracing()) {
                Trace("VAD", "speech start: probability " + std::to_string(p) + " rms " + std::to_string(mic) +
                    " threshold " + std::to_string(threshold) + " is_speaking " + std::to_string(playing) +
                    (playing ? (hooks_.barge_in ? ", barge-in triggered" : ", barge-in unavailable") : ""));
            }
            SetState("hearing speech");
            Log("speech start" + std::string(playing ? " (barge-in)" : ""));
        }
        return;
    }

    segment_.insert(segment_.end(), frame_.begin(), frame_.end());
    if (voiced) { ++voiced_frames_; silent_frames_ = 0; }
    else ++silent_frames_;
    if (silent_frames_ * kFrameMs >= silence_ms_.load() || segment_.size() > 16000 * 25) {
        in_speech_ = false;
        voiced_run_ = 0;
        preroll_.clear();
        const int span_ms = static_cast<int>(segment_.size() / 16) - silent_frames_ * kFrameMs;
        const bool keep = KeepSegment(voiced_frames_ * kFrameMs, span_ms);
        Trace("VAD", "speech end: segment " + std::to_string(segment_.size() / 16) + " ms, voiced " +
            std::to_string(voiced_frames_ * kFrameMs) + " ms, " +
            (keep ? "sent to Whisper" : "discarded: too little voice"));
        if (keep) {
            std::lock_guard<std::mutex> lock(mutex_);
            queue_.push_back(std::move(segment_));
            while (queue_.size() > 6) queue_.pop_front(); // a stalled Whisper: keep the newest
            ++status_.segments;
            status_.state = "transcribing";
            cv_.notify_all();
        } else {
            SetState("listening");
        }
        segment_.clear();
        Log("speech end");
    }
}

// A partial file stays and is resumed at the next start.
bool Listener::FetchModel() {
    if (GetFileAttributesW(kWhisperModel) != INVALID_FILE_ATTRIBUTES) return true;
    constexpr unsigned long long kSize = 574041195;
    const wchar_t* part = L".cache\\models\\whisper-app.part";
    auto part_size = [part]() -> unsigned long long {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        return GetFileAttributesExW(part, GetFileExInfoStandard, &data)
            ? (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow : 0;
    };
    for (const wchar_t* folder : { L".cache", L".cache\\models", L"models", L"models\\whisper" }) {
        CreateDirectoryW(folder, nullptr);
    }
    std::wstring command = L"curl.exe -L --fail -s -C - --retry 3 --retry-delay 2 -o " + std::wstring(part) +
        L" https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo-q5_0.bin";
    if (part_size() == kSize) return MoveFileExW(part, kWhisperModel, MOVEFILE_REPLACE_EXISTING) != 0;
    if (part_size() > kSize) DeleteFileW(part);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, &command[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) {
        Log("whisper model download could not start");
        return false;
    }
    // curl must not outlive the app, or two of them could write the same file.
    const HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job && SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        AssignProcessToJobObject(job, pi.hProcess);
    }
    ResumeThread(pi.hThread);
    while (running_.load() && WaitForSingleObject(pi.hProcess, 500) == WAIT_TIMEOUT) {
        const unsigned long long size = part_size();
        std::lock_guard<std::mutex> lock(mutex_);
        status_.state = "downloading speech model: " + std::to_string(size / 1000000) + " of 574 MB";
    }
    DWORD code = 1;
    if (!running_.load()) TerminateProcess(pi.hProcess, 1);
    else GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (job) CloseHandle(job);
    const bool ok = code == 0 && part_size() == kSize && MoveFileExW(part, kWhisperModel, MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok && running_.load()) Log("whisper model download failed, curl exit " + std::to_string(code));
    return ok;
}

void Listener::WorkerProc() {
    std::string response;
    bool ready = false;
    bool fetched = FetchModel();
    while (!fetched && running_.load()) { // for instance no internet at the first start
        SetState("speech model download failed, retrying: check the internet");
        for (int i = 0; i < 300 && running_.load(); ++i) Sleep(100);
        if (running_.load()) fetched = FetchModel();
    }
    if (fetched) {
        SetState("loading Whisper");
        Trace("STT", "model: " + Ascii(kWhisperArgs));
        ready = whisper_.StartAndWait(L"bin\\whisper\\Release\\whisper-server.exe", kWhisperArgs,
            L".cache\\whisper-server.log", L"/", 120000, [this] { return !running_.load(); });
    }
    SetState(ready ? "listening" : "Whisper failed (see .cache/whisper-server.log)");
    Log(ready ? "whisper ready" : "whisper failed");

    while (running_.load()) {
        std::vector<float> pcm;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] { return !running_.load() || !queue_.empty(); });
            if (!running_.load()) break;
            pcm = std::move(queue_.front());
            queue_.pop_front();
        }
        const std::string boundary = "----os1e";
        const std::string body = "--" + boundary + "\r\nContent-Disposition: form-data; name=\"file\"; "
            "filename=\"speech.wav\"\r\nContent-Type: audio/wav\r\n\r\n" + Wav16k(pcm) +
            "\r\n--" + boundary + "\r\nContent-Disposition: form-data; name=\"response_format\"\r\n\r\ntext\r\n--" +
            boundary + "\r\nContent-Disposition: form-data; name=\"temperature\"\r\n\r\n0\r\n--" +
            // No retries at higher temperatures: they can double the time on unclear speech.
            boundary + "\r\nContent-Disposition: form-data; name=\"temperature_inc\"\r\n\r\n0\r\n--" +
            boundary + "--\r\n";
        Trace("STT", "request POST /inference: " + std::to_string(pcm.size() / 16) + " ms, 16000 Hz mono, response_format=text");
        const auto start = std::chrono::steady_clock::now();
        const int code = whisper_.Request(L"POST", L"/inference", "multipart/form-data; boundary=" + boundary,
            body, response);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        std::string text = code == 200 ? Clean(response) : "";
        if (!HasWords(text)) text.clear();
        Trace("STT", "HTTP " + std::to_string(code) + " in " + std::to_string(ms) + " ms, raw: " + response + " | filtered: " + text);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!text.empty()) {
                status_.transcript = text;
                status_.recent.push_back(text);
                if (status_.recent.size() > 3) status_.recent.pop_front();
            }
            status_.stt_ms = ms;
            Debug("STT", "timing: transcription " + std::to_string(ms) + " ms for " +
                std::to_string(pcm.size() / 16) + " ms of audio");
        }
        // Still "transcribing" here, so a held reply waits until these words have been handed over.
        if (!text.empty() && hooks_.heard && running_.load()) hooks_.heard(text);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            // A newer utterance may already be in progress; leave its state alone.
            if (status_.state != "hearing speech") {
                status_.state = !queue_.empty() ? "transcribing" : code == 200 ? "listening" : "transcription failed";
            }
        }
        // A transcript that is only a tag never reaches the language model.
        const std::string sound = text.empty() && code == 200 ? NonSpeech(response) : "";
        if (!sound.empty() && hooks_.sound && running_.load()) hooks_.sound(sound);
        Log("transcript (" + std::to_string(ms) + " ms, HTTP " + std::to_string(code) + "): " + text);
    }
}

} // namespace os1e
