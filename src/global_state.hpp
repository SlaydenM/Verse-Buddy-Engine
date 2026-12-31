#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

class GlobalState {
public:
    struct PhoneticKey {
        std::string word;
        std::string primary;
        std::string secondary;

        bool operator==(const PhoneticKey& other) const {
            return (!primary.empty() && !other.primary.empty() && primary == other.primary)
                || (!secondary.empty() && !other.secondary.empty() && secondary == other.secondary)
                || (!primary.empty() && !other.secondary.empty() && primary == other.secondary)
                || (!secondary.empty() && !other.primary.empty() && secondary == other.primary);
        }
        bool operator!=(const PhoneticKey& other) const { return !(*this == other); }
    };

    struct Segment {
        std::vector<std::string> words;
        std::vector<std::string> spacing;
        std::vector<char> matches;
        std::vector<bool> order;

        bool operator==(const Segment& other) const {
            return words == other.words &&
                   spacing == other.spacing &&
                   matches == other.matches &&
                   order == other.order;
        }
        bool operator!=(const Segment& other) const { return !(*this == other); }
    };

    struct Prompt : public Segment {
        int start_idx = 0;
        std::vector<char> diff_matches;
        std::vector<bool> diff_order;
        std::vector<PhoneticKey> phonetic_keys;
        std::int64_t timestamp = 0; // Unix epoch timestamp in milliseconds
        std::string status;
        std::string question_type;
        bool is_final = false;

        bool operator==(const Prompt& other) const {
            return Segment::operator==(other) &&
                   start_idx == other.start_idx &&
                   diff_matches == other.diff_matches &&
                   diff_order == other.diff_order &&
                   phonetic_keys == other.phonetic_keys &&
                   timestamp == other.timestamp &&
                   status == other.status &&
                   question_type == other.question_type &&
                   is_final == other.is_final;
        }
        bool operator!=(const Prompt& other) const { return !(*this == other); }
    };

    struct DialogueResponse {
        std::string question;
        std::string response;
        std::string timestamp;

        bool operator==(const DialogueResponse& other) const {
            return question == other.question &&
                   response == other.response &&
                   timestamp == other.timestamp;
        }
        bool operator!=(const DialogueResponse& other) const { return !(*this == other); }
    };

    struct HistoricalContext {
        std::string book;
        std::string passage;
        std::vector<std::string> verses;

        bool operator==(const HistoricalContext& other) const {
            return book == other.book &&
                   passage == other.passage &&
                   verses == other.verses;
        }
        bool operator!=(const HistoricalContext& other) const { return !(*this == other); }
    };

    struct Diagnostics {
        float mastery = 0.0f;
        float fluency = 0.0f;
        float accuracy = 0.0f;
        float proficiency = 0.0f;
        std::vector<float> challenge_scores;

        bool operator==(const Diagnostics& other) const {
            return mastery == other.mastery &&
                   fluency == other.fluency &&
                   accuracy == other.accuracy &&
                   proficiency == other.proficiency &&
                   challenge_scores == other.challenge_scores;
        }
        bool operator!=(const Diagnostics& other) const { return !(*this == other); }
    };

    struct Data {
        Segment passage;
        std::vector<Segment> settled_prompts;
        std::vector<Prompt> unsettled_prompts;
        std::vector<DialogueResponse> dialogue_responses;
        int cursor = 0;
        HistoricalContext historical_context;
        std::vector<Diagnostics> verse_diagnostics;
    };

    enum class Field {
        Passage,
        SettledPrompts,
        UnsettledPrompts,
        DialogueResponses,
        Cursor,
        HistoricalContext,
        VerseDiagnostics,
        Multiple
    };

    using ListenerId = std::uint64_t;
    using Listener = std::function<void(Field, const Data&)>;
    using DiffListener = std::function<void(const std::string& diffJson)>;

    static GlobalState& instance();

    GlobalState(const GlobalState&) = delete;
    GlobalState& operator=(const GlobalState&) = delete;
    GlobalState(GlobalState&&) = delete;
    GlobalState& operator=(GlobalState&&) = delete;

    // --- Listeners ---

    ListenerId subscribe(Listener callback);
    ListenerId subscribe(Field field, Listener callback);
    void unsubscribe(ListenerId id);

    // Receives pre-serialized client-facing JSON containing ONLY changed frontend attributes
    ListenerId subscribeDiff(DiffListener callback);
    void unsubscribeDiff(ListenerId id);

    // --- Getters ---

    Segment getPassage() const;
    std::vector<Segment> getSettledPrompts() const;
    std::vector<Prompt> getUnsettledPrompts() const;
    std::vector<DialogueResponse> getDialogueResponses() const;
    int getCursor() const;
    HistoricalContext getHistoricalContext() const;
    std::vector<Diagnostics> getVerseDiagnostics() const;
    Diagnostics getVerseDiagnosticsAt(std::size_t verse_idx) const;
    Data snapshot() const;

    // --- Top-Level Setters & Prompt Lifecycle ---

    void setPassage(Segment value);
    void setSettledPrompts(std::vector<Segment> value);
    void setUnsettledPrompts(std::vector<Prompt> value);
    void updateUnsettledPrompts(std::vector<Prompt> value);
    void movePrompts();
    void setCursor(int value);

