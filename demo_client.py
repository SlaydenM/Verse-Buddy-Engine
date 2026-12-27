import json
import sys
import time
import urllib.error
import urllib.request

BASE_URL = "http://127.0.0.1:8081"

PASSAGE = """[Stanza 1]
Line 1: Beneath the vesper bell the harbor sleeps,
Line 2: While sable tide-lines climb the weathered pier,
Line 3: An amber lantern marks the rocky deeps,
Line 4: Where quiet currents draw the drifting near.

[Stanza 2]
Line 5: Beyond the bastion wall the night grows still,
Line 6: And silver frost collects along the stone,
Line 7: Each patient watchman climbs the narrow hill,
Line 8: To guard the luminous beacon left alone."""

# Keep this prefix 100% static for the entire session so KV cache hits every turn.
SYSTEM_PROMPT = f"""You are the Dialogue Manager for a live verbatim recitation tutor.
A deterministic aligner already handles exact word matching. You ONLY receive unmatched speech residuals along with the user's current cursor state.

Return a JSON object containing an "actions" array. Multiple actions may co-occur for a single utterance (for example, ignoring a filler phrase AND answering a question in the same breath).

Action rules:
- ignore: Fillers, disfluencies, or self-talk ("umm", "oh shoot", "wait", "let me think"). Set reply="", hint_level=0, command="none", target_stanza=0.
- answer_question: Answer concisely in 1-2 sentences using the passage context, explain why the author chose the exact wording/rhythm, and end with a short re-binding prompt telling the learner to recite the line containing that word.
- give_hint: Never spoil the full line unless requested (hint_level=4). Default to hint_level=1 (imagery/meaning cue) or 2 (rhythm/rhyme cue).
- meta_command: Map navigation intents to command (restart_passage, jump_to_stanza, skip_line, pause_session).

PASSAGE:
{PASSAGE}
"""

ACTION_SCHEMA = {
    "type": "object",
    "properties": {
        "actions": {
            "type": "array",
            "items": {
                "type": "object",
                "properties": {
                    "type": {
                        "type": "string",
                        "enum": ["ignore", "answer_question", "give_hint", "meta_command"],
                    },
                    # "span": {
                    #     "type": "string",
                    #     "description": "Slice of the user's utterance this action addresses.",
                    # },
                    "reply": {
                        "type": "string",
                        "description": "Response text for answer_question or give_hint; empty string otherwise. Response less than 30 words",
                    },
                    # "hint_level": {
                    #     "type": "integer",
                    #     "minimum": 0,
                    #     "maximum": 4,
                    # },
                    # "command": {
                    #     "type": "string",
                    #     "enum": ["none", "restart_passage", "jump_to_stanza", "skip_line", "pause_session"],
                    # },
                    # "target_stanza": {
                    #     "type": "integer",
                    #     "minimum": 0,
                    # },
                },
                # "required": ["type", "span", "reply", "hint_level", "command", "target_stanza"],
                "required": ["type", "reply"],
                "additionalProperties": False,
            },
        }
    },
    "required": ["actions"],
    "additionalProperties": False,
}


def wait_for_server(timeout_s: int = 180) -> None:
    print(f"Waiting for llama-server at {BASE_URL}/health ...")
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        try:
            with urllib.request.urlopen(f"{BASE_URL}/health", timeout=3) as resp:
                if resp.status == 200:
                    print("Server ready.\n")
                    return
        except (urllib.error.URLError, TimeoutError):
            pass
        time.sleep(2)
    raise RuntimeError("Timed out waiting for llama-server (check `docker compose logs -f`).")


def post_chat(messages: list[dict], max_tokens: int = 128, use_schema: bool = True) -> dict:
    payload = {
        "model": "dialogue-manager",
        "messages": messages,
        "temperature": 0.1,
        "max_tokens": max_tokens,
        "cache_prompt": True,
    }
    if use_schema:
        payload["response_format"] = {
            "type": "json_schema",
            "json_schema": {
                "name": "dialogue_actions",
                "strict": True,
                "schema": ACTION_SCHEMA,
            },
        }

    req = urllib.request.Request(
        f"{BASE_URL}/v1/chat/completions",
        data=json.dumps(payload).encode("utf-8"),
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=60) as resp:
        return json.loads(resp.read().decode("utf-8"))


def warm_prefix_cache() -> None:
    print("=== Warming KV Prefix Cache (Cold Prefill) ===")
    t0 = time.perf_counter()
    res = post_chat(
        messages=[
            {"role": "system", "content": SYSTEM_PROMPT},
            {"role": "user", "content": "warmup"},
        ],
        max_tokens=1,
        use_schema=False,
    )
    elapsed_ms = (time.perf_counter() - t0) * 1000
    timings = res.get("timings", {})
    print(
        f"Cold prefill done | cached={timings.get('cache_n', 0)} tok | "
        f"evaluated={timings.get('prompt_n', 0)} tok | "
        f"prompt_ms={timings.get('prompt_ms', 0):.1f}ms | wall={elapsed_ms:.1f}ms\n"
    )


def send_residual(cursor_line: int, last_matched: str, residual: str) -> None:
    user_payload = json.dumps(
        {
            "cursor_line": cursor_line,
            "last_matched_words": last_matched,
            "unmatched_residual": residual,
        }
    )

    t0 = time.perf_counter()
    res = post_chat(
        messages=[
            {"role": "system", "content": SYSTEM_PROMPT},
            {"role": "user", "content": user_payload},
        ],
        max_tokens=256,
        use_schema=True,
    )
    elapsed_ms = (time.perf_counter() - t0) * 1000

    timings = res.get("timings", {})
    raw_content = res["choices"][0]["message"]["content"]
    parsed = json.loads(raw_content)

    print(f"Input (Line {cursor_line}): {residual!r}")
    print(
        f"KV Telemetry   | cached={timings.get('cache_n', 0)} tok | "
        f"new_prompt={timings.get('prompt_n', 0)} tok | "
        f"prompt_ms={timings.get('prompt_ms', 0):.1f}ms | "
        f"gen_ms={timings.get('predicted_ms', 0):.1f}ms | wall={elapsed_ms:.1f}ms"
    )
    print(json.dumps(parsed, indent=2))
    print("-" * 60)


def run_test_suite() -> None:
    cases = [
        (1, "Beneath the vesper", "umm hold on let me think"),
        (2, "While sable tide-lines", "oh shoot wait, what does sable mean here?"),
        (3, "An amber lantern marks", "uhh I'm completely blanking, give me a subtle nudge"),
        (4, "Where quiet currents", "actually let's skip ahead to stanza two"),
        (6, "And silver frost", "wait what is a bastion and also give me a hint for line seven"),
    ]
    for line, matched, residual in cases:
        send_residual(line, matched, residual)


def run_interactive() -> None:
    cursor_line = 1
    print("Interactive mode. Type unmatched speech residuals.")
    print("Commands: /line <1-8> to move cursor | /quit to exit\n")
    while True:
        try:
            text = input(f"[Line {cursor_line}] > ").strip()
        except (EOFError, KeyboardInterrupt):
            print()
            break
        if not text or text == "/quit":
            break
        if text.startswith("/line "):
            try:
                cursor_line = max(1, min(8, int(text.split()[1])))
                print(f"Cursor moved to Line {cursor_line}.\n")
            except ValueError:
                print("Usage: /line <1-8>\n")
            continue
        send_residual(cursor_line, "(simulated cursor)", text)


if __name__ == "__main__":
    wait_for_server()
    warm_prefix_cache()
    if "--test" in sys.argv:
        run_test_suite()
    else:
        run_interactive()