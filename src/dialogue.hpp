#pragma once

#include <mutex>
#include <string>

namespace dialogue {

class DialogueManager {
public:
    explicit DialogueManager(
        std::string default_response = "Ready when you are. Begin reading whenever you like.");

    void setResponse(std::string response);
    std::string getResponse() const;

    // Generates a JSON payload containing the preconfigured response and a fresh UTC timestamp
    std::string buildResponseJson() const;

    static std::string currentTimestampIso8601();

private:
    mutable std::mutex mutex_;
    std::string response_;
};

} // namespace dialogue