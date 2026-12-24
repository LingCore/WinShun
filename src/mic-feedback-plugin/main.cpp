// WinShunMicFeedback.exe: the winshun.mic-feedback plugin ("语音与麦克风").
// Resident C++ plugin on the single-header SDK (src/plugins-sdk/winshun.h):
//   - Pure local microphone detection mode (zero recording, zero network,
//     instant live waveform + active Core Audio app icon)
//   - Modern voice dictation mode (Both or Dictate-only):
//       * Zero-hook Raw Input hold-to-talk + double-tap hands-free lock + Esc cancel
//       * Multi-model offline ASR via sherpa-onnx C API (Qwen3-ASR 0.6B,
//         SenseVoice-Small, Parakeet TDT 0.6B, Whisper Large-v3-Turbo;
//         auto-recommended by recognition language & WinShun UI locale)
//         OR cloud ASR (SiliconFlow, Groq, Zhipu GLM-ASR, OpenAI-compatible)
//       * Personal hotwords, polyphonic homophone correction & optional AI polish
//         (WinShun localmodel 127.0.0.1:39281 or cloud LLM)
//       * Non-polluting Smart Paste / Unicode typing + searchable voice history
//       * Modern software Direct2D Dynamic Pill overlay

#include "winshun.h"

#include "AudioInput.h"
#include "CloudAsr.h"
#include "Fbank.h"
#include "HistoryStore.h"
#include "LocalAsr.h"
#include "Meter.h"
#include "Overlay.h"
#include "SoundCue.h"
#include "TextInjector.h"
#include "TextPostProcess.h"
#include "VoiceCommand.h"
#include "VoiceTrigger.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using winshun::ActionRequest;
using winshun::Effects;
using winshun::Item;
using winshun::Items;
using winshun::Json;
using winshun::Query;

namespace {

constexpr const char* kWaveIcon = "ph:waveform";
constexpr const char* kMicIcon = "ph:microphone";
constexpr const char* kMicOffIcon = "ph:microphone-slash";
constexpr const char* kProblemIcon = "ph:warning";
constexpr const char* kSettingsIcon = "ph:sliders-horizontal";
constexpr const char* kSparkleIcon = "ph:sparkle";
constexpr const char* kDownloadIcon = "ph:download-simple";
constexpr const char* kHistoryIcon = "ph:clock-counter-clockwise";
constexpr const char* kTrashIcon = "ph:trash";

std::string hexHr(HRESULT hr)
{
    char buf[16] {};
    std::snprintf(buf, sizeof buf, "0x%08X", static_cast<unsigned int>(hr));
    return buf;
}

std::filesystem::path envPathW(const wchar_t* name)
{
    const DWORD need = ::GetEnvironmentVariableW(name, nullptr, 0);
    if (need == 0)
        return {};
    std::wstring buf(need, L'\0');
    const DWORD got = ::GetEnvironmentVariableW(name, buf.data(), need);
    if (got == 0 || got >= need)
        return {};
    buf.resize(got);
    return std::filesystem::path(std::move(buf));
}

std::filesystem::path selfDirectory()
{
    std::wstring buf(MAX_PATH * 4, L'\0');
    const DWORD len = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0 || len >= buf.size())
        return {};
    buf.resize(len);
    return std::filesystem::path(buf).parent_path();
}

std::string triggerKeyLabel(micfeedback::TriggerKey key, const std::string& customHotkey, bool zh)
{
    switch (key) {
    case micfeedback::TriggerKey::None:
        return zh ? "已关闭" : "Off";
    case micfeedback::TriggerKey::RightAlt:
        return zh ? "右 Alt" : "Right Alt";
    case micfeedback::TriggerKey::LeftAlt:
        return zh ? "左 Alt" : "Left Alt";
    case micfeedback::TriggerKey::RightCtrl:
        return zh ? "右 Ctrl" : "Right Ctrl";
    case micfeedback::TriggerKey::CapsLock:
        return "CapsLock";
    case micfeedback::TriggerKey::F2:
        return "F2";
    case micfeedback::TriggerKey::F9:
        return "F9";
    case micfeedback::TriggerKey::Pause:
        return "Pause";
    case micfeedback::TriggerKey::CustomHotkey:
        return customHotkey.empty() ? (zh ? "未设快捷键" : "No shortcut") : customHotkey;
    }
    return "Right Alt";
}

std::string providerLabel(micfeedback::AsrProvider p, bool zh)
{
    switch (p) {
    case micfeedback::AsrProvider::Local:
        return zh ? "本地离线" : "Local offline";
    case micfeedback::AsrProvider::SiliconFlow:
        return zh ? "硅基流动" : "SiliconFlow";
    case micfeedback::AsrProvider::Groq:
        return "Groq Whisper";
    case micfeedback::AsrProvider::Zhipu:
        return zh ? "智谱 GLM-ASR" : "Zhipu GLM-ASR";
    case micfeedback::AsrProvider::OpenAi:
        return zh ? "OpenAI 兼容" : "OpenAI-compatible";
    }
    return "Local";
}

std::string localModelName(micfeedback::LocalModelId id, bool zh)
{
    const auto meta = micfeedback::localModelMeta(id);
    return zh ? meta.nameZh : meta.nameEn;
}

std::string localModelReason(micfeedback::LocalModelId id, bool zh)
{
    switch (id) {
    case micfeedback::LocalModelId::Qwen3Asr06BGpu:
        return zh ? "RTX/AMD/Intel 显卡 Vulkan 加速（约 0.15–0.25 秒 · 中文/22方言/30语种 · 免装 CUDA）"
                  : "Vulkan GPU accelerated (~0.15-0.25 s · Chinese/22 dialects/30 langs · no CUDA install)";
    case micfeedback::LocalModelId::Qwen3Asr17BGpu:
        return zh ? "1.7B 旗舰精度，RTX 8GB+ 显卡 Vulkan 加速（中文/方言/多音字顶尖）"
                  : "1.7B flagship accuracy on Vulkan GPU (8 GB+ VRAM)";
    case micfeedback::LocalModelId::Qwen3Asr06B:
        return zh ? "CPU 离线版，中文 / 22 种方言 / 30 语种，支持热词（Apache 2.0）"
                  : "CPU offline Chinese, 22 dialects & 30 langs with hotwords (Apache 2.0)";
    case micfeedback::LocalModelId::SenseVoiceSmall:
        return zh ? "轻量极速（约 0.15 秒），中英粤日韩混合" : "Lightweight & ultra-fast (~0.15 s) CJK + English";
    case micfeedback::LocalModelId::ParakeetTdt06B:
        return zh ? "纯英文识别速度与准确率顶尖（CC-BY-4.0）" : "Top English speed & accuracy (CC-BY-4.0)";
    case micfeedback::LocalModelId::WhisperTurbo:
        return zh ? "覆盖俄语等 99 种多语种（MIT）" : "99 languages including Russian (MIT)";
    }
    return {};
}

std::optional<micfeedback::LocalModelId> parseLocalModelKey(const std::string& key)
{
    for (micfeedback::LocalModelId id : micfeedback::allLocalModels()) {
        if (key == micfeedback::localModelMeta(id).key)
            return id;
    }
    return std::nullopt;
}

std::string buildHotwordsCsv(const micfeedback::TermDictionary& dict)
{
    std::string out;
    for (const auto& hw : dict.hotwords) {
        if (hw.empty() || hw.find(',') != std::string::npos || hw.find('\n') != std::string::npos)
            continue;
        if (!out.empty()) {
            if (out.size() + 1 + hw.size() > 600)
                break;
            out.push_back(',');
        }
        out += hw;
    }
    return out;
}

std::string modeLabel(micfeedback::PluginMode m, bool zh)
{
    switch (m) {
    case micfeedback::PluginMode::Detect:
        return zh ? "仅麦克风检测" : "Mic detection only";
    case micfeedback::PluginMode::Both:
        return zh ? "检测 + 语音输入" : "Detection + voice input";
    case micfeedback::PluginMode::Dictate:
        return zh ? "仅语音输入（空闲释放麦）" : "Voice input only (idle mic free)";
    }
    return {};
}

class VoiceMicPlugin : public winshun::Plugin {
protected:
    std::string name() const override { return "winshun.mic-feedback"; }

    void initialized() override
    {
        m_chinese.store(chinese(), std::memory_order_release);
        {
            const std::lock_guard lock(m_cfgMutex);
            m_uiLocale = locale();
        }
        m_overlay = std::make_unique<micfeedback::Overlay>();

        micfeedback::LocalAsrPaths paths;
        paths.appDir = envPathW(L"WS_APP_DIR");
        m_appDir = paths.appDir;
        paths.pluginDir = pluginPath().empty() ? selfDirectory() : pluginPath();
        paths.dataDir = dataPath();
        const std::wstring fallbackExe = paths.appDir.empty() ? std::wstring {} : (paths.appDir / L"WinShun.exe").wstring();
        m_overlay->setSelfLogo(micfeedback::extractSelfAppLogo(48, fallbackExe));
        m_localAsr = std::make_unique<micfeedback::LocalAsr>(std::move(paths));

        if (!dataPath().empty()) {
            m_history = std::make_unique<micfeedback::HistoryStore>(dataPath() / L"history.jsonl");
            m_history->load();
        } else {
            m_history = std::make_unique<micfeedback::HistoryStore>(std::filesystem::path {});
        }

        m_trigger = std::make_unique<micfeedback::VoiceTrigger>(
            [this](micfeedback::TriggerAction act) { onTriggerAction(act); });

        applyLook();
        applyConfig();
        applyHotkeys();

        m_audio = std::make_unique<micfeedback::AudioInput>(
            [this](micfeedback::SampleStats stats, std::uint64_t nowMs) {
                if (m_overlay)
                    m_overlay->pushSample(stats, nowMs);
                checkLockedVadAutoStop(stats, nowMs);
            },
            [this](const micfeedback::AudioStateInfo& info) { onAudioState(info); },
            [this](const micfeedback::ConsumerSummary& consumers) { onConsumers(consumers); });
        m_audio->setRole(m_config.deviceRole);
        m_audio->setDeviceId(m_deviceId);
        m_audio->setStandbyWhenIdle(m_config.mode == micfeedback::PluginMode::Dictate);
        m_audio->setPreRollEnabled(m_config.mode == micfeedback::PluginMode::Both);

        m_idleStop.store(false, std::memory_order_release);
        m_idleThread = std::thread([this] { idleLoop(); });

        publishCardStatus();
    }

    void settingsChanged(const Json&) override
    {
        const micfeedback::DeviceRole oldRole = m_config.deviceRole;
        const std::wstring oldDevice = m_deviceId;
        const micfeedback::PluginMode oldMode = m_config.mode;
        applyConfig();

        if (m_audio) {
            if (m_config.deviceRole != oldRole)
                m_audio->setRole(m_config.deviceRole);
            if (m_deviceId != oldDevice)
                m_audio->setDeviceId(m_deviceId);
            if (m_config.mode != oldMode) {
                m_audio->setStandbyWhenIdle(m_config.mode == micfeedback::PluginMode::Dictate);
                m_audio->setPreRollEnabled(m_config.mode == micfeedback::PluginMode::Both);
                if (m_config.mode == micfeedback::PluginMode::Detect) {
                    cancelActiveVoiceSession(false);
                    if (m_localAsr)
                        m_localAsr->unload();
                }
            }
        }
        applyHotkeys();
        publishCardStatus();
    }

    void appearanceChanged() override
    {
        m_chinese.store(chinese(), std::memory_order_release);
        {
            const std::lock_guard lock(m_cfgMutex);
            m_uiLocale = locale();
        }
        applyLook();
        publishCardStatus();
    }

    void shuttingDown() override
    {
        m_shuttingDown.store(true, std::memory_order_release);
        m_cancelVoice.store(true, std::memory_order_release);
        m_cancelDownload.store(true, std::memory_order_release);
        m_idleStop.store(true, std::memory_order_release);

        m_trigger.reset();
        if (m_audio)
            m_audio->cancelRecording();
        m_audio.reset();

        joinWorker(m_voiceThread);
        joinWorker(m_downloadThread);
        joinWorker(m_idleThread);

        if (m_localAsr)
            m_localAsr->unload();
        m_overlay.reset();
    }

