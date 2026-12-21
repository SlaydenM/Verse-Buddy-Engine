#pragma once

#include "../global_state.hpp"

#include <string>
#include <vector>

namespace matching {

using Segment = GlobalState::Segment;

struct SegmentPair {
    Segment passage;
    Segment prompt;
};

class MatchingService {
public:
    // Compares prompt_words against GlobalState::passage.words word-by-word,
    // updates both passage.matches and prompt in GlobalState atomically,
    // and returns the matched SegmentPair list.
    std::vector<SegmentPair> find_matches(const std::vector<std::string>& prompt_words);

    std::string join_with_spacing(const std::vector<std::string>& words,
                              const std::vector<std::string>& spacing);
    static std::vector<std::string> split_words(const std::string& text);
    static std::string join_words(const std::vector<std::string>& words);
};

} // namespace matching