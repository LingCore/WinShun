// Cloud ASR (OpenAI-compatible multipart/form-data /audio/transcriptions) and
// AI Polish (WinShun localmodel 127.0.0.1:39281 or cloud OpenAI-compatible
// /chat/completions) over asynchronous WinHTTP with strict deadlines and
// instant cancellation.
#pragma once

#include "LocalAsr.h"
#include "Meter.h"
#include "TextPostProcess.h"

#include <atomic>
#include <string>
#include <vector>

namespace micfeedback {

struct CloudAsrRequest {
    AsrProvider provider = AsrProvider::SiliconFlow;
    std::string endpoint; // used when provider == OpenAi
    std::string model;    // empty -> provider default
    std::string apiKey;
    std::string language = "auto";
    TermDictionary dictionary;
    int timeoutMs = 20000;
};

struct PolishRequest {
    PolishMode mode = PolishMode::Off;
    PolishStyle style = PolishStyle::Clean;
    std::string customInstruction;
    std::string endpoint; // cloud endpoint or empty for localmodel default
    std::string model;
    std::string apiKey;
    int localPort = 39281;
    TermDictionary dictionary;
    TargetAppKind appKind = TargetAppKind::General;
    int timeoutMs = 15000;
};

// Pure helpers (unit-tested in tst_micfeedback.cpp).
std::string resolveAsrUrl(AsrProvider provider, const std::string& customEndpoint);
std::string resolveAsrModel(AsrProvider provider, const std::string& customModel);
std::string resolveChatUrl(PolishMode mode, const std::string& customEndpoint, int localPort);
std::string stripReasoningBlocks(const std::string& text);

// Uploads 16 kHz mono float audio (encoded as WAV) to the configured ASR API.
AsrResult transcribeCloud(const std::vector<float>& pcm16k, const CloudAsrRequest& req,
    const std::atomic_bool& cancel, bool chinese);

// Polishes a transcript with WinShun's localmodel plugin or a cloud LLM.
AsrResult polishTextWithLlm(const std::string& transcript, const PolishRequest& req,
    const std::atomic_bool& cancel, bool chinese);

// Verifies connectivity & credentials for cloud ASR or local/cloud AI polish.
AsrResult testVoiceServices(const CloudAsrRequest& asrReq, const PolishRequest& polishReq,
    const std::atomic_bool& cancel, bool chinese);

} // namespace micfeedback
