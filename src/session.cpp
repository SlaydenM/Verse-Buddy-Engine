#include "session.hpp"
#include "global_state.hpp"

#include <nlohmann/json.hpp>

#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include <deque>
#include <iostream>
#include <sstream>
#include <utility>
#include <string_view>

namespace session {

namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
namespace net = boost::asio;
using tcp = boost::asio::ip::tcp;

namespace {

std::vector<std::string> splitWhitespace(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream iss(text);
    std::string w;
    while (iss >> w) {
        out.push_back(std::move(w));
    }
    return out;
}

} // namespace

// ============================================================
// Single-Client WebSocket Connection
// ============================================================

class Session::ClientConnection : public std::enable_shared_from_this<ClientConnection> {
public:
    ClientConnection(Session& owner, tcp::socket socket)
        : owner_(owner), ws_(std::move(socket)) {
        handshake_parser_.header_limit(65536);
        ws_.read_message_max(10 * 1024 * 1024);
    }

    ~ClientConnection() {
        cleanup();
        owner_.onClientClosed();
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
    
    void send(const std::string_view msg) {
        auto self = shared_from_this();
        std::string payload(msg);
        net::post(ws_.get_executor(), [self, payload = std::move(payload)]() mutable {
            self->enqueueText(nlohmann::json{
                {"type", "dialogue_delta"},
                {"delta", payload}
            }.dump());
        });
    }

    void sendDiffJson(std::string diffJson) {
        auto self = shared_from_this();
        net::post(ws_.get_executor(), [self, msg = std::move(diffJson)]() mutable {
            self->enqueueText(std::move(msg));
        });
    }

private:
    void onHttpRead(beast::error_code ec) {
        if (ec) {
            std::cerr << "[Session] Handshake error: " << ec.message() << std::endl;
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
            std::cerr << "[Session] Accept error: " << ec.message() << std::endl;
            return;
        }

        std::cout << "[Session] Client connected." << std::endl;

        // Subscribe to GlobalState diffs so any updated attribute is pushed to the frontend
        std::weak_ptr<ClientConnection> weak_self = shared_from_this();
        diff_sub_id_ = GlobalState::instance().subscribeDiff(
            [weak_self](const std::string& diffJson) {
                if (auto self = weak_self.lock()) {
                    self->sendDiffJson(diffJson);
                }
            });

        enqueueText(R"({"type":"ack","status":"connected"})");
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
            if (!disconnect_notified_) {
                disconnect_notified_ = true;
                if (owner_.handlers_.onDisconnect) {
                    owner_.handlers_.onDisconnect();
                }
            }
            cleanup();
            if (ec == websocket::error::closed || ec == net::error::operation_aborted) {
                std::cout << "[Session] Client disconnected cleanly." << std::endl;
            } else {
                std::cerr << "[Session] Read error: " << ec.message() << std::endl;
            }
            return;
        }

        if (ws_.got_binary()) {
            if (owner_.handlers_.onAudio) {
                owner_.handlers_.onAudio(read_buf_.data().data(), read_buf_.size());
            }
        } else {
            const std::string payload = beast::buffers_to_string(read_buf_.data());
            if (!handleJsonMessage(payload)) {
                return; // Client requested disconnect
            }
        }

        doRead();
    }

