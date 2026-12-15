from dataclasses import dataclass
from typing import List, Optional, Tuple


@dataclass
class MatchSegment:
    """Represents one contiguous aligned chunk of pattern P inside target T."""
    p_start: int      # 0-based start index in P (inclusive)
    p_end: int        # 0-based end index in P (exclusive)
    t_start: int      # 0-based start index in T (inclusive)
    t_end: int        # 0-based end index in T (exclusive)
    p_aligned: str    # Aligned substring of P (with '-' for gaps)
    t_aligned: str    # Aligned substring of T (with '-' for gaps)


@dataclass
class AlignmentResult:
    """Full output of the spliced semi-global alignment."""
    score: int
    segments: List[MatchSegment]


# Backpointer operation codes
OP_STOP = 0      # Reached row 0 (free start in T)
OP_DIAG = 1      # Match or mismatch: (i-1, j-1) -> (i, j)
OP_UP = 2        # Gap in T (character deleted from P): (i-1, j) -> (i, j)
OP_LEFT = 3      # Small gap in P (character skipped in T): (i, j-1) -> (i, j)
OP_JUMP = 4      # Flat-cost jump in T: (i-1, prev_col) -> (i, j)


def spliced_semi_global_align(
    target: str,
    pattern: str,
    match_score: int = 2,
    mismatch_penalty: int = 1,
    gap_penalty: int = 1,
    jump_penalty: int = 4,
    allow_backward_jumps: bool = False,
) -> AlignmentResult:
    """
    Finds the best fit of a short `pattern` inside a large `target`, allowing
    free leading/trailing gaps in `target` and flat-cost jumps across large gaps.

    Time Complexity:  O(len(pattern) * len(target))
    Space Complexity: O(len(pattern) * len(target))
    """
    M = len(pattern)
    N = len(target)

    if M == 0 or N == 0:
        return AlignmentResult(score=0, segments=[])

    # DP table: dp[i][j] = best score aligning pattern[:i] ending at target[j-1]
    dp = [[0] * (N + 1) for _ in range(M + 1)]

    # Backpointer tables:
    #   ops[i][j]       = which transition produced dp[i][j]
    #   jump_from[i][j] = the column k in row (i-1) we jumped from if ops[i][j] == OP_JUMP
    ops = [[OP_STOP] * (N + 1) for _ in range(M + 1)]
    jump_from = [[-1] * (N + 1) for _ in range(M + 1)]

    # Initialization:
    # 1. Row 0 is all 0s -> pattern can start matching anywhere in target for free.
    # 2. Col 0 penalizes skipping leading characters of pattern.
    for i in range(1, M + 1):
        dp[i][0] = -i * gap_penalty
        ops[i][0] = OP_UP

    # Fill the DP table row by row
    for i in range(1, M + 1):
        p_char = pattern[i - 1]

        # If backward jumps are allowed, precompute the single best column in row (i - 1).
        # Otherwise, we maintain a running prefix max strictly to the left of (j - 1).
        if allow_backward_jumps:
            row_best_val = dp[i - 1][0]
            row_best_col = 0
            for k in range(1, N + 1):
                if dp[i - 1][k] > row_best_val:
                    row_best_val = dp[i - 1][k]
                    row_best_col = k
        else:
            best_prev_val = float("-inf")
            best_prev_col = -1

        for j in range(1, N + 1):
            t_char = target[j - 1]
            sub_score = match_score if p_char == t_char else -mismatch_penalty

            # For forward-only jumps, update the running prefix max with column (j - 2).
            # (Column j - 1 is already handled by the standard diagonal transition.)
            if not allow_backward_jumps and j >= 2:
                if dp[i - 1][j - 2] > best_prev_val:
                    best_prev_val = dp[i - 1][j - 2]
                    best_prev_col = j - 2

            # 1. Diagonal: match or mismatch
            best_score = dp[i - 1][j - 1] + sub_score
            best_op = OP_DIAG
            best_jump_col = -1

            # 2. Up: delete character from pattern (gap in target)
            up_score = dp[i - 1][j] - gap_penalty
            if up_score > best_score:
                best_score = up_score
                best_op = OP_UP

            # 3. Left: small skip in target (gap in pattern)
            left_score = dp[i][j - 1] - gap_penalty
            if left_score > best_score:
                best_score = left_score
                best_op = OP_LEFT

            # 4. Flat-cost jump from an earlier (or any) column in row (i - 1)
            if allow_backward_jumps:
                jump_score = row_best_val - jump_penalty + sub_score
                if jump_score > best_score:
                    best_score = jump_score
                    best_op = OP_JUMP
                    best_jump_col = row_best_col
            elif best_prev_col != -1:
                jump_score = best_prev_val - jump_penalty + sub_score
                if jump_score > best_score:
                    best_score = jump_score
                    best_op = OP_JUMP
                    best_jump_col = best_prev_col

            dp[i][j] = best_score
            ops[i][j] = best_op
            jump_from[i][j] = best_jump_col

    # Semi-global end: find the highest score anywhere in the last row (free trailing gap in T)
    best_end_col = 0
    best_final_score = dp[M][0]
    for j in range(1, N + 1):
        if dp[M][j] > best_final_score:
            best_final_score = dp[M][j]
            best_end_col = j

    # Backtrack from (M, best_end_col) to row 0, splitting into segments on every OP_JUMP
    segments: List[MatchSegment] = []
    i, j = M, best_end_col

    # Buffers for the current segment (built in reverse, then flipped)
    p_buf: List[str] = []
    t_buf: List[str] = []
    seg_p_end = i
    seg_t_end = j

    def flush_segment(p_start: int, t_start: int) -> None:
        if p_buf or t_buf:
            segments.append(
                MatchSegment(
                    p_start=p_start,
                    p_end=seg_p_end,
                    t_start=t_start,
                    t_end=seg_t_end,
                    p_aligned="".join(reversed(p_buf)),
                    t_aligned="".join(reversed(t_buf)),
                )
            )
            p_buf.clear()
            t_buf.clear()

    while i > 0:
        op = ops[i][j]

        if op == OP_DIAG:
            p_buf.append(pattern[i - 1])
            t_buf.append(target[j - 1])
            i -= 1
            j -= 1

        elif op == OP_UP:
            p_buf.append(pattern[i - 1])
            t_buf.append("-")
            i -= 1

        elif op == OP_LEFT:
            p_buf.append("-")
            t_buf.append(target[j - 1])
            j -= 1

        elif op == OP_JUMP:
            # This cell (i, j) is the FIRST character of the current segment after the jump
            p_buf.append(pattern[i - 1])
            t_buf.append(target[j - 1])
            flush_segment(p_start=i - 1, t_start=j - 1)

            # Jump back to the end of the previous segment
            prev_col = jump_from[i][j]
            i -= 1
            j = prev_col
            seg_p_end = i
            seg_t_end = j

        else:
            break

    # Flush the initial segment once we hit row 0
    flush_segment(p_start=0, t_start=j)
    segments.reverse()

    return AlignmentResult(score=best_final_score, segments=segments)


