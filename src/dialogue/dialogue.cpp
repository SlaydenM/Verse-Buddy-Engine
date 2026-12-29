#include "dialogue.hpp"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <utility>
#include <cctype>
#include <chrono>
#include <curl/curl.h>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace dialogue {

namespace {

struct CurlGlobalGuard {
    CurlGlobalGuard() { curl_global_init(CURL_GLOBAL_DEFAULT); }
    ~CurlGlobalGuard() { curl_global_cleanup(); }
};

void ensure_curl_initialized() {
    static CurlGlobalGuard guard;
}

using CurlPtr = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>;
using SlistPtr = std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)>;

CurlPtr make_curl() {
    ensure_curl_initialized();
    CurlPtr handle(curl_easy_init(), &curl_easy_cleanup);
    if (!handle) {
        throw std::runtime_error("Failed to initialize CURL handle.");
    }
    return handle;
}

size_t write_to_string(char* ptr, size_t size, size_t nmemb, void* userdata) {
    const size_t total = size * nmemb;
    auto* out = static_cast<std::string*>(userdata);
    out->append(ptr, total);
    return total;
}

void dispatch_sse_line(const std::string raw_line, SseContext& ctx) {
    std::string line = raw_line;
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
        line.pop_back();
    }
    constexpr std::string_view kPrefix = "data: ";
    if (line.size() < kPrefix.size() ||
        std::string_view(line).substr(0, kPrefix.size()) != kPrefix) {
        return;
    }
    std::string data = line.substr(kPrefix.size());
    if (!data.empty() && data != "[DONE]") {
        (*ctx.on_data_line)(data);
    }
}

size_t write_sse_chunks(char* ptr, size_t size, size_t nmemb, void* userdata) {
    const size_t total = size * nmemb;
    auto* ctx = static_cast<SseContext*>(userdata);
    ctx->buffer.append(ptr, total);

    try {
        size_t pos = 0;
        while ((pos = ctx->buffer.find('\n')) != std::string::npos) {
            std::string line = ctx->buffer.substr(0, pos);
            ctx->buffer.erase(0, pos + 1);
            dispatch_sse_line(line, *ctx);
        }
    } catch (...) {
        ctx->exception = std::current_exception();
        return 0;  // Abort transfer cleanly
    }

    // ctx->handlers->onResponseStream(std::string delta);

    return total;
}

std::string trim(const std::string s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

} // namespace dialogue


// ============================================================================
// DialogueManager
// ============================================================================

DialogueManager::DialogueManager(std::string base_url, std::string passage)
    : base_url_(std::move(base_url)),
      passage_(std::move(passage)),
      system_prompt_(build_system_prompt(passage_)),
      action_schema_(action_schema()) {}

void DialogueManager::setHandlers(Handlers handlers) {
    handlers_ = std::move(handlers);
}

std::string DialogueManager::default_passage() {
    return R"([Stanza 1]
Line 1: Beneath the vesper bell the harbor sleeps,
Line 2: While sable tide-lines climb the weathered pier,
Line 3: An amber lantern marks the rocky deeps,
Line 4: Where quiet currents draw the drifting near.

[Stanza 2]
Line 5: Beyond the bastion wall the night grows still,
Line 6: And silver frost collects along the stone,
Line 7: Each patient watchman climbs the narrow hill,
Line 8: To guard the luminous beacon left alone.)";
}

std::string DialogueManager::build_system_prompt(const std::string passage) {
    return
        "You are a concise verbatim memorization tutor.\n"
        "Each user message is JSON with:\n"
        "- \"next_word\": the exact next word the user has not recited yet.\n"
        "- \"next_text\": the remaining unrecited passage starting from next_word.\n"
        "- \"question\": what the user just asked.\n\n"
        "Choose EXACTLY ONE action and respond with JSON {\"type\": ..., \"reply\": ...}.\n\n"
        "Rules:\n"
        "1. next_word — Use when the user asks for the next word (e.g., \"what's next?\", \"next word\", \"give me the word\", \"I'm blanking, tell me\").\n"
        "   - Set reply to ONLY the single exact value of \"next_word\". No punctuation, no extra words, no explanation.\n"
        "2. give_hint — Use when the user asks for a hint/clue/nudge without wanting the word revealed.\n"
        "   - Give 1 short imagery, meaning, or rhythm clue (under 15 words).\n"
        "   - NEVER include \"next_word\" or any unrecited line verbatim.\n"
        "3. answer_question — Use for any question about meaning, vocabulary, context, or content of the passage.\n"
        "   - Answer in 1 short sentence (under 20 words) grounded in the passage.\n\n"
        "Examples (using a fictional passage: \"The red fox leaps across the stream.\"):\n"
        "Input: {\"next_word\":\"leaps\",\"next_text\":\"leaps across the stream.\",\"question\":\"what's the next word?\"}\n"
        "Output: {\"type\":\"next_word\",\"reply\":\"leaps\"}\n"
        "Input: {\"next_word\":\"leaps\",\"next_text\":\"leaps across the stream.\",\"question\":\"give me a hint\"}\n"
        "Output: {\"type\":\"give_hint\",\"reply\":\"Think of an energetic jump over the water.\"}\n"
        "Input: {\"next_word\":\"leaps\",\"next_text\":\"leaps across the stream.\",\"question\":\"what color is the fox?\"}\n"
        "Output: {\"type\":\"answer_question\",\"reply\":\"The fox is red in the passage.\"}\n\n"
        "PASSAGE:\n" + passage + "\n";
}

