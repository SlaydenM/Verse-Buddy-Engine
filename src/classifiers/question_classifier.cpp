#include "question_classifier.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <string>
#include <thread>

namespace classifiers {

namespace {

bool matches_prompt_identity(const Prompt& a, const Prompt& b) {
    if (a.timestamp != 0 || b.timestamp != 0) {
        return a.timestamp == b.timestamp && a.words == b.words && a.start_idx == b.start_idx;
    }
    return a.words == b.words && a.start_idx == b.start_idx;
}

} // namespace

QuestionClassifier::~QuestionClassifier() {
    cancel_all();
}

bool QuestionClassifier::is_question(Prompt prompt, std::stop_token stop_token) {
    std::mutex sleep_mutex;
    std::condition_variable_any cv;
    std::unique_lock<std::mutex> lock(sleep_mutex);

    const bool stopped = cv.wait_for(
        lock,
        stop_token,
        std::chrono::seconds(1),
        [&stop_token] { return stop_token.stop_requested(); }
    );
    if (stopped || stop_token.stop_requested()) {
        return false;
    }

    if (prompt.words.empty() || prompt.words[0].size() < 2) {
        return false;
    }

    const char c0 = static_cast<char>(std::tolower(static_cast<unsigned char>(prompt.words[0][0])));
    const char c1 = static_cast<char>(std::tolower(static_cast<unsigned char>(prompt.words[0][1])));
    return c0 == 'w' && c1 == 'h';
}

void QuestionClassifier::prune_finished_locked() {
    // Only erase jobs that are no longer joinable so we never join under jobs_mutex_.
    active_jobs_.erase(
        std::remove_if(
            active_jobs_.begin(),
            active_jobs_.end(),
            [](const std::shared_ptr<ActiveJob>& j) { return !j->thread.joinable(); }
        ),
        active_jobs_.end()
    );
}

void QuestionClassifier::classify_prompt(Prompt prompt, ClassifiedCallback on_classified) {
    // Cancel any existing job for the same prompt identity before starting a new one.
    cancel_prompt(prompt);

    auto job = std::make_shared<ActiveJob>();
    job->prompt = prompt;

    // Hold jobs_mutex_ across jthread assignment so the worker cannot inspect/detach
    // job->thread before assignment completes.
    std::lock_guard<std::mutex> lock(jobs_mutex_);
    prune_finished_locked();
    active_jobs_.push_back(job);

    job->thread = std::jthread(
        [this, job, prompt = std::move(prompt), cb = std::move(on_classified)](std::stop_token stop_token) mutable {
            const bool question = is_question(prompt, stop_token);
            if (stop_token.stop_requested()) {
                return;
            }

            const std::string status = question ? "QUESTION" : "MATCH";
            prompt.status = status;

            bool updated = false;
            GlobalState::instance().withWriteLock(
                [&](GlobalState::Data& d) {
                    for (auto& existing : d.unsettled_prompts) {
                        if (matches_prompt_identity(existing, prompt)) {
                            existing.status = status;
                            prompt = existing;
                            updated = true;
                            return;
                        }
                    }
                },
                GlobalState::Field::UnsettledPrompts
            );

            // Detach and remove completed job handle before invoking callback.
            std::shared_ptr<ActiveJob> self_ref;
            {
                std::lock_guard<std::mutex> lock_inner(jobs_mutex_);
                auto it = std::find(active_jobs_.begin(), active_jobs_.end(), job);
                if (it != active_jobs_.end()) {
                    self_ref = std::move(*it);
                    active_jobs_.erase(it);
                }
                if (self_ref && self_ref->thread.joinable()) {
                    self_ref->thread.detach();
                }
            }

            if (updated && !stop_token.stop_requested() && cb) {
                cb(prompt);
            }
        }
    );
}

void QuestionClassifier::cancel_prompt(const Prompt& prompt) {
    std::vector<std::shared_ptr<ActiveJob>> to_cancel;
    {
        std::lock_guard<std::mutex> lock(jobs_mutex_);
        auto it = active_jobs_.begin();
        while (it != active_jobs_.end()) {
            if (matches_prompt_identity((*it)->prompt, prompt)) {
                to_cancel.push_back(std::move(*it));
                it = active_jobs_.erase(it);
            } else {
                ++it;
            }
        }
    }

    for (auto& job : to_cancel) {
        job->thread.request_stop();
    }
    for (auto& job : to_cancel) {
        if (job->thread.joinable() && job->thread.get_id() != std::this_thread::get_id()) {
            job->thread.join();
        }
    }
}

void QuestionClassifier::cancel_all() {
    std::vector<std::shared_ptr<ActiveJob>> to_cancel;
    {
        std::lock_guard<std::mutex> lock(jobs_mutex_);
        to_cancel.swap(active_jobs_);
    }

    for (auto& job : to_cancel) {
        job->thread.request_stop();
    }
    for (auto& job : to_cancel) {
        if (job->thread.joinable() && job->thread.get_id() != std::this_thread::get_id()) {
            job->thread.join();
        }
    }
}

} // namespace classifiers
