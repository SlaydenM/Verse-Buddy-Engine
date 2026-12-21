#include "GlobalState.hpp"

#include <array>
#include <random>
#include <thread>

// ============================================================
// GlobalState Implementation
// ============================================================

GlobalState& GlobalState::instance() {
    static GlobalState state;
    return state;
}

GlobalState::ListenerId GlobalState::subscribe(Listener callback) {
    std::lock_guard<std::mutex> lock(listenersMutex_);
    const ListenerId id = nextListenerId_++;
    listeners_.emplace(id, ListenerEntry{Field::Multiple, true, std::move(callback)});
    return id;
}

GlobalState::ListenerId GlobalState::subscribe(Field field, Listener callback) {
    std::lock_guard<std::mutex> lock(listenersMutex_);
    const ListenerId id = nextListenerId_++;
    listeners_.emplace(id, ListenerEntry{field, false, std::move(callback)});
    return id;
}

void GlobalState::unsubscribe(ListenerId id) {
    std::lock_guard<std::mutex> lock(listenersMutex_);
    listeners_.erase(id);
}

void GlobalState::notifyListeners(Field changedField, const Data& snapshot) {
    std::vector<Listener> toNotify;
    {
        std::lock_guard<std::mutex> lock(listenersMutex_);
        toNotify.reserve(listeners_.size());
        for (const auto& [id, entry] : listeners_) {
            if (entry.matchAll || entry.filter == changedField || changedField == Field::Multiple) {
                toNotify.push_back(entry.callback);
            }
        }
    }

    // Invoke outside all locks so callbacks can safely read/write state or unsubscribe
    for (const auto& cb : toNotify) {
        if (cb) {
            cb(changedField, snapshot);
        }
    }
}

// --- Getters ---

std::string GlobalState::getPassageText() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.passageText;
}

std::vector<std::string> GlobalState::getWords() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.words;
}

std::vector<std::string> GlobalState::getSpacing() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.spacing;
}

std::vector<bool> GlobalState::getOrder() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.order;
}

std::vector<char> GlobalState::getMatches() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.matches;
}

int GlobalState::getCursorA() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.cursorA;
}

int GlobalState::getCursorB() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.cursorB;
}

std::vector<float> GlobalState::getChallengeScores() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.challengeScores;
}

float GlobalState::getMastery() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.mastery;
}

std::string GlobalState::getHistoricalContext() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.historicalContext;
}

GlobalState::Data GlobalState::snapshot() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_;
}

// --- Setters ---

void GlobalState::setPassageText(std::string value) {
    Data snap;
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        data_.passageText = std::move(value);
        snap = data_;
    }
    notifyListeners(Field::PassageText, snap);
}

void GlobalState::setWords(std::vector<std::string> value) {
    Data snap;
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        data_.words = std::move(value);
        snap = data_;
    }
    notifyListeners(Field::Words, snap);
}

void GlobalState::setSpacing(std::vector<std::string> value) {
    Data snap;
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        data_.spacing = std::move(value);
        snap = data_;
    }
    notifyListeners(Field::Spacing, snap);
}

void GlobalState::setOrder(std::vector<bool> value) {
    Data snap;
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        data_.order = std::move(value);
        snap = data_;
    }
    notifyListeners(Field::Order, snap);
}

void GlobalState::setMatches(std::vector<char> value) {
    Data snap;
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        data_.matches = std::move(value);
        snap = data_;
    }
    notifyListeners(Field::Matches, snap);
}

void GlobalState::setCursorA(int value) {
    Data snap;
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        data_.cursorA = value;
        snap = data_;
    }
    notifyListeners(Field::CursorA, snap);
}

void GlobalState::setCursorB(int value) {
    Data snap;
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        data_.cursorB = value;
        snap = data_;
    }
    notifyListeners(Field::CursorB, snap);
}

void GlobalState::setChallengeScores(std::vector<float> value) {
    Data snap;
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        data_.challengeScores = std::move(value);
        snap = data_;
    }
    notifyListeners(Field::ChallengeScores, snap);
}

void GlobalState::setMastery(float value) {
    Data snap;
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        data_.mastery = value;
        snap = data_;
    }
    notifyListeners(Field::Mastery, snap);
}

