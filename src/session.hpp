#pragma once

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <string_view>

namespace session {

class Session {
public:
    struct Handlers {
        std::function<void()> onConnect;
        std::function<void()> onDisconnect;
        std::function<bool()> onStartSession;
        std::function<void()> onStopSession;
        std::function<void()> onReset;
        std::function<void(const std::vector<std::string>& words, bool is_final)> onInput;
        std::function<void(bool enabled)> onSetAutoSettle;
        std::function<void(const std::string& question)> onQuestion;
        std::function<void(const void* data, std::size_t bytes)> onAudio;
    };

    Session(std::string host, unsigned short port);
    ~Session();

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // Register callbacks from main before calling run()
    void setHandlers(Handlers handlers);
    
    void send(const std::string_view msg);

    // Posts a pre-serialized JSON text frame to the active client (thread-safe)
    void sendJson(std::string payload);

    // Resets GlobalState and invokes onReset handler
    void reset();

    // Blocking IO loop handling a single active client at a time
    void run();

    // Stops accepting connections and shuts down the IO loop
    void stop();

private:
    class ClientConnection;
    friend class ClientConnection;

    void openAcceptor();
    void doAccept();
    void onClientClosed();

    std::string host_;
    unsigned short port_;
    Handlers handlers_;

    boost::asio::io_context ioc_{1};
    boost::asio::ip::tcp::acceptor acceptor_;
    std::mutex active_client_mutex_;
    std::weak_ptr<ClientConnection> active_client_;
    std::atomic<bool> running_{false};
};

} // namespace session