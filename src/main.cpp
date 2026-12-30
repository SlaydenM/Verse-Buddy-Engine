#include "global_state.hpp"
#include "asr.hpp"
#include "dialogue/dialogue.hpp"
#include "matching/matching.hpp"
#include "session.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <functional>
#include <string_view>
#include <boost/algorithm/string/join.hpp>
#include <thread>
#include <chrono>

using PhoneticKey = GlobalState::PhoneticKey;
using SegmentTarget = GlobalState::SegmentTarget;

namespace {

std::string buildNextText(const GlobalState::Data& state) {
    const auto& words = state.passage.words;
    const auto& spacing = state.passage.spacing;
    const std::size_t start = static_cast<std::size_t>(
        std::clamp(state.cursor_a, 0, static_cast<int>(words.size())));
    const bool has_spacing = spacing.size() == words.size();

    std::string out;
    for (std::size_t i = start; i < words.size(); ++i) {
        std::cout << "Adding word: " << words[i] << std::endl;
        out += std::string(words[i]);
        if (has_spacing) {
            out += spacing[i];
        } else if (i + 1 < words.size()) {
            out += ' ';
        }
    }
    return out;
}

std::string extractTrailingRedWords(const GlobalState::Segment& prompt) {
    const auto& words = prompt.words;
    const auto& matches = prompt.matches;
    if (words.empty() || matches.size() != words.size()) {
        return {};
    }

    const std::size_t end = words.size();
    std::size_t start = end;
    while (start > 0 && matches[start - 1] == 'I') {
        --start;
    }
    if (start == end) {
        return {};
    }

    std::string out;
    for (std::size_t i = start; i < end; ++i) {
        if (i > start) {
            out += ' ';
        }
        out += words[i];
    }
    return out;
}

} // namespace


