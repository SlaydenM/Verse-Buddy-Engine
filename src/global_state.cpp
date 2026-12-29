#include "global_state.hpp"

#include <array>
#include <cmath>
#include <random>
#include <sstream>
#include <thread>

namespace {

std::string quoteJson(const std::string& val) {
    return nlohmann::json(val).dump();
}

std::string getStringOrEmpty(const nlohmann::json& obj, const char* key) {
    auto it = obj.find(key);
    if (it != obj.end() && it->is_string()) {
        return it->get<std::string>();
    }
    return {};
}

std::string serializeFloat(float val) {
    if (!std::isfinite(val)) {
        return "null";
    }
    std::ostringstream oss;
    oss << val;
    return oss.str();
}

std::string serializeStringVec(const std::vector<std::string>& vec) {
    std::string out = "[";
    for (std::size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) out += ',';
        out += quoteJson(vec[i]);
    }
    out += ']';
    return out;
}

std::string serializeBoolVec(const std::vector<bool>& vec) {
    std::string out = "[";
    for (std::size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) out += ',';
        out += vec[i] ? "true" : "false";
    }
    out += ']';
    return out;
}

std::string serializeCharVec(const std::vector<char>& vec) {
    std::string out = "[";
    for (std::size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) out += ',';
        out += quoteJson(std::string(1, vec[i]));
    }
    out += ']';
    return out;
}

std::string serializeFloatVec(const std::vector<float>& vec) {
    std::string out = "[";
    for (std::size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) out += ',';
        out += serializeFloat(vec[i]);
    }
    out += ']';
    return out;
}

std::string serializePhoneticKeys(const std::vector<GlobalState::PhoneticKey>& vec) {
    std::string out = "[";
    for (std::size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) out += ',';
        out += R"({"word":)" + quoteJson(vec[i].word) +
               R"(,"primary":)" + quoteJson(vec[i].primary) +
               R"(,"secondary":)" + quoteJson(vec[i].secondary) + "}";
    }
    out += ']';
    return out;
}

std::string serializeSegment(const GlobalState::Segment& seg) {
    return std::string(R"({"text":)") + quoteJson(seg.text) +
           R"(,"words":)" + serializeStringVec(seg.words) +
           R"(,"spacing":)" + serializeStringVec(seg.spacing) +
           R"(,"matches":)" + serializeCharVec(seg.matches) +
           R"(,"order":)" + serializeBoolVec(seg.order) +
           R"(,"phoneticKeys":)" + serializePhoneticKeys(seg.phoneticKeys) +
           R"(,"start_idx":)" + std::to_string(seg.start_idx) +
           R"(,"end_idx":)" + std::to_string(seg.end_idx) +
           R"(,"is_settled":)" + (seg.is_settled ? "true" : "false") + "}";
}

std::string serializeSegments(const std::vector<GlobalState::Segment>& vec) {
    std::string out = "[";
    for (std::size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) out += ',';
        out += serializeSegment(vec[i]);
    }
    out += ']';
    return out;
}

std::string serializeDialogueResponses(const std::vector<GlobalState::DialogueResponse>& vec) {
    std::string out = "[";
    for (std::size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) out += ',';
        out += R"({"prompt":)" + quoteJson(vec[i].prompt) +
               R"(,"response":)" + quoteJson(vec[i].response) +
               R"(,"timestamp":)" + quoteJson(vec[i].timestamp) + "}";
    }
    out += ']';
    return out;
}

GlobalState::Segment parseSegment(const nlohmann::json& segObj) {
    GlobalState::Segment seg;
    if (!segObj.is_object()) {
        return seg;
    }

    if (segObj.contains("text") && segObj.at("text").is_string()) {
        seg.text = segObj.at("text").get<std::string>();
    }
    if (segObj.contains("words") && segObj.at("words").is_array()) {
        for (const auto& item : segObj.at("words")) {
            if (item.is_string()) seg.words.push_back(item.get<std::string>());
        }
    }
    if (segObj.contains("spacing") && segObj.at("spacing").is_array()) {
        for (const auto& item : segObj.at("spacing")) {
            if (item.is_string()) seg.spacing.push_back(item.get<std::string>());
        }
    }
    if (segObj.contains("matches") && segObj.at("matches").is_array()) {
        for (const auto& item : segObj.at("matches")) {
            if (item.is_string()) {
                const auto s = item.get<std::string>();
                if (!s.empty()) seg.matches.push_back(s[0]);
            } else if (item.is_number()) {
                seg.matches.push_back(static_cast<char>(item.get<int>()));
            }
        }
    }
    if (segObj.contains("order") && segObj.at("order").is_array()) {
        for (const auto& item : segObj.at("order")) {
            if (item.is_boolean()) seg.order.push_back(item.get<bool>());
        }
    }
    if (segObj.contains("phoneticKeys") && segObj.at("phoneticKeys").is_array()) {
        for (const auto& item : segObj.at("phoneticKeys")) {
            if (item.is_object()) {
                GlobalState::PhoneticKey pk;
                pk.word = getStringOrEmpty(item, "word");
                pk.primary = getStringOrEmpty(item, "primary");
                pk.secondary = getStringOrEmpty(item, "secondary");
                seg.phoneticKeys.push_back(std::move(pk));
            }
        }
    }
    if (segObj.contains("start_idx") && segObj.at("start_idx").is_number()) {
        seg.start_idx = segObj.at("start_idx").get<int>();
    }
    if (segObj.contains("end_idx") && segObj.at("end_idx").is_number()) {
        seg.end_idx = segObj.at("end_idx").get<int>();
    }
    if (segObj.contains("is_settled") && segObj.at("is_settled").is_boolean()) {
        seg.is_settled = segObj.at("is_settled").get<bool>();
    }

    return seg;
}