    void hotkey(const std::string& key) override
    {
        if (!m_dictateHotkey.empty() && key == m_dictateHotkey
            && m_config.mode != micfeedback::PluginMode::Detect) {
            if (m_trigger)
                m_trigger->triggerCustomHotkey();
            return;
        }
        if (!m_commandHotkey.empty() && key == m_commandHotkey
            && m_config.mode != micfeedback::PluginMode::Detect) {
            if (m_trigger)
                m_trigger->triggerCustomCommandHotkey();
            return;
        }
        if (!m_pauseHotkey.empty() && key == m_pauseHotkey) {
            togglePaused(true);
        }
    }

    Items query(const Query& q) override
    {
        const bool zh = chinese();
        const std::string filter = winshun::trim(q.text);
        const micfeedback::AudioStateInfo info = currentAudioState();
        const micfeedback::MeterSnapshot snap = m_overlay ? m_overlay->snapshot() : micfeedback::MeterSnapshot {};
        const std::string dev = winshun::utf8(info.deviceName);
        const bool paused = info.status == micfeedback::AudioStatus::Paused;
        const micfeedback::Config cfg = snapshotConfig();
        const bool voiceEnabled = cfg.mode != micfeedback::PluginMode::Detect;
        const LocalModelSelection modelSel = selectLocalModel(cfg);
        const auto readyModels = m_localAsr ? m_localAsr->readyModels() : std::vector<micfeedback::LocalModelId> {};
        const bool downloading = m_downloading.load(std::memory_order_acquire);

        Items items;

        // If user typed a search filter, prioritize matching voice history items first.
        if (!filter.empty() && m_history) {
            const auto matches = m_history->recent(20, filter);
            for (const auto& entry : matches)
                items.push_back(makeHistoryItem(entry, zh));
            if (items.empty()) {
                Item empty("no-match",
                    zh ? ("没有找到包含「" + filter + "」的语音记录") : ("No voice history matching \"" + filter + "\""),
                    zh ? "清空关键词可查看实时状态与快捷操作" : "Clear the filter to see live status and controls");
                empty.icon = kHistoryIcon;
                empty.valid = false;
                items.push_back(empty);
            }
            return items;
        }

        // 1. Live status row.
        Item statusRow("status", "", "");
        statusRow.icon = kWaveIcon;
        statusRow.valid = false;
        buildStatusRow(statusRow, info, snap, dev, zh);
        items.push_back(statusRow);

        // 2. Language-recommended offline model download banner when local ASR is active.
        if (voiceEnabled && cfg.asrProvider == micfeedback::AsrProvider::Local) {
            const auto recMeta = micfeedback::localModelMeta(modelSel.recommended);
            if (downloading) {
                const auto dlMeta = micfeedback::localModelMeta(m_downloadingModel.load(std::memory_order_acquire));
                const std::string dlName = zh ? dlMeta.nameZh : dlMeta.nameEn;
                Item cancelDl("cancel-download",
                    zh ? ("正在下载离线语音模型 " + dlName + "…（Enter 取消）")
                       : ("Downloading " + dlName + "… (Enter to cancel)"),
                    zh ? "支持断点续传与 SHA-256 校验，下载后完全离线可用"
                       : "Resumable download with SHA-256 verification; 100% offline once ready");
                cancelDl.icon = kDownloadIcon;
                items.push_back(cancelDl);
            } else if (!modelSel.activeReady) {
                const std::string recName = zh ? recMeta.nameZh : recMeta.nameEn;
                Item dl(std::string("download-model:") + recMeta.key,
                    zh ? ("下载推荐离线模型：" + recName + "（" + recMeta.sizeLabel + "）")
                       : ("Download recommended model: " + recName + " (" + recMeta.sizeLabel + ")"),
                    localModelReason(modelSel.recommended, zh)
                        + (zh ? " · 断点续传 + SHA-256 校验，下载后完全离线"
                              : " · Resumable + SHA-256 verified, 100% offline"));
                dl.icon = kDownloadIcon;
                items.push_back(dl);

                if (cfg.localModel == micfeedback::LocalModelChoice::Auto
                    && modelSel.recommended != micfeedback::LocalModelId::SenseVoiceSmall) {
                    const auto liteMeta = micfeedback::localModelMeta(micfeedback::LocalModelId::SenseVoiceSmall);
                    Item dlLite(std::string("download-model:") + liteMeta.key,
                        zh ? ("或下载轻量极速模型：SenseVoice-Small（" + std::string(liteMeta.sizeLabel) + "）")
                           : ("Or download lightweight model: SenseVoice-Small (" + std::string(liteMeta.sizeLabel) + ")"),
                        zh ? "体积小 4 倍、速度极快，适合轻度使用或小硬盘；随时可在设置切换"
                           : "4x smaller & ultra-fast; switch models anytime in settings");
                    dlLite.icon = kDownloadIcon;
                    items.push_back(dlLite);
                }
            } else if (modelSel.usingFallback) {
                const std::string recName = zh ? recMeta.nameZh : recMeta.nameEn;
                const std::string curName = localModelName(modelSel.active, zh);
                Item upgrade(std::string("download-model:") + recMeta.key,
                    zh ? ("升级为语言推荐模型：" + recName + "（" + recMeta.sizeLabel + "）")
                       : ("Upgrade to recommended model: " + recName + " (" + recMeta.sizeLabel + ")"),
                    zh ? ("当前继续使用已下载的 " + curName + "；下载推荐模型后自动切换")
                       : ("Currently using " + curName + "; switches automatically once downloaded"));
                upgrade.icon = kDownloadIcon;
                items.push_back(upgrade);
            }
        }

        // 3. Quick mode cycle (Detect <-> Both <-> Dictate-only).
        {
            const std::string trig = triggerKeyLabel(cfg.triggerKey, m_dictateHotkey, zh);
            const std::string cmdTrig = (cfg.commandKey != micfeedback::TriggerKey::None && cfg.commandKey != cfg.triggerKey)
                ? triggerKeyLabel(cfg.commandKey, m_commandHotkey, zh)
                : std::string {};
            const std::string cmdPart = cmdTrig.empty()
                ? ""
                : (zh ? (" · 按住 " + cmdTrig + " 语音控电脑") : (" · Hold " + cmdTrig + " for voice commands"));
            Item modeRow("cycle-mode",
                zh ? ("切换工作模式（当前：" + modeLabel(cfg.mode, true) + "）")
                   : ("Switch mode (current: " + modeLabel(cfg.mode, false) + ")"),
                voiceEnabled
                    ? (zh ? ("按住 " + trig + " 语音打字" + cmdPart + " · Enter 切换模式")
                          : ("Hold " + trig + " to dictate" + cmdPart + " · Enter to switch"))
                    : (zh ? "当前仅做本地检测（不录音、不联网）· Enter 开启语音输入"
                          : "Currently local detection only (no recording/network) · Enter to enable voice input"));
            modeRow.icon = kSparkleIcon;
            modeRow.favorite = true;
            items.push_back(modeRow);
        }

        // 4. Recent voice transcriptions (latest 5 inline for instant copy / re-polish).
        if (m_history) {
            const auto recent = m_history->recent(5);
            for (const auto& entry : recent)
                items.push_back(makeHistoryItem(entry, zh));
            if (m_history->count() > 5) {
                Item allHist("show-history",
                    zh ? ("查看全部语音输入历史（共 " + std::to_string(m_history->count()) + " 条）…")
                       : ("View all voice history (" + std::to_string(m_history->count()) + " items)…"),
                    zh ? "Enter 展开完整列表，或直接输入关键词搜索历史记录"
                       : "Enter to browse all items, or type keywords to filter");
                allHist.icon = kHistoryIcon;
                items.push_back(allHist);
            }
        }

        // 5. Pause / Resume monitoring (meaningful in Detect and Both modes).
        if (m_config.mode != micfeedback::PluginMode::Dictate) {
            Item toggleMonitor("toggle-monitor",
                paused ? (zh ? "恢复麦克风监听" : "Resume microphone monitoring")
                       : (zh ? "暂停麦克风监听" : "Pause microphone monitoring"),
                paused ? (zh ? "重新开启本机麦克风输入实时波形反馈" : "Restart live bottom waveform feedback")
                       : (zh ? "停止读取并释放本机麦克风，隐藏底部波形" : "Stop reading and release the local microphone"));
            toggleMonitor.icon = paused ? kMicIcon : kMicOffIcon;
            toggleMonitor.favorite = true;
            items.push_back(toggleMonitor);

            const bool always = m_config.displayMode == micfeedback::DisplayMode::Always;
            Item toggleMode("toggle-mode",
                always ? (zh ? "切换波形：仅说话时显示" : "Waveform: show only while speaking")
                       : (zh ? "切换波形：始终在底部显示" : "Waveform: always show at bottom"),
                always ? (zh ? "当前：始终显示" : "Current: Always shown")
                       : (zh ? "当前：仅说话时显示 · 停顿约 1 秒后淡出" : "Current: Show while speaking"));
            toggleMode.icon = kWaveIcon;
            toggleMode.favorite = true;
            items.push_back(toggleMode);
        }

        // 6. Choose local microphone input source.
        Item pickDevice("choose-device",
            zh ? "选择本机麦克风…" : "Choose local microphone…",
            m_deviceId.empty()
                ? (zh ? ("当前：跟随系统默认" + (dev.empty() ? "" : "（" + dev + "）"))
                      : ("Current: Follow system default" + (dev.empty() ? "" : " (" + dev + ")")))
                : (zh ? ("当前指定：" + (dev.empty() ? "已断开设备" : dev) + " · Enter 切换")
                      : ("Pinned: " + (dev.empty() ? "Disconnected device" : dev) + " · Enter to switch")));
        pickDevice.icon = kMicIcon;
        items.push_back(pickDevice);

        // 7. Preview bottom Dynamic Pill waveform.
        Item preview("preview",
            zh ? "预览屏幕底部灵动波形（2 秒）" : "Preview bottom waveform pill (2 s)",
            zh ? "检查位置、主题配色与多屏 DPI 清晰度"
               : "Verify placement, theme palette, and DPI sharpness");
        preview.icon = kWaveIcon;
        preview.favorite = true;
        items.push_back(preview);

        // 8. Local model management or cloud/polish connection test.
        if (voiceEnabled && (m_config.asrProvider != micfeedback::AsrProvider::Local || m_config.polishMode != micfeedback::PolishMode::Off)) {
            Item testConn("test-connection",
                zh ? "测试语音识别 / AI 润色连接" : "Test speech / AI polish connection",
                zh ? "检查 API 密钥、网络或 Win顺「本地模型」插件是否连通"
                   : "Verify API key, network, or WinShun Local models connectivity");
            testConn.icon = kSparkleIcon;
            items.push_back(testConn);
        }

        if (!readyModels.empty()) {
            if (m_localAsr && m_localAsr->isSessionLoaded()) {
                Item unload("unload-model",
                    zh ? "释放本地语音模型内存" : "Unload local voice model from RAM",
                    zh ? "立即释放内存，下次说话时自动重新加载" : "Free RAM now; reloads automatically on next dictation");
                unload.icon = kMicOffIcon;
                items.push_back(unload);
            }
            for (micfeedback::LocalModelId rid : readyModels) {
                const auto meta = micfeedback::localModelMeta(rid);
                const std::string mName = zh ? meta.nameZh : meta.nameEn;
                Item delModel(std::string("delete-model:") + meta.key,
                    zh ? ("删除已下载模型：" + mName + "（释放 " + meta.sizeLabel + "）")
                       : ("Delete local model: " + mName + " (free " + meta.sizeLabel + ")"),
                    zh ? "删除本地模型文件，可随时重新下载"
                       : "Remove local model files; can be re-downloaded anytime");
                delModel.icon = kTrashIcon;
                items.push_back(delModel);
            }
        }

        // 9. Open settings card.
        if (capabilities()["settingsLinks"].toBool()) {
            Item openSettings("settings",
                zh ? "打开语音与麦克风设置" : "Open Voice & Mic settings",
                zh ? "配置触发键、本地/云端识别引擎、AI 润色、个人热词词典与外观"
                   : "Configure trigger key, local/cloud ASR, AI polish, personal dictionary, and look");
            openSettings.icon = kSettingsIcon;
            openSettings.open = Json::Object {{"url", "winshun:settings"}};
            items.push_back(openSettings);
        }

        return items;
    }

