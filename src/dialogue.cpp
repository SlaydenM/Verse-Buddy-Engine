#include "dialogue.hpp"
#include "asr.hpp"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <utility>

namespace dialogue {

DialogueManager::DialogueManager(std::string default_response)
    : response_(std::move(default_response)) {}

void DialogueManager::setResponse(std::string response) {
    std::lock_guard<std::mutex> lock(mutex_);
    response_ = std::move(response);
}

std::string DialogueManager::getResponse() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return response_;
}

std::string DialogueManager::currentTimestampIso8601() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto ms = duration_cast<milliseconds>(now.time_since_epoch()) % 1000;
    const std::time_t now_time = system_clock::to_time_t(now);

    std::tm utc_tm{};
#ifdef _WIN32
    gmtime_s(&utc_tm, &now_time);
#else
    gmtime_r(&now_time, &utc_tm);
#endif

    std::ostringstream oss;
    oss << std::put_time(&utc_tm, "%Y-%m-%dT%H:%M:%S")
        << '.' << std::setfill('0') << std::setw(3) << ms.count() << 'Z';
    return oss.str();
}

std::string DialogueManager::buildResponseJson() const {
    std::string current_response = getResponse();
    std::string ts = currentTimestampIso8601();

    return std::string(R"({"type":"dialogue","timestamp":")") + ts +
           R"(","response":")" + asr::json_escape(current_response) + R"("})";
}

} // namespace dialogue