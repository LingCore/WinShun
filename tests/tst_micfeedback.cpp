// Tests for winshun.mic-feedback (src/mic-feedback-plugin):
// - local audio RMS/peak measurement, noise gating, voice hold, and waveform bar history (Meter)
// - bottom-of-screen overlay placement & DPI clamping, color parsing (Overlay)
// - manifest schema & minimal permissions check (package/plugin.json)
// - real WinShunMicFeedback.exe JSON-RPC lifecycle (initialize, query, actions, settings, shutdown)

#include "Meter.h"
#include "Overlay.h"
#include "SessionMonitor.h"
#include "Manifest.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

#include <cmath>
#include <deque>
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
        cfg.displayMode = DisplayMode::Speaking;
        cfg.sensitivity = Sensitivity::Medium;
        meter.setConfig(cfg);
        meter.setAudioStatus(AudioStatus::Active);

        // Background silence stays hidden in Speaking mode.
        meter.pushSample({0.0005f, 0.0008f}, 1000);
        MeterSnapshot snap = meter.snapshot(1000);
        QVERIFY(!snap.speaking);
        QVERIFY(!snap.visible);

        // Normal speech activates speaking & visibility and fills the rightmost bar.
        meter.pushSample({0.12f, 0.22f}, 1050);
        snap = meter.snapshot(1050);
        QVERIFY(snap.speaking);
        QVERIFY(snap.visible);
        QVERIFY(snap.bars.back() > 0.3f);

        // Short pause between words (< kVoiceHoldMs) keeps the bar visible without flicker.
        meter.pushSample({0.f, 0.f}, 1600);
        meter.tick(1600);
        snap = meter.snapshot(1600);
        QVERIFY(snap.speaking);
        QVERIFY(snap.visible);

        // Once the hold window elapses with silence, visibility turns off.
        meter.tick(1050 + kVoiceHoldMs + 50);
        snap = meter.snapshot(1050 + kVoiceHoldMs + 50);
        QVERIFY(!snap.speaking);
        QVERIFY(!snap.visible);

        // Low sensitivity gates out soft sound that High sensitivity accepts.
        const SampleStats soft {0.006f, 0.010f};
        QVERIFY(normalizeLevel(soft, Sensitivity::High) > normalizeLevel(soft, Sensitivity::Low));
        QCOMPARE(normalizeLevel(soft, Sensitivity::Low), 0.f);
    }

    void displayModesPauseAndPreview()
    {
        WaveformMeter meter;
        Config cfg;
        cfg.displayMode = DisplayMode::Always;
        meter.setConfig(cfg);
        meter.setAudioStatus(AudioStatus::Active);

        // Always mode stays visible even while quiet.
        QVERIFY(meter.snapshot(500).visible);

        // Pausing hides the overlay even in Always mode.
        meter.setAudioStatus(AudioStatus::Paused);
        QVERIFY(!meter.snapshot(600).visible);

        // Preview overrides hidden/paused state temporarily and expires cleanly.
        meter.startPreview(1000, 800);
        const MeterSnapshot during = meter.snapshot(1200);
        QVERIFY(during.preview);
        QVERIFY(during.visible);
        QVERIFY(during.bars[kBarCount / 2] > 0.f);

        meter.tick(1900);
        const MeterSnapshot after = meter.snapshot(1900);
        QVERIFY(!after.preview);
        QVERIFY(!after.visible);
    }

    void overlayPlacementClampsAndScales()
    {
        const RECT work {0, 0, 1920, 1040};
        const SIZE pill {240, 36};
        const POINT at100 = overlayPosition(work, pill, 18, 1.0f);
        QCOMPARE(at100.x, (1920 - 240) / 2);
        QCOMPARE(at100.y, 1040 - 36 - 18);

        // 150% DPI scale lifts the margin proportionally.
        const SIZE pill150 {360, 54};
        const POINT at150 = overlayPosition(work, pill150, 20, 1.5f);
        QCOMPARE(at150.x, (1920 - 360) / 2);
        QCOMPARE(at150.y, 1040 - 54 - 30);

        // Tiny work area clamps cleanly without going above top or left of work.
        const RECT tiny {100, 200, 220, 230};
        const POINT clamped = overlayPosition(tiny, pill, 40, 1.0f);
        QCOMPARE(clamped.x, 100);
        QCOMPARE(clamped.y, 200);

        QCOMPARE(argbOf("#4CC2FF"), 0xFF4CC2FFu);
        QCOMPARE(argbOf("#80112233"), 0x80112233u);
        QCOMPARE(argbOf("bad"), 0u);
    }

    void labelUsesUnifiedFontAcrossAllCharactersAndDpiScales()
    {
        Config cfg;
        cfg.showLabel = true;
        cfg.visualStyle = VisualStyle::Bars;

        MeterSnapshot active;
        active.status = AudioStatus::Active;
        active.speaking = true;
        active.visible = true;
        active.level = 0.65f;
        active.bars.fill(0.45f);

        // Even when host requests an uninstalled bundled font (Alibaba PuHuiTi 3.0)
        // or a Latin-only font (Segoe UI) or empty, every character of "本机麦克风"
        // and every Chinese status label must resolve to a single unified font run
        // (no mixed Yu Gothic UI / JhengHei UI fallback on "风").
        for (const std::wstring& requested : {std::wstring {}, std::wstring(L"Segoe UI"), std::wstring(L"Alibaba PuHuiTi 3.0")}) {
            Look look;
            look.chinese = true;
            look.dark = true;
            look.rounded = true;
            look.fontFamily = requested;

            for (const AudioStatus st : {AudioStatus::Active, AudioStatus::Muted, AudioStatus::NoDevice, AudioStatus::SelectedMissing,
                     AudioStatus::AccessDenied, AudioStatus::InUse, AudioStatus::Error}) {
                MeterSnapshot s = active;
                s.status = st;
                LabelMetrics m;
                QVERIFY(inspectOverlayRender(look, cfg, s, 1.5f, m));
                QVERIFY(!m.clipped);
                QCOMPARE(m.locale, std::wstring(L"zh-cn"));
                QCOMPARE(m.runs.size(), std::size_t(1));
                QCOMPARE(m.runs[0].family, m.resolvedFamily);
                QCOMPARE(m.runs[0].weight, 400);
            }
        }

        // Verify actual bitmap rendering at 100%, 125%, 150%, 175% DPI scales.
        Look look;
        look.chinese = true;
        look.dark = true;
        look.rounded = true;
        for (const float scale : {1.0f, 1.25f, 1.5f, 1.75f}) {
            LabelMetrics m;
            std::vector<std::uint8_t> bgra;
            QVERIFY(inspectOverlayRender(look, cfg, active, scale, m, &bgra));
            QVERIFY(!m.clipped);
            QVERIFY(m.textHeight < static_cast<float>(m.pillHeight));
            QCOMPARE(m.runs.size(), std::size_t(1));
            QCOMPARE(bgra.size(), static_cast<std::size_t>(m.pillWidth) * static_cast<std::size_t>(m.pillHeight) * 4u);
        }
    }

    void sessionClassifierHandlesSelfMultipleRestrictedAndFallback()
    {
        constexpr DWORD kSelfPid = 4200;

        // Only self + inactive sessions + system sounds -> None.
        std::vector<RawCaptureSession> onlySelf {
            {true, false, kSelfPid, L"sid-self", L"C:\\WinShunMicFeedback.exe", L"", L"", false, true},
            {false, false, 1001, L"sid-idle", L"C:\\App\\Skydive.exe", L"OpenAI.Codex!Skydive", L"", false, false},
            {true, true, 0, L"sid-sys", L"", L"", L"@AudioSrv", false, false},
        };
        ConsumerSummary c0 = classifySessions(onlySelf, kSelfPid);
        QCOMPARE(c0.kind, ConsumerKind::None);
        QCOMPARE(c0.totalCount, 0);

        // One active packaged app (duplicated across two helper PIDs with same AUMID) -> deduplicated to Single.
        std::vector<RawCaptureSession> singleDup {
            {true, false, kSelfPid, L"sid-self", L"C:\\WinShunMicFeedback.exe", L"", L"", false, true},
            {true, false, 2001, L"sid-a", L"C:\\WindowsApps\\Skydive.exe", L"OpenAI.Codex!Skydive", L"", false, false},
            {true, false, 2002, L"sid-b", L"C:\\WindowsApps\\Skydive.exe", L"OpenAI.Codex!Skydive", L"", false, false},
        };
        ConsumerSummary c1 = classifySessions(singleDup, kSelfPid);
        QCOMPARE(c1.kind, ConsumerKind::Single);
        QCOMPARE(c1.totalCount, 1);
        QCOMPARE(c1.apps.front().displayName, std::wstring(L"Skydive"));

        // Two distinct active apps (generic host rundll32 + Skydive) -> Multiple (count=2), real app ranked first.
        std::vector<RawCaptureSession> multi {
            {true, false, 3001, L"sid-r", L"C:\\Windows\\System32\\rundll32.exe", L"", L"", false, true},
            {true, false, 3002, L"sid-s", L"C:\\WindowsApps\\Skydive.exe", L"OpenAI.Codex!Skydive", L"", false, false},
        };
        ConsumerSummary c2 = classifySessions(multi, kSelfPid);
        QCOMPARE(c2.kind, ConsumerKind::Multiple);
        QCOMPARE(c2.totalCount, 2);
        QCOMPARE(c2.apps.front().displayName, std::wstring(L"Skydive"));

        // Elevated / access-denied active session -> explicit Unknown (never None, never guessed).
        std::vector<RawCaptureSession> denied {
            {true, false, 5001, L"{0.0.1}|\\Device\\HarddiskVolume3\\Program Files\\ElevatedApp\\Rec.exe%b{0}", L"", L"", L"", true, false},
        };
        ConsumerSummary c3 = classifySessions(denied, kSelfPid);
        QCOMPARE(c3.kind, ConsumerKind::Unknown);
        QCOMPARE(c3.totalCount, 1);
        QCOMPARE(c3.apps.front().displayName, std::wstring(L"Rec"));

        // Session enumeration failure -> explicit Unknown with queryFailed flag.
        ConsumerSummary c4 = classifySessions({}, kSelfPid, true, E_ACCESSDENIED);
        QCOMPARE(c4.kind, ConsumerKind::Unknown);
        QVERIFY(c4.queryFailed);
    }

    void manifestIsValidAndMinimal()
    {
        const QString path = QString::fromUtf8(WINSHUN_MICFEEDBACK_MANIFEST);
        QVERIFY2(QFile::exists(path), qPrintable(path));
        QString error;
        const std::optional<ws::plugin::Manifest> m = ws::plugin::Manifest::load(path, &error);
        QVERIFY2(m.has_value(), qPrintable(error));
        QCOMPARE(m->id, u"winshun.mic-feedback"_s);
        QVERIFY(m->resident());
        QVERIFY(m->permissions.has(ws::plugin::Permission::Ui));
        QVERIFY(!m->permissions.has(ws::plugin::Permission::Elevated));
        QVERIFY(!m->permissions.has(ws::plugin::Permission::Network));
        QVERIFY(!m->permissions.has(ws::plugin::Permission::FilesWrite));
        QVERIFY(!m->permissions.has(ws::plugin::Permission::Processes));
        QVERIFY(!m->commands.isEmpty());
        QCOMPARE(m->commands.first().id, u"mic"_s);
    }

    void protocolEndToEnd()
    {
        const QString exe = QString::fromUtf8(WINSHUN_MICFEEDBACK_EXE);
        QVERIFY2(QFile::exists(exe), qPrintable(exe));

        PluginSession session;
        QVERIFY(session.start(reinterpret_cast<const wchar_t*>(exe.utf16())));

        const QJsonObject init = session.request(1, u"initialize"_s,
            {{u"protocolVersion"_s, u"1"_s},
             {u"capabilities"_s, QJsonObject {{u"hostHotkeys"_s, true}, {u"settingsLinks"_s, true}}},
             {u"locale"_s, u"zh"_s},
             {u"theme"_s, u"dark"_s},
             {u"settings"_s, QJsonObject {{u"displayMode"_s, u"speaking"_s}, {u"visualStyle"_s, u"wave"_s}, {u"sensitivity"_s, u"medium"_s}}}});
        QCOMPARE(init.value(u"result"_s).toObject().value(u"name"_s).toString(), u"winshun.mic-feedback"_s);

        // Query returns live status + controls with rerun enabled.
        const QJsonObject q1 = session.request(2, u"query"_s, {{u"queryId"_s, 1}, {u"command"_s, u"mic"_s}, {u"text"_s, u""_s}});
        const QJsonObject res1 = q1.value(u"result"_s).toObject();
        QCOMPARE(res1.value(u"rerun"_s).toInt(), 1);
        const QJsonArray items1 = res1.value(u"items"_s).toArray();
        QVERIFY(items1.size() >= 4);

        QJsonObject toggleMonitorItem;
        QJsonObject chooseDeviceItem;
        QJsonObject previewItem;
        for (const QJsonValue& v : items1) {
            const QJsonObject item = v.toObject();
            const QString id = item.value(u"id"_s).toString();
            if (id == u"toggle-monitor")
                toggleMonitorItem = item;
            else if (id == u"choose-device")
                chooseDeviceItem = item;
            else if (id == u"preview")
                previewItem = item;
        }
        QVERIFY(!toggleMonitorItem.isEmpty());
        QVERIFY(!chooseDeviceItem.isEmpty());
        QVERIFY(!previewItem.isEmpty());

        // Pause monitoring via action -> releases mic cleanly and updates status.
        const QJsonObject pauseResp = session.request(3, u"action"_s,
            {{u"command"_s, u"mic"_s}, {u"action"_s, u"default"_s}, {u"item"_s, toggleMonitorItem}});
        QVERIFY(!pauseResp.value(u"result"_s).toObject().value(u"effects"_s).toArray().isEmpty());

        // Choosing a microphone returns a replace submenu starting with pick-auto.
        const QJsonObject pickResp = session.request(4, u"action"_s,
            {{u"command"_s, u"mic"_s}, {u"action"_s, u"default"_s}, {u"item"_s, chooseDeviceItem}});
        const QJsonArray pickEffects = pickResp.value(u"result"_s).toObject().value(u"effects"_s).toArray();
        QVERIFY(pickEffects.size() >= 1);
        QCOMPARE(pickEffects.first().toObject().value(u"type"_s).toString(), u"replace"_s);
        const QJsonArray deviceRows = pickEffects.first().toObject().value(u"items"_s).toArray();
        QVERIFY(!deviceRows.isEmpty());
        QCOMPARE(deviceRows.first().toObject().value(u"id"_s).toString(), u"pick-auto"_s);

        // Preview action runs cleanly and responds without error.
        const QJsonObject prevResp = session.request(5, u"action"_s,
            {{u"command"_s, u"mic"_s}, {u"action"_s, u"default"_s}, {u"item"_s, previewItem}});
        QVERIFY(!prevResp.value(u"result"_s).toObject().value(u"effects"_s).toArray().isEmpty());

        // Status card resume button works.
        const QJsonObject resumeResp = session.request(6, u"action"_s,
            {{u"command"_s, u""_s}, {u"trigger"_s, u"status"_s}, {u"action"_s, u"resume"_s}, {u"item"_s, QJsonObject {}}});
        QVERIFY(!resumeResp.value(u"result"_s).toObject().value(u"effects"_s).toArray().isEmpty());

        // Clean shutdown exits with code 0.
        const QJsonObject shut = session.request(7, u"shutdown"_s);
        QVERIFY(shut.contains(u"result"_s));
        QCOMPARE(session.waitExit(3000), DWORD(0));
    }
};

QTEST_MAIN(TestMicFeedback)
#include "tst_micfeedback.moc"