    Json queryResult(const Query& q) override
    {
        return Json::Object {{"items", winshun::itemsJson(query(q))}, {"rerun", 1}};
    }

    Effects action(const ActionRequest& a) override
    {
        const bool zh = chinese();
        if (a.trigger == "status") {
            if (a.action == "pause") {
                setPaused(true, false);
                return {winshun::effect::notify(zh ? "已暂停本机麦克风监听" : "Paused local microphone monitoring")};
            }
            if (a.action == "resume") {
                setPaused(false, false);
                return {winshun::effect::notify(zh ? "已恢复本机麦克风监听" : "Resumed local microphone monitoring")};
            }
            if (a.action == "use-default") {
                selectDevice({});
                return {winshun::effect::notify(zh ? "已切换为跟随系统默认麦克风" : "Switched to system default microphone")};
            }
            if (a.action == "preview") {
                if (m_overlay)
                    m_overlay->startPreview();
                return {winshun::effect::notify(zh ? "正在屏幕底部预览波形" : "Previewing bottom waveform")};
            }
            if (a.action == "download-model") {
                const micfeedback::LocalModelId id = recommendedLocalModel(snapshotConfig());
                const auto meta = micfeedback::localModelMeta(id);
                startModelDownload(id);
                return {winshun::effect::notify(zh
                            ? ("开始下载本地离线模型 " + std::string(meta.nameZh) + "（约 " + meta.sizeLabel + "）")
                            : ("Starting " + std::string(meta.nameEn) + " download (~" + meta.sizeLabel + ")"))};
            }
            if (a.action == "download-lite") {
                const auto meta = micfeedback::localModelMeta(micfeedback::LocalModelId::SenseVoiceSmall);
                startModelDownload(micfeedback::LocalModelId::SenseVoiceSmall);
                return {winshun::effect::notify(zh
                            ? ("开始下载轻量离线模型 " + std::string(meta.nameZh) + "（约 " + meta.sizeLabel + "）")
                            : ("Starting " + std::string(meta.nameEn) + " download (~" + meta.sizeLabel + ")"))};
            }
            if (a.action == "cancel-download") {
                m_cancelDownload.store(true, std::memory_order_release);
                return {winshun::effect::notify(zh ? "正在取消下载（已保留断点）" : "Canceling download (progress kept)")};
            }
            return {};
        }

        const std::string id = a.item["id"].toString();
        if (id.starts_with("hist:")) {
            return handleHistoryAction(a, zh);
        }

        if (!a.action.empty() && a.action != "default")
            return {};

        if (id == "download-model" || id.starts_with("download-model:")) {
            micfeedback::LocalModelId target = recommendedLocalModel(snapshotConfig());
            if (id.starts_with("download-model:")) {
                if (const auto parsed = parseLocalModelKey(id.substr(std::strlen("download-model:"))))
                    target = *parsed;
            }
            const auto meta = micfeedback::localModelMeta(target);
            startModelDownload(target);
            return {winshun::effect::notify(zh
                        ? ("开始后台下载 " + std::string(meta.nameZh) + "（设置卡片可见进度）")
                        : ("Downloading " + std::string(meta.nameEn) + " in background (see progress on plugin card)")),
                winshun::effect::hide()};
        }
        if (id == "cancel-download") {
            m_cancelDownload.store(true, std::memory_order_release);
            return {winshun::effect::notify(zh ? "已取消下载，下次可断点续传" : "Download canceled; resume anytime"),
                winshun::effect::hide()};
        }
        if (id == "unload-model") {
            if (m_localAsr)
                m_localAsr->unload();
            publishCardStatus();
            return {winshun::effect::notify(zh ? "已释放本地语音模型内存" : "Unloaded local voice model from RAM"),
                winshun::effect::hide()};
        }
        if (id == "delete-model" || id.starts_with("delete-model:")) {
            micfeedback::LocalModelId target = selectLocalModel(snapshotConfig()).active;
            if (id.starts_with("delete-model:")) {
                if (const auto parsed = parseLocalModelKey(id.substr(std::strlen("delete-model:"))))
                    target = *parsed;
            }
            const auto meta = micfeedback::localModelMeta(target);
            if (m_localAsr)
                m_localAsr->deleteModel(target);
            publishCardStatus();
            return {winshun::effect::notify(zh
                        ? ("已删除本地语音模型 " + std::string(meta.nameZh))
                        : ("Deleted local voice model " + std::string(meta.nameEn))),
                winshun::effect::hide()};
        }
        if (id == "cycle-mode") {
            micfeedback::PluginMode next = micfeedback::PluginMode::Both;
            std::string val = "both";
            if (m_config.mode == micfeedback::PluginMode::Both) {
                next = micfeedback::PluginMode::Detect;
                val = "detect";
            } else if (m_config.mode == micfeedback::PluginMode::Detect) {
                next = micfeedback::PluginMode::Dictate;
                val = "dictate";
            } else {
                next = micfeedback::PluginMode::Both;
                val = "both";
            }
            m_config.mode = next;
            applyModeRuntime();
            updateSettings(Json::Object {{"mode", val}});
            publishCardStatus();
            return {winshun::effect::notify(zh ? ("已切换模式：" + modeLabel(next, true)) : ("Mode: " + modeLabel(next, false))),
                winshun::effect::hide()};
        }
        if (id == "show-history") {
            return {winshun::effect::replace(fullHistoryItems(zh)), winshun::effect::keep()};
        }
        if (id == "clear-history") {
            if (m_history)
                m_history->clear();
            return {winshun::effect::notify(zh ? "已清空语音输入历史" : "Cleared voice history"),
                winshun::effect::hide()};
        }
        if (id == "toggle-monitor") {
            const bool nowPaused = togglePaused(false);
            return {winshun::effect::notify(nowPaused
                        ? (zh ? "已暂停麦克风监听并释放设备" : "Paused and released local microphone")
                        : (zh ? "已恢复麦克风监听" : "Resumed local microphone monitoring")),
                winshun::effect::hide()};
        }
        if (id == "toggle-mode") {
            const bool toAlways = m_config.displayMode != micfeedback::DisplayMode::Always;
            m_config.displayMode = toAlways ? micfeedback::DisplayMode::Always : micfeedback::DisplayMode::Speaking;
            if (m_overlay)
                m_overlay->setConfig(m_config);
            updateSettings(Json::Object {{"displayMode", toAlways ? "always" : "speaking"}});
            return {winshun::effect::notify(toAlways
                        ? (zh ? "波形显示模式：始终显示" : "Display mode: Always show")
                        : (zh ? "波形显示模式：仅说话时显示" : "Display mode: Show while speaking")),
                winshun::effect::hide()};
        }
        if (id == "choose-device") {
            return {winshun::effect::replace(deviceChoiceItems()), winshun::effect::keep()};
        }
        if (id == "pick-auto") {
            selectDevice({});
            return {winshun::effect::notify(zh ? "已切换为跟随系统默认麦克风" : "Following system default microphone"),
                winshun::effect::hide()};
        }
        if (id.starts_with("pick-dev:")) {
            const std::string devId = a.item["data"]["deviceId"].toString();
            const std::string devName = a.item["data"]["deviceName"].toString();
            selectDevice(winshun::wide(devId));
            return {winshun::effect::notify(zh ? ("已选择本机麦克风：" + devName) : ("Selected local mic: " + devName)),
                winshun::effect::hide()};
        }
        if (id == "preview") {
            if (m_overlay)
                m_overlay->startPreview();
            return {winshun::effect::notify(zh ? "正在屏幕底部预览波形（模拟动画）" : "Previewing waveform at bottom of screen"),
                winshun::effect::hide()};
        }
        if (id == "test-connection") {
            startConnectionTestAsync();
            return {winshun::effect::notify(zh ? "正在测试语音服务连接…" : "Testing voice service connection…"),
                winshun::effect::hide()};
        }
        return {winshun::effect::hide()};
    }

private:
    static void joinWorker(std::thread& t)
    {
        if (t.joinable())
            t.join();
    }

    Item makeHistoryItem(const micfeedback::HistoryEntry& e, bool zh) const
    {
        const std::string title = micfeedback::previewExcerpt(e.finalText, 44);
        std::string sub;
        if (e.durationMs > 0) {
            char secBuf[24] {};
            std::snprintf(secBuf, sizeof secBuf, "%.1fs", static_cast<double>(e.durationMs) / 1000.0);
            sub += secBuf;
        }
        if (!e.engine.empty())
            sub += (sub.empty() ? "" : " · ") + e.engine;
        if (e.polished)
            sub += (sub.empty() ? "" : " · ") + std::string(zh ? "已润色" : "Polished");
        sub += (sub.empty() ? "" : " · ") + std::string(zh ? "Enter 复制 · Ctrl+Enter 原文 · Shift+Enter 润色"
                                                           : "Enter copy · Ctrl+Enter raw · Shift+Enter re-polish");

        Item row("hist:" + e.id, title, sub);
        row.icon = e.polished ? kSparkleIcon : kHistoryIcon;
        row.data = Json::Object {
            {"entryId", e.id},
            {"finalText", e.finalText},
            {"rawText", e.rawText},
        };
        return row;
    }

    Items fullHistoryItems(bool zh) const
    {
        Items items;
        if (!m_history)
            return items;
        for (const auto& e : m_history->recent(50))
            items.push_back(makeHistoryItem(e, zh));
        if (!items.empty()) {
            Item clearRow("clear-history",
                zh ? "清空全部语音输入历史" : "Clear all voice history",
                zh ? "删除本地 history.jsonl 中的全部转写记录" : "Delete all saved transcripts from local history");
            clearRow.icon = kTrashIcon;
            items.push_back(clearRow);
        }
        return items;
    }

    Effects handleHistoryAction(const ActionRequest& a, bool zh)
    {
        const std::string entryId = a.item["data"]["entryId"].toString();
        const std::string finalText = a.item["data"]["finalText"].toString();
        const std::string rawText = a.item["data"]["rawText"].toString();

        if (a.action == "delete") {
            if (m_history && m_history->remove(entryId))
                return {winshun::effect::notify(zh ? "已删除该条语音记录" : "Deleted voice history entry"), winshun::effect::keep()};
            return {};
        }
        if (a.action == "raw") {
            const std::string text = rawText.empty() ? finalText : rawText;
            return {winshun::effect::copy(text),
                winshun::effect::notify(zh ? "已复制原始转写文本" : "Copied raw transcript"),
                winshun::effect::hide()};
        }
        if (a.action == "repolish") {
            const std::string source = rawText.empty() ? finalText : rawText;
            startRepolishAsync(entryId, source);
            return {winshun::effect::notify(zh ? "正在 AI 重新润色，完成后自动复制…" : "Re-polishing with AI, will copy when ready…"),
                winshun::effect::hide()};
        }
        // Default Enter: copy to clipboard cleanly.
        return {winshun::effect::copy(finalText),
            winshun::effect::notify(zh ? "已复制语音文本" : "Copied voice text"),
            winshun::effect::hide()};
    }

    void startRepolishAsync(std::string entryId, std::string sourceText)
    {
        const bool zh = m_chinese.load(std::memory_order_acquire);
        auto req = buildPolishRequest();
        if (req.mode == micfeedback::PolishMode::Off)
            req.mode = micfeedback::PolishMode::Local;
        const bool smartSpace = m_config.smartSpacing;
        const bool stripPeriod = m_config.stripTrailingPeriod;
        const auto dict = snapshotDictionary();

        std::thread([this, entryId = std::move(entryId), sourceText = std::move(sourceText), req = std::move(req),
                        dict, smartSpace, stripPeriod, zh] {
            try {
                std::atomic_bool localCancel {false};
                if (m_overlay) {
                    micfeedback::VoiceBanner b;
                    b.state = micfeedback::VoiceOverlayState::Polishing;
                    b.startedMs = ::GetTickCount64();
                    m_overlay->setVoiceBanner(b);
                }
                const auto res = micfeedback::polishTextWithLlm(sourceText, req, localCancel, zh);
                if (m_shuttingDown.load(std::memory_order_acquire))
                    return;
                if (res.ok && !res.text.empty()) {
                    const std::string cleaned = micfeedback::applyLocalPostProcess(res.text, dict, smartSpace, stripPeriod);
                    micfeedback::copyTextToClipboard(cleaned);
                    if (m_history)
                        m_history->updatePolished(entryId, cleaned);
                    showOverlayDone(cleaned);
                    notifyUser(zh ? "AI 重新润色完成，已复制到剪贴板" : "AI re-polish complete and copied");
                } else {
                    showOverlayNotice(res.error.empty() ? (zh ? "AI 润色失败" : "AI polish failed") : res.error, true);
                }
            } catch (...) {
            }
        }).detach();
    }

