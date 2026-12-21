#include "matching.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

// ============================================================================
// Test harness & structural invariant verifier
// ============================================================================

struct SegmentExpectation {
    int p_start;
    int p_end;
    int t_start;
    int t_end;
};

struct AlignParams {
    int match_score = 2;
    int mismatch_penalty = 1;
    int gap_penalty = 1;
    int jump_penalty = 4;
    bool allow_backward_jumps = false;
};

struct TestStats {
    int passed = 0;
    int failed = 0;
    bool verbose = false;
};

/*
 * Validates structural and scoring invariants that must hold for every alignment:
 *   1. Empty inputs return score 0 and 0 segments.
 *   2. Non-empty inputs partition pattern[0..M) contiguously across segments.
 *   3. All coordinates stay in bounds and p_aligned.size() == t_aligned.size().
 *   4. Forward-only alignments have strictly increasing target spans across jumps.
 *   5. When neither input contains the literal gap token "-", recomputing the score
 *      and stripping gaps from p_aligned/t_aligned reproduces res.score and the
 *      original word slices.
 */
std::string check_invariants(
    const std::vector<std::string>& target,
    const std::vector<std::string>& pattern,
    const AlignmentResult& res,
    const AlignParams& params
) {
    int M = static_cast<int>(pattern.size());
    int N = static_cast<int>(target.size());

    if (M == 0 || N == 0) {
        if (res.score != 0 || !res.segments.empty()) {
            return "expected score=0 and 0 segments for empty input";
        }
        return "";
    }

    if (res.segments.empty()) {
        return "expected at least one segment for non-empty input";
    }

    if (res.segments.front().p_start != 0 || res.segments.back().p_end != M) {
        return "segments do not cover [0, M) completely";
    }

    bool has_literal_dash =
        (std::find(target.begin(), target.end(), "-") != target.end()) ||
        (std::find(pattern.begin(), pattern.end(), "-") != pattern.end());
    int recomputed_score = 0;

    for (std::size_t idx = 0; idx < res.segments.size(); ++idx) {
        const Segment& seg = res.segments[idx];

        if (seg.p_start < 0 || seg.p_start >= seg.p_end || seg.p_end > M) {
            return "invalid p bounds in segment " + std::to_string(idx);
        }
        if (seg.t_start < 0 || seg.t_start > seg.t_end || seg.t_end > N) {
            return "invalid t bounds in segment " + std::to_string(idx);
        }
        if (seg.p_aligned.size() != seg.t_aligned.size() || seg.p_aligned.empty()) {
            return "aligned vector length mismatch in segment " + std::to_string(idx);
        }

        if (idx > 0) {
            const Segment& prev = res.segments[idx - 1];
            if (prev.p_end != seg.p_start) {
                return "gap or overlap in pattern indices between segments";
            }
            if (!params.allow_backward_jumps && prev.t_end >= seg.t_start) {
                return "forward-only alignment jumped backward or overlapped target";
            }
            recomputed_score -= params.jump_penalty;
        }

        if (!has_literal_dash) {
            std::vector<std::string> p_raw;
            std::vector<std::string> t_raw;
            for (std::size_t k = 0; k < seg.p_aligned.size(); ++k) {
                const std::string& pw = seg.p_aligned[k];
                const std::string& tw = seg.t_aligned[k];
                if (pw == "-" && tw == "-") {
                    return "both aligned vectors contain '-' at the same column";
                }
                if (pw == "-") {
                    t_raw.push_back(tw);
                    recomputed_score -= params.gap_penalty;
                } else if (tw == "-") {
                    p_raw.push_back(pw);
                    recomputed_score -= params.gap_penalty;
                } else {
                    p_raw.push_back(pw);
                    t_raw.push_back(tw);
                    recomputed_score += (pw == tw) ? params.match_score : -params.mismatch_penalty;
                }
            }
            std::vector<std::string> p_expected(pattern.begin() + seg.p_start,
                                                pattern.begin() + seg.p_end);
            std::vector<std::string> t_expected(target.begin() + seg.t_start,
                                                target.begin() + seg.t_end);
            if (p_raw != p_expected) {
                return "p_aligned does not reconstruct pattern slice in segment " + std::to_string(idx);
            }
            if (t_raw != t_expected) {
                return "t_aligned does not reconstruct target slice in segment " + std::to_string(idx);
            }
        }
    }

    if (!has_literal_dash && recomputed_score != res.score) {
        return "recomputed score " + std::to_string(recomputed_score) +
               " != reported score " + std::to_string(res.score);
    }

    return "";
}

