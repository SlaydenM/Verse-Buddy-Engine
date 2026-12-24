#pragma once

#include "../global_state.hpp"

#include <string>
#include <vector>

namespace matching {

using Segment = GlobalState::Segment;
using PhoneticKey = GlobalState::PhoneticKey;

struct SegmentPair {
    Segment passage;
    Segment prompt;
};

class MatchingService {
public:
    // Compares prompt_words against GlobalState::passage.words word-by-word,
    // updates both passage.matches and prompt in GlobalState atomically,
    // and returns the matched SegmentPair list.
    std::vector<SegmentPair> find_matches(
                        const std::vector<std::string>& prompt_words,
                        bool is_settled = true);
    void update_state(const std::vector<std::string>& target,
                        const std::vector<char>& full_passage_matches,
                        const std::vector<bool>& full_passage_order,
                        int cursor_pos,
                        const Segment& full_prompt,
                        const std::vector<SegmentPair>& segments);
    std::vector<char> merge_matches(
                        const std::vector<char> matches, 
                        const std::vector<SegmentPair>& segments);

    static std::vector<PhoneticKey> get_phonetic_keys(const std::vector<std::string>& words);
    static std::vector<std::string> split_words(const std::string& text);
    static std::string join_words(const std::vector<std::string>& words);
    static std::string join_with_spacing(const std::vector<std::string>& words, const std::vector<std::string>& spacing);
};

} // namespace matching