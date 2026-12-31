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

// Serializes client-facing Segment fields.
std::string serializeClientSegment(const GlobalState::Segment& seg) {
    return std::string(R"({"words":)") + serializeStringVec(seg.words) +
           R"(,"spacing":)" + serializeStringVec(seg.spacing) +
           R"(,"matches":)" + serializeCharVec(seg.matches) +
           R"(,"order":)" + serializeBoolVec(seg.order) + "}";
}

// Serializes unsettled Prompt fields for client display/overlay (omits phonetic_keys).
std::string serializeClientPrompt(const GlobalState::Prompt& prompt) {
    return std::string(R"({"words":)") + serializeStringVec(prompt.words) +
           R"(,"spacing":)" + serializeStringVec(prompt.spacing) +
           R"(,"matches":)" + serializeCharVec(prompt.matches) +
           R"(,"order":)" + serializeBoolVec(prompt.order) +
           R"(,"start_idx":)" + std::to_string(prompt.start_idx) +
           R"(,"diff_matches":)" + serializeCharVec(prompt.diff_matches) +
           R"(,"diff_order":)" + serializeBoolVec(prompt.diff_order) +
           R"(,"timestamp":)" + std::to_string(prompt.timestamp) +
           R"(,"status":)" + quoteJson(prompt.status) +
           R"(,"question_type":)" + quoteJson(prompt.question_type) +
           R"(,"is_final":)" + (prompt.is_final ? "true" : "false") + "}";
}

std::string serializeClientSegmentVec(const std::vector<GlobalState::Segment>& vec) {
    std::string out = "[";
    for (std::size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) out += ',';
        out += serializeClientSegment(vec[i]);
    }
    out += ']';
    return out;
}

std::string serializeClientPromptVec(const std::vector<GlobalState::Prompt>& vec) {
    std::string out = "[";
    for (std::size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) out += ',';
        out += serializeClientPrompt(vec[i]);
    }
    out += ']';
    return out;
}

bool clientSegmentEquals(const GlobalState::Segment& a, const GlobalState::Segment& b) {
    return a.words == b.words &&
           a.spacing == b.spacing &&
           a.matches == b.matches &&
           a.order == b.order;
}

bool clientPromptEquals(const GlobalState::Prompt& a, const GlobalState::Prompt& b) {
    return clientSegmentEquals(a, b) &&
           a.start_idx == b.start_idx &&
           a.diff_matches == b.diff_matches &&
           a.diff_order == b.diff_order &&
           a.timestamp == b.timestamp &&
           a.status == b.status &&
           a.question_type == b.question_type &&
           a.is_final == b.is_final;
}

bool clientSegmentVecEquals(const std::vector<GlobalState::Segment>& a,
                            const std::vector<GlobalState::Segment>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!clientSegmentEquals(a[i], b[i])) return false;
    }
    return true;
}

bool clientPromptVecEquals(const std::vector<GlobalState::Prompt>& a,
                           const std::vector<GlobalState::Prompt>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!clientPromptEquals(a[i], b[i])) return false;
    }
    return true;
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

void parseSegmentFields(const nlohmann::json& segObj, GlobalState::Segment& seg) {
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
}

GlobalState::Segment parseSegment(const nlohmann::json& segObj) {
    GlobalState::Segment seg;
    if (!segObj.is_object()) {
        return seg;
    }
    parseSegmentFields(segObj, seg);
    return seg;
}

