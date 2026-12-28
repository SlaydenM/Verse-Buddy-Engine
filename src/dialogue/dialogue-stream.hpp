
#pragma once

#include <mutex>
#include <string>
#include <functional>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

class DialogueStream {
public:
    DialogueStream() = default;

    std::string feed(std::string_view chunk);
    bool printed_any() const noexcept { return printed_any_; }

private:
    std::string emit(char ch);
    static bool matches_reply_key(std::string_view tail);

    bool in_reply_ = false;
    bool escape_ = false;
    bool printed_any_ = false;
    bool current_reply_has_chars_ = false;
    std::string tail_;
};