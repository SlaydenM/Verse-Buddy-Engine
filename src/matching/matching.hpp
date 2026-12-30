#pragma once

#include "../global_state.hpp"

#include <functional>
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
    using TentativeCallback = std::function<void(const std::string& json)>;

    // Registers a direct WebSocket callback used to send tentative matches/order
    // for unsettled inputs without mutating GlobalState.
    void set_tentative_callback(TentativeCallback callback);

    // Compares prompt_words against GlobalState::passage.words word-by-word.
    // When is_settled == false: emits tentative matches/order via tentative_callback_
    // without modifying GlobalState.
    // When is_settled == true: updates GlobalState atomically (triggering state_update).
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

private:
    TentativeCallback tentative_callback_;
};

} // namespace matching