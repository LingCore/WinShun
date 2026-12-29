// Tests for winshun.mic-feedback (src/mic-feedback-plugin):
// - local audio RMS/peak measurement, noise gating, voice hold, and multi-mode Meter
// - Kaldi Fbank80, LFR/CMVN, resampling, silence trimming, chunking, WAV encoding (Fbank)
// - SenseVoice tag stripping, personal dictionary, CJK spacing, prompts (TextPostProcess)
// - CTC greedy + SentencePiece decoding & tokens parser (LocalAsr)
// - Cloud ASR & AI polish URL/model resolution & <think> stripping (CloudAsr)
// - Zero-hook trigger state machine: hold, double-tap lock, combo guard, Esc (VoiceTrigger)
// - UTF-8 JSONL history persistence in non-ASCII folder paths (HistoryStore)
// - Modern Dynamic Pill overlay rendering across all 6 states & 100%-175% DPI (Overlay)
// - Manifest validation & real WinShunMicFeedback.exe JSON-RPC lifecycle

#include "CloudAsr.h"
#include "Fbank.h"
#include "HistoryStore.h"
#include "LocalAsr.h"
#include "Manifest.h"
#include "Meter.h"
#include "Overlay.h"
#include "SessionMonitor.h"
#include "TextPostProcess.h"
#include "VoiceCommand.h"
#include "VoiceMatch.h"
#include "VoiceTrigger.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include <cmath>
#include <deque>
#include <filesystem>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace Qt::StringLiterals;
using namespace micfeedback;

namespace {

class PluginSession {
public:
    bool start(const wchar_t* exe)
    {
        SECURITY_ATTRIBUTES sa {sizeof sa, nullptr, TRUE};
        HANDLE childIn = nullptr;
        HANDLE childOut = nullptr;
        if (!::CreatePipe(&childIn, &m_inWrite, &sa, 0))
            return false;
        if (!::CreatePipe(&m_outRead, &childOut, &sa, 0)) {
            ::CloseHandle(childIn);
            return false;
        }
        ::SetHandleInformation(m_inWrite, HANDLE_FLAG_INHERIT, 0);
        ::SetHandleInformation(m_outRead, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si {sizeof si};
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = childIn;
        si.hStdOutput = childOut;
        si.hStdError = ::GetStdHandle(STD_ERROR_HANDLE);

        std::wstring cmd = std::wstring(L"\"") + exe + L"\"";
        const BOOL ok = ::CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &m_pi);
        ::CloseHandle(childIn);
        ::CloseHandle(childOut);
        if (!ok)
            return false;

        m_reader = std::thread([this] { readLoop(); });
        return true;
    }

    ~PluginSession()
    {
        if (m_inWrite) {
            ::CloseHandle(m_inWrite);
            m_inWrite = nullptr;
        }
        if (m_pi.hProcess) {
            if (::WaitForSingleObject(m_pi.hProcess, 3000) == WAIT_TIMEOUT)
                ::TerminateProcess(m_pi.hProcess, 1);
            ::CloseHandle(m_pi.hProcess);
            ::CloseHandle(m_pi.hThread);
        }
        if (m_outRead) {
            ::CancelIoEx(m_outRead, nullptr);
            ::CloseHandle(m_outRead);
            m_outRead = nullptr;
        }
        if (m_reader.joinable())
            m_reader.join();
    }

    void send(const QJsonObject& msg)
    {
        QJsonObject m = msg;
        m.insert(u"jsonrpc"_s, u"2.0"_s);
        QByteArray bytes = QJsonDocument(m).toJson(QJsonDocument::Compact);
        bytes.append('\n');
        DWORD written = 0;
        ::WriteFile(m_inWrite, bytes.constData(), static_cast<DWORD>(bytes.size()), &written, nullptr);
    }

    QJsonObject request(int id, const QString& method, const QJsonObject& params = {}, int timeoutMs = 4000)
    {
        send({{u"id"_s, id}, {u"method"_s, method}, {u"params"_s, params}});
        const ULONGLONG until = ::GetTickCount64() + static_cast<ULONGLONG>(timeoutMs);
        while (::GetTickCount64() < until) {
            QJsonObject msg;
            if (popMessage(msg)) {
                if (!msg.contains(u"method"_s) && msg.value(u"id"_s).toInt(-1) == id)
                    return msg;
                handleIncoming(msg);
            } else {
                ::Sleep(10);
            }
        }
        return {};
    }

    DWORD waitExit(int timeoutMs = 3000)
    {
        if (!m_pi.hProcess)
            return 0;
        if (::WaitForSingleObject(m_pi.hProcess, static_cast<DWORD>(timeoutMs)) != WAIT_OBJECT_0)
            return STILL_ACTIVE;
        DWORD code = 0;
        ::GetExitCodeProcess(m_pi.hProcess, &code);
        return code;
    }

    std::vector<QJsonObject> notifications;

private:
    void readLoop()
    {
        std::string buf;
        char chunk[1024];
        DWORD got = 0;
        while (m_outRead && ::ReadFile(m_outRead, chunk, sizeof chunk, &got, nullptr) && got > 0) {
            buf.append(chunk, got);
            for (std::size_t nl = buf.find('\n'); nl != std::string::npos; nl = buf.find('\n')) {
                const std::string line = buf.substr(0, nl);
                buf.erase(0, nl + 1);
                const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(line));
                if (doc.isObject()) {
                    const std::lock_guard lock(m_mutex);
                    m_incoming.push_back(doc.object());
                }
            }
        }
    }

    bool popMessage(QJsonObject& out)
    {
        const std::lock_guard lock(m_mutex);
        if (m_incoming.empty())
            return false;
        out = std::move(m_incoming.front());
        m_incoming.pop_front();
        return true;
    }

    void handleIncoming(const QJsonObject& msg)
    {
        notifications.push_back(msg);
        if (msg.value(u"method"_s).toString() == u"winshun/tool" && msg.contains(u"id"_s)) {
            const QString toolName = msg.value(u"params"_s).toObject().value(u"name"_s).toString();
            QJsonObject result;
            if (toolName == u"register_hotkeys")
                result.insert(u"errors"_s, QJsonObject {});
            send({{u"id"_s, msg.value(u"id"_s)}, {u"result"_s, result}});
        }
    }

    PROCESS_INFORMATION m_pi {};
    HANDLE m_inWrite = nullptr;
    HANDLE m_outRead = nullptr;
    std::thread m_reader;
    std::mutex m_mutex;
    std::deque<QJsonObject> m_incoming;
};

} // namespace

class TestMicFeedback : public QObject {
    Q_OBJECT

private slots:
    void sampleMeasurementHandlesSilenceSineAndNonFinite()
    {
        const SampleStats emptyPcm = measurePcm16(nullptr, 0);
        QCOMPARE(emptyPcm.rms, 0.f);
        QCOMPARE(emptyPcm.peak, 0.f);

        std::vector<std::int16_t> quiet(128, 0);
        const SampleStats zeroPcm = measurePcm16(quiet.data(), quiet.size());
        QCOMPARE(zeroPcm.rms, 0.f);
        QCOMPARE(zeroPcm.peak, 0.f);

        std::vector<std::int16_t> loud(256, 16384);
        const SampleStats halfScale = measurePcm16(loud.data(), loud.size());
        QVERIFY(std::fabs(halfScale.rms - 0.5f) < 0.002f);
        QVERIFY(std::fabs(halfScale.peak - 0.5f) < 0.002f);

        const float weird[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 0.25f, -0.25f, 2.5f};
        const SampleStats floatStats = measureFloat32(weird, std::size(weird));
        QVERIFY(floatStats.peak == 1.0f);
        QVERIFY(floatStats.rms > 0.5f && floatStats.rms < 0.7f);
    }

    void sensitivityAndVoiceHoldControlVisibility()
    {
        WaveformMeter meter;
        Config cfg;
        cfg.mode = PluginMode::Detect;
        cfg.displayMode = DisplayMode::Speaking;
        cfg.sensitivity = Sensitivity::Medium;
        meter.setConfig(cfg);
        meter.setAudioStatus(AudioStatus::Active);

        meter.pushSample({0.0005f, 0.0008f}, 1000);
        MeterSnapshot snap = meter.snapshot(1000);
        QVERIFY(!snap.speaking);
        QVERIFY(!snap.visible);

        meter.pushSample({0.12f, 0.22f}, 1050);
        snap = meter.snapshot(1050);
        QVERIFY(snap.speaking);
        QVERIFY(snap.visible);
        QVERIFY(snap.bars.back() > 0.3f);

        meter.pushSample({0.f, 0.f}, 1600);
        meter.tick(1600);
        snap = meter.snapshot(1600);
        QVERIFY(snap.speaking);
        QVERIFY(snap.visible);

        meter.tick(1050 + kVoiceHoldMs + 50);
        snap = meter.snapshot(1050 + kVoiceHoldMs + 50);
        QVERIFY(!snap.speaking);
        QVERIFY(!snap.visible);

        const SampleStats soft {0.006f, 0.010f};
        QVERIFY(normalizeLevel(soft, Sensitivity::High) > normalizeLevel(soft, Sensitivity::Low));
        QCOMPARE(normalizeLevel(soft, Sensitivity::Low), 0.f);
    }

    void displayModesStandbyVoiceBannerAndPreview()
    {
        WaveformMeter meter;
        Config cfg;
        cfg.mode = PluginMode::Both;
        cfg.displayMode = DisplayMode::Always;
        meter.setConfig(cfg);
        meter.setAudioStatus(AudioStatus::Active);
        QVERIFY(meter.snapshot(500).visible);

        // Dictate-only mode hides idle detection pill even when DisplayMode::Always.
        cfg.mode = PluginMode::Dictate;
        meter.setConfig(cfg);
        meter.setAudioStatus(AudioStatus::Standby);
        QVERIFY(!meter.snapshot(550).visible);

        // Active VoiceBanner shows even in Dictate-only / Standby mode and expires cleanly.
        VoiceBanner b;
        b.state = VoiceOverlayState::Recording;
        b.locked = true;
        b.startedMs = 1000;
        meter.setVoiceBanner(b);
        const MeterSnapshot recSnap = meter.snapshot(2500);
        QVERIFY(recSnap.visible);
        QCOMPARE(recSnap.voiceState, VoiceOverlayState::Recording);
        QVERIFY(recSnap.voiceLocked);
        QCOMPARE(recSnap.voiceElapsedMs, std::uint64_t(1500));

        VoiceBanner done;
        done.state = VoiceOverlayState::Done;
        done.startedMs = 3000;
        done.expiresMs = 4500;
        done.headline = L"已输入";
        meter.setVoiceBanner(done);
        QVERIFY(meter.snapshot(3500).visible);
        meter.tick(4600);
        QCOMPARE(meter.snapshot(4600).voiceState, VoiceOverlayState::Idle);
        QVERIFY(!meter.snapshot(4600).visible);

        // Preview overrides hidden/paused state temporarily and expires cleanly.
        meter.startPreview(5000, 800);
        const MeterSnapshot during = meter.snapshot(5200);
        QVERIFY(during.preview);
        QVERIFY(during.visible);
        meter.tick(5900);
        QVERIFY(!meter.snapshot(5900).visible);
    }

