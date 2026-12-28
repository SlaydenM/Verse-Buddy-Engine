import json
import re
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

# Static prefix for KV cache reuse across turns.
SYSTEM_PROMPT = f"""You are the Dialogue Manager for a live verbatim recitation tutor.
A deterministic aligner handles exact word matching. You ONLY receive unmatched speech residuals and cursor state.

Return compact single-line JSON with an "actions" array containing ONLY "type" and "reply". Multiple actions may co-occur.

Action rules:
- ignore: Fillers or self-talk ("umm", "oh shoot", "wait", "let me think"). Set reply="".
- answer_question: 1 short sentence under 20 words answering from the passage, ending with a quick prompt to recite that line.
- give_hint: 1 short imagery or rhythm cue under 15 words. Never reveal the full line.
- meta_command: Navigation requests (skip, jump, restart, pause). Set reply="".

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
                    "reply": {
                        "type": "string",
                        "maxLength": 160,
                    },
                },
                "required": ["type", "reply"],
                "additionalProperties": False,
            },
        }
    },
    "required": ["actions"],
    "additionalProperties": False,
}


class ReplyStreamExtractor:
    """Incrementally extracts and unescapes JSON 'reply' strings as SSE tokens arrive."""

    _KEY_PATTERN = re.compile(r'"reply"\s*:\s*"$')

    def __init__(self) -> None:
        self.in_reply = False
        self.escape = False
        self.tail = ""
        self.printed_any = False
        self.current_reply_has_chars = False

    def feed(self, chunk: str) -> str:
        out: list[str] = []
        for ch in chunk:
            if not self.in_reply:
                self.tail = (self.tail + ch)[-16:]
                if self._KEY_PATTERN.search(self.tail):
                    self.in_reply = True
                    self.escape = False
                    self.current_reply_has_chars = False
                    self.tail = ""
                continue

            if self.escape:
                unescaped = {"n": "\n", "t": "\t", "r": "\r", '"': '"', "\\": "\\"}.get(ch, ch)
                out.append(self._emit(unescaped))
                self.escape = False
            elif ch == "\\":
                self.escape = True
            elif ch == '"':
                self.in_reply = False
            else:
                out.append(self._emit(ch))
        return "".join(out)

    def _emit(self, ch: str) -> str:
        prefix = ""
        if not self.current_reply_has_chars and self.printed_any:
            prefix = "\n"
        self.current_reply_has_chars = True
        self.printed_any = True
        return prefix + ch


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


def warm_prefix_cache() -> None:
    print("=== Warming KV Prefix Cache (Cold Prefill) ===")
    payload = {
        "model": "dialogue-manager",
        "messages": [
            {"role": "system", "content": SYSTEM_PROMPT},
            {"role": "user", "content": "warmup"},
        ],
        "temperature": 0.1,
        "max_tokens": 1,
        "cache_prompt": True,
        "stream": False,
    }
    req = urllib.request.Request(
        f"{BASE_URL}/v1/chat/completions",
        data=json.dumps(payload).encode("utf-8"),
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    t0 = time.perf_counter()
    with urllib.request.urlopen(req, timeout=60) as resp:
        res = json.loads(resp.read().decode("utf-8"))
    elapsed_ms = (time.perf_counter() - t0) * 1000
    t = res.get("timings", {})
    print(
        f"Cold prefill | cached={t.get('cache_n', 0)} tok | "
        f"evaluated={t.get('prompt_n', 0)} tok | "
        f"prompt_ms={t.get('prompt_ms', 0):.1f}ms | wall={elapsed_ms:.1f}ms\n"
    )


def send_residual_stream(cursor_line: int, last_matched: str, residual: str) -> None:
    user_payload = json.dumps(
        {
            "cursor_line": cursor_line,
            "last_matched_words": last_matched,
            "unmatched_residual": residual,
        }
    )
    payload = {
        "model": "dialogue-manager",
        "messages": [
            {"role": "system", "content": SYSTEM_PROMPT},
            {"role": "user", "content": user_payload},
        ],
        "temperature": 0.1,
        "max_tokens": 128,
        "cache_prompt": True,
        "stream": True,
        "stream_options": {"include_usage": True},
        "timings_per_token": True,
        "response_format": {
            "type": "json_schema",
            "json_schema": {
                "name": "dialogue_actions",
                "strict": True,
                "schema": ACTION_SCHEMA,
            },
        },
    }

    req = urllib.request.Request(
        f"{BASE_URL}/v1/chat/completions",
        data=json.dumps(payload).encode("utf-8"),
        headers={"Content-Type": "application/json"},
        method="POST",
    )

    print(f"Input (Line {cursor_line}): {residual!r}")
    print("Live Reply: ", end="", flush=True)

    extractor = ReplyStreamExtractor()
    raw_chunks: list[str] = []
    timings: dict = {}
    finish_reason: str | None = None

    t0 = time.perf_counter()
    ttft_ms: float | None = None
    first_reply_ms: float | None = None

    with urllib.request.urlopen(req, timeout=60) as resp:
        while raw_line := resp.readline():
            line = raw_line.decode("utf-8", errors="replace").strip()
            if not line.startswith("data: "):
                continue
            data_str = line[6:].strip()
            if data_str == "[DONE]":
                break

            chunk = json.loads(data_str)
            if chunk.get("timings"):
                timings = chunk["timings"]

            choices = chunk.get("choices") or []
            if not choices:
                continue

            if choices[0].get("finish_reason"):
                finish_reason = choices[0]["finish_reason"]

            delta = choices[0].get("delta", {}).get("content") or ""
            if not delta:
                continue

            if ttft_ms is None:
                ttft_ms = (time.perf_counter() - t0) * 1000
            raw_chunks.append(delta)

            live_text = extractor.feed(delta)
            if live_text:
                if first_reply_ms is None:
                    first_reply_ms = (time.perf_counter() - t0) * 1000
                print(live_text, end="", flush=True)
                # print(raw_line)

    wall_ms = (time.perf_counter() - t0) * 1000
    if not extractor.printed_any:
        print("(silent action)", end="")
    print()

    gen_ms = timings.get("predicted_ms", 0.0)
    gen_n = timings.get("predicted_n", 0)
    tps = timings.get("predicted_per_second") or (gen_n / (gen_ms / 1000) if gen_ms > 0 else 0.0)

    print(
        f"Telemetry  | TTFT={ttft_ms or 0:.0f}ms | first_reply={first_reply_ms or 0:.0f}ms | "
        f"cached={timings.get('cache_n', 0)} tok | new={timings.get('prompt_n', 0)} tok | "
        f"gen={gen_n} tok ({gen_ms:.0f}ms @ {tps:.1f} tok/s) | finish={finish_reason} | wall={wall_ms:.0f}ms"
    )

    raw_output = "".join(raw_chunks)
    try:
        parsed = json.loads(raw_output)
        print("Actions    |", json.dumps(parsed["actions"]))
    except json.JSONDecodeError as e:
        print(f"JSONDecodeError ({e}) | RAW OUTPUT: {raw_output}")
    print("-" * 72)


def run_test_suite() -> None:
    cases = [
        (1, "Beneath the vesper", "umm hold on let me think"),
        (2, "While sable tide-lines", "oh shoot wait, what does sable mean here?"),
        (3, "An amber lantern marks", "uhh I'm completely blanking, give me a subtle nudge"),
        (4, "Where quiet currents", "actually let's skip ahead to stanza two"),
        (6, "And silver frost", "wait what is a bastion and also give me a hint for line seven"),
    ]
    for line, matched, residual in cases:
        send_residual_stream(line, matched, residual)


def run_interactive() -> None:
    cursor_line = 1
    print("Interactive streaming mode. Commands: /line <1-8> | /quit\n")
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
        send_residual_stream(cursor_line, "(simulated cursor)", text)


if __name__ == "__main__":
    wait_for_server()
    warm_prefix_cache()
    if "--test" in sys.argv:
        run_test_suite()
    else:
        run_interactive()