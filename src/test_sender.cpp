#include <iostream>
#include "httplib.h"

int main() {
    // "app" resolves to verse_buddy_app via Docker Compose's internal DNS
    httplib::Client cli("http://app:8000");
    cli.set_connection_timeout(5);

    std::string json_body = R"({
        "event": "inference_complete",
        "payload": {
            "verse": "John 3:18",
            "confidence": 0.98
        }
    })";

    if (auto res = cli.Post("/api/engine-event", json_body, "application/json")) {
        std::cout << "Status: " << res->status << "\n";
        std::cout << "Body: " << res->body << "\n";
    } else {
        std::cerr << "Connection failed: " << httplib::to_string(res.error()) << "\n";
        return 1;
    } 

    return 0;
}