void run_test(
    TestStats& stats,
    const std::string& name,
    const std::vector<std::string>& target,
    const std::vector<std::string>& pattern,
    const AlignParams& params,
    int expected_score,
    const std::vector<SegmentExpectation>& expected_segments
) {
    AlignmentResult res = spliced_semi_global_align(
        target,
        pattern,
        params.match_score,
        params.mismatch_penalty,
        params.gap_penalty,
        params.jump_penalty,
        params.allow_backward_jumps
    );

    std::ostringstream err;
    std::string inv_err = check_invariants(target, pattern, res, params);
    if (!inv_err.empty()) {
        err << "invariant failed: " << inv_err;
    } else if (res.score != expected_score) {
        err << "expected score " << expected_score << ", got " << res.score;
    } else if (res.segments.size() != expected_segments.size()) {
        err << "expected " << expected_segments.size() << " segment(s), got "
            << res.segments.size();
    } else {
        for (std::size_t idx = 0; idx < expected_segments.size(); ++idx) {
            const Segment& got = res.segments[idx];
            const SegmentExpectation& exp = expected_segments[idx];
            if (got.p_start != exp.p_start || got.p_end != exp.p_end ||
                got.t_start != exp.t_start || got.t_end != exp.t_end) {
                err << "segment " << idx << " mismatch: expected P["
                    << exp.p_start << ":" << exp.p_end << "] -> T["
                    << exp.t_start << ":" << exp.t_end << "], got P["
                    << got.p_start << ":" << got.p_end << "] -> T["
                    << got.t_start << ":" << got.t_end << "]";
                break;
            }
        }
    }

    if (err.str().empty()) {
        ++stats.passed;
        if (stats.verbose) {
            std::cout << "[PASS] " << name << "\n";
            print_result(target, pattern, res);
        }
    } else {
        ++stats.failed;
        std::cout << "[FAIL] " << name << ": " << err.str() << "\n";
        print_result(target, pattern, res);
    }
}

void run_invariant_and_perf_test(
    TestStats& stats,
    const std::string& name,
    const std::vector<std::string>& target,
    const std::vector<std::string>& pattern,
    const AlignParams& params,
    int min_expected_segments,
    int expected_score
) {
    auto start = std::chrono::steady_clock::now();
    AlignmentResult res = spliced_semi_global_align(
        target,
        pattern,
        params.match_score,
        params.mismatch_penalty,
        params.gap_penalty,
        params.jump_penalty,
        params.allow_backward_jumps
    );
    auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start
    ).count();

    std::string inv_err = check_invariants(target, pattern, res, params);
    if (!inv_err.empty() ||
        res.score != expected_score ||
        static_cast<int>(res.segments.size()) < min_expected_segments) {
        ++stats.failed;
        std::cout << "[FAIL] " << name << " (" << elapsed_ms << " ms): ";
        if (!inv_err.empty()) {
            std::cout << inv_err;
        } else {
            std::cout << "score=" << res.score << " (expected " << expected_score
                      << "), segments=" << res.segments.size()
                      << " (min " << min_expected_segments << ")";
        }
        std::cout << "\n";
        print_result(target, pattern, res);
    } else {
        ++stats.passed;
        std::cout << "[PASS] " << name << " (" << elapsed_ms << " ms, score="
                  << res.score << ", segments=" << res.segments.size() << ")\n";
    }
}