    void overlappingAudioWindows()
    {
        const float frames[] {1.f, 0.f, -1.f, 0.5f, 0.f, 1.f, -1.f, 0.f};
        std::vector<float> out {0.25f};
        resampleTo16kMonoFloat32(frames, 2, 1, 48000, out);
        QCOMPARE(out.size(), std::size_t(1));
        resampleTo16kMonoFloat32(frames, 8, 1, 48000, out);
        QCOMPARE(out.size(), std::size_t(3));
        QCOMPARE(out[0], 0.25f);
        QCOMPARE(out[1], 0.6f);
        QCOMPARE(out[2], 0.02f);
    }

    void fbankLfrCmvnAndWavEncoding()
    {
        // 1 second of 48 kHz stereo PCM16 sine wave -> 16 kHz mono (~16000 samples).
        constexpr std::size_t frames48k = 48000;
        std::vector<std::int16_t> stereo(frames48k * 2);
        for (std::size_t i = 0; i < frames48k; ++i) {
            const double v = std::sin(2.0 * 3.14159265358979 * 440.0 * static_cast<double>(i) / 48000.0) * 12000.0;
            stereo[i * 2] = static_cast<std::int16_t>(v);
            stereo[i * 2 + 1] = static_cast<std::int16_t>(v);
        }
        std::vector<float> pcm16k;
        resampleTo16kMonoPcm16(stereo.data(), frames48k, 2, 48000, pcm16k);
        QCOMPARE(pcm16k.size(), std::size_t(16000));

        // Kaldi Fbank80: 1 + (16000 - 400) / 160 = 98 frames x 80 bins.
        std::size_t fbankFrames = 0;
        const std::vector<float> fb = computeKaldiFbank80(pcm16k.data(), pcm16k.size(), true, fbankFrames);
        QCOMPARE(fbankFrames, std::size_t(98));
        QCOMPARE(fb.size(), fbankFrames * std::size_t(kNumMelBins));
        for (float v : fb)
            QVERIFY(std::isfinite(v));

        // LFR (7x6 -> 560 dim): ceil(98 / 6) = 17 frames.
        std::vector<float> negMean(560, -1.0f);
        std::vector<float> invStd(560, 0.5f);
        std::size_t lfrFrames = 0;
        const std::vector<float> lfr = applyLfrAndCmvn(fb, fbankFrames, 7, 6, negMean, invStd, lfrFrames);
        QCOMPARE(lfrFrames, std::size_t(17));
        QCOMPARE(lfr.size(), lfrFrames * std::size_t(560));
        QVERIFY(std::fabs(lfr[0] - ((fb[0] - 1.0f) * 0.5f)) < 1e-4f);

        // Trim silence rejects pure silence and preserves speech with margin.
        std::vector<float> pureSilence(16000, 0.f);
        QVERIFY(trimSilence16k(pureSilence).empty());

        std::vector<float> padded(32000, 0.f);
        for (std::size_t i = 10000; i < 14000; ++i)
            padded[i] = 0.25f * std::sin(static_cast<float>(i) * 0.1f);
        const std::vector<float> trimmed = trimSilence16k(padded);
        QVERIFY(!trimmed.empty());
        QVERIFY(trimmed.size() < padded.size());
        QVERIFY(trimmed.size() >= 4000u);

        // Long audio valley splitter breaks >26 s audio cleanly.
        std::vector<float> longAudio(35u * kAsrSampleRate, 0.2f);
        for (std::size_t i = 20u * kAsrSampleRate; i < 21u * kAsrSampleRate; ++i)
            longAudio[i] = 0.f; // clear silence valley at 20..21 s
        const auto spans = splitAtSilenceValleys(longAudio, 26u * kAsrSampleRate);
        QCOMPARE(spans.size(), std::size_t(2));
        QVERIFY(spans[0].second >= 20u * kAsrSampleRate && spans[0].second <= 21u * kAsrSampleRate);
        QCOMPARE(spans[1].first, spans[0].second);
        QCOMPARE(spans[1].second, longAudio.size());

        // WAV encoding produces valid RIFF/WAVE header & exact data size.
        const auto wav = encodeWav16(pcm16k, kAsrSampleRate);
        QCOMPARE(wav.size(), std::size_t(44 + pcm16k.size() * 2));
        QCOMPARE(std::string(reinterpret_cast<const char*>(wav.data()), 4), std::string("RIFF"));
        QCOMPARE(std::string(reinterpret_cast<const char*>(wav.data() + 8), 4), std::string("WAVE"));
    }

    void postProcessDictionaryCtcAndCloudHelpers()
    {
        const TermDictionary dict = parseTermDictionary(
            "# comment line\n"
            "win顺 = Win顺\n"
            "win顺插件 -> Win顺插件\n"
            "claude = Claude\n"
            "Antigravity\n");
        QCOMPARE(dict.replacements.size(), std::size_t(3));
        QCOMPARE(dict.replacements[0].first, std::string("win顺插件")); // longest rule first
        QVERIFY(dict.hotwords.size() >= 4u);

        // Tag stripping, replacements, CJK-Latin spacing, and trailing period removal.
        const std::string raw = "<|zh|><|NEUTRAL|><|Speech|><|withitn|>我用win顺插件和claude写代码。";
        const std::string cleaned = applyLocalPostProcess(raw, dict, true, true);
        QCOMPARE(cleaned, std::string("我用 Win顺插件和 Claude 写代码"));

        // Word boundary protection: "claude" should not corrupt "claudecode".
        const std::string bounded = applyLocalPostProcess("claudecode and CLAUDE", dict, false, false);
        QCOMPARE(bounded, std::string("claudecode and Claude"));

        // Mixed CJK/Latin replacement rules tolerate optional spaces at CJK-Latin
        // boundaries (as emitted by SenseVoice/Qwen3-ASR) and ASCII case differences.
        const TermDictionary mixedDict = parseTermDictionary(
            "修狗TV=XiugouTV\n"
            "飞书 文档 = FeishuDocs\n"
            "小爱 AI = XiaoAi\n"
            "win顺 = Win顺\n"
            "open ai = OpenAI\n"
            "测试词\xE3\x80\x80=\xE3\x80\x80TestWord\n");
        QCOMPARE(applyLocalPostProcess("修狗 TV", mixedDict, true, false), std::string("XiugouTV"));
        QCOMPARE(applyLocalPostProcess("修狗TV", mixedDict, true, false), std::string("XiugouTV"));
        QCOMPARE(applyLocalPostProcess("修狗 tv", mixedDict, true, false), std::string("XiugouTV"));
        QCOMPARE(applyLocalPostProcess("修狗tv", mixedDict, true, false), std::string("XiugouTV"));
        QCOMPARE(applyLocalPostProcess("我看修狗 TV 直播", mixedDict, true, false), std::string("我看 XiugouTV 直播"));
        QCOMPARE(applyLocalPostProcess("修狗TV2", mixedDict, false, false), std::string("XiugouTV2"));
        QCOMPARE(applyLocalPostProcess("修狗TVs", mixedDict, false, false), std::string("修狗TVs"));
        QCOMPARE(applyLocalPostProcess("打开小爱AI看看", mixedDict, true, false), std::string("打开 XiaoAi 看看"));
        QCOMPARE(applyLocalPostProcess("打开小爱 AI 看看", mixedDict, true, false), std::string("打开 XiaoAi 看看"));
        QCOMPARE(applyLocalPostProcess("用 WIN 顺 和 mywin顺", mixedDict, false, false), std::string("用 Win顺 和 mywin顺"));
        QCOMPARE(applyLocalPostProcess("这是测试词", mixedDict, false, false), std::string("这是TestWord"));
        // Pure-ASCII multi-word rule keeps its explicit space between Latin words.
        QCOMPARE(applyLocalPostProcess("openai vs open ai", mixedDict, false, false), std::string("openai vs OpenAI"));
        // Pure-CJK rule with an explicit space still requires that space.
        QCOMPARE(applyLocalPostProcess("飞书文档", mixedDict, false, false), std::string("飞书文档"));
        QCOMPARE(applyLocalPostProcess("飞书 文档", mixedDict, false, false), std::string("FeishuDocs"));

        // SenseVoice token parser + CTC greedy collapse + SentencePiece spacing.
        const auto tokens = parseSenseVoiceTokens(
            "<unk> 0\n"
            "<|zh|> 1\n"
            "\xE2\x96\x81hello 2\n"
            "\xE2\x96\x81world 3\n");
        QCOMPARE(tokens.size(), std::size_t(4));
        // 5 timesteps: <|zh|>, hello, hello (dup collapsed), blank, world.
        std::vector<float> logits(5 * 4, -5.f);
        logits[0 * 4 + 1] = 10.f;
        logits[1 * 4 + 2] = 10.f;
        logits[2 * 4 + 2] = 10.f;
        logits[3 * 4 + 0] = 10.f;
        logits[4 * 4 + 3] = 10.f;
        QCOMPARE(decodeSenseVoiceCtc(logits.data(), 5, 4, tokens), std::string("hello world"));

        // Cloud URL/model resolution & <think> stripping.
        QCOMPARE(resolveAsrUrl(AsrProvider::SiliconFlow, ""), std::string("https://api.siliconflow.cn/v1/audio/transcriptions"));
        QCOMPARE(resolveAsrUrl(AsrProvider::OpenAi, "http://127.0.0.1:8000/v1/"), std::string("http://127.0.0.1:8000/v1/audio/transcriptions"));
        QCOMPARE(resolveAsrModel(AsrProvider::Groq, ""), std::string("whisper-large-v3-turbo"));
        QCOMPARE(resolveChatUrl(PolishMode::Local, "", 39281), std::string("http://127.0.0.1:39281/v1/chat/completions"));
        QCOMPARE(stripReasoningBlocks("<think>internal steps</think>\n最终整理文本。"), std::string("最终整理文本。"));

        // App-aware target app classifier & prompt adaptation.
        QCOMPARE(classifyTargetApp("C:\\Program Files\\Tencent\\WeChat\\WeChat.exe"), TargetAppKind::ChatOrSearch);
        QCOMPARE(classifyTargetApp("WinShun.exe"), TargetAppKind::ChatOrSearch);
        QCOMPARE(classifyTargetApp("Code.exe"), TargetAppKind::CodeOrTerm);
        QCOMPARE(classifyTargetApp("WindowsTerminal.exe"), TargetAppKind::CodeOrTerm);
        QCOMPARE(classifyTargetApp("notepad.exe"), TargetAppKind::General);
        const std::string codePrompt = buildPolishSystemPrompt(PolishStyle::Clean, "", dict, true, TargetAppKind::CodeOrTerm);
        QVERIFY(codePrompt.find("代码编辑器") != std::string::npos);
        QVERIFY(codePrompt.find("多音字") != std::string::npos);
    }

