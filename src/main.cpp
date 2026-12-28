#include "global_state.hpp"
#include "asr.hpp"
#include "dialogue/dialogue.hpp"
#include "matching/matching.hpp"
#include "session.hpp"

#include <atomic>
#include <iostream>
#include <string>
#include <vector>

using PhoneticKey = GlobalState::PhoneticKey;
using SegmentTarget = GlobalState::SegmentTarget;


int main() {
    try {
        const std::string model_dir = "/models/sherpa-onnx-streaming-zipformer-en-2023-06-26";

        asr::AsrService asr_service(model_dir);
        dialogue::DialogueManager dialogue_manager;
        matching::MatchingService matching_service;
        session::Session ws_session("0.0.0.0", 8080);

        std::atomic<bool> session_active{false};

        session::Session::Handlers session_handlers;
        dialogue::DialogueManager::Handlers dialogue_handlers;

        session_handlers.onConnect = [&]() {
            std::vector<std::string> words = GlobalState::instance().getPassage().words;
            std::vector<PhoneticKey> keys = matching_service.get_phonetic_keys(words);

            GlobalState::instance().setSegmentPhoneticKeys(SegmentTarget::Passage, keys);

            std::cout << "[Main] Client initialized GlobalState ("
                      << GlobalState::instance().getPassage().words.size()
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

        session_handlers.onPrompt = [&](const std::vector<std::string>& words, bool is_settled) {
            matching_service.find_matches(words, is_settled);
        };

        // session_handlers.onQuestion = [&](const std::string& question) {
        //     dialogue_manager.handleQuestion(question);
        // };

        ws_session.setHandlers(std::move(session_handlers));
        ws_session.run();


        dialogue_handlers.onResponseStream = [&]() {
            std::cout << "[Main] Dialogue stream." << std::endl;
            // stream directly with session
        };

        dialogue_handlers.onResponseComplete = [&]() {
            std::cout << "[Main] Response complete." << std::endl;
            // update state => update session
        };

        dialogue_manager.setHandlers(std::move(dialogue_handlers));
        // dialogue_manager.run();
    } catch (const std::exception& e) {
        std::cerr << "Fatal: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}