    void buildStatusRow(Item& row, const micfeedback::AudioStateInfo& info, const micfeedback::MeterSnapshot& snap,
        const std::string& dev, bool zh) const
    {
        std::string title;
        std::string subtitle;
        std::string icon = kWaveIcon;
        const micfeedback::Config cfg = snapshotConfig();
        const bool voiceEnabled = cfg.mode != micfeedback::PluginMode::Detect;
        const std::string trig = triggerKeyLabel(cfg.triggerKey, m_dictateHotkey, zh);
        const std::string eng = activeEngineLabel(cfg, zh);

        switch (info.status) {
        case micfeedback::AudioStatus::Standby:
            title = zh ? ("语音输入待命 · 按住 " + trig + " 开始说话")
                       : ("Voice input ready · Hold " + trig + " to speak");
            subtitle = (zh ? ("引擎：" + eng + " · 空闲不占麦") : ("Engine: " + eng + " · Mic released when idle"))
                + (m_config.polishMode != micfeedback::PolishMode::Off
                        ? (zh ? " · AI 润色已开" : " · AI polish on")
                        : "");
            icon = kMicIcon;
            break;
        case micfeedback::AudioStatus::Active: {
            const std::string meter = micfeedback::meterGlyphs(snap.level);
            title = zh ? ("本机麦克风正常  " + meter + (snap.speaking ? " · 检测到声音" : " · 安静"))
                       : ("Local mic active  " + meter + (snap.speaking ? " · Voice detected" : " · Quiet"));
            const std::string who = describeConsumers(currentConsumers(), zh);
            subtitle = (dev.empty() ? (zh ? "默认麦克风" : "Default microphone") : dev)
                + (who.empty() ? "" : " · " + who)
                + (voiceEnabled
                        ? (zh ? (" · 按住 " + trig + " 语音输入（" + eng + "）")
                              : (" · Hold " + trig + " to dictate (" + eng + ")"))
                        : (zh ? " · 仅本地显示，不录制不上传"
                              : " · Local visual only; never recorded or uploaded"));
            icon = kMicIcon;
            break;
        }
        case micfeedback::AudioStatus::Muted:
            title = zh ? "本机麦克风已静音" : "Local microphone is muted";
            subtitle = (dev.empty() ? "" : dev + " · ")
                + (zh ? "系统端已静音，请在 Windows 声音设置或硬件开关中取消静音"
                      : "Muted at the Windows endpoint; unmute in Windows Sound settings or on the mic");
            icon = kMicOffIcon;
            break;
        case micfeedback::AudioStatus::Paused:
            title = zh ? "麦克风监听已暂停（未占用麦克风）" : "Microphone monitoring is paused (mic released)";
            subtitle = voiceEnabled
                ? (zh ? ("语音输入仍可按住 " + trig + " 唤醒使用") : ("Voice dictation still works via " + trig))
                : (zh ? "按下方「恢复监听」重新开启屏幕底部实时波形"
                      : "Choose Resume monitoring below to restart the bottom waveform");
            icon = kMicOffIcon;
            break;
        case micfeedback::AudioStatus::NoDevice:
            title = zh ? "未检测到可用的本机麦克风" : "No local microphone detected";
            subtitle = zh ? "请检查麦克风是否插好、蓝牙是否连接，或在 Windows 声音设置中启用输入设备"
                          : "Check your microphone connection or enable an input device in Windows Sound settings";
            icon = kProblemIcon;
            break;
        case micfeedback::AudioStatus::SelectedMissing:
            title = zh ? "指定的本机麦克风已断开或不可用" : "Selected local microphone is disconnected";
            subtitle = (dev.empty() ? "" : dev + " · ")
                + (zh ? "重新插回后会自动恢复，或在下方「选择本机麦克风」切换为系统默认"
                      : "Reconnect it to resume automatically, or pick another mic / system default below");
            icon = kProblemIcon;
            break;
        case micfeedback::AudioStatus::AccessDenied:
            title = zh ? "系统阻止了麦克风访问（无权限）" : "Microphone access denied by Windows";
            subtitle = zh ? "请到 Windows 设置 › 隐私和安全性 › 麦克风 中允许桌面应用访问麦克风"
                          : "Enable desktop app microphone access in Windows Settings › Privacy & security › Microphone";
            icon = kProblemIcon;
            break;
        case micfeedback::AudioStatus::InUse:
            title = zh ? "本机麦克风被其他程序独占占用" : "Local microphone is held in exclusive mode";
            subtitle = (dev.empty() ? "" : dev + " · ")
                + (zh ? "请关闭独占麦克风的程序，或在系统声音属性中取消独占模式"
                      : "Close the app using exclusive mode or disable exclusive mode in Windows Sound properties");
            icon = kProblemIcon;
            break;
        case micfeedback::AudioStatus::Starting:
            title = zh ? "正在连接本机麦克风…" : "Connecting to local microphone…";
            subtitle = zh ? "准备音频输入通道" : "Preparing local audio input";
            icon = kMicIcon;
            break;
        case micfeedback::AudioStatus::Error:
            title = zh ? ("无法读取本机麦克风（" + hexHr(info.errorCode) + "）")
                       : ("Could not read local microphone (" + hexHr(info.errorCode) + ")");
            subtitle = zh ? "请检查默认录音设备状态；如持续异常可在 Win顺 设置中导出诊断包排查"
                          : "Check the default recording device; export WinShun-diagnostics.zip in settings if this persists";
            icon = kProblemIcon;
            break;
        }
        row.title = title;
        row.subtitle = subtitle;
        row.icon = icon;
    }

    void onTriggerAction(micfeedback::TriggerAction act)
    {
        if (m_shuttingDown.load(std::memory_order_acquire))
            return;
        if (m_config.mode == micfeedback::PluginMode::Detect)
            return;

        const bool zh = m_chinese.load(std::memory_order_acquire);
        switch (act) {
        case micfeedback::TriggerAction::StartHold:
            beginVoiceRecording(false, false);
            break;
        case micfeedback::TriggerAction::StartLocked:
            beginVoiceRecording(true, false);
            break;
        case micfeedback::TriggerAction::StartCommandHold:
            beginVoiceRecording(false, true);
            break;
        case micfeedback::TriggerAction::StartCommandLocked:
            beginVoiceRecording(true, true);
            break;
        case micfeedback::TriggerAction::StopAndSubmit:
            finishVoiceRecordingAndProcess();
            break;
        case micfeedback::TriggerAction::Cancel:
            cancelActiveVoiceSession(true);
            break;
        case micfeedback::TriggerAction::WrongAltHint: {
            const micfeedback::Config cfg = snapshotConfig();
            if (cfg.triggerKey == micfeedback::TriggerKey::RightAlt) {
                showOverlayNotice(zh ? "提示：默认请按空格右侧「右 Alt」（设置可改左 Alt）"
                                     : "Tip: hold Right Alt (or switch to Left Alt in settings)", false, 6500);
            } else if (cfg.triggerKey == micfeedback::TriggerKey::LeftAlt) {
                showOverlayNotice(zh ? "提示：当前设为「左 Alt」触发，请长按左 Alt 说话"
                                     : "Tip: Left Alt is selected — hold Left Alt to speak", false, 6500);
            }
            break;
        }
        case micfeedback::TriggerAction::ElevatedWindowBlocked: {
            showOverlayNotice(
                zh ? "管理员窗口不支持单键语音：可改组合快捷键或管理员运行 Win顺"
                   : "Admin window blocks single-key voice: use shortcut or run WinShun as admin",
                false, 6500);
            break;
        }
        case micfeedback::TriggerAction::None:
            break;
        }
    }

    void beginVoiceRecording(bool locked, bool isCommand)
    {
        const bool zh = m_chinese.load(std::memory_order_acquire);
        if (m_voiceBusy.load(std::memory_order_acquire))
            return;

        const micfeedback::Config cfg = snapshotConfig();

        // Pre-flight checks so users immediately see actionable causes instead of
        // recording into silence or failing after speaking a whole sentence.
        const micfeedback::AudioStateInfo audioInfo = currentAudioState();
        if (audioInfo.status == micfeedback::AudioStatus::Muted) {
            if (cfg.soundCue)
                micfeedback::playSoundCue(micfeedback::CueKind::Cancel);
            showOverlayNotice(zh ? "麦克风已静音，请先取消静音再说话" : "Microphone is muted; unmute before dictating", true);
            if (m_trigger) {
                m_trigger->resetState();
                m_trigger->setActiveSession(false);
            }
            return;
        }
        if (audioInfo.status == micfeedback::AudioStatus::NoDevice || audioInfo.status == micfeedback::AudioStatus::SelectedMissing) {
            if (cfg.soundCue)
                micfeedback::playSoundCue(micfeedback::CueKind::Cancel);
            showOverlayNotice(zh ? "未检测到可用麦克风，请检查连接或搜 mic 选设备" : "No active microphone; check connection or pick a device", true);
            if (m_trigger) {
                m_trigger->resetState();
                m_trigger->setActiveSession(false);
            }
            return;
        }
        if (audioInfo.status == micfeedback::AudioStatus::AccessDenied) {
            if (cfg.soundCue)
                micfeedback::playSoundCue(micfeedback::CueKind::Cancel);
            showOverlayNotice(zh ? "系统阻止了麦克风权限，请在 Windows 隐私设置开启" : "Microphone blocked by Windows Privacy settings", true);
            if (m_trigger) {
                m_trigger->resetState();
                m_trigger->setActiveSession(false);
            }
            return;
        }
        if (audioInfo.status == micfeedback::AudioStatus::InUse) {
            if (cfg.soundCue)
                micfeedback::playSoundCue(micfeedback::CueKind::Cancel);
            showOverlayNotice(zh ? "麦克风被其他程序独占占用，暂无法录音" : "Microphone held in exclusive mode by another app", true);
            if (m_trigger) {
                m_trigger->resetState();
                m_trigger->setActiveSession(false);
            }
            return;
        }

        const LocalModelSelection modelSel = selectLocalModel(cfg);
        if (cfg.asrProvider == micfeedback::AsrProvider::Local && !modelSel.activeReady) {
            const auto recMeta = micfeedback::localModelMeta(modelSel.recommended);
            if (cfg.soundCue)
                micfeedback::playSoundCue(micfeedback::CueKind::Cancel);
            showOverlayNotice(zh
                    ? ("请先在插件卡片或搜 mic 下载推荐模型 " + std::string(recMeta.nameZh) + "（" + recMeta.sizeLabel + "）")
                    : ("Download " + std::string(recMeta.nameEn) + " (" + recMeta.sizeLabel + ") first via card or mic"),
                true);
            if (m_trigger) {
                m_trigger->resetState();
                m_trigger->setActiveSession(false);
            }
            return;
        }
        if (cfg.asrProvider != micfeedback::AsrProvider::Local) {
            const auto cloudReq = buildCloudAsrRequest(cfg, {});
            const std::string url = micfeedback::resolveAsrUrl(cloudReq.provider, cloudReq.endpoint);
            const bool isLocalUrl = url.find("127.0.0.1") != std::string::npos || url.find("localhost") != std::string::npos;
            if (cloudReq.apiKey.empty() && !isLocalUrl) {
                if (cfg.soundCue)
                    micfeedback::playSoundCue(micfeedback::CueKind::Cancel);
                showOverlayNotice(zh ? ("请先在插件设置填写" + providerLabel(cfg.asrProvider, true) + " API 密钥")
                                     : ("Enter your " + providerLabel(cfg.asrProvider, false) + " API key in settings"), true);
                if (m_trigger) {
                    m_trigger->resetState();
                    m_trigger->setActiveSession(false);
                }
                return;
            }
        }

        m_cancelVoice.store(false, std::memory_order_release);
        m_lockedAutoStopFired.store(false, std::memory_order_release);
        m_lockedSpeechSeen.store(false, std::memory_order_release);
        m_lockedLastVoiceMs.store(::GetTickCount64(), std::memory_order_release);
        m_lockedRecording.store(locked, std::memory_order_release);
        m_commandRecording.store(isCommand, std::memory_order_release);

        if (m_audio)
            m_audio->startRecording();
        // Start loading the local ONNX model concurrently while the user speaks
        // so idle RAM stays ~6 MB yet release-to-text stays snappy.
        if (cfg.asrProvider == micfeedback::AsrProvider::Local && m_localAsr && modelSel.activeReady) {
            const std::string hwCsv = buildHotwordsCsv(snapshotDictionary());
            m_localAsr->warmUpAsync(modelSel.active, cfg.asrLanguage, hwCsv, zh);
        }
        if (m_config.soundCue)
            micfeedback::playSoundCue(micfeedback::CueKind::Start);
        if (m_overlay) {
            micfeedback::VoiceBanner b;
            b.state = micfeedback::VoiceOverlayState::Recording;
            b.locked = locked;
            b.isCommand = isCommand;
            b.startedMs = ::GetTickCount64();
            m_overlay->setVoiceBanner(b);
        }
    }

