#include "matching.hpp"

#include <algorithm>
#include <iostream>
#include <sstream>

namespace matching {

std::vector<std::string> MatchingService::split_words(const std::string& text) {
    std::vector<std::string> words;
    std::istringstream iss(text);
    std::string word;
    while (iss >> word) {
        words.push_back(std::move(word));
    }
    return words;
}

std::vector<SegmentPair> MatchingService::find_matches(
    const std::vector<std::string>& prompt_words) {
    const Segment target_passage = GlobalState::instance().getPassage();
    const std::size_t compare_len = std::min(prompt_words.size(), target_passage.words.size());

    SegmentPair pair;

    // Passage side
    pair.passage.start_idx = 0;
    pair.passage.end_idx = static_cast<int>(compare_len);
    pair.passage.words.reserve(compare_len);
    pair.passage.matches.reserve(compare_len);

    // Prompt side
    pair.prompt.start_idx = 0;
    pair.prompt.end_idx = static_cast<int>(prompt_words.size());
    pair.prompt.words = prompt_words;
    pair.prompt.spacing.reserve(prompt_words.size());
    pair.prompt.matches.reserve(prompt_words.size());
    pair.prompt.order.assign(prompt_words.size(), true);

    for (std::size_t i = 0; i < prompt_words.size(); ++i) {
        if (i > 0) pair.prompt.text += ' ';
        pair.prompt.text += prompt_words[i];
        pair.prompt.spacing.push_back(i + 1 < prompt_words.size() ? " " : "");

        if (i < compare_len) {
            const char code = (prompt_words[i] == target_passage.words[i]) ? 'C' : 'I';
            pair.passage.words.push_back(target_passage.words[i]);
            pair.passage.matches.push_back(code);
            pair.prompt.matches.push_back(code);
        } else {
            pair.prompt.matches.push_back('I');
        }
    }

    // Atomically update passage matches + prompt segment in one diff push
    GlobalState::instance().withWriteLock(
        [&](GlobalState::Data& d) {
            d.passage.matches = pair.passage.matches;
            d.passage.start_idx = pair.passage.start_idx;
            d.passage.end_idx = pair.passage.end_idx;
            d.prompt = pair.prompt;
        },
        GlobalState::Field::Multiple
    );

    std::cout << "[Matching] Compared " << compare_len << " word(s)" << std::endl;

    std::vector<SegmentPair> results;
    if (!prompt_words.empty()) {
        results.push_back(std::move(pair));
    }
    return results;
}

} // namespace matching