GlobalState::Segment& resolveSegment(GlobalState::Data& d, GlobalState::SegmentTarget target) {
    if (target == GlobalState::SegmentTarget::Passage) {
        return d.passage;
    }
    if (d.prompts.empty()) {
        d.prompts.emplace_back();
    }
    return d.prompts.back();
}

GlobalState::Field resolveSegmentField(GlobalState::SegmentTarget target) {
    return target == GlobalState::SegmentTarget::Passage
        ? GlobalState::Field::Passage
        : GlobalState::Field::Prompts;
}

} // namespace

// ============================================================
// GlobalState Implementation
// ============================================================

GlobalState& GlobalState::instance() {
    static GlobalState state;
    return state;
}

void GlobalState::enforcePromptLimit(Data& d) {
    if (d.prompts.size() > kMaxPrompts) {
        const auto excess = static_cast<std::ptrdiff_t>(d.prompts.size() - kMaxPrompts);
        d.prompts.erase(d.prompts.begin(), d.prompts.begin() + excess);
    }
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

GlobalState::ListenerId GlobalState::subscribeDiff(DiffListener callback) {
    std::lock_guard<std::mutex> lock(listenersMutex_);
    const ListenerId id = nextListenerId_++;
    diffListeners_.emplace(id, std::move(callback));
    return id;
}

void GlobalState::unsubscribeDiff(ListenerId id) {
    std::lock_guard<std::mutex> lock(listenersMutex_);
    diffListeners_.erase(id);
}

void GlobalState::notifyAll(Field changedField,
                            const Data& snapshot,
                            const std::string& diffJson) {
    std::vector<Listener> stateCallbacks;
    std::vector<DiffListener> diffCallbacks;
    {
        std::lock_guard<std::mutex> lock(listenersMutex_);
        stateCallbacks.reserve(listeners_.size());
        for (const auto& [id, entry] : listeners_) {
            if (entry.matchAll || entry.filter == changedField || changedField == Field::Multiple) {
                stateCallbacks.push_back(entry.callback);
            }
        }
        if (!diffJson.empty()) {
            diffCallbacks.reserve(diffListeners_.size());
            for (const auto& [id, cb] : diffListeners_) {
                diffCallbacks.push_back(cb);
            }
        }
    }

    for (const auto& cb : stateCallbacks) {
        if (cb) cb(changedField, snapshot);
    }
    for (const auto& cb : diffCallbacks) {
        if (cb) cb(diffJson);
    }
}

// --- Getters ---

GlobalState::Segment GlobalState::getPassage() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.passage;
}

std::vector<GlobalState::Segment> GlobalState::getPrompts() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.prompts;
}

int GlobalState::getCursorA() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.cursorA;
}

int GlobalState::getCursorB() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.cursorB;
}

std::vector<GlobalState::DialogueResponse> GlobalState::getDialogueResponses() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.dialogueResponses;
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

void GlobalState::setPassage(Segment value) {
    withWriteLock([&](Data& d) { d.passage = std::move(value); }, Field::Passage);
}

void GlobalState::setPrompts(std::vector<Segment> value) {
    withWriteLock(
        [&](Data& d) {
            d.prompts = std::move(value);
            enforcePromptLimit(d);
        },
        Field::Prompts
    );
}

void GlobalState::appendPrompt(Segment entry) {
    withWriteLock(
        [&](Data& d) {
            d.prompts.push_back(std::move(entry));
            enforcePromptLimit(d);
        },
        Field::Prompts
    );
}

void GlobalState::setSegmentText(SegmentTarget target, std::string value) {
    withWriteLock(
        [&](Data& d) { resolveSegment(d, target).text = std::move(value); },
        resolveSegmentField(target)
    );
}

