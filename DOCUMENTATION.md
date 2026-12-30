# Verse Buddy — Developer Documentation

> **Status:** Active prototype — **all subsystems are currently in progress** and none are considered production-complete.  
> **Repositories:** `Verse-Buddy` (Laravel 13 + Inertia/React frontend + MySQL) and `Verse-Buddy-Engine` (C++20 WebSocket engine + Sherpa-ONNX ASR + Double Metaphone matcher + llama.cpp client).

---

## Table of Contents

1. [Project Overview & Goals](#1-project-overview--goals)
2. [System Architecture & Docker Topology](#2-system-architecture--docker-topology)
3. [Repository Structure](#3-repository-structure)
4. [WebSocket Protocol Specification (Frontend ↔ Engine)](#4-websocket-protocol-specification-frontend--engine)
   - [Connection Lifecycle & Single-Client Mode](#41-connection-lifecycle--single-client-mode)
   - [Client → Engine Text Messages (JSON)](#42-client--engine-text-messages-json)
   - [Client → Engine Binary Frames (Live Audio)](#43-client--engine-binary-frames-live-audio)
   - [Engine → Client Text Messages (JSON)](#44-engine--client-text-messages-json)
   - [GlobalState JSON Schema & Diff Format](#45-globalstate-json-schema--diff-format)
   - [End-to-End Sequence Diagrams](#46-end-to-end-sequence-diagrams)
   - [Concurrency, Memory Safety & JSON Parsing Guarantees](#47-concurrency-memory-safety--json-parsing-guarantees)
5. [Engine ↔ Laravel Backend API & Database](#5-engine--laravel-backend-api--database)
   - [Current Laravel API Routes](#51-current-laravel-api-routes)
   - [Current Laravel Web Routes](#52-current-laravel-web-routes)
   - [Engine HTTP Client Prototype (`test_sender.cpp`)](#53-engine-http-client-prototype-test_sendercpp)
   - [MySQL / Eloquent Schema](#54-mysql--eloquent-schema)
   - [Planned Periodic Persistence Sync](#55-planned-periodic-persistence-sync)
6. [Frontend Architecture (`Verse-Buddy`)](#6-frontend-architecture-verse-buddy)
7. [Engine Subsystems (`Verse-Buddy-Engine`)](#7-engine-subsystems-verse-buddy-engine)
   - [Session Server (`session.hpp` / `session.cpp`)](#71-session-server-sessionhpp--sessioncpp)
   - [GlobalState Store (`global_state.hpp` / `global_state.cpp`)](#72-globalstate-store-global_statehpp--global_statecpp)
   - [ASR Service (`asr.hpp` / `asr.cpp`)](#73-asr-service-asrhpp--asrcpp)
   - [Matching Service (`matching/matching.hpp` / `matching.cpp`)](#74-matching-service-matchingmatchinghpp--matchingcpp)
   - [DialogueManager & DialogueStream (`dialogue/`)](#75-dialoguemanager--dialoguestream-dialogue)
8. [Development, Build & Runtime Operations](#8-development-build--runtime-operations)
9. [Known Issues, Discrepancies & Technical Debt](#9-known-issues-discrepancies--technical-debt)
10. [Roadmap & Future Vision](#10-roadmap--future-vision)

---

## 1. Project Overview & Goals

**Verse Buddy** is a self-hosted, live verbatim **scripture memorization tutor**.

- **Target users:** People memorizing scripture passages verbatim.
- **Core experience:** Combines three capabilities in one live session:
  1. **Live voice recitation** (with optional typed input) transcribed incrementally via streaming ASR.
  2. **Word-level color display** highlighting each word in both the passage and the user's active prompt (`Correct`, `Incorrect`, `Alike`, `Jumped`, `Swapped`) plus cursor tracking and optional blanking/masking.
  3. **Local AI tutoring** (`DialogueManager`) that answers questions, gives hints without spoiling the text, and reveals guidance grounded in the current passage and cursor position.
- **Why local / self-hosted?** Cost minimization. All inference (ASR + LLM) runs on the developer's own GPU server with no per-token external API fees.
- **Scale model:** Intentionally **single-client** (one active WebSocket client per engine instance).
- **Model baseline:**
  - **Local development:** `unsloth/Qwen3.5-4B-GGUF:Q4_K_M` (llama.cpp CUDA) + Sherpa-ONNX streaming Zipformer (`sherpa-onnx-streaming-zipformer-en-2023-06-26`, CUDA).
  - **Production target:** A larger, more capable Qwen model running on the same self-hosted server architecture.

---

## 2. System Architecture & Docker Topology

All four runtime services share the Docker bridge network `laravel`, defined in `Verse-Buddy/docker-compose.yaml`.

```mermaid
flowchart LR
    Browser["Browser (React / Inertia)"]
    App["verse_buddy_app (Laravel 13 :8000)"]
    DB["laravel_mysql (MySQL 8.4 :3308->3306)"]
    Engine["verse_buddy_engine (C++20 Boost.Beast :8080)"]
    LLM["dialogue-manager (llama.cpp CUDA :8081->8080)"]

    Browser -- "HTTP / Inertia" --> App
    App -- "SQL" --> DB
    Browser -- "WebSocket ws://localhost:8080 (JSON + Float32 PCM)" --> Engine
    Engine -- "HTTP SSE POST /v1/chat/completions" --> LLM
    Engine -. "HTTP POST /api/engine-event (prototype / planned sync)" .-> App
```

### Container & Port Matrix

| Container | Image / Build | Host Port | Container Port | Key Mounts & Hardware |
|---|---|---|---|---|
| `verse_buddy_app` | `./Dockerfile` (Laravel 13 / PHP 8.3) | `8000` | `8000` | `.:/var/www/` |
| `verse_buddy_engine` | `../Verse-Buddy-Engine/Dockerfile` (CUDA 13.2 + GCC + Ninja + Sherpa-ONNX v2.0.4) | `8080` | `8080` | `../Verse-Buddy-Engine:/app`, `./models:/models:ro`, `./README.md:/README.md:ro`, **NVIDIA GPU (all)** |
| `dialogue-manager` | `ghcr.io/ggml-org/llama.cpp:server-cuda` | `8081` | `8080` | `../Verse-Buddy-Engine/models:/models`, `./kv-cache:/cache`, **NVIDIA GPU (1)** |
| `laravel_mysql` | `mysql:8.4` | `3308` | `3306` | Named volume `mysql_data:/var/lib/mysql` |

### llama.cpp Runtime Flags (`dialogue-manager`)

Key flags configured in `docker-compose.yaml`:
- `--hf-repo unsloth/Qwen3.5-4B-GGUF:Q4_K_M` (commented alternatives: `Qwen3.5-9B-GGUF:UD-xQ4_K_XL`, `Qwen3.5-2B-GGUF:Q4_K_M`)
- `--no-mmproj`, `--alias dialogue-manager`, `--host 0.0.0.0`, `--port 8080`
- `--n-gpu-layers all`, `--fit off`, `--ctx-size 2048`, `--parallel 1`
- `--batch-size 512`, `--ubatch-size 256`, `--jinja`, `--flash-attn on`
- `--chat-template-kwargs '{"enable_thinking":false}'` (disables reasoning/thinking tokens for lower TTFT)

> **Networking note:** `DialogueManager` in `Verse-Buddy-Engine/src/main.cpp` currently connects to `"host.docker.internal:8081"` rather than the Docker DNS name `"dialogue-manager:8080"`. Both reach the same llama.cpp server when running with host port mapping `8081:8080`, though `"http://dialogue-manager:8080"` works directly over the `laravel` bridge network without relying on `host.docker.internal`.

---

## 3. Repository Structure

### `Verse-Buddy` (Web App & Persistence Layer)

| Path | Role | Status |
|---|---|---|
| `routes/web.php` | Web routes (`/` → `/quiz`, `/quiz`, `/recite`, `/dashboard`, `settings.php`) | In progress |
| `routes/api.php` | API routes (`GET /api/user`, `POST /api/engine-event`) | Prototype |
| `app/Http/Controllers/QuizController.php` | Loads passage and renders Inertia `quiz` page | Prototype (hardcoded `id = 3`) |
| `app/Models/Passage.php`, `Verse.php`, `PassageVerse.php`, `Book.php` | Eloquent models generated by Reliese | Prototype |
| `app/Models/User.php`, `Passkey.php`, `Session.php`, `Cache.php`, `Job.php` | Laravel starter-kit auth/infra models (Fortify, 2FA, passkeys) | Starter kit |
| `resources/js/pages/quiz.tsx` | Primary practice page integrating WebSocket, ASR, matching, and live dialogue | Active / in progress |
| `resources/js/services/session.ts` | `SessionService` WebSocket client, PCM audio capture/resampling, JSON event router | Active / in progress |
| `resources/js/services/state.ts` | `GlobalStateStore` mirroring backend `GlobalState`, tokenization helper `buildSegmentFromText` | Active / in progress |
| `resources/js/components/PassageBox.tsx` | Dark card rendering word-level match colors, active cursor, masking blanks, footer metrics | Active / in progress |
| `resources/js/components/InputBox.tsx` | Start/Stop(+Mic), Reset, Mask controls, settled history (max 5), mirrored word-colored textarea | Active / in progress |
| `resources/js/components/DialogueBox.tsx` | Latest Q&A turn, question form, reverse-chronological history | Active / in progress |
| `resources/js/components/StateBox.tsx` | Live JSON inspector for `GlobalState` | Dev tool |
| `resources/js/pages/client.tsx`, `recite.tsx`, `resources/js/hooks/useAudioStreamer.ts` | Earlier standalone WebSocket / audio streaming prototypes | Legacy / in progress |

### `Verse-Buddy-Engine` (Real-Time C++20 Engine)

| Path | Role | Status |
|---|---|---|
| `CMakeLists.txt` | Builds `server`, `health_check`, `test_sender` (C++20, Boost headers, Threads, CURL, `nlohmann_json`, `sherpa-onnx-c-api`) | Active |
| `Dockerfile` | CUDA 13.2 devel image, installs GCC/CMake/Ninja/Boost/CURL/nlohmann-json3-dev + Sherpa-ONNX v2.0.4 | Active |
| `run.sh` | Hot-rebuild loop using `entr` watching `/app/src` | Dev tool |
| `src/main.cpp` | Entry point wiring `AsrService`, `MatchingService`, `Session`, and per-connection `DialogueManager` | Active / in progress |
| `src/session.hpp`, `src/session.cpp` | Single-client Boost.Beast/Asio WebSocket server on `0.0.0.0:8080` | Active / in progress |
| `src/global_state.hpp`, `src/global_state.cpp` | Thread-safe singleton state store with `shared_mutex`, listeners, JSON load/diff/snapshot | Active / in progress |
| `src/asr.hpp`, `src/asr.cpp` | Sherpa-ONNX online Zipformer transducer wrapper (CUDA/CPU, hotwords, endpointing) | Active / in progress |
| `src/matching/matching.hpp`, `src/matching/matching.cpp` | Semi-global DP aligner with flat-cost jumps + Double Metaphone phonetic keys | Active / in progress |
| `src/matching/double-metaphone/` | Third-party Double Metaphone C++ implementation | Active |
| `src/dialogue/dialogue.hpp`, `src/dialogue/dialogue.cpp` | libcurl HTTP/SSE client to llama.cpp with JSON schema constrained decoding & KV warmup | Active / in progress |
| `src/dialogue/dialogue-stream.hpp`, `src/dialogue/dialogue-stream.cpp` | Incremental state-machine extractor unescaping JSON `"reply"` field from SSE deltas | Active / in progress |
| `src/dialogue/main.cpp` | Standalone CLI dialogue test harness (currently out of sync with new signatures) | Stale prototype |
| `src/health.cpp` | Minimal container keep-alive / default CMD (`/build/health_check`) | Utility |
| `src/test_sender.cpp` | Prototype HTTP POST client (`httplib.h`) targeting `http://app:8000/api/engine-event` | Prototype |
| `src/httplib.h` | Single-header cpp-httplib library | Dependency |
| `demo_client.py`, `matching.py`, `export_bpe_vocab.py`, `preprocess.py` | Python prototypes & offline tooling | Prototype / tooling |
| `models/` | Mounted read-only to `/models`: Sherpa-ONNX Zipformer + GGUF LLMs (Qwen3.5-4B/9B, Ministral-3-8B) | Local assets |

---

## 4. WebSocket Protocol Specification (Frontend ↔ Engine)

The frontend (`SessionService` in `resources/js/services/session.ts`) connects directly to the C++ engine (`session::Session` in `src/session.cpp`).

- **Endpoint:** `ws://localhost:8080` (server binds `0.0.0.0:8080`)
- **Transport:** RFC 6455 WebSocket over plain TCP (no TLS in current dev setup)
- **Max incoming message size:** `10 * 1024 * 1024` bytes (10 MB)
- **HTTP upgrade header limit:** `65536` bytes (64 KB)
- **JSON parser:** `nlohmann::json` on engine side; native `JSON.parse` / `JSON.stringify` on browser side.
- **Text frame encoding:** UTF-8 JSON objects. Every server message includes a string `"type"` field.
- **Binary frames:** Raw 16 kHz mono IEEE-754 `float32` PCM audio (client → engine only).

### 4.1 Connection Lifecycle & Single-Client Mode

1. Engine starts `boost::asio::io_context ioc_{1}` (single IO thread), opens TCP acceptor with `reuse_address(true)`, and calls `acceptor_.listen(1)`.
2. Only **one** active `ClientConnection` is accepted at a time (`active_client_` weak pointer guarded by `active_client_mutex_`). Additional connections wait in the listen backlog until the current client closes and `onClientClosed()` re-arms `doAccept()`.
3. Immediately after WebSocket upgrade (`onAccept`):
   - Engine subscribes to `GlobalState::instance().subscribeDiff(...)` so every subsequent state mutation is pushed as `state_update`.
   - Engine sends `{"type":"ack","status":"connected"}`.
   - Engine begins async read loop (`doRead()`).
4. Frontend `ws.onopen` immediately sends `{ "type": "connect", "state": globalState.getState() }` to hydrate backend `GlobalState` **without echoing it back** (`notify=false`).
5. On disconnect (client sends `{"type":"disconnect"}` or socket closes):
   - Engine fires `onDisconnect` handler (stops ASR if active, sets `session_active = false`).
   - Engine unsubscribes its `GlobalState` diff listener (`cleanup()`).
   - For explicit `disconnect` messages, engine sends `{"type":"ack","event":"disconnect"}`, drains any queued writes, and performs `ws_.async_close(websocket::close_code::normal)`.
   - Frontend stops microphone capture, clears timers, and emits `{ type: "status", snapshot }` with `connectionStatus: "disconnected"`.

> **Important quirk:** Because `Session` uses `io_context ioc_{1}`, long-running handlers must **never** block the IO thread. `onQuestion` explicitly spawns a `std::jthread` so token deltas stream live immediately. However, `onAudio` (ASR decoding) and `onPrompt` (DP alignment) currently run synchronously on the IO thread.

---

### 4.2 Client → Engine Text Messages (JSON)

Every incoming text frame must be a JSON object with a string `"type"` field. Missing/invalid JSON or missing `"type"` triggers an `error` response and keeps the connection open.

#### 1. `connect` — Hydrate Initial State & Initialize `DialogueManager`

Sent automatically by `SessionService.connect()` on `ws.onopen` and by `SessionService.syncState()` when the user resets or switches passages.

```json
{
  "type": "connect",
  "state": {
    "passage": {
      "text": "In the beginning God created the heaven and the earth.",
      "words": ["in", "the", "beginning", "god", "created", "the", "heaven", "and", "the", "earth"],
      "spacing": [" ", " ", " ", " ", " ", " ", " ", " ", " ", "."],
      "matches": [" ", " ", " ", " ", " ", " ", " ", " ", " ", " "],
      "order": [true, true, true, true, true, true, true, true, true, true],
      "phoneticKeys": [],
      "start_idx": 0,
      "end_idx": 10,
      "is_settled": false
    },
    "prompts": [],
    "cursorA": 0,
    "cursorB": 0,
    "dialogueResponses": [],
    "challengeScores": [],
    "mastery": 0,
    "historicalContext": "Genesis 1:1 · ..."
  }
}
```

- **Fallback behavior:** If `"state"` is absent or not an object, the engine loads the root `msg` object itself via `GlobalState::instance().loadFromJson(msg, /*notify=*/false)`.
- **Side effects (`main.cpp` `onConnect`):**
  1. Computes Double Metaphone `phoneticKeys` for `passage.words` and calls `setSegmentPhoneticKeys(SegmentTarget::Passage, keys)` (which **does** trigger a `state_update` diff back to the client!).
  2. Instantiates a fresh `std::shared_ptr<dialogue::DialogueManager>("host.docker.internal:8081", passage.text)` with `dialogue_handlers` attached.
- **Response:** `{"type":"ack","event":"connect"}`

#### 2. `disconnect` — Graceful Session Close

```json
{ "type": "disconnect" }
```

- **Side effects:** Fires `onDisconnect` (once per connection; stops ASR), drains write queue, closes WebSocket with code `1000` (normal).
- **Response:** `{"type":"ack","event":"disconnect"}`
- **Frontend fallback:** `SessionService.disconnect()` starts a 1500 ms timer and force-closes the socket if it is still `OPEN`.

#### 3. `start_session` — Load ASR Model & Begin Audio Stream

```json
{ "type": "start_session" }
```

- **Side effects:** Calls `asr_service.start()` (lazily loads Sherpa-ONNX model on first call if not yet loaded) and sets `session_active = true`.
- **Response:** `{"type":"ack","event":"start_session","asr_ready":true}` (or `false` if model load failed).
- **Frontend reaction:** When `sessionActive && asrReady && !micStreaming`, `quiz.tsx` automatically calls `service.startMic()`.

#### 4. `stop_session` — Stop ASR Stream & Flush Final Transcript

```json
{ "type": "stop_session" }
```

- **Side effects:** Sets `session_active = false`, calls `asr_service.stop()` (flushes remaining buffered audio without unloading the model). If `final_res.has_transcript` is true, splits words and calls `matching_service.find_matches(words)`.
- **Response:** `{"type":"ack","event":"stop_session"}`
- **Frontend reaction:** Stops microphone capture and sets `sessionActive = false`, `asrReady = false`.

#### 5. `reset` — Reset GlobalState & ASR Stream

```json
{ "type": "reset" }
```

- **Side effects:** Calls `GlobalState::instance().reset()` (which emits a `state_update` diff of reset fields) and resets the active ASR stream (preserving hotwords) if active.
- **Response:** `{"type":"ack","event":"reset"}`
- **Note:** Currently, `quiz.tsx`'s `handleReset()` rebuilds the fresh passage state locally and calls `service.syncState()` (sending `connect`) instead of sending `{"type":"reset"}` directly.

#### 6. `input` — Submit Typed or Pre-Tokenized Recitation Input

An **input** represents a potential series of prompts (typed or spoken). Contrasted with `type: "question"`.

```json
{
  "type": "input",
  "words": ["in", "the", "beginning"],
  "is_settled": false
}
```

- **Accepted field fallbacks (checked in order):**
  1. `"words"`: array of strings (primary format sent by `SessionService.sendInput()`)
  2. `"text"`: string (split on whitespace by engine)
  3. `"input"`: string (split on whitespace by engine)
- **`is_settled`:** boolean (optional, defaults to `false`).
  - `false`: unsettled / tentative input. `MatchingService` reads `GlobalState` (state A) **without modifying it** and emits a direct `tentative_state` message containing updated `matches` & `order`.
  - `true`: finalized input. `MatchingService` updates `GlobalState` (state A → state B, storing prompt in `GlobalState.prompts`, capped at `kMaxPrompts = 5`), triggering an automatic `state_update` push that brings client and server back into sync.
- **Response:** No direct `ack`. Emits `tentative_state` when `is_settled == false`, or `state_update` when `is_settled == true`.

#### 7. `question` — Ask the AI Dialogue Manager

```json
{
  "type": "question",
  "text": "What does vesper mean?"
}
```

- **Accepted field fallbacks (checked in order):**
  1. `"text"` (primary format sent by `SessionService.sendQuestion()`)
  2. `"question"`
- **Side effects:**
  - If a dialogue stream is already running (`dialogue_busy.exchange(true)`), replies immediately with `{"type":"error","message":"Dialogue is still streaming a response."}` and returns.
  - If no `DialogueManager` exists yet (no `connect` received), emits `error` + `dialogue_done` and resets `dialogue_busy`.
  - Atomically snapshots `GlobalState` and builds `next_text` from `passage.words[cursor_a..]` (joining with `passage.spacing` when sizes match, or `' '` otherwise).
  - Emits `{"type":"dialogue_start","question":"..."}` and spawns a `std::jthread` capturing `dm`, `next_text`, and `question` **by value**. Calls `wait_for_server()` and `warm_prefix_cache()` once per connection, then `stream_response(next_text, question)`.
- **Responses:** `dialogue_start`, zero or more `dialogue_delta` messages streamed live, optional `error` on failure, and always a final `dialogue_done`.

#### 8. Unknown `type`

Engine responds with:
```json
{ "type": "error", "message": "Unknown message type: <type>" }
```

---

### 4.3 Client → Engine Binary Frames (Live Audio)

When `ws_.got_binary()` is true, the engine treats the payload as raw PCM audio and invokes `onAudio(data, byte_len)`.

| Parameter | Value | Source |
|---|---|---|
| Encoding | IEEE-754 32-bit little-endian float (`Float32Array`) | `session.ts` |
| Sample rate | `16000` Hz (linearly resampled in browser if `AudioContext.sampleRate !== 16000`) | `TARGET_SAMPLE_RATE` |
| Channels | `1` (mono) | `channelCount: 1` |
| Frame size | `1600` samples = `6400` bytes = `100 ms` per WebSocket binary frame | `CHUNK_SAMPLES` |
| Processing constraints | `echoCancellation: true`, `noiseSuppression: true` | `getUserMedia()` |
| Engine validation | Drops frame silently if `!session_active`, `!asr_service.isActive()`, `byte_len == 0`, or `byte_len % sizeof(float) != 0` | `asr.cpp` |

**Pipeline:** `AudioWorkletNode ("pcm-capture-processor")` → linear downsample to 16 kHz → queue until 1600 samples → `ws.send(chunk.buffer)` → `SherpaOnnxOnlineStreamAcceptWaveform()` → decode loop → if transcript changed (partial) or endpoint detected (final), invoke `matching_service.find_matches(words, res.is_final)` → `GlobalState` diff broadcast as `state_update`.

*(Note: `useAudioStreamer.ts` is an older hook that sends `Int16Array` PCM — incompatible with the current `AsrService`, which expects `float32`.)*

---

### 4.4 Engine → Client Text Messages (JSON)

#### 1. `ack` — Connection / Command Acknowledgements

| Event | Payload |
|---|---|
| On socket accept | `{"type":"ack","status":"connected"}` |
| After `connect` | `{"type":"ack","event":"connect"}` |
| After `disconnect` | `{"type":"ack","event":"disconnect"}` |
| After `start_session` | `{"type":"ack","event":"start_session","asr_ready":true}` |
| After `stop_session` | `{"type":"ack","event":"stop_session"}` |
| After `reset` | `{"type":"ack","event":"reset"}` |

#### 2. `state_update` — Incremental `GlobalState` Diff

Emitted automatically whenever `GlobalState` mutates via `withWriteLock`, `set*`, `loadFromJson(..., notify=true)`, or `reset()`. Only fields that actually changed (`prev != curr`) are included inside `"changes"`.

```json
{
  "type": "state_update",
  "changes": {
    "passage": { "...": "full Segment object when any passage field changed" },
    "prompts": [ { "...": "full Segment array when prompts changed" } ],
    "cursorA": 4
  }
}
```

Frontend applies changes via `globalState.applyChanges(changes, "remote")`.

#### 3. `tentative_state` — Unsettled Matching Update (Direct, Bypasses `GlobalState`)

Emitted directly by `MatchingService` when `is_settled == false`. Leaves backend `GlobalState` unchanged at state A while multiple unsettled reruns update `matches` and `order` in the client. When input settles (`is_settled == true`), `GlobalState` moves to state B and pushes a normal `state_update` to bring both sides back in sync.

```json
{
  "type": "tentative_state",
  "passage": { "matches": ["C", "C", " "], "order": [true, true, true] },
  "prompt": {
    "words": ["in", "the"],
    "spacing": [" ", ""],
    "matches": ["C", "C"],
    "order": [true, true],
    "is_settled": false,
    "start_idx": 0,
    "end_idx": 2
  }
}
```

#### 4. `dialogue_start` — Start of Dialogue Turn

```json
{ "type": "dialogue_start", "question": "What does vesper mean?" }
```

Sent before streaming begins so backend-triggered turns (e.g. trailing red `'I'` words from `onInput`) open a fresh `dialogue_responses` entry in the frontend.

#### 5. `dialogue_delta` — Live Streamed Reply Chunk

Emitted once per non-empty string returned by `DialogueStream::feed(delta)`.

```json
{
  "type": "dialogue_delta",
  "delta": "Sable means dark "
}
```

Frontend emits `{ type: "dialogue_delta", delta }` from `SessionService` and `quiz.tsx` appends `event.delta` onto `dialogueResponses[last].response`.

#### 4. `dialogue_done` — End of Dialogue Stream

Always emitted when the dialogue worker finishes (after success, silent action, empty passage error, or thrown exception).

```json
{ "type": "dialogue_done" }
```

Frontend clears `dialogueStreamingRef.current = false` so the user can ask another question.

#### 5. `error` — Recoverable Error Message

```json
{ "type": "error", "message": "Dialogue is still streaming a response." }
```

Frontend calls `setError(message)`, stores it in `status.lastError`, logs it, and renders a dismissible/visible alert banner in `quiz.tsx`.

---

### 4.5 GlobalState JSON Schema & Diff Format

Backend `GlobalState` (`src/global_state.hpp`) is the primary source of truth. The frontend (`resources/js/services/state.ts`) is a minimal reflection holding only the 5 client-facing fields (the sole exception being tentative unsettled `matches` and `order`).

```ts
// Backend-only types
interface PhoneticKey {
  word: string;
  primary: string;   // Double Metaphone primary code
  secondary: string; // Double Metaphone secondary code
}

interface HistoricalContext {
  book: string;
  passage: string;
  verses: string[];
}

interface Diagnostics {
  mastery: number;
  fluency: number;
  accuracy: number;
  proficiency: number;
  challenge_scores: number[];
}

// Shared types (backend Segment also carries `phonetic_keys: PhoneticKey[]`)
interface Segment {
  words: string[];             // Tokenized lowercase words (no leading punctuation)
  spacing: string[];           // Trailing punctuation/whitespace after each word
  matches: string[];           // 1-char codes: "C" | "I" | "A" | "J" | "S" | " "
  order: boolean[];            // Boundary indicator between words marking ordering discrepancies
  is_settled: boolean;         // Same concept as ASR's `is_final`
  start_idx: number;           // How this segment maps into the full passage (for passage: 0)
  end_idx: number;             // For passage: length - 1
}

interface DialogueResponse {
  question: string;            // Formerly `prompt`; genuine spoken/typed question or autofed e.g. "can i have a hint?"
  response: string;
  timestamp: string;
}

// Frontend GlobalStateData (exact 5 synced fields)
interface GlobalStateData {
  passage: Segment;
  prompt: Segment;             // Singular latest prompt from backend `prompts`
  dialogue_responses: DialogueResponse[];
  cursor_a: number;            // Primary (visible) cursor: after the last matched word
  cursor_b: number;            // Secondary (hidden) cursor: before the next non-initial, non-correct word
}

// Backend GlobalState::Data adds:
//   prompts: Segment[]                 (capped at kMaxPrompts = 5; 1-to-1 with matcher prompts)
//   historical_context: HistoricalContext
//   verse_diagnostics: Diagnostics[]
//   Segment.phonetic_keys: PhoneticKey[]
```

#### Canonical Terminology & Naming Definitions

- **Prompt:** An individual contiguous grouping of words processed by the matcher, representing a concurrent stream of words within the passage (no internal jumps). A single **input** may produce multiple prompts.
- **`GlobalState.prompts`:** Stored recitation attempts (typed or spoken) — one-to-one with matcher prompts. The frontend reflects only the latest prompt as singular `state.prompt`.
- **Question:** `DialogueResponse.question` (formerly `prompt`). The question sent to `DialogueManager`; feeds into the AI as its input prompt. Can be a genuine spoken/typed question or autofed (e.g., `"can i have a hint?"`).
- **Command:** **Not** stored in `DialogueResponse`. Commands are handled separately as input to the secondary action-router model (not yet implemented).
- **Input:** A potential series of prompts — sent via WebSocket `type: "input"` (formerly `type: "prompt"`), contrasted with `type: "question"`, or produced from spoken ASR text.
- **`cursor_a` / `cursor_b` (Dual-Cursor Design):** Because unmatched words can be hidden from the user, two cursors track progress independently with invariant `pos(cursor_a) <= pos(cursor_b)`:
  - `cursor_a` (primary, visible): positioned **after the last matched word** — doubles as the indicator showing where incoming matches will attach before settling.
  - `cursor_b` (hidden): positioned **before the next non-initial, non-correct word** (may be arbitrarily far ahead of `cursor_a`).
- **`is_settled` vs. `is_final`:** Identical concepts. ASR's `is_final` is slated to be refactored to `is_settled`.
- **`start_idx` / `end_idx`:** Describe how a prompt segment fits inside the full passage. For the passage itself: `start_idx = 0` and `end_idx = passage length - 1`.
- **`spacing`:** Trailing punctuation/whitespace only — passages and verses always begin with a word character, so there is no leading punctuation. Section headers/subheadings are stored separately in MySQL and rendered in the view.
- **Individual vs. Whole-Object Setters:** On backend `GlobalState`, every attribute of `Segment` and `Diagnostics` has its own individual setter (e.g. `setSegmentMatches`, `setVerseMastery`). `DialogueResponse`, `HistoricalContext`, and `PhoneticKey` are set as whole objects only.
- **Scoring & Persistence Metrics:**
  - **Verse-level (`passage_verses.proficiency_json`):**
    - `mastery` (`0–1`): overall scale of how well the user is doing (avg of `fluency`, `accuracy`, and `proficiency`). Determines which words vanish.
    - `fluency` (`0–1`): scale of fluent recitation (lower for long pauses, slow pace, more `#` order mismatches).
    - `accuracy` (`0–1`): scale of how well each word was matched (lower for more `#` incorrect matches, even repeated on the same word). Inverse of proposed `challenge`: `1 - avg(challenge_scores)`.
    - `proficiency` (`0–1`): scale of how much the user is struggling (lower for more `#` questions asked, more `#` filler words, if ≥ `avg_volume`).
    - `challenge_scores` (`challengeScores` in current code): array of integers for how many times each word was incorrectly matched.
  - **Passage-level (`passages`):**
    - `mastery` (`0–1`): immediate average of verse-level `mastery`.

#### Serialization Gotchas
- **Match codes (`std::vector<char>`):** `global_state.cpp` serializes each `char` explicitly as a 1-character JSON string (`"C"`, `"I"`, `"A"`, `"J"`, `"S"`, `" "`), **not** as an integer byte value.
- **Floats:** `serializeFloat()` writes non-finite values (`NaN`/`Inf`) as JSON `null`.
- **Equality quirk on `PhoneticKey::operator==`:** Two `PhoneticKey` objects compare equal if **any** non-empty primary or secondary code matches across them (phonetic match semantics, not exact string equality). Because `GlobalState::serializeDiffJson` compares `prev.passage != curr.passage` using `Segment::operator==`, a phonetic-equivalent change alone may be treated as equal.
- **Max prompts:** `GlobalState::enforcePromptLimit()` trims oldest entries whenever `prompts.size() > 5`.

---

### 4.6 End-to-End Sequence Diagrams

#### Session Connect, Start & Live Voice Recitation

```mermaid
sequenceDiagram
    participant UI as Browser (quiz.tsx / SessionService)
    participant WS as Engine (Session / ioc_{1})
    participant GS as GlobalState
    participant ASR as AsrService (Sherpa-ONNX)
    participant M as MatchingService

    UI->>WS: WebSocket Connect (ws://localhost:8080)
    WS-->>UI: {"type":"ack","status":"connected"}
    UI->>WS: {"type":"connect","state":{...}}
    WS->>GS: loadFromJson(state, notify=false)
    WS->>M: get_phonetic_keys(passage.words)
    WS->>GS: setSegmentPhoneticKeys(Passage, keys)
    GS-->>UI: {"type":"state_update","changes":{"passage":{...}}}
    WS-->>UI: {"type":"ack","event":"connect"}

    UI->>WS: {"type":"start_session"}
    WS->>ASR: start()
    WS-->>UI: {"type":"ack","event":"start_session","asr_ready":true}
    UI->>UI: AudioWorklet startMic() (16kHz Float32 PCM)

    loop Every 100ms (1600 samples / 6400 bytes)
        UI->>WS: Binary PCM frame
        WS->>ASR: processAudio(data, 6400)
        alt Partial or Endpoint transcript
            WS->>M: find_matches(words, is_final)
            M->>GS: withWriteLock(passage.matches, prompts, cursorA)
            GS-->>UI: {"type":"state_update","changes":{...}}
        end
    end
```

#### Live Dialogue Question Streaming

```mermaid
sequenceDiagram
    participant UI as Browser (quiz.tsx)
    participant WS as Engine (Session / ioc_{1})
    participant T as Worker std::jthread
    participant LLM as llama.cpp (:8081)

    UI->>UI: Append {prompt, response:"", timestamp} locally
    UI->>WS: {"type":"question","text":"..."}
    WS->>WS: Check dialogue_busy, snapshot GlobalState, buildNextText()
    WS->>T: Spawn std::jthread(dm, next_text, question)
    T->>LLM: GET /health
    T->>LLM: POST /v1/chat/completions (warmup)
    T->>LLM: POST /v1/chat/completions (stream=true, json_schema)
    loop Each SSE data chunk
        LLM-->>T: data: {"choices":[{"delta":{"content":"..."}}]}
        T->>T: DialogueStream::feed(delta)
        T->>WS: net::post(owned std::string payload)
        WS-->>UI: {"type":"dialogue_delta","delta":"..."}
        UI->>UI: Append delta to latest dialogueResponses entry
    end
    T->>WS: sendJson({"type":"dialogue_done"})
    WS-->>UI: {"type":"dialogue_done"}
    UI->>UI: Clear dialogueStreamingRef
```

---

### 4.7 Concurrency, Memory Safety & JSON Parsing Guarantees

- **Owning copies across `net::post`:** `ClientConnection::send(std::string_view msg)` immediately copies `msg` into an owning `std::string` *before* calling `net::post(ws_.get_executor(), ...)`. Capturing a `std::string_view` directly caused a dangling-pointer bug in earlier revisions because `live_text` in `dialogue.cpp` is destroyed when the SSE callback returns.
- **Thread-safe `active_client_`:** All reads/writes to `Session::active_client_` are guarded by `active_client_mutex_`.
- **Thread-safe outgoing writes:** Both `send()` and `sendJson()` post onto `ws_.get_executor()`, keeping `write_queue_` single-threaded on the connection strand.
- **JSON parsing:** All JSON parsing and string escaping across the engine now runs through `nlohmann::json` (`src/json_util.hpp` has been removed). Always use `.contains()` or `.at()` rather than `const operator[]` on missing keys, since `const operator[]` triggers UB in Release builds when `JSON_ASSERT` is compiled out.
- **Single-flight dialogue worker:** `dialogue_busy` prevents concurrent dialogue generations; `std::jthread` guarantees clean join on exit without calling `std::terminate()`. Each `onConnect` constructs a fresh `std::shared_ptr<DialogueManager>` so reconnects cannot race with an active worker still holding the previous `shared_ptr`.

---

## 5. Engine ↔ Laravel Backend API & Database

Currently, session data lives **only in memory** inside `GlobalState`. Periodic syncing back to MySQL via Laravel's API is planned (see [Section 5.5](#55-planned-periodic-persistence-sync)).

### 5.1 Current Laravel API Routes (`routes/api.php`)

| Method & Path | Auth | Request Schema | Response | Status |
|---|---|---|---|---|
| `GET /api/user` | `auth:sanctum` | — | Authenticated `User` JSON | Starter kit |
| `POST /api/engine-event` | None (internal Docker network) | `{ "event": "string (required)", "payload": "array/object (required)" }` | `200 OK`: `{ "status": "done", "payload": ... }` | Prototype (logs only via `Log::info`) |

### 5.2 Current Laravel Web Routes (`routes/web.php`)

| Method & Path | Target | Notes |
|---|---|---|
| `GET /` | Redirect → `/quiz` | Default entry point |
| `GET /quiz` | `QuizController@index` | Loads passage `id = 3` with `verses` and renders Inertia `quiz` page |
| `GET /recite` | Inertia `client` | Earlier standalone WebSocket debug client page |
| `GET /dashboard` | Inertia `dashboard` | Starter-kit dashboard (auth middleware currently commented out) |
| Settings routes | `routes/settings.php` | Fortify profile, password, 2FA, passkeys, appearance |

### 5.3 Engine HTTP Client Prototype (`src/test_sender.cpp`)

A standalone executable (`test_sender` CMake target) demonstrates engine → Laravel HTTP communication inside the Docker bridge network using `src/httplib.h`:

```cpp
httplib::Client cli("http://app:8000");
cli.set_connection_timeout(5);

std::string json_body = R"({
    "event": "inference_complete",
    "payload": {
        "verse": "John 3:18",
        "confidence": 0.98
    }
})";

auto res = cli.Post("/api/engine-event", json_body, "application/json");
```

Note that `server` does **not** currently make HTTP calls to Laravel during live sessions.

### 5.4 MySQL / Eloquent Schema

Domain tables represented by Reliese-generated models in `app/Models/`:

| Table / Model | Columns | Relationships / Notes |
|---|---|---|
| `passages` (`Passage`) | `id`, `reference_name`, `start_verse` (int), `end_verse` (int), `mastery` (float?), `fluency` (float?), `accuracy` (float?), `proficiency` (float?) | `belongsToMany(Verse::class, 'passage_verses')->withPivot('id', 'proficiency_json')` |
| `verses` (`Verse`) | `id`, `version`, `book`, `chapter` (int), `number` (int), `words` (json?), `spacing` (json?), `heading`?, `subheading`?, `historical_context`? | `belongsToMany(Passage::class, 'passage_verses')` |
| `passage_verses` (`PassageVerse`) | `id`, `passage_id`, `verse_id`, `proficiency_json` (json?) | Join table storing per-verse proficiency data |
| `books` (`Book`) | `id`, `name`, `num_chapters` (int), `historical_context`? | Reference metadata |

Additional Laravel starter-kit tables (migrations in `database/migrations/`): `users` (with 2FA columns), `passkeys`, `cache` / `cache_locks`, `jobs` / `job_batches` / `failed_jobs`, `sessions`.

### 5.5 Planned Periodic Persistence Sync

When implemented, the engine will periodically flush session state (e.g., on interval, `stop_session`, `disconnect`, or `dialogue_done`) to Laravel over the internal Docker network (`http://app:8000/api/...`):
- **Metrics to persist:**
  - Verse-level (`passage_verses.proficiency_json`): `mastery`, `fluency`, `accuracy`, `proficiency`, and integer `challenge_scores`.
  - Passage-level (`passages`): `mastery` computed as the immediate average of verse-level `mastery` (along with existing `fluency`, `accuracy`, `proficiency` columns as applicable).
  - Optionally `dialogueResponses`.
- **Recommended design:** Extend `POST /api/engine-event` (or add a dedicated authenticated `POST /api/sessions/{id}/sync` endpoint) with a shared internal bearer token/API key, `passage_id`, idempotent timestamps/sequence numbers, and server-side validation.

---

## 6. Frontend Architecture (`Verse-Buddy`)

- **`resources/js/pages/quiz.tsx`:** Central orchestrator.
  - Lazily constructs one `SessionService` per mount; subscribes to `status`, `dialogue_delta`, and `dialogue_done`.
  - Subscribes to `globalState` to re-render UI and merge remote live ASR transcripts into the textarea while preserving any unsent typed prefix (`promptSyncRef`).
  - Debounces typed input by `AUTO_SEND_DELAY_MS = 1000` ms, sending and settling automatically. Spacebar sends unsettled updates immediately; `Ctrl/Cmd+Enter` sends and settles immediately.
  - Tracks `dialogueStreamingRef` to prevent overlapping questions; appends `{ prompt, response: "", timestamp }` immediately on ask and streams `dialogue_delta` chunks into the latest entry.
  - Automatically starts/stops the microphone in sync with `sessionActive` and `asrReady`.
- **`resources/js/services/session.ts`:** Manages WebSocket lifecycle, linear 16 kHz PCM downsampling via `AudioWorkletNode`, JSON message serialization, and event pub/sub (`status`, `log`, `dialogue_delta`, `dialogue_done`).
- **`resources/js/services/state.ts`:** Holds `GlobalStateStore` singleton, `buildSegmentFromText()` regex tokenizer (`/([A-Za-z0-9']+)([^A-Za-z0-9']*)/g` — lowercases `words`), and `mergeGlobalState()`.
- **`resources/js/components/PassageBox.tsx`:** Displays passage tokens colored by match code (`C` green, `I` red, `A` light green `#96E58A`, `J` amber, `S` sky), underlines `cursorA`, masks unmatched words when `hideUnmatched` is enabled, and displays footer metrics.
- **`resources/js/components/InputBox.tsx`:** 3-button control strip (Start/Stop+Mic, Reset, Mask/Reveal), up to 5 settled prompt lines, and an interactive transparent `<textarea>` layered over a character-aligned colorized mirror backdrop.
- **`resources/js/components/DialogueBox.tsx`:** Renders the latest Q&A turn (updating live as deltas stream in), question submission input, and reverse-chronological history.
- **`resources/js/components/StateBox.tsx`:** Live collapsible/raw JSON view of `GlobalState`.

---

## 7. Engine Subsystems (`Verse-Buddy-Engine`)

### 7.1 Session Server (`session.hpp` / `session.cpp`)
Boost.Beast WebSocket server wrapping `tcp::socket` on `boost::asio::io_context ioc_{1}`. Enforces single-client semantics, serializes outgoing frames via `std::deque<std::string> write_queue_`, and bridges `GlobalState` diffs directly to the connected client.

### 7.2 GlobalState Store (`global_state.hpp` / `global_state.cpp`)
Process-wide singleton protected by `std::shared_mutex`. Supports `withReadLock`, atomic `withWriteLock` (snapshots `prev`, runs mutator, enforces `kMaxPrompts = 5`, computes `serializeDiffJson(prev, curr)`, then releases the lock before invoking listeners to avoid deadlocks).

### 7.3 ASR Service (`asr.hpp` / `asr.cpp`)
Wraps Sherpa-ONNX C API (`SherpaOnnxOnlineRecognizer`) using streaming Zipformer transducer files in `/models/sherpa-onnx-streaming-zipformer-en-2023-06-26`:
- `encoder/decoder/joiner-epoch-99-avg-1-chunk-16-left-128.onnx`, `tokens.txt`, `bpe.vocab`
- `provider = USE_CUDA ? "cuda" : "cpu"`, `num_threads = 2`, `modeling_unit = "bpe"`
- `decoding_method = "modified_beam_search"`, `max_active_paths = 4`, `hotwords_score = 1.5f`, `blank_penalty = 0.5f`
- Endpointing: `rule1_min_trailing_silence = 3.0f`, `rule2_min_trailing_silence = 2.5f`, `rule3_min_utterance_length = 25.0f`
- Output text is trimmed and lowercased. Emits partial updates only when text changed from `last_sent_text_`, and final updates on endpoint/flush.

### 7.4 Matching Service (`matching/matching.hpp` / `matching.cpp`)
Semi-global dynamic programming aligner fitting `prompt` (`M` words) into `passage` (`N` words) in `O(M * N)` time and space.

- **Scoring constants:** `MATCH_SCORE = 2`, `MISMATCH_PENALTY = 1`, `GAP_PENALTY = 2`, `JUMP_PENALTY = 5`, `ALLOW_BACKWARD_JUMPS = true`
- **Operations:** `OP_DIAG` (match/mismatch), `OP_UP` (extra word in prompt), `OP_LEFT` (skipped word in passage), `OP_JUMP` (flat-cost jump splitting into separate `SegmentPair`s)
- **Match codes (intended semantics vs. current code):**
  - `'C'` (**Correct**): exact word match.
  - `'I'` (**Incorrect**): diagonal substitution / mismatch.
  - `'A'` (**Alike**): **phonetically alike** via Double Metaphone fuzzy matching (NOT an inserted word). *Current code bug:* `OP_UP` (inserted prompt word) currently emits `MATCH_ALIKE` instead of `MATCH_JUMPED`, and `words_alike()` is commented out in `words_equal()`.
  - `'J'` (**Jumped**): marks a skipped passage word (`OP_LEFT`) **or** an inserted/extra prompt word (`OP_UP`).
  - `'S'` (**Swapped**): **adjacent word swaps** where both words are otherwise correct — both words are highlighted in the swapped color (not yet implemented).
  - `' '` (unaligned): word outside any aligned segment.
- **`order: boolean[]` (word-boundary discrepancy indicator):** Completely distinct from `'J'`. While `'J'` highlights the skipped/inserted word itself, `order` represents **boundaries between words** to show ordering discrepancies (e.g., rendered as a small red dot).
  - *Example:* For `"jumps over the lazy"` recited before `"brown fox"`, a red `order` dot appears **before `jumps`**, **after `lazy`**, and **before `brown`** — even though `fox` and `jumps` are correct and adjacent in the passage.
- **Cursor semantics:**
  - `cursorA` (primary, visible): after the last matched word (matches `seg.passage.end_idx` in current code; `0` when empty).
  - `cursorB` (hidden): before the next non-initial, non-correct word; invariant `pos(cursorA) <= pos(cursorB)`. Currently unused in `matching.cpp`.

### 7.5 DialogueManager & DialogueStream (`dialogue/`)
- Uses `libcurl` to communicate with llama.cpp's OpenAI-compatible `/health` and `/v1/chat/completions` endpoints.
- Uses `response_format.type = "json_schema"` with `strict: true` for grammar-constrained JSON output.
- **Current input payload:** `user_obj = { "next_text": ..., "question": ... }` where `next_text` is built in `main.cpp` from `passage.words[cursorA..]`. *(Planned target naming: replace `"next_text"` with `"surrounding_text"`, and keep `"question"` — never `"residual"`.)*
- **Target action set (3 actions only):**
  - `ignore`: silence, filler words, and self-talk.
  - `answer`: answer questions grounded in the passage.
  - `hint`: provide a short clue without spoiling the text.
- **Planned dual-model routing architecture:** Strict function-call actions (e.g., `reveal_next_word`, `reveal_next_letter`, `reset`, and dozens more) will be handled by a **separate secondary routing model** running alongside `DialogueManager`. **If the secondary model returns an action, it cancels the current `DialogueManager` processing; otherwise `DialogueManager` proceeds.**
- `DialogueStream::feed()` incrementally scans for `"reply"\s*:\s*"` in the streamed JSON tokens, unescapes `\n`, `\t`, `\r`, `\"`, `\\`, `\/`, and emits only the live reply text to `onResponseStream`.

---

## 8. Development, Build & Runtime Operations

### Start All Services
```bash
# From Verse-Buddy/
docker compose up -d
docker compose logs -f engine
```

### Build & Run the C++ Engine
Inside `verse_buddy_engine`, the default container `CMD` is `/build/health_check` so the container stays alive during active development.

```bash
# One-shot rebuild + restart
docker compose exec engine sh -c "rm -f /build/server && cmake --build /build -j" && docker compose restart engine

# Iterative rebuild + run on file save (from Verse-Buddy-Engine/run.sh)
docker compose exec -it engine find /app/src -type f | entr -r sh -c "cmake --build /build -j && /build/server"

# Syntax check without touching /build
docker exec verse_buddy_engine g++ -std=c++20 -fsyntax-only -I/app/src -I/opt/sherpa-onnx/include /app/src/main.cpp /app/src/session.cpp /app/src/global_state.cpp /app/src/dialogue/dialogue.cpp

# Test prototype engine -> Laravel HTTP call
docker exec -it verse_buddy_engine bash -c "g++ -std=c++17 /app/src/test_sender.cpp -o /tmp/test_sender -lpthread && /tmp/test_sender"
```

### Frontend & Laravel Commands (`Verse-Buddy/`)
```bash
npm run dev          # Vite dev server
npm run build        # Production asset build
npm run types:check  # TypeScript check (tsc --noEmit)
composer ci:check    # Pint, PHPStan, Vite checks, PHPUnit
```

---

## 9. Known Issues, Discrepancies & Technical Debt

| Area | Issue / Detail | Location |
|---|---|---|
| Dialogue schema vs prompt | `action_schema()` enum is `{"ignore", "answer_question", "next_word"}` — `"give_hint"` is missing, while `build_system_prompt()` lists `next_word`, `answer_question`, `give_hint` and still references old "unmatched speech residuals and cursor state" input format. Target design is strictly `{ "ignore", "answer", "hint" }` with input `{ "surrounding_text", "question" }`. | `src/dialogue/dialogue.cpp` |
| Dialogue KV cache | `warm_prefix_cache()` currently sets `"cache_prompt": false`, disabling prefix cache warmup. | `src/dialogue/dialogue.cpp` |
| Dialogue latency | `wait_for_server()` and `warm_prefix_cache()` execute on every `onQuestion` call instead of once per `DialogueManager` / connection. | `src/main.cpp` |
| Dialogue action visibility | `DialogueStream` discards `"type"` and `dialogue_done` carries no action metadata, so the frontend cannot style answers vs hints differently. | `src/dialogue/dialogue-stream.cpp`, `src/main.cpp` |
| Standalone dialogue CLI | `src/dialogue/main.cpp` still calls `onResponseStream` with a 0-arg lambda and expects commented-out `run_test_suite()` / `run_interactive()`. | `src/dialogue/main.cpp` |
| Matching fuzzy, inserted & swap | `words_equal()` uses exact lowercase match (`words_alike()` Double Metaphone check is commented out); `OP_UP` (inserted prompt word) wrongly assigns `'A'` instead of `'J'`; adjacent swap detection (`'S'`) is unimplemented; `cursorB` is unused; `order` boundary dots are not yet rendered as between-word dots in the UI. | `src/matching/matching.cpp` |
| Field/type mismatches vs target spec | `GlobalState.challengeScores` uses `float` instead of `int` (`challenge_scores`); `Segment.end_idx` uses `words.length` (exclusive) instead of `passage length - 1` (inclusive); `asr.hpp` uses `is_final` instead of `is_settled`. | `src/global_state.hpp`, `src/asr.hpp`, `resources/js/services/state.ts` |
| `QuizController` schema mismatch | Hardcodes `Passage::with('verses')->where('id', 3)` and accesses `$v->text` and `$passage->historical_context`, whereas Reliese models show `words`/`spacing` on `Verse` and no `historical_context` on `Passage` (DB migrations for these tables are not yet in `database/migrations/`). | `app/Http/Controllers/QuizController.php`, `app/Models/` |
| Casing loss | `buildSegmentFromText()` and `AsrService` lowercase `words`, so `next_text` / `next_word` lose proper-noun capitalization. | `resources/js/services/state.ts`, `src/asr.cpp` |
| Legacy prototypes | `useAudioStreamer.ts` sends `Int16` PCM (incompatible with `float32` `AsrService`). `client.tsx` and `recite.tsx` are earlier UIs. | `resources/js/` |
| Hardcoded URLs | Frontend defaults to `ws://localhost:8080`; engine uses `host.docker.internal:8081` instead of `dialogue-manager:8080`. | `quiz.tsx`, `src/main.cpp` |
| Auth & API security | `POST /api/engine-event` has no auth token; `/dashboard` auth middleware is commented out. | `routes/api.php`, `routes/web.php` |
| In-memory only | `GlobalState` is lost when the engine restarts or client disconnects. | `src/global_state.cpp` |

---

## 10. Roadmap & Future Vision

### Near-Term Milestones
1. **Unify Matcher & DialogueManager on Voice Input:** Route spoken ASR transcripts seamlessly so the user can recite *or* ask questions hands-free — the system classifies whether each utterance is recitation (send to `MatchingService`) or a tutor request (send to `DialogueManager`).
2. **Secondary Action-Router Model & Strict Function Calls:** Keep `DialogueManager` focused strictly on `{ "ignore", "answer", "hint" }` while adding a **separate router model** for strict function calls (`reveal_next_word`, `reveal_next_letter`, `reset`, and dozens more). If the router model matches an action, it **cancels** the in-flight `DialogueManager` request; otherwise `DialogueManager` proceeds.
3. **Matching Improvements:** Re-enable Double Metaphone fuzzy matching (`'A'`), change inserted prompt words (`OP_UP`) from `'A'` to `'J'`, implement adjacent word swap detection (`'S'`), implement `cursorB` (`pos(cursorA) <= pos(cursorB)`), refactor `is_final` → `is_settled`, and render `order` discrepancy dots between words.
4. **Prompt & Latency Cleanup:** Align `action_schema()` and `build_system_prompt()` to `{ "ignore", "answer", "hint" }` and `{ "surrounding_text", "question" }`, add few-shot examples, re-enable `cache_prompt: true`, and warm KV cache once per connection instead of per question.
5. **Periodic MySQL Persistence via Laravel API:** Flush `mastery`, `fluency`, `accuracy`, `proficiency`, and integer `challenge_scores` into `passages` and `passage_verses.proficiency_json` periodically from the engine to Laravel, render DB-stored headers/subheadings in the view, and replace hardcoded passage `id = 3` in `QuizController`.

### Production & Long-Term Vision
- **Larger Qwen model** on the self-hosted GPU server for higher-quality tutoring while preserving the single-client, low-cost architecture.
- **TTS voice replies** so tutoring works completely eyes-free during recitation.
- **Adaptive difficulty & challenge scoring** using `challengeScores`.
- **Mastery decay / spaced repetition** across sessions.
- **Historical context summaries** surfaced automatically inside tutoring.
- **Custom passage imports** beyond pre-seeded database rows.
