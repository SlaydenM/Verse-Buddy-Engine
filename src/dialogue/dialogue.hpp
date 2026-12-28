#pragma once

#include "../global_state.hpp"
#include "dialogue-stream.hpp"

#include <mutex>
#include <string>
#include <functional>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>


namespace dialogue {

class DialogueManager {
public:
    struct Handlers {
        std::function<void()> onResponseStream;
        std::function<void()> onResponseComplete;
        std::function<bool()> onStart;
        std::function<void()> onStop;
        // std::function<void()> onReset;
        // std::function<void(const std::vector<string>& words, bool is_settled)> onPrompt;
        // std::function<void(const std::string question)> onQuestion;
        // std::function<void(const void* data, std::size_t bytes)> onAudio;
    };

    using TokenCallback = std::function<void(std::string_view)>;

    

    explicit DialogueManager(
        std::string base_url = "http://127.0.0.1:8081",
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

    void setHandlers(Handlers handlers);

    void run();

private:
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

} // namespace dialogue