    // Whole-object setters (no individual attribute setters for DialogueResponse / HistoricalContext / PhoneticKey)
    void setDialogueResponses(std::vector<DialogueResponse> value);
    void appendDialogueResponse(DialogueResponse entry);
    void setHistoricalContext(HistoricalContext value);
    void setVerseDiagnostics(std::vector<Diagnostics> value);

    // --- Individual Attribute Setters: Passage ---

    void setPassageWords(std::vector<std::string> value);
    void setPassageSpacing(std::vector<std::string> value);
    void setPassageMatches(std::vector<char> value);
    void setPassageOrder(std::vector<bool> value);

    // --- Individual Attribute Setters: Settled Prompts (per index) ---

    void setSettledPromptWords(std::size_t prompt_idx, std::vector<std::string> value);
    void setSettledPromptSpacing(std::size_t prompt_idx, std::vector<std::string> value);
    void setSettledPromptMatches(std::size_t prompt_idx, std::vector<char> value);
    void setSettledPromptOrder(std::size_t prompt_idx, std::vector<bool> value);

    // --- Individual Attribute Setters: Unsettled Prompts (per index) ---

    void setUnsettledPromptWords(std::size_t prompt_idx, std::vector<std::string> value);
    void setUnsettledPromptSpacing(std::size_t prompt_idx, std::vector<std::string> value);
    void setUnsettledPromptMatches(std::size_t prompt_idx, std::vector<char> value);
    void setUnsettledPromptOrder(std::size_t prompt_idx, std::vector<bool> value);
    void setUnsettledPromptStartIdx(std::size_t prompt_idx, int value);
    void setUnsettledPromptDiffMatches(std::size_t prompt_idx, std::vector<char> value);
    void setUnsettledPromptDiffOrder(std::size_t prompt_idx, std::vector<bool> value);
    void setUnsettledPromptPhoneticKeys(std::size_t prompt_idx, std::vector<PhoneticKey> value);
    void setUnsettledPromptTimestamp(std::size_t prompt_idx, std::int64_t value);
    void setUnsettledPromptStatus(std::size_t prompt_idx, std::string value);
    void setUnsettledPromptQuestionType(std::size_t prompt_idx, std::string value);
    void setUnsettledPromptIsFinal(std::size_t prompt_idx, bool value);

    // --- Individual Attribute Setters: Diagnostics (per verse index) ---

    void setVerseMastery(std::size_t verse_idx, float value);
    void setVerseFluency(std::size_t verse_idx, float value);
    void setVerseAccuracy(std::size_t verse_idx, float value);
    void setVerseProficiency(std::size_t verse_idx, float value);
    void setVerseChallengeScores(std::size_t verse_idx, std::vector<float> value);

    // --- Lifecycle & Client-Facing JSON Serialization ---

    // Loads state sent from frontend on 'connect' (notify=false avoids echoing it back)
    void loadFromJson(const nlohmann::json& stateObj, bool notify = false);

    // Resets all fields to defaults and notifies listeners of any changed fields
    void reset();

    static std::string serializeDiffJson(const Data& prev, const Data& curr);
    static std::string serializeFullJson(const Data& data);
    static const char* fieldToString(Field field);

    // --- Atomic Multi-Field Operations ---

    template <typename Func>
    auto withReadLock(Func&& func) const {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        return func(static_cast<const Data&>(data_));
    }

    template <typename Func>
    auto withWriteLock(Func&& func, Field changedField = Field::Multiple) {
        Data curr;
        std::string diffJson;
        if constexpr (std::is_void_v<std::invoke_result_t<Func, Data&>>) {
            {
                std::unique_lock<std::shared_mutex> lock(mutex_);
                Data prev = data_;
                func(data_);
                curr = data_;
                diffJson = serializeDiffJson(prev, curr);
            }
            notifyAll(changedField, curr, diffJson);
        } else {
            auto result = [&]() {
                std::unique_lock<std::shared_mutex> lock(mutex_);
                Data prev = data_;
                auto res = func(data_);
                curr = data_;
                diffJson = serializeDiffJson(prev, curr);
                return res;
            }();
            notifyAll(changedField, curr, diffJson);
            return result;
        }
    }

private:
    struct ListenerEntry {
        Field filter = Field::Multiple;
        bool matchAll = true;
        Listener callback;
    };

    GlobalState() = default;

    static Segment& ensureSettledPrompt(Data& d, std::size_t prompt_idx);
    static Prompt& ensureUnsettledPrompt(Data& d, std::size_t prompt_idx);
    static Diagnostics& ensureVerseDiagnostics(Data& d, std::size_t verse_idx);
    void notifyAll(Field changedField, const Data& snapshot, const std::string& diffJson);

    mutable std::shared_mutex mutex_;
    Data data_;

    std::mutex listenersMutex_;
    std::unordered_map<ListenerId, ListenerEntry> listeners_;
    std::unordered_map<ListenerId, DiffListener> diffListeners_;
    ListenerId nextListenerId_ = 1;
};

namespace GlobalStateTest {
    void incrementCursor(int delta = 1);
    char appendRandomMatch();
    float incrementMastery(std::size_t verse_idx, float delta = 0.1f);
    float appendRandomChallengeScore(std::size_t verse_idx, float minScore = 0.0f, float maxScore = 100.0f);
    void loadSamplePassage();
    void resetState();
    void runMultithreadedStressTest(int numThreads = 4, int iterationsPerThread = 25);
}
