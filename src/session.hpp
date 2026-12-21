#pragma once

#include "dialogue.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <sherpa-onnx/c-api/c-api.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace session {

class SessionService {
public:
    SessionService(std::string host,
                   unsigned short port,
                   const SherpaOnnxOnlineRecognizer* recognizer,
                   dialogue::DialogueManager& dialogue_manager);
    ~SessionService();

    SessionService(const SessionService&) = delete;
    SessionService& operator=(const SessionService&) = delete;

    // Blocking call: starts listening and runs the IO loop until stop() is called
    void run();

    // Non-blocking call: starts listening on an internal background thread
    void startAsync();

    // Stops accepting new connections and halts the service
    void stop();

private:
    void openAcceptor();
    void doAccept();

    std::string host_;
    unsigned short port_;
    const SherpaOnnxOnlineRecognizer* recognizer_;
    dialogue::DialogueManager& dialogue_manager_;
    std::mutex decode_mtx_;

    boost::asio::io_context ioc_{1};
    boost::asio::ip::tcp::acceptor acceptor_;
    std::atomic<bool> running_{false};
    std::thread worker_;
};

} // namespace session