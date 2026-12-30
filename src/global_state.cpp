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

// Serializes only the client-facing Segment fields (omits backend-only phonetic_keys)
std::string serializeClientSegment(const GlobalState::Segment& seg) {
    return std::string(R"({"words":)") + serializeStringVec(seg.words) +
           R"(,"spacing":)" + serializeStringVec(seg.spacing) +
           R"(,"matches":)" + serializeCharVec(seg.matches) +
           R"(,"order":)" + serializeBoolVec(seg.order) +
           R"(,"is_settled":)" + (seg.is_settled ? "true" : "false") +
           R"(,"start_idx":)" + std::to_string(seg.start_idx) +
           R"(,"end_idx":)" + std::to_string(seg.end_idx) + "}";
}

bool clientSegmentEquals(const GlobalState::Segment& a, const GlobalState::Segment& b) {
    return a.words == b.words &&
           a.spacing == b.spacing &&
           a.matches == b.matches &&
           a.order == b.order &&
           a.is_settled == b.is_settled &&
           a.start_idx == b.start_idx &&
           a.end_idx == b.end_idx;
}

std::string serializeDialogueResponses(const std::vector<GlobalState::DialogueResponse>& vec) {
    std::string out = "[";
    for (std::size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) out += ',';
        out += R"({"question":)" + quoteJson(vec[i].question) +
               R"(,"response":)" + quoteJson(vec[i].response) +
               R"(,"timestamp":)" + quoteJson(vec[i].timestamp) + "}";
    }
    out += ']';
    return out;
}

GlobalState::Segment latestPromptOrEmpty(const GlobalState::Data& d) {
    return d.prompts.empty() ? GlobalState::Segment{} : d.prompts.back();
}

GlobalState::Segment parseSegment(const nlohmann::json& segObj) {
    GlobalState::Segment seg;
    if (!segObj.is_object()) {
        return seg;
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
    if (segObj.contains("is_settled") && segObj.at("is_settled").is_boolean()) {
        seg.is_settled = segObj.at("is_settled").get<bool>();
    }
    if (segObj.contains("start_idx") && segObj.at("start_idx").is_number()) {
        seg.start_idx = segObj.at("start_idx").get<int>();
    }
    if (segObj.contains("end_idx") && segObj.at("end_idx").is_number()) {
        seg.end_idx = segObj.at("end_idx").get<int>();
    }
    if (segObj.contains("phonetic_keys") && segObj.at("phonetic_keys").is_array()) {
        for (const auto& item : segObj.at("phonetic_keys")) {
            if (item.is_object()) {
                GlobalState::PhoneticKey pk;
                pk.word = getStringOrEmpty(item, "word");
                pk.primary = getStringOrEmpty(item, "primary");
                pk.secondary = getStringOrEmpty(item, "secondary");
                seg.phonetic_keys.push_back(std::move(pk));
            }
        }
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

GlobalState::Diagnostics& GlobalState::ensureVerseDiagnostics(Data& d, std::size_t verse_idx) {
    if (verse_idx >= d.verse_diagnostics.size()) {
        d.verse_diagnostics.resize(verse_idx + 1);
    }
    return d.verse_diagnostics[verse_idx];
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

std::vector<GlobalState::DialogueResponse> GlobalState::getDialogueResponses() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.dialogue_responses;
}

int GlobalState::getCursorA() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.cursor_a;
}

int GlobalState::getCursorB() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.cursor_b;
}

GlobalState::HistoricalContext GlobalState::getHistoricalContext() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.historical_context;
}

std::vector<GlobalState::Diagnostics> GlobalState::getVerseDiagnostics() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.verse_diagnostics;
}

GlobalState::Diagnostics GlobalState::getVerseDiagnosticsAt(std::size_t verse_idx) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    if (verse_idx >= data_.verse_diagnostics.size()) {
        return {};
    }
    return data_.verse_diagnostics[verse_idx];
}

GlobalState::Data GlobalState::snapshot() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_;
}

// --- Top-Level Setters ---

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

void GlobalState::setCursorA(int value) {
    withWriteLock([&](Data& d) { d.cursor_a = value; }, Field::CursorA);
}

void GlobalState::setCursorB(int value) {
    withWriteLock([&](Data& d) { d.cursor_b = value; }, Field::CursorB);
}

void GlobalState::setDialogueResponses(std::vector<DialogueResponse> value) {
    withWriteLock(
        [&](Data& d) { d.dialogue_responses = std::move(value); },
        Field::DialogueResponses
    );
}

void GlobalState::appendDialogueResponse(DialogueResponse entry) {
    withWriteLock(
        [&](Data& d) { d.dialogue_responses.push_back(std::move(entry)); },
        Field::DialogueResponses
    );
}

