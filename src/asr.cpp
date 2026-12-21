#include "asr.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <iostream>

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

std::string json_escape(const std::string& input) {
    std::string out;
    out.reserve(input.size());
    for (char c : input) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:   out += c;      break;
        }
    }
    return out;
}

std::string format_transcript_json(const std::string& text, bool is_final) {
    return std::string(R"({"type":"transcript","is_final":)") +
           (is_final ? "true" : "false") +
           R"(,"text":")" + json_escape(text) + R"("})";
}

RecognizerPtr create_recognizer(const std::string& model_dir) {
    // 1. FP32 weights (higher accuracy than .int8.onnx)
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

    // Required for sherpa-onnx to tokenize plain English hotwords into BPE pieces
    config.model_config.modeling_unit = "bpe";
    config.model_config.bpe_vocab     = bpe_vocab.c_str();

    config.model_config.num_threads = 2;
    config.model_config.provider    = USE_CUDA ? "cuda" : "cpu";
    config.model_config.debug       = 0;

    // 2. Modified beam search + hotwords baseline score
    config.decoding_method  = "modified_beam_search";
    config.max_active_paths = 4;
    config.hotwords_score   = 1.5f;

    // 3. Lower emission delay & reduce dropped words
    config.blank_penalty = 0.5f;

    // 4. Preserve acoustic left-context across brief hesitation pauses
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

// --- AsrSession ---

AsrSession::AsrSession(const SherpaOnnxOnlineRecognizer* recognizer, std::mutex& decode_mtx)
    : recognizer_(recognizer), decode_mtx_(decode_mtx) {}

void AsrSession::start() {
    {
        std::lock_guard<std::mutex> lock(decode_mtx_);
        stream_ = make_stream(recognizer_, active_hotwords_);
    }
    last_sent_text_.clear();
    active_ = true;
    std::cout << "[ASR] Session started" << std::endl;
}

TranscriptResult AsrSession::stop() {
    if (!active_) {
        return {};
    }
    TranscriptResult res = flushStream(false);
    active_ = false;
    std::cout << "[ASR] Session stopped" << std::endl;
    return res;
}

TranscriptResult AsrSession::reset() {
    if (!active_) {
        return {};
    }
    return flushStream(true);
}

void AsrSession::setHotwords(const std::string& raw_hotwords) {
    active_hotwords_ = to_upper(raw_hotwords);
    if (active_) {
        std::lock_guard<std::mutex> lock(decode_mtx_);
        stream_ = make_stream(recognizer_, active_hotwords_);
    }
    last_sent_text_.clear();
    std::cout << "[ASR] Hotwords applied: " << active_hotwords_ << std::endl;
}

TranscriptResult AsrSession::processAudio(const void* data, std::size_t byte_len) {
    if (!active_ || !stream_ || byte_len == 0 || byte_len % sizeof(float) != 0) {
        return {};
    }

    const std::size_t num_samples = byte_len / sizeof(float);
    pcm_chunk_.resize(num_samples);
    std::memcpy(pcm_chunk_.data(), data, byte_len);

    SherpaOnnxOnlineStreamAcceptWaveform(
        stream_.get(), 16000, pcm_chunk_.data(), static_cast<int32_t>(num_samples));

    std::string text;
    bool is_endpoint = false;
    {
        std::lock_guard<std::mutex> lock(decode_mtx_);
        while (SherpaOnnxIsOnlineStreamReady(recognizer_, stream_.get())) {
            SherpaOnnxDecodeOnlineStream(recognizer_, stream_.get());
        }
        text = get_stream_text(recognizer_, stream_.get());
        is_endpoint = SherpaOnnxOnlineStreamIsEndpoint(recognizer_, stream_.get()) != 0;
        if (is_endpoint) {
            SherpaOnnxOnlineStreamReset(recognizer_, stream_.get());
        }
    }

    if (is_endpoint) {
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

TranscriptResult AsrSession::flushStream(bool recreate_stream) {
    if (!stream_) {
        return {};
    }

    SherpaOnnxOnlineStreamInputFinished(stream_.get());
    std::string final_text;
    {
        std::lock_guard<std::mutex> lock(decode_mtx_);
        while (SherpaOnnxIsOnlineStreamReady(recognizer_, stream_.get())) {
            SherpaOnnxDecodeOnlineStream(recognizer_, stream_.get());
        }
        final_text = get_stream_text(recognizer_, stream_.get());
        if (recreate_stream) {
            stream_ = make_stream(recognizer_, active_hotwords_);
        } else {
            stream_.reset();
        }
    }

    last_sent_text_.clear();
    if (!final_text.empty()) {
        std::cout << "[ASR Final]   " << final_text << std::endl;
        return {true, true, std::move(final_text)};
    }
    return {};
}

} // namespace asr