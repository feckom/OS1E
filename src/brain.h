#pragma once

#include "expressive.h"
#include "db.h"
#include "server_process.h"
#include "tools.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace os1e {

// Qwen3 on a managed llama-server, with working, session and long-term memory.
class Brain {
public:
    struct Status {
        std::string state = "starting";
        std::deque<std::string> replies; // last 3, newest last
        std::deque<std::string> tools;   // last 3 tool calls
        std::string vision_source;       // file | camera | screen
        long long first_sentence_ms = 0;
        int turns = 0, memory_facts = 0;
    };

    // Hard budget for the recap on exit, so closing never hangs.
    static constexpr int kExitBudgetMs = 4000;

    explicit Brain(Database& db) : db_(db), tools_(db) {}
    ~Brain() { Shutdown(); }

    void Start(std::function<void(const std::string&)> speak);
    // Summarizes the current session (within kExitBudgetMs), then kills the server.
    void Shutdown();
    // Returns the turn number, counting up from 1.
    unsigned long long Submit(const std::string& utterance, const std::wstring& image = L"");
    // The user went on talking before any of the reply was heard: the unanswered request and
    // `more` become one. `merged` is false (a plain Submit) if that turn already did something.
    unsigned long long Continue(const std::string& more, bool& merged);
    unsigned long long AnsweringTurn() const { return answering_.load(); }
    unsigned ActiveGeneration() const { return generation_.load(); }
    void Interrupt(); // barge-in: abandon the reply being generated and abort active HTTP stream
    bool IsBusy() const { return busy_.load(); }
    // Tool that a plainly worded request (lower case) requires, or nullptr.
    static const char* RequiredTool(const std::string& said);
    static bool Mentions(const std::string& said, const char* phrase); // whole words only
    static bool IsLookupPromise(const std::string& text);
    BuiltinTools& Tools() { return tools_; } // for hooks set before Start()
    // Optional offline test hook: replaces llama-server streaming when set.
    std::function<int(const std::string& body, const std::function<bool(const std::string&)>& on_line)> mock_stream;
    // While quiet, nothing is said unprompted; ends early when the user speaks or types again.
    int QuietSeconds() const {
        const unsigned long long now = GetTickCount64(), until = quiet_until_.load();
        return until > now ? static_cast<int>((until - now + 999) / 1000) : 0;
    }
    bool IsReady() const { return ready_.load(); }
    Status GetStatus();

    // Insert or update a durable fact (the memory_upsert_fact tool will use this too).
    void UpsertFact(const std::string& key, const std::string& value, double confidence);

    static std::string CleanForSpeech(const std::string& text);

private:
    struct Turn {
        std::string role, text;
        long long episode = 0;
        std::string raw; // prebuilt JSON messages (tool calls and their results)
    };
    using Deadline = std::chrono::steady_clock::time_point;

    void WorkerProc();
    void Respond(std::string utterance, const std::wstring& image);
    bool HandleForget(const std::string& utterance);
    bool HandleCommand(const std::string& utterance); // note, reminder, quiet, theme, shuffle
    bool HandleConfirmation(const std::string& utterance);
    void ForgetLast();
    void ForgetTopic(const std::string& topic);
    std::string SystemPrompt(const std::string& utterance, std::string& context);
    long long SaveEpisode(const std::string& role, const std::string& text);
    void Say(const std::string& sentence, unsigned generation);
    // The running turn is about to change something; false if it was abandoned meanwhile.
    bool Commit(unsigned generation);
    void DiscardUnheard(); // worker: removes the exchange that a merged request replaces
    bool Complete(const std::string& system, const std::string& user, Deadline deadline, std::string& out);
    void Summarize(const std::string& session_id, Deadline deadline);
    void SummarizePending();
    void FinishSession(Deadline deadline);
    void SetState(const char* state);
    bool KnowsUserName();
    void LearnName(const std::string& utterance);

    Database& db_;
    BuiltinTools tools_;
    ServerProcess llama_;
    std::function<void(const std::string&)> speak_;
    std::deque<Turn> history_;
    unsigned seen_purge_ = 0;
    unsigned next_call_id_ = 0; // for tool calls the model sent without an id
    bool session_used_ = false;
    bool asked_name_ = false, awaiting_name_ = false; // once per run
    long long intro_episode_ = 0; // worker: the turn whose reply asked for the name
    ExpressiveSpeech expressive_;                     // worker thread only
public:
    int progress_after_ms = 3000; // a slower tool gets one short spoken status (tests shorten it)
private:
    // A deletion waiting for "yes". Anything else, or no answer in time, keeps the data.
    enum class Pending { None, Last, Topic };
    Pending pending_ = Pending::None;
    std::string pending_topic_;
    std::chrono::steady_clock::time_point pending_until_;
    std::chrono::steady_clock::time_point last_activity_, last_prune_;

    std::mutex mutex_;
    std::condition_variable cv_;
    struct Request {
        std::string text;
        std::wstring image;
        unsigned long long turn;
        bool replaces = false;
    };
    std::deque<Request> inbox_;
    std::string open_text_;           // under mutex_: the request that may still be continued
    long long open_episode_ = 0;      // worker: where its exchange starts
    Status status_;
    Deadline exit_deadline_{};
    bool finished_ = false;
    std::atomic<unsigned long long> quiet_until_{ 0 };
    unsigned long long submitted_ = 0; // under mutex_
    std::atomic<unsigned long long> answering_{ 0 };
    std::atomic<unsigned> generation_{ 0 };
    std::atomic<bool> quit_{ false }, busy_{ false }, ready_{ false };
    std::thread worker_;
};

} // namespace os1e
