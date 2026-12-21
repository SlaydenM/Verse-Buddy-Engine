#include "session.hpp"
#include "GlobalState.hpp"
#include "asr.hpp"

#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <deque>
#include <iostream>
#include <memory>
#include <sstream>
#include <utility>
#include <vector>

namespace session {

namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
namespace net = boost::asio;
using tcp = boost::asio::ip::tcp;

namespace {

std::string trim_copy(std::string s) {
    auto is_space = [](unsigned char c) { return std::isspace(c); };
    s.erase(s.begin(), std::find_if_not(s.begin(), s.end(), is_space));
    s.erase(std::find_if_not(s.rbegin(), s.rend(), is_space).base(), s.end());
    return s;
}

std::string serialize_string(const std::string& val) {
    return "\"" + asr::json_escape(val) + "\"";
}

std::string serialize_float(float val) {
    if (!std::isfinite(val)) {
        return "null";
    }
    std::ostringstream oss;
    oss << val;
    return oss.str();
}

std::string serialize_string_vec(const std::vector<std::string>& vec) {
    std::string out = "[";
    for (std::size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) out += ',';
        out += serialize_string(vec[i]);
    }
    out += ']';
    return out;
}

std::string serialize_bool_vec(const std::vector<bool>& vec) {
    std::string out = "[";
    for (std::size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) out += ',';
        out += vec[i] ? "true" : "false";
    }
    out += ']';
    return out;
}

std::string serialize_char_vec(const std::vector<char>& vec) {
    std::string out = "[";
    for (std::size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) out += ',';
        out += serialize_string(std::string(1, vec[i]));
    }
    out += ']';
    return out;
}

std::string serialize_float_vec(const std::vector<float>& vec) {
    std::string out = "[";
    for (std::size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) out += ',';
        out += serialize_float(vec[i]);
    }
    out += ']';
    return out;
}

// Compares previous and current snapshots and serializes ONLY changed attributes.
// Returns an empty string if no attributes changed.
std::string build_state_diff_json(const GlobalState::Data& prev,
                                  const GlobalState::Data& curr) {
    std::vector<std::string> fields;

    if (prev.passageText != curr.passageText) {
        fields.push_back(R"("passageText":)" + serialize_string(curr.passageText));
    }
    if (prev.words != curr.words) {
        fields.push_back(R"("words":)" + serialize_string_vec(curr.words));
    }
    if (prev.spacing != curr.spacing) {
        fields.push_back(R"("spacing":)" + serialize_string_vec(curr.spacing));
    }
    if (prev.order != curr.order) {
        fields.push_back(R"("order":)" + serialize_bool_vec(curr.order));
    }
    if (prev.matches != curr.matches) {
        fields.push_back(R"("matches":)" + serialize_char_vec(curr.matches));
    }
    if (prev.cursorA != curr.cursorA) {
        fields.push_back(R"("cursorA":)" + std::to_string(curr.cursorA));
    }
    if (prev.cursorB != curr.cursorB) {
        fields.push_back(R"("cursorB":)" + std::to_string(curr.cursorB));
    }
    if (prev.challengeScores != curr.challengeScores) {
        fields.push_back(R"("challengeScores":)" + serialize_float_vec(curr.challengeScores));
    }
    if (prev.mastery != curr.mastery) {
        fields.push_back(R"("mastery":)" + serialize_float(curr.mastery));
    }
    if (prev.historicalContext != curr.historicalContext) {
        fields.push_back(R"("historicalContext":)" + serialize_string(curr.historicalContext));
    }

    if (fields.empty()) {
        return {};
    }

    std::string json = R"({"type":"state_update","changes":{)";
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (i > 0) json += ',';
        json += fields[i];
    }
    json += "}}";
    return json;
}

// ============================================================
// Per-Client WebSocket Connection
// ============================================================

class ClientSession : public std::enable_shared_from_this<ClientSession> {
public:
    ClientSession(tcp::socket socket,
                  const SherpaOnnxOnlineRecognizer* recognizer,
                  std::mutex& decode_mtx,
                  dialogue::DialogueManager& dialogue_manager)
        : ws_(std::move(socket)),
          asr_session_(recognizer, decode_mtx),
          dialogue_manager_(dialogue_manager) {
        handshake_parser_.header_limit(65536);
        ws_.read_message_max(10 * 1024 * 1024);
    }

    ~ClientSession() {
        cleanup();
    }

    void start() {
        auto self = shared_from_this();
        http::async_read(
            ws_.next_layer(),
            handshake_buf_,
            handshake_parser_,
            [self](beast::error_code ec, std::size_t) {
                self->onHttpRead(ec);
            });
    }

    // Thread-safe enqueue from any thread (e.g., GlobalState listeners)
    void sendText(std::string payload) {
        auto self = shared_from_this();
        net::post(ws_.get_executor(), [self, msg = std::move(payload)]() mutable {
            self->enqueueText(std::move(msg));
        });
    }

private:
    void onHttpRead(beast::error_code ec) {
        if (ec) {
            std::cerr << "[WS Handshake Error] " << ec.message() << std::endl;
            return;
        }

        auto self = shared_from_this();
        ws_.async_accept(
            handshake_parser_.get(),
            [self](beast::error_code accept_ec) {
                self->onAccept(accept_ec);
            });
    }