    void checkLockedVadAutoStop(micfeedback::SampleStats stats, std::uint64_t nowMs)
    {
        if (!m_lockedRecording.load(std::memory_order_acquire))
            return;
        const int stopSec = m_lockedAutoStopSec.load(std::memory_order_acquire);
        if (stopSec <= 0)
            return;
        const float level = micfeedback::normalizeLevel(stats, m_sensitivity.load(std::memory_order_acquire));
        if (level >= micfeedback::voiceThreshold(m_sensitivity.load(std::memory_order_acquire))) {
            m_lockedSpeechSeen.store(true, std::memory_order_release);
            m_lockedLastVoiceMs.store(nowMs, std::memory_order_release);
            return;
        }
        if (!m_lockedSpeechSeen.load(std::memory_order_acquire))
            return;
        const std::uint64_t last = m_lockedLastVoiceMs.load(std::memory_order_acquire);
        if (nowMs >= last && (nowMs - last) >= static_cast<std::uint64_t>(stopSec) * 1000ull) {
            if (!m_lockedAutoStopFired.exchange(true, std::memory_order_acq_rel)) {
                m_lockedRecording.store(false, std::memory_order_release);
                if (m_trigger)
                    m_trigger->resetState();
                // Dispatch off the WASAPI capture thread so stopRecording() + pipeline
                // startup never block audio draining.
                std::thread([this] {
                    try {
                        finishVoiceRecordingAndProcess();
                    } catch (...) {
                    }
                }).detach();
            }
        }
    }

    void cancelActiveVoiceSession(bool playCue)
    {
        m_lockedRecording.store(false, std::memory_order_release);
        m_commandRecording.store(false, std::memory_order_release);
        m_cancelVoice.store(true, std::memory_order_release);
        const bool wasRec = m_audio && m_audio->isRecording();
        if (m_audio)
            m_audio->cancelRecording();
        if (m_trigger) {
            m_trigger->resetState();
            m_trigger->setActiveSession(false);
        }
        if (playCue && wasRec && m_config.soundCue)
            micfeedback::playSoundCue(micfeedback::CueKind::Cancel);
        if (m_overlay)
            m_overlay->clearVoiceBanner();
    }

    void finishVoiceRecordingAndProcess()
    {
        m_lockedRecording.store(false, std::memory_order_release);
        const bool isCommand = m_commandRecording.exchange(false, std::memory_order_acq_rel);
        if (!m_audio || !m_audio->isRecording())
            return;
        micfeedback::RecordedAudio recorded = m_audio->stopRecording();
        if (m_config.soundCue)
            micfeedback::playSoundCue(micfeedback::CueKind::Stop);

        const bool zh = m_chinese.load(std::memory_order_acquire);
        // Very brief accidental press (< 180 ms) or silent clip: dismiss gently.
        if (recorded.pcm16k.size() < static_cast<std::size_t>(micfeedback::kAsrSampleRate) / 6u) {
            if (m_trigger)
                m_trigger->setActiveSession(false);
            if (m_overlay)
                m_overlay->clearVoiceBanner();
            return;
        }

        // Snapshot settings and foreground app context for app-aware formatting.
        const micfeedback::Config cfg = snapshotConfig();
        const micfeedback::TermDictionary dict = snapshotDictionary();
        const micfeedback::TargetAppKind appKind = cfg.appAwareFormat
            ? micfeedback::classifyTargetApp(micfeedback::foregroundProcessName())
            : micfeedback::TargetAppKind::General;
        const micfeedback::CloudAsrRequest cloudReq = buildCloudAsrRequest(cfg, dict);
        const LocalModelSelection modelSel = selectLocalModel(cfg);
        micfeedback::PolishRequest polishReq = buildPolishRequest(cfg, dict);
        polishReq.appKind = appKind;

        joinWorker(m_voiceThread);
        m_voiceBusy.store(true, std::memory_order_release);
        m_cancelVoice.store(false, std::memory_order_release);
        if (m_trigger)
            m_trigger->setActiveSession(true);

        m_voiceThread = std::thread([this, audio = std::move(recorded), cfg, dict, cloudReq, polishReq,
                                        localModel = modelSel.active, appKind, isCommand, zh]() mutable {
            runVoicePipeline(std::move(audio), cfg, dict, cloudReq, polishReq, localModel, appKind, isCommand, zh);
        });
    }

    void runVoicePipeline(micfeedback::RecordedAudio audio, micfeedback::Config cfg,
        micfeedback::TermDictionary dict, micfeedback::CloudAsrRequest cloudReq,
        micfeedback::PolishRequest polishReq, micfeedback::LocalModelId localModel,
        micfeedback::TargetAppKind appKind, bool isCommand, bool zh)
    {
        struct BusyReset {
            std::atomic<bool>& busy;
            micfeedback::VoiceTrigger* trig;
            ~BusyReset()
            {
                busy.store(false, std::memory_order_release);
                if (trig)
                    trig->setActiveSession(false);
            }
        } guard {m_voiceBusy, m_trigger.get()};

        try {
            const std::vector<float> trimmed = micfeedback::trimSilence16k(audio.pcm16k);
            if (trimmed.empty()) {
                showOverlayNotice(zh ? "未检测到清晰语音" : "No clear speech detected", false);
                return;
            }
            if (m_cancelVoice.load(std::memory_order_acquire)) {
                if (m_overlay)
                    m_overlay->clearVoiceBanner();
                return;
            }

            // Stage 1: Speech-to-Text (Local multi-model sherpa-onnx or Cloud ASR).
            if (m_overlay) {
                micfeedback::VoiceBanner b;
                b.state = micfeedback::VoiceOverlayState::Transcribing;
                b.isCommand = isCommand;
                b.startedMs = ::GetTickCount64();
                b.headline = isCommand
                    ? (zh ? L"解析语音指令…" : L"Understanding command…")
                    : (cfg.asrProvider == micfeedback::AsrProvider::Local
                              ? (zh ? L"本地识别中…" : L"Transcribing locally…")
                              : (zh ? L"云端识别中…" : L"Transcribing…"));
                m_overlay->setVoiceBanner(b);
            }

            micfeedback::AsrResult asrRes;
            if (cfg.asrProvider == micfeedback::AsrProvider::Local) {
                const std::string hwCsv = buildHotwordsCsv(dict);
                asrRes = m_localAsr->transcribe(localModel, trimmed, cfg.asrLanguage, hwCsv, m_cancelVoice, zh);
                if (cfg.modelIdleSec == 0)
                    m_localAsr->unload();
            } else {
                asrRes = micfeedback::transcribeCloud(trimmed, cloudReq, m_cancelVoice, zh);
            }

            if (asrRes.canceled || m_cancelVoice.load(std::memory_order_acquire)) {
                if (m_overlay)
                    m_overlay->clearVoiceBanner();
                return;
            }
            if (!asrRes.ok) {
                log("warning", "ASR failed: " + asrRes.error);
                showOverlayNotice(asrRes.error.empty() ? (zh ? "语音识别失败" : "Speech recognition failed") : asrRes.error, true);
                return;
            }

            const bool stripPeriod = cfg.stripTrailingPeriod || (appKind == micfeedback::TargetAppKind::ChatOrSearch);
            const std::string rawClean = micfeedback::applyLocalPostProcess(
                asrRes.text, dict, cfg.smartSpacing, stripPeriod);
            if (rawClean.empty()) {
                showOverlayNotice(zh ? "未识别出文字内容" : "No speech recognized", false);
                return;
            }

            // Voice Command routing: triggered by dedicated command key OR optional custom wake word.
            std::string wakeRemainder;
            const bool wakeTriggered = !isCommand && cfg.commandWakeWord
                && micfeedback::stripWakeWord(rawClean, wakeRemainder, cfg.commandWakeWords);
            if (isCommand || wakeTriggered) {
                const std::string cmdText = wakeTriggered ? wakeRemainder : rawClean;
                micfeedback::VoiceIntent intent = micfeedback::parseLocalVoiceCommand(cmdText, cfg.commandWakeWords);
                if (intent.kind == micfeedback::VoiceIntentKind::None && cfg.commandAiFallback
                    && polishReq.mode != micfeedback::PolishMode::Off) {
                    if (m_overlay) {
                        micfeedback::VoiceBanner b;
                        b.state = micfeedback::VoiceOverlayState::Polishing;
                        b.isCommand = true;
                        b.startedMs = ::GetTickCount64();
                        b.headline = zh ? L"AI 理解指令中…" : L"AI interpreting command…";
                        m_overlay->setVoiceBanner(b);
                    }
                    intent = micfeedback::resolveVoiceCommandWithLlm(cmdText, polishReq, m_cancelVoice, zh);
                    if (m_cancelVoice.load(std::memory_order_acquire)) {
                        if (m_overlay)
                            m_overlay->clearVoiceBanner();
                        return;
                    }
                }

                if (intent.kind == micfeedback::VoiceIntentKind::None) {
                    micfeedback::copyTextToClipboard(cmdText);
                    showOverlayNotice(
                        zh ? ("未匹配指令（已复制）：可说搜文件/打开软件/调音量/深色模式/截图/导出日志")
                           : ("Unknown command (copied): try search, open app, volume, dark mode, screenshot, or export logs"),
                        false, 5200);
                    return;
                }

                micfeedback::VoiceHostBridge bridge;
                bridge.appDir = m_appDir;
                bridge.callTool = [this](const std::string& toolName, winshun::Json args) {
                    return tool(toolName, std::move(args), &m_cancelVoice);
                };
                const micfeedback::VoiceCommandOutcome res = micfeedback::executeVoiceCommand(intent, bridge, zh);
                if (m_history)
                    m_history->add(rawClean, res.summary.empty() ? rawClean : res.summary, false, audio.durationMs,
                        zh ? "语音指令" : "Voice command");
                if (res.ok) {
                    showOverlayDone(res.summary, res.toast.empty() ? 2400 : 4800);
                    if (!res.toast.empty())
                        notifyUser(res.toast);
                } else {
                    showOverlayNotice(res.summary.empty() ? (zh ? "指令执行失败" : "Command failed") : res.summary, true, 4800);
                }
                refresh();
                return;
            }

            // Stage 2: Optional AI Polish (fail-safe: falls back to rawClean on any error).
            std::string finalText = rawClean;
            bool polished = false;
            std::string polishWarn;
            if (polishReq.mode != micfeedback::PolishMode::Off) {
                if (m_overlay) {
                    micfeedback::VoiceBanner b;
                    b.state = micfeedback::VoiceOverlayState::Polishing;
                    b.startedMs = ::GetTickCount64();
                    b.headline = zh ? L"AI 润色中…" : L"AI polishing…";
                    m_overlay->setVoiceBanner(b);
                }
                const auto pRes = micfeedback::polishTextWithLlm(rawClean, polishReq, m_cancelVoice, zh);
                if (pRes.canceled || m_cancelVoice.load(std::memory_order_acquire)) {
                    if (m_overlay)
                        m_overlay->clearVoiceBanner();
                    return;
                }
                if (pRes.ok && !pRes.text.empty()) {
                    finalText = micfeedback::applyLocalPostProcess(
                        pRes.text, dict, cfg.smartSpacing, stripPeriod);
                    if (finalText.empty())
                        finalText = rawClean;
                    polished = (finalText != rawClean);
                } else if (!pRes.error.empty()) {
                    log("warning", "AI polish fallback: " + pRes.error);
                    polishWarn = pRes.error;
                }
            }

            if (m_cancelVoice.load(std::memory_order_acquire)) {
                if (m_overlay)
                    m_overlay->clearVoiceBanner();
                return;
            }

            // Stage 3: Save to local history & inject at cursor.
            const std::string engineTag = cfg.asrProvider == micfeedback::AsrProvider::Local
                ? (zh ? ("本地 " + localModelName(localModel, true)) : ("Local " + localModelName(localModel, false)))
                : providerLabel(cfg.asrProvider, zh);
            if (m_history)
                m_history->add(rawClean, finalText, polished, audio.durationMs, engineTag);

            const micfeedback::InjectOutcome injected = micfeedback::injectDictatedText(finalText, cfg.injectMethod);
            if (injected == micfeedback::InjectOutcome::CopiedElevated) {
                showOverlayNotice(zh ? "目标为管理员窗口，已复制请按 Ctrl+V" : "Elevated window: copied, press Ctrl+V", false);
            } else if (injected == micfeedback::InjectOutcome::Failed) {
                micfeedback::copyTextToClipboard(finalText);
                showOverlayNotice(zh ? "未能自动输入，已复制到剪贴板" : "Could not paste directly; copied to clipboard", false);
            } else if (!polishWarn.empty()) {
                showOverlayNotice(zh ? "已输入原文（AI 润色暂不可用）" : "Inserted raw text (AI polish unavailable)", false);
            } else {
                showOverlayDone(finalText);
            }
            refresh();
        } catch (const std::exception& e) {
            log("warning", std::string("voice pipeline exception: ") + e.what());
            showOverlayNotice(zh ? "语音处理异常，请重试" : "Voice processing error; please retry", true);
        } catch (...) {
            log("warning", "voice pipeline unknown exception");
            showOverlayNotice(zh ? "语音处理异常，请重试" : "Voice processing error; please retry", true);
        }
    }