    void polyphonicAndHomophoneHotwordCorrection()
    {
        const TermDictionary dict = parseTermDictionary(
            "解(xie)老师\n"
            "单（shan）先生\n"
            "张行长\n"
            "重命名\n"
            "行\n"); // single Han char must NOT blindly replace unrelated homophones

        // Pinned polyphonic reading: 谢老师 (xie) -> 解老师, while 姐老师 (jie) is untouched!
        QCOMPARE(applyLocalPostProcess("请问谢老师在吗，不是姐老师", dict, false, false),
            std::string("请问解老师在吗，不是姐老师"));

        // Fullwidth parentheses pinned reading: 善先生 (shan) -> 单先生, 丹先生 (dan) untouched!
        QCOMPARE(applyLocalPostProcess("善先生和丹先生来了", dict, false, false),
            std::string("单先生和丹先生来了"));

        // Multi-reading polyphonic hotwords without explicit pins:
        // 张行长 (hang/xing + zhang/chang) fixes 张航长; 重命名 (chong/zhong) fixes 虫命名.
        QCOMPARE(applyLocalPostProcess("张航长说要虫命名这个文件", dict, false, false),
            std::string("张行长说要重命名这个文件"));

        // Single-character Han hotword "行" must not corrupt "星期天".
        QCOMPARE(applyLocalPostProcess("星期天去散步", dict, false, false),
            std::string("星期天去散步"));

        // Glossary prompt uses clean canonical text (without "(xie)" / "（shan）").
        const std::string prompt = buildAsrPrompt(dict);
        QVERIFY(prompt.find("解老师") != std::string::npos);
        QVERIFY(prompt.find("单先生") != std::string::npos);
        QVERIFY(prompt.find("(xie)") == std::string::npos);

        // Mixed CJK/Latin bare hotword also tolerates CJK-Latin spacing from ASR
        // and protects its canonical form from being re-split by smartSpacing.
        const TermDictionary mixedHot = parseTermDictionary("修狗TV\n");
        QCOMPARE(applyLocalPostProcess("看秀狗 TV 直播", mixedHot, true, false), std::string("看修狗TV 直播"));
        QCOMPARE(applyLocalPostProcess("看修狗 TV 直播", mixedHot, true, false), std::string("看修狗TV 直播"));
    }

    void languageBasedModelRecommendationAndMeta()
    {
        QCOMPARE(parseLocalModelChoice("auto"), LocalModelChoice::Auto);
        QCOMPARE(parseLocalModelChoice("qwen3-asr-0.6b-gpu"), LocalModelChoice::Qwen3Asr06BGpu);
        QCOMPARE(parseLocalModelChoice("qwen3-asr-1.7b-gpu"), LocalModelChoice::Qwen3Asr17BGpu);
        QCOMPARE(parseLocalModelChoice("qwen3-asr-0.6b"), LocalModelChoice::Qwen3Asr06B);
        QCOMPARE(parseLocalModelChoice("sensevoice-small"), LocalModelChoice::SenseVoiceSmall);
        QCOMPARE(parseLocalModelChoice("parakeet-tdt-0.6b"), LocalModelChoice::ParakeetTdt06B);
        QCOMPARE(parseLocalModelChoice("whisper-turbo"), LocalModelChoice::WhisperTurbo);
        QCOMPARE(parseLocalModelChoice("unknown"), LocalModelChoice::Auto);

        QVERIFY(isGpuLocalModel(LocalModelId::Qwen3Asr06BGpu));
        QVERIFY(isGpuLocalModel(LocalModelId::Qwen3Asr17BGpu));
        QVERIFY(!isGpuLocalModel(LocalModelId::Qwen3Asr06B));
        QVERIFY(!isGpuLocalModel(LocalModelId::SenseVoiceSmall));

        // Auto recommendation by explicit recognition language (CPU-only vs dedicated GPU).
        QCOMPARE(resolveLocalModel(LocalModelChoice::Auto, "zh", "en", false), LocalModelId::Qwen3Asr06B);
        QCOMPARE(resolveLocalModel(LocalModelChoice::Auto, "zh", "en", true), LocalModelId::Qwen3Asr06BGpu);
        QCOMPARE(resolveLocalModel(LocalModelChoice::Auto, "yue", "en", true), LocalModelId::Qwen3Asr06BGpu);
        QCOMPARE(resolveLocalModel(LocalModelChoice::Auto, "ja", "en", false), LocalModelId::Qwen3Asr06B);
        QCOMPARE(resolveLocalModel(LocalModelChoice::Auto, "ko", "en", false), LocalModelId::Qwen3Asr06B);
        QCOMPARE(resolveLocalModel(LocalModelChoice::Auto, "en", "zh", true), LocalModelId::ParakeetTdt06B);
        QCOMPARE(resolveLocalModel(LocalModelChoice::Auto, "ru", "zh", true), LocalModelId::WhisperTurbo);
        QCOMPARE(resolveLocalModel(LocalModelChoice::Auto, "other", "zh", true), LocalModelId::WhisperTurbo);

        // Auto recommendation when recognition language is "auto": follows UI locale & GPU.
        QCOMPARE(resolveLocalModel(LocalModelChoice::Auto, "auto", "zh", false), LocalModelId::Qwen3Asr06B);
        QCOMPARE(resolveLocalModel(LocalModelChoice::Auto, "auto", "zh", true), LocalModelId::Qwen3Asr06BGpu);
        QCOMPARE(resolveLocalModel(LocalModelChoice::Auto, "auto", "en", true), LocalModelId::ParakeetTdt06B);
        QCOMPARE(resolveLocalModel(LocalModelChoice::Auto, "auto", "ru", true), LocalModelId::WhisperTurbo);

        // Explicit choice always overrides language/GPU recommendation.
        QCOMPARE(resolveLocalModel(LocalModelChoice::Qwen3Asr17BGpu, "en", "en", false), LocalModelId::Qwen3Asr17BGpu);
        QCOMPARE(resolveLocalModel(LocalModelChoice::SenseVoiceSmall, "en", "en", true), LocalModelId::SenseVoiceSmall);
        QCOMPARE(resolveLocalModel(LocalModelChoice::Qwen3Asr06B, "en", "en", true), LocalModelId::Qwen3Asr06B);
        QCOMPARE(resolveLocalModel(LocalModelChoice::ParakeetTdt06B, "zh", "zh", true), LocalModelId::ParakeetTdt06B);
        QCOMPARE(resolveLocalModel(LocalModelChoice::WhisperTurbo, "zh", "zh", true), LocalModelId::WhisperTurbo);

        // Every supported model has complete metadata and distinct folder/key.
        const auto models = allLocalModels();
        QCOMPARE(models.size(), std::size_t(6));
        for (LocalModelId id : models) {
            const LocalModelMeta meta = localModelMeta(id);
            QCOMPARE(meta.id, id);
            QVERIFY(meta.key && meta.key[0] != '\0');
            QVERIFY(meta.folder && meta.folder[0] != '\0');
            QVERIFY(meta.nameZh && meta.nameZh[0] != '\0');
            QVERIFY(meta.nameEn && meta.nameEn[0] != '\0');
            QVERIFY(meta.totalBytes > 100ull * 1024ull * 1024ull);
        }
    }

    void triggerStateMachineCoversHoldDoubleTapComboAndEsc()
    {
        QCOMPARE(parseTriggerKey("lalt"), TriggerKey::LeftAlt);
        QCOMPARE(parseTriggerKey("ralt"), TriggerKey::RightAlt);

        TriggerStateMachine sm;
        sm.configure(TriggerKey::RightAlt, true);

        // 1. Short tap alone does not start recording.
        QCOMPARE(sm.onTriggerDown(1000), TriggerAction::None);
        QCOMPARE(sm.onTick(1100), TriggerAction::None);
        QCOMPARE(sm.onTriggerUp(1120), TriggerAction::None);
        QVERIFY(!sm.isRecording());

        // 2. Fast second press within kDoubleTapWindowMs starts hands-free lock.
        QCOMPARE(sm.onTriggerDown(1300), TriggerAction::StartLocked);
        QVERIFY(sm.isRecording());
        QVERIFY(sm.isLocked());
        QCOMPARE(sm.onTriggerUp(1380), TriggerAction::None); // releasing stays locked
        QCOMPARE(sm.onTriggerDown(3000), TriggerAction::StopAndSubmit); // next press stops
        QCOMPARE(sm.onTriggerUp(3050), TriggerAction::None);
        QVERIFY(!sm.isRecording());

        // 3. Hold past threshold -> StartHold, release -> StopAndSubmit.
        QCOMPARE(sm.onTriggerDown(5000), TriggerAction::None);
        QCOMPARE(sm.onTick(5200), TriggerAction::StartHold);
        QVERIFY(sm.isRecording());
        QVERIFY(!sm.isLocked());
        QCOMPARE(sm.onTriggerUp(6500), TriggerAction::StopAndSubmit);

        // 4. Combo key (e.g. RightAlt + C) taints hold and never triggers.
        QCOMPARE(sm.onTriggerDown(8000), TriggerAction::None);
        QCOMPARE(sm.onOtherKeyDown(8050), TriggerAction::None);
        QCOMPARE(sm.onTick(8300), TriggerAction::None);
        QCOMPARE(sm.onTriggerUp(8400), TriggerAction::None);
        QVERIFY(!sm.isRecording());

        // 5. Escape cancels active recording immediately.
        QCOMPARE(sm.onCustomHotkey(9000), TriggerAction::StartLocked);
        QCOMPARE(sm.onEscape(), TriggerAction::Cancel);
        QVERIFY(!sm.isRecording());
    }

