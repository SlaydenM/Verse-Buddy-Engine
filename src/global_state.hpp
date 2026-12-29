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
    static constexpr std::size_t kMaxPrompts = 5;

    struct PhoneticKey {
        std::string word;
        std::string primary;
        std::string secondary;

        bool operator==(const PhoneticKey& other) const {
            return ( !primary.empty() && !other.primary.empty() && primary == other.primary)
                || ( !secondary.empty() && !other.secondary.empty() && secondary == other.secondary)
                || ( !primary.empty() && !other.secondary.empty() && primary == other.secondary)
                || ( !secondary.empty() && !other.primary.empty() && secondary == other.primary);
        }
        bool operator!=(const PhoneticKey& other) const { return !(*this == other); }
    };

    struct Segment {
        std::string text;
        std::vector<std::string> words;
        std::vector<std::string> spacing;
        std::vector<char> matches;
        std::vector<bool> order;
        std::vector<PhoneticKey> phoneticKeys;
        int start_idx = 0;
        int end_idx = 0;
        bool is_settled = false;

        bool operator==(const Segment& other) const {
            return text == other.text &&
                   words == other.words &&
                   spacing == other.spacing &&
                   matches == other.matches &&
                   order == other.order &&
                   phoneticKeys == other.phoneticKeys &&
                   start_idx == other.start_idx &&
                   end_idx == other.end_idx &&
                   is_settled == other.is_settled;
        }
        bool operator!=(const Segment& other) const { return !(*this == other); }
    };

    struct DialogueResponse {
        std::string prompt;
        std::string response;
        std::string timestamp;

        bool operator==(const DialogueResponse& other) const {
            return prompt == other.prompt &&
                   response == other.response &&
                   timestamp == other.timestamp;
        }
        bool operator!=(const DialogueResponse& other) const { return !(*this == other); }
    };

    struct Data {
        Segment passage;
        std::vector<Segment> prompts;
        int cursorA = 0;
        int cursorB = 0;
        std::vector<DialogueResponse> dialogueResponses;
        std::vector<float> challengeScores;
        float mastery = 0.0f;
        std::string historicalContext;
    };

    enum class Field {
        Passage,
        Prompts,
        CursorA,
        CursorB,
        DialogueResponses,
        ChallengeScores,
        Mastery,
        HistoricalContext,
        Multiple
    };

    enum class SegmentTarget {
        Passage,
        Prompt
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

    // Receives pre-serialized JSON containing ONLY attributes changed by each mutation
    ListenerId subscribeDiff(DiffListener callback);
    void unsubscribeDiff(ListenerId id);

    // --- Getters ---

    Segment getPassage() const;
    std::vector<Segment> getPrompts() const;
    int getCursorA() const;
    int getCursorB() const;
    std::vector<DialogueResponse> getDialogueResponses() const;
    std::vector<float> getChallengeScores() const;
    float getMastery() const;
    std::string getHistoricalContext() const;
    Data snapshot() const;

    // --- Setters ---

    void setPassage(Segment value);
    void setPrompts(std::vector<Segment> value);
    void appendPrompt(Segment entry);
    void setSegmentText(SegmentTarget target, std::string value);
    void setSegmentWords(SegmentTarget target, std::vector<std::string> value);
    void setSegmentSpacing(SegmentTarget target, std::vector<std::string> value);
    void setSegmentMatches(SegmentTarget target, std::vector<char> value);
    void setSegmentOrder(SegmentTarget target, std::vector<bool> value);
    void setSegmentPhoneticKeys(SegmentTarget target, std::vector<PhoneticKey> value);
    void setSegmentStartIdx(SegmentTarget target, int value);
    void setSegmentEndIdx(SegmentTarget target, int value);
    void setSegmentIsSettled(SegmentTarget target, bool value);
    void setCursorA(int value);
    void setCursorB(int value);
    void setDialogueResponses(std::vector<DialogueResponse> value);
    void appendDialogueResponse(DialogueResponse entry);
    void setChallengeScores(std::vector<float> value);
    void setMastery(float value);
    void setHistoricalContext(std::string value);

    // --- Lifecycle & JSON Serialization ---

    // Loads full state sent from frontend on 'connect' (notify=false avoids echoing it back)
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
                enforcePromptLimit(data_);
                curr = data_;
                diffJson = serializeDiffJson(prev, curr);
            }
            notifyAll(changedField, curr, diffJson);
        } else {
            auto result = [&]() {
                std::unique_lock<std::shared_mutex> lock(mutex_);
                Data prev = data_;
                auto res = func(data_);
                enforcePromptLimit(data_);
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

    static void enforcePromptLimit(Data& d);
    void notifyAll(Field changedField, const Data& snapshot, const std::string& diffJson);

    mutable std::shared_mutex mutex_;
    Data data_;

    std::mutex listenersMutex_;
    std::unordered_map<ListenerId, ListenerEntry> listeners_;
    std::unordered_map<ListenerId, DiffListener> diffListeners_;
    ListenerId nextListenerId_ = 1;
};

namespace GlobalStateTest {
    void incrementCursorA(int delta = 1);
    void incrementCursorB(int delta = 1);
    char appendRandomMatch();
    float incrementMastery(float delta = 0.1f);
    float appendRandomChallengeScore(float minScore = 0.0f, float maxScore = 100.0f);
    void loadSamplePassage();
    void resetState();
    void runMultithreadedStressTest(int numThreads = 4, int iterationsPerThread = 25);
}