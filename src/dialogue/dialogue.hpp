#pragma once

#include "../global_state.hpp"
#include "dialogue-stream.hpp"

#include <mutex>
#include <string>
#include <functional>
#include <nlohmann/json.hpp>
#include <string_view>

namespace dialogue {

class DialogueManager {
public:
    using TokenCallback = std::function<void(std::string_view)>;
    struct Handlers {
        std::function<void(std::string_view)> onResponseStream;
        std::function<void(std::string_view)> onResponseComplete;
        std::function<bool()> onStart;
        std::function<void()> onStop;
        // std::function<void()> onReset;
        // std::function<void(const std::vector<string>& words, bool is_settled)> onPrompt;
        // std::function<void(const std::string question)> onQuestion;
        // std::function<void(const void* data, std::size_t bytes)> onAudio;
    };


    

    explicit DialogueManager(
        std::string base_url = "host.docker.internal:8081",
        std::string passage = default_passage());

    void wait_for_server(int timeout_s = 180) const;
    void warm_prefix_cache() const;

    nlohmann::json stream_response(
        int cursor_line,
        const std::string last_matched,
        const std::string residual,
        const TokenCallback& on_token = nullptr) const;

    void run_test_suite() const;
    void run_interactive() const;

    static std::string default_passage();
    static nlohmann::json action_schema();

    // Appends a DialogueResponse (with prompt + fresh UTC timestamp) directly to GlobalState
    // GlobalState::DialogueResponse handleQuestion(const std::string prompt);

    void setHandlers(DialogueManager::Handlers handlers);

    void run();

private:
    // struct SseContext {
    //     std::string buffer;
    //     const std::function<void(const std::string)>* on_data_line = nullptr;
    //     std::exception_ptr exception = nullptr;
    // };
    // static void dispatch_sse_line(const std::string raw_line, SseContext& ctx);
    // static size_t write_sse_chunks(char* ptr, size_t size, size_t nmemb, void* userdata);
static 
    std::string build_system_prompt(const std::string passage);

    long http_get_status(const std::string path, long timeout_s) const;
    nlohmann::json http_post_json(
        const std::string path,
        const nlohmann::json payload,
        long timeout_s) const;
    void http_post_sse(
        const std::string path,
        const nlohmann::json payload,
        long timeout_s,
        const std::function<void(const std::string)>& on_data_line) const;

    std::string base_url_;
    std::string passage_;
    std::string system_prompt_;
    nlohmann::json action_schema_;

    mutable std::mutex mutex_;
    std::string response_;
    Handlers handlers_;
};

struct SseContext {
    std::string buffer;
    const std::function<void(const std::string)>* on_data_line = nullptr;
    std::exception_ptr exception = nullptr;
    const DialogueManager::Handlers* handlers = nullptr;
};

} // namespace dialogue