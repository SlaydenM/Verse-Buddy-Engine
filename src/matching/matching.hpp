#pragma once

#include "../global_state.hpp"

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
    // Compares prompt_words against GlobalState::passage.words word-by-word.
    // Updates GlobalState::unsettled_prompts directly via updateUnsettledPrompts().
    // When is_settled == true: also calls settlePrompts() to apply diffs into passage
    // and move prompts from unsettled_prompts to settled_prompts.
    std::vector<SegmentPair> find_matches(
                        const std::vector<std::string>& prompt_words,
                        bool is_settled = true);

    // Applies each unsettled prompt's diff_matches and diff_order into passage
    // starting at start_idx, updates cursor, and calls GlobalState::movePrompts().
    void settlePrompts();

    std::vector<char> merge_matches(
                        const std::vector<char> matches,
                        const std::vector<SegmentPair>& segments);

    static std::vector<PhoneticKey> get_phonetic_keys(const std::vector<std::string>& words);
    static std::vector<std::string> split_words(const std::string& text);
    static std::string join_words(const std::vector<std::string>& words);
    static std::string join_with_spacing(const std::vector<std::string>& words, const std::vector<std::string>& spacing);
};

} // namespace matching