void GlobalState::setSegmentWords(SegmentTarget target, std::vector<std::string> value) {
    withWriteLock(
        [&](Data& d) { resolveSegment(d, target).words = std::move(value); },
        resolveSegmentField(target)
    );
}

void GlobalState::setSegmentSpacing(SegmentTarget target, std::vector<std::string> value) {
    withWriteLock(
        [&](Data& d) { resolveSegment(d, target).spacing = std::move(value); },
        resolveSegmentField(target)
    );
}

void GlobalState::setSegmentMatches(SegmentTarget target, std::vector<char> value) {
    withWriteLock(
        [&](Data& d) { resolveSegment(d, target).matches = std::move(value); },
        resolveSegmentField(target)
    );
}

void GlobalState::setSegmentOrder(SegmentTarget target, std::vector<bool> value) {
    withWriteLock(
        [&](Data& d) { resolveSegment(d, target).order = std::move(value); },
        resolveSegmentField(target)
    );
}

void GlobalState::setSegmentPhoneticKeys(SegmentTarget target, std::vector<PhoneticKey> value) {
    withWriteLock(
        [&](Data& d) { resolveSegment(d, target).phoneticKeys = std::move(value); },
        resolveSegmentField(target)
    );
}

void GlobalState::setSegmentStartIdx(SegmentTarget target, int value) {
    withWriteLock(
        [&](Data& d) { resolveSegment(d, target).start_idx = value; },
        resolveSegmentField(target)
    );
}

void GlobalState::setSegmentEndIdx(SegmentTarget target, int value) {
    withWriteLock(
        [&](Data& d) { resolveSegment(d, target).end_idx = value; },
        resolveSegmentField(target)
    );
}

void GlobalState::setSegmentIsSettled(SegmentTarget target, bool value) {
    withWriteLock(
        [&](Data& d) { resolveSegment(d, target).is_settled = value; },
        resolveSegmentField(target)
    );
}

void GlobalState::setCursorA(int value) {
    withWriteLock([&](Data& d) { d.cursorA = value; }, Field::CursorA);
}

void GlobalState::setCursorB(int value) {
    withWriteLock([&](Data& d) { d.cursorB = value; }, Field::CursorB);
}

void GlobalState::setDialogueResponses(std::vector<DialogueResponse> value) {
    withWriteLock(
        [&](Data& d) { d.dialogueResponses = std::move(value); },
        Field::DialogueResponses
    );
}

void GlobalState::appendDialogueResponse(DialogueResponse entry) {
    withWriteLock(
        [&](Data& d) { d.dialogueResponses.push_back(std::move(entry)); },
        Field::DialogueResponses
    );
}

void GlobalState::setChallengeScores(std::vector<float> value) {
    withWriteLock([&](Data& d) { d.challengeScores = std::move(value); }, Field::ChallengeScores);
}

void GlobalState::setMastery(float value) {
    withWriteLock([&](Data& d) { d.mastery = value; }, Field::Mastery);
}

void GlobalState::setHistoricalContext(std::string value) {
    withWriteLock([&](Data& d) { d.historicalContext = std::move(value); }, Field::HistoricalContext);
}

// --- Lifecycle & JSON Serialization ---

void GlobalState::loadFromJson(const nlohmann::json& stateObj, bool notify) {
    if (!stateObj.is_object()) {
        return;
    }

    Data next;

    if (stateObj.contains("passage") && stateObj.at("passage").is_object()) {
        next.passage = parseSegment(stateObj.at("passage"));
    }
    if (stateObj.contains("prompts") && stateObj.at("prompts").is_array()) {
        for (const auto& item : stateObj.at("prompts")) {
            if (item.is_object()) {
                next.prompts.push_back(parseSegment(item));
            }
        }
        enforcePromptLimit(next);
    }
    if (stateObj.contains("cursorA") && stateObj.at("cursorA").is_number()) {
        next.cursorA = stateObj.at("cursorA").get<int>();
    }
    if (stateObj.contains("cursorB") && stateObj.at("cursorB").is_number()) {
        next.cursorB = stateObj.at("cursorB").get<int>();
    }
    if (stateObj.contains("dialogueResponses") && stateObj.at("dialogueResponses").is_array()) {
        for (const auto& item : stateObj.at("dialogueResponses")) {
            if (item.is_object()) {
                DialogueResponse dr;
                dr.prompt = getStringOrEmpty(item, "prompt");
                dr.response = getStringOrEmpty(item, "response");
                dr.timestamp = getStringOrEmpty(item, "timestamp");
                next.dialogueResponses.push_back(std::move(dr));
            }
        }
    }
    if (stateObj.contains("challengeScores") && stateObj.at("challengeScores").is_array()) {
        for (const auto& item : stateObj.at("challengeScores")) {
            if (item.is_number()) next.challengeScores.push_back(item.get<float>());
        }
    }
    if (stateObj.contains("mastery") && stateObj.at("mastery").is_number()) {
        next.mastery = stateObj.at("mastery").get<float>();
    }
    if (stateObj.contains("historicalContext") && stateObj.at("historicalContext").is_string()) {
        next.historicalContext = stateObj.at("historicalContext").get<std::string>();
    }

    Data curr;
    std::string diffJson;
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        Data prev = data_;
        data_ = std::move(next);
        curr = data_;
        if (notify) {
            diffJson = serializeDiffJson(prev, curr);
        }
    }

    if (notify) {
        notifyAll(Field::Multiple, curr, diffJson);
    }
}