int main(int argc, char* argv[]) {
    bool verbose = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--verbose" || arg == "-v") {
            verbose = true;
        }
    }

    const std::vector<std::string> text = {
        "the", "quick", "brown", "fox", "jumps", "over",
        "the", "lazy", "dog", "in", "the", "quiet", "forest"
    };

    // Original 5 demonstration cases (adapted to word vectors)
    std::cout << "=== Original Demo Cases ===\n";
    // Single fuzzy match (1 skipped word: 'brown' omitted)
    AlignmentResult res1 = spliced_semi_global_align(text, {"quick", "fox", "jumps"});
    print_result(text, {"quick", "fox", "jumps"}, res1);

    // Split match across a large gap ('quick brown' at start, 'quiet forest' at end)
    AlignmentResult res2 = spliced_semi_global_align(text, {"quick", "brown", "quiet", "forest"});
    print_result(text, {"quick", "brown", "quiet", "forest"}, res2);

    // Out-of-order split ('quiet forest' then 'quick brown') with backward jumps enabled
    AlignmentResult res3 = spliced_semi_global_align(
        text, {"quiet", "forest", "quick", "brown"}, 2, 1, 1, 4, true
    );
    print_result(text, {"quiet", "forest", "quick", "brown"}, res3);

    // Repeated pattern match ('the' repeated multiple times)
    AlignmentResult res4 = spliced_semi_global_align(text, {"the", "the", "the"});
    print_result(text, {"the", "the", "the"}, res4);

    AlignmentResult res5 = spliced_semi_global_align(
        text, {"the", "quick", "brown", "blah", "blah", "blah", "blah", "blah", "blah"}
    );
    print_result(text, {"the", "quick", "brown", "blah", "blah", "blah", "blah", "blah", "blah"}, res5);

    // Automated assertion suite
    TestStats stats{0, 0, verbose};
    const AlignParams def{};
    AlignParams back{};
    back.allow_backward_jumps = true;

    std::cout << "=== Running Automated Test Suite ===\n";

    // 1. Original 5 demo cases verified with exact expectations
    run_test(stats, "orig_fuzzy_skipped_brown", text, {"quick", "fox", "jumps"}, def, 5, {{0, 3, 1, 5}});
    run_test(stats, "orig_split_quick_forest", text, {"quick", "brown", "quiet", "forest"}, def, 4,
             {{0, 2, 1, 3}, {2, 4, 11, 13}});
    run_test(stats, "orig_backward_forest_quick", text, {"quiet", "forest", "quick", "brown"}, back, 4,
             {{0, 2, 11, 13}, {2, 4, 1, 3}});
    run_test(stats, "orig_repeated_the_the_the", text, {"the", "the", "the"}, def, 1,
             {{0, 3, 6, 11}});
    run_test(stats, "orig_trailing_garbage_blah", text,
             {"the", "quick", "brown", "blah", "blah", "blah", "blah", "blah", "blah"}, def,
             0, {{0, 9, 0, 3}});

    // 2. Empty and single-word edge cases
    run_test(stats, "empty_both", {}, {}, def, 0, {});
    run_test(stats, "empty_pattern", text, {}, def, 0, {});
    run_test(stats, "empty_target", {}, {"alpha", "beta"}, def, 0, {});
    run_test(stats, "single_word_exact", {"alpha"}, {"alpha"}, def, 2, {{0, 1, 0, 1}});
    run_test(stats, "single_word_at_start", {"a", "b", "c", "d"}, {"a"}, def, 2, {{0, 1, 0, 1}});
    run_test(stats, "single_word_in_middle", {"xyz", "alpha", "bcd"}, {"alpha"}, def, 2, {{0, 1, 1, 2}});
    run_test(stats, "single_word_at_end", {"a", "b", "c", "d"}, {"d"}, def, 2, {{0, 1, 3, 4}});
    run_test(stats, "single_word_mismatch_ties_col0", {"foo", "bar"}, {"baz"}, def, -1, {{0, 1, 0, 0}});
    run_test(stats, "single_word_duplicate_picks_leftmost", {"a", "b", "a", "b"}, {"b"}, def, 2, {{0, 1, 1, 2}});

    // 3. Exact sub-sequence matches (position and tie-breaking)
    run_test(stats, "exact_start", text, {"the", "quick"}, def, 4, {{0, 2, 0, 2}});
    run_test(stats, "exact_middle", text, {"lazy", "dog"}, def, 4, {{0, 2, 7, 9}});
    run_test(stats, "exact_end", text, {"quiet", "forest"}, def, 4, {{0, 2, 11, 13}});
    run_test(stats, "exact_full_equal", {"hello", "world"}, {"hello", "world"}, def, 4, {{0, 2, 0, 2}});
    run_test(stats, "exact_duplicate_picks_leftmost", {"cat", "dog", "cat", "dog"}, {"cat", "dog"}, def, 4,
             {{0, 2, 0, 2}});

    // 4. Fuzzy matching: substitutions, deletions, insertions, transpositions
    run_test(stats, "case_sensitive_mismatch", {"Hello", "World"}, {"hello", "World"}, def, 1, {{0, 2, 0, 2}});
    run_test(stats, "single_substitution", text, {"quick", "red", "fox"}, def, 3, {{0, 3, 1, 4}});
    run_test(stats, "deletion_in_pattern", text, {"the", "brown", "fox"}, def, 5, {{0, 3, 0, 4}});
    run_test(stats, "insertion_in_pattern", text, {"the", "very", "quick", "brown"}, def, 5, {{0, 4, 0, 3}});
    run_test(stats, "transposition_brown_fox", text, {"quick", "fox", "brown", "jumps"}, def, 4, {{0, 4, 1, 5}});
    run_test(stats, "multiple_errors_in_clause", text, {"quick", "red", "jumps", "under", "the"}, def, 3,
             {{0, 5, 1, 7}});
    run_test(stats, "all_mismatches_stays_at_col0", {"a", "a", "a", "a"}, {"b", "b", "b"}, def, -3, {{0, 3, 0, 0}});
    run_test(stats, "pattern_longer_with_hits", {"a", "b", "c"}, {"x", "a", "x", "b", "x", "c", "x"}, def, 2,
             {{0, 7, 0, 3}});
    run_test(stats, "pattern_longer_no_hits", {"a", "b"}, {"z", "z", "z", "z"}, def, -4, {{0, 4, 0, 0}});
    run_test(stats, "repeated_word_run_bridges_gap",
             {"go", "go", "x", "go", "go", "y", "go", "go"}, {"go", "go", "go", "go"}, def, 7, {{0, 4, 0, 5}});

    // 5. Small gap (OP_LEFT) vs. flat-cost jump (OP_JUMP) trade-off
    run_test(stats, "gap_1_uses_left",
             {"w1", "w2", "w3", "skip1", "w4", "w5", "w6"},
             {"w1", "w2", "w3", "w4", "w5", "w6"}, def, 11, {{0, 6, 0, 7}});
    run_test(stats, "gap_2_uses_left",
             {"w1", "w2", "w3", "s1", "s2", "w4", "w5", "w6"},
             {"w1", "w2", "w3", "w4", "w5", "w6"}, def, 10, {{0, 6, 0, 8}});
    run_test(stats, "gap_3_uses_left",
             {"w1", "w2", "w3", "s1", "s2", "s3", "w4", "w5", "w6"},
             {"w1", "w2", "w3", "w4", "w5", "w6"}, def, 9, {{0, 6, 0, 9}});
    run_test(stats, "gap_4_tie_prefers_left",
             {"w1", "w2", "w3", "s1", "s2", "s3", "s4", "w4", "w5", "w6"},
             {"w1", "w2", "w3", "w4", "w5", "w6"}, def, 8, {{0, 6, 0, 10}});
    run_test(stats, "gap_5_triggers_jump",
             {"w1", "w2", "w3", "s1", "s2", "s3", "s4", "s5", "w4", "w5", "w6"},
             {"w1", "w2", "w3", "w4", "w5", "w6"}, def, 8, {{0, 3, 0, 3}, {3, 6, 8, 11}});

    // Post-gap match length threshold (match=+2, mismatch=-1, gap=-1, jump=-4):
    // 1-word hit after gap loses to OP_UP (-1 > -4 + 2 = -2); 2+ words jump.
    run_test(stats, "post_gap_1word_no_jump",
             {"a", "b", "c", "g", "g", "g", "g", "g", "g", "x"},
             {"a", "b", "c", "x"}, def, 5, {{0, 4, 0, 3}});
    run_test(stats, "post_gap_2word_jumps",
             {"a", "b", "c", "g", "g", "g", "g", "g", "g", "x", "y"},
             {"a", "b", "c", "x", "y"}, def, 6, {{0, 3, 0, 3}, {3, 5, 9, 11}});
    run_test(stats, "post_gap_3word_jumps",
             {"a", "b", "c", "g", "g", "g", "g", "g", "g", "x", "y", "z"},
             {"a", "b", "c", "x", "y", "z"}, def, 8, {{0, 3, 0, 3}, {3, 6, 9, 12}});

    // 6. Multi-segment splits & forward-only constraints
    const std::vector<std::string> three_chunks = {
        "alpha1", "alpha2", "alpha3",
        "g", "g", "g", "g", "g", "g",
        "bravo1", "bravo2", "bravo3",
        "g", "g", "g", "g", "g", "g",
        "charlie1", "charlie2", "charlie3"
    };
    run_test(stats, "three_way_forward_split", three_chunks,
             {"alpha1", "alpha2", "alpha3", "bravo1", "bravo2", "bravo3", "charlie1", "charlie2", "charlie3"},
             def, 10, {{0, 3, 0, 3}, {3, 6, 9, 12}, {6, 9, 18, 21}});

    const std::vector<std::string> four_chunks = {
        "a1", "a2", "a3", "g", "g", "g", "g", "g",
        "b1", "b2", "b3", "g", "g", "g", "g", "g",
        "c1", "c2", "c3", "g", "g", "g", "g", "g",
        "d1", "d2", "d3"
    };
    run_test(stats, "four_way_forward_split", four_chunks,
             {"a1", "a2", "a3", "b1", "b2", "b3", "c1", "c2", "c3", "d1", "d2", "d3"},
             def, 12, {{0, 3, 0, 3}, {3, 6, 8, 11}, {6, 9, 16, 19}, {9, 12, 24, 27}});

    run_test(stats, "forward_only_blocks_reversed",
             {"a1", "a2", "a3", "g", "g", "g", "g", "g", "b1", "b2", "b3"},
             {"b1", "b2", "b3", "a1", "a2", "a3"}, def, 3, {{0, 6, 0, 3}});

    // 7. Backward jumps (out-of-order splits, stutters, restarts)
    run_test(stats, "three_way_backward_split", three_chunks,
             {"charlie1", "charlie2", "charlie3", "bravo1", "bravo2", "bravo3", "alpha1", "alpha2", "alpha3"},
             back, 10, {{0, 3, 18, 21}, {3, 6, 9, 12}, {6, 9, 0, 3}});

    run_test(stats, "backward_stutter_restart",
             {"red", "blue", "green", "wait", "red", "blue"},
             {"red", "blue", "green", "red", "blue", "green"}, back, 8,
             {{0, 3, 0, 3}, {3, 6, 0, 3}});

    run_test(stats, "backward_self_overlap_repeat",
             {"one", "two", "three", "four", "five", "six"},
             {"one", "two", "three", "four", "five", "six", "four", "five", "six"}, back, 14,
             {{0, 6, 0, 6}, {6, 9, 3, 6}});

    run_test(stats, "backward_enabled_still_prefers_contiguous",
             text, {"lazy", "dog", "in"}, back, 6, {{0, 3, 7, 10}});

    // 8. Custom scoring parameters
    AlignParams high_jump{};
    high_jump.jump_penalty = 100;
    run_test(stats, "high_jump_disables_split",
             {"a1", "a2", "g", "g", "g", "g", "g", "b1", "b2", "b3", "b4"},
             {"a1", "a2", "b1", "b2", "b3", "b4"}, high_jump, 7, {{0, 6, 0, 11}});

    AlignParams zero_jump{};
    zero_jump.jump_penalty = 0;
    run_test(stats, "zero_jump_splits_every_word",
             {"a", "g", "g", "b", "g", "g", "c", "g", "g", "d"},
             {"a", "b", "c", "d"}, zero_jump, 8,
             {{0, 1, 0, 1}, {1, 2, 3, 4}, {2, 3, 6, 7}, {3, 4, 9, 10}});

    AlignParams zero_gap{};
    zero_gap.gap_penalty = 0;
    run_test(stats, "zero_gap_bridges_without_jump",
             {"a1", "a2", "g", "g", "g", "g", "g", "g", "b1", "b2"},
             {"a1", "a2", "b1", "b2"}, zero_gap, 8, {{0, 4, 0, 10}});

    AlignParams strict_mis{};
    strict_mis.mismatch_penalty = 5;
    run_test(stats, "strict_mismatch_forces_split",
             {"a", "b", "g", "g", "g", "g", "g", "g", "c", "d"},
             {"a", "b", "c", "d"}, strict_mis, 4, {{0, 2, 0, 2}, {2, 4, 8, 10}});

    AlignParams lenient_mis{};
    lenient_mis.mismatch_penalty = 0;
    lenient_mis.jump_penalty = 10;
    run_test(stats, "lenient_mismatch_avoids_jump",
             {"a", "b", "g", "g", "g", "g", "g", "c", "d", "e"},
             {"a", "b", "c", "d", "e"}, lenient_mis, 6, {{0, 5, 5, 10}});

    AlignParams high_match{};
    high_match.match_score = 10;
    high_match.mismatch_penalty = 2;
    high_match.gap_penalty = 2;
    high_match.jump_penalty = 6;
    run_test(stats, "high_match_jumps_for_single_word",
             {"a", "b", "c", "g", "g", "g", "g", "g", "g", "x"},
             {"a", "b", "c", "x"}, high_match, 34, {{0, 3, 0, 3}, {3, 4, 9, 10}});

    // 9. Verse, speech, punctuation, substrings vs. whole words, and literal "-" tokens
    const std::vector<std::string> verse = {
        "Bright", "clouds", "drift", "slowly", "over", "the", "quiet", "bay,",
        "Soft", "waves", "still", "echo", "down", "the", "empty", "shore:",
        "Cold", "winds", "then", "bend", "the", "silver", "reeds", "away,"
    };

    run_test(stats, "verse_stanza_seam_skip", verse,
             {"quiet", "bay,", "Cold", "winds", "then"}, def, 6,
             {{0, 2, 6, 8}, {2, 5, 16, 19}});
    run_test(stats, "verse_line_break_boundary", verse, {"bay,", "Soft", "waves"}, def, 6,
             {{0, 3, 7, 10}});
    run_test(stats, "verse_noisy_asr_substitution", verse,
             {"drift", "slow", "over", "the", "quite", "bay,"}, def, 6, {{0, 6, 2, 8}});
    run_test(stats, "verse_punct_differs_exact_word",
             {"Stand", "up,", "or", "wait", "for", "us,", "then", "go"},
             {"stand", "up", "or", "wait"}, def, 2, {{0, 4, 0, 4}});
    run_test(stats, "verse_double_dash_word_not_gap",
             {"Late", "at", "night", "a", "lantern--pale", "still", "flickered"},
             {"lantern--pale", "still", "flickered"}, def, 6, {{0, 3, 4, 7}});
    run_test(stats, "literal_dash_token_exact_match",
             {"alpha", "-", "beta", "gamma"}, {"alpha", "-", "beta"}, def, 6, {{0, 3, 0, 3}});
    run_test(stats, "whole_word_no_partial_substring_match",
             {"carpet", "catalog", "scatter"}, {"cat"}, def, -1, {{0, 1, 0, 0}});
    run_test(stats, "multi_word_digits_and_symbols",
             {"Chapter", "2,", "Part", "1", "(1998)", "\"Stop!\""},
             {"2,", "Part", "1", "(1998)"}, def, 8, {{0, 4, 1, 5}});
    run_test(stats, "word_equals_target_len1_miss",
             {"alpha"}, {"beta"}, def, -1, {{0, 1, 0, 0}});
    run_test(stats, "zero_all_penalties_matches_tightly",
             {"x", "x", "a", "y", "y", "b"}, {"a", "b"},
             AlignParams{2, 0, 0, 0, false}, 4, {{0, 2, 2, 6}});

    std::vector<std::string> padded_needle(500, "filler");
    padded_needle.insert(padded_needle.end(), {"exact", "target", "phrase"});
    padded_needle.insert(padded_needle.end(), 500, "filler");
    run_test(stats, "large_gap_at_start_and_end_free",
             padded_needle, {"exact", "target", "phrase"}, def, 6, {{0, 3, 500, 503}});

    // 10. Large-input scale & performance checks
    std::vector<std::string> large_target(50000, "dot");
    large_target[100] = "alpha1";
    large_target[101] = "alpha2";
    large_target[49000] = "omega1";
    large_target[49001] = "omega2";
    run_invariant_and_perf_test(stats, "scale_50k_words_forward_split",
                                large_target, {"alpha1", "alpha2", "omega1", "omega2"}, def, 2, 4);

    std::vector<std::string> large_target_back(20000, "dot");
    large_target_back[500] = "first1";
    large_target_back[501] = "first2";
    large_target_back[19000] = "second1";
    large_target_back[19001] = "second2";
    run_invariant_and_perf_test(stats, "scale_20k_words_backward_split",
                                large_target_back, {"second1", "second2", "first1", "first2"}, back, 2, 4);

    std::vector<std::string> medium_target(5000, "other");
    std::vector<std::string> medium_pattern;
    medium_pattern.reserve(100);
    for (int k = 0; k < 100; ++k) {
        medium_pattern.push_back("w" + std::to_string(k));
        medium_target[2500 + static_cast<std::size_t>(k)] = medium_pattern.back();
    }
    run_invariant_and_perf_test(stats, "scale_5k_x_100_words_exact",
                                medium_target, medium_pattern, def, 1, 200);

    std::cout << "\nSummary: " << stats.passed << " passed, " << stats.failed << " failed\n";
    return stats.failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}