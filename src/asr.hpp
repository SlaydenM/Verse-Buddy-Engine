#pragma once

#include <sherpa-onnx/c-api/c-api.h>

#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace asr {

// Toggle to false if /opt/sherpa-onnx/lib does not contain libonnxruntime_providers_cuda.so
inline constexpr bool USE_CUDA = true;

struct RecognizerDeleter {
    void operator()(const SherpaOnnxOnlineRecognizer* p) const {
        if (p) SherpaOnnxDestroyOnlineRecognizer(p);
    }
};

struct StreamDeleter {
    void operator()(const SherpaOnnxOnlineStream* p) const {
        if (p) SherpaOnnxDestroyOnlineStream(p);
    }
};

using RecognizerPtr = std::unique_ptr<const SherpaOnnxOnlineRecognizer, RecognizerDeleter>;
using StreamPtr = std::unique_ptr<const SherpaOnnxOnlineStream, StreamDeleter>;

struct TranscriptResult {
    bool has_transcript = false;
    bool is_final = false;
    std::string text;
};

// Text & JSON utilities
std::string normalize_text(std::string s);
std::string to_upper(std::string s);
std::string json_escape(const std::string& input);
std::string format_transcript_json(const std::string& text, bool is_final);

// Sherpa-ONNX lifecycle helpers
RecognizerPtr create_recognizer(const std::string& model_dir);
StreamPtr make_stream(const SherpaOnnxOnlineRecognizer* recognizer,
                      const std::string& hotwords);
std::string get_stream_text(const SherpaOnnxOnlineRecognizer* recognizer,
                            const SherpaOnnxOnlineStream* stream);

// Per-connection ASR session state (used by SessionService)
class AsrSession {
public:
    AsrSession(const SherpaOnnxOnlineRecognizer* recognizer, std::mutex& decode_mtx);

    void start();
    TranscriptResult stop();
    TranscriptResult reset();
    void setHotwords(const std::string& raw_hotwords);

    // Feed 16kHz float32 PCM audio bytes; returns a transcript update if available
    TranscriptResult processAudio(const void* data, std::size_t byte_len);

    bool isActive() const { return active_; }
    const std::string& activeHotwords() const { return active_hotwords_; }

private:
    TranscriptResult flushStream(bool recreate_stream);

    const SherpaOnnxOnlineRecognizer* recognizer_;
    std::mutex& decode_mtx_;
    bool active_ = false;
    std::string active_hotwords_;
    StreamPtr stream_;
    std::string last_sent_text_;
    std::vector<float> pcm_chunk_;
};

} // namespace asr