GlobalState::Prompt parsePrompt(const nlohmann::json& obj) {
    GlobalState::Prompt p;
    if (!obj.is_object()) {
        return p;
    }
    parseSegmentFields(obj, p);

    if (obj.contains("start_idx") && obj.at("start_idx").is_number()) {
        p.start_idx = obj.at("start_idx").get<int>();
    }
    if (obj.contains("diff_matches") && obj.at("diff_matches").is_array()) {
        for (const auto& item : obj.at("diff_matches")) {
            if (item.is_string()) {
                const auto s = item.get<std::string>();
                if (!s.empty()) p.diff_matches.push_back(s[0]);
            } else if (item.is_number()) {
                p.diff_matches.push_back(static_cast<char>(item.get<int>()));
            }
        }
    }
    if (obj.contains("diff_order") && obj.at("diff_order").is_array()) {
        for (const auto& item : obj.at("diff_order")) {
            if (item.is_boolean()) p.diff_order.push_back(item.get<bool>());
        }
    }
    if (obj.contains("phonetic_keys") && obj.at("phonetic_keys").is_array()) {
        for (const auto& item : obj.at("phonetic_keys")) {
            if (item.is_object()) {
                GlobalState::PhoneticKey pk;
                pk.word = getStringOrEmpty(item, "word");
                pk.primary = getStringOrEmpty(item, "primary");
                pk.secondary = getStringOrEmpty(item, "secondary");
                p.phonetic_keys.push_back(std::move(pk));
            }
        }
    }
    if (obj.contains("timestamp") && obj.at("timestamp").is_number_integer()) {
        p.timestamp = obj.at("timestamp").get<std::int64_t>();
    }
    p.status = getStringOrEmpty(obj, "status");
    p.question_type = getStringOrEmpty(obj, "question_type");
    if (obj.contains("is_final") && obj.at("is_final").is_boolean()) {
        p.is_final = obj.at("is_final").get<bool>();
    }
    return p;
}

} // namespace

// ============================================================
// GlobalState Implementation
// ============================================================

GlobalState& GlobalState::instance() {
    static GlobalState state;
    return state;
}

GlobalState::Segment& GlobalState::ensureSettledPrompt(Data& d, std::size_t prompt_idx) {
    if (prompt_idx >= d.settled_prompts.size()) {
        d.settled_prompts.resize(prompt_idx + 1);
    }
    return d.settled_prompts[prompt_idx];
}

GlobalState::Prompt& GlobalState::ensureUnsettledPrompt(Data& d, std::size_t prompt_idx) {
    if (prompt_idx >= d.unsettled_prompts.size()) {
        d.unsettled_prompts.resize(prompt_idx + 1);
    }
    return d.unsettled_prompts[prompt_idx];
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

std::vector<GlobalState::Segment> GlobalState::getSettledPrompts() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.settled_prompts;
}

std::vector<GlobalState::Prompt> GlobalState::getUnsettledPrompts() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.unsettled_prompts;
}

std::vector<GlobalState::DialogueResponse> GlobalState::getDialogueResponses() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.dialogue_responses;
}

int GlobalState::getCursor() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return data_.cursor;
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

// --- Top-Level Setters & Prompt Lifecycle ---

void GlobalState::setPassage(Segment value) {
    withWriteLock([&](Data& d) { d.passage = std::move(value); }, Field::Passage);
}

void GlobalState::setSettledPrompts(std::vector<Segment> value) {
    withWriteLock(
        [&](Data& d) { d.settled_prompts = std::move(value); },
        Field::SettledPrompts
    );
}

void GlobalState::setUnsettledPrompts(std::vector<Prompt> value) {
    for (auto& p : value) {
        p.order.back() = false;
    }
    withWriteLock(
        [&](Data& d) { d.unsettled_prompts = std::move(value); },
        Field::UnsettledPrompts
    );
}

void GlobalState::updateUnsettledPrompts(std::vector<Prompt> value) {
    withWriteLock(
        [&](Data& d) { d.unsettled_prompts = std::move(value); },
        Field::UnsettledPrompts
    );
}

void GlobalState::movePrompts() {
    withWriteLock(
        [](Data& d) {
            for (const auto& prompt : d.unsettled_prompts) {
                Segment settled;
                settled.words = prompt.words;
                settled.spacing = prompt.spacing;
                settled.matches = prompt.matches;
                settled.order = prompt.order;
                d.settled_prompts.push_back(std::move(settled));
            }
            d.unsettled_prompts.clear();
        },
        Field::Multiple
    );
}

