#include "question_classifier.hpp"

#include <cctype>
#include <chrono>
#include <string>
#include <thread>

namespace classifiers {

bool QuestionClassifier::is_question(Prompt prompt) {
    std::this_thread::sleep_for(std::chrono::seconds(5));

    if (prompt.words.empty() || prompt.words[0].size() < 2) {
        return false;
    }

    const char c0 = static_cast<char>(std::tolower(static_cast<unsigned char>(prompt.words[0][0])));
    const char c1 = static_cast<char>(std::tolower(static_cast<unsigned char>(prompt.words[0][1])));
    return c0 == 'w' && c1 == 'h';
}

void QuestionClassifier::classify_prompt(Prompt prompt) {
    std::thread([prompt = std::move(prompt)]() mutable {
        const bool question = is_question(prompt);
        const std::string status = question ? "QUESTION" : "MATCH";
        prompt.status = status;

        GlobalState::instance().withWriteLock(
            [&](GlobalState::Data& d) {
                for (auto& existing : d.unsettled_prompts) {
                    const bool same_prompt =
                        (prompt.timestamp != 0 && existing.timestamp == prompt.timestamp &&
                         existing.words == prompt.words && existing.start_idx == prompt.start_idx) ||
                        (prompt.timestamp == 0 && existing.words == prompt.words &&
                         existing.start_idx == prompt.start_idx);
                    if (same_prompt) {
                        existing.status = status;
                        return;
                    }
                }
            },
            GlobalState::Field::UnsettledPrompts
        );
    }).detach();
}

} // namespace classifiers