    void showOverlayDone(const std::string& utf8Text, std::uint64_t durationMs = 1900)
    {
        if (!m_overlay)
            return;
        const ULONGLONG now = ::GetTickCount64();
        micfeedback::VoiceBanner b;
        b.state = micfeedback::VoiceOverlayState::Done;
        b.startedMs = now;
        b.expiresMs = now + durationMs;
        b.headline = winshun::wide(micfeedback::previewExcerpt(utf8Text, 36));
        m_overlay->setVoiceBanner(b);
    }

    void showOverlayNotice(const std::string& utf8Msg, bool isError, std::uint64_t durationMs = 3600)
    {
        if (!m_overlay)
            return;
        const ULONGLONG now = ::GetTickCount64();
        micfeedback::VoiceBanner b;
        b.state = micfeedback::VoiceOverlayState::Notice;
        b.isError = isError;
        b.startedMs = now;
        b.expiresMs = now + durationMs;
        b.headline = winshun::wide(micfeedback::previewExcerpt(utf8Msg, 46));
        m_overlay->setVoiceBanner(b);
    }

    void startModelDownload(micfeedback::LocalModelId id)
    {
        if (!m_localAsr || m_downloading.exchange(true, std::memory_order_acq_rel))
            return;
        joinWorker(m_downloadThread);
        m_downloadingModel.store(id, std::memory_order_release);
        m_cancelDownload.store(false, std::memory_order_release);
        const bool zh = m_chinese.load(std::memory_order_acquire);
        const auto meta = micfeedback::localModelMeta(id);
        const std::string modelName = zh ? meta.nameZh : meta.nameEn;
        status(zh ? ("准备下载本地语音模型 " + modelName + "…") : ("Preparing " + modelName + " download…"),
            0.0, "busy", {{"cancel-download", zh ? "取消下载" : "Cancel"}});

        m_downloadThread = std::thread([this, id, modelName, zh] {
            try {
                const auto res = m_localAsr->downloadModel(
                    id,
                    m_cancelDownload,
                    [this, modelName, zh](const micfeedback::ModelDownloadProgress& p) {
                        const double frac = p.totalBytes > 0
                            ? std::clamp(static_cast<double>(p.doneBytes) / static_cast<double>(p.totalBytes), 0.0, 1.0)
                            : 0.0;
                        const int mbDone = static_cast<int>(p.doneBytes / (1024ull * 1024ull));
                        const int mbTotal = static_cast<int>(p.totalBytes / (1024ull * 1024ull));
                        const std::string text = p.checkingHash
                            ? (zh ? ("正在校验 " + modelName + " SHA-256…") : ("Verifying " + modelName + " SHA-256…"))
                            : (zh ? ("正在下载 " + modelName + "：" + std::to_string(mbDone) + " / " + std::to_string(mbTotal) + " MB")
                                  : ("Downloading " + modelName + ": " + std::to_string(mbDone) + " / " + std::to_string(mbTotal) + " MB"));
                        status(text, frac, "busy", {{"cancel-download", zh ? "取消下载" : "Cancel"}});
                    },
                    zh);
                m_downloading.store(false, std::memory_order_release);
                if (m_shuttingDown.load(std::memory_order_acquire))
                    return;
                if (res.ok) {
                    notifyUser(zh ? ("本地离线语音模型 " + modelName + " 下载完成！")
                                  : (modelName + " offline voice model is ready!"));
                } else if (!res.canceled && !res.error.empty()) {
                    log("warning", "model download failed: " + res.error);
                    notifyUser(res.error);
                }
                publishCardStatus();
                refresh();
            } catch (...) {
                m_downloading.store(false, std::memory_order_release);
                if (!m_shuttingDown.load(std::memory_order_acquire))
                    publishCardStatus();
            }
        });
    }

    void startConnectionTestAsync()
    {
        const bool zh = m_chinese.load(std::memory_order_acquire);
        const micfeedback::Config cfg = snapshotConfig();
        const micfeedback::TermDictionary dict = snapshotDictionary();
        const micfeedback::CloudAsrRequest asrReq = buildCloudAsrRequest(cfg, dict);
        const micfeedback::PolishRequest polishReq = buildPolishRequest(cfg, dict);
        std::thread([this, asrReq, polishReq, zh] {
            try {
                std::atomic_bool localCancel {false};
                const auto res = micfeedback::testVoiceServices(asrReq, polishReq, localCancel, zh);
                if (m_shuttingDown.load(std::memory_order_acquire))
                    return;
                if (res.ok) {
                    showOverlayDone(res.text);
                    notifyUser(res.text);
                } else {
                    showOverlayNotice(res.error, true);
                    notifyUser(res.error);
                }
            } catch (...) {
            }
        }).detach();
    }