int main() {
    try {
        const std::string model_dir = "/models/sherpa-onnx-streaming-zipformer-en-2023-06-26";

        asr::AsrService asr_service(model_dir);
        std::mutex dialogue_manager_mutex;
        std::shared_ptr<dialogue::DialogueManager> dialogue_manager;
        matching::MatchingService matching_service;
        session::Session ws_session("0.0.0.0", 8080);

        std::atomic<bool> session_active{false};
        std::atomic<bool> dialogue_busy{false};
        std::atomic<bool> dialogue_warmed{false};
        std::jthread dialogue_thread;

        session::Session::Handlers session_handlers;
        dialogue::DialogueManager::Handlers dialogue_handlers;

        // Dialogue handlers (assigned before ws_session.run() so onConnect copies them)
        dialogue_handlers.onResponseStream = [&](const std::string_view delta) {
            ws_session.send(delta);
        };

        // Route tentative (unsettled) matches directly to WebSocket without mutating GlobalState
        matching_service.set_tentative_callback([&ws_session](const std::string& json) {
            ws_session.sendJson(json);
        });

        // Session handlers
        session_handlers.onConnect = [&]() {
            const auto passage = GlobalState::instance().getPassage();
            std::vector<PhoneticKey> keys = matching_service.get_phonetic_keys(passage.words);

            GlobalState::instance().setSegmentPhoneticKeys(SegmentTarget::Passage, keys);

            const std::string passage_text =
                matching::MatchingService::join_with_spacing(passage.words, passage.spacing);
            auto dm = std::make_shared<dialogue::DialogueManager>(
                "host.docker.internal:8081", passage_text);
            dm->setHandlers(dialogue_handlers);
            {
                std::lock_guard<std::mutex> lock(dialogue_manager_mutex);
                dialogue_manager = std::move(dm);
                dialogue_warmed.store(false);
            }

            std::cout << "[Main] Client initialized GlobalState ("
                      << passage.words.size()
                      << " target words loaded)." << std::endl;
        };

        session_handlers.onDisconnect = [&]() {
            session_active.store(false);
            if (asr_service.isActive()) {
                asr_service.stop();
            }
            std::cout << "[Main] Client disconnected; session cleaned up." << std::endl;
        };

        session_handlers.onStartSession = [&]() -> bool {
            // Load ASR model on start_session and prepare to intercept audio chunks
            bool ready = asr_service.start();
            session_active.store(true);
            std::cout << "[Main] Session started (ASR ready: "
                      << (ready ? "yes" : "no") << ")." << std::endl;
            return ready;
        };

        session_handlers.onStopSession = [&]() {
            session_active.store(false);
            auto final_res = asr_service.stop();
            if (final_res.has_transcript) {
                auto words = matching::MatchingService::split_words(final_res.text);
                matching_service.find_matches(words);
            }
            std::cout << "[Main] Session stopped." << std::endl;
        };

        session_handlers.onReset = [&]() {
            if (asr_service.isActive()) {
                asr_service.reset();
            }
            std::cout << "[Main] Session and GlobalState reset." << std::endl;
        };

        session_handlers.onAudio = [&](const void* data, std::size_t bytes) {
            if (!session_active.load() || !asr_service.isActive()) {
                return;
            }
            auto res = asr_service.processAudio(data, bytes);
            if (res.has_transcript) {
                auto words = matching::MatchingService::split_words(res.text);
                matching_service.find_matches(words, res.is_final);
            }
        };

        auto dispatchDialogueQuestion = [&](const std::string& question) {
            if (question.empty()) {
                return;
            }
            if (dialogue_busy.exchange(true)) {
                ws_session.sendJson(R"({"type":"error","message":"Dialogue is still streaming a response."})");
                return;
            }

            std::shared_ptr<dialogue::DialogueManager> dm;
            {
                std::lock_guard<std::mutex> lock(dialogue_manager_mutex);
                dm = dialogue_manager;
            }
            if (!dm) {
                ws_session.sendJson(R"({"type":"error","message":"No passage loaded for DialogueManager yet."})");
                ws_session.sendJson(R"({"type":"dialogue_done"})");
                dialogue_busy.store(false);
                return;
            }

            const std::string next_text = buildNextText(GlobalState::instance().snapshot());
            std::cout << "[Main] Dialogue question: " << question << std::endl;
            std::cout << "[Main] Next text: " << next_text << std::endl;

            ws_session.sendJson(nlohmann::json{
                {"type", "dialogue_start"},
                {"question", question}
            }.dump());

            if (dialogue_thread.joinable()) {
                dialogue_thread.join();
            }
            dialogue_thread = std::jthread([dm, &ws_session, &dialogue_busy, &dialogue_warmed, next_text, question]() {
                try {
                    if (!dialogue_warmed.load()) {
                        dm->wait_for_server();
                        dm->warm_prefix_cache();
                        dialogue_warmed.store(true);
                    }
                    dm->stream_response(next_text, question);
                } catch (const std::exception& e) {
                    dialogue_warmed.store(false);
                    std::cerr << "[Main] Dialogue error: " << e.what() << std::endl;
                    ws_session.sendJson(nlohmann::json{
                        {"type", "error"},
                        {"message", e.what()}
                    }.dump());
                }
                ws_session.sendJson(R"({"type":"dialogue_done"})");
                dialogue_busy.store(false);
            });
        };

        session_handlers.onQuestion = [&](const std::string& question) {
            dispatchDialogueQuestion(question);
        };

        session_handlers.onInput = [&](const std::vector<std::string>& words, bool is_settled) {
            matching_service.find_matches(words, is_settled);

            if (!is_settled) {
                return;
            }

            const auto snapshot = GlobalState::instance().snapshot();
            if (snapshot.prompts.empty()) {
                return;
            }

            const std::string trailing_red = extractTrailingRedWords(snapshot.prompts.back());
            if (!trailing_red.empty()) {
                std::cout << "[Main] Routing trailing red prompt words to dialogue: "
                          << trailing_red << std::endl;
                dispatchDialogueQuestion(trailing_red);
            }
        };

        ws_session.setHandlers(std::move(session_handlers));

        ws_session.run(); // Must run last after dialogue handlers are set

    } catch (const std::exception& e) {
        std::cerr << "Fatal: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}