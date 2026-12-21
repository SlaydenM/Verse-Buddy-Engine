#include "GlobalState.hpp"
#include "asr.hpp"
#include "dialogue.hpp"
#include "session.hpp"

#include <iostream>
#include <string>

int main() {
    try {
        const std::string model_dir = "/models/sherpa-onnx-streaming-zipformer-en-2023-06-26";
        std::cout << "Loading FP32 sherpa-onnx model (" << (asr::USE_CUDA ? "cuda" : "cpu")
                  << ") from " << model_dir << "..." << std::endl;

        asr::RecognizerPtr recognizer = asr::create_recognizer(model_dir);
        if (!recognizer) {
            std::cerr << "Fatal: Failed to initialize OnlineRecognizer. "
                      << "Check FP32 .onnx files, bpe.vocab, and provider." << std::endl;
            return 1;
        }
        std::cout << "Model loaded successfully." << std::endl;

        dialogue::DialogueManager dialogue_manager(
            "Hello! Your session is active and ready.");

        session::SessionService service("0.0.0.0", 8080, recognizer.get(), dialogue_manager);
        service.run();
    } catch (std::exception const& e) {
        std::cerr << "Fatal: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}