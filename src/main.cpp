#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <iostream>
#include <string>
#include <thread>
#include <chrono>

namespace beast = boost::beast;
namespace websocket = beast::websocket;
namespace net = boost::asio;
namespace http = beast::http;
using tcp = boost::asio::ip::tcp;

void handle_session(tcp::socket socket) {
    try {
        // Read the HTTP upgrade request with a larger header limit (64KB)
        beast::flat_buffer handshake_buf;
        http::request_parser<http::string_body> parser;
        parser.header_limit(65536); // Fixes large localhost cookie overflow
        http::read(socket, handshake_buf, parser);

        websocket::stream<tcp::socket> ws{std::move(socket)};
        ws.read_message_max(10 * 1024 * 1024); // 10MB max message size
        ws.accept(parser.get());
        std::cout << "[WS] Client connected\n";

        beast::flat_buffer buffer;
        uint64_t total_bytes = 0;

        for (;;) {
            buffer.clear();
            ws.read(buffer);

            if (ws.got_binary()) {
                // Raw audio bytes (e.g., 16kHz PCM chunks for whisper.cpp)
                std::size_t chunk_size = buffer.size();
                total_bytes += chunk_size;

                std::cout << "[Audio] Received " << chunk_size << " bytes (total: "
                          << total_bytes << ")\n";

                // Push JSON state update back to React
                ws.text(true);
                std::string state_json =
                    R"({"type":"state","status":"listening","bytes_received":)" +
                    std::to_string(total_bytes) + "}";
                ws.write(net::buffer(state_json));
            } else {
                // Control messages (e.g., start/stop/reset)
                std::string msg = beast::buffers_to_string(buffer.data());
                std::cout << "[Text] Received: " << msg << "\n";

                ws.text(true);
                ws.write(net::buffer(R"({"type":"ack","echo":")" + msg + R"("})"));
            }
        }
    } catch (beast::system_error const& se) {
        if (se.code() != websocket::error::closed) {
            std::cerr << "[WS Error] " << se.code().message() << "\n";
        } else {
            std::cout << "[WS] Client disconnected cleanly\n";
        }
    } catch (std::exception const& e) {
        std::cerr << "[Error] " << e.what() << "\n";
    }
}

int main() {
    try {
        auto const address = net::ip::make_address("0.0.0.0");
        unsigned short const port = 8080;

        net::io_context ioc{2};
        tcp::acceptor acceptor{ioc, {address, port}};

        std::cout << "WebSocket engine listening on ws://0.0.0.0:" << port << "\n";

        for (;;) {
            tcp::socket socket{ioc};
            acceptor.accept(socket);
            std::thread(&handle_session, std::move(socket)).detach();
        }
    } catch (std::exception const& e) {
        std::cerr << "Fatal: " << e.what() << "\n";
        return 1;
    }
}