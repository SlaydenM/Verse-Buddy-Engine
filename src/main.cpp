#include <iostream>
#include <thread>
#include <chrono>

int main() {
    std::cout << "Engine container is running." << std::endl;
    // Keep alive until you wire up your HTTP server
    while (true) {
        std::this_thread::sleep_for(std::chrono::hours(24));
    }   
} 