    // Returns false if the connection is closing
    bool handleJsonMessage(const std::string& payload) {
        nlohmann::json msg;
        try {
            msg = nlohmann::json::parse(payload);
        } catch (const std::exception& e) {
            std::cerr << "[Session] Invalid JSON: " << e.what() << std::endl;
            enqueueText(R"({"type":"error","message":"Invalid JSON payload"})");
            return true;
        }

        if (!msg.is_object() || !msg.contains("type") || !msg.at("type").is_string()) {
            enqueueText(R"({"type":"error","message":"Missing string 'type' field"})");
            return true;
        }

        const std::string& type = msg.at("type").get_ref<const std::string&>();
        std::cout << "[Session] Received message type: " << type << std::endl;

        if (type == "connect") {
            // Load initial state sent from Laravel/frontend without echoing it back
            if (msg.contains("state") && msg.at("state").is_object()) {
                GlobalState::instance().loadFromJson(msg.at("state"), /*notify=*/false);
            } else {
                GlobalState::instance().loadFromJson(msg, /*notify=*/false);
            }
            if (owner_.handlers_.onConnect) {
                owner_.handlers_.onConnect();
            }
            enqueueText(R"({"type":"ack","event":"connect"})");
            return true;
        }

        if (type == "disconnect") {
            if (!disconnect_notified_) {
                disconnect_notified_ = true;
                if (owner_.handlers_.onDisconnect) {
                    owner_.handlers_.onDisconnect();
                }
            }
            enqueueText(R"({"type":"ack","event":"disconnect"})");
            requestClose();
            return false;
        }

        if (type == "start_session") {
            bool ok = true;
            if (owner_.handlers_.onStartSession) {
                ok = owner_.handlers_.onStartSession();
            }
            enqueueText(std::string(R"({"type":"ack","event":"start_session","asr_ready":)") +
                        (ok ? "true" : "false") + "}");
            return true;
        }

        if (type == "stop_session") {
            if (owner_.handlers_.onStopSession) {
                owner_.handlers_.onStopSession();
            }
            enqueueText(R"({"type":"ack","event":"stop_session"})");
            return true;
        }

        if (type == "reset") {
            owner_.reset();
            enqueueText(R"({"type":"ack","event":"reset"})");
            return true;
        }

        if (type == "input") {
            std::vector<std::string> words;
            if (msg.contains("words") && msg.at("words").is_array()) {
                for (const auto& item : msg.at("words")) {
                    if (item.is_string()) words.push_back(item.get<std::string>());
                }
            } else if (msg.contains("text") && msg.at("text").is_string()) {
                words = splitWhitespace(msg.at("text").get<std::string>());
            } else if (msg.contains("input") && msg.at("input").is_string()) {
                words = splitWhitespace(msg.at("input").get<std::string>());
            }
            if (msg.contains("auto_settle") && msg.at("auto_settle").is_boolean() &&
                owner_.handlers_.onSetAutoSettle) {
                owner_.handlers_.onSetAutoSettle(msg.at("auto_settle").get<bool>());
            }
            bool is_final = false;
            if (msg.contains("is_final") && msg.at("is_final").is_boolean()) {
                is_final = msg.at("is_final").get<bool>();
            } else if (msg.contains("is_settled") && msg.at("is_settled").is_boolean()) {
                is_final = msg.at("is_settled").get<bool>();
            }

            if (owner_.handlers_.onInput) {
                owner_.handlers_.onInput(words, is_final);
            }
            return true;
        }

        if (type == "set_auto_settle") {
            const bool enabled =
                msg.contains("enabled") && msg.at("enabled").is_boolean()
                    ? msg.at("enabled").get<bool>()
                    : false;
            if (owner_.handlers_.onSetAutoSettle) {
                owner_.handlers_.onSetAutoSettle(enabled);
            }
            return true;
        }

        if (type == "question") {
            std::string question;
            if (msg.contains("text") && msg.at("text").is_string()) {
                question = msg.at("text").get<std::string>();
            } else if (msg.contains("question") && msg.at("question").is_string()) {
                question = msg.at("question").get<std::string>();
            }

            if (owner_.handlers_.onQuestion) {
                owner_.handlers_.onQuestion(question);
            }
            return true;
        }

        enqueueText(nlohmann::json{
            {"type", "error"},
            {"message", "Unknown message type: " + type}
        }.dump());
        return true;
    }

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
                std::cerr << "[Session] Write error: " << ec.message() << std::endl;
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
                    std::cerr << "[Session] Close error: " << ec.message() << std::endl;
                } else {
                    std::cout << "[Session] Connection closed." << std::endl;
                }
            });
    }

    void cleanup() {
        if (diff_sub_id_ != 0) {
            GlobalState::instance().unsubscribeDiff(diff_sub_id_);
            diff_sub_id_ = 0;
        }
    }

    Session& owner_;
    websocket::stream<tcp::socket> ws_;
    beast::flat_buffer handshake_buf_;
    http::request_parser<http::string_body> handshake_parser_;
    beast::flat_buffer read_buf_;

    std::deque<std::string> write_queue_;
    bool closing_ = false;
    bool close_requested_ = false;
    bool close_sent_ = false;
    bool disconnect_notified_ = false;

    GlobalState::ListenerId diff_sub_id_ = 0;
};

// ============================================================
// Session Implementation
// ============================================================

Session::Session(std::string host, unsigned short port)
    : host_(std::move(host)), port_(port), acceptor_(ioc_) {}

Session::~Session() {
    stop();
}

void Session::setHandlers(Handlers handlers) {
    handlers_ = std::move(handlers);
}

void Session::send(const std::string_view msg) {
    std::shared_ptr<ClientConnection> self;
    {
        std::lock_guard<std::mutex> lock(active_client_mutex_);
        self = active_client_.lock();
    }
    if (self) {
        self->send(msg);
    }
}

void Session::sendJson(std::string payload) {
    std::shared_ptr<ClientConnection> self;
    {
        std::lock_guard<std::mutex> lock(active_client_mutex_);
        self = active_client_.lock();
    }
    if (self) {
        self->sendDiffJson(std::move(payload));
    }
}


void Session::reset() {
    GlobalState::instance().reset();
    if (handlers_.onReset) {
        handlers_.onReset();
    }
}

void Session::openAcceptor() {
    const auto address = net::ip::make_address(host_);
    tcp::endpoint endpoint{address, port_};

    acceptor_.open(endpoint.protocol());
    acceptor_.set_option(net::socket_base::reuse_address(true));
    acceptor_.bind(endpoint);
    acceptor_.listen(1);
}

void Session::doAccept() {
    acceptor_.async_accept(
        net::make_strand(ioc_),
        [this](beast::error_code ec, tcp::socket socket) {
            if (!ec) {
                auto client = std::make_shared<ClientConnection>(*this, std::move(socket));
                {
                    std::lock_guard<std::mutex> lock(active_client_mutex_);
                    active_client_ = client;
                }
                client->start();
                // Single-client mode: wait until this client disconnects before accepting again
            } else if (ec != net::error::operation_aborted) {
                std::cerr << "[Session] Accept error: " << ec.message() << std::endl;
                if (running_.load() && acceptor_.is_open()) {
                    doAccept();
                }
            }
        });
}

void Session::onClientClosed() {
    net::post(ioc_, [this]() {
        {
            std::lock_guard<std::mutex> lock(active_client_mutex_);
            active_client_.reset();
        }
        if (running_.load() && acceptor_.is_open()) {
            std::cout << "[Session] Ready for next client connection." << std::endl;
            doAccept();
        }
    });
}

void Session::run() {
    if (running_.exchange(true)) {
        return;
    }

    ioc_.restart();
    openAcceptor();
    doAccept();

    std::cout << "[Session] Listening on ws://" << host_ << ":" << port_ << std::endl;
    ioc_.run();
    running_.store(false);
}

void Session::stop() {
    if (!running_.exchange(false)) {
        return;
    }

    net::post(ioc_, [this]() {
        beast::error_code ec;
        if (acceptor_.is_open()) {
            acceptor_.close(ec);
        }
    });
    ioc_.stop();
}

} // namespace session