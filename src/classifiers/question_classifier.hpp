#pragma once

#include "../global_state.hpp"

#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

namespace classifiers {

using Prompt = GlobalState::Prompt;

class QuestionClassifier {
public:
    using ClassifiedCallback = std::function<void(const Prompt&)>;

    QuestionClassifier() = default;
    ~QuestionClassifier();

    QuestionClassifier(const QuestionClassifier&) = delete;
    QuestionClassifier& operator=(const QuestionClassifier&) = delete;

    // Sleeps 5s (interruptible via stop_token). Returns true if words[0] starts with "wh".
    static bool is_question(Prompt prompt, std::stop_token stop_token = {});

    // Spawns a dedicated jthread for this prompt, updates status in GlobalState
    // ("QUESTION" or "MATCH"), and invokes on_classified if not cancelled.
    void classify_prompt(Prompt prompt, ClassifiedCallback on_classified = nullptr);

    // Immediately requests cancellation for the active thread classifying `prompt`.
    void cancel_prompt(const Prompt& prompt);

    // Immediately requests cancellation for all active classification threads.
    void cancel_all();

private:
    struct ActiveJob {
        Prompt prompt;
        std::jthread thread;
    };

    void prune_finished_locked();

    std::mutex jobs_mutex_;
    std::vector<std::shared_ptr<ActiveJob>> active_jobs_;
};

} // namespace classifiers