nlohmann::json DialogueManager::action_schema() {
    return {
        {"type", "object"},
        {"properties", {
            {"type", {
                {"type", "string"},
                {"enum", {"answer_question", "give_hint", "next_word"}}
            }},
            {"reply", {
                {"type", "string"},
                {"maxLength", 160}
            }}
        }},
        {"required", {"type", "reply"}},
        {"additionalProperties", false}
    };
}

long DialogueManager::http_get_status(const std::string path, long timeout_s) const {
    auto curl = make_curl();
    const std::string url = base_url_ + path;
    std::string discard;
    char errbuf[CURL_ERROR_SIZE] = {};

    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, timeout_s);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, write_to_string);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &discard);

    const CURLcode rc = curl_easy_perform(curl.get());
    if (rc != CURLE_OK) {
        std::cerr << "[http_get_status] GET " << url << " failed ("
                  << static_cast<int>(rc) << ": " << curl_easy_strerror(rc) << ")";
        if (errbuf[0] != '\0') {
            std::cerr << " - " << errbuf;
        }
        std::cerr << '\n';
        return 0;
    }

    long status_code = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status_code);
    return status_code;
}

nlohmann::json DialogueManager::http_post_json(
    const std::string path,
    const nlohmann::json payload,
    long timeout_s) const {
    auto curl = make_curl();
    const std::string url = base_url_ + path;
    const std::string body = payload.dump();
    std::string response;

    SlistPtr headers(
        curl_slist_append(nullptr, "Content-Type: application/json"),
        &curl_slist_free_all);

    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());
    curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, timeout_s);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, write_to_string);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &response);

    const CURLcode rc = curl_easy_perform(curl.get());
    if (rc != CURLE_OK) {
        throw std::runtime_error(std::string("HTTP POST failed: ") + curl_easy_strerror(rc));
    }

    long status_code = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status_code);
    if (status_code < 200 || status_code >= 300) {
        throw std::runtime_error(
            "HTTP " + std::to_string(status_code) + " from " + url + ": " + response);
    }

    return nlohmann::json::parse(response);
}

void DialogueManager::http_post_sse(
    const std::string path,
    const nlohmann::json payload,
    long timeout_s,
    const std::function<void(const std::string)>& on_data_line) const {
    auto curl = make_curl();
    const std::string url = base_url_ + path;
    const std::string body = payload.dump();

    SlistPtr headers(
        curl_slist_append(nullptr, "Content-Type: application/json"),
        &curl_slist_free_all);
    headers.reset(curl_slist_append(headers.release(), "Accept: text/event-stream"));

    SseContext ctx;
    ctx.on_data_line = &on_data_line;
    ctx.handlers = &handlers_;

    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());
    curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, timeout_s);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, write_sse_chunks);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &ctx);

    const CURLcode rc = curl_easy_perform(curl.get());
    if (ctx.exception) {
        std::rethrow_exception(ctx.exception);
    }
    if (rc != CURLE_OK) {
        throw std::runtime_error(std::string("SSE POST failed: ") + curl_easy_strerror(rc));
    }

    if (!ctx.buffer.empty()) {
        dispatch_sse_line(ctx.buffer, ctx);
    }

    long status_code = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status_code);
    if (status_code < 200 || status_code >= 300) {
        throw std::runtime_error(
            "HTTP " + std::to_string(status_code) + " from SSE endpoint " + url);
    }
}

