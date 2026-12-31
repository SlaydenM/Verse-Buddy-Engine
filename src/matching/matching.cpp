#include "matching.hpp"
#include "double-metaphone/double_metaphone.h"
// double_metaphone.h defines `#define string std::string` and `#define vector std::vector`
// which break qualified `std::string` / `std::vector` and standard headers if left defined.
#undef string
#undef vector

#include <algorithm>
#include <cctype>
#include <chrono>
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

void sanitize_order(std::vector<bool>& order, const std::vector<char>& matches) {
    // Enforce order indicator invariants: never after the last word, and never
    // between two non-correct matches (must be tangent to at least one 'C' match).
    const std::size_t len = matches.size();
    order.resize(len, true);
    for (std::size_t k = 0; k < len; ++k) {
        if (k + 1 >= len) {
            order[k] = true;
        } else if (matches[k] != MATCH_CORRECT && matches[k + 1] != MATCH_CORRECT) {
            order[k] = true;
        }
    }
}

bool prompts_equal(const Prompt& a, const Prompt& b) {
    return a.words == b.words &&
           a.matches == b.matches &&
           a.diff_matches == b.diff_matches;
}

bool same_prompt_identity(const Prompt& a, const Prompt& b) {
    if (a.timestamp != 0 || b.timestamp != 0) {
        return a.timestamp == b.timestamp && a.words == b.words && a.start_idx == b.start_idx;
    }
    return a.words == b.words && a.start_idx == b.start_idx;
}

bool is_classified(const Prompt& p) {
    return p.status == "MATCH" || p.status == "QUESTION";
}

} // namespace

MatchingService::~MatchingService() {
    cancel_all_classifications();
}

void MatchingService::set_question_callback(QuestionCallback callback) {
    question_callback_ = std::move(callback);
}

void MatchingService::set_auto_settle(bool enabled) {
    auto_settle_.store(enabled);
}

bool MatchingService::is_auto_settle() const {
    return auto_settle_.load();
}

void MatchingService::cancel_all_classifications() {
    classifier_.cancel_all();
}

std::int64_t MatchingService::next_timestamp_ms() {
    using namespace std::chrono;
    std::lock_guard<std::mutex> lock(ts_mutex_);
    const std::int64_t now =
        duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    last_timestamp_ms_ = (now > last_timestamp_ms_) ? now : (last_timestamp_ms_ + 1);
    return last_timestamp_ms_;
}

void MatchingService::handle_prompt_classified(const Prompt& classified) {
    // A prompt can only be settled once it is both final and classified (status != "PENDING").
    if (classified.is_final && is_classified(classified)) {
        settle_prompt(classified);
    }
}

/*
 * Finds the best fit of a short `input` inside the GlobalState passage (target),
 * allowing free leading/trailing gaps in the passage and flat-cost jumps across
 * large gaps. Updates GlobalState directly and reconciles per-input classification.
 *
 * Time Complexity:  O(len(input) * len(target))
 * Space Complexity: O(len(input) * len(target))
 */
