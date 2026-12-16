# cmake_minimum_required(VERSION 3.20)
# project(engine LANGUAGES CXX)

# Default C++ standard for all targets (C++17 or C++20)
# set(CMAKE_CXX_STANDARD 20)
# set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Finds the platform's pthread library (-lpthread on Linux)
# find_package(Threads REQUIRED)

cmake_minimum_required(VERSION 3.20)
project(VerseBuddyEngine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Boost REQUIRED)
find_package(Threads REQUIRED)

# Server
add_executable(server
    src/main.cpp
)

target_link_libraries(server PRIVATE
    Boost::headers
    Threads::Threads
)

# Health
add_executable(health_check
    src/health.cpp
)
target_link_libraries(health_check PRIVATE Threads::Threads)

# Target 2: Test sender -> outputs /build/test_sender
add_executable(test_sender
    src/test_sender.cpp
)
# target_compile_features(test_sender PRIVATE cxx_std_17)
target_link_libraries(test_sender PRIVATE Threads::Threads)