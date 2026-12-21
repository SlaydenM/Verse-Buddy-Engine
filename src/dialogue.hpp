#pragma once

#include "global_state.hpp"

#include <mutex>
#include <string>

namespace dialogue {

class DialogueManager {
public:
    explicit DialogueManager(
        std::string default_response = "Ready when you are. Begin reading whenever you like.");

    void setResponse(std::string response);
    std::string getResponse() const;

    // Appends a DialogueResponse (with prompt + fresh UTC timestamp) directly to GlobalState
    GlobalState::DialogueResponse handleQuestion(const std::string& prompt);

    static std::string currentTimestampIso8601();

private:
    mutable std::mutex mutex_;
    std::string response_;
};

} // namespace dialogue