void GlobalState::setHistoricalContext(HistoricalContext value) {
    withWriteLock(
        [&](Data& d) { d.historical_context = std::move(value); },
        Field::HistoricalContext
    );
}

void GlobalState::setVerseDiagnostics(std::vector<Diagnostics> value) {
    withWriteLock(
        [&](Data& d) { d.verse_diagnostics = std::move(value); },
        Field::VerseDiagnostics
    );
}

// --- Individual Segment Setters ---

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

void GlobalState::setSegmentIsSettled(SegmentTarget target, bool value) {
    withWriteLock(
        [&](Data& d) { resolveSegment(d, target).is_settled = value; },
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

void GlobalState::setSegmentPhoneticKeys(SegmentTarget target, std::vector<PhoneticKey> value) {
    withWriteLock(
        [&](Data& d) { resolveSegment(d, target).phonetic_keys = std::move(value); },
        resolveSegmentField(target)
    );
}

// --- Individual Diagnostics Setters ---

void GlobalState::setVerseMastery(std::size_t verse_idx, float value) {
    withWriteLock(
        [verse_idx, value](Data& d) { ensureVerseDiagnostics(d, verse_idx).mastery = value; },
        Field::VerseDiagnostics
    );
}

void GlobalState::setVerseFluency(std::size_t verse_idx, float value) {
    withWriteLock(
        [verse_idx, value](Data& d) { ensureVerseDiagnostics(d, verse_idx).fluency = value; },
        Field::VerseDiagnostics
    );
}

void GlobalState::setVerseAccuracy(std::size_t verse_idx, float value) {
    withWriteLock(
        [verse_idx, value](Data& d) { ensureVerseDiagnostics(d, verse_idx).accuracy = value; },
        Field::VerseDiagnostics
    );
}

void GlobalState::setVerseProficiency(std::size_t verse_idx, float value) {
    withWriteLock(
        [verse_idx, value](Data& d) { ensureVerseDiagnostics(d, verse_idx).proficiency = value; },
        Field::VerseDiagnostics
    );
}

void GlobalState::setVerseChallengeScores(std::size_t verse_idx, std::vector<float> value) {
    withWriteLock(
        [verse_idx, &value](Data& d) {
            ensureVerseDiagnostics(d, verse_idx).challenge_scores = std::move(value);
        },
        Field::VerseDiagnostics
    );
}

// --- Lifecycle & Client-Facing JSON Serialization ---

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
    } else if (stateObj.contains("prompt") && stateObj.at("prompt").is_object()) {
        Segment p = parseSegment(stateObj.at("prompt"));
        if (!p.words.empty()) {
            next.prompts.push_back(std::move(p));
        }
    }
    if (stateObj.contains("dialogue_responses") && stateObj.at("dialogue_responses").is_array()) {
        for (const auto& item : stateObj.at("dialogue_responses")) {
            if (item.is_object()) {
                DialogueResponse dr;
                dr.question = getStringOrEmpty(item, "question");
                dr.response = getStringOrEmpty(item, "response");
                dr.timestamp = getStringOrEmpty(item, "timestamp");
                next.dialogue_responses.push_back(std::move(dr));
            }
        }
    }
    if (stateObj.contains("cursor_a") && stateObj.at("cursor_a").is_number()) {
        next.cursor_a = stateObj.at("cursor_a").get<int>();
    }
    if (stateObj.contains("cursor_b") && stateObj.at("cursor_b").is_number()) {
        next.cursor_b = stateObj.at("cursor_b").get<int>();
    }
    if (stateObj.contains("historical_context") && stateObj.at("historical_context").is_object()) {
        const auto& hc = stateObj.at("historical_context");
        next.historical_context.book = getStringOrEmpty(hc, "book");
        next.historical_context.passage = getStringOrEmpty(hc, "passage");
        if (hc.contains("verses") && hc.at("verses").is_array()) {
            for (const auto& v : hc.at("verses")) {
                if (v.is_string()) next.historical_context.verses.push_back(v.get<std::string>());
            }
        }
    }
    if (stateObj.contains("verse_diagnostics") && stateObj.at("verse_diagnostics").is_array()) {
        for (const auto& item : stateObj.at("verse_diagnostics")) {
            if (item.is_object()) {
                Diagnostics diag;
                if (item.contains("mastery") && item.at("mastery").is_number()) {
                    diag.mastery = item.at("mastery").get<float>();
                }
                if (item.contains("fluency") && item.at("fluency").is_number()) {
                    diag.fluency = item.at("fluency").get<float>();
                }
                if (item.contains("accuracy") && item.at("accuracy").is_number()) {
                    diag.accuracy = item.at("accuracy").get<float>();
                }
                if (item.contains("proficiency") && item.at("proficiency").is_number()) {
                    diag.proficiency = item.at("proficiency").get<float>();
                }
                if (item.contains("challenge_scores") && item.at("challenge_scores").is_array()) {
                    for (const auto& s : item.at("challenge_scores")) {
                        if (s.is_number()) diag.challenge_scores.push_back(s.get<float>());
                    }
                }
                next.verse_diagnostics.push_back(std::move(diag));
            }
        }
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

// Emits ONLY frontend-visible fields: passage, prompt (singular latest), dialogue_responses, cursor_a, cursor_b
std::string GlobalState::serializeDiffJson(const Data& prev, const Data& curr) {
    std::vector<std::string> fields;

    if (!clientSegmentEquals(prev.passage, curr.passage)) {
        fields.push_back(R"("passage":)" + serializeClientSegment(curr.passage));
    }

    const Segment prevPrompt = latestPromptOrEmpty(prev);
    const Segment currPrompt = latestPromptOrEmpty(curr);
    if (!clientSegmentEquals(prevPrompt, currPrompt)) {
        fields.push_back(R"("prompt":)" + serializeClientSegment(currPrompt));
    }

    if (prev.dialogue_responses != curr.dialogue_responses) {
        fields.push_back(R"("dialogue_responses":)" + serializeDialogueResponses(curr.dialogue_responses));
    }
    if (prev.cursor_a != curr.cursor_a) {
        fields.push_back(R"("cursor_a":)" + std::to_string(curr.cursor_a));
    }
    if (prev.cursor_b != curr.cursor_b) {
        fields.push_back(R"("cursor_b":)" + std::to_string(curr.cursor_b));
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
           R"("passage":)" + serializeClientSegment(data.passage) +
           R"(,"prompt":)" + serializeClientSegment(latestPromptOrEmpty(data)) +
           R"(,"dialogue_responses":)" + serializeDialogueResponses(data.dialogue_responses) +
           R"(,"cursor_a":)" + std::to_string(data.cursor_a) +
           R"(,"cursor_b":)" + std::to_string(data.cursor_b) +
           "}}";
}

const char* GlobalState::fieldToString(Field field) {
    switch (field) {
        case Field::Passage:           return "passage";
        case Field::Prompts:           return "prompts";
        case Field::DialogueResponses: return "dialogue_responses";
        case Field::CursorA:           return "cursor_a";
        case Field::CursorB:           return "cursor_b";
        case Field::HistoricalContext: return "historical_context";
        case Field::VerseDiagnostics:  return "verse_diagnostics";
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
        [delta](GlobalState::Data& d) { d.cursor_a += delta; },
        GlobalState::Field::CursorA
    );
}

void incrementCursorB(int delta) {
    GlobalState::instance().withWriteLock(
        [delta](GlobalState::Data& d) { d.cursor_b += delta; },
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

float incrementMastery(std::size_t verse_idx, float delta) {
    return GlobalState::instance().withWriteLock(
        [verse_idx, delta](GlobalState::Data& d) {
            if (verse_idx >= d.verse_diagnostics.size()) {
                d.verse_diagnostics.resize(verse_idx + 1);
            }
            d.verse_diagnostics[verse_idx].mastery += delta;
            return d.verse_diagnostics[verse_idx].mastery;
        },
        GlobalState::Field::VerseDiagnostics
    );
}

float appendRandomChallengeScore(std::size_t verse_idx, float minScore, float maxScore) {
    std::uniform_real_distribution<float> dist(minScore, maxScore);
    const float score = dist(threadRng());

    GlobalState::instance().withWriteLock(
        [verse_idx, score](GlobalState::Data& d) {
            if (verse_idx >= d.verse_diagnostics.size()) {
                d.verse_diagnostics.resize(verse_idx + 1);
            }
            d.verse_diagnostics[verse_idx].challenge_scores.push_back(score);
        },
        GlobalState::Field::VerseDiagnostics
    );
    return score;
}

void loadSamplePassage() {
    GlobalState::instance().withWriteLock(
        [](GlobalState::Data& d) {
            d.passage = GlobalState::Segment{};
            d.passage.words = {"the", "quick", "brown", "fox", "jumps", "over", "the", "lazy", "dog"};
            d.passage.spacing = {" ", " ", " ", " ", " ", " ", " ", " ", "."};
            d.passage.order = {true, true, true, true, true, true, true, true, true};
            d.passage.is_settled = false;
            d.passage.start_idx = 0;
            d.passage.end_idx = static_cast<int>(d.passage.words.size()) - 1;
            d.prompts.clear();
            d.historical_context = {"Sample", "Sample typing/reading test passage.", {}};
            d.cursor_a = 0;
            d.cursor_b = 0;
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
                incrementMastery(0, 0.1f);
                appendRandomChallengeScore(0);
            }
        });
    }

    for (auto& th : threads) {
        th.join();
    }
}

} // namespace GlobalStateTest