    void voiceCommandEngineParsesLocalIntentsAiJsonAndSafeExec()
    {
        // Default zero-polyphone wake-word detection.
        std::string rem;
        QVERIFY(stripWakeWord("小助手，帮我导出一下日志", rem));
        QCOMPARE(rem, std::string("帮我导出一下日志"));
        QVERIFY(stripWakeWord("嘿小助手 打开微信", rem));
        QCOMPARE(rem, std::string("打开微信"));
        QVERIFY(stripWakeWord("嘿助手，音量调到 50", rem));
        QCOMPARE(rem, std::string("音量调到 50"));
        QVERIFY(stripWakeWord("Hey WinShun, dark mode", rem));
        QCOMPARE(rem, std::string("dark mode"));
        QVERIFY(!stripWakeWord("小助手", rem)); // bare name alone must not steal dictation
        QVERIFY(!stripWakeWord("帮我把声音调大点", rem)); // normal chat sentence must not wake

        // User-customized wake words override defaults cleanly.
        QVERIFY(stripWakeWord("贾维斯，关闭自动更新", rem, "贾维斯, 小管家"));
        QCOMPARE(rem, std::string("关闭自动更新"));
        QVERIFY(stripWakeWord("嘿小管家 打开截图设置", rem, "贾维斯、小管家"));
        QCOMPARE(rem, std::string("打开截图设置"));
        QVERIFY(!stripWakeWord("小助手，打开微信", rem, "贾维斯"));
        QVERIFY(!stripWakeWord("贾维斯，打开微信", rem, "")); // empty disables wake words
        const auto customWakeCmd = parseLocalVoiceCommand("贾维斯，关闭自动更新", "贾维斯");
        QCOMPARE(customWakeCmd.kind, VoiceIntentKind::ToggleSetting);
        QCOMPARE(customWakeCmd.arg, std::string("Update/Automatic"));
        QVERIFY(!customWakeCmd.boolValue);

        // Spoken Chinese & Arabic percent parsing.
        QCOMPARE(parseSpokenPercent("音量调到百分之五十").value_or(-1), 50);
        QCOMPARE(parseSpokenPercent("声音设为三十五").value_or(-1), 35);
        QCOMPARE(parseSpokenPercent("volume 80%").value_or(-1), 80);
        QCOMPARE(parseSpokenPercent("音量拉满").value_or(-1), 100);
        QCOMPARE(parseSpokenPercent("声音调一半").value_or(-1), 50);

        // Stage 1 local intents (< 1 ms, offline).
        QCOMPARE(parseLocalVoiceCommand("程序好像有 bug，你帮我导出下日志吧").kind, VoiceIntentKind::ExportDiagnostics);
        QCOMPARE(parseLocalVoiceCommand("导出诊断包").kind, VoiceIntentKind::ExportDiagnostics);

        const auto volSet = parseLocalVoiceCommand("帮我把音量调到百分之六十");
        QCOMPARE(volSet.kind, VoiceIntentKind::VolumeSet);
        QCOMPARE(volSet.intValue, 60);

        const auto volUp = parseLocalVoiceCommand("声音大一点");
        QCOMPARE(volUp.kind, VoiceIntentKind::VolumeStep);
        QCOMPARE(volUp.intValue, 10);

        const auto volDown = parseLocalVoiceCommand("音量减 15");
        QCOMPARE(volDown.kind, VoiceIntentKind::VolumeStep);
        QCOMPARE(volDown.intValue, -15);

        const auto mute = parseLocalVoiceCommand("帮我静音一下");
        QCOMPARE(mute.kind, VoiceIntentKind::VolumeMute);
        QVERIFY(mute.boolValue);

        const auto unmute = parseLocalVoiceCommand("取消静音");
        QCOMPARE(unmute.kind, VoiceIntentKind::VolumeMute);
        QVERIFY(!unmute.boolValue);

        QCOMPARE(parseLocalVoiceCommand("下一首").arg, std::string("next"));
        QCOMPARE(parseLocalVoiceCommand("暂停播放").arg, std::string("play_pause"));

        const auto dark = parseLocalVoiceCommand("切换深色模式");
        QCOMPARE(dark.kind, VoiceIntentKind::ThemeDark);
        QVERIFY(dark.boolValue);

        const auto ext = parseLocalVoiceCommand("显示文件扩展名");
        QCOMPARE(ext.kind, VoiceIntentKind::FileExtensions);
        QVERIFY(ext.boolValue);

        const auto hid = parseLocalVoiceCommand("不显示隐藏文件");
        QCOMPARE(hid.kind, VoiceIntentKind::HiddenFiles);
        QVERIFY(!hid.boolValue);

        const auto bt = parseLocalVoiceCommand("关闭蓝牙");
        QCOMPARE(bt.kind, VoiceIntentKind::SystemSwitch);
        QCOMPARE(bt.arg, std::string("bluetooth"));
        QVERIFY(bt.hasBool && !bt.boolValue);

        QCOMPARE(parseLocalVoiceCommand("锁屏").kind, VoiceIntentKind::LockScreen);

        // Dangerous power commands ALWAYS route to WinShun's launcher confirmation row.
        const auto shut = parseLocalVoiceCommand("关机");
        QCOMPARE(shut.kind, VoiceIntentKind::SearchLauncher);
        QCOMPARE(shut.arg, std::string("关机"));

        QCOMPARE(parseLocalVoiceCommand("截个图").arg, std::string("start"));
        QCOMPARE(parseLocalVoiceCommand("识别屏幕文字").arg, std::string("ocr"));
        QCOMPARE(parseLocalVoiceCommand("帮我翻译 hello world").arg, std::string("hello world"));
        const auto baiduWeb = parseLocalVoiceCommand("百度一下 Win顺 插件");
        QCOMPARE(baiduWeb.kind, VoiceIntentKind::WebSearch);
        QCOMPARE(baiduWeb.site, std::string("百度"));
        QCOMPARE(baiduWeb.arg, std::string("Win顺 插件"));

        // Default web search leaves site empty (follows top engine in Web Search settings).
        const auto defaultWeb = parseLocalVoiceCommand("网页搜索 今天天气");
        QCOMPARE(defaultWeb.kind, VoiceIntentKind::WebSearch);
        QVERIFY(defaultWeb.site.empty());
        QCOMPARE(defaultWeb.arg, std::string("今天天气"));

        // Site-targeted web searches (including smartSpacing "B 站", prepositions, English & custom sites).
        const auto biliWeb = parseLocalVoiceCommand("B站搜索黑神话");
        QCOMPARE(biliWeb.kind, VoiceIntentKind::WebSearch);
        QCOMPARE(biliWeb.site, std::string("B站"));
        QCOMPARE(biliWeb.arg, std::string("黑神话"));

        const auto biliSpaced = parseLocalVoiceCommand("B 站搜一下原神攻略");
        QCOMPARE(biliSpaced.kind, VoiceIntentKind::WebSearch);
        QCOMPARE(biliSpaced.site, std::string("B 站"));
        QCOMPARE(biliSpaced.arg, std::string("原神攻略"));

        const auto zhihuWeb = parseLocalVoiceCommand("用知乎搜一下笔记本推荐");
        QCOMPARE(zhihuWeb.kind, VoiceIntentKind::WebSearch);
        QCOMPARE(zhihuWeb.site, std::string("知乎"));
        QCOMPARE(zhihuWeb.arg, std::string("笔记本推荐"));

        const auto ghWeb = parseLocalVoiceCommand("在 GitHub 上搜索 WinShun");
        QCOMPARE(ghWeb.kind, VoiceIntentKind::WebSearch);
        QCOMPARE(ghWeb.site, std::string("GitHub"));
        QCOMPARE(ghWeb.arg, std::string("WinShun"));

        const auto customSiteWeb = parseLocalVoiceCommand("去掘金搜 Qt6");
        QCOMPARE(customSiteWeb.kind, VoiceIntentKind::WebSearch);
        QCOMPARE(customSiteWeb.site, std::string("掘金"));
        QCOMPARE(customSiteWeb.arg, std::string("Qt6"));

        const auto googleWeb = parseLocalVoiceCommand("谷歌搜索 Qt6");
        QCOMPARE(googleWeb.kind, VoiceIntentKind::WebSearch);
        QCOMPARE(googleWeb.site, std::string("谷歌"));
        QCOMPARE(googleWeb.arg, std::string("Qt6"));

        const auto bingWeb = parseLocalVoiceCommand("必应搜索 天气");
        QCOMPARE(bingWeb.kind, VoiceIntentKind::WebSearch);
        QCOMPARE(bingWeb.site, std::string("必应"));
        QCOMPARE(bingWeb.arg, std::string("天气"));

        const auto enSiteWeb = parseLocalVoiceCommand("github search WinShun");
        QCOMPARE(enSiteWeb.kind, VoiceIntentKind::WebSearch);
        QCOMPARE(enSiteWeb.site, std::string("github"));
        QCOMPARE(enSiteWeb.arg, std::string("WinShun"));

        // Local file/content phrases must NOT be misrouted as site web searches.
        const auto search = parseLocalVoiceCommand("帮我搜一下昨天的合同");
        QCOMPARE(search.kind, VoiceIntentKind::SearchLauncher);
        QCOMPARE(search.arg, std::string("昨天的合同"));
        QVERIFY(parseLocalVoiceCommand("在桌面搜索合同").kind != VoiceIntentKind::WebSearch);
        QVERIFY(parseLocalVoiceCommand("把昨天的合同搜出来").kind != VoiceIntentKind::WebSearch);

        const auto openApp = parseLocalVoiceCommand("打开微信");
        QCOMPARE(openApp.kind, VoiceIntentKind::OpenApp);
        QCOMPARE(openApp.arg, std::string("微信"));

        const auto openSite = parseLocalVoiceCommand("打开 B 站");
        QCOMPARE(openSite.kind, VoiceIntentKind::OpenApp);
        QCOMPARE(openSite.arg, std::string("B 站"));

        const auto closeApp = parseLocalVoiceCommand("关闭记事本");
        QCOMPARE(closeApp.kind, VoiceIntentKind::CloseApp);
        QCOMPARE(closeApp.arg, std::string("记事本"));

        QCOMPARE(parseLocalVoiceCommand("打开插件设置").arg, std::string("plugins"));
        QCOMPARE(parseLocalVoiceCommand("打开语音设置").arg, std::string("plugin/winshun.mic-feedback"));
        QCOMPARE(parseLocalVoiceCommand("打开截图设置").arg, std::string("plugin/winshun.capture"));
        QCOMPARE(parseLocalVoiceCommand("打开本地模型设置").arg, std::string("plugin/winshun.localmodel"));
        QCOMPARE(parseLocalVoiceCommand("打开开机启动设置").arg, std::string("option/Launcher/Autostart"));
        QCOMPARE(parseLocalVoiceCommand("打开自动更新设置").arg, std::string("option/Update/Automatic"));
        QCOMPARE(parseLocalVoiceCommand("打开快捷键设置").arg, std::string("option/Launcher/Hotkey"));
        QCOMPARE(parseLocalVoiceCommand("打开双击设置").arg, std::string("option/Launcher/DoubleCtrl"));
        QCOMPARE(parseLocalVoiceCommand("打开圆角设置").arg, std::string("option/Appearance/Corners"));
        QCOMPARE(parseLocalVoiceCommand("打开任务栏设置").arg, std::string("option/Taskbar/SearchBox"));
        QCOMPARE(parseLocalVoiceCommand("打开索引范围设置").arg, std::string("option/Index/Scope"));
        QCOMPARE(parseLocalVoiceCommand("打开排除文件夹设置").arg, std::string("option/Index/ExcludedPaths"));
        QCOMPARE(parseLocalVoiceCommand("打开空格预览设置").arg, std::string("option/Launcher/SpacePreview"));
        QCOMPARE(parseLocalVoiceCommand("打开字母直达设置").arg, std::string("option/Results/LetterJump"));
        QCOMPARE(parseLocalVoiceCommand("打开文件内容搜索").arg, std::string("option/Content/Enabled"));
        QCOMPARE(parseLocalVoiceCommand("打开运行状况").arg, std::string("health"));
        QCOMPARE(parseLocalVoiceCommand("打开语音历史").arg, std::string("mic "));
        QCOMPARE(parseLocalVoiceCommand("打开数据备份设置").arg, std::string("search:数据备份"));
        QCOMPARE(parseLocalVoiceCommand("打开剪贴板").kind, VoiceIntentKind::ShowClipboard);
        QCOMPARE(parseLocalVoiceCommand("打开剪贴板历史").kind, VoiceIntentKind::ShowClipboard);
        const auto contentSearch = parseLocalVoiceCommand("搜文件里的字 合同金额");
        QCOMPARE(contentSearch.kind, VoiceIntentKind::SearchLauncher);
        QCOMPARE(contentSearch.arg, std::string("合同金额"));
        QVERIFY(contentSearch.boolValue);

        // Microphone mute & WinShun direct feature/plugin toggles.
        const auto micOff = parseLocalVoiceCommand("闭麦");
        QCOMPARE(micOff.kind, VoiceIntentKind::MicMute);
        QVERIFY(micOff.boolValue);
        const auto micOn = parseLocalVoiceCommand("开麦");
        QCOMPARE(micOn.kind, VoiceIntentKind::MicMute);
        QVERIFY(!micOn.boolValue);

        const auto autoOn = parseLocalVoiceCommand("开启开机启动");
        QCOMPARE(autoOn.kind, VoiceIntentKind::ToggleSetting);
        QCOMPARE(autoOn.arg, std::string("Launcher/Autostart"));
        QVERIFY(autoOn.boolValue);

        const auto updOff = parseLocalVoiceCommand("关闭自动更新");
        QCOMPARE(updOff.kind, VoiceIntentKind::ToggleSetting);
        QCOMPARE(updOff.arg, std::string("Update/Automatic"));
        QVERIFY(!updOff.boolValue);

        const auto fzOn = parseLocalVoiceCommand("开启模糊匹配");
        QCOMPARE(fzOn.kind, VoiceIntentKind::ToggleSetting);
        QCOMPARE(fzOn.arg, std::string("Results/FuzzyMode=on"));

        const auto fzOff = parseLocalVoiceCommand("关闭模糊匹配");
        QCOMPARE(fzOff.kind, VoiceIntentKind::ToggleSetting);
        QCOMPARE(fzOff.arg, std::string("Results/FuzzyMode=off"));

        const auto sqCorners = parseLocalVoiceCommand("关闭圆角");
        QCOMPARE(sqCorners.kind, VoiceIntentKind::ToggleSetting);
        QCOMPARE(sqCorners.arg, std::string("Appearance/Corners=square"));

        const auto liquid = parseLocalVoiceCommand("切换液态玻璃风格");
        QCOMPARE(liquid.kind, VoiceIntentKind::ToggleSetting);
        QCOMPARE(liquid.arg, std::string("Appearance/UiStyle=liquid"));

        const auto clipOff = parseLocalVoiceCommand("关闭剪贴板历史");
        QCOMPARE(clipOff.kind, VoiceIntentKind::ToggleSetting);
        QCOMPARE(clipOff.arg, std::string("Clipboard/Enabled"));
        QVERIFY(!clipOff.boolValue);

        const auto gestOn = parseLocalVoiceCommand("开启鼠标手势");
        QCOMPARE(gestOn.kind, VoiceIntentKind::TogglePlugin);
        QCOMPARE(gestOn.arg, std::string("winshun.gestures"));
        QVERIFY(gestOn.boolValue);

        const auto capOff = parseLocalVoiceCommand("关闭截图插件");
        QCOMPARE(capOff.kind, VoiceIntentKind::TogglePlugin);
        QCOMPARE(capOff.arg, std::string("winshun.capture"));
        QVERIFY(!capOff.boolValue);

        // Stage 2 LLM JSON parser enforces strict whitelist and strips <think> blocks.
        const auto aiDiag = parseAiVoiceCommandJson("<think>user hit a crash</think>{\"action\":\"export_diagnostics\"}");
        QCOMPARE(aiDiag.kind, VoiceIntentKind::ExportDiagnostics);
        const auto aiToggle = parseAiVoiceCommandJson("{\"action\":\"toggle_setting\",\"arg\":\"Launcher/SpacePreview\",\"on\":true}");
        QCOMPARE(aiToggle.kind, VoiceIntentKind::ToggleSetting);
        QCOMPARE(aiToggle.arg, std::string("Launcher/SpacePreview"));
        const auto aiSiteWeb = parseAiVoiceCommandJson("{\"action\":\"web_search\",\"site\":\"B站\",\"arg\":\"显卡评测\"}");
        QCOMPARE(aiSiteWeb.kind, VoiceIntentKind::WebSearch);
        QCOMPARE(aiSiteWeb.site, std::string("B站"));
        QCOMPARE(aiSiteWeb.arg, std::string("显卡评测"));
        const auto aiUnsafe = parseAiVoiceCommandJson("{\"action\":\"run_shell\",\"arg\":\"rm -rf /\"}");
        QCOMPARE(aiUnsafe.kind, VoiceIntentKind::None);

        // Safe execution through mock host bridge.
        std::string lastTool;
        winshun::Json lastArgs;
        VoiceHostBridge mockHost;
        mockHost.callTool = [&](const std::string& name, winshun::Json args) -> winshun::Json {
            lastTool = name;
            lastArgs = std::move(args);
            return winshun::Json::Object {{"ok", true}, {"state", "ok"}, {"title", "自动检查更新"}, {"name", "鼠标手势"}};
        };

        const auto diagRes = executeVoiceCommand({VoiceIntentKind::ExportDiagnostics}, mockHost, true);
        QVERIFY(diagRes.ok);
        QCOMPARE(lastTool, std::string("export_diagnostics"));

        const auto setRes = executeVoiceCommand(updOff, mockHost, true);
        QVERIFY(setRes.ok);
        QCOMPARE(lastTool, std::string("set_setting"));
        QCOMPARE(lastArgs["key"].toString(), std::string("Update/Automatic"));
        QCOMPARE(lastArgs["value"].toBool(), false);

        const auto fzRes = executeVoiceCommand(fzOn, mockHost, true);
        QVERIFY(fzRes.ok);
        QCOMPARE(lastTool, std::string("set_setting"));
        QCOMPARE(lastArgs["key"].toString(), std::string("Results/FuzzyMode"));
        QCOMPARE(lastArgs["value"].toString(), std::string("on"));

        const auto plugRes = executeVoiceCommand(gestOn, mockHost, true);
        QVERIFY(plugRes.ok);
        QCOMPARE(lastTool, std::string("toggle_plugin"));
        QCOMPARE(lastArgs["id"].toString(), std::string("winshun.gestures"));
        QCOMPARE(lastArgs["enabled"].toBool(), true);

        const auto clipRes = executeVoiceCommand({VoiceIntentKind::ShowClipboard}, mockHost, true);
        QVERIFY(clipRes.ok);
        QCOMPARE(lastTool, std::string("show_clipboard"));

        const auto contentRes = executeVoiceCommand(contentSearch, mockHost, true);
        QVERIFY(contentRes.ok);
        QCOMPARE(lastTool, std::string("show_launcher"));
        QCOMPARE(lastArgs["text"].toString(), std::string("合同金额"));
        QCOMPARE(lastArgs["scope"].toString(), std::string("content"));

        const auto dynSetRes = executeVoiceCommand({VoiceIntentKind::OpenSettings, "search:数据备份"}, mockHost, true);
        QVERIFY(dynSetRes.ok);
        QCOMPARE(lastTool, std::string("open_settings"));
        QCOMPARE(lastArgs["row"].toString(), std::string("数据备份"));

        const auto killRes = executeVoiceCommand({VoiceIntentKind::CloseApp, "微信"}, mockHost, true);
        QVERIFY(killRes.ok);
        QCOMPARE(lastTool, std::string("show_launcher"));
        QCOMPARE(lastArgs["text"].toString(), std::string("kill 微信"));

        const auto shotRes = executeVoiceCommand({VoiceIntentKind::Screenshot, "ocr"}, mockHost, true);
        QVERIFY(shotRes.ok);
        QCOMPARE(lastTool, std::string("screenshot"));
        QCOMPARE(lastArgs["item"].toString(), std::string("ocr"));

        // Site-targeted web search passes both site & text and handles unknown_site cleanly.
        VoiceHostBridge webHost;
        webHost.callTool = [&](const std::string& name, winshun::Json args) -> winshun::Json {
            lastTool = name;
            lastArgs = std::move(args);
            if (name == "web_search" && lastArgs["site"].toString() == "未知小站")
                return winshun::Json::Object {{"ok", false}, {"state", "unknown_site"}, {"site", "未知小站"}};
            return winshun::Json::Object {{"ok", true}, {"siteName", "哔哩哔哩"}};
        };
        const auto biliExec = executeVoiceCommand(biliWeb, webHost, true);
        QVERIFY(biliExec.ok);
        QCOMPARE(lastTool, std::string("web_search"));
        QCOMPARE(lastArgs["site"].toString(), std::string("B站"));
        QCOMPARE(lastArgs["text"].toString(), std::string("黑神话"));
        QVERIFY(biliExec.summary.find("哔哩哔哩") != std::string::npos);

        const auto unkExec = executeVoiceCommand({VoiceIntentKind::WebSearch, "测试", 0, false, false, "未知小站"}, webHost, true);
        QVERIFY(!unkExec.ok && unkExec.isError);
        QCOMPARE(lastTool, std::string("web_search"));
        QVERIFY(unkExec.summary.find("未知小站") != std::string::npos);

        // OpenApp calls host open_target first (portable apps, aliases, favorites, websites)
        // and falls back to show_launcher on ambiguous matches without guessing.
        std::vector<std::string> openCalls;
        VoiceHostBridge openHost;
        openHost.callTool = [&](const std::string& name, winshun::Json args) -> winshun::Json {
            openCalls.push_back(name);
            lastTool = name;
            lastArgs = std::move(args);
            if (name == "open_target") {
                const std::string q = lastArgs["query"].toString();
                if (q == "微信")
                    return winshun::Json::Object {{"ok", true}, {"state", "opened"}, {"kind", "app"}, {"name", "微信"}};
                if (q == "B 站")
                    return winshun::Json::Object {{"ok", true}, {"state", "opened"}, {"kind", "web"}, {"name", "哔哩哔哩"}};
                if (q == "浏览器")
                    return winshun::Json::Object {{"ok", true}, {"state", "opened"}, {"kind", "browser"}, {"name", "Cent Browser"}};
                if (q == "重名工具")
                    return winshun::Json::Object {{"ok", false}, {"state", "ambiguous"}};
            }
            return winshun::Json::Object {{"ok", true}};
        };
        const auto wxRes = executeVoiceCommand(openApp, openHost, true);
        QVERIFY(wxRes.ok);
        QCOMPARE(lastTool, std::string("open_target"));
        QCOMPARE(wxRes.summary, std::string("已打开 微信"));

        const auto browserCmd = parseLocalVoiceCommand("打开浏览器");
        QCOMPARE(browserCmd.kind, VoiceIntentKind::OpenApp);
        QCOMPARE(browserCmd.arg, std::string("浏览器"));
        const auto browserRes = executeVoiceCommand(browserCmd, openHost, true);
        QVERIFY(browserRes.ok);
        QCOMPARE(lastTool, std::string("open_target"));
        QCOMPARE(browserRes.summary, std::string("已打开 Cent Browser"));

        // Windows default browser probe resolves an existing registered https/http browser executable.
        const DefaultBrowserInfo winBrowser = resolveWindowsDefaultBrowser();
        QVERIFY(!winBrowser.executable.empty());
        QVERIFY(!winBrowser.displayName.empty());

        const auto siteRes = executeVoiceCommand(openSite, openHost, true);
        QVERIFY(siteRes.ok);
        QCOMPARE(lastTool, std::string("open_target"));
        QCOMPARE(siteRes.summary, std::string("已打开 哔哩哔哩"));

        openCalls.clear();
        const auto ambRes = executeVoiceCommand({VoiceIntentKind::OpenApp, "重名工具"}, openHost, true);
        QVERIFY(ambRes.ok);
        QCOMPARE(openCalls.size(), std::size_t(2));
        QCOMPARE(openCalls[0], std::string("open_target"));
        QCOMPARE(openCalls[1], std::string("show_launcher"));
        QCOMPARE(lastArgs["text"].toString(), std::string("重名工具"));
    }

