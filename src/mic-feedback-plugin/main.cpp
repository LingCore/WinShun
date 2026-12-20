// WinShunMicFeedback.exe: the winshun.mic-feedback plugin (package/, "麦克风反馈").
// A resident C++ plugin on the single-header SDK (src/plugins-sdk/winshun.h):
// monitors the local default microphone via WASAPI and renders a live waveform
// at the bottom of the screen when you speak, purely as local input feedback.
// Never records, saves, or uploads audio, and never claims any application
// received or understood your speech.

#include "winshun.h"

#include "AudioInput.h"
#include "Meter.h"
#include "Overlay.h"

#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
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

std::string hexHr(HRESULT hr)
{
    char buf[16] {};
    std::snprintf(buf, sizeof buf, "0x%08X", static_cast<unsigned int>(hr));
    return buf;
}

class MicFeedbackPlugin : public winshun::Plugin {
protected:
    std::string name() const override { return "winshun.mic-feedback"; }

    void initialized() override
    {
        m_chinese.store(chinese(), std::memory_order_release);
        m_overlay = std::make_unique<micfeedback::Overlay>();
        applyLook();
        applyConfig();
        applyHotkey();
        m_audio = std::make_unique<micfeedback::AudioInput>(
            [this](micfeedback::SampleStats stats, std::uint64_t nowMs) {
                if (m_overlay)
                    m_overlay->pushSample(stats, nowMs);
            },
            [this](const micfeedback::AudioStateInfo& info) { onAudioState(info); },
            [this](const micfeedback::ConsumerSummary& consumers) { onConsumers(consumers); });
        m_audio->setRole(m_config.deviceRole);
        m_audio->setDeviceId(m_deviceId);
        publishCardStatus();
    }

    void settingsChanged(const Json&) override
    {
        const micfeedback::DeviceRole oldRole = m_config.deviceRole;
        const std::wstring oldDevice = m_deviceId;
        applyConfig();
        if (m_audio && m_config.deviceRole != oldRole)
            m_audio->setRole(m_config.deviceRole);
        if (m_audio && m_deviceId != oldDevice)
            m_audio->setDeviceId(m_deviceId);
        applyHotkey();
        publishCardStatus();
    }

    void appearanceChanged() override
    {
        m_chinese.store(chinese(), std::memory_order_release);
        applyLook();
        publishCardStatus();
    }

    void shuttingDown() override
    {
        // Stop audio capture first so Windows releases the microphone stream
        // immediately before the process exits.
        m_audio.reset();
        m_overlay.reset();
    }

    void hotkey(const std::string&) override
    {
        togglePaused(true);
    }

