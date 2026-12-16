cmake_minimum_required(VERSION 3.20)
project(engine LANGUAGES CXX)

# Default C++ standard for all targets (C++17 or C++20)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Finds the platform's pthread library (-lpthread on Linux)
find_package(Threads REQUIRED)

# Target 1: Main HTTP server -> outputs /build/server
add_executable(server
    src/main.cpp
    # Add additional .cpp files here as your project grows:
    # src/router.cpp
    # src/aligner.cpp
)
target_link_libraries(server PRIVATE Threads::Threads)

# Target 2: Test sender -> outputs /build/test_sender
add_executable(test_sender
    src/test_sender.cpp
)
target_compile_features(test_sender PRIVATE cxx_std_17)
target_link_libraries(test_sender PRIVATE Threads::Threads)