void GlobalState::setCursor(int value) {
    withWriteLock([&](Data& d) { d.cursor = value; }, Field::Cursor);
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

// --- Individual Attribute Setters: Passage ---

void GlobalState::setPassageWords(std::vector<std::string> value) {
    withWriteLock([&](Data& d) { d.passage.words = std::move(value); }, Field::Passage);
}

void GlobalState::setPassageSpacing(std::vector<std::string> value) {
    withWriteLock([&](Data& d) { d.passage.spacing = std::move(value); }, Field::Passage);
}

void GlobalState::setPassageMatches(std::vector<char> value) {
    withWriteLock([&](Data& d) { d.passage.matches = std::move(value); }, Field::Passage);
}

void GlobalState::setPassageOrder(std::vector<bool> value) {
    withWriteLock([&](Data& d) { d.passage.order = std::move(value); }, Field::Passage);
}

// --- Individual Attribute Setters: Settled Prompts ---

void GlobalState::setSettledPromptWords(std::size_t prompt_idx, std::vector<std::string> value) {
    withWriteLock(
        [prompt_idx, &value](Data& d) { ensureSettledPrompt(d, prompt_idx).words = std::move(value); },
        Field::SettledPrompts
    );
}

void GlobalState::setSettledPromptSpacing(std::size_t prompt_idx, std::vector<std::string> value) {
    withWriteLock(
        [prompt_idx, &value](Data& d) { ensureSettledPrompt(d, prompt_idx).spacing = std::move(value); },
        Field::SettledPrompts
    );
}

void GlobalState::setSettledPromptMatches(std::size_t prompt_idx, std::vector<char> value) {
    withWriteLock(
        [prompt_idx, &value](Data& d) { ensureSettledPrompt(d, prompt_idx).matches = std::move(value); },
        Field::SettledPrompts
    );
}

void GlobalState::setSettledPromptOrder(std::size_t prompt_idx, std::vector<bool> value) {
    withWriteLock(
        [prompt_idx, &value](Data& d) { ensureSettledPrompt(d, prompt_idx).order = std::move(value); },
        Field::SettledPrompts
    );
}

// --- Individual Attribute Setters: Unsettled Prompts ---

void GlobalState::setUnsettledPromptWords(std::size_t prompt_idx, std::vector<std::string> value) {
    withWriteLock(
        [prompt_idx, &value](Data& d) { ensureUnsettledPrompt(d, prompt_idx).words = std::move(value); },
        Field::UnsettledPrompts
    );
}

void GlobalState::setUnsettledPromptSpacing(std::size_t prompt_idx, std::vector<std::string> value) {
    withWriteLock(
        [prompt_idx, &value](Data& d) { ensureUnsettledPrompt(d, prompt_idx).spacing = std::move(value); },
        Field::UnsettledPrompts
    );
}

void GlobalState::setUnsettledPromptMatches(std::size_t prompt_idx, std::vector<char> value) {
    withWriteLock(
        [prompt_idx, &value](Data& d) { ensureUnsettledPrompt(d, prompt_idx).matches = std::move(value); },
        Field::UnsettledPrompts
    );
}

void GlobalState::setUnsettledPromptOrder(std::size_t prompt_idx, std::vector<bool> value) {
    withWriteLock(
        [prompt_idx, &value](Data& d) { ensureUnsettledPrompt(d, prompt_idx).order = std::move(value); },
        Field::UnsettledPrompts
    );
}

void GlobalState::setUnsettledPromptStartIdx(std::size_t prompt_idx, int value) {
    withWriteLock(
        [prompt_idx, value](Data& d) { ensureUnsettledPrompt(d, prompt_idx).start_idx = value; },
        Field::UnsettledPrompts
    );
}

void GlobalState::setUnsettledPromptDiffMatches(std::size_t prompt_idx, std::vector<char> value) {
    withWriteLock(
        [prompt_idx, &value](Data& d) { ensureUnsettledPrompt(d, prompt_idx).diff_matches = std::move(value); },
        Field::UnsettledPrompts
    );
}

void GlobalState::setUnsettledPromptDiffOrder(std::size_t prompt_idx, std::vector<bool> value) {
    withWriteLock(
        [prompt_idx, &value](Data& d) { ensureUnsettledPrompt(d, prompt_idx).diff_order = std::move(value); },
        Field::UnsettledPrompts
    );
}

void GlobalState::setUnsettledPromptPhoneticKeys(std::size_t prompt_idx, std::vector<PhoneticKey> value) {
    withWriteLock(
        [prompt_idx, &value](Data& d) { ensureUnsettledPrompt(d, prompt_idx).phonetic_keys = std::move(value); },
        Field::UnsettledPrompts
    );
}

void GlobalState::setUnsettledPromptTimestamp(std::size_t prompt_idx, std::int64_t value) {
    withWriteLock(
        [prompt_idx, value](Data& d) { ensureUnsettledPrompt(d, prompt_idx).timestamp = value; },
        Field::UnsettledPrompts
    );
}

void GlobalState::setUnsettledPromptStatus(std::size_t prompt_idx, std::string value) {
    withWriteLock(
        [prompt_idx, &value](Data& d) { ensureUnsettledPrompt(d, prompt_idx).status = std::move(value); },
        Field::UnsettledPrompts
    );
}

void GlobalState::setUnsettledPromptQuestionType(std::size_t prompt_idx, std::string value) {
    withWriteLock(
        [prompt_idx, &value](Data& d) { ensureUnsettledPrompt(d, prompt_idx).question_type = std::move(value); },
        Field::UnsettledPrompts
    );
}

void GlobalState::setUnsettledPromptIsFinal(std::size_t prompt_idx, bool value) {
    withWriteLock(
        [prompt_idx, value](Data& d) { ensureUnsettledPrompt(d, prompt_idx).is_final = value; },
        Field::UnsettledPrompts
    );
}

// --- Individual Attribute Setters: Diagnostics ---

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
    if (stateObj.contains("settled_prompts") && stateObj.at("settled_prompts").is_array()) {
        for (const auto& item : stateObj.at("settled_prompts")) {
            if (item.is_object()) {
                next.settled_prompts.push_back(parseSegment(item));
            }
        }
    }
    if (stateObj.contains("unsettled_prompts") && stateObj.at("unsettled_prompts").is_array()) {
        for (const auto& item : stateObj.at("unsettled_prompts")) {
            if (item.is_object()) {
                next.unsettled_prompts.push_back(parsePrompt(item));
            }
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
    if (stateObj.contains("cursor") && stateObj.at("cursor").is_number()) {
        next.cursor = stateObj.at("cursor").get<int>();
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

// Emits ONLY frontend-visible fields: passage, settled_prompts, unsettled_prompts, dialogue_responses, cursor
std::string GlobalState::serializeDiffJson(const Data& prev, const Data& curr) {
    std::vector<std::string> fields;

    if (!clientSegmentEquals(prev.passage, curr.passage)) {
        fields.push_back(R"("passage":)" + serializeClientSegment(curr.passage));
    }
    if (!clientSegmentVecEquals(prev.settled_prompts, curr.settled_prompts)) {
        fields.push_back(R"("settled_prompts":)" + serializeClientSegmentVec(curr.settled_prompts));
    }
    // TODO: replace with myers diff for unsettled prompts
    if (!clientPromptVecEquals(prev.unsettled_prompts, curr.unsettled_prompts)) {
        fields.push_back(R"("unsettled_prompts":)" + serializeClientPromptVec(curr.unsettled_prompts));
    }
    if (prev.dialogue_responses != curr.dialogue_responses) {
        fields.push_back(R"("dialogue_responses":)" + serializeDialogueResponses(curr.dialogue_responses));
    }
    if (prev.cursor != curr.cursor) {
        fields.push_back(R"("cursor":)" + std::to_string(curr.cursor));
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
           R"(,"settled_prompts":)" + serializeClientSegmentVec(data.settled_prompts) +
           R"(,"unsettled_prompts":)" + serializeClientPromptVec(data.unsettled_prompts) +
           R"(,"dialogue_responses":)" + serializeDialogueResponses(data.dialogue_responses) +
           R"(,"cursor":)" + std::to_string(data.cursor) +
           "}}";
}

const char* GlobalState::fieldToString(Field field) {
    switch (field) {
        case Field::Passage:           return "passage";
        case Field::SettledPrompts:    return "settled_prompts";
        case Field::UnsettledPrompts:  return "unsettled_prompts";
        case Field::DialogueResponses: return "dialogue_responses";
        case Field::Cursor:            return "cursor";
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

void incrementCursor(int delta) {
    GlobalState::instance().withWriteLock(
        [delta](GlobalState::Data& d) { d.cursor += delta; },
        GlobalState::Field::Cursor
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
            d.settled_prompts.clear();
            d.unsettled_prompts.clear();
            d.historical_context = {"Sample", "Sample typing/reading test passage.", {}};
            d.cursor = 0;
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
                incrementCursor(1);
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
