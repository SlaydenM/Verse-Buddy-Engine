#include "dialogue-stream.hpp"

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

// ============================================================================
// DialogueManager::DialogueStream
// ============================================================================

bool DialogueStream::matches_reply_key(std::string_view tail) {
    if (tail.empty() || tail.back() != '"') {
        return false;
    }
    size_t i = tail.size() - 1;
    while (i > 0 && std::isspace(static_cast<unsigned char>(tail[i - 1]))) {
        --i;
    }
    if (i == 0 || tail[i - 1] != ':') {
        return false;
    }
    --i;  // Step past ':'
    while (i > 0 && std::isspace(static_cast<unsigned char>(tail[i - 1]))) {
        --i;
    }
    constexpr std::string_view kKey = "\"reply\"";
    if (i < kKey.size()) {
        return false;
    }
    return tail.substr(i - kKey.size(), kKey.size()) == kKey;
}

std::string DialogueStream::emit(char ch) {
    std::string out;
    if (!current_reply_has_chars_ && printed_any_) {
        out.push_back('\n');
    }
    current_reply_has_chars_ = true;
    printed_any_ = true;
    out.push_back(ch);
    return out;
}

std::string DialogueStream::feed(std::string_view chunk) {
    std::string out;
    out.reserve(chunk.size());

    for (char ch : chunk) {
        if (!in_reply_) {
            tail_.push_back(ch);
            if (tail_.size() > 32) {
                tail_.erase(0, tail_.size() - 32);
            }
            if (matches_reply_key(tail_)) {
                in_reply_ = true;
                escape_ = false;
                current_reply_has_chars_ = false;
                tail_.clear();
            }
            continue;
        }

        if (escape_) {
            char unescaped = ch;
            switch (ch) {
                case 'n':  unescaped = '\n'; break;
                case 't':  unescaped = '\t'; break;
                case 'r':  unescaped = '\r'; break;
                case '"':  unescaped = '"';  break;
                case '\\': unescaped = '\\'; break;
                case '/':  unescaped = '/';  break;
                default:   unescaped = ch;   break;
            }
            out += emit(unescaped);
            escape_ = false;
        } else if (ch == '\\') {
            escape_ = true;
        } else if (ch == '"') {
            in_reply_ = false;
        } else {
            out += emit(ch);
        }
    }

    return out;
}
