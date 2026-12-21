#pragma once

#include <string>
#include <vector>

/* Represents one contiguous aligned chunk of pattern P inside target T. */
struct Segment {
    int p_start;                         // 0-based start index in P (inclusive)
    int p_end;                           // 0-based end index in P (exclusive)
    int t_start;                         // 0-based start index in T (inclusive)
    int t_end;                           // 0-based end index in T (exclusive)
    std::vector<std::string> p_aligned;  // Aligned words of P (with "-" for gaps)
    std::vector<std::string> t_aligned;  // Aligned words of T (with "-" for gaps)
};

/* Full output of the spliced semi-global alignment. */
struct AlignmentResult {
    int score;
    std::vector<Segment> segments;
};

/*
 * Finds the best fit of a short `pattern` inside a large `target`, allowing
 * free leading/trailing gaps in `target` and flat-cost jumps across large gaps.
 *
 * Time Complexity:  O(len(pattern) * len(target))
 * Space Complexity: O(len(pattern) * len(target))
 */
AlignmentResult spliced_semi_global_align(
    const std::vector<std::string>& target,
    const std::vector<std::string>& pattern,
    int match_score = 2,
    int mismatch_penalty = 1,
    int gap_penalty = 1,
    int jump_penalty = 4,
    bool allow_backward_jumps = false
);

/* Helper to join a vector of words with single spaces for display. */
std::string join_words(const std::vector<std::string>& words);

/* Helper to display alignment segments cleanly. */
void print_result(
    const std::vector<std::string>& target,
    const std::vector<std::string>& pattern,
    const AlignmentResult& res
);