#pragma once

#include "../classifiers/question_classifier.hpp"
#include "../global_state.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace matching {

using Segment = GlobalState::Segment;
using Prompt = GlobalState::Prompt;
using PhoneticKey = GlobalState::PhoneticKey;

struct SegmentPair {
    Segment passage;
    Segment prompt;
    int passage_start_idx = 0;
    int passage_end_idx = 0;
    int prompt_start_idx = 0;
    int prompt_end_idx = 0;
};

class MatchingService {
public:
    using QuestionCallback = std::function<void(const std::string& question)>;

    ~MatchingService();

    void set_question_callback(QuestionCallback callback);
    void set_auto_settle(bool enabled);
    bool is_auto_settle() const;
    void cancel_all_classifications();

    // Compares prompt_words against GlobalState::passage.words word-by-word.
    // Reconciles aligned prompts against existing GlobalState::unsettled_prompts
    // by index (words, matches, diff_matches equality), cancels changed/removed
    // classifier threads, and starts classification for new/changed prompts.
    // When is_final == true: settles already-classified prompts immediately and
    // marks still-PENDING prompts to settle as soon as classification finishes.
    std::vector<SegmentPair> find_matches(
                        const std::vector<std::string>& prompt_words,
                        bool is_final = false);

    // Settles a single classified prompt (MATCH applies diffs + moves to settled_prompts;
    // QUESTION removes from unsettled_prompts + invokes question_callback_).
    // Returns true if the prompt was settled and removed from unsettled_prompts.
    bool settle_prompt(const Prompt& target);

    // Settles every currently classified prompt in unsettled_prompts.
    void settlePrompts();

    std::vector<char> merge_matches(
                        const std::vector<char> matches,
                        const std::vector<SegmentPair>& segments);

    static std::vector<PhoneticKey> get_phonetic_keys(const std::vector<std::string>& words);
    static std::vector<std::string> split_words(const std::string& text);
    static std::string join_words(const std::vector<std::string>& words);
    static std::string join_with_spacing(const std::vector<std::string>& words, const std::vector<std::string>& spacing);

private:
    std::int64_t next_timestamp_ms();
    void handle_prompt_classified(const Prompt& classified);

    classifiers::QuestionClassifier classifier_;
    QuestionCallback question_callback_;
    std::atomic<bool> auto_settle_{false};

    std::mutex ts_mutex_;
    std::int64_t last_timestamp_ms_ = 0;
};

} // namespace matching