    void onAccept(beast::error_code ec) {
        if (ec) {
            std::cerr << "[WS Accept Error] " << ec.message() << std::endl;
            return;
        }

        std::cout << "[WS] Client connected" << std::endl;

        // 1. Send initial acknowledgment
        enqueueText(R"({"type":"ack","status":"connected","message":"Session established"})");

        doRead();
    }

    void doRead() {
        read_buf_.clear();
        auto self = shared_from_this();
        ws_.async_read(
            read_buf_,
            [self](beast::error_code ec, std::size_t bytes) {
                self->onRead(ec, bytes);
            });
    }

    void onRead(beast::error_code ec, std::size_t) {
        if (ec) {
            cleanup();
            if (ec == websocket::error::closed || ec == net::error::operation_aborted) {
                std::cout << "[WS] Client disconnected cleanly" << std::endl;
            } else {
                std::cerr << "[WS Read Error] " << ec.message() << std::endl;
            }
            return;
        }

        if (ws_.got_binary()) {
            // 2. ASR binary audio stream
            if (asr_session_.isActive()) {
                auto res = asr_session_.processAudio(read_buf_.data().data(), read_buf_.size());
                if (res.has_transcript) {
                    enqueueText(asr::format_transcript_json(res.text, res.is_final));
                }
            }
        } else {
            const std::string raw = beast::buffers_to_string(read_buf_.data());
            const std::string cmd = trim_copy(raw);
            std::cout << "[WS Text] Received: " << cmd << std::endl;

            if (!handleTextCommand(cmd)) {
                // Connection cut requested; stop reading further frames
                return;
            }
        }

        doRead();
    }

    // Returns false if the connection is being closed
    bool handleTextCommand(const std::string& cmd) {
        // Input 1: Cut the WebSocket connection
        if (cmd == "disconnect" || cmd == "close") {
            enqueueText(R"({"type":"ack","status":"closing"})");
            requestClose();
            return false;
        }

        // Input 2: Start / stop / configure ASR session
        if (cmd == "start_asr") {
            asr_session_.start();
            enqueueText(R"({"type":"ack","asr":"started"})");
            return true;
        }
        if (cmd == "stop_asr") {
            auto final_res = asr_session_.stop();
            if (final_res.has_transcript) {
                enqueueText(asr::format_transcript_json(final_res.text, final_res.is_final));
            }
            enqueueText(R"({"type":"ack","asr":"stopped"})");
            return true;
        }
        const std::string hw_prefix = "hotwords:";
        if (cmd.rfind(hw_prefix, 0) == 0) {
            asr_session_.setHotwords(cmd.substr(hw_prefix.size()));
            enqueueText(R"({"type":"ack","hotwords_loaded":true})");
            return true;
        }
        if (cmd == "reset" || cmd == "stop_session") {
            auto final_res = asr_session_.reset();
            if (final_res.has_transcript) {
                enqueueText(asr::format_transcript_json(final_res.text, final_res.is_final));
            }
            enqueueText(R"({"type":"ack","asr":"reset"})");
            return true;
        }

        // Input 3: Start / stop GlobalState listener session
        if (cmd == "start_state") {
            startStateSession();
            enqueueText(R"({"type":"ack","state":"started"})");
            return true;
        }
        if (cmd == "stop_state") {
            stopStateSession();
            enqueueText(R"({"type":"ack","state":"stopped"})");
            return true;
        }

        // Input 4: Send preconfigured dialogue response with a fresh timestamp
        if (cmd == "dialogue" || cmd == "send_dialogue") {
            enqueueText(dialogue_manager_.buildResponseJson());
            return true;
        }

        enqueueText(R"({"type":"ack","echo":")" + asr::json_escape(cmd) + R"("})");
        return true;
    }

    // --- 3. State Management ---

    void startStateSession() {
        if (state_sub_id_ != 0) {
            return;
        }

        std::weak_ptr<ClientSession> weak_self = shared_from_this();
        state_sub_id_ = GlobalState::instance().subscribe(
            [weak_self](GlobalState::Field, const GlobalState::Data& snap) {
                if (auto self = weak_self.lock()) {
                    self->onStateChanged(snap);
                }
            });

        // Baseline snapshot captured on the strand after subscribing
        last_state_snapshot_ = GlobalState::instance().snapshot();
        std::cout << "[State] Session started" << std::endl;
    }

    void stopStateSession() {
        if (state_sub_id_ != 0) {
            GlobalState::instance().unsubscribe(state_sub_id_);
            state_sub_id_ = 0;
            std::cout << "[State] Session stopped" << std::endl;
        }
    }