void GlobalState::setHistoricalContext(std::string value) {
    Data snap;
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        data_.historicalContext = std::move(value);
        snap = data_;
    }
    notifyListeners(Field::HistoricalContext, snap);
}

const char* GlobalState::fieldToString(Field field) {
    switch (field) {
        case Field::PassageText:       return "PassageText";
        case Field::Words:             return "Words";
        case Field::Spacing:           return "Spacing";
        case Field::Order:             return "Order";
        case Field::Matches:           return "Matches";
        case Field::CursorA:           return "CursorA";
        case Field::CursorB:           return "CursorB";
        case Field::ChallengeScores:   return "ChallengeScores";
        case Field::Mastery:           return "Mastery";
        case Field::HistoricalContext: return "HistoricalContext";
        case Field::Multiple:          return "Multiple";
    }
    return "Unknown";
}

// ============================================================
// GlobalStateTest Utilities
// ============================================================

namespace GlobalStateTest {

namespace {
    // Thread-local RNG avoids lock contention across worker threads
    std::mt19937& threadRng() {
        thread_local std::mt19937 rng{std::random_device{}()};
        return rng;
    }
}

void incrementCursorA(int delta) {
    GlobalState::instance().withWriteLock(
        [delta](GlobalState::Data& d) { d.cursorA += delta; },
        GlobalState::Field::CursorA
    );
}

void incrementCursorB(int delta) {
    GlobalState::instance().withWriteLock(
        [delta](GlobalState::Data& d) { d.cursorB += delta; },
        GlobalState::Field::CursorB
    );
}

char appendRandomMatch() {
    static constexpr std::array<char, 4> kChoices = {'C', 'I', 'A', 'S'};
    std::uniform_int_distribution<std::size_t> dist(0, kChoices.size() - 1);
    const char picked = kChoices[dist(threadRng())];

    GlobalState::instance().withWriteLock(
        [picked](GlobalState::Data& d) { d.matches.push_back(picked); },
        GlobalState::Field::Matches
    );
    return picked;
}

float incrementMastery(float delta) {
    return GlobalState::instance().withWriteLock(
        [delta](GlobalState::Data& d) {
            d.mastery += delta;
            return d.mastery;
        },
        GlobalState::Field::Mastery
    );
}

float appendRandomChallengeScore(float minScore, float maxScore) {
    std::uniform_real_distribution<float> dist(minScore, maxScore);
    const float score = dist(threadRng());

    GlobalState::instance().withWriteLock(
        [score](GlobalState::Data& d) { d.challengeScores.push_back(score); },
        GlobalState::Field::ChallengeScores
    );
    return score;
}

void loadSamplePassage() {
    GlobalState::instance().withWriteLock(
        [](GlobalState::Data& d) {
            d.passageText = "The quick brown fox jumps over the lazy dog.";
            d.words = {"The", "quick", "brown", "fox", "jumps", "over", "the", "lazy", "dog."};
            d.spacing = {" ", " ", " ", " ", " ", " ", " ", " ", ""};
            d.order = {true, true, true, true, true, true, true, true, true};
            d.historicalContext = "Sample typing/reading test passage.";
            d.cursorA = 0;
            d.cursorB = 0;
        },
        GlobalState::Field::Multiple
    );
}

void resetState() {
    GlobalState::instance().withWriteLock(
        [](GlobalState::Data& d) { d = GlobalState::Data{}; },
        GlobalState::Field::Multiple
    );
}

void runMultithreadedStressTest(int numThreads, int iterationsPerThread) {
    std::vector<std::thread> threads;
    threads.reserve(static_cast<std::size_t>(numThreads));

    for (int t = 0; t < numThreads; ++t) {
        threads.emplace_back([iterationsPerThread]() {
            for (int i = 0; i < iterationsPerThread; ++i) {
                incrementCursorA(1);
                appendRandomMatch();
                incrementMastery(0.1f);
                appendRandomChallengeScore();
            }
        });
    }

    for (auto& th : threads) {
        th.join();
    }
}

} // namespace GlobalStateTest