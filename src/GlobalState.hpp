#pragma once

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
    struct Data {
        std::string passageText;
        std::vector<std::string> words;
        std::vector<std::string> spacing;
        std::vector<bool> order;
        std::vector<char> matches;
        int cursorA = 0;
        int cursorB = 0;
        std::vector<float> challengeScores;
        float mastery = 0.0f;
        std::string historicalContext;
    };

    enum class Field {
        PassageText,
        Words,
        Spacing,
        Order,
        Matches,
        CursorA,
        CursorB,
        ChallengeScores,
        Mastery,
        HistoricalContext,
        Multiple
    };

    using ListenerId = std::uint64_t;
    using Listener = std::function<void(Field, const Data&)>;

    static GlobalState& instance();

    GlobalState(const GlobalState&) = delete;
    GlobalState& operator=(const GlobalState&) = delete;
    GlobalState(GlobalState&&) = delete;
    GlobalState& operator=(GlobalState&&) = delete;

    // --- Thread-safe Listener Management ---

    // Subscribe to all state changes
    ListenerId subscribe(Listener callback);

    // Subscribe to changes on a specific field (also triggers on Field::Multiple)
    ListenerId subscribe(Field field, Listener callback);

    // Remove a previously registered listener
    void unsubscribe(ListenerId id);

    // --- Thread-safe Getters ---

    std::string getPassageText() const;
    std::vector<std::string> getWords() const;
    std::vector<std::string> getSpacing() const;
    std::vector<bool> getOrder() const;
    std::vector<char> getMatches() const;
    int getCursorA() const;
    int getCursorB() const;
    std::vector<float> getChallengeScores() const;
    float getMastery() const;
    std::string getHistoricalContext() const;

    // --- Thread-safe Setters (automatically notify listeners) ---

    void setPassageText(std::string value);
    void setWords(std::vector<std::string> value);
    void setSpacing(std::vector<std::string> value);
    void setOrder(std::vector<bool> value);
    void setMatches(std::vector<char> value);
    void setCursorA(int value);
    void setCursorB(int value);
    void setChallengeScores(std::vector<float> value);
    void setMastery(float value);
    void setHistoricalContext(std::string value);

    // --- Atomic Multi-Field Operations ---

    Data snapshot() const;

    template <typename Func>
    auto withReadLock(Func&& func) const {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        return func(static_cast<const Data&>(data_));
    }

    template <typename Func>
    auto withWriteLock(Func&& func, Field changedField = Field::Multiple) {
        Data snap;
        if constexpr (std::is_void_v<std::invoke_result_t<Func, Data&>>) {
            {
                std::unique_lock<std::shared_mutex> lock(mutex_);
                func(data_);
                snap = data_;
            }
            notifyListeners(changedField, snap);
        } else {
            auto result = [&]() {
                std::unique_lock<std::shared_mutex> lock(mutex_);
                auto res = func(data_);
                snap = data_;
                return res;
            }();
            notifyListeners(changedField, snap);
            return result;
        }
    }

    static const char* fieldToString(Field field);

private:
    struct ListenerEntry {
        Field filter = Field::Multiple;
        bool matchAll = true;
        Listener callback;
    };

    GlobalState() = default;

    void notifyListeners(Field changedField, const Data& snapshot);

    mutable std::shared_mutex mutex_;
    Data data_;

    std::mutex listenersMutex_;
    std::unordered_map<ListenerId, ListenerEntry> listeners_;
    ListenerId nextListenerId_ = 1;
};

// --- Test Utilities (implemented in GlobalState.cpp) ---
namespace GlobalStateTest {
    void incrementCursorA(int delta = 1);
    void incrementCursorB(int delta = 1);
    char appendRandomMatch();  // Appends random 'C', 'I', 'A', or 'S'
    float incrementMastery(float delta = 0.1f);
    float appendRandomChallengeScore(float minScore = 0.0f, float maxScore = 100.0f);
    void loadSamplePassage();
    void resetState();
    void runMultithreadedStressTest(int numThreads = 4, int iterationsPerThread = 25);
}