def print_result(target: str, pattern: str, res: AlignmentResult) -> None:
    """Helper to display alignment segments cleanly."""
    print(f"Pattern: '{pattern}' | Score: {res.score} | Segments: {len(res.segments)}")
    for idx, seg in enumerate(res.segments, 1):
        print(f"  Segment {idx}: P[{seg.p_start}:{seg.p_end}] -> T[{seg.t_start}:{seg.t_end}]")
        print(f"    P: {seg.p_aligned}")
        print(f"    T: {seg.t_aligned}")
    print()


if __name__ == "__main__":
    text = "the quick brown fox jumps over the lazy dog in the quiet forest"

    # Single fuzzy match (1 typo: 'brwon' vs 'brown')
    res1 = spliced_semi_global_align(text, "quik brwn")
    print_result(text, "quik brwn", res1)

    # Split match across a large gap ('quick' at start, 'forest' at end)
    res2 = spliced_semi_global_align(text, "quicfore")
    print_result(text, "quicfore", res2)

    # Out-of-order split ('forest' then 'quick') with backward jumps enabled
    res3 = spliced_semi_global_align(text, "forequic", allow_backward_jumps=True)
    print_result(text, "forequic", res3)
    

    # Repeated pattern match ('the' repeated multiple times)
    res4 = spliced_semi_global_align(text, "thetheth")
    print_result(text, "thetheth", res4)
    
    res5 = spliced_semi_global_align(text, "the quick brwon ffffffffffffffffffffff")
    print_result(text, "the quick brwon ffffffffffffffffffffff", res5)