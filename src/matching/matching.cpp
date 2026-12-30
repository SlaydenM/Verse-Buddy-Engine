#include "matching.hpp"
#include "double-metaphone/double_metaphone.h"
// double_metaphone.h defines `#define string std::string` and `#define vector std::vector`
// which break qualified `std::string` / `std::vector` and standard headers if left defined.
#undef string
#undef vector

#include <algorithm>
#include <cctype>
#include <iostream>
#include <limits>
#include <sstream>

namespace matching {

namespace {

// Backpointer operation codes
constexpr int OP_STOP = 0;
constexpr int OP_DIAG = 1;
constexpr int OP_UP   = 2;
constexpr int OP_LEFT = 3;
constexpr int OP_JUMP = 4;

// Match status codes
constexpr char MATCH_CORRECT   = 'C'; // Diagonal match
constexpr char MATCH_INCORRECT = 'I'; // Diagonal substitution / mismatch
constexpr char MATCH_ALIKE     = 'A'; // OP_UP: extra word in prompt (gap in passage)
constexpr char MATCH_JUMPED    = 'J'; // OP_LEFT: JUMPED word in passage (gap in prompt)
constexpr char MATCH_SWAPPED   = 'S'; // 
constexpr char MATCH_NONE      = ' '; // Passage word outside any aligned segment

// Semi-global alignment scoring parameters
constexpr int  MATCH_SCORE          = 2;
constexpr int  MISMATCH_PENALTY     = 1;
constexpr int  GAP_PENALTY          = 2;
constexpr int  JUMP_PENALTY         = 5;
constexpr bool ALLOW_BACKWARD_JUMPS = true;

std::string to_lower_copy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool words_alike(const std::string& a, const std::string& b) {
    std::vector<std::string> codes;
    DoubleMetaphone(a, &codes);
    codes.resize(2);
    PhoneticKey a_key{a, codes[0], codes[1]};
    DoubleMetaphone(b, &codes);
    codes.resize(2);
    PhoneticKey b_key{b, codes[0], codes[1]};
    return a_key == b_key;
}

bool words_equal(const std::string& a, const std::string& b) {
    return to_lower_copy(a) == to_lower_copy(b);
    // return words_alike(a, b);
}

} // namespace

/*
 * Finds the best fit of a short `prompt` (prompt) inside the GlobalState
 * passage (target), allowing free leading/trailing gaps in the passage and
 * flat-cost jumps across large gaps. Updates GlobalState atomically.
 *
 * Time Complexity:  O(len(prompt) * len(target))
 * Space Complexity: O(len(prompt) * len(target))
 */
void MatchingService::set_tentative_callback(TentativeCallback callback) {
    tentative_callback_ = std::move(callback);
}

std::vector<SegmentPair> MatchingService::find_matches(
    const std::vector<std::string>& prompt,
    bool is_settled) {
    const GlobalState::Data state_snapshot = GlobalState::instance().snapshot();
    const Segment& target_passage = state_snapshot.passage;
    const std::vector<std::string>& target = target_passage.words;

    const int M = static_cast<int>(prompt.size());
    const int N = static_cast<int>(target.size());

    // Handle empty prompt or empty passage cleanly so GlobalState stays in sync
    if (M == 0 || N == 0) return {}; // Do nothing
    // {
        // Segment empty_or_unmatched_prompt;
        // if (M > 0) {
        //     empty_or_unmatched_prompt.text = join_words(prompt);
        //     empty_or_unmatched_prompt.words = prompt;
        //     empty_or_unmatched_prompt.spacing.assign(prompt.size(), " ");
        //     empty_or_unmatched_prompt.spacing.back().clear();
        //     empty_or_unmatched_prompt.matches.assign(prompt.size(), MATCH_ALIKE);
        //     empty_or_unmatched_prompt.order.assign(prompt.size(), true);
        //     empty_or_unmatched_prompt.start_idx = 0;
        //     empty_or_unmatched_prompt.end_idx = M;
        // }

        // GlobalState::instance().withWriteLock(
        //     [&](GlobalState::Data& d) {
        //         d.passage.matches.clear();
        //         d.passage.start_idx = 0;
        //         d.passage.end_idx = 0;
        //         d.prompts.push_back(empty_or_unmatched_prompt);
        //         d.cursorA = 0;
        //     },
        //     GlobalState::Field::Multiple);
        // return {};
    // }

    // DP table: dp[i][j] = best score aligning prompt[:i] ending at target[j-1]
    std::vector<std::vector<int>> dp(M + 1, std::vector<int>(N + 1, 0));

    // Backpointer tables:
    //   ops[i][j]       = which transition produced dp[i][j]
    //   jump_from[i][j] = the column k in row (i-1) we jumped from if ops[i][j] == OP_JUMP
    std::vector<std::vector<int>> ops(M + 1, std::vector<int>(N + 1, OP_STOP));
    std::vector<std::vector<int>> jump_from(M + 1, std::vector<int>(N + 1, -1));

    // Initialization:
    // 1. Row 0 is all 0s -> prompt can start matching anywhere in target for free.
    // 2. Col 0 penalizes skipping leading words of prompt.
    for (int i = 1; i <= M; ++i) {
        dp[i][0] = -i * GAP_PENALTY;
        ops[i][0] = OP_UP; // what is OP_UP?
    }

    // Fill the DP table row by row
    for (int i = 1; i <= M; ++i) {
        const std::string& p_word = prompt[i - 1];

        int row_best_val = 0;
        int row_best_col = 0;
        int best_prev_val = std::numeric_limits<int>::min();
        int best_prev_col = -1;

        // If backward jumps are allowed, precompute the single best column in row (i - 1).
        // Otherwise, maintain a running prefix max strictly to the left of (j - 1).
        if (ALLOW_BACKWARD_JUMPS) {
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
            const int sub_score = words_equal(p_word, t_word) ? MATCH_SCORE : -MISMATCH_PENALTY;

            // For forward-only jumps, update the running prefix max with column (j - 2).
            // (Column j - 1 is already handled by the standard diagonal transition.)
            if (!ALLOW_BACKWARD_JUMPS && j >= 2) {
                if (dp[i - 1][j - 2] > best_prev_val) {
                    best_prev_val = dp[i - 1][j - 2];
                    best_prev_col = j - 2;
                }
            }

            // 1. Diagonal: match or mismatch
            int best_score = dp[i - 1][j - 1] + sub_score;
            int best_op = OP_DIAG;
            int best_jump_col = -1;

            // 2. Up: extra word in prompt (gap in target)
            const int up_score = dp[i - 1][j] - GAP_PENALTY;
            if (up_score > best_score) {
                best_score = up_score;
                best_op = OP_UP;
            }

            // 3. Left: small skip in target (gap in prompt)
            const int left_score = dp[i][j - 1] - GAP_PENALTY;
            if (left_score > best_score) {
                best_score = left_score;
                best_op = OP_LEFT;
            }

            // 4. Flat-cost jump from an earlier (or any) column in row (i - 1)
            if (ALLOW_BACKWARD_JUMPS) {
                const int jump_score = row_best_val - JUMP_PENALTY + sub_score;
                if (jump_score > best_score) {
                    best_score = jump_score;
                    best_op = OP_JUMP;
                    best_jump_col = row_best_col;
                }
            } else if (best_prev_col != -1) {
                const int jump_score = best_prev_val - JUMP_PENALTY + sub_score;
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

    // Backtrack from (M, best_end_col) to row 0, splitting into SegmentPairs on every OP_JUMP
    std::vector<SegmentPair> segments;
    int i = M;
    int j = best_end_col;

    // Buffers for the current segment (built in reverse, then flipped on flush)
    std::vector<std::string> p_words_buf;
    std::vector<char> p_matches_buf;
    std::vector<std::string> t_words_buf;
    std::vector<std::string> t_spacing_buf;
    std::vector<char> t_matches_buf;

    int seg_p_end = i;
    int seg_t_end = j;

    auto spacing_at = [&](int idx) -> std::string {
        if (idx >= 0 && static_cast<std::size_t>(idx) < target_passage.spacing.size()) {
            return target_passage.spacing[idx];
        }
        return (idx + 1 < N) ? " " : "";
    };

    auto flush_segment = [&](int p_start, int t_start) {
        if (p_words_buf.empty() && t_words_buf.empty()) {
            return;
        }

        SegmentPair pair;

        // Passage segment
        pair.passage.start_idx = t_start;
        pair.passage.end_idx = seg_t_end;
        pair.passage.words.assign(t_words_buf.rbegin(), t_words_buf.rend());
        pair.passage.spacing.assign(t_spacing_buf.rbegin(), t_spacing_buf.rend());
        pair.passage.matches.assign(t_matches_buf.rbegin(), t_matches_buf.rend());

        // Prompt segment
        pair.prompt.start_idx = p_start;
        pair.prompt.end_idx = seg_p_end;
        pair.prompt.words.assign(p_words_buf.rbegin(), p_words_buf.rend());
        pair.prompt.matches.assign(p_matches_buf.rbegin(), p_matches_buf.rend());
        pair.prompt.spacing.assign(pair.prompt.words.size(), " ");
        if (!pair.prompt.spacing.empty()) {
            pair.prompt.spacing.back().clear();
        }

        segments.push_back(std::move(pair));

        p_words_buf.clear();
        p_matches_buf.clear();
        t_words_buf.clear();
        t_spacing_buf.clear();
        t_matches_buf.clear();
    };

    while (i > 0) {
        const int op = ops[i][j];

        if (op == OP_DIAG) {
            const char code = words_equal(prompt[i - 1], target[j - 1])
                                  ? MATCH_CORRECT
                                  : MATCH_INCORRECT;
            p_words_buf.push_back(prompt[i - 1]);
            p_matches_buf.push_back(code);
            t_words_buf.push_back(target[j - 1]);
            t_spacing_buf.push_back(spacing_at(j - 1));
            t_matches_buf.push_back(code);
            i -= 1;
            j -= 1;
        } else if (op == OP_UP) {
            p_words_buf.push_back(prompt[i - 1]);
            p_matches_buf.push_back(MATCH_ALIKE);
            i -= 1;
        } else if (op == OP_LEFT) {
            t_words_buf.push_back(target[j - 1]);
            t_spacing_buf.push_back(spacing_at(j - 1));
            t_matches_buf.push_back(MATCH_JUMPED);
            j -= 1;
        } else if (op == OP_JUMP) {
            // Cell (i, j) is the first word of the current segment after the jump
            const char code = words_equal(prompt[i - 1], target[j - 1])
                                  ? MATCH_CORRECT
                                  : MATCH_INCORRECT;
            p_words_buf.push_back(prompt[i - 1]);
            p_matches_buf.push_back(code);
            t_words_buf.push_back(target[j - 1]);
            t_spacing_buf.push_back(spacing_at(j - 1));
            t_matches_buf.push_back(code);
            flush_segment(i - 1, j - 1);

            // Jump back to the end of the previous segment
            const int prev_col = jump_from[i][j];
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

    // Build full passage match/order arrays and full prompt segment for GlobalState.
    // order[k] represents the boundary AFTER word k (size N: starts after the first
    // word, ends after the last word). false renders a red "." indicator.
    std::vector<char> full_passage_matches(static_cast<std::size_t>(N), MATCH_NONE);
    std::vector<char> running_passage_matches =
        (target_passage.matches.size() == static_cast<std::size_t>(N))
            ? target_passage.matches
            : std::vector<char>(static_cast<std::size_t>(N), MATCH_NONE);
    std::vector<bool> full_passage_order =
        (target_passage.order.size() == static_cast<std::size_t>(N))
            ? target_passage.order
            : std::vector<bool>(static_cast<std::size_t>(N), true);

    Segment full_prompt;
    full_prompt.words = prompt;
    full_prompt.spacing.assign(prompt.size(), " ");
    full_prompt.spacing.back().clear();
    full_prompt.matches.assign(prompt.size(), MATCH_ALIKE);
    full_prompt.order.assign(prompt.size(), true);
    full_prompt.phonetic_keys = get_phonetic_keys(prompt);
    full_prompt.start_idx = 0;
    full_prompt.end_idx = M;
    full_prompt.is_settled = is_settled;

    int prev_cursor = state_snapshot.cursor_a;
    int cursor_pos = prev_cursor;
    bool has_passage_segment = false;

    for (auto& seg : segments) {
        seg.passage.order.assign(seg.passage.words.size(), true);
        seg.prompt.order.assign(seg.prompt.words.size(), true);

        // Update the prompt match codes
        for (std::size_t k = 0; k < seg.prompt.matches.size(); ++k) {
            const int idx = seg.prompt.start_idx + static_cast<int>(k);
            if (idx >= 0 && idx < M) {
                const auto u_idx = static_cast<std::size_t>(idx);
                full_prompt.matches[u_idx] = seg.prompt.matches[k];
            }
        }

        if (!seg.passage.words.empty()) {
            const int s = seg.passage.start_idx;
            const int e = seg.passage.end_idx;

            // Mark the passage entry boundary s - 1 out of order on a jump/discontinuity
            // unless that boundary was already covered cleanly by correct ("C") matches
            // on both sides (overlapping by at least one correct word). Sequential
            // continuation (s == prev_cursor) does not create a boundary indicator.
            if (s > 0 && s < N && s != prev_cursor) {
                const auto u_prev = static_cast<std::size_t>(s - 1);
                const auto u_curr = static_cast<std::size_t>(s);
                const bool prev_covered =
                    running_passage_matches[u_prev] == MATCH_CORRECT &&
                    running_passage_matches[u_curr] == MATCH_CORRECT &&
                    full_passage_order[u_prev];
                if (!prev_covered) {
                    full_passage_order[u_prev] = false;
                }
            }

            // Boundaries strictly inside this contiguous segment are cleared only when
            // both adjacent words in this segment are correct ("C") matches.
            const int inner_start = std::max(0, s);
            const int inner_end = std::min(N, e) - 1;
            for (int b = inner_start; b < inner_end; ++b) {
                const std::size_t rel_left = static_cast<std::size_t>(b - s);
                const std::size_t rel_right = rel_left + 1;
                if (rel_right < seg.passage.matches.size() &&
                    seg.passage.matches[rel_left] == MATCH_CORRECT &&
                    seg.passage.matches[rel_right] == MATCH_CORRECT) {
                    full_passage_order[static_cast<std::size_t>(b)] = true;
                }
            }

            // Mark the prompt boundary between segments when a jump occurs within this prompt.
            if (has_passage_segment && s != prev_cursor) {
                const int p_boundary = seg.prompt.start_idx - 1;
                if (p_boundary >= 0 && p_boundary + 1 < M) {
                    full_prompt.order[static_cast<std::size_t>(p_boundary)] = false;
                }
            }

            for (std::size_t k = 0; k < seg.passage.matches.size(); ++k) {
                const int idx = s + static_cast<int>(k);
                if (idx >= 0 && idx < N) {
                    const auto u_idx = static_cast<std::size_t>(idx);
                    if (full_passage_matches[u_idx] != MATCH_CORRECT ||
                        seg.passage.matches[k] == MATCH_CORRECT) {
                        full_passage_matches[u_idx] = seg.passage.matches[k];
                    }
                    if (running_passage_matches[u_idx] != MATCH_CORRECT) {
                        running_passage_matches[u_idx] = seg.passage.matches[k];
                    }
                }
            }

            has_passage_segment = true;
            prev_cursor = e;
            cursor_pos = e;
        }
    }

    // Enforce order indicator invariants: never after the last word, and never
    // between two non-correct matches (must be tangent to at least one 'C' match).
    auto sanitize_order = [](std::vector<bool>& order, const std::vector<char>& matches) {
        const std::size_t len = matches.size();
        order.resize(len, true);
        for (std::size_t k = 0; k < len; ++k) {
            if (k + 1 >= len) {
                order[k] = true;
            } else if (matches[k] != MATCH_CORRECT && matches[k + 1] != MATCH_CORRECT) {
                order[k] = true;
            }
        }
    };
    sanitize_order(full_passage_order, running_passage_matches);
    sanitize_order(full_prompt.order, full_prompt.matches);

    if (!is_settled) {
        // Unsettled input: send tentative matches & order directly to client without mutating GlobalState.
        if (tentative_callback_) {
            const std::vector<char>& tentative_passage_matches = running_passage_matches;

            nlohmann::json p_matches = nlohmann::json::array();
            for (char c : tentative_passage_matches) {
                p_matches.push_back(std::string(1, c));
            }
            nlohmann::json pr_matches = nlohmann::json::array();
            for (char c : full_prompt.matches) {
                pr_matches.push_back(std::string(1, c));
            }

            const nlohmann::json msg = {
                {"type", "tentative_state"},
                {"passage", {
                    {"matches", std::move(p_matches)},
                    {"order", full_passage_order}
                }},
                {"prompt", {
                    {"words", full_prompt.words},
                    {"spacing", full_prompt.spacing},
                    {"matches", std::move(pr_matches)},
                    {"order", full_prompt.order},
                    {"is_settled", false},
                    {"start_idx", full_prompt.start_idx},
                    {"end_idx", full_prompt.end_idx}
                }}
            };
            tentative_callback_(msg.dump());
        }
        std::cout << "[Matching] Tentative alignment for " << M << " unsettled word(s) across "
                  << segments.size() << " segment(s) (score=" << best_final_score << ")"
                  << std::endl;
        return segments;
    }

    update_state(target, full_passage_matches, full_passage_order, cursor_pos, full_prompt, segments);

    std::cout << "[Matching] Settled alignment for " << M << " prompt word(s) across "
              << segments.size() << " segment(s) (score=" << best_final_score << ")"
              << std::endl;

    return segments;
}

void MatchingService::update_state(const std::vector<std::string>& target,
                                   const std::vector<char>& full_passage_matches,
                                   const std::vector<bool>& full_passage_order,
                                   int cursor_pos,
                                   const Segment& full_prompt,
                                   const std::vector<SegmentPair>& segments) {
    // Atomically update passage matches + order + prompt segment + cursor_a in one diff push
    GlobalState::instance().withWriteLock(
        [&](GlobalState::Data& d) {
            if (d.passage.words.size() == target.size()) {
                d.passage.matches = merge_matches(d.passage.matches, segments);
                d.passage.order = full_passage_order;
                d.cursor_a = cursor_pos;
            }
            if (!d.prompts.empty() && !d.prompts.back().is_settled)
                d.prompts.back() = full_prompt;
            else
                d.prompts.push_back(full_prompt);
        },
        GlobalState::Field::Multiple
    );
}
std::vector<char> MatchingService::merge_matches(
    const std::vector<char> matches, 
    const std::vector<SegmentPair>& segments) {
    // return as one list of matches
    // how is passage stored?
    // more importantly, how are passage matches stored? As full passage size and indexed, or relative?
    // relative, indexes just show position

    if (segments.empty() || matches.empty()) return {};

    std::vector<char> merged{matches};
    for (const auto& seg : segments) {
        for (std::size_t i = seg.passage.start_idx; i < seg.passage.end_idx; ++i) {
            if (matches[i] != MATCH_CORRECT) {
                merged[i] = seg.passage.matches[i - seg.passage.start_idx];
            }
        }
    }
    return merged;
}

std::vector<PhoneticKey> MatchingService::get_phonetic_keys(const std::vector<std::string>& words) {
    std::vector<PhoneticKey> phonetic_keys;
    for (auto it = words.begin(); it < words.end(); it++) {
        std::string word = std::string(*it);
        std::vector<std::string> codes;
        DoubleMetaphone(word, &codes);
        codes.resize(2);
        phonetic_keys.push_back({ word, codes[0], codes[1]});
    }

    return phonetic_keys;
    // use hashmap for caching
}

std::string MatchingService::join_with_spacing(const std::vector<std::string>& words,
                              const std::vector<std::string>& spacing) {
    std::string out;
    for (std::size_t i = 0; i < words.size(); ++i) {
        out += words[i];
        if (i < spacing.size()) {
            out += spacing[i];
        } else if (i + 1 < words.size()) {
            out += ' ';
        }
    }
    return out;
}

std::string MatchingService::join_words(const std::vector<std::string>& words) {
    std::string out;
    for (std::size_t i = 0; i < words.size(); ++i) {
        if (i > 0) out += ' ';
        out += words[i];
    }
    return out;
}

std::vector<std::string> MatchingService::split_words(const std::string& text) {
    std::vector<std::string> words;
    std::istringstream iss(text);
    std::string word;
    while (iss >> word) {
        words.push_back(std::move(word));
    }
    return words;
}

} // namespace matching