void GlobalState::reset() {
    withWriteLock([](Data& d) { d = Data{}; }, Field::Multiple);
}

std::string GlobalState::serializeDiffJson(const Data& prev, const Data& curr) {
    std::vector<std::string> fields;

    if (prev.passage != curr.passage) {
        fields.push_back(R"("passage":)" + serializeSegment(curr.passage));
    }
    if (prev.prompts != curr.prompts) {
        fields.push_back(R"("prompts":)" + serializeSegments(curr.prompts));
    }
    if (prev.cursorA != curr.cursorA) {
        fields.push_back(R"("cursorA":)" + std::to_string(curr.cursorA));
    }
    if (prev.cursorB != curr.cursorB) {
        fields.push_back(R"("cursorB":)" + std::to_string(curr.cursorB));
    }
    if (prev.dialogueResponses != curr.dialogueResponses) {
        fields.push_back(R"("dialogueResponses":)" + serializeDialogueResponses(curr.dialogueResponses));
    }
    if (prev.challengeScores != curr.challengeScores) {
        fields.push_back(R"("challengeScores":)" + serializeFloatVec(curr.challengeScores));
    }
    if (prev.mastery != curr.mastery) {
        fields.push_back(R"("mastery":)" + serializeFloat(curr.mastery));
    }
    if (prev.historicalContext != curr.historicalContext) {
        fields.push_back(R"("historicalContext":)" + quoteJson(curr.historicalContext));
    }

    if (fields.empty()) {
        return {};
    }

    std::string out = R"({"type":"state_update","changes":{)";
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (i > 0) out += ',';
        out += fields[i];
    }
    out += "}}";
    return out;
}

std::string GlobalState::serializeFullJson(const Data& data) {
    return std::string(R"({"type":"state_snapshot","state":{)") +
           R"("passage":)" + serializeSegment(data.passage) +
           R"(,"prompts":)" + serializeSegments(data.prompts) +
           R"(,"cursorA":)" + std::to_string(data.cursorA) +
           R"(,"cursorB":)" + std::to_string(data.cursorB) +
           R"(,"dialogueResponses":)" + serializeDialogueResponses(data.dialogueResponses) +
           R"(,"challengeScores":)" + serializeFloatVec(data.challengeScores) +
           R"(,"mastery":)" + serializeFloat(data.mastery) +
           R"(,"historicalContext":)" + quoteJson(data.historicalContext) +
           "}}";
}

const char* GlobalState::fieldToString(Field field) {
    switch (field) {
        case Field::Passage:           return "passage";
        case Field::Prompts:           return "prompts";
        case Field::CursorA:           return "cursorA";
        case Field::CursorB:           return "cursorB";
        case Field::DialogueResponses: return "dialogueResponses";
        case Field::ChallengeScores:   return "challengeScores";
        case Field::Mastery:           return "mastery";
        case Field::HistoricalContext: return "historicalContext";
        case Field::Multiple:          return "multiple";
    }
    return "unknown";
}

// ============================================================
// GlobalStateTest Utilities
// ============================================================

namespace GlobalStateTest {

namespace {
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
        [picked](GlobalState::Data& d) { d.passage.matches.push_back(picked); },
        GlobalState::Field::Passage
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
            d.passage = GlobalState::Segment{};
            d.passage.text = "The quick brown fox jumps over the lazy dog.";
            d.passage.words = {"the", "quick", "brown", "fox", "jumps", "over", "the", "lazy", "dog"};
            d.passage.spacing = {" ", " ", " ", " ", " ", " ", " ", " ", "."};
            d.passage.order = {true, true, true, true, true, true, true, true, true};
            d.passage.start_idx = 0;
            d.passage.end_idx = static_cast<int>(d.passage.words.size());
            d.prompts.clear();
            d.historicalContext = "Sample typing/reading test passage.";
            d.cursorA = 0;
            d.cursorB = 0;
        },
        GlobalState::Field::Multiple
    );
}

void resetState() {
    GlobalState::instance().reset();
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