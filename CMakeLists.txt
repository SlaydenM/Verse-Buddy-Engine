cmake_minimum_required(VERSION 3.20)
project(VerseBuddyEngine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Boost REQUIRED)
find_package(Threads REQUIRED)
find_package(CURL REQUIRED)
find_package(nlohmann_json REQUIRED)

set(SHERPA_ONNX_DIR "/opt/sherpa-onnx")


# Server executable
add_executable(server
    src/main.cpp
    src/global_state.cpp
    src/session.cpp
    src/asr.cpp
    src/dialogue/dialogue.cpp
    src/dialogue/dialogue-stream.cpp
    src/classifiers/question_classifier.cpp
    src/matching/matching.cpp
    src/matching/double-metaphone/double_metaphone.cpp
)

target_include_directories(server PRIVATE
    ${SHERPA_ONNX_DIR}/include
)

target_link_directories(server PRIVATE
    ${SHERPA_ONNX_DIR}/lib
)

target_link_libraries(server PRIVATE
    Boost::headers
    Threads::Threads
    sherpa-onnx-c-api
    
    CURL::libcurl
    nlohmann_json::nlohmann_json
)

set_target_properties(server PROPERTIES
    BUILD_RPATH "${SHERPA_ONNX_DIR}/lib"
)


# Health
add_executable(health_check
    src/health.cpp
)
target_link_libraries(health_check PRIVATE Threads::Threads)


# Test sender to laravel
add_executable(test_sender
    src/test_sender.cpp
)
target_link_libraries(test_sender PRIVATE Threads::Threads)


# Matching
# add_library(matching src/matching/matching.cpp)
# target_include_directories(matching PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/matching)

# if(MSVC)
#     target_compile_options(matching PRIVATE /W4 /permissive-)
# else()
#     target_compile_options(matching PRIVATE -Wall -Wextra -Wpedantic)
# endif()

# include(CTest)
# if(BUILD_TESTING)
#     add_executable(test_matching src/matching/test_matching.cpp)
#     target_link_libraries(test_matching PRIVATE matching)

#     if(MSVC)
#         target_compile_options(test_matching PRIVATE /W4 /permissive-)
#     else()
#         target_compile_options(test_matching PRIVATE -Wall -Wextra -Wpedantic)
#     endif()

#     add_test(NAME matching_tests COMMAND test_matching)
# endif()

# Dialogue executable
# add_executable(dialogue
#     # src/dialogue/dialogue.cpp
#     # src/dialogue/dialogue-stream.cpp
#     src/dialogue/main.cpp
# )
# # target_link_libraries(dialogue PRIVATE Threads::Threads)


# target_sources(dialogue PRIVATE
#     src/dialogue/dialogue.cpp
#     src/dialogue/dialogue-stream.cpp
# )
# target_link_libraries(dialogue PRIVATE
#     CURL::libcurl
#     nlohmann_json::nlohmann_json
# )