    void idleLoop()
    {
        try {
            // Trim one-time startup pages shortly after initialization so idle
            // memory stays minimal (~5-10 MB) until the user actually dictates.
            for (int i = 0; i < 30 && !m_idleStop.load(std::memory_order_acquire); ++i)
                ::Sleep(100);
            if (!m_idleStop.load(std::memory_order_acquire))
                ::SetProcessWorkingSetSize(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));

            while (!m_idleStop.load(std::memory_order_acquire)) {
                for (int i = 0; i < 50 && !m_idleStop.load(std::memory_order_acquire); ++i)
                    ::Sleep(100);
                if (m_idleStop.load(std::memory_order_acquire))
                    break;
                const int idleSec = m_modelIdleSec.load(std::memory_order_acquire);
                if (idleSec >= 0 && m_localAsr && !m_voiceBusy.load(std::memory_order_acquire)
                    && !(m_audio && m_audio->isRecording())) {
                    const std::uint64_t idleMs = static_cast<std::uint64_t>(std::max(idleSec, 5)) * 1000ull;
                    m_localAsr->unloadIfIdle(::GetTickCount64(), idleMs);
                }
            }
        } catch (...) {
        }
    }

    struct LocalModelSelection {
        micfeedback::LocalModelId recommended = micfeedback::LocalModelId::Qwen3Asr06B;
        micfeedback::LocalModelId active = micfeedback::LocalModelId::Qwen3Asr06B;
        bool activeReady = false;
        bool usingFallback = false;
    };

    std::string snapshotUiLocale() const
    {
        const std::lock_guard lock(m_cfgMutex);
        return m_uiLocale;
    }

    micfeedback::LocalModelId recommendedLocalModel(const micfeedback::Config& cfg) const
    {
        const bool hasGpu = m_localAsr && m_localAsr->hasDedicatedGpu();
        return micfeedback::resolveLocalModel(cfg.localModel, cfg.asrLanguage, snapshotUiLocale(), hasGpu);
    }

    LocalModelSelection selectLocalModel(const micfeedback::Config& cfg) const
    {
        LocalModelSelection sel;
        sel.recommended = recommendedLocalModel(cfg);
        sel.active = sel.recommended;
        if (!m_localAsr)
            return sel;
        if (m_localAsr->isModelReady(sel.recommended)) {
            sel.activeReady = true;
            return sel;
        }
        // Seamless transition: if Auto recommends a newer/language-specific model
        // that isn't downloaded yet, keep using an already-downloaded local model
        // (e.g. SenseVoice-Small) so dictation works immediately without waiting.
        if (cfg.localModel == micfeedback::LocalModelChoice::Auto) {
            const auto ready = m_localAsr->readyModels();
            if (!ready.empty()) {
                sel.active = ready.front();
                sel.activeReady = true;
                sel.usingFallback = true;
            }
        }
        return sel;
    }

    std::string activeEngineLabel(const micfeedback::Config& cfg, bool zh) const
    {
        if (cfg.asrProvider == micfeedback::AsrProvider::Local) {
            const LocalModelSelection sel = selectLocalModel(cfg);
            return (zh ? "本地 " : "Local ") + localModelName(sel.active, zh);
        }
        return providerLabel(cfg.asrProvider, zh);
    }

    micfeedback::Config snapshotConfig() const
    {
        const std::lock_guard lock(m_cfgMutex);
        return m_config;
    }

    micfeedback::TermDictionary snapshotDictionary() const
    {
        const std::lock_guard lock(m_cfgMutex);
        return m_dictionary;
    }

    micfeedback::CloudAsrRequest buildCloudAsrRequest(const micfeedback::Config& cfg,
        const micfeedback::TermDictionary& dict) const
    {
        const std::lock_guard lock(m_cfgMutex);
        micfeedback::CloudAsrRequest r;
        r.provider = cfg.asrProvider;
        r.endpoint = m_asrEndpoint;
        r.model = m_asrModel;
        r.apiKey = m_asrApiKey;
        r.language = cfg.asrLanguage;
        r.dictionary = dict;
        return r;
    }

    micfeedback::PolishRequest buildPolishRequest() const
    {
        return buildPolishRequest(snapshotConfig(), snapshotDictionary());
    }

    micfeedback::PolishRequest buildPolishRequest(const micfeedback::Config& cfg,
        const micfeedback::TermDictionary& dict) const
    {
        const std::lock_guard lock(m_cfgMutex);
        micfeedback::PolishRequest r;
        r.mode = cfg.polishMode;
        r.style = cfg.polishStyle;
        r.customInstruction = m_polishCustomPrompt;
        r.endpoint = m_polishEndpoint;
        r.model = m_polishModel;
        r.apiKey = m_polishApiKey;
        r.localPort = m_localModelPort;
        r.dictionary = dict;
        return r;
    }

    micfeedback::AudioStateInfo currentAudioState() const
    {
        const std::lock_guard lock(m_stateMutex);
        return m_audioState;
    }

    micfeedback::ConsumerSummary currentConsumers() const
    {
        const std::lock_guard lock(m_stateMutex);
        return m_consumers;
    }

    static std::string describeConsumers(const micfeedback::ConsumerSummary& c, bool zh)
    {
        if (c.kind == micfeedback::ConsumerKind::None)
            return {};
        if (c.queryFailed)
            return zh ? "无法识别占用程序（系统会话查询失败）" : "Active app unknown (session query failed)";
        if (c.kind == micfeedback::ConsumerKind::Unknown) {
            const std::string hint = !c.apps.empty() && !c.apps.front().displayName.empty()
                ? winshun::utf8(c.apps.front().displayName)
                : "";
            if (!hint.empty())
                return zh ? ("活动会话：" + hint + "（图标不可读/受限）")
                          : ("Active session: " + hint + " (icon unavailable/restricted)");
            return zh ? "存在受限或无法识别的程序使用此麦克风" : "Unidentified or restricted app using this mic";
        }
        std::string names;
        const std::size_t shown = std::min<std::size_t>(c.apps.size(), 3);
        for (std::size_t i = 0; i < shown; ++i) {
            if (i > 0)
                names += zh ? "、" : ", ";
            const std::string n = winshun::utf8(c.apps[i].displayName);
            names += n.empty() ? (zh ? "未知进程" : "Unknown") : n;
        }
        if (c.totalCount > 1) {
            return zh ? ("活动会话(" + std::to_string(c.totalCount) + ")：" + names)
                      : ("Active sessions (" + std::to_string(c.totalCount) + "): " + names);
        }
        return zh ? ("活动会话：" + names) : ("Active session: " + names);
    }

    void onConsumers(const micfeedback::ConsumerSummary& consumers)
    {
        {
            const std::lock_guard lock(m_stateMutex);
            m_consumers = consumers;
        }
        if (m_overlay)
            m_overlay->setConsumers(consumers);
        publishCardStatus();
        refresh();
    }

    void onAudioState(const micfeedback::AudioStateInfo& info)
    {
        {
            const std::lock_guard lock(m_stateMutex);
            m_audioState = info;
        }
        if (m_overlay)
            m_overlay->setAudioStatus(info.status);

        if (info.status == micfeedback::AudioStatus::Error || info.status == micfeedback::AudioStatus::AccessDenied
            || info.status == micfeedback::AudioStatus::InUse) {
            log("warning", "audio state=" + std::to_string(static_cast<int>(info.status)) + " hr=" + hexHr(info.errorCode)
                    + " device=" + winshun::utf8(info.deviceName));
        }
        publishCardStatus();
        refresh();
    }

    bool togglePaused(bool notifyUserBar)
    {
        const bool next = m_audio ? !m_audio->paused() : true;
        setPaused(next, notifyUserBar);
        return next;
    }

    void setPaused(bool paused, bool notifyUserBar)
    {
        if (m_audio)
            m_audio->setPaused(paused);
        if (m_overlay && paused)
            m_overlay->reset();
        if (notifyUserBar) {
            notifyUser(paused ? (chinese() ? "麦克风监听已暂停（已释放麦克风）" : "Microphone monitoring paused (mic released)")
                              : (chinese() ? "麦克风监听已恢复" : "Microphone monitoring resumed"));
        }
        publishCardStatus();
        refresh();
    }

    Items deviceChoiceItems() const
    {
        const bool zh = chinese();
        Items items;
        Item autoRow("pick-auto",
            zh ? "跟随系统默认麦克风（推荐）" : "Follow system default microphone (recommended)",
            m_deviceId.empty() ? (zh ? "当前使用 · 插拔耳机后自动切换" : "Currently active · auto-switches on plug/unplug")
                               : (zh ? "按设置里的默认/通信角色自动跟随" : "Follow Windows default / communications role automatically"));
        autoRow.icon = kMicIcon;
        items.push_back(autoRow);

        const auto devices = m_audio ? m_audio->listDevices() : std::vector<micfeedback::CaptureDevice> {};
        for (const auto& d : devices) {
            const std::string idUtf8 = winshun::utf8(d.id);
            const std::string nameUtf8 = winshun::utf8(d.name).empty() ? idUtf8 : winshun::utf8(d.name);
            const bool pinned = !m_deviceId.empty() && m_deviceId == d.id;
            std::string sub;
            if (pinned)
                sub = zh ? "当前指定" : "Currently selected";
            if (d.isDefaultConsole)
                sub += (sub.empty() ? "" : " · ") + std::string(zh ? "系统默认" : "Default");
            if (d.isDefaultComms)
                sub += (sub.empty() ? "" : " · ") + std::string(zh ? "通信默认" : "Communications");
            if (sub.empty())
                sub = zh ? "Enter 选择此本机麦克风（共享模式，不抢占其他程序）"
                         : "Enter to select this local microphone (shared mode)";

            Item row("pick-dev:" + idUtf8, nameUtf8, sub);
            row.icon = kMicIcon;
            row.data = Json::Object {{"deviceId", idUtf8}, {"deviceName", nameUtf8}};
            items.push_back(row);
        }
        if (devices.empty()) {
            Item none("no-devs", zh ? "未找到活动的本机录音设备" : "No active local capture devices found",
                zh ? "请检查麦克风连接或 Windows 声音设置" : "Check microphone connections or Windows Sound settings");
            none.icon = kProblemIcon;
            none.valid = false;
            items.push_back(none);
        }
        return items;
    }

    void selectDevice(const std::wstring& deviceId)
    {
        m_deviceId = deviceId;
        if (m_audio)
            m_audio->setDeviceId(m_deviceId);
        updateSettings(Json::Object {{"deviceId", winshun::utf8(m_deviceId)}});
        publishCardStatus();
        refresh();
    }

    void applyModeRuntime()
    {
        if (m_overlay)
            m_overlay->setConfig(m_config);
        if (m_audio) {
            m_audio->setStandbyWhenIdle(m_config.mode == micfeedback::PluginMode::Dictate);
            m_audio->setPreRollEnabled(m_config.mode == micfeedback::PluginMode::Both);
        }
        if (m_trigger)
            m_trigger->setEnabled(m_config.mode != micfeedback::PluginMode::Detect, m_config.triggerKey, m_config.doubleTapLock,
                m_config.commandKey);
    }

    void applyConfig()
    {
        const Json& s = settings();
        micfeedback::Config cfg;
        cfg.mode = micfeedback::parsePluginMode(s["mode"].toString());
        cfg.displayMode = micfeedback::parseDisplayMode(s["displayMode"].toString());
        cfg.visualStyle = micfeedback::parseVisualStyle(s["visualStyle"].toString());
        cfg.sensitivity = micfeedback::parseSensitivity(s["sensitivity"].toString());
        cfg.deviceRole = micfeedback::parseDeviceRole(s["deviceRole"].toString());
        cfg.monitor = micfeedback::parseMonitorMode(s["monitor"].toString());
        cfg.bottomMargin = s["bottomMargin"].isNumber() ? static_cast<int>(s["bottomMargin"].toInt()) : 18;
        cfg.showLabel = s["showLabel"].isBool() && s["showLabel"].toBool();
        cfg.showAppIcon = !s["showAppIcon"].isBool() || s["showAppIcon"].toBool();

        cfg.triggerKey = micfeedback::parseTriggerKey(s["triggerKey"].toString());
        cfg.commandKey = micfeedback::parseCommandKey(s["commandKey"].toString());
        cfg.commandWakeWord = !s["commandWakeWord"].isBool() || s["commandWakeWord"].toBool();
        cfg.commandWakeWords = (s.has("commandWakeWords") && s["commandWakeWords"].isString())
            ? s["commandWakeWords"].toString()
            : std::string(micfeedback::kDefaultWakeWords);
        cfg.commandAiFallback = !s["commandAiFallback"].isBool() || s["commandAiFallback"].toBool();
        cfg.doubleTapLock = !s["doubleTapLock"].isBool() || s["doubleTapLock"].toBool();
        const std::string autoStopStr = s["lockedAutoStopSec"].toString();
        cfg.lockedAutoStopSec = autoStopStr == "2" ? 2 : (autoStopStr == "3" ? 3 : (autoStopStr == "5" ? 5 : 0));
        cfg.soundCue = !s["soundCue"].isBool() || s["soundCue"].toBool();
        cfg.asrProvider = micfeedback::parseAsrProvider(s["asrProvider"].toString());
        cfg.localModel = micfeedback::parseLocalModelChoice(s["localModel"].toString());
        cfg.asrLanguage = s["asrLanguage"].toString().empty() ? "auto" : s["asrLanguage"].toString();
        const std::string modelIdleStr = s["modelIdleSec"].toString();
        cfg.modelIdleSec = modelIdleStr == "never" ? -1
            : (modelIdleStr == "0" ? 0
                : (modelIdleStr == "30" ? 30 : (modelIdleStr == "300" ? 300 : (modelIdleStr == "600" ? 600 : 60))));
        cfg.polishMode = micfeedback::parsePolishMode(s["polishMode"].toString());
        cfg.polishStyle = micfeedback::parsePolishStyle(s["polishStyle"].toString());
        cfg.injectMethod = micfeedback::parseInjectMethod(s["injectMethod"].toString());
        cfg.appAwareFormat = !s["appAwareFormat"].isBool() || s["appAwareFormat"].toBool();
        cfg.stripTrailingPeriod = s["stripTrailingPeriod"].isBool() && s["stripTrailingPeriod"].toBool();
        cfg.smartSpacing = !s["smartSpacing"].isBool() || s["smartSpacing"].toBool();

        m_lockedAutoStopSec.store(cfg.lockedAutoStopSec, std::memory_order_release);
        m_modelIdleSec.store(cfg.modelIdleSec, std::memory_order_release);
        m_sensitivity.store(cfg.sensitivity, std::memory_order_release);

        {
            const std::lock_guard lock(m_cfgMutex);
            m_config = cfg;
            m_asrEndpoint = s["asrEndpoint"].toString();
            m_asrModel = s["asrModel"].toString();
            m_asrApiKey = s["asrKey"].toString();
            m_polishEndpoint = s["polishEndpoint"].toString();
            m_polishModel = s["polishModel"].toString();
            m_polishApiKey = s["polishKey"].toString();
            m_polishCustomPrompt = s["polishPrompt"].toString();
            m_localModelPort = s["localModelPort"].isNumber() ? static_cast<int>(s["localModelPort"].toInt()) : 39281;
            m_dictionary = micfeedback::parseTermDictionary(s["customTerms"].toString());
        }
        m_deviceId = winshun::wide(s["deviceId"].toString());
        applyModeRuntime();
    }

    void applyLook()
    {
        micfeedback::Look l;
        l.dark = theme() == "dark";
        l.chinese = chinese();
        l.rounded = appearance()["corners"].toString() != "square";
        const std::string resolvedFont = appearance()["resolvedUiFont"].toString();
        if (!resolvedFont.empty())
            l.fontFamily = winshun::wide(resolvedFont);
        const Json& native = appearance()["nativeLook"];
        if (native.isObject()) {
            if (native["rounded"].isBool())
                l.rounded = native["rounded"].toBool();
            if (!native["dark"].isBool() || native["dark"].toBool() == l.dark) {
                l.accent = micfeedback::argbOf(native["accent"].toString());
                l.accentFill = micfeedback::argbOf(native["accentFill"].toString());
                l.dangerFill = micfeedback::argbOf(native["dangerFill"].toString());
                l.background = micfeedback::argbOf(native["background"].toString());
                l.edge = micfeedback::argbOf(native["windowEdge"].toString());
                l.text = micfeedback::argbOf(native["text"].toString());
                l.subtext = micfeedback::argbOf(native["subtext"].toString());
            }
        }
        if (m_overlay)
            m_overlay->setLook(l);
    }

    void applyHotkeys()
    {
        const std::string pauseKey = winshun::trim(settings()["hotkey"].toString());
        const std::string dictateKey = (m_config.mode != micfeedback::PluginMode::Detect
                                           && m_config.triggerKey == micfeedback::TriggerKey::CustomHotkey)
            ? winshun::trim(settings()["dictateHotkey"].toString())
            : std::string {};
        const std::string cmdKey = (m_config.mode != micfeedback::PluginMode::Detect
                                       && m_config.commandKey == micfeedback::TriggerKey::CustomHotkey)
            ? winshun::trim(settings()["commandHotkey"].toString())
            : std::string {};

        if (pauseKey == m_pauseHotkey && dictateKey == m_dictateHotkey && cmdKey == m_commandHotkey)
            return;
        m_pauseHotkey = pauseKey;
        m_dictateHotkey = dictateKey;
        m_commandHotkey = cmdKey;

        std::vector<std::string> keys;
        if (!pauseKey.empty())
            keys.push_back(pauseKey);
        if (!dictateKey.empty() && dictateKey != pauseKey)
            keys.push_back(dictateKey);
        if (!cmdKey.empty() && cmdKey != pauseKey && cmdKey != dictateKey)
            keys.push_back(cmdKey);

        const auto refused = registerHotkeys(keys);
        for (const auto& [k, code] : refused)
            log("warning", "hotkey " + k + " could not be registered: " + std::to_string(code));
    }

    void publishCardStatus()
    {
        if (m_downloading.load(std::memory_order_acquire))
            return;

        const bool zh = m_chinese.load(std::memory_order_acquire);
        const micfeedback::Config cfg = snapshotConfig();
        const micfeedback::AudioStateInfo info = currentAudioState();
        const std::string dev = winshun::utf8(info.deviceName);
        const bool voiceEnabled = cfg.mode != micfeedback::PluginMode::Detect;
        const LocalModelSelection modelSel = selectLocalModel(cfg);
        const bool localNeedsModel = voiceEnabled && cfg.asrProvider == micfeedback::AsrProvider::Local && !modelSel.activeReady;
        const std::string trig = triggerKeyLabel(cfg.triggerKey, m_dictateHotkey, zh);
        const std::string eng = activeEngineLabel(cfg, zh);

        std::string text;
        std::string tone = "ok";
        std::vector<std::pair<std::string, std::string>> buttons;

        if (localNeedsModel) {
            const auto recMeta = micfeedback::localModelMeta(modelSel.recommended);
            const std::string recName = zh ? recMeta.nameZh : recMeta.nameEn;
            text = zh ? ("已按当前语言推荐本地模型：" + recName + "（" + recMeta.sizeLabel + " · "
                             + localModelReason(modelSel.recommended, true) + "）")
                      : ("Recommended local model for your language: " + recName + " (" + recMeta.sizeLabel + " · "
                             + localModelReason(modelSel.recommended, false) + ")");
            tone = "warn";
            buttons.push_back({"download-model", zh ? ("下载 " + recName) : ("Download " + recName)});
            if (cfg.localModel == micfeedback::LocalModelChoice::Auto
                && modelSel.recommended != micfeedback::LocalModelId::SenseVoiceSmall) {
                buttons.push_back({"download-lite", zh ? "轻量 228MB" : "Lite 228MB"});
            }
            buttons.push_back({"preview", zh ? "预览波形" : "Preview"});
            status(text, -1, tone, buttons);
            return;
        }

        const bool localUpgradeOffer = voiceEnabled && cfg.asrProvider == micfeedback::AsrProvider::Local && modelSel.usingFallback;
        const auto recMeta = micfeedback::localModelMeta(modelSel.recommended);
        const std::string upgradeNote = localUpgradeOffer
            ? (zh ? (" · 可升级推荐模型 " + std::string(recMeta.nameZh)) : (" · upgrade available: " + std::string(recMeta.nameEn)))
            : "";

        if (voiceEnabled && cfg.triggerKey == micfeedback::TriggerKey::CustomHotkey && m_dictateHotkey.empty()) {
            text = zh ? "已选「自定义组合快捷键」但尚未录制按键，请在下方设置快捷键"
                      : "Custom shortcut selected but empty — record a shortcut below";
            tone = "warn";
            buttons = {{"preview", zh ? "预览波形" : "Preview"}};
            status(text, -1, tone, buttons);
            return;
        }

        if (voiceEnabled && cfg.asrProvider != micfeedback::AsrProvider::Local) {
            const auto cloudReq = buildCloudAsrRequest(cfg, {});
            const std::string url = micfeedback::resolveAsrUrl(cloudReq.provider, cloudReq.endpoint);
            const bool isLocalUrl = url.find("127.0.0.1") != std::string::npos || url.find("localhost") != std::string::npos;
            if (cloudReq.apiKey.empty() && !isLocalUrl) {
                text = zh ? ("已选" + eng + "，还需在下方填写 API 密钥才能语音输入")
                          : (eng + " selected — enter your API key below to enable voice input");
                tone = "warn";
                buttons = {{"preview", zh ? "预览波形" : "Preview"}};
                status(text, -1, tone, buttons);
                return;
            }
        }

        const bool singleKeyNonAdmin = voiceEnabled
            && cfg.triggerKey != micfeedback::TriggerKey::CustomHotkey
            && !micfeedback::isSelfElevated();
        const std::string adminNote = singleKeyNonAdmin
            ? (zh ? " · 管理员窗口内需组合快捷键或管理员运行 Win顺" : " · admin windows need shortcut or admin WinShun")
            : (voiceEnabled && micfeedback::isSelfElevated() ? (zh ? " · 支持管理员窗口" : " · admin windows supported") : "");

        switch (info.status) {
        case micfeedback::AudioStatus::Standby:
            text = zh ? ("语音输入待命（按住 " + trig + " 说话 · " + eng + upgradeNote + " · 空闲不占麦" + adminNote + "）")
                      : ("Voice input ready (Hold " + trig + " · " + eng + upgradeNote + " · mic idle" + adminNote + ")");
            tone = "ok";
            if (localUpgradeOffer)
                buttons.push_back({"download-model", zh ? ("下载 " + std::string(recMeta.nameZh)) : ("Download " + std::string(recMeta.nameEn))});
            buttons.push_back({"preview", zh ? "预览波形" : "Preview"});
            break;
        case micfeedback::AudioStatus::Active: {
            const std::string who = describeConsumers(currentConsumers(), zh);
            if (voiceEnabled) {
                text = zh ? ("监听中 · 按住 " + trig + " 语音输入（" + eng + upgradeNote + "）"
                                 + (who.empty() ? "" : " · " + who) + adminNote)
                          : ("Active · Hold " + trig + " to dictate (" + eng + upgradeNote + ")"
                                 + (who.empty() ? "" : " · " + who) + adminNote);
            } else {
                text = zh ? ("仅本地检测：" + (dev.empty() ? "默认麦克风" : dev)
                                 + (who.empty() ? "" : " · " + who) + "（不录音不上传）")
                          : ("Local monitor only: " + (dev.empty() ? "Default mic" : dev)
                                 + (who.empty() ? "" : " · " + who));
            }
            tone = "ok";
            if (localUpgradeOffer)
                buttons.push_back({"download-model", zh ? ("下载 " + std::string(recMeta.nameZh)) : ("Download " + std::string(recMeta.nameEn))});
            buttons.push_back({"pause", zh ? "暂停" : "Pause"});
            buttons.push_back({"preview", zh ? "预览波形" : "Preview"});
            break;
        }
        case micfeedback::AudioStatus::Muted:
            text = zh ? ("本机麦克风已静音：" + (dev.empty() ? "默认设备" : dev))
                      : ("Local microphone muted: " + (dev.empty() ? "Default device" : dev));
            tone = "warn";
            buttons = {{"pause", zh ? "暂停" : "Pause"}, {"preview", zh ? "预览波形" : "Preview"}};
            break;
        case micfeedback::AudioStatus::Paused:
            text = zh ? "已暂停监听（已释放麦克风）" : "Monitoring paused (microphone released)";
            tone = "idle";
            buttons = {{"resume", zh ? "恢复监听" : "Resume"}, {"preview", zh ? "预览波形" : "Preview"}};
            break;
        case micfeedback::AudioStatus::NoDevice:
            text = zh ? "未检测到可用的本机麦克风" : "No local microphone detected";
            tone = "warn";
            buttons = {{"preview", zh ? "预览波形" : "Preview"}};
            break;
        case micfeedback::AudioStatus::SelectedMissing:
            text = zh ? ("指定的本机麦克风已断开" + (dev.empty() ? "" : "：" + dev))
                      : ("Selected local mic disconnected" + (dev.empty() ? "" : ": " + dev));
            tone = "warn";
            buttons = {{"use-default", zh ? "改用默认" : "Use default"}, {"preview", zh ? "预览波形" : "Preview"}};
            break;
        case micfeedback::AudioStatus::AccessDenied:
            text = zh ? "无麦克风访问权限：请在 Windows 隐私设置中允许桌面应用使用麦克风"
                      : "Microphone access denied: allow desktop apps in Windows Privacy settings";
            tone = "error";
            buttons = {{"preview", zh ? "预览波形" : "Preview"}};
            break;
        case micfeedback::AudioStatus::InUse:
            text = zh ? "本机麦克风被其他程序独占占用" : "Local microphone is held in exclusive mode";
            tone = "warn";
            buttons = {{"pause", zh ? "暂停" : "Pause"}, {"preview", zh ? "预览波形" : "Preview"}};
            break;
        case micfeedback::AudioStatus::Starting:
            text = zh ? "正在连接本机麦克风…" : "Connecting to local microphone…";
            tone = "busy";
            buttons = {{"preview", zh ? "预览波形" : "Preview"}};
            break;
        case micfeedback::AudioStatus::Error:
            text = zh ? ("无法读取本机麦克风（错误码 " + hexHr(info.errorCode) + "）")
                      : ("Could not read local microphone (" + hexHr(info.errorCode) + ")");
            tone = "error";
            buttons = {{"preview", zh ? "预览波形" : "Preview"}};
            break;
        }
        status(text, -1, tone, buttons);
    }

    mutable std::mutex m_cfgMutex;
    micfeedback::Config m_config {};
    std::string m_uiLocale = "zh";
    std::string m_asrEndpoint;
    std::string m_asrModel;
    std::string m_asrApiKey;
    std::string m_polishEndpoint;
    std::string m_polishModel;
    std::string m_polishApiKey;
    std::string m_polishCustomPrompt;
    int m_localModelPort = 39281;
    micfeedback::TermDictionary m_dictionary;

    std::filesystem::path m_appDir;
    std::wstring m_deviceId;
    std::string m_pauseHotkey = "\x01";
    std::string m_dictateHotkey = "\x01";
    std::string m_commandHotkey = "\x01";
    std::atomic<bool> m_chinese {true};
    std::atomic<bool> m_shuttingDown {false};
    std::atomic<bool> m_voiceBusy {false};
    std::atomic<bool> m_cancelVoice {false};
    std::atomic<bool> m_downloading {false};
    std::atomic<micfeedback::LocalModelId> m_downloadingModel {micfeedback::LocalModelId::Qwen3Asr06B};
    std::atomic<bool> m_cancelDownload {false};
    std::atomic<bool> m_idleStop {false};
    std::atomic<bool> m_lockedRecording {false};
    std::atomic<bool> m_commandRecording {false};
    std::atomic<bool> m_lockedSpeechSeen {false};
    std::atomic<bool> m_lockedAutoStopFired {false};
    std::atomic<std::uint64_t> m_lockedLastVoiceMs {0};
    std::atomic<int> m_lockedAutoStopSec {0};
    std::atomic<int> m_modelIdleSec {60};
    std::atomic<micfeedback::Sensitivity> m_sensitivity {micfeedback::Sensitivity::Medium};

    std::unique_ptr<micfeedback::Overlay> m_overlay;
    std::unique_ptr<micfeedback::LocalAsr> m_localAsr;
    std::unique_ptr<micfeedback::HistoryStore> m_history;
    std::unique_ptr<micfeedback::VoiceTrigger> m_trigger;
    std::unique_ptr<micfeedback::AudioInput> m_audio;

    std::thread m_voiceThread;
    std::thread m_downloadThread;
    std::thread m_idleThread;

    mutable std::mutex m_stateMutex;
    micfeedback::AudioStateInfo m_audioState {};
    micfeedback::ConsumerSummary m_consumers {};
};

} // namespace

int main()
{
    ::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    VoiceMicPlugin plugin;
    return plugin.serve();
}