    Items query(const Query&) override
    {
        const bool zh = chinese();
        const micfeedback::AudioStateInfo info = currentAudioState();
        const micfeedback::MeterSnapshot snap = m_overlay ? m_overlay->snapshot() : micfeedback::MeterSnapshot {};
        const std::string dev = winshun::utf8(info.deviceName);
        const bool paused = info.status == micfeedback::AudioStatus::Paused;

        Items items;

        // 1. Live local microphone status row (read-only informational row).
        std::string title;
        std::string subtitle;
        std::string icon = kWaveIcon;
        switch (info.status) {
        case micfeedback::AudioStatus::Active: {
            const std::string meter = micfeedback::meterGlyphs(snap.level);
            title = zh ? ("本机麦克风输入正常  " + meter + (snap.speaking ? " · 检测到声音" : " · 安静"))
                       : ("Local mic active  " + meter + (snap.speaking ? " · Voice detected" : " · Quiet"));
            const std::string who = describeConsumers(currentConsumers(), zh);
            subtitle = (dev.empty() ? (zh ? "默认麦克风" : "Default microphone") : dev)
                + (who.empty() ? "" : " · " + who)
                + (zh ? " · 仅本地显示，不录制上传，不代表任何应用已收到语音"
                      : " · Local visual only; never recorded/uploaded; does not prove any app received speech");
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
            title = zh ? "麦克风反馈已暂停（未占用麦克风）" : "Microphone feedback is paused (mic released)";
            subtitle = zh ? "按下方「恢复监听」重新开启屏幕底部实时波形"
                          : "Choose Resume monitoring below to restart the bottom waveform";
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
                + (zh ? "重新插回后会自动恢复，或在下方「选择监听的麦克风」切换为系统默认"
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
            subtitle = zh ? "仅在本地实时显示输入波形，不录制或上传" : "Local visualization only; never recorded or uploaded";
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
        Item statusRow("status", title, subtitle);
        statusRow.icon = icon;
        statusRow.valid = false;
        items.push_back(statusRow);

        // 2. Pause / Resume monitoring.
        Item toggleMonitor("toggle-monitor",
            paused ? (zh ? "恢复麦克风监听" : "Resume microphone monitoring")
                   : (zh ? "暂停麦克风监听" : "Pause microphone monitoring"),
            paused ? (zh ? "重新开启本机麦克风输入实时波形反馈" : "Restart live bottom waveform feedback")
                   : (zh ? "停止读取并释放本机麦克风，隐藏底部波形" : "Stop reading and release the local microphone"));
        toggleMonitor.icon = paused ? kMicIcon : kMicOffIcon;
        toggleMonitor.favorite = true;
        items.push_back(toggleMonitor);

        // 3. Switch display mode (speaking only <-> always visible).
        const bool always = m_config.displayMode == micfeedback::DisplayMode::Always;
        Item toggleMode("toggle-mode",
            always ? (zh ? "切换为：仅说话时显示波形" : "Switch to: show only while speaking")
                   : (zh ? "切换为：始终在屏幕底部显示波形" : "Switch to: always show at bottom of screen"),
            always ? (zh ? "当前：始终显示 · 说话时波形跳动，安静时保持平线" : "Current: Always shown")
                   : (zh ? "当前：仅说话时显示 · 检测到本机声音自动出现，停顿约 1 秒后淡出"
                         : "Current: Show while speaking · fades out ~1 s after speech stops"));
        toggleMode.icon = kWaveIcon;
        toggleMode.favorite = true;
        items.push_back(toggleMode);

        // 4. Choose local microphone input source (auto default vs specific device).
        Item pickDevice("choose-device",
            zh ? "选择监听的本机麦克风…" : "Choose local microphone…",
            m_deviceId.empty()
                ? (zh ? ("当前：跟随系统默认" + (dev.empty() ? "" : "（" + dev + "）"))
                      : ("Current: Follow system default" + (dev.empty() ? "" : " (" + dev + ")")))
                : (zh ? ("当前指定：" + (dev.empty() ? "已断开设备" : dev) + " · Enter 切换或恢复默认")
                      : ("Pinned: " + (dev.empty() ? "Disconnected device" : dev) + " · Enter to switch")));
        pickDevice.icon = kMicIcon;
        items.push_back(pickDevice);

        // 5. Preview waveform animation (helpful for positioning / theme check).
        Item preview("preview",
            zh ? "预览屏幕底部波形（2 秒）" : "Preview bottom waveform (2 s)",
            zh ? "播放一段模拟动画以检查位置与外观（标注为「预览波形」，非真实麦克风输入）"
               : "Show a 2-second synthetic wave to verify placement and look (labeled Preview, not live mic)");
        preview.icon = kWaveIcon;
        preview.favorite = true;
        items.push_back(preview);

        // 5. Open this plugin's settings card (if host supports winshun:settings).
        if (capabilities()["settingsLinks"].toBool()) {
            Item openSettings("settings",
                zh ? "打开麦克风反馈设置" : "Open microphone feedback settings",
                zh ? "调整灵敏度、显示模式、屏幕位置、底边距与快捷键"
                   : "Adjust sensitivity, display mode, monitor, bottom margin, and shortcut");
            openSettings.icon = kSettingsIcon;
            openSettings.open = Json::Object {{"url", "winshun:settings"}};
            items.push_back(openSettings);
        }

        return items;
    }

    Json queryResult(const Query& q) override
    {
        // Refresh once per second while the launcher list stays open so the user
        // sees live microphone status and level right inside the command list.
        return Json::Object {{"items", winshun::itemsJson(query(q))}, {"rerun", 1}};
    }

    Effects action(const ActionRequest& a) override
    {
        if (a.trigger == "status") {
            if (a.action == "pause") {
                setPaused(true, false);
                return {winshun::effect::notify(chinese() ? "已暂停本机麦克风监听" : "Paused local microphone monitoring")};
            }
            if (a.action == "resume") {
                setPaused(false, false);
                return {winshun::effect::notify(chinese() ? "已恢复本机麦克风监听" : "Resumed local microphone monitoring")};
            }
            if (a.action == "use-default") {
                selectDevice({});
                return {winshun::effect::notify(chinese() ? "已切换为跟随系统默认麦克风" : "Switched to system default microphone")};
            }
            if (a.action == "preview") {
                if (m_overlay)
                    m_overlay->startPreview();
                return {winshun::effect::notify(chinese() ? "正在屏幕底部预览波形" : "Previewing bottom waveform")};
            }
            return {};
        }

        if (!a.action.empty() && a.action != "default")
            return {};

        const std::string id = a.item["id"].toString();
        if (id == "toggle-monitor") {
            const bool nowPaused = togglePaused(false);
            return {winshun::effect::notify(nowPaused
                        ? (chinese() ? "已暂停麦克风监听并释放设备" : "Paused and released local microphone")
                        : (chinese() ? "已恢复麦克风监听" : "Resumed local microphone monitoring")),
                winshun::effect::hide()};
        }
        if (id == "toggle-mode") {
            const bool toAlways = m_config.displayMode != micfeedback::DisplayMode::Always;
            m_config.displayMode = toAlways ? micfeedback::DisplayMode::Always : micfeedback::DisplayMode::Speaking;
            if (m_overlay)
                m_overlay->setConfig(m_config);
            updateSettings(Json::Object {{"displayMode", toAlways ? "always" : "speaking"}});
            return {winshun::effect::notify(toAlways
                        ? (chinese() ? "波形显示模式：始终显示" : "Display mode: Always show")
                        : (chinese() ? "波形显示模式：仅说话时显示" : "Display mode: Show while speaking")),
                winshun::effect::hide()};
        }
        if (id == "choose-device") {
            return {winshun::effect::replace(deviceChoiceItems()), winshun::effect::keep()};
        }
        if (id == "pick-auto") {
            selectDevice({});
            return {winshun::effect::notify(chinese() ? "已切换为跟随系统默认麦克风" : "Following system default microphone"),
                winshun::effect::hide()};
        }
        if (id.starts_with("pick-dev:")) {
            const std::string devId = a.item["data"]["deviceId"].toString();
            const std::string devName = a.item["data"]["deviceName"].toString();
            selectDevice(winshun::wide(devId));
            return {winshun::effect::notify(chinese() ? ("已选择本机麦克风：" + devName) : ("Selected local mic: " + devName)),
                winshun::effect::hide()};
        }
        if (id == "preview") {
            if (m_overlay)
                m_overlay->startPreview();
            return {winshun::effect::notify(chinese() ? "正在屏幕底部预览波形（模拟动画）" : "Previewing waveform at bottom of screen"),
                winshun::effect::hide()};
        }
        return {winshun::effect::hide()};
    }

private:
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
        log("info", "consumers kind=" + std::to_string(static_cast<int>(consumers.kind))
                + " count=" + std::to_string(consumers.totalCount)
                + " primary=" + (consumers.apps.empty() ? std::string("<none>") : winshun::utf8(consumers.apps.front().displayName)));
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
        } else if (info.status == micfeedback::AudioStatus::Active || info.status == micfeedback::AudioStatus::Paused) {
            log("info", "audio state=" + std::to_string(static_cast<int>(info.status)) + " device=" + winshun::utf8(info.deviceName));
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
            notifyUser(paused ? (chinese() ? "麦克风反馈已暂停（已释放麦克风）" : "Microphone feedback paused (mic released)")
                              : (chinese() ? "麦克风反馈已恢复监听" : "Microphone feedback monitoring resumed"));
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
                sub = zh ? "Enter 仅监听此本机输入设备（共享模式，不抢占其他程序）"
                         : "Enter to monitor this local input device (shared mode, non-exclusive)";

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

    void applyConfig()
    {
        const Json& s = settings();
        micfeedback::Config cfg;
        cfg.displayMode = micfeedback::parseDisplayMode(s["displayMode"].toString());
        cfg.visualStyle = micfeedback::parseVisualStyle(s["visualStyle"].toString());
        cfg.sensitivity = micfeedback::parseSensitivity(s["sensitivity"].toString());
        cfg.deviceRole = micfeedback::parseDeviceRole(s["deviceRole"].toString());
        cfg.monitor = micfeedback::parseMonitorMode(s["monitor"].toString());
        cfg.bottomMargin = s["bottomMargin"].isNumber() ? static_cast<int>(s["bottomMargin"].toInt()) : 18;
        cfg.showLabel = s["showLabel"].isBool() && s["showLabel"].toBool();
        cfg.showAppIcon = !s["showAppIcon"].isBool() || s["showAppIcon"].toBool();
        m_config = cfg;
        m_deviceId = winshun::wide(s["deviceId"].toString());
        if (m_overlay)
            m_overlay->setConfig(m_config);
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

    void applyHotkey()
    {
        const std::string key = winshun::trim(settings()["hotkey"].toString());
        if (key == m_hotkey)
            return;
        m_hotkey = key;
        const auto refused = registerHotkeys(key.empty() ? std::vector<std::string> {} : std::vector<std::string> {key});
        if (const auto found = refused.find(key); !key.empty() && found != refused.end()) {
            log("warning", "hotkey " + key + " could not be registered: " + std::to_string(found->second));
        }
    }

    void publishCardStatus()
    {
        const bool zh = m_chinese.load(std::memory_order_acquire);
        const micfeedback::AudioStateInfo info = currentAudioState();
        const std::string dev = winshun::utf8(info.deviceName);
        std::string text;
        std::string tone = "ok";
        std::vector<std::pair<std::string, std::string>> buttons;

        switch (info.status) {
        case micfeedback::AudioStatus::Active: {
            const std::string who = describeConsumers(currentConsumers(), zh);
            text = zh ? ("监听本机麦克风：" + (dev.empty() ? "默认设备" : dev) + (who.empty() ? "" : " · " + who)
                             + "（仅本地显示，不录制上传）")
                      : ("Monitoring local mic: " + (dev.empty() ? "Default device" : dev) + (who.empty() ? "" : " · " + who)
                             + " (local display only)");
            tone = "ok";
            buttons = {{"pause", zh ? "暂停" : "Pause"}, {"preview", zh ? "预览波形" : "Preview"}};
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

    micfeedback::Config m_config {};
    std::wstring m_deviceId;
    std::string m_hotkey = "\x01";
    std::atomic<bool> m_chinese {true};
    std::unique_ptr<micfeedback::Overlay> m_overlay;
    std::unique_ptr<micfeedback::AudioInput> m_audio;
    mutable std::mutex m_stateMutex;
    micfeedback::AudioStateInfo m_audioState {};
    micfeedback::ConsumerSummary m_consumers {};
};

} // namespace

int main()
{
    ::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    MicFeedbackPlugin plugin;
    return plugin.serve();
}