void DialogueManager::wait_for_server(int timeout_s) const {
    std::cout << "Waiting for llama-server at " << base_url_ << "/health ...\n";
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_s);

    while (std::chrono::steady_clock::now() < deadline) {
        // std::cout << http_get_status("/health", 3) << '\n';
        if (http_get_status("/health", 3) == 200) {
            std::cout << "Server ready.\n\n";
            return;
        }
        std::this_thread::sleep_for(std::chrono::seconds(2));
    }

    throw std::runtime_error(
        "Timed out waiting for llama-server (check `docker compose logs -f`).");
}

void DialogueManager::warm_prefix_cache() const {
    std::cout << "=== Warming KV Prefix Cache (Cold Prefill) ===\n";

    const nlohmann::json payload = {
        {"model", "dialogue-manager"},
        {"messages", {
            {{"role", "system"}, {"content", system_prompt_}},
            {{"role", "user"}, {"content", "warmup"}}
        }},
        {"temperature", 0.1},
        {"max_tokens", 1},
        {"cache_prompt", true},
        {"stream", false}
    };

    const auto t0 = std::chrono::steady_clock::now();
    const nlohmann::json res = http_post_json("/v1/chat/completions", payload, 60);
    const double elapsed_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

    const nlohmann::json timings = res.value("timings", nlohmann::json::object());
    std::cout << std::fixed << std::setprecision(1)
              << "Cold prefill | cached=" << timings.value("cache_n", 0) << " tok"
              << " | evaluated=" << timings.value("prompt_n", 0) << " tok"
              << " | prompt_ms=" << timings.value("prompt_ms", 0.0) << "ms"
              << " | wall=" << elapsed_ms << "ms\n\n";
}

nlohmann::json DialogueManager::stream_response(
    const std::string& next_text,
    const std::string& question,
    const TokenCallback& on_token) const {
    std::string next_word;
    {
        std::istringstream iss(next_text);
        iss >> next_word;
        while (!next_word.empty() &&
               !std::isalnum(static_cast<unsigned char>(next_word.back())) &&
               next_word.back() != '\'') {
            next_word.pop_back();
        }
    }

    const nlohmann::json user_obj = {
        {"next_word", next_word},
        {"next_text", next_text},
        {"question", question}
    };

    const nlohmann::json payload = {
        {"model", "dialogue-manager"},
        {"messages", {
            {{"role", "system"}, {"content", system_prompt_}},
            {{"role", "user"}, {"content", user_obj.dump()}}
        }},
        {"temperature", 0.1},
        {"max_tokens", 128},
        {"cache_prompt", true},
        {"stream", true},
        {"stream_options", {{"include_usage", true}}},
        {"timings_per_token", true},
        {"response_format", {
            {"type", "json_schema"},
            {"json_schema", {
                {"name", "dialogue_actions"},
                {"strict", true},
                {"schema", action_schema_}
            }}
        }}
    };

    std::cout << "Input (next_text=\"" << next_text << "\"): \"" << question << "\"\n";
    if (!on_token) {
        std::cout << "Live Reply: " << std::flush;
    }

    DialogueStream extractor;
    std::string raw_output;
    nlohmann::json timings = nlohmann::json::object();
    std::string finish_reason = "none";

    const auto t0 = std::chrono::steady_clock::now();
    bool has_ttft = false;
    bool has_first_reply = false;
    double ttft_ms = 0.0;
    double first_reply_ms = 0.0;

    http_post_sse("/v1/chat/completions", payload, 60, [&](const std::string data_str) {
        const nlohmann::json chunk = nlohmann::json::parse(data_str);

        if (chunk.contains("timings") && chunk["timings"].is_object()) {
            timings = chunk["timings"];
        }

        if (!chunk.contains("choices") || !chunk["choices"].is_array() || chunk["choices"].empty()) {
            return;
        }

        const auto& choice = chunk["choices"][0];
        if (choice.contains("finish_reason") && choice["finish_reason"].is_string()) {
            finish_reason = choice["finish_reason"].get<std::string>();
        }

        if (!choice.contains("delta") || !choice["delta"].is_object()) {
            return;
        }
        const auto& delta_obj = choice["delta"];
        if (!delta_obj.contains("content") || !delta_obj["content"].is_string()) {
            return;
        }

        const std::string delta = delta_obj["content"].get<std::string>();
        if (delta.empty()) {
            return;
        }

        const double now_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (!has_ttft) {
            ttft_ms = now_ms;
            has_ttft = true;
        }

        raw_output += delta;
        const std::string live_text = extractor.feed(delta);
        if (!live_text.empty()) {
            if (!has_first_reply) {
                first_reply_ms = now_ms;
                has_first_reply = true;
            }
            if (this->handlers_.onResponseStream) { //this->handlers_.onResponseStream
                

            // std::cout << "[Dialogue] passage: " << this->passage_ << std::endl;
            // std::cout << "[Dialogue] next text: " << user_obj.at("next_text") << std::endl;
                this->handlers_.onResponseStream(live_text);
            } else {
                std::cout << live_text << std::flush;
            }
        }
    });

    // Telemetry
    ///*
    const double wall_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

    if (!on_token) {
        if (!extractor.printed_any()) {
            std::cout << "(silent action)";
        }
        std::cout << '\n';
    }

    const double gen_ms = timings.value("predicted_ms", 0.0);
    const int gen_n = timings.value("predicted_n", 0);
    double tps = timings.value("predicted_per_second", 0.0);
    if (tps <= 0.0 && gen_ms > 0.0) {
        tps = static_cast<double>(gen_n) / (gen_ms / 1000.0);
    }

    std::cout << std::fixed << std::setprecision(0)
              << "Telemetry  | TTFT=" << ttft_ms << "ms"
              << " | first_reply=" << first_reply_ms << "ms"
              << " | cached=" << timings.value("cache_n", 0) << " tok"
              << " | new=" << timings.value("prompt_n", 0) << " tok"
              << " | gen=" << gen_n << " tok (" << gen_ms << "ms @ "
              << std::setprecision(1) << tps << " tok/s)"
              << " | finish=" << finish_reason
              << " | wall=" << std::setprecision(0) << wall_ms << "ms\n";

    nlohmann::json result = nlohmann::json::object();
    try {
        const nlohmann::json parsed = nlohmann::json::parse(raw_output);
        result = parsed;
        std::cout << "Parsed: " << parsed.dump() << '\n';
        if (parsed.is_object()) {
            const std::string action_type = parsed.value("type", "");
            const std::string reply = parsed.value("reply", "");
            std::cout << "Action     | " << action_type << '\n';
            std::cout << "Reply      | " << reply << '\n';
            // if (this->handlers_.onResponseComplete) this->handlers_.onResponseComplete(reply);
        }
    } catch (const nlohmann::json::parse_error& e) {
        std::cout << "JSONDecodeError (" << e.what() << ") | RAW OUTPUT: " << raw_output << '\n';
    }

    std::cout << std::string(72, '-') << '\n';
    return result;
    //*/
    // return {};
}

