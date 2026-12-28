#include "dialogue.hpp"

#include <iostream>
#include <string_view>

int main(int argc, char* argv[]) {
    try {
        dialogue::DialogueManager dm("host.docker.internal:8081");
        
        dialogue::DialogueManager::Handlers dialogue_handlers;
        dialogue_handlers.onResponseStream = [&]() {
            std::cout << "[Main] Dialogue stream." << std::endl;
            // stream directly with session
        };
        dm.setHandlers(dialogue_handlers);
        dm.wait_for_server();
        dm.warm_prefix_cache();

        bool run_tests = false;
        for (int i = 1; i < argc; ++i) {
            if (std::string_view(argv[i]) == "--test") {
                run_tests = true;
            }
        }

        if (run_tests) {
            dm.run_test_suite();
        } else {
            dm.run_interactive();
        }
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << '\n';
        return 1;
    }

    return 0;
}