    void onStateChanged(GlobalState::Data new_snap) {
        auto self = shared_from_this();
        net::post(ws_.get_executor(), [self, snap = std::move(new_snap)]() mutable {
            if (self->state_sub_id_ == 0 || self->closing_) {
                return;
            }
            std::string diff_json = build_state_diff_json(self->last_state_snapshot_, snap);
            self->last_state_snapshot_ = std::move(snap);
            if (!diff_json.empty()) {
                self->enqueueText(std::move(diff_json));
            }
        });
    }

    // --- Outbound Write Queue (strand-serialized) ---

    void enqueueText(std::string payload) {
        if (closing_) {
            return;
        }
        write_queue_.push_back(std::move(payload));
        if (write_queue_.size() == 1) {
            doWrite();
        }
    }

    void doWrite() {
        ws_.text(true);
        auto self = shared_from_this();
        ws_.async_write(
            net::buffer(write_queue_.front()),
            [self](beast::error_code ec, std::size_t) {
                self->onWrite(ec);
            });
    }

    void onWrite(beast::error_code ec) {
        if (ec) {
            cleanup();
            if (ec != net::error::operation_aborted) {
                std::cerr << "[WS Write Error] " << ec.message() << std::endl;
            }
            return;
        }

        write_queue_.pop_front();
        if (!write_queue_.empty()) {
            doWrite();
        } else if (close_requested_ && !close_sent_) {
            doClose();
        }
    }

    void requestClose() {
        closing_ = true;
        close_requested_ = true;
        cleanup();

        if (write_queue_.empty() && !close_sent_) {
            doClose();
        }
    }

    void doClose() {
        close_sent_ = true;
        auto self = shared_from_this();
        ws_.async_close(
            websocket::close_code::normal,
            [self](beast::error_code ec) {
                if (ec && ec != net::error::operation_aborted) {
                    std::cerr << "[WS Close Error] " << ec.message() << std::endl;
                } else {
                    std::cout << "[WS] Connection closed by command" << std::endl;
                }
            });
    }

    void cleanup() {
        stopStateSession();
        if (asr_session_.isActive()) {
            asr_session_.stop();
        }
    }

    websocket::stream<tcp::socket> ws_;
    beast::flat_buffer handshake_buf_;
    http::request_parser<http::string_body> handshake_parser_;
    beast::flat_buffer read_buf_;

    std::deque<std::string> write_queue_;
    bool closing_ = false;
    bool close_requested_ = false;
    bool close_sent_ = false;

    asr::AsrSession asr_session_;
    dialogue::DialogueManager& dialogue_manager_;

    GlobalState::ListenerId state_sub_id_ = 0;
    GlobalState::Data last_state_snapshot_;
};

} // namespace

// ============================================================
// SessionService Implementation
// ============================================================

SessionService::SessionService(std::string host,
                               unsigned short port,
                               const SherpaOnnxOnlineRecognizer* recognizer,
                               dialogue::DialogueManager& dialogue_manager)
    : host_(std::move(host)),
      port_(port),
      recognizer_(recognizer),
      dialogue_manager_(dialogue_manager),
      acceptor_(ioc_) {}

SessionService::~SessionService() {
    stop();
}

void SessionService::openAcceptor() {
    const auto address = net::ip::make_address(host_);
    tcp::endpoint endpoint{address, port_};

    acceptor_.open(endpoint.protocol());
    acceptor_.set_option(net::socket_base::reuse_address(true));
    acceptor_.bind(endpoint);
    acceptor_.listen(net::socket_base::max_listen_connections);
}

void SessionService::doAccept() {
    acceptor_.async_accept(
        net::make_strand(ioc_),
        [this](beast::error_code ec, tcp::socket socket) {
            if (!ec) {
                auto client = std::make_shared<ClientSession>(
                    std::move(socket), recognizer_, decode_mtx_, dialogue_manager_);
                client->start();
            } else if (ec != net::error::operation_aborted) {
                std::cerr << "[WS Accept Error] " << ec.message() << std::endl;
            }

            if (running_.load() && acceptor_.is_open()) {
                doAccept();
            }
        });
}

void SessionService::run() {
    if (running_.exchange(true)) {
        return;
    }

    ioc_.restart();
    openAcceptor();
    doAccept();

    std::cout << "[SessionService] Listening on ws://" << host_ << ":" << port_ << std::endl;
    ioc_.run();
    running_.store(false);
}

void SessionService::startAsync() {
    if (running_.exchange(true)) {
        return;
    }

    ioc_.restart();
    openAcceptor();
    doAccept();

    std::cout << "[SessionService] Listening in background on ws://"
              << host_ << ":" << port_ << std::endl;

    worker_ = std::thread([this]() {
        ioc_.run();
        running_.store(false);
    });
}

void SessionService::stop() {
    if (!running_.exchange(false) && !worker_.joinable()) {
        return;
    }

    net::post(ioc_, [this]() {
        beast::error_code ec;
        if (acceptor_.is_open()) {
            acceptor_.close(ec);
        }
    });
    ioc_.stop();

    if (worker_.joinable()) {
        worker_.join();
    }
}

} // namespace session