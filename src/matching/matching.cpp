#include "matching.hpp"

#include <algorithm>
#include <cstddef>
#include <iostream>
#include <limits>

// Backpointer operation codes
constexpr int OP_STOP = 0;  // Reached row 0 (free start in T)
constexpr int OP_DIAG = 1;  // Match or mismatch: (i-1, j-1) -> (i, j)
constexpr int OP_UP = 2;    // Gap in T (word deleted from P): (i-1, j) -> (i, j)
constexpr int OP_LEFT = 3;  // Small gap in P (word skipped in T): (i, j-1) -> (i, j)
constexpr int OP_JUMP = 4;  // Flat-cost jump in T: (i-1, prev_col) -> (i, j)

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
    int match_score,
    int mismatch_penalty,
    int gap_penalty,
    int jump_penalty,
    bool allow_backward_jumps
) {
    int M = static_cast<int>(pattern.size());
    int N = static_cast<int>(target.size());

    if (M == 0 || N == 0) {
        return AlignmentResult{0, {}};
    }

    // DP table: dp[i][j] = best score aligning pattern[:i] ending at target[j-1]
    std::vector<std::vector<int>> dp(M + 1, std::vector<int>(N + 1, 0));

    // Backpointer tables:
    //   ops[i][j]       = which transition produced dp[i][j]
    //   jump_from[i][j] = the column k in row (i-1) we jumped from if ops[i][j] == OP_JUMP
    std::vector<std::vector<int>> ops(M + 1, std::vector<int>(N + 1, OP_STOP));
    std::vector<std::vector<int>> jump_from(M + 1, std::vector<int>(N + 1, -1));

    // Initialization:
    // 1. Row 0 is all 0s -> pattern can start matching anywhere in target for free.
    // 2. Col 0 penalizes skipping leading words of pattern.
    for (int i = 1; i <= M; ++i) {
        dp[i][0] = -i * gap_penalty;
        ops[i][0] = OP_UP;
    }

    // Fill the DP table row by row
    for (int i = 1; i <= M; ++i) {
        const std::string& p_word = pattern[i - 1];

        int row_best_val = 0;
        int row_best_col = 0;
        int best_prev_val = std::numeric_limits<int>::min();
        int best_prev_col = -1;

        // If backward jumps are allowed, precompute the single best column in row (i - 1).
        // Otherwise, we maintain a running prefix max strictly to the left of (j - 1).
        if (allow_backward_jumps) {
            row_best_val = dp[i - 1][0];
            row_best_col = 0;
            for (int k = 1; k <= N; ++k) {
                if (dp[i - 1][k] > row_best_val) {
                    row_best_val = dp[i - 1][k];
                    row_best_col = k;
                }
            }
        }

        for (int j = 1; j <= N; ++j) {
            const std::string& t_word = target[j - 1];
            int sub_score = (p_word == t_word) ? match_score : -mismatch_penalty;

            // For forward-only jumps, update the running prefix max with column (j - 2).
            // (Column j - 1 is already handled by the standard diagonal transition.)
            if (!allow_backward_jumps && j >= 2) {
                if (dp[i - 1][j - 2] > best_prev_val) {
                    best_prev_val = dp[i - 1][j - 2];
                    best_prev_col = j - 2;
                }
            }

            // 1. Diagonal: match or mismatch
            int best_score = dp[i - 1][j - 1] + sub_score;
            int best_op = OP_DIAG;
            int best_jump_col = -1;

            // 2. Up: delete word from pattern (gap in target)
            int up_score = dp[i - 1][j] - gap_penalty;
            if (up_score > best_score) {
                best_score = up_score;
                best_op = OP_UP;
            }

            // 3. Left: small skip in target (gap in pattern)
            int left_score = dp[i][j - 1] - gap_penalty;
            if (left_score > best_score) {
                best_score = left_score;
                best_op = OP_LEFT;
            }

            // 4. Flat-cost jump from an earlier (or any) column in row (i - 1)
            if (allow_backward_jumps) {
                int jump_score = row_best_val - jump_penalty + sub_score;
                if (jump_score > best_score) {
                    best_score = jump_score;
                    best_op = OP_JUMP;
                    best_jump_col = row_best_col;
                }
            } else if (best_prev_col != -1) {
                int jump_score = best_prev_val - jump_penalty + sub_score;
                if (jump_score > best_score) {
                    best_score = jump_score;
                    best_op = OP_JUMP;
                    best_jump_col = best_prev_col;
                }
            }

            dp[i][j] = best_score;
            ops[i][j] = best_op;
            jump_from[i][j] = best_jump_col;
        }
    }

    // Semi-global end: find the highest score anywhere in the last row (free trailing gap in T)
    int best_end_col = 0;
    int best_final_score = dp[M][0];
    for (int j = 1; j <= N; ++j) {
        if (dp[M][j] > best_final_score) {
            best_final_score = dp[M][j];
            best_end_col = j;
        }
    }

    // Backtrack from (M, best_end_col) to row 0, splitting into segments on every OP_JUMP
    std::vector<Segment> segments;
    int i = M;
    int j = best_end_col;

    // Buffers for the current segment (built in reverse, then flipped)
    std::vector<std::string> p_buf;
    std::vector<std::string> t_buf;
    int seg_p_end = i;
    int seg_t_end = j;

    auto flush_segment = [&](int p_start, int t_start) {
        if (!p_buf.empty() || !t_buf.empty()) {
            segments.push_back(Segment{
                p_start,
                seg_p_end,
                t_start,
                seg_t_end,
                std::vector<std::string>(p_buf.rbegin(), p_buf.rend()),
                std::vector<std::string>(t_buf.rbegin(), t_buf.rend())
            });
            p_buf.clear();
            t_buf.clear();
        }
    };

    while (i > 0) {
        int op = ops[i][j];

        if (op == OP_DIAG) {
            p_buf.push_back(pattern[i - 1]);
            t_buf.push_back(target[j - 1]);
            i -= 1;
            j -= 1;
        } else if (op == OP_UP) {
            p_buf.push_back(pattern[i - 1]);
            t_buf.push_back("-");
            i -= 1;
        } else if (op == OP_LEFT) {
            p_buf.push_back("-");
            t_buf.push_back(target[j - 1]);
            j -= 1;
        } else if (op == OP_JUMP) {
            // This cell (i, j) is the FIRST word of the current segment after the jump
            p_buf.push_back(pattern[i - 1]);
            t_buf.push_back(target[j - 1]);
            flush_segment(i - 1, j - 1);

            // Jump back to the end of the previous segment
            int prev_col = jump_from[i][j];
            i -= 1;
            j = prev_col;
            seg_p_end = i;
            seg_t_end = j;
        } else {
            break;
        }
    }

    // Flush the initial segment once we hit row 0
    flush_segment(0, j);
    std::reverse(segments.begin(), segments.end());

    return AlignmentResult{best_final_score, segments};
}

/* Helper to join a vector of words with single spaces for display. */
std::string join_words(const std::vector<std::string>& words) {
    std::string out;
    for (std::size_t idx = 0; idx < words.size(); ++idx) {
        if (idx > 0) {
            out.push_back(' ');
        }
        out += words[idx];
    }
    return out;
}

/* Helper to display alignment segments cleanly. */
void print_result(
    const std::vector<std::string>& target,
    const std::vector<std::string>& pattern,
    const AlignmentResult& res
) {
    (void)target;
    std::cout << "Pattern: '" << join_words(pattern) << "' | Score: " << res.score
              << " | Segments: " << res.segments.size() << "\n";
    for (std::size_t idx = 0; idx < res.segments.size(); ++idx) {
        const Segment& seg = res.segments[idx];
        std::cout << "  Segment " << (idx + 1) << ": P[" << seg.p_start << ":" << seg.p_end
                  << "] -> T[" << seg.t_start << ":" << seg.t_end << "]\n";
        std::cout << "    P: " << join_words(seg.p_aligned) << "\n";
        std::cout << "    T: " << join_words(seg.t_aligned) << "\n";
    }
    std::cout << "\n";
}