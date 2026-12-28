#include "asr.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <iostream>
#include <utility>

namespace asr {

std::string normalize_text(std::string s) {
    auto is_space = [](unsigned char c) { return std::isspace(c); };
    s.erase(s.begin(), std::find_if_not(s.begin(), s.end(), is_space));
    s.erase(std::find_if_not(s.rbegin(), s.rend(), is_space).base(), s.end());
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string to_upper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

RecognizerPtr create_recognizer(const std::string& model_dir) {
    std::string encoder   = model_dir + "/encoder-epoch-99-avg-1-chunk-16-left-128.onnx";
    std::string decoder   = model_dir + "/decoder-epoch-99-avg-1-chunk-16-left-128.onnx";
    std::string joiner    = model_dir + "/joiner-epoch-99-avg-1-chunk-16-left-128.onnx";
    std::string tokens    = model_dir + "/tokens.txt";
    std::string bpe_vocab = model_dir + "/bpe.vocab";

    SherpaOnnxOnlineRecognizerConfig config;
    std::memset(&config, 0, sizeof(config));

    config.feat_config.sample_rate = 16000;
    config.feat_config.feature_dim = 80;

    config.model_config.transducer.encoder = encoder.c_str();
    config.model_config.transducer.decoder = decoder.c_str();
    config.model_config.transducer.joiner  = joiner.c_str();
    config.model_config.tokens             = tokens.c_str();

    config.model_config.modeling_unit = "bpe";
    config.model_config.bpe_vocab     = bpe_vocab.c_str();

    config.model_config.num_threads = 2;
    config.model_config.provider    = USE_CUDA ? "cuda" : "cpu";
    config.model_config.debug       = 0;

    config.decoding_method  = "modified_beam_search";
    config.max_active_paths = 4;
    config.hotwords_score   = 1.5f;
    config.blank_penalty    = 0.5f;

    config.enable_endpoint            = 1;
    config.rule1_min_trailing_silence = 3.0f;
    config.rule2_min_trailing_silence = 2.5f;
    config.rule3_min_utterance_length = 25.0f;

    return RecognizerPtr(SherpaOnnxCreateOnlineRecognizer(&config));
}

StreamPtr make_stream(const SherpaOnnxOnlineRecognizer* recognizer,
                      const std::string& hotwords) {
    if (!hotwords.empty()) {
        return StreamPtr(SherpaOnnxCreateOnlineStreamWithHotwords(recognizer, hotwords.c_str()));
    }
    return StreamPtr(SherpaOnnxCreateOnlineStream(recognizer));
}

std::string get_stream_text(const SherpaOnnxOnlineRecognizer* recognizer,
                            const SherpaOnnxOnlineStream* stream) {
    const SherpaOnnxOnlineRecognizerResult* res =
        SherpaOnnxGetOnlineStreamResult(recognizer, stream);
    std::string text = (res && res->text) ? normalize_text(res->text) : "";
    if (res) {
        SherpaOnnxDestroyOnlineRecognizerResult(res);
    }
    return text;
}

// --- AsrService ---

AsrService::AsrService(std::string model_dir)
    : model_dir_(std::move(model_dir)) {}

bool AsrService::start(const std::string& hotwords) {
    std::lock_guard<std::mutex> lock(mtx_);

    if (!hotwords.empty()) {
        active_hotwords_ = to_upper(hotwords);
    }

    if (!recognizer_) {
        std::cout << "[ASR] Loading sherpa-onnx model (" << (USE_CUDA ? "cuda" : "cpu")
                  << ") from " << model_dir_ << "..." << std::endl;
        recognizer_ = create_recognizer(model_dir_);
        if (!recognizer_) {
            std::cerr << "[ASR] Failed to load OnlineRecognizer from " << model_dir_ << std::endl;
            active_ = false;
            return false;
        }
        std::cout << "[ASR] Model loaded successfully." << std::endl;
    }

    stream_ = make_stream(recognizer_.get(), active_hotwords_);
    last_sent_text_.clear();
    active_ = true;
    std::cout << "[ASR] Session started." << std::endl;
    return true;
}

TranscriptResult AsrService::stop(bool unload_model) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!active_) {
        if (unload_model) {
            recognizer_.reset();
        }
        return {};
    }

    TranscriptResult res = flushStream(false);
    active_ = false;
    if (unload_model) {
        recognizer_.reset();
        std::cout << "[ASR] Model unloaded." << std::endl;
    }
    std::cout << "[ASR] Session stopped." << std::endl;
    return res;
}

TranscriptResult AsrService::reset() {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!active_ || !recognizer_) {
        return {};
    }
    return flushStream(true);
}

void AsrService::setHotwords(const std::string& raw_hotwords) {
    std::lock_guard<std::mutex> lock(mtx_);
    active_hotwords_ = to_upper(raw_hotwords);
    if (active_ && recognizer_) {
        stream_ = make_stream(recognizer_.get(), active_hotwords_);
    }
    last_sent_text_.clear();
    std::cout << "[ASR] Hotwords updated: " << active_hotwords_ << std::endl;
}

TranscriptResult AsrService::processAudio(const void* data, std::size_t byte_len) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!active_ || !recognizer_ || !stream_ ||
        byte_len == 0 || byte_len % sizeof(float) != 0) {
        return {};
    }

    const std::size_t num_samples = byte_len / sizeof(float);
    pcm_chunk_.resize(num_samples);
    std::memcpy(pcm_chunk_.data(), data, byte_len);

    SherpaOnnxOnlineStreamAcceptWaveform(
        stream_.get(), 16000, pcm_chunk_.data(), static_cast<int32_t>(num_samples));

    while (SherpaOnnxIsOnlineStreamReady(recognizer_.get(), stream_.get())) {
        SherpaOnnxDecodeOnlineStream(recognizer_.get(), stream_.get());
    }

    std::string text = get_stream_text(recognizer_.get(), stream_.get());
    bool is_endpoint = SherpaOnnxOnlineStreamIsEndpoint(recognizer_.get(), stream_.get()) != 0;
    if (is_endpoint) {
        SherpaOnnxOnlineStreamReset(recognizer_.get(), stream_.get());
        last_sent_text_.clear();
        if (!text.empty()) {
            std::cout << "[ASR Final]   " << text << std::endl;
            return {true, true, std::move(text)};
        }
    } else if (!text.empty() && text != last_sent_text_) {
        last_sent_text_ = text;
        std::cout << "[ASR Partial] " << text << std::endl;
        return {true, false, std::move(text)};
    }

    return {};
}

TranscriptResult AsrService::flushStream(bool recreate_stream) {
    if (!stream_ || !recognizer_) {
        return {};
    }

    SherpaOnnxOnlineStreamInputFinished(stream_.get());
    while (SherpaOnnxIsOnlineStreamReady(recognizer_.get(), stream_.get())) {
        SherpaOnnxDecodeOnlineStream(recognizer_.get(), stream_.get());
    }

    std::string final_text = get_stream_text(recognizer_.get(), stream_.get());
    if (recreate_stream) {
        stream_ = make_stream(recognizer_.get(), active_hotwords_);
    } else {
        stream_.reset();
    }

    last_sent_text_.clear();
    if (!final_text.empty()) {
        std::cout << "[ASR Final]   " << final_text << std::endl;
        return {true, true, std::move(final_text)};
    }
    return {};
}

} // namespace asr