    void voiceHostMatchCoversPortableAppsFavoritesAndWebsites()
    {
        using namespace ws;
        using namespace ws::voicematch;

        // Normalization removes CJK-Latin spaces from smartSpacing while preserving Latin word spaces.
        QCOMPARE(normalizeVoiceTarget(u" B 站！ "), u"b站"_s);
        QCOMPARE(normalizeVoiceTarget(u"Win 顺"), u"win顺"_s);
        QCOMPARE(normalizeVoiceTarget(u"VS Code"), u"vs code"_s);

        // Portable apps (e.g. WeChat surviving an OS reinstall without Start Menu / registry entry)
        // + user-aliased portable app + helper app that should NOT hijack "打开B站".
        AppList apps;
        AppInfo portableWeChat = programApp(u"D:\\Portable\\WeChat\\WeChat.exe"_s);
        apps.push_back(portableWeChat);

        AppInfo portableTool = programApp(u"D:\\Portable\\FastCopy\\FastCopy.exe"_s);
        portableTool.giveName(u"极速复制"_s);
        apps.push_back(portableTool);

        AppInfo biliHelper = programApp(u"D:\\Apps\\B站直播姬\\B站直播姬.exe"_s);
        apps.push_back(biliHelper);

        // Favorites: folder, web link, and a shell command (shell command must NOT auto-execute).
        FavoriteList favs;
        Favorite workDir;
        workDir.kind = Favorite::Kind::Folder;
        workDir.path = u"D:\\工作文档"_s;
        workDir.name = u"工作文档"_s;
        workDir.keyword = u"gz"_s;
        favs.append(workDir);

        Favorite oaSite = addressFavorite(u"https://oa.example.com/"_s, u"公司OA"_s);
        favs.append(oaSite);

        Favorite dangerousCmd;
        dangerousCmd.kind = Favorite::Kind::Command;
        dangerousCmd.path = u"winshun-cmd:clean"_s;
        dangerousCmd.name = u"清理脚本"_s;
        dangerousCmd.command = u"cmd.exe /c del /q temp"_s;
        favs.append(dangerousCmd);

        // WebShortcuts: default list with Bing moved to #1 + a user-added custom site "掘金".
        WebShortcuts sites = defaultWebShortcuts();
        std::ranges::rotate(sites, sites.begin() + 1); // Bing becomes #1 default engine
        sites.append(WebShortcut {u"jj"_s, u"掘金"_s, u"https://juejin.cn/search?query=%s"_s, u"https://juejin.cn/"_s});

        // 1. Portable WeChat opens directly by spoken "微信" via built-in apps.txt aliases.
        const LaunchTarget wx = resolveLaunchTarget(u"微信", apps, favs, sites);
        QCOMPARE(wx.status, LaunchTarget::Status::Matched);
        QCOMPARE(wx.kind, LaunchTarget::Kind::App);
        QCOMPARE(wx.target, portableWeChat.launchPath());

        // 2. Portable tool opens by user-given alias AND by original program name.
        const LaunchTarget fcAlias = resolveLaunchTarget(u"极速复制", apps, favs, sites);
        QCOMPARE(fcAlias.status, LaunchTarget::Status::Matched);
        QCOMPARE(fcAlias.target, portableTool.launchPath());
        const LaunchTarget fcOrig = resolveLaunchTarget(u"FastCopy", apps, favs, sites);
        QCOMPARE(fcOrig.status, LaunchTarget::Status::Matched);
        QCOMPARE(fcOrig.target, portableTool.launchPath());

        // 3. Favorites: folder by name or keyword, web bookmark with smartSpacing, shell cmd blocked.
        const LaunchTarget folderHit = resolveLaunchTarget(u"工作文档", apps, favs, sites);
        QCOMPARE(folderHit.status, LaunchTarget::Status::Matched);
        QCOMPARE(folderHit.kind, LaunchTarget::Kind::FavoriteFolder);
        QCOMPARE(folderHit.target, u"D:\\工作文档"_s);
        const LaunchTarget folderKw = resolveLaunchTarget(u"gz", apps, favs, sites);
        QCOMPARE(folderKw.status, LaunchTarget::Status::Matched);
        QCOMPARE(folderKw.target, u"D:\\工作文档"_s);

        const LaunchTarget oaHit = resolveLaunchTarget(u"公司 OA", apps, favs, sites);
        QCOMPARE(oaHit.status, LaunchTarget::Status::Matched);
        QCOMPARE(oaHit.kind, LaunchTarget::Kind::WebPage);
        QCOMPARE(oaHit.target, u"https://oa.example.com/"_s);

        const LaunchTarget cmdBlocked = resolveLaunchTarget(u"清理脚本", apps, favs, sites);
        QCOMPARE(cmdBlocked.status, LaunchTarget::Status::NotFound);

        // 4. Open website by spoken alias ("B 站" -> Bilibili home, NOT hijacked by "B站直播姬")
        //    and custom user site ("掘金"), while exact "B站直播姬" still launches the app.
        const LaunchTarget openBili = resolveLaunchTarget(u"B 站", apps, favs, sites);
        QCOMPARE(openBili.status, LaunchTarget::Status::Matched);
        QCOMPARE(openBili.kind, LaunchTarget::Kind::WebPage);
        QCOMPARE(openBili.target, u"https://www.bilibili.com/"_s);
        QCOMPARE(openBili.displayName, u"哔哩哔哩"_s);

        const LaunchTarget openLive = resolveLaunchTarget(u"B站直播姬", apps, favs, sites);
        QCOMPARE(openLive.status, LaunchTarget::Status::Matched);
        QCOMPARE(openLive.kind, LaunchTarget::Kind::App);
        QCOMPARE(openLive.target, biliHelper.launchPath());

        const LaunchTarget openCustom = resolveLaunchTarget(u"掘金", apps, favs, sites);
        QCOMPARE(openCustom.status, LaunchTarget::Status::Matched);
        QCOMPARE(openCustom.kind, LaunchTarget::Kind::WebPage);
        QCOMPARE(openCustom.target, u"https://juejin.cn/"_s);

        // 5. Web search respects #1 default engine (Bing), site alias ("B 站"), custom site ("掘金"),
        //    major engine fallback ("谷歌" never silently opens Baidu), unknown site & disabled plugin.
        const WebSearchResolution defSearch = resolveWebSearch(sites, {}, u"今天天气");
        QCOMPARE(defSearch.status, WebSearchResolution::Status::Ok);
        QCOMPARE(defSearch.siteName, u"必应"_s);
        QVERIFY(defSearch.url.startsWith(u"https://www.bing.com/search?q="_s));

        const WebSearchResolution biliSearch = resolveWebSearch(sites, u"B 站", u"黑神话");
        QCOMPARE(biliSearch.status, WebSearchResolution::Status::Ok);
        QCOMPARE(biliSearch.siteName, u"哔哩哔哩"_s);
        QVERIFY(biliSearch.url.startsWith(u"https://search.bilibili.com/all?keyword="_s));

        const WebSearchResolution customSearch = resolveWebSearch(sites, u"掘金", u"Qt6");
        QCOMPARE(customSearch.status, WebSearchResolution::Status::Ok);
        QCOMPARE(customSearch.siteName, u"掘金"_s);
        QCOMPARE(customSearch.url, u"https://juejin.cn/search?query=Qt6"_s);

        const WebSearchResolution googleSearch = resolveWebSearch(sites, u"谷歌", u"Qt6");
        QCOMPARE(googleSearch.status, WebSearchResolution::Status::Ok);
        QCOMPARE(googleSearch.siteName, u"Google"_s);
        QCOMPARE(googleSearch.url, u"https://www.google.com/search?q=Qt6"_s);

        const WebSearchResolution unknownSearch = resolveWebSearch(sites, u"不存在的站点", u"测试");
        QCOMPARE(unknownSearch.status, WebSearchResolution::Status::UnknownSite);

        const WebSearchResolution disabledSearch = resolveWebSearch({}, u"B站", u"测试");
        QCOMPARE(disabledSearch.status, WebSearchResolution::Status::NoShortcuts);

        // 5b. Direct URL (even without scheme, e.g. from OCR / selection toolbar) opens
        //     directly even when Web Search shortcuts are empty (regression vs selectedWordsUrl).
        const WebSearchResolution bareUrlNoShortcuts = resolveWebSearch({}, {}, u"BG4JTS.github.io/ohmy-tab");
        QCOMPARE(bareUrlNoShortcuts.status, WebSearchResolution::Status::Ok);
        QCOMPARE(bareUrlNoShortcuts.url, u"https://BG4JTS.github.io/ohmy-tab"_s);
        const QString download = u"https://example.com/download?token="_s + QString(1200, u'a') + u"&file=2"_s;
        QCOMPARE(resolveWebSearch({}, {}, download).url, download);
        const QString selected = u"https://github.com/keepassxreboot/keepassxc/releases"_s;
        QCOMPARE(resolveWebSearch({}, {}, selected).url, selected);
        QCOMPARE(resolveWebSearch(sites, {}, download.left(256), true).url, sites.first().searchUrl(download.left(256)));
        // Only search terms are shortened. A URL prefix followed by prose is still a search.
        QCOMPARE(resolveWebSearch(sites, {}, download + u" notes"_s).url, sites.first().searchUrl(download.left(1000)));
        QCOMPARE(resolveWebSearch(sites, u"掘金", download).url, sites.last().searchUrl(download.left(1000)));

        // 5c. Generic "浏览器" / "默认浏览器" / "browser" resolves to user's default browser
        //     (never hardcoded to Edge), while an explicit favorite named "浏览器" still wins,
        //     "Edge" still matches Edge, and "百分浏览器" matches Cent Browser via apps.txt.
        for (const QString& spokenBrowser : {u"浏览器"_s, u"默认浏览器"_s, u"网页浏览器"_s, u"browser"_s, u"default browser"_s}) {
            const LaunchTarget br = resolveLaunchTarget(spokenBrowser, apps, favs, sites);
            QCOMPARE(br.status, LaunchTarget::Status::Matched);
            QCOMPARE(br.kind, LaunchTarget::Kind::DefaultBrowser);
            QVERIFY(br.target.isEmpty());
        }

        FavoriteList browserFavs = favs;
        Favorite customBrowserFav;
        customBrowserFav.kind = Favorite::Kind::App;
        customBrowserFav.path = u"D:\\Portable\\MyBrowser\\browser.exe"_s;
        customBrowserFav.name = u"浏览器"_s;
        browserFavs.append(customBrowserFav);
        const LaunchTarget favBrowserHit = resolveLaunchTarget(u"浏览器", apps, browserFavs, sites);
        QCOMPARE(favBrowserHit.status, LaunchTarget::Status::Matched);
        QCOMPARE(favBrowserHit.kind, LaunchTarget::Kind::FavoriteApp);
        QCOMPARE(favBrowserHit.target, customBrowserFav.path);

        AppList browserApps;
        AppInfo cent = programApp(u"D:\\Program Files\\CentBrowser\\Application\\chrome.exe"_s);
        AppInfo edge = programApp(u"C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe"_s);
        browserApps.push_back(cent);
        browserApps.push_back(edge);
        const LaunchTarget centHit = resolveLaunchTarget(u"百分浏览器", browserApps, {}, {});
        QCOMPARE(centHit.status, LaunchTarget::Status::Matched);
        QCOMPARE(centHit.target, cent.launchPath());
        const LaunchTarget edgeHit = resolveLaunchTarget(u"Edge", browserApps, {}, {});
        QCOMPARE(edgeHit.status, LaunchTarget::Status::Matched);
        QCOMPARE(edgeHit.target, edge.launchPath());

        // 6. Ambiguous tie between two identically named apps returns Ambiguous until history picks one.
        AppList dupApps;
        AppInfo dup1 = programApp(u"D:\\A\\MyTool.exe"_s);
        AppInfo dup2 = programApp(u"E:\\B\\MyTool.exe"_s);
        dupApps.push_back(dup1);
        dupApps.push_back(dup2);
        QCOMPARE(resolveLaunchTarget(u"MyTool", dupApps, {}, {}).status, LaunchTarget::Status::Ambiguous);
        const LaunchTarget resolvedByHistory = resolveLaunchTarget(u"MyTool", dupApps, {}, {}, {dup2.launchPath()});
        QCOMPARE(resolvedByHistory.status, LaunchTarget::Status::Matched);
        QCOMPARE(resolvedByHistory.target, dup2.launchPath());
    }