// void DialogueManager::run() const {
//     this->wait_for_server();
//     this->warm_prefix_cache();

//     this->
// }

// void DialogueManager::run_test_suite() const {
//     struct TestCase {
//         int line;
//         std::string last_matched;
//         std::string residual;
//     };

//     const std::vector<TestCase> cases = {
//         {1, "Beneath the vesper", "umm hold on let me think"},
//         {2, "While sable tide-lines", "oh shoot wait, what does sable mean here?"},
//         {3, "An amber lantern marks", "uhh I'm completely blanking, give me a subtle nudge"},
//         {4, "Where quiet currents", "actually let's skip ahead to stanza two"},
//         {6, "And silver frost", "wait what is a bastion and also give me a hint for line seven"}
//     };

//     for (const auto& c : cases) {
//         stream_response(c.line, c.last_matched, c.residual);
//     }
// }

// void DialogueManager::run_interactive() const {
//     int cursor_line = 1;
//     std::cout << "Interactive streaming mode. Commands: /line <1-8> | /quit\n\n";

//     std::string line;
//     while (true) {
//         std::cout << "[Line " << cursor_line << "] > " << std::flush;
//         if (!std::getline(std::cin, line)) {
//             std::cout << '\n';
//             break;
//         }

//         const std::string text = trim(line);
//         if (text.empty() || text == "/quit") {
//             break;
//         }

//         if (text.rfind("/line ", 0) == 0) {
//             try {
//                 const int parsed_line = std::stoi(trim(text.substr(6)));
//                 cursor_line = std::max(1, std::min(8, parsed_line));
//                 std::cout << "Cursor moved to Line " << cursor_line << ".\n\n";
//             } catch (const std::exception&) {
//                 std::cout << "Usage: /line <1-8>\n\n";
//             }
//             continue;
//         }

//         stream_response(cursor_line, "(simulated cursor)", text);
//     }
// }

// GlobalState::DialogueResponse DialogueManager::handleQuestion(const std::string prompt) {
//     GlobalState::DialogueResponse entry;
//     entry.prompt = prompt;
//     entry.response = "this is the response";
//     entry.timestamp = 5;

//     GlobalState::instance().appendDialogueResponse(entry);
//     std::cout << "[Dialogue] Recorded response for prompt: " << prompt << std::endl;
//     return entry;
// }

} // namespace dialogue