std::vector<SegmentPair> MatchingService::find_matches(
    const std::vector<std::string>& input,
    bool is_final) {
    const GlobalState::Data state_snapshot = GlobalState::instance().snapshot();
    const Segment& target_passage = state_snapshot.passage;
    const std::vector<std::string>& target = target_passage.words;

    const int M = static_cast<int>(input.size());
    const int N = static_cast<int>(target.size());

    // Handle empty input or empty passage cleanly so GlobalState stays in sync
    if (M == 0 || N == 0) return {}; // Do nothing
    // {
        // Segment empty_or_unmatched_input;
        // if (M > 0) {
        //     empty_or_unmatched_input.text = join_words(input);
        //     empty_or_unmatched_input.words = input;
        //     empty_or_unmatched_input.spacing.assign(input.size(), " ");
        //     empty_or_unmatched_input.spacing.back().clear();
        //     empty_or_unmatched_input.matches.assign(input.size(), MATCH_ALIKE);
        //     empty_or_unmatched_input.order.assign(input.size(), true);
        //     empty_or_unmatched_input.start_idx = 0;
        //     empty_or_unmatched_input.end_idx = M;
        // }

        // GlobalState::instance().withWriteLock(
        //     [&](GlobalState::Data& d) {
        //         d.passage.matches.clear();
        //         d.passage.start_idx = 0;
        //         d.passage.end_idx = 0;
        //         d.prompts.push_back(empty_or_unmatched_input);
        //         d.cursorA = 0;
        //     },
        //     GlobalState::Field::Multiple);
        // return {};
    // }

    // DP table: dp[i][j] = best score aligning input[:i] ending at target[j-1]
    std::vector<std::vector<int>> dp(M + 1, std::vector<int>(N + 1, 0));

    // Backpointer tables:
    //   ops[i][j]       = which transition produced dp[i][j]
    //   jump_from[i][j] = the column k in row (i-1) we jumped from if ops[i][j] == OP_JUMP
    std::vector<std::vector<int>> ops(M + 1, std::vector<int>(N + 1, OP_STOP));
    std::vector<std::vector<int>> jump_from(M + 1, std::vector<int>(N + 1, -1));

    // Initialization:
    // 1. Row 0 is all 0s -> input can start matching anywhere in target for free.
    // 2. Col 0 penalizes skipping leading words of input.
    for (int i = 1; i <= M; ++i) {
        dp[i][0] = -i * GAP_PENALTY;
        ops[i][0] = OP_UP; // what is OP_UP?
    }

    // Fill the DP table row by row
    for (int i = 1; i <= M; ++i) {
        const std::string& p_word = input[i - 1];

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

            // 2. Up: extra word in input (gap in target)
            const int up_score = dp[i - 1][j] - GAP_PENALTY;
            if (up_score > best_score) {
                best_score = up_score;
                best_op = OP_UP;
            }

            // 3. Left: small skip in target (gap in input)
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
    std::vector<SegmentPair> pairs;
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
        pair.passage_start_idx = t_start;
        pair.passage_end_idx = seg_t_end;
        pair.passage.words.assign(t_words_buf.rbegin(), t_words_buf.rend());
        pair.passage.spacing.assign(t_spacing_buf.rbegin(), t_spacing_buf.rend());
        pair.passage.matches.assign(t_matches_buf.rbegin(), t_matches_buf.rend());

        // Prompt segment
        pair.prompt_start_idx = p_start;
        pair.prompt_end_idx = seg_p_end;
        pair.prompt.words.assign(p_words_buf.rbegin(), p_words_buf.rend());
        pair.prompt.matches.assign(p_matches_buf.rbegin(), p_matches_buf.rend());
        pair.prompt.spacing.assign(pair.prompt.words.size(), " ");
        if (!pair.prompt.spacing.empty()) {
            pair.prompt.spacing.back().clear();
        }

        pairs.push_back(std::move(pair));

        p_words_buf.clear();
        p_matches_buf.clear();
        t_words_buf.clear();
        t_spacing_buf.clear();
        t_matches_buf.clear();
    };

    while (i > 0) {
        const int op = ops[i][j];

        if (op == OP_DIAG) {
            const char code = words_equal(input[i - 1], target[j - 1])
                                  ? MATCH_CORRECT
                                  : MATCH_INCORRECT;
            p_words_buf.push_back(input[i - 1]);
            p_matches_buf.push_back(code);
            t_words_buf.push_back(target[j - 1]);
            t_spacing_buf.push_back(spacing_at(j - 1));
            t_matches_buf.push_back(code);
            i -= 1;
            j -= 1;
        } else if (op == OP_UP) {
            p_words_buf.push_back(input[i - 1]);
            p_matches_buf.push_back(MATCH_ALIKE);
            i -= 1;
        } else if (op == OP_LEFT) {
            t_words_buf.push_back(target[j - 1]);
            t_spacing_buf.push_back(spacing_at(j - 1));
            t_matches_buf.push_back(MATCH_JUMPED);
            j -= 1;
        } else if (op == OP_JUMP) {
            // Cell (i, j) is the first word of the current segment after the jump
            const char code = words_equal(input[i - 1], target[j - 1])
                                  ? MATCH_CORRECT
                                  : MATCH_INCORRECT;
            p_words_buf.push_back(input[i - 1]);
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
    std::reverse(pairs.begin(), pairs.end());

    // Build unsettled Prompts (one Prompt per aligned segment) and compute each
    // prompt's diff_matches / diff_order against a running copy of the passage state.
    std::vector<char> running_passage_matches =
        (target_passage.matches.size() == static_cast<std::size_t>(N))
            ? target_passage.matches
            : std::vector<char>(static_cast<std::size_t>(N), MATCH_NONE);
    std::vector<bool> running_passage_order =
        (target_passage.order.size() == static_cast<std::size_t>(N))
            ? target_passage.order
            : std::vector<bool>(static_cast<std::size_t>(N), true);

    int prev_cursor = state_snapshot.cursor;
    std::vector<Prompt> unsettled_prompts;
    unsettled_prompts.reserve(pairs.size());

    for (auto& pair : pairs) {
        pair.passage.order.assign(pair.passage.words.size(), true);
        pair.prompt.order.assign(pair.prompt.words.size(), true);

        Prompt p;
        p.words = pair.prompt.words;
        p.spacing = pair.prompt.spacing;
        p.matches = pair.prompt.matches;
        p.order.assign(pair.prompt.words.size(), true);
        p.start_idx = pair.passage_start_idx;
        p.diff_matches = pair.passage.matches;
        p.diff_order.assign(pair.passage.matches.size(), true);
        p.phonetic_keys = get_phonetic_keys(pair.prompt.words);

        if (!pair.passage.words.empty()) {
            const int s = pair.passage_start_idx;
            const int e = pair.passage_end_idx;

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
                    running_passage_order[u_prev];
                if (!prev_covered) {
                    running_passage_order[u_prev] = false;
                }
            }

            // Compute diff_order for [s, e): internal boundaries are cleared to true
            // only when both adjacent words in this segment are correct ("C") matches.
            // Otherwise preserve the running passage order value.
            for (std::size_t k = 0; k < pair.passage.matches.size(); ++k) {
                const int idx = s + static_cast<int>(k);
                if (idx >= 0 && idx < N) {
                    const auto u_idx = static_cast<std::size_t>(idx);
                    if (k + 1 < pair.passage.matches.size() &&
                        pair.passage.matches[k] == MATCH_CORRECT &&
                        pair.passage.matches[k + 1] == MATCH_CORRECT) {
                        p.diff_order[k] = true;
                        running_passage_order[u_idx] = true;
                    } else {
                        p.diff_order[k] = running_passage_order[u_idx];
                    }
                }
            }

            pair.passage.order = p.diff_order;

            for (std::size_t k = 0; k < pair.passage.matches.size(); ++k) {
                const int idx = s + static_cast<int>(k);
                if (idx >= 0 && idx < N) {
                    const auto u_idx = static_cast<std::size_t>(idx);
                    if (running_passage_matches[u_idx] != MATCH_CORRECT) {
                        running_passage_matches[u_idx] = pair.passage.matches[k];
                    }
                }
            }

            prev_cursor = e;
        }

        sanitize_order(p.order, p.matches);
        unsettled_prompts.push_back(std::move(p));
    }

    // Preserve already-finalized (is_final == true) prompts in unsettled_prompts until
    // they finish processing and settle. Only reconcile non-final prompts strictly by
    // index i against the new input's aligned prompts.
    std::vector<Prompt> finalized_unsettled;
    std::vector<Prompt> partial_unsettled;
    for (const auto& p : state_snapshot.unsettled_prompts) {
        if (p.is_final) {
            finalized_unsettled.push_back(p);
        } else {
            partial_unsettled.push_back(p);
        }
    }

    // Note the index of the first partial prompt
    std::size_t diff_idx = 0;
    const std::size_t min_len = std::min(partial_unsettled.size(), unsettled_prompts.size());
    while (diff_idx < min_len && prompts_equal(partial_unsettled[diff_idx], unsettled_prompts[diff_idx])) {
        ++diff_idx;
    }

    for (std::size_t idx = diff_idx; idx < partial_unsettled.size(); ++idx) {
        classifier_.cancel_prompt(partial_unsettled[idx]);
    }

    std::vector<Prompt> merged_unsettled;
    merged_unsettled.reserve(finalized_unsettled.size() + unsettled_prompts.size());
    for (const auto& p : finalized_unsettled) {
        merged_unsettled.push_back(p);
    }
    for (std::size_t idx = 0; idx < diff_idx; ++idx) {
        Prompt p = partial_unsettled[idx];
        if (is_final) {
            p.is_final = true;
        }
        merged_unsettled.push_back(std::move(p));
    }

    std::vector<Prompt> prompts_to_classify;
    prompts_to_classify.reserve(unsettled_prompts.size() - diff_idx);
    for (std::size_t idx = diff_idx; idx < unsettled_prompts.size(); ++idx) {
        Prompt p = std::move(unsettled_prompts[idx]);
        p.timestamp = next_timestamp_ms();
        p.status = "PENDING";
        p.question_type.clear();
        p.is_final = is_final;
        prompts_to_classify.push_back(p);
        merged_unsettled.push_back(std::move(p));
    }

    // Persist reconciled unsettled_prompts while preserving any status/question_type
    // update a finishing worker thread may have just committed for an identical prompt.
    GlobalState::instance().withWriteLock(
        [&](GlobalState::Data& d) {
            for (auto& next_p : merged_unsettled) {
                for (const auto& cur_p : d.unsettled_prompts) {
                    if (same_prompt_identity(cur_p, next_p) && is_classified(cur_p)) {
                        next_p.status = cur_p.status;
                        next_p.question_type = cur_p.question_type;
                        break;
                    }
                }
            }
            d.unsettled_prompts = merged_unsettled;
        },
        GlobalState::Field::UnsettledPrompts
    );

    for (const auto& p : prompts_to_classify) {
        classifier_.classify_prompt(p, [this](const Prompt& classified) {
            handle_prompt_classified(classified);
        });
    }

    if (is_final) {
        // Immediately settle any prompts that were already classified.
        settlePrompts();
        std::cout << "[Matching] Finalized input (" << M << " word(s) across "
                  << pairs.size() << " segment(s), score=" << best_final_score << ")"
                  << std::endl;
        return pairs;
    }

    std::cout << "[Matching] Updated unsettled_prompts for " << M << " word(s) across "
              << pairs.size() << " segment(s) (" << prompts_to_classify.size()
              << " reclassified, score=" << best_final_score << ")"
              << std::endl;

    return pairs;
}

bool MatchingService::settle_prompt(const Prompt& target) {
    std::string question_text;
    bool settled = false;

    GlobalState::instance().withWriteLock(
        [&](GlobalState::Data& d) {
            auto it = std::find_if(
                d.unsettled_prompts.begin(),
                d.unsettled_prompts.end(),
                [&](const Prompt& p) { return same_prompt_identity(p, target); }
            );
            if (it == d.unsettled_prompts.end()) {
                return;
            }
            if (!it->is_final || !is_classified(*it)) {
                return;
            }

            if (it->status == "QUESTION") {
                question_text = join_words(it->words);
                d.unsettled_prompts.erase(it);
                settled = true;
                return;
            }

            // status == "MATCH": apply diff_matches/diff_order starting at start_idx,
            // append Segment to settled_prompts, and remove only this prompt from unsettled_prompts.
            const int N = static_cast<int>(d.passage.words.size());
            if (!it->diff_matches.empty() && N > 0) {
                if (d.passage.matches.size() != static_cast<std::size_t>(N)) {
                    d.passage.matches.assign(static_cast<std::size_t>(N), MATCH_NONE);
                }
                if (d.passage.order.size() != static_cast<std::size_t>(N)) {
                    d.passage.order.assign(static_cast<std::size_t>(N), true);
                }

                const int s = it->start_idx;
                const int e = s + static_cast<int>(it->diff_matches.size());

                if (s > 0 && s < N && s != d.cursor) {
                    const auto u_prev = static_cast<std::size_t>(s - 1);
                    const auto u_curr = static_cast<std::size_t>(s);
                    const bool prev_covered =
                        d.passage.matches[u_prev] == MATCH_CORRECT &&
                        d.passage.matches[u_curr] == MATCH_CORRECT &&
                        d.passage.order[u_prev];
                    if (!prev_covered) {
                        d.passage.order[u_prev] = false;
                    }
                }

                for (std::size_t k = 0; k < it->diff_matches.size(); ++k) {
                    const int idx = s + static_cast<int>(k);
                    if (idx >= 0 && idx < N) {
                        const auto u_idx = static_cast<std::size_t>(idx);
                        if (d.passage.matches[u_idx] != MATCH_CORRECT) {
                            d.passage.matches[u_idx] = it->diff_matches[k];
                        }
                    }
                }

                for (std::size_t k = 0; k < it->diff_order.size(); ++k) {
                    const int idx = s + static_cast<int>(k);
                    if (idx >= 0 && idx < N) {
                        d.passage.order[static_cast<std::size_t>(idx)] = it->diff_order[k];
                    }
                }

                d.cursor = e;
                sanitize_order(d.passage.order, d.passage.matches);
            }

            Segment settled_seg;
            settled_seg.words = it->words;
            settled_seg.spacing = it->spacing;
            settled_seg.matches = it->matches;
            settled_seg.order = it->order;
            d.settled_prompts.push_back(std::move(settled_seg));
            d.unsettled_prompts.erase(it);
            settled = true;
        },
        GlobalState::Field::Multiple
    );

    if (!question_text.empty() && question_callback_) {
        question_callback_(question_text);
    }

    return settled;
}

void MatchingService::settlePrompts() {
    const std::vector<Prompt> snapshot = GlobalState::instance().getUnsettledPrompts();
    for (const auto& prompt : snapshot) {
        if (prompt.is_final && is_classified(prompt)) {
            settle_prompt(prompt);
        }
    }
}

std::vector<char> MatchingService::merge_matches(
    const std::vector<char> matches,
    const std::vector<SegmentPair>& pairs) {
    if (pairs.empty() || matches.empty()) return {};

    std::vector<char> merged{matches};
    for (const auto& pair : pairs) {
        for (int i = pair.passage_start_idx; i < pair.passage_end_idx; ++i) {
            if (i >= 0 && static_cast<std::size_t>(i) < matches.size() &&
                matches[static_cast<std::size_t>(i)] != MATCH_CORRECT) {
                merged[static_cast<std::size_t>(i)] =
                    pair.passage.matches[static_cast<std::size_t>(i - pair.passage_start_idx)];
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