    void historyStorePersistsInChinesePathAndFilters()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const std::filesystem::path dir = std::filesystem::path(temp.path().toStdWString()) / L"中文目录测试";
        const std::filesystem::path file = dir / L"history.jsonl";

        HistoryStore store(file);
        const auto e1 = store.add("测试一下嗯语音输入", "测试一下语音输入。", true, 2400, "本地 SenseVoice");
        const auto e2 = store.add("hello world", "hello world", false, 1200, "Groq Whisper");
        QCOMPARE(store.count(), std::size_t(2));

        // Reload in a fresh instance from the same Chinese path.
        HistoryStore reloaded(file);
        reloaded.load();
        QCOMPARE(reloaded.count(), std::size_t(2));
        const auto filtered = reloaded.recent(10, "HELLO");
        QCOMPARE(filtered.size(), std::size_t(1));
        QCOMPARE(filtered[0].id, e2.id);

        QVERIFY(reloaded.updatePolished(e2.id, "Hello, world!"));
        QVERIFY(reloaded.remove(e1.id));
        QCOMPARE(reloaded.count(), std::size_t(1));
        QCOMPARE(reloaded.recent(10)[0].finalText, std::string("Hello, world!"));
    }

    void overlayPlacementClampsAndScales()
    {
        const RECT work {0, 0, 1920, 1040};
        const SIZE pill {240, 36};
        const POINT at100 = overlayPosition(work, pill, 18, 1.0f);
        QCOMPARE(at100.x, (1920 - 240) / 2);
        QCOMPARE(at100.y, 1040 - 36 - 18);

        const SIZE pill150 {360, 54};
        const POINT at150 = overlayPosition(work, pill150, 20, 1.5f);
        QCOMPARE(at150.x, (1920 - 360) / 2);
        QCOMPARE(at150.y, 1040 - 54 - 30);

        const RECT tiny {100, 200, 220, 230};
        const POINT clamped = overlayPosition(tiny, pill, 40, 1.0f);
        QCOMPARE(clamped.x, 100);
        QCOMPARE(clamped.y, 200);

        QCOMPARE(argbOf("#4CC2FF"), 0xFF4CC2FFu);
        QCOMPARE(argbOf("#80112233"), 0x80112233u);
        QCOMPARE(argbOf("bad"), 0u);
    }

    void dynamicPillRendersAllStatesCrisplyAcrossDpiScales()
    {
        Config cfg;
        cfg.showLabel = true;
        cfg.visualStyle = VisualStyle::Wave;

        Look look;
        look.chinese = true;
        look.dark = true;
        look.rounded = true;

        MeterSnapshot base;
        base.status = AudioStatus::Active;
        base.speaking = true;
        base.visible = true;
        base.level = 0.65f;
        for (std::size_t i = 0; i < kBarCount; ++i)
            base.bars[i] = 0.25f + 0.55f * std::sin(static_cast<float>(i) * 0.4f);

        // Verify unified Chinese font runs on detection statuses and all voice states.
        const std::vector<MeterSnapshot> states = [&] {
            std::vector<MeterSnapshot> list;
            list.push_back(base);

            MeterSnapshot rec = base;
            rec.voiceState = VoiceOverlayState::Recording;
            rec.voiceElapsedMs = 4200;
            list.push_back(rec);

            MeterSnapshot recLocked = rec;
            recLocked.voiceLocked = true;
            list.push_back(recLocked);

            MeterSnapshot recCmd = rec;
            recCmd.voiceCommand = true;
            list.push_back(recCmd);

            MeterSnapshot trans = base;
            trans.voiceState = VoiceOverlayState::Transcribing;
            trans.voiceText = L"本地识别中…";
            list.push_back(trans);

            MeterSnapshot polish = base;
            polish.voiceState = VoiceOverlayState::Polishing;
            polish.voiceText = L"AI 润色中…";
            list.push_back(polish);

            MeterSnapshot done = base;
            done.voiceState = VoiceOverlayState::Done;
            done.voiceText = L"明天下午四点开会";
            list.push_back(done);

            MeterSnapshot notice = base;
            notice.voiceState = VoiceOverlayState::Notice;
            notice.voiceError = true;
            notice.voiceText = L"管理员窗口不支持单键语音：可改组合快捷键或管理员运行 Win顺";
            list.push_back(notice);

            MeterSnapshot tip = base;
            tip.voiceState = VoiceOverlayState::Notice;
            tip.voiceError = false;
            tip.voiceText = L"提示：默认请按空格右侧「右 Alt」（设置可改左 Alt）";
            list.push_back(tip);
            return list;
        }();

        for (const float scale : {1.0f, 1.25f, 1.5f, 1.75f}) {
            for (const auto& s : states) {
                LabelMetrics m;
                std::vector<std::uint8_t> bgra;
                QVERIFY(inspectOverlayRender(look, cfg, s, scale, m, &bgra));
                QVERIFY(!m.clipped);
                QVERIFY(m.textHeight < static_cast<float>(m.pillHeight));
                QCOMPARE(bgra.size(), static_cast<std::size_t>(m.pillWidth) * static_cast<std::size_t>(m.pillHeight) * 4u);
                if (s.voiceState == VoiceOverlayState::Idle || s.voiceState == VoiceOverlayState::Done
                    || s.voiceState == VoiceOverlayState::Transcribing) {
                    QCOMPARE(m.runs.size(), std::size_t(1));
                }
            }
        }

        // Verify WinShun self logo replaces the plain dot when no other app uses the mic.
        IconBitmap fakeLogo;
        fakeLogo.width = 32;
        fakeLogo.height = 32;
        fakeLogo.bgra.assign(32u * 32u * 4u, 0xFFu);
        LabelMetrics withoutLogo;
        LabelMetrics withLogo;
        std::vector<std::uint8_t> logoBgra;
        QVERIFY(inspectOverlayRender(look, cfg, base, 1.5f, withoutLogo));
        QVERIFY(inspectOverlayRender(look, cfg, base, 1.5f, withLogo, &logoBgra, nullptr, &fakeLogo));
        QVERIFY(withLogo.pillWidth > withoutLogo.pillWidth);
        QCOMPARE(logoBgra.size(), static_cast<std::size_t>(withLogo.pillWidth) * static_cast<std::size_t>(withLogo.pillHeight) * 4u);
    }

    void sessionClassifierHandlesSelfMultipleRestrictedAndFallback()
    {
        constexpr DWORD kSelfPid = 4200;

        std::vector<RawCaptureSession> onlySelf {
            {true, false, kSelfPid, L"sid-self", L"C:\\WinShunMicFeedback.exe", L"", L"", false, true},
            {false, false, 1001, L"sid-idle", L"C:\\App\\Skydive.exe", L"OpenAI.Codex!Skydive", L"", false, false},
            {true, true, 0, L"sid-sys", L"", L"", L"@AudioSrv", false, false},
        };
        ConsumerSummary c0 = classifySessions(onlySelf, kSelfPid);
        QCOMPARE(c0.kind, ConsumerKind::None);
        QCOMPARE(c0.totalCount, 0);

        std::vector<RawCaptureSession> singleDup {
            {true, false, kSelfPid, L"sid-self", L"C:\\WinShunMicFeedback.exe", L"", L"", false, true},
            {true, false, 2001, L"sid-a", L"C:\\WindowsApps\\Skydive.exe", L"OpenAI.Codex!Skydive", L"", false, false},
            {true, false, 2002, L"sid-b", L"C:\\WindowsApps\\Skydive.exe", L"OpenAI.Codex!Skydive", L"", false, false},
        };
        ConsumerSummary c1 = classifySessions(singleDup, kSelfPid);
        QCOMPARE(c1.kind, ConsumerKind::Single);
        QCOMPARE(c1.totalCount, 1);

        std::vector<RawCaptureSession> multi {
            {true, false, 3001, L"sid-r", L"C:\\Windows\\System32\\rundll32.exe", L"", L"", false, true},
            {true, false, 3002, L"sid-s", L"C:\\WindowsApps\\Skydive.exe", L"OpenAI.Codex!Skydive", L"", false, false},
        };
        ConsumerSummary c2 = classifySessions(multi, kSelfPid);
        QCOMPARE(c2.kind, ConsumerKind::Multiple);
        QCOMPARE(c2.totalCount, 2);
        QCOMPARE(c2.apps.front().displayName, std::wstring(L"Skydive"));

        ConsumerSummary c4 = classifySessions({}, kSelfPid, true, E_ACCESSDENIED);
        QCOMPARE(c4.kind, ConsumerKind::Unknown);
        QVERIFY(c4.queryFailed);
    }

    void manifestIsValidAndScoped()
    {
        const QString path = QString::fromUtf8(WINSHUN_MICFEEDBACK_MANIFEST);
        QVERIFY2(QFile::exists(path), qPrintable(path));
        QString error;
        const std::optional<ws::plugin::Manifest> m = ws::plugin::Manifest::load(path, &error);
        QVERIFY2(m.has_value(), qPrintable(error));
        QCOMPARE(m->id, u"winshun.mic-feedback"_s);
        QVERIFY(m->resident());
        QVERIFY(m->permissions.has(ws::plugin::Permission::Ui));
        QVERIFY(m->permissions.has(ws::plugin::Permission::Elevated));
        QVERIFY(m->permissions.has(ws::plugin::Permission::Network));
        QVERIFY(m->permissions.has(ws::plugin::Permission::ClipboardRead));
        QVERIFY(m->permissions.has(ws::plugin::Permission::ClipboardWrite));
        QVERIFY(m->permissions.has(ws::plugin::Permission::WinshunOpen));
        QVERIFY(m->permissions.has(ws::plugin::Permission::SystemSettings));
        QVERIFY(!m->permissions.has(ws::plugin::Permission::FilesWrite));
        QVERIFY(!m->permissions.has(ws::plugin::Permission::Processes));
        QVERIFY(!m->permissions.has(ws::plugin::Permission::SystemPower));
        QVERIFY(!m->commands.isEmpty());
        QCOMPARE(m->commands.first().id, u"mic"_s);
    }

    void protocolEndToEnd()
    {
        const QString exe = QString::fromUtf8(WINSHUN_MICFEEDBACK_EXE);
        QVERIFY2(QFile::exists(exe), qPrintable(exe));

        QTemporaryDir tempData;
        QVERIFY(tempData.isValid());

        PluginSession session;
        QVERIFY(session.start(reinterpret_cast<const wchar_t*>(exe.utf16())));

        const QJsonObject init = session.request(1, u"initialize"_s,
            {{u"protocolVersion"_s, u"1"_s},
             {u"dataDir"_s, tempData.path()},
             {u"capabilities"_s, QJsonObject {{u"hostHotkeys"_s, true}, {u"settingsLinks"_s, true}}},
             {u"locale"_s, u"zh"_s},
             {u"theme"_s, u"dark"_s},
             {u"settings"_s, QJsonObject {
                  {u"mode"_s, u"both"_s},
                  {u"displayMode"_s, u"speaking"_s},
                  {u"visualStyle"_s, u"wave"_s},
                  {u"sensitivity"_s, u"medium"_s}}}});
        QCOMPARE(init.value(u"result"_s).toObject().value(u"name"_s).toString(), u"winshun.mic-feedback"_s);

        const QJsonObject q1 = session.request(2, u"query"_s, {{u"queryId"_s, 1}, {u"command"_s, u"mic"_s}, {u"text"_s, u""_s}});
        const QJsonObject res1 = q1.value(u"result"_s).toObject();
        QCOMPARE(res1.value(u"rerun"_s).toInt(), 1);
        const QJsonArray items1 = res1.value(u"items"_s).toArray();
        QVERIFY(items1.size() >= 5);

        QJsonObject downloadRecItem;
        QJsonObject downloadLiteItem;
        QJsonObject cycleModeItem;
        QJsonObject toggleMonitorItem;
        QJsonObject chooseDeviceItem;
        QJsonObject previewItem;
        for (const QJsonValue& v : items1) {
            const QJsonObject item = v.toObject();
            const QString id = item.value(u"id"_s).toString();
            if (id == u"download-model:qwen3-asr-0.6b-gpu" || id == u"download-model:qwen3-asr-0.6b")
                downloadRecItem = item;
            else if (id == u"download-model:sensevoice-small")
                downloadLiteItem = item;
            else if (id == u"cycle-mode")
                cycleModeItem = item;
            else if (id == u"toggle-monitor")
                toggleMonitorItem = item;
            else if (id == u"choose-device")
                chooseDeviceItem = item;
            else if (id == u"preview")
                previewItem = item;
        }
        QVERIFY(!downloadRecItem.isEmpty());
        QVERIFY(!downloadLiteItem.isEmpty());
        QVERIFY(!cycleModeItem.isEmpty());
        QVERIFY(!toggleMonitorItem.isEmpty());
        QVERIFY(!chooseDeviceItem.isEmpty());
        QVERIFY(!previewItem.isEmpty());

        // Cycle mode: both -> detect -> dictate -> both.
        const QJsonObject cycle1 = session.request(3, u"action"_s,
            {{u"command"_s, u"mic"_s}, {u"action"_s, u"default"_s}, {u"item"_s, cycleModeItem}});
        QVERIFY(!cycle1.value(u"result"_s).toObject().value(u"effects"_s).toArray().isEmpty());

        const QJsonObject pauseResp = session.request(4, u"action"_s,
            {{u"command"_s, u"mic"_s}, {u"action"_s, u"default"_s}, {u"item"_s, toggleMonitorItem}});
        QVERIFY(!pauseResp.value(u"result"_s).toObject().value(u"effects"_s).toArray().isEmpty());

        const QJsonObject pickResp = session.request(5, u"action"_s,
            {{u"command"_s, u"mic"_s}, {u"action"_s, u"default"_s}, {u"item"_s, chooseDeviceItem}});
        const QJsonArray pickEffects = pickResp.value(u"result"_s).toObject().value(u"effects"_s).toArray();
        QVERIFY(pickEffects.size() >= 1);
        QCOMPARE(pickEffects.first().toObject().value(u"type"_s).toString(), u"replace"_s);

        const QJsonObject prevResp = session.request(6, u"action"_s,
            {{u"command"_s, u"mic"_s}, {u"action"_s, u"default"_s}, {u"item"_s, previewItem}});
        QVERIFY(!prevResp.value(u"result"_s).toObject().value(u"effects"_s).toArray().isEmpty());

        const QJsonObject resumeResp = session.request(7, u"action"_s,
            {{u"command"_s, u""_s}, {u"trigger"_s, u"status"_s}, {u"action"_s, u"resume"_s}, {u"item"_s, QJsonObject {}}});
        QVERIFY(!resumeResp.value(u"result"_s).toObject().value(u"effects"_s).toArray().isEmpty());

        const QJsonObject shut = session.request(8, u"shutdown"_s);
        QVERIFY(shut.contains(u"result"_s));
        QCOMPARE(session.waitExit(3000), DWORD(0));
    }
};

QTEST_MAIN(TestMicFeedback)
#include "tst_micfeedback.moc"
