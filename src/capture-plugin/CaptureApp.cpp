#include "../app/UiLanguage.h"
#include "CaptureApp.h"

#include "PresenterHost.h"
#include "platform/OcrFiles.h"
#include "platform/PaddleOcr.h"

#include "CaptureCollage.h"
#include "CapturePinHistory.h"
#include "FeatureWords.h"
#include "FileClip.h"
#include "LineHost.h"
#include "OcrBubbleWatch.h"
#include "Protocol.h"

#include "Capture.h"
#include "CaptureEditor.h"
#include "CaptureFormula.h"
#include "CaptureHistory.h"
#include "CaptureOcr.h"
#include "CfHtml.h"
#include "DiagnosticLog.h"
#include "Geometry.h"
#include "HotkeyText.h"
#include "platform/IdleTrim.h"
#include "platform/HotPages.h"
#include "IdleGraphics.h"
#include "ImageOrigin.h"
#include "Keycaps.h"
#include "Phosphor.h"
#include "PhosphorGlyph.h"
#include "PictureFile.h"
#include "PictureWrite.h"
#include "PinKeyLook.h"
#include "PluginWindow.h"
#include "PinManager.h"
#include "TranslateOverlay.h"
#include "PinImage.h"
#include "PinWindow.h"
#include "PrintScreen.h"
#include "RawClicks.h"
#include "RawKeys.h"
#include "RecordingPointer.h"
#include "platform/RegistryWatch.h"
#include "platform/ShortcutCapture.h"
#include "SavedFile.h"
#include "SavedWindowSize.h"
#include "SystemTheme.h"
#include "TrayMenu.h"
#include "WindowFrame.h"
#include "platform/WindowEffects.h"
#include "platform/Foreground.h"
#include "platform/Integrity.h"

#include <QTimer>
#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QPixmapCache>
#include <QThread>
#include <QThreadPool>
#include <QImageReader>
#include <QJsonArray>
#include <QLocale>
#include <QMimeData>
#include <QQmlComponent>
#include <QQuickWindow>
#include <QScreen>
#include <QStyleHints>
#include <QTranslator>

#include <dwmapi.h>
#include <objbase.h>
#include <mmsystem.h>

#include <algorithm>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws::captureplugin {

namespace {

constexpr wchar_t kWindowClass[] = L"WinShun.Capture.Messages";
enum Hotkey : int {
    CaptureKey = 1,
    PrintScreenKey,
    PinsKey,
    PinsRestoreKey,
    LastPinKey,
    PresentKey,
    OcrKey,
    OcrTableKey,
    TranslateKey,
    PinCaptureKey,
    PinGroupKey,
    CopyCaptureKey,
    PinHistoryKey,
    LastRegisteredKey = PinHistoryKey,
    ProbeKey = 0x0BFF,
};

// The keys that start a capture (CaptureApp::hotkey): those 游戏和全屏程序里按截图快捷键
// is about, with either choice.
constexpr bool startsCapture(int id) noexcept
{
    return id == CaptureKey || id == PrintScreenKey || id == OcrKey || id == OcrTableKey || id == TranslateKey
        || id == PinCaptureKey || id == CopyCaptureKey;
}

// The keys 不响应 gives back to a game (GameGuard.h's keyLetGoInGame): those
// that start a capture, and the pins' and the presenter's when one key alone.
// `modifiers` as RegisterHotKey takes them (hotkeys::parse).
constexpr bool letGoInGame(int id, UINT modifiers, bool presenterOpen) noexcept
{
    const bool alone = (modifiers & ~static_cast<UINT>(MOD_NOREPEAT)) == 0;
    if (startsCapture(id))
        return keyLetGoInGame(GameKey::StartsCapture, alone, presenterOpen);
    switch (id) {
    case PinsKey:
    case PinsRestoreKey:
    case LastPinKey:
    case PinGroupKey:
    case PinHistoryKey:
        return keyLetGoInGame(GameKey::Pins, alone, presenterOpen);
    case PresentKey:
        return keyLetGoInGame(GameKey::Presenter, alone, presenterOpen);
    }
    return false;
}

// Whether the capture hotkeys are not held now (GameGuard.h's guardedKeysLetGo):
// a game in front and a choice that gives its keys back. 再按一次 listens
// to the keys it gave up, which Windows shows no raw input of ours while a
// program of higher integrity (run as administrator) is in front: asked only
// then, as it costs a look at the program.
bool keysLetGoNow(GuardedKeys mode, const ForegroundFacts& facts)
{
    const bool guarded = shortcutGuarded(facts);
    const bool outranked = guarded && mode == GuardedKeys::Again && integrity::higherThanOurs(::GetForegroundWindow());
    return guardedKeysLetGo(mode, guarded, outranked);
}

bool isDarkMode()
{
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
}

// Before create(): see-through where the window's background is, for the
// Mica behind it (win::keepAlpha: the alpha stays in the format).
void prepareBackdrop(QQuickWindow* window)
{
    if (!SystemTheme::backdropAvailable())
        return;
    const auto keepAlpha = [window] {
        QSurfaceFormat format = window->requestedFormat();
        if (format.alphaBufferSize() < 8) {
            format.setAlphaBufferSize(8);
            window->setFormat(format);
        }
    };
    keepAlpha();
    QObject::connect(window, &QQuickWindow::colorChanged, window, keepAlpha);
}

// The window's client area on the screen, physical: where the editing
// window's canvas is measured from (its title bar is its own).
QRect clientRectOf(QQuickWindow* window)
{
    const auto hwnd = reinterpret_cast<HWND>(window->winId());
    RECT client {};
    POINT origin {0, 0};
    if (!::GetClientRect(hwnd, &client) || !::ClientToScreen(hwnd, &origin))
        return {};
    return QRect(origin.x, origin.y, client.right, client.bottom);
}

void moveClientTo(QQuickWindow* window, QPoint topLeft)
{
    const auto hwnd = reinterpret_cast<HWND>(window->winId());
    RECT outer {};
    const QRect client = clientRectOf(window);
    if (client.isEmpty() || !::GetWindowRect(hwnd, &outer))
        return;
    const QPoint shift = client.topLeft() - QPoint(outer.left, outer.top);
    ::SetWindowPos(hwnd, nullptr, topLeft.x() - shift.x(), topLeft.y() - shift.y(), 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// A history picture: a long capture is far above Qt's default limit of 256 MB.
QImage readPicture(const QString& path)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    reader.setAllocationLimit(2048);
    QImage image = reader.read();
    if (image.isNull()) // not a PNG (Win顺's folder has no Qt image plugins): Windows' own codecs
        image = decodePictureFile(path, 0);
    return image;
}

QString hotkeyProblem(const QString& hotkey)
{
    UINT modifiers = 0;
    UINT vk = 0;
    return hotkeys::parse(hotkey, &modifiers, &vk)
        ? QCoreApplication::translate("ws::captureplugin::CaptureApp", "“%1” 已被其他程序或系统占用，请换一个。").arg(hotkey)
        : QCoreApplication::translate("ws::captureplugin::CaptureApp", "无法识别“%1”，请重新设置。").arg(hotkey);
}

QJsonObject menuItem(const QString& id, const QString& title, bool checked = false, bool enabled = true)
{
    QJsonObject item {{u"id"_s, id}, {u"title"_s, title}};
    if (checked)
        item.insert(u"checked"_s, true);
    if (!enabled)
        item.insert(u"enabled"_s, false);
    return item;
}

QJsonObject separator()
{
    return {{u"separator"_s, true}};
}

QString withKey(const QString& text, const QString& hotkey)
{
    return hotkey.isEmpty() ? text : text + u'\t' + hotkey;
}

// Word makes an equation of MathML in the "MathML" and "MathML Presentation"
// formats (as MathType puts it there) and of MathML as text; the text is for
// every other program too. Checked in Word 2026-11-26 (application/
// mathml+xml alone: refused).
void copyMathMl(const QString& mathMl)
{
    auto* data = new QMimeData;
    data->setText(mathMl);
    const QByteArray bytes = mathMl.toUtf8();
    data->setData(u"application/x-qt-windows-mime;value=\"MathML\""_s, bytes);
    data->setData(u"application/x-qt-windows-mime;value=\"MathML Presentation\""_s, bytes);
    QGuiApplication::clipboard()->setMimeData(data);
}

// 快门声 (GitHub #727), in this DLL's resources (made by
// tools/make_shutter_sound.py). At the volume of Windows' 系统声音, as
// Win顺's 复制提示音; not waited for.
void playShutter()
{
    static const QByteArray sound = [] {
        QFile file(u":/sounds/shutter.wav"_s);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }();
    // SND_ASYNC plays from this memory after the call returns: `sound` stays.
    if (!sound.isEmpty())
        ::PlaySoundW(reinterpret_cast<LPCWSTR>(sound.constData()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT | SND_SYSTEM);
}

} // namespace

CaptureApp::CaptureApp(Protocol& protocol, QString appDir, QString dataDir, QObject* parent)
    : QObject(parent)
    , m_protocol(protocol)
    , m_appDir(std::move(appDir))
    , m_dataDir(std::move(dataDir))
    , m_settings(m_dataDir + u"/capture.ini"_s)
{
    m_qml.addImportPath(m_appDir + u"/qml"_s); // QtQuick and the rest: Win顺's
    // This process's own Theme works out the look the pins are drawn by (the
    // same Look files as Win顺's, so an older Win顺 makes no difference).
    SystemTheme::onNativeLookChanged(this, [this] {
        if (m_pins)
            m_pins->restyle();
    });
    capture::CaptureOcr::setProgramFolder(m_appDir); // onnxruntime.dll and ocr\: Win顺's
    PaddleOcr::setTableModel(QCoreApplication::applicationDirPath() + u"/table/slanet-plus.onnx"_s); // the plugin's own
    QString componentRoot = qEnvironmentVariable("WS_COMPONENTS_DIR");
    if (componentRoot.isEmpty())
        componentRoot = QFileInfo(m_dataDir).fileName() == u"winshun.capture.data"
            ? QDir(m_dataDir).absoluteFilePath(u"../../components"_s) : m_dataDir + u"/components"_s;
    ocr::setComponentsRoot(componentRoot);
    QDir().mkpath(componentRoot);
    m_ocrWatcher.addPath(componentRoot);
    connect(&m_ocrWatcher, &QFileSystemWatcher::directoryChanged, this, [this] {
        if (m_captureFormula)
            m_captureFormula->refresh();
        if (m_captureOcr) {
            m_captureOcr->retry();
            if (m_resumeOcr && !m_captureOcr->needsPackage() && m_ocrWindow) {
                m_resumeOcr = false;
                m_ocrWindow->show();
                m_ocrWindow->raise();
                win::bringToFront(m_ocrWindow);
            }
        }
    });
    if (QThreadPool* global = QThreadPool::globalInstance()) {
        global->setMaxThreadCount(std::clamp(QThread::idealThreadCount() / 2, 2, 4));
        global->setExpiryTimeout(15'000);
    }
    QDir(m_dataDir).mkpath(u"out"_s);
    if (QThreadPool* global = QThreadPool::globalInstance()) {
        const QString outDir = QDir(m_dataDir).filePath(u"out"_s);
        const quint64 pid = static_cast<quint64>(::GetCurrentProcessId());
        global->start([outDir, pid] { sweepHandoffFiles(outDir, pid); });
    }

    WNDCLASSW type {};
    type.lpfnWndProc = &CaptureApp::windowProc;
    type.hInstance = ::GetModuleHandleW(nullptr);
    type.lpszClassName = kWindowClass;
    ::RegisterClassW(&type);
    m_window = ::CreateWindowExW(0, kWindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, type.hInstance, nullptr);
    ::SetWindowLongPtrW(m_window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));

    m_idleTrim = std::make_unique<IdleTrim>([this]() -> const char* {
        // A recording's hooks and media thread, a delayed or long screenshot:
        // their pages are touched all the time (see App).
        return m_capture && m_capture->busy() ? "capturing or recording" : nullptr;
    }, [] { return false; }, [this](IdleTrim::Keep keep) {
        // With room, everything goes: what a capture needs is read back as
        // the next one starts (callbacks.starting). Windows short of memory,
        // keep a compact cap (24 MiB) of hot UI/code pages so overlays stay
        // snappy without pinning 64+ MiB of standby RAM on busy machines.
        if (keep != IdleTrim::Keep::ShortOfMemory)
            return PageSet();
        if (m_capture) // asked here as Windows gets short, whatever there is to give back
            m_capture->releaseStandby();
        return HotPages::kept({m_hotPages.get()}, std::size_t {24} << 20);
    });
    // Trim even modest idle working sets (e.g. 28 MB on 1080p monitors) instead
    // of inheriting the main launcher's 32 MiB threshold.
    m_idleTrim->setTrimAbove(std::size_t {4} << 20);

    m_applyLater.setSingleShot(true);
    m_applyLater.setInterval(0);
    connect(&m_applyLater, &QTimer::timeout, this, &CaptureApp::apply);
    connect(&m_settings, &CaptureSettings::changed, &m_applyLater, qOverload<>(&QTimer::start));
    connect(&m_settings, &CaptureSettings::recordingHotkeyChanged, this, [this] {
        // The keys straight from the keyboard, as in Win顺's own settings: one Windows
        // or another program has (Win+Shift+S, GitHub #820) did that program's thing
        // and was never recorded. After applyHotkeys(): a process that reads the
        // keyboard's Raw Input (RawKeys) gets no such hook.
        m_keyCapture.reset();
        applyHotkeys();
        if (m_settings.recordingHotkey())
            m_keyCapture = captureForWindow(m_settingsWindow, [this] { return m_settings.recordingHotkey(); }, {});
    });
    m_winShiftSPoll.setSingleShot(true);
    m_winShiftSPoll.setInterval(500);
    connect(&m_winShiftSPoll, &QTimer::timeout, this, [this] { askWinShiftS(u"status"_s); });
    connect(&m_settings, &CaptureSettings::winShiftSAsked, this, [this](const QString& action) {
        if (action == u"give_back")
            apply(); // the key let go of first: Explorer takes it as it starts
        askWinShiftS(action);
    });
    connect(&m_settings, &CaptureSettings::shutterSoundTurnedOn, this, [] { playShutter(); });
    connect(&m_settings, &CaptureSettings::openSaveFolderRequested, this, &CaptureApp::openSaveFolder);
    connect(&m_settings, &CaptureSettings::openRecordingFolderRequested, this, &CaptureApp::openRecordingFolder);
    m_guardWatch.setInterval(250);
    m_guardWatch.setTimerType(Qt::CoarseTimer);
    connect(&m_guardWatch, &QTimer::timeout, this, [this] {
        const ForegroundFacts facts = foreground::facts();
        const bool letGo = keysLetGoNow(static_cast<GuardedKeys>(m_settings.options().guardedKeys), facts);
        // The presenter's key is held while it is open (letGoInGame): opening
        // or closing it over a game changes which keys are let go of.
        const bool presenting = presenterOpen();
        if (letGo == m_keysLetGo && (!letGo || presenting == m_presenterSeen))
            return;
        m_keysLetGo = letGo;
        diagnostics::record(u"capture-hotkeys-let-go"_s,
            {{u"let_go"_s, letGo}, {u"presenting"_s, presenting}, {u"program"_s, facts.program}});
        applyHotkeys();
    });
    // A key for the capture or a pin that a global hotkey holds would never
    // reach them: asked by taking it for a moment (the plugin's own are let
    // go of while a key box records, and compared by name first).
    m_settings.setHotkeyProbe([this](unsigned modifiers, unsigned vk) {
        if (!::RegisterHotKey(m_window, ProbeKey, modifiers | MOD_NOREPEAT, vk))
            return ::GetLastError() != ERROR_HOTKEY_ALREADY_REGISTERED; // only a key held is refused
        ::UnregisterHotKey(m_window, ProbeKey);
        return true;
    });
    connect(&m_protocol, &Protocol::requested, this, &CaptureApp::requested);
    connect(&m_protocol, &Protocol::notified, this, &CaptureApp::notified);
    connect(&m_protocol, &Protocol::closed, this, [this] {
        shutdown();
        QCoreApplication::quit();
    });
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
        const bool dark = isDarkMode();
        win::setMenuTheme(dark);
        for (QQuickWindow* window : {m_editWindow.data(), m_pinBarWindow.data(), m_ocrWindow.data(), m_formulaWindow.data(), m_bubbleWindow.data(),
                 m_settingsWindow.data(), m_collageWindow.data(), m_pinHistoryWindow.data()}) {
            if (window)
                win::setDarkFrame(window, dark);
        }
    });
}

CaptureApp::~CaptureApp()
{
    if (m_historyEncoder.joinable())
        m_historyEncoder.join();
    m_clicks.reset();
    m_capture.reset(); // its overlays, before the QML engine they were made with
    m_pins.reset();
    if (m_pinBarWindow) {
        if (m_editor)
            QObject::disconnect(m_pinBarWindow.data(), nullptr, m_editor.get(), nullptr);
        delete m_pinBarWindow.data();
    }
    m_pinBarFrame.reset();
    if (m_editWindow) {
        if (m_editor) // its destruction hides it: the controller must not answer that
            QObject::disconnect(m_editWindow.data(), nullptr, m_editor.get(), nullptr);
        delete m_editWindow.data();
    }
    m_editor.reset();
    m_editFrame.reset();
    closeCaptureOcr(true);
    closeFormula(true);
    closeCollage(true);
    closePinHistory(true);
    m_bubbleWatch.reset();
    delete m_bubbleWindow.data();
    m_bubbleFrame.reset();
    delete m_settingsWindow.data();
    delete m_groupPromptWindow.data();
    m_groupPromptFrame.reset();
    if (m_window)
        ::DestroyWindow(m_window);
}

void CaptureApp::start(const QJsonObject& appearance, bool hostHotkeys)
{
    m_hostHotkeys = hostHotkeys;
    applyAppearance(appearance);
    m_started = true;
    apply();
}

// These windows are kept between openings: QWindow::close would destroy
// the HWND and detach their WindowFrame.
bool CaptureApp::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Close
        && (watched == m_ocrWindow || watched == m_formulaWindow || watched == m_settingsWindow || watched == m_collageWindow
            || watched == m_pinHistoryWindow)) {
        event->ignore();
        if (watched == m_ocrWindow)
            closeCaptureOcr();
        else if (watched == m_formulaWindow)
            closeFormula();
        else if (watched == m_collageWindow)
            closeCollage();
        else if (watched == m_pinHistoryWindow)
            closePinHistory();
        else
            m_settingsWindow->hide();
        return true;
    }
    return QObject::eventFilter(watched, event);
}

// ---- the protocol ---------------------------------------------------------------

void CaptureApp::requested(const QJsonValue& id, const QString& method, const QJsonObject& params)
{
    if (method == u"query") {
        // "cap": what the tray menu's 截图 offers, from the search box.
        const QString text = params.value(u"text"_s).toString().trimmed();
        QJsonArray items;
        if (text == u"__selftest") { // whether each window's QML loads on this Win顺's Qt (made hidden, then let go of)
            ensureUiFonts();
            for (const QString& type : {u"CaptureOverlay"_s, u"EditWindow"_s, u"EditPinBar"_s, u"OcrPanel"_s, u"FormulaPanel"_s, u"OcrBubble"_s, u"CaptureSettingsWindow"_s, u"LongCapturePanel"_s, u"RecordingPanel"_s,
                     u"PresenterOverlay"_s, u"PresenterToolbar"_s, u"PinGroupPrompt"_s}) {
                QQmlComponent component(&m_qml, u"WinShun"_s, type);
                const QString problem = component.isError() ? component.errorString().trimmed() : QString();
                items.append(QJsonObject {{u"id"_s, type}, {u"title"_s, (problem.isEmpty() ? u"ok  "_s : u"FAIL  "_s) + type},
                    {u"subtitle"_s, problem.isEmpty() ? u"Qt %1"_s.arg(QString::fromLatin1(qVersion())) : problem}, {u"valid"_s, false}});
            }
            m_protocol.respond(id, QJsonObject {{u"items"_s, items}});
            return;
        }
        // A function's own word typed in the search box, without "cap"
        // (FeatureWords.h): that one row, among the search's, near the top.
        const bool byName = params.value(u"trigger"_s).toString() == u"regex";
        const QString named = byName ? featurewords::itemFor(text) : QString();
        // aliases: other words that find the item (the title still does), space separated, either language.
        const auto add = [&](const QString& itemId, const QString& title, const QString& subtitle, const QString& glyph, const QString& aliases = {}) {
            if (byName ? itemId != named
                       : !text.isEmpty() && !title.contains(text, Qt::CaseInsensitive) && !aliases.contains(text, Qt::CaseInsensitive))
                return;
            QJsonObject item {{u"id"_s, itemId}, {u"title"_s, title}, {u"subtitle"_s, subtitle}, {u"icon"_s, u"glyph:U+"_s + glyph}};
            if (byName)
                item.insert(u"score"_s, 100);
            // What Enter does, for the footer to say: a row with no action named says 复制.
            const QString verb = itemId == u"settings" ? tr("打开") : itemId.startsWith(u"pinGroup:") ? tr("切换") : tr("开始");
            item.insert(u"actions"_s, QJsonArray {QJsonObject {{u"id"_s, u"default"_s}, {u"title"_s, verb}}});
            // Can be kept in Win顺's favorites (a click on its icon, no hotkey to
            // remember): each a function that stays, not a pin group that may go.
            if (!itemId.startsWith(u"pinGroup:") || itemId == u"pinGroup:*")
                item.insert(u"favorite"_s, true);
            items.append(item);
        };
        const QString key = !m_settings.options().hotkey.isEmpty() ? m_settings.options().hotkey
            : m_settings.options().printScreen                         ? u"PrtScn"_s
                                                                       : QString();
        add(u"start"_s, tr("开始截图"), key.isEmpty() ? tr("框选窗口或区域") : tr("快捷键 %1").arg(key), u"E722"_s,
            u"截图 截屏 截取 screenshot capture shot snip"_s);
        add(u"capturePin"_s, tr("截图并贴图"),
            m_settings.options().pinCaptureHotkey.isEmpty() ? tr("框选后松开鼠标直接贴到原位置")
                                                            : tr("快捷键 %1").arg(m_settings.options().pinCaptureHotkey),
            u"E718"_s, u"截图贴图 截并贴 截图并贴图 截图并直接贴图 capture pin snip"_s);
        add(u"captureCopy"_s, tr("截图并复制"),
            m_settings.options().copyCaptureHotkey.isEmpty() ? tr("框选后松开鼠标直接复制，不出工具条")
                                                             : tr("快捷键 %1").arg(m_settings.options().copyCaptureHotkey),
            u"E8C8"_s, u"截图复制 截并复制 截图并复制 截图并直接复制 capture copy snip clipboard"_s);
        const auto afterWords = [this](const QString& after) {
            return after == u"copy" ? tr("截下来直接复制") : after == u"save" ? tr("截下来直接保存")
                : after == u"pin"   ? tr("截下来直接贴到屏幕")
                                    : tr("选好它，接着标注或调整");
        };
        add(u"captureWindow"_s, tr("截当前窗口"), afterWords(m_settings.options().windowAction), u"E722"_s,
            u"窗口截图 截窗口 当前窗口 活动窗口 window active capture"_s);
        add(u"captureScreen"_s, tr("截当前屏幕"), afterWords(m_settings.options().screenAction), u"E722"_s,
            u"全屏截图 截全屏 整个屏幕 当前屏幕 显示器 fullscreen screen monitor capture"_s);
        add(u"long"_s, tr("长截图"), tr("框选要滚动的区域，一边滚一边拼成长图"), u"EC8F"_s,
            u"长截图 滚动截图 长图 网页 聊天记录 scroll scrolling long screenshot"_s);
        add(u"record"_s, tr("录屏"), tr("框选区域录成 MP4 或 GIF"), u"E714"_s,
            u"录屏 录制 录像 屏幕录制 视频 动图 gif mp4 record recording video"_s);
        add(u"ocr"_s, tr("识别屏幕文字"),
            m_settings.options().ocrHotkey.isEmpty() ? tr("框选一块屏幕，识别出的文字直接复制") : tr("快捷键 %1").arg(m_settings.options().ocrHotkey),
            u"E8D2"_s, u"取字 识别 文字 提取文字 复制文字 ocr text recognize extract"_s);
        add(u"ocrTable"_s, tr("识别屏幕表格"),
            m_settings.options().ocrTableHotkey.isEmpty() ? tr("框选表格区域，直接复制为表格（支持合并单元格）")
                                                          : tr("快捷键 %1").arg(m_settings.options().ocrTableHotkey),
            u"E8A5"_s, u"表格 识别表格 提取表格 复制表格 复制为表格 excel wps table ocr"_s);
        add(u"translate"_s, tr("截图翻译"),
            m_settings.options().translateHotkey.isEmpty() ? tr("框选一块屏幕，在原位置显示译文")
                                                           : tr("快捷键 %1").arg(m_settings.options().translateHotkey),
            u"E8C1"_s, u"翻译 截图翻译 屏幕翻译 译文 translate screen ocr"_s);
        add(u"delay"_s, tr("%1 秒后截图").arg(m_settings.options().delay), tr("先打开要截的菜单或提示"), u"E916"_s, u"延时 延迟 定时 delay timer later"_s);
        const QString pinDesc = m_settings.options().pinSource == u"pins"_s
            ? tr("按历史顺序找回之前贴过并被关闭的贴图，不读取剪贴板")
            : m_settings.options().pinSource == u"no_text"_s
            ? tr("优先贴剪贴板图片或复制的图片文件（不贴文字），否则贴回历史截图")
            : tr("优先贴剪贴板图片、复制的图片文件或文字，否则贴回最近截图");
        add(u"last"_s, tr("贴图"), pinDesc, u"E718"_s, u"贴 钉 贴图 pin paste sticker"_s);
        const QString historyDesc = !m_settings.options().pinHistoryHotkey.isEmpty()
            ? tr("快捷键 %1").arg(m_settings.options().pinHistoryHotkey)
            : m_settings.options().pinSource == u"pins"_s
                ? tr("直观查看、恢复或删除历史贴图")
                : tr("查看、恢复或删除历史贴图与最近截图");
        add(u"pinHistory"_s, tr("历史贴图"), historyDesc,
            u"E81C"_s, u"历史贴图 贴图历史 恢复贴图 找回贴图 贴图总览 pin history recall"_s);
        add(u"screenshotHistory"_s, tr("截图历史"), tr("在搜索框列出截过的图，支持按图中文字查找与删除"), u"E8B9"_s,
            u"截图历史 历史截图 jt screenshot history"_s);
        add(u"openRecordingFolder"_s, tr("打开录屏文件夹"), tr("查看或管理录屏保存的 MP4 / GIF 文件"), u"E714"_s,
            u"录屏历史 录屏文件夹 录像文件夹 视频文件夹 recording folder video history"_s);
        add(u"openSaveFolder"_s, tr("打开截图文件夹"), tr("查看或管理自动保存和手动保存的截图"), u"E8B7"_s,
            u"截图文件夹 保存文件夹 屏幕截图 screenshots folder"_s);
        add(u"present"_s, presenterOpen() ? tr("结束演示") : tr("演示 / 白板"),
            m_settings.options().presentHotkey.isEmpty() ? tr("在屏幕上画、激光笔、白板黑板") : tr("快捷键 %1").arg(m_settings.options().presentHotkey),
            u"E70F"_s, u"演示 白板 黑板 激光笔 画笔 present presenter whiteboard blackboard draw pen laser"_s);
        // Pin groups (#451): switch or quick-create directly from `cap` search.
        const capture::PinGroupStore groups = effectivePinGroups();
        const bool askingGroup = text.contains(u"分组"_s) || text.contains(u"group"_s, Qt::CaseInsensitive);
        if (groups.hasCustomGroups() || askingGroup) {
            for (const capture::PinGroup& g : groups.groups()) {
                const int n = m_pins ? m_pins->pinCountInGroup(g.id) : 0;
                const bool active = !groups.showingAll() && groups.activeGroupId() == g.id;
                const QString sub = active ? tr("当前分组 · %1 张贴图").arg(n) : tr("切换到该分组 · %1 张贴图").arg(n);
                add(u"pinGroup:"_s + g.id, tr("贴图分组：%1").arg(g.name), sub, u"E8B7"_s,
                    u"分组 贴图分组 group pin "_s + g.name);
            }
            if (groups.hasCustomGroups()) {
                const int total = m_pins ? m_pins->count() : 0;
                add(u"pinGroup:*"_s, tr("贴图分组：显示全部"),
                    groups.showingAll() ? tr("当前已显示全部分组 · 共 %1 张").arg(total) : tr("同时显示所有分组的贴图 · 共 %1 张").arg(total),
                    u"E8A9"_s, u"分组 贴图分组 全部 显示全部 group all pin"_s);
            }
            // Quick-create: "cap 分组 <名称>" or "cap group <name>" or "cap 新建分组 <名称>"
            QString newName;
            for (const QStringView prefix : {QStringView(u"新建分组 "), QStringView(u"分组 "), QStringView(u"group ")}) {
                if (text.startsWith(prefix, Qt::CaseInsensitive)) {
                    newName = text.mid(prefix.size()).trimmed();
                    break;
                }
            }
            if (!newName.isEmpty()) {
                capture::PinGroupStore probe = groups;
                QString err;
                if (probe.createGroup(newName, &err)) {
                    items.append(QJsonObject {{u"id"_s, u"pinGroupCreate:"_s + newName},
                        {u"title"_s, tr("新建并切换到贴图分组「%1」").arg(newName)},
                        {u"subtitle"_s, tr("创建新分组并设为当前贴图分组")}, {u"icon"_s, u"glyph:U+E710"_s},
                        {u"actions"_s, QJsonArray {QJsonObject {{u"id"_s, u"default"_s}, {u"title"_s, tr("新建")}}}}});
                }
            }
        }
        add(u"settings"_s, tr("截图设置"), tr("快捷键、鼠标、贴图、打码和工具条"), u"E713"_s, u"设置 选项 配置 快捷键 settings options preferences config hotkey"_s);
        m_protocol.respond(id, QJsonObject {{u"items"_s, items}});
    } else if (method == u"action") {
        const QString item = params.value(u"item"_s).toObject().value(u"id"_s).toString();
        if (item == u"screenshotHistory") {
            // Keep the launcher visible and switch straight into the screenshot history keyword.
            m_protocol.respond(id, QJsonObject {{u"effects"_s, QJsonArray {}}});
            openScreenshotHistory();
            return;
        }
        m_protocol.respond(id, QJsonObject {{u"effects"_s, QJsonArray {QJsonObject {{u"type"_s, u"hide"_s}}}}});
        const auto run = [this, item] {
            if (item == u"settings")
                showSettings();
            else if (item.startsWith(u"pinGroupCreate:")) {
                const QString name = item.mid(15).trimmed();
                QString err;
                if (const auto created = pins().createGroup(name, nullptr, &err)) {
                    pins().switchGroup(created->id);
                    notify(tr("贴图分组"), tr("已新建并切换到分组「%1」").arg(created->name));
                } else if (!err.isEmpty()) {
                    notify(tr("贴图分组"), err);
                }
            } else if (item == u"pinGroup:*") {
                pins().showAllGroups();
                notify(tr("贴图分组"), tr("已显示全部分组（共 %1 张）").arg(pins().count()));
            } else if (item.startsWith(u"pinGroup:")) {
                const QString groupId = item.mid(9);
                pins().switchGroup(groupId);
                notify(tr("贴图分组"), tr("已切换到分组「%1」（%2 张）")
                    .arg(pins().groups().nameOf(groupId)).arg(pins().pinCountInGroup(groupId)));
            } else if (m_capture && item == u"delay")
                m_capture->startDelayed(m_settings.options().delay);
            else if (item == u"last")
                pinCurrentImage();
            else if (item == u"pinHistory")
                showPinHistory();
            else if (item == u"openRecordingFolder")
                openRecordingFolder();
            else if (item == u"openSaveFolder")
                openSaveFolder();
            else if (item == u"present")
                togglePresenter();
            else if (item == u"ocr")
                startOcr(OcrMode::Read);
            else if (item == u"ocrTable")
                startOcr(OcrMode::ReadTable);
            else if (item == u"translate")
                startOcr(OcrMode::Translate);
            else if (item == u"capturePin")
                startPinCapture();
            else if (item == u"captureCopy")
                startCopyCapture();
            else if (item == u"captureWindow" || item == u"captureScreen")
                startWholeCapture(item == u"captureWindow");
            else if (m_capture && item == u"long")
                m_capture->triggerLong();
            else if (m_capture && item == u"record")
                m_capture->triggerRecord();
            else if (m_capture)
                m_capture->trigger();
        };
        // Enter needs time for the host to apply "hide" and slide out.
        // Shortcuts, favorites and gestures can arrive with nothing to hide.
        if (params.value(u"launcherVisible"_s).toBool(true)) // older hosts omit it
            QTimer::singleShot(200ms, this, run);
        else
            run();
    } else if (method == u"trayMenu") {
        m_protocol.respond(id, QJsonObject {{u"items"_s, trayMenu()}});
    } else if (method == u"picture") { // "pictures" in plugin.json
        const QString action = params.value(u"action"_s).toString();
        const QString file = params.value(u"file"_s).toString();
        const qint64 clipId = params.value(u"clipId"_s).toInteger();
        const bool screenshot = params.value(u"screenshot"_s).toBool();
        if (action == u"pin")
            pinPicture(file, screenshot, params.value(u"slot"_s).toInt(), clipId <= 0 && !screenshot);
        else if (action == u"hang") // a picture file onto the 晾衣绳; "hung": an older version says nothing
            hangPicture(file);
        else if (action == u"edit" && clipId > 0) // a picture of the history
            editPicture(clipId, file, params.value(u"project"_s).toString());
        else if (action == u"edit") // a picture file: a 文件 entry of the clipboard history, a file's row
            editFile(file);
        else if (action == u"editFor") // another plugin's picture (Win顺's picture_edit); "editing": an older version says nothing
            editFor(params.value(u"session"_s).toString(), file, params.value(u"project"_s).toString());
        else if (action == u"pinText") { // copied words (GitHub #388); "pinned": an older version says nothing
            const QString text = params.value(u"text"_s).toString().left(pinimage::kPinTextChars);
            if (capture::PinWindow* pin = pinText(text)) {
                capture::PinHistoryEntry entry;
                entry.image = pin->image();
                entry.origin = pin->fullOrigin();
                entry.anchor = pin->fullOrigin();
                entry.fitted = true;
                entry.screenshot = false;
                entry.copiedText = text;
                recordPinHistory(std::move(entry), pin);
            }
        }
        m_protocol.respond(id, QJsonObject {{u"pinned"_s, action == u"pinText"}, {u"hung"_s, action == u"hang"},
                               {u"editing"_s, action == u"editFor"}});
    } else if (method == u"showSettings") {
        showSettings();
        m_protocol.respond(id, QJsonObject {});
    } else if (method == u"shutdown") {
        shutdown();
        m_protocol.respond(id, QJsonObject {});
        QTimer::singleShot(0, qApp, &QCoreApplication::quit);
    } else {
        m_protocol.respondError(id, -32601, u"Unknown method: "_s + method);
    }
}

void CaptureApp::notified(const QString& method, const QJsonObject& params)
{
    if (method == u"hotkey" && m_hostHotkeys && !m_settings.recordingHotkey()) {
        const auto timing = HotkeyTiming::received(params, static_cast<qint64>(::GetTickCount64()));
        const QString key = hotkeys::normalized(params.value(u"key"_s).toString());
        const auto& o = m_settings.options();
        const std::pair<int, QString> shortcuts[] {{CaptureKey, o.hotkey}, {PinsKey, o.pinsHotkey},
            {PinsRestoreKey, o.pinsRestoreHotkey}, {LastPinKey, o.lastPinHotkey}, {PresentKey, o.presentHotkey},
            {PrintScreenKey, o.printScreen ? u"PrintScreen"_s : QString()}, {OcrKey, o.ocrHotkey},
            {OcrTableKey, o.ocrTableHotkey}, {TranslateKey, o.translateHotkey}, {PinCaptureKey, o.pinCaptureHotkey},
            {PinGroupKey, o.pinGroupHotkey}, {CopyCaptureKey, o.copyCaptureHotkey}, {PinHistoryKey, o.pinHistoryHotkey}};
        for (const auto& [id, shortcut] : shortcuts) {
            if (!key.isEmpty() && key == hotkeys::normalized(shortcut)) {
                hotkey(id, timing);
                break;
            }
        }
    } else if (method == u"menu")
        menuChosen(params.value(u"id"_s).toString());
    else if (method == u"appearance")
        applyAppearance(params);
    else if (method == u"clipboard-write")
        hostClipboardWrite(params);
    else if (method == u"trimMemory")
        giveMemoryBack();
}

void CaptureApp::giveMemoryBack()
{
    if (m_capture && !m_capture->busy())
        m_capture->releaseStandby();
    QPixmapCache::clear();
    if (m_idleTrim)
        m_idleTrim->giveBackNow();
}

// Win顺's copy on its way to the clipboard (App's clipboard-write notices).
void CaptureApp::hostClipboardWrite(const QJsonObject& params)
{
    const QString state = params.value(u"state"_s).toString();
    if (state == u"started") {
        // The clipboard is about to hold something else: a pin now is not the
        // clipboard the last pin left (#446), and it reads what comes, not
        // what is there — the picture before it, or the capture.
        m_lastPinnedClipboardSeq = 0;
        const qint64 begun = QDateTime::currentMSecsSinceEpoch();
        m_hostClipboardWrite->begunMs = begun;
        m_hostClipboardWrite->writing = true;
        // A host gone quiet mid-write holds no pin up.
        QTimer::singleShot(2500, this, [this, begun] {
            if (m_hostClipboardWrite->begunMs.load() == begun)
                m_hostClipboardWrite->writing = false;
        });
    } else if (state == u"done") {
        m_hostClipboardWrite->writing = false;
    }
}

// On the way out: PrtScn goes back to the Snipping Tool (taken again at the
// next start), the hotkeys and the pins go with the process.
void CaptureApp::shutdown()
{
    ++m_hotkeyRevision;
    m_guardWatch.stop();
    m_rawKeys.reset();
    if (m_hostHotkeys)
        m_protocol.tool(u"register_hotkeys"_s, {{u"keys"_s, QJsonArray()}});
    if (m_presenter)
        m_presenter->presenter().close();
    m_line.reset();
    for (int id = CaptureKey; id <= LastRegisteredKey; ++id)
        ::UnregisterHotKey(m_window, id);
    m_printScreenWatch.reset(); // before the value goes back: that is not for taking again
    const QString before = m_settings.options().printScreenBefore;
    std::optional<DWORD> value;
    if (!before.isEmpty() && (!printscreen::decode(before, &value) || printscreen::write(value)))
        m_settings.update([](CaptureOptions& o) { o.printScreenBefore.clear(); });
    m_applyLater.stop();
}

// ---- what App did -------------------------------------------------------------------

void CaptureApp::apply()
{
    if (!m_started)
        return;
    const CaptureOptions& o = m_settings.options();
    if (!m_capture) {
        capture::Capture::Callbacks callbacks;
        callbacks.copy = [this](const QImage& image, const QByteArray& project, const QString& origin,
                             const capture::Capture::Callbacks::Read& read) {
            copyImage(image, project, true, true, origin, read, shutter());
            hangOnLine(image, project);
        };
        // Ctrl+S and F3: in the screenshot history too, the clipboard left alone.
        callbacks.record = [this](const QImage& image, const QByteArray& project, const capture::Capture::Callbacks::Read& read) {
            copyImage(image, project, false, true, {}, read);
            hangOnLine(image, project);
        };
        // F4, 挂到晾衣绳: in the screenshot history as those, and on the line because it was sent there.
        callbacks.hang = [this](const QImage& image, const QByteArray& project, const capture::Capture::Callbacks::Read& read) {
            copyImage(image, project, false, true, {}, read);
            hangByUser(image, project);
        };
        callbacks.collage = [this](const QImage& image, const QRect& where) { addToCollage(image, where); };
        callbacks.captured = [this](capture::Capture::CapturedShot shot) {
            m_lastPinnedClipboardSeq = 0; // a new capture supersedes any cached clipboard-unchanged shortcut
            capture::PinHistoryEntry entry;
            entry.image = std::move(shot.image);
            entry.project = std::move(shot.project);
            entry.origin = shot.origin;
            entry.anchor = shot.origin;
            entry.fitted = false;
            entry.screenshot = true;
            entry.captureHistoryId = std::move(shot.captureHistoryId);
            entry.clipboardOriginId = std::move(shot.clipboardOriginId);
            entry.clipboardSeq = shot.clipboardSeq;
            entry.createdMs = QDateTime::currentMSecsSinceEpoch();
            recordPinHistory(std::move(entry), shot.pinned);
        };
        callbacks.annotateStyles = [this] { return m_settings.options().annotateStyles; };
        callbacks.annotateStylesChanged = [this](const QString& json) {
            if (json != m_settings.options().annotateStyles)
                m_settings.update([&](CaptureOptions& next) { next.annotateStyles = json; });
        };
        callbacks.lastTools = [this] { return m_settings.options().lastTools; };
        callbacks.lastToolsChanged = [this](const QStringList& names) {
            m_settings.update([&](CaptureOptions& next) { next.lastTools = names; });
        };
        callbacks.copyColor = [this](const QString& hex) { copyText(hex); };
        callbacks.savePrefs = [this] { return m_settings.options().savePrefs(); };
        callbacks.saved = [this](const QString& path, const QString& error) {
            notifySaved(path, error, false, error.isEmpty() && shutter());
        };
        callbacks.autoSaved = [this](const QString& path, const QString& error, const QString& stage) {
            Q_UNUSED(path);
            if (error.isEmpty()) {
                if (m_idleTrim)
                    m_idleTrim->poke();
                return;
            }
            const QString format = m_settings.options().saveFormat;
            qWarning().noquote() << u"Screen capture: auto-save failed (stage=%1, format=%2)"_s.arg(stage, format);
            diagnostics::record(u"capture-auto-save-failed"_s, {{u"stage"_s, stage}, {u"format"_s, format}});
            notify(tr("截图没能自动保存"),
                tr("%1。请检查截图设置里的保存文件夹权限或磁盘空间；如仍异常，请在“设置 › 常规 › 诊断日志”导出 WinShun-diagnostics.zip 发给开发者。")
                    .arg(error));
        };
        callbacks.ended = [this] {
            m_stallWatch.reset();
            m_idleTrim->poke();
        };
        callbacks.cannotShow = [this](const QString& why) { notify(tr("截图"), why); };
        callbacks.openCaptureSurface = [this](HWND fullScreenHwnd, const QString& pipeName,
                                           std::function<void(capture::CaptureSurfaceBridge::OpenReply)> done) {
            m_protocol.tool(u"capture_surface_open"_s,
                {{u"window"_s, QString::number(reinterpret_cast<quintptr>(fullScreenHwnd))}, {u"pipe"_s, pipeName}},
                [done = std::move(done)](const QJsonValue& result, const QString& error) mutable {
                    if (!done)
                        return;
                    if (!error.isEmpty()) {
                        const QString reason = error.startsWith(u"Unknown tool"_s) ? u"old-host"_s : u"host-error"_s;
                        done({false, 0, reason, ERROR_NOT_SUPPORTED});
                        return;
                    }
                    const QJsonObject obj = result.toObject();
                    if (obj.value(u"ok"_s).toBool()) {
                        done({true, static_cast<DWORD>(obj.value(u"pid"_s).toInteger()), {}, ERROR_SUCCESS});
                    } else {
                        done({false, 0, obj.value(u"reason"_s).toString(u"failed"_s),
                            static_cast<DWORD>(obj.value(u"error"_s).toInteger())});
                    }
                });
        };
        callbacks.closeCaptureSurface = [this] { m_protocol.tool(u"capture_surface_close"_s, {}); };
        callbacks.ocr = [this](const QImage& image, double dpr, const QRect& where) { ocrPressed(image, dpr, where); };
        callbacks.formula = [this](const QImage& image, const QRect& where) { showFormula(image, where); };
        callbacks.ocrThen = [this](const QImage& image, double dpr, const QRect& where, capture::CaptureSession::Action then,
                                const capture::Capture::Callbacks::Read& read) {
            using Action = capture::CaptureSession::Action;
            if (then == Action::OcrTranslate) {
                translateInPlace(image, dpr, where, read);
                return;
            }
            if (then == Action::OcrTable) {
                readScreenTable(image, dpr, where);
                return;
            }
            // Shift+C: copied and said in the card, with 编辑, as 识别屏幕文字 does (GitHub #489).
            if (then == Action::OcrCopy) {
                readScreenText(image, dpr, where);
                return;
            }
            captureOcrThen(image, dpr, where, then == Action::OcrSearch ? OcrThen::Search : OcrThen::Web);
        };
        callbacks.readText = [this](const QImage& image, double dpr, const QRect& where) { readScreenText(image, dpr, where); };
        // Not in the frozen picture: hidden, and one composition waited for, so
        // the grab right after does not still find it on the screen.
        callbacks.starting = [this] {
            ensureUiFonts();
            watchStalls();
            // What the last capture after an emptying needed, read back while
            // this one starts (HotPages, as the launcher's, GitHub #265): the
            // working set is emptied 20 s after a capture, and minutes later
            // Windows may have given the pages away. Still in memory, it
            // costs next to nothing.
            if (m_hotPages->bytes() > 0)
                std::thread([pages = m_hotPages->pages()] { pages.prefetch(); }).detach();
            if (m_idleTrim)
                m_idleTrim->used();
            m_recordPages = m_idleTrim->takeTrimmed();
            const bool bubble = closeOcrBubble();
            const bool line = m_line && m_line->hideNow();
            const bool again = hideKeyAgainHint(); // the second press starts this capture: its hint is not in the picture
            if (bubble || line || again)
                ::DwmFlush();
        };
        callbacks.shown = [this] {
            if (std::exchange(m_recordPages, false)) {
                auto exclude = m_capture ? m_capture->transientBlocks()
                                         : std::vector<std::pair<const void*, std::size_t>> {};
                std::thread([pages = m_hotPages, exclude = std::move(exclude)] {
                    try {
                        PageSet resident = PageSet::resident();
                        if (!exclude.empty())
                            resident = resident.without(PageSet::within(exclude));
                        pages->pruneUncommitted();
                        pages->learn(resident.without(pages->pages()));
                    } catch (...) {
                    }
                }).detach();
            }
        };
        callbacks.pins = [this] { return &pins(); };
        callbacks.smart = smartHooks();
        // 长截图: straight into the editing window (Enter copies, Ctrl+S saves, F3 pins).
        callbacks.longCapture = [this](const QImage& picture) {
            capture::CaptureEditor* editor = this->editor();
            if (!editor || !editor->openImage(picture))
                notify(tr("长截图"), tr("没能打开编辑窗口。"));
        };
        callbacks.openQrLink = [this](const QString& url, const QRect& where) {
            // Keep the text available to copy if the host rejects the request.
            m_protocol.tool(u"open_url"_s, {{u"url"_s, url}}, [this, url, where](const QJsonValue&, const QString& error) {
                if (!error.isEmpty()) {
                    const QStringList codes {url};
                    showCaptureOcr(QImage(), 1.0, where, &codes);
                }
            });
        };
        callbacks.qr = [this](const QStringList& codes, const QRect& where) { showCaptureOcr(QImage(), 1.0, where, &codes); };
        callbacks.colorFormatChanged = [this](const QString& name) {
            if (name != m_settings.options().colorFormat)
                m_settings.update([&](CaptureOptions& next) { next.colorFormat = name; });
        };
        callbacks.sizePresetsChanged = [this](const QString& text) {
            if (text != m_settings.options().sizePresets)
                m_settings.update([&](CaptureOptions& next) { next.sizePresets = text; });
        };
        callbacks.keyHintsKept = [this](bool on) { m_settings.setCaptureKeyHints(on); }; // the panel's 不再显示 / 一直显示
        callbacks.windowsOnlyChanged = [this](bool on) { m_settings.setCaptureWindowsOnly(on); }; // Tab (#360): kept for the next capture
        callbacks.recording.preferences = [this] {
            const CaptureOptions& p = m_settings.options();
            return capture::Recorder::Preferences {p.recordingFolder, p.recordingSystemAudio, p.recordingMicrophone,
                static_cast<capture::Recorder::Quality>(p.recordingQuality), p.recordingCursor, p.recordingCountdown,
                p.recordingClicks, static_cast<capture::Recorder::Format>(p.recordingFormat),
                static_cast<capture::Recorder::KeyDisplay>(capture::keycaps::modeFromName(p.recordingKeys)),
                p.recordingMouseButtons, p.recordingFrameRate, p.recordingCursorTrail,
                static_cast<capture::Recorder::KeyPlace>(capture::keycaps::placeFromName(p.recordingKeysPlace))};
        };
        callbacks.recording.remember = [this](const capture::Recorder::Preferences& prefs) {
            m_settings.update([&](CaptureOptions& next) {
                next.recordingFolder = prefs.folder;
                next.recordingSystemAudio = prefs.systemAudio;
                next.recordingMicrophone = prefs.microphone;
                next.recordingQuality = prefs.quality;
                next.recordingFrameRate = prefs.frameRate;
                next.recordingCursor = prefs.cursor;
                next.recordingCountdown = prefs.countdown;
                next.recordingClicks = prefs.clickHighlights;
                next.recordingFormat = prefs.format;
                next.recordingKeys = capture::keycaps::modeName(static_cast<capture::keycaps::Mode>(prefs.keys));
                next.recordingMouseButtons = prefs.mouseButtons;
                next.recordingKeysPlace = capture::keycaps::placeName(static_cast<capture::keycaps::Place>(prefs.keysPlace));
                next.recordingCursorTrail = prefs.cursorTrail;
            });
        };
        callbacks.recording.finished = [this] { m_idleTrim->poke(); };
        // Drawing while recording is the presenter's: its strokes are pixels on the screen, so they are in the video.
        callbacks.recording.draw = [this] { togglePresenter(); };
        callbacks.recording.clicks = [this](std::shared_ptr<capture::recording::ClickStream> input) {
            m_clicks.reset();
            if (!input)
                return true;
            m_clicks = std::make_unique<RawClicks>(std::move(input));
            if (!m_clicks->active())
                m_clicks.reset();
            return m_clicks != nullptr;
        };
        // The screenshot's hotkey and PrtScn (taken over) end a recording
        // (Capture::trigger): their keys are not shown in it (GitHub #98).
        callbacks.recording.ownKeys = [this] {
            std::vector<capture::keycaps::Hotkey> keys;
            UINT modifiers = 0;
            UINT vk = 0;
            if (hotkeys::parse(m_settings.options().hotkey, &modifiers, &vk))
                keys.push_back(capture::keycaps::fromRegistered(modifiers, vk));
            if (m_settings.options().printScreen)
                keys.push_back({0, VK_SNAPSHOT});
            return keys;
        };
        callbacks.accent = [this] {
            ensureTheme();
            return SystemTheme::nativeColor("accentFill", SystemTheme::accentColor());
        };
        callbacks.panelRadius = [this] {
            ensureTheme();
            return SystemTheme::nativeReal("menuRadius", win::roundedCorners() ? 8 : 0);
        };
        callbacks.historyWritten = [this] {
            if (m_idleTrim)
                m_idleTrim->poke();
        };
        callbacks.graphicsReleased = [this] { reclaimMemory(); };
        callbacks.memoryShort = [this] { return m_idleTrim && m_idleTrim->shortOfMemory(); };
        callbacks.prewarming = [this] { ensureUiFonts(); };
        m_capture = std::make_unique<capture::Capture>(&m_qml, std::move(callbacks));
        // A moment after the start, out of sight: the first hotkey of the run
        // then shows as fast as the next ones (see Capture::prewarm).
        m_capture->prewarm(3s);
    }
    m_capture->setCopyOnSelect(o.copyOnSelect);
    m_capture->setKeepTool(o.keepTool);
    m_capture->setGridLines(o.gridLines);
    m_capture->setLineWeight(capture::lineWeightFromName(o.lineWeight));
    m_capture->setMagnifier(o.magnifier);
    m_capture->setKeyHints(o.keyHints);
    m_capture->setPinOnCopy(o.pinOnCopy);
    m_capture->setMouseActions({o.mouseDoubleLeft, o.mouseRight, o.mouseMiddle, o.mouseBack, o.mouseForward});
    m_capture->setHiddenButtons(o.toolbarHidden.split(u',', Qt::SkipEmptyParts));
    m_capture->setLineAvailable(o.line);
    m_capture->setToolbarOrder(o.toolbarOrder);
    m_capture->setButtonFamilies(o.toolbarFamilies);
    m_capture->setToolbarFoldSecondRow(o.toolbarFoldSecondRow);
    m_capture->setIncludeCursor(o.cursor);
    m_capture->setDefaultCornerRadius(o.cornerRadius);
    m_capture->setHdrFile(o.hdrFile);
    m_capture->setElementDetection(o.controlsUia);
    m_capture->setWindowsOnly(o.windowsOnly);
    m_capture->setHoverAnimation(capture::hoverSpeedFromName(o.hoverAnimation));
    m_capture->setDelay(o.delay);
    m_capture->setHistory(QDir(m_dataDir).filePath(u"capture-history"_s), o.historyCount);
    m_capture->setColorFormat(capture::colorFormatFromName(o.colorFormat));
    m_capture->setSizePresets(o.sizePresets);
    // The pin and save keys and the pin window's (#187): open pins and an open editor too.
    m_capture->setKeys(o.keys);
    // A save folder chosen: Save goes straight into it, as in 0.16 (#194).
    m_capture->setSaveDirect(!o.saveFolder.isEmpty());
    m_capture->setAutoSave(o.autoSave);
    const bool pinsOnly = o.pinSource == u"pins"_s;
    m_pinHistory.setLimit(o.pinHistoryCount);
    m_pinHistory.setOrder(capture::pinHistoryOrderFromName(o.pinHistoryOrder));
    m_pinHistory.setPinsOnly(pinsOnly);
    m_capture->setKeepLast(!m_pinHistory.enabled());
    if (!m_pinHistory.enabled() || pinsOnly)
        m_lastPinnedClipboardSeq = 0;
    if (!m_pinHistory.enabled())
        m_diskHistoryTried.clear();
    refreshPinHistoryWindow();
    if (m_pins) {
        m_pins->setDoubleClick(capture::pinDoubleClickFromName(o.pinDoubleClick));
        m_pins->setKeys(o.keys);
        m_pins->setKeyHints(o.keyHints);
        m_pins->setAutoOcr(o.pinAutoOcr);
        m_pins->setFramed(o.pinFrame);
        m_pins->setMergeLines(o.ocrMergeLines);
        if (!m_persistingPinGroups)
            m_pins->loadGroups(o.pinGroups, o.activePinGroup);
    }
    applyPinKeep();
    if (m_captureOcr) {
        m_captureOcr->setMergeLinesByDefault(o.ocrMergeLines);
        m_captureOcr->setAutoCopy(o.ocrAutoCopy);
    }
    if (m_editor) {
        m_editor->setKeepTool(o.keepTool);
        m_editor->setKeys(o.keys);
        m_editor->setLineAvailable(o.line);
        m_editor->setSaveDirect(!o.saveFolder.isEmpty());
    }
    if (m_collage)
        m_collage->setKeys(o.keys.text(capture::KeyAction::Collage), !o.saveFolder.isEmpty());
    if (m_bubbleWindow)
        m_bubbleWindow->setProperty("hideSeconds", o.ocrBubbleSeconds);
    applyLine();

    // PrtScn: taken from the Snipping Tool while it is wanted, the value
    // found then kept in PrintScreenBefore and put back after. GitHub #322:
    // taken whenever it is not 0, kept or not (an update's late old process, or
    // Windows, may have put it back), and watched while wanted (printScreenChanged).
    QString before = o.printScreenBefore;
    QString note;
    m_retakes.clear();
    m_retakesStopped = false;
    if (o.printScreen) {
        if (!m_printScreenWatch) // before the value is read: a change in between is not lost
            m_printScreenWatch = std::make_unique<RegistryWatch>(printscreen::kKeyboardKey, [this] { printScreenChanged(); });
        const std::optional<DWORD> now = printscreen::read();
        if (printscreen::snippingToolOwns(now)) {
            if (!printscreen::write(DWORD {0}))
                note = tr("没能改 PrtScn 的设置，它还会打开截图工具。");
            else if (before.isEmpty()) // an original already kept is not overwritten by what was found later
                before = printscreen::encode(now);
        }
    } else {
        m_printScreenWatch.reset(); // before the value goes back: that is not for taking again
        if (!before.isEmpty()) {
            std::optional<DWORD> value;
            if (!printscreen::decode(before, &value))
                before.clear(); // unreadable: nothing to put back
            else if (printscreen::write(value))
                before.clear();
            else
                note = tr("没能把 PrtScn 的设置改回去。");
        }
    }
    if (before != o.printScreenBefore) {
        QSignalBlocker quiet(&m_settings); // saved, not applied again
        m_settings.update([&](CaptureOptions& next) { next.printScreenBefore = before; });
    }
    if (!note.isEmpty() && !(m_settingsWindow && m_settingsWindow->isVisible()))
        notify(tr("截图"), note);
    CaptureSettings::Problems problems;
    problems.note = note;
    m_settings.setProblems(problems); // the hotkeys' come next
    applyHotkeys();
}

// The keyboard settings were written (our own take too: the value is 0 then,
// nothing to do). GitHub #322: PrtScn went back to the Snipping Tool (an old
// process putting its value back late on an update, Windows, another program)
// and is taken again. A program that keeps doing it is not fought for ever:
// the 4th time within a minute it is said once and left until the next apply().
// The capture's own watch (Capture::watchTick, "capture-stall") says how long
// this thread did not answer, never what it was in: stalls of a fixed two
// seconds right as the overlay came up were reported for weeks with nothing
// to tell their cause. From the hotkey to the overlay's end a thread of its
// own asks every 100 ms; 300 ms with no answer and the calls this thread is
// in go into the journal ("ui-stall"), with those of every other thread the
// first time (the one that draws, the graphics driver's), then twice more
// while it lasts. `capture_ms` is the time since the hotkey.
void CaptureApp::watchStalls()
{
    if (!diagnostics::enabled())
        return;
    QElapsedTimer began;
    began.start();
    m_stallWatch.reset(); // one at a time: its window class and events are per watch
    m_stallWatch = std::make_unique<UiStallWatch>(
        [began](const QString& event, QJsonObject details) {
            details.insert(u"capture_ms"_s, began.elapsed());
            diagnostics::record(event, std::move(details));
        },
        UiStallWatch::Options {.every = 100ms, .late = 300ms, .again = 700ms, .samples = 3, .stalls = 6, .others = true});
}

void CaptureApp::printScreenChanged()
{
    if (!m_settings.options().printScreen || m_retakesStopped)
        return;
    const std::optional<DWORD> value = printscreen::read();
    if (!printscreen::snippingToolOwns(value))
        return;
    if (!m_retakes.allow(printscreen::RetakeLimit::Clock::now())) {
        m_retakesStopped = true;
        qWarning().noquote() << u"PrtScn: not taken back again, something keeps putting it back (value is %1)"_s.arg(
            printscreen::encode(value));
        const QString note = tr("没能改 PrtScn 的设置，它还会打开截图工具。");
        // Only the note is new: the hotkeys' problems stay as they are.
        CaptureSettings::Problems problems = m_settings.problems();
        problems.note = note;
        m_settings.setProblems(problems);
        if (!(m_settingsWindow && m_settingsWindow->isVisible()))
            notify(tr("截图"), note);
        return;
    }
    qInfo().noquote() << u"PrtScn: taken back from the Snipping Tool (value was %1)"_s.arg(printscreen::encode(value));
    if (!printscreen::write(DWORD {0}))
        qWarning() << "PrtScn: could not take it back";
}

void CaptureApp::applyHotkeys()
{
    const quint64 revision = ++m_hotkeyRevision;
    for (int id = CaptureKey; id <= LastRegisteredKey; ++id)
        ::UnregisterHotKey(m_window, id);
    if (m_settings.recordingHotkey()) {
        m_rawKeys.reset(); // what is pressed is the settings window's, not a shortcut
        if (m_hostHotkeys)
            m_protocol.tool(u"register_hotkeys"_s, {{u"keys"_s, QJsonArray()}});
        return; // the keys being pressed must reach the settings window (Win顺 is told nothing: a moment)
    }
    // 再按一次 and 不响应, in a game: the keys they hold back are not held at
    // all there, or the game would not get them either (GameGuard.h's
    // guardedKeysLetGo). Looked at four times a second while one of them is the
    // choice, and by nothing else: what makes a game (full screen, the pointer
    // hidden and kept) changes without the window in front changing.
    const auto guarding = static_cast<GuardedKeys>(m_settings.options().guardedKeys);
    const bool watched = m_capture && guarding != GuardedKeys::Go;
    m_presenterSeen = presenterOpen(); // what letGoInGame is told below, and the watch compares with
    if (!watched) {
        m_guardWatch.stop();
        m_keysLetGo = false;
    } else if (!m_guardWatch.isActive()) {
        m_keysLetGo = keysLetGoNow(guarding, foreground::facts());
        m_guardWatch.start();
    }
    // 再按一次 still needs the presses of those keys: read from the keyboard
    // while the game has them (RawKeys). Without raw input, held as before: the
    // first press is the hint's, and the game does not hear it.
    if (!guardedKeysListened(guarding, m_keysLetGo))
        m_rawKeys.reset();
    else if (!m_rawKeys) {
        m_rawKeys = std::make_unique<RawKeys>([this](int id, DWORD time) {
            // Not from inside the window's procedure: a capture started there, or
            // this ended, would be pulled from under it.
            QMetaObject::invokeMethod(this, [this, id, time] {
                hotkey(id, HotkeyTiming::local(time, ::GetTickCount64()), true);
            }, Qt::QueuedConnection);
        });
        if (!m_rawKeys->active()) {
            diagnostics::record(u"capture-raw-keys-unavailable"_s, {{u"active"_s, false}});
            m_rawKeys.reset();
        }
    }
    const bool listenable = m_rawKeys != nullptr;
    std::vector<ListenedKey> listened;
    QStringList declared; // ours, held now or not: Win顺 leaves them alone
    QStringList wanted;
    bool failed = false;
    CaptureSettings::Problems problems;
    if (m_capture) {
        const CaptureOptions& o = m_settings.options();
        const auto take = [this, guarding, listenable, &listened, &declared, &wanted, &failed](int id, const QString& hotkey) -> QString {
            UINT modifiers = 0;
            UINT vk = 0;
            if (hotkey.isEmpty())
                return {};
            const bool valid = hotkeys::parse(hotkey, &modifiers, &vk);
            if (valid)
                declared.append(hotkey);
            if (valid && m_keysLetGo) {
                if (guarding == GuardedKeys::Ignore) {
                    if (letGoInGame(id, modifiers, presenterOpen()))
                        return {};
                } else if (listenable && startsCapture(id)) {
                    listened.push_back({id, modifiers, vk});
                    return {};
                }
            }
            if (valid)
                wanted.append(hotkey);
            if (valid && (m_hostHotkeys || ::RegisterHotKey(m_window, id, modifiers, vk)))
                return {};
            failed = true;
            return hotkeyProblem(hotkey);
        };
        if (o.printScreen)
            take(PrintScreenKey, u"PrintScreen"_s);
        problems.note = m_settings.captureNote();
        const auto registerOrClash = [&](int id, const QString& key, const QString& clash) {
            return !clash.isEmpty() ? clash : take(id, key);
        };
        problems.hotkey = registerOrClash(CaptureKey, o.hotkey, m_settings.captureHotkeyClash());
        problems.pinsHotkey = registerOrClash(PinsKey, o.pinsHotkey, m_settings.pinsHotkeyClash());
        problems.pinsRestoreHotkey = registerOrClash(PinsRestoreKey, o.pinsRestoreHotkey, m_settings.pinsRestoreHotkeyClash());
        problems.lastPinHotkey = registerOrClash(LastPinKey, o.lastPinHotkey, m_settings.lastPinHotkeyClash());
        problems.presentHotkey = registerOrClash(PresentKey, o.presentHotkey, m_settings.presentHotkeyClash());
        problems.ocrHotkey = registerOrClash(OcrKey, o.ocrHotkey, m_settings.ocrHotkeyClash());
        problems.ocrTableHotkey = registerOrClash(OcrTableKey, o.ocrTableHotkey, m_settings.ocrTableHotkeyClash());
        problems.translateHotkey = registerOrClash(TranslateKey, o.translateHotkey, m_settings.translateHotkeyClash());
        problems.pinCaptureHotkey = registerOrClash(PinCaptureKey, o.pinCaptureHotkey, m_settings.pinCaptureHotkeyClash());
        problems.pinGroupHotkey = registerOrClash(PinGroupKey, o.pinGroupHotkey, m_settings.pinGroupHotkeyClash());
        problems.copyCaptureHotkey = registerOrClash(CopyCaptureKey, o.copyCaptureHotkey, m_settings.copyCaptureHotkeyClash());
        problems.pinHistoryHotkey = registerOrClash(PinHistoryKey, o.pinHistoryHotkey, m_settings.pinHistoryHotkeyClash());
        if (m_presenter)
            m_presenter->setHotkeyText(o.presentHotkey);
        m_settings.setProblems(problems); // shown next to each shortcut
    }
    if (m_rawKeys) {
        if (listened.empty())
            m_rawKeys.reset(); // no key of ours to hear
        else
            m_rawKeys->setKeys(std::move(listened));
    }
    // Win顺 leaves these to the plugin (winshun/hotkeys): Win+Shift+S, its
    // taskbar search's second key, and its quick paste's digits. One it held
    // is free a moment after it is told: tried once more then, and the
    // problems said after that.
    // The command "capture" (plugin.json) has its shortcut here, in the
    // plugin's own settings: told too, so Win顺's card shows this one.
    std::optional<QString> captureKey;
    if (m_capture) {
        const QString& key = m_settings.options().hotkey;
        UINT modifiers = 0;
        UINT vk = 0;
        captureKey = hotkeys::parse(key, &modifiers, &vk) ? key : QString();
    }
    if (declared != m_reportedHotkeys || captureKey != m_reportedCaptureKey) {
        m_reportedHotkeys = declared;
        m_reportedCaptureKey = captureKey;
        QJsonObject params {{u"keys"_s, QJsonArray::fromStringList(declared)}};
        if (captureKey)
            params.insert(u"commands"_s, QJsonObject {{u"capture"_s, *captureKey}});
        m_protocol.notify(u"winshun/hotkeys"_s, params);
        if (failed) {
            QTimer::singleShot(300, this, &CaptureApp::applyHotkeys);
            return;
        }
    }
    if (m_hostHotkeys) {
        m_protocol.tool(u"register_hotkeys"_s, {{u"keys"_s, QJsonArray::fromStringList(wanted)}},
            [this, revision, problems](const QJsonValue& result, const QString& error) mutable {
                if (revision != m_hotkeyRevision)
                    return; // a recording, edit or shutdown overtook this reply
                const auto errors = result.toObject().value(u"errors"_s).toObject();
                // Who has a key, where it is Win顺 itself (its words, its language).
                const auto reasons = result.toObject().value(u"reasons"_s).toObject();
                const auto& o = m_settings.options();
                // A key set twice: the later row is the one without it, as
                // when the plugin registers them itself.
                QStringList taken;
                if (o.printScreen)
                    taken.append(hotkeys::normalized(u"PrintScreen"_s));
                const auto problem = [&](const QString& key) {
                    const QString normal = hotkeys::normalized(key);
                    const bool again = !normal.isEmpty() && taken.contains(normal);
                    taken.append(normal);
                    if (errors.value(key).toInt() == ERROR_INVALID_PARAMETER) // parses, but not a shortcut Win顺 takes
                        return QCoreApplication::translate("ws::captureplugin::CaptureApp", "无法识别“%1”，请重新设置。").arg(key);
                    if (again)
                        return QCoreApplication::translate("ws::captureplugin::CaptureApp", "“%1” 已用于另一个截图快捷键，请换一个。").arg(key);
                    if (key.isEmpty() || (!normal.isEmpty() && error.isEmpty() && !errors.contains(key)))
                        return QString();
                    const QString reason = reasons.value(key).toString();
                    return reason.isEmpty() ? hotkeyProblem(key) : reason;
                };
                const auto hostOrClash = [&](const QString& key, const QString& clash) {
                    return !clash.isEmpty() ? clash : problem(key);
                };
                problems.hotkey = hostOrClash(o.hotkey, m_settings.captureHotkeyClash());
                problems.pinsHotkey = hostOrClash(o.pinsHotkey, m_settings.pinsHotkeyClash());
                problems.pinsRestoreHotkey = hostOrClash(o.pinsRestoreHotkey, m_settings.pinsRestoreHotkeyClash());
                problems.lastPinHotkey = hostOrClash(o.lastPinHotkey, m_settings.lastPinHotkeyClash());
                problems.presentHotkey = hostOrClash(o.presentHotkey, m_settings.presentHotkeyClash());
                problems.ocrHotkey = hostOrClash(o.ocrHotkey, m_settings.ocrHotkeyClash());
                problems.ocrTableHotkey = hostOrClash(o.ocrTableHotkey, m_settings.ocrTableHotkeyClash());
                problems.translateHotkey = hostOrClash(o.translateHotkey, m_settings.translateHotkeyClash());
                problems.pinCaptureHotkey = hostOrClash(o.pinCaptureHotkey, m_settings.pinCaptureHotkeyClash());
                problems.pinGroupHotkey = hostOrClash(o.pinGroupHotkey, m_settings.pinGroupHotkeyClash());
                problems.copyCaptureHotkey = hostOrClash(o.copyCaptureHotkey, m_settings.copyCaptureHotkeyClash());
                problems.pinHistoryHotkey = hostOrClash(o.pinHistoryHotkey, m_settings.pinHistoryHotkeyClash());
                if (o.printScreen && (!error.isEmpty() || errors.contains(u"PrintScreen"_s)))
                    problems.note = hotkeyProblem(u"PrintScreen"_s);
                m_settings.setProblems(problems);
                reportHotkeyProblems(problems);
                lookAtWinShiftS();
            });
        return;
    }
    reportHotkeyProblems(problems);
    lookAtWinShiftS();
}

void CaptureApp::lookAtWinShiftS()
{
    if (m_settings.winShiftSUsed() || (m_settingsWindow && m_settingsWindow->isVisible()))
        askWinShiftS(u"status"_s);
}

void CaptureApp::askWinShiftS(const QString& action)
{
    m_protocol.tool(u"win_shift_s"_s, {{u"action"_s, action}}, [this](const QJsonValue& result, const QString& error) {
        const QString state = error.isEmpty() ? result.toObject().value(u"state"_s).toString() : QString(); // an older Win顺
        const QString before = m_settings.winShiftS();
        m_settings.setWinShiftS(state);
        if (state == u"busy")
            m_winShiftSPoll.start();
        else if (!before.isEmpty() && before != state)
            applyHotkeys(); // the key may be free now, or Windows' again
    });
}

void CaptureApp::reportHotkeyProblems(const CaptureSettings::Problems& problems)
{
    if (!m_capture)
        return;
    if (!(m_settingsWindow && m_settingsWindow->isVisible())) {
        for (const QString& error : {problems.hotkey, problems.pinsHotkey, problems.pinsRestoreHotkey, problems.lastPinHotkey,
                 problems.presentHotkey, problems.ocrHotkey, problems.ocrTableHotkey, problems.translateHotkey,
                 problems.pinCaptureHotkey, problems.pinGroupHotkey, problems.copyCaptureHotkey, problems.pinHistoryHotkey}) {
            if (!error.isEmpty()) {
                notify(tr("快捷键不可用"), error);
                break;
            }
        }
    }
}

void CaptureApp::ensureUiFonts()
{
    if (m_fontsLoaded)
        return;
    m_fontsLoaded = true;
    if (pluginwindow::useUiFont(pluginwindow::uiFontFile(m_appDir)) && SystemTheme::backdropAvailable()) {
        QFont font = QGuiApplication::font(); // grey-scale text over Mica (App::start, GitHub #12)
        font.setStyleStrategy(QFont::StyleStrategy(font.styleStrategy() | QFont::NoSubpixelAntialias));
        QGuiApplication::setFont(font);
    }
    ws::phosphor::loadFonts();
}

void CaptureApp::ensureTheme()
{
    ensureUiFonts();
    if (m_themeMade)
        return;
    m_themeMade = true;
    m_qml.singletonInstance<QObject*>(u"WinShun"_s, u"Theme"_s);
}

void CaptureApp::reclaimMemory()
{
    m_qml.collectGarbage();
    m_qml.trimComponentCache();
    PhosphorGlyph::clearMaskCache();
    QPixmapCache::clear();
    if (!m_idleTrim)
        return;
    if ((m_capture && m_capture->busy()) || QGuiApplication::focusWindow() != nullptr)
        m_idleTrim->poke();
    else
        m_idleTrim->freed();
}

// Win顺's look, as it says it (initialize, then appearance as it changes).
void CaptureApp::applyAppearance(const QJsonObject& a)
{
    if (a.isEmpty())
        return;
    pluginwindow::applyLook(a);
    SystemTheme::setBackdropOn(a.value(u"transparency"_s).toString(u"on"_s) == u"on");
    SavedWindowSize::setRemembering(a.value(u"rememberWindowSize"_s).toBool(true)); // 外观 › 记住窗口大小
    m_uiFont = a.value(u"resolvedUiFont"_s).toString();
    win::setMenuTheme(isDarkMode());
    static QTranslator translator;
    static QString language;
    const QString locale = a.value(u"locale"_s).toString(u"zh"_s);
    if (locale != language) {
        language = locale;
        ws::uiLanguage::apply(translator, u"capture"_s, locale);
        QGuiApplication::setApplicationDisplayName(
            locale == u"zh_TW" ? u"Win順"_s : locale == u"zh" ? u"Win顺"_s : u"WinShun"_s);
        m_qml.retranslate();
    }
    for (QQuickWindow* window :
        {m_ocrWindow.data(), m_formulaWindow.data(), m_bubbleWindow.data(), m_settingsWindow.data(), m_collageWindow.data(),
            m_pinHistoryWindow.data()}) {
        if (window)
            win::styleFramelessWindow(window, SystemTheme::backdropAvailable());
    }
}

namespace {

// 设置翻译服务…: Win顺's settings would come up under the OCR window, which
// stays above all others. Not above them while another program's window (the
// settings, its drop-downs) is in front; above again, its words still there
// to go on with, once the user is back from there: a tool window is not on
// the taskbar or in Alt+Tab to be found again. Nothing came in front for 6 s:
// above again too.
void letOver(QQuickWindow* window)
{
    const HWND own = reinterpret_cast<HWND>(window->winId());
    ::SetWindowPos(own, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    auto* watch = new QTimer(window);
    watch->setInterval(300);
    QObject::connect(watch, &QTimer::timeout, window, [own, watch, other = DWORD(0), ticks = 0]() mutable {
        const HWND front = ::GetForegroundWindow();
        DWORD process = 0;
        if (front)
            ::GetWindowThreadProcessId(front, &process);
        if (!other) {
            if (process && process != ::GetCurrentProcessId())
                other = process; // the settings, in front now
            if (other || ++ticks < 20)
                return;
        } else if (!front || process == other) {
            return; // still there (no window in front: between two of them)
        }
        ::SetWindowPos(own, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        watch->deleteLater();
    });
    watch->start();
}

} // namespace

capture::CaptureOcr& CaptureApp::captureOcr()
{
    if (!m_captureOcr) {
        m_captureOcr = std::make_unique<capture::CaptureOcr>();
        m_captureOcr->setMergeLinesByDefault(m_settings.options().ocrMergeLines);
        m_captureOcr->setAutoCopy(m_settings.options().ocrAutoCopy);
        connect(m_captureOcr.get(), &capture::CaptureOcr::setupRequested, this, [this] {
            m_resumeOcr = m_ocrWindow && m_ocrWindow->isVisible();
            if (m_resumeOcr)
                m_ocrWindow->hide(); // the topmost OCR window must not cover the installer in Settings
            m_protocol.tool(u"show_ocr_setup"_s, {});
        });
        // The settings' 识别其他语言 row; a Win顺 before it opens 增强文字识别, the row above.
        connect(m_captureOcr.get(), &capture::CaptureOcr::languageRequested, this, [this] {
            if (m_ocrWindow && m_ocrWindow->isVisible())
                m_ocrWindow->hide(); // topmost: it must not cover the settings
            m_protocol.tool(u"show_ocr_setup"_s, {{u"row"_s, u"language"_s}});
        });
        connect(m_captureOcr.get(), &capture::CaptureOcr::copyRequested, this, [this](const QString& text) {
            if (!text.isEmpty())
                copyText(text);
        });        // A table goes to the clipboard as text (tabs between the cells) and
        // as HTML, which Excel, WPS and Word take first: merged cells arrive
        // merged. Set here, not through Win顺 (clipboard_copy takes text only).
        connect(m_captureOcr.get(), &capture::CaptureOcr::copyTableRequested, this, [this](const QString& text, const QString& html) {
            copyTable(text, html);
        });
        connect(m_captureOcr.get(), &capture::CaptureOcr::searchRequested, this, [this](const QString& query) { searchText(query, false); });
        connect(m_captureOcr.get(), &capture::CaptureOcr::webSearchRequested, this, [this](const QString& query) { searchText(query, true); });
        connect(m_captureOcr.get(), &capture::CaptureOcr::translateRequested, this, [this](const QString& text, int ticket) {
            // Win顺 asks the translate plugin and answers with what it said
            // ("state": ok with "text", service, plugin, or failed with
            // "message"). Win顺 before 0.30.0 has no such tool: the search box
            // with "tr" before the words, the plugin's keyword unless the user
            // changed it.
            QPointer<CaptureApp> self(this);
            m_protocol.tool(u"translate_text"_s, {{u"text"_s, text}}, [self, text, ticket](const QJsonValue& result, const QString& error) {
                if (!self || !self->m_captureOcr)
                    return;
                using Translated = capture::CaptureOcr::Translated;
                if (error.startsWith(u"Unknown tool")) {
                    self->m_captureOcr->setTranslation(ticket, Translated::Done, {});
                    self->m_protocol.tool(u"show_launcher"_s, {{u"text"_s, QString(u"tr "_s + text.simplified().left(800))}});
                    return;
                }
                const QJsonObject answer = result.toObject();
                const QString state = answer.value(u"state"_s).toString();
                if (state == u"ok")
                    self->m_captureOcr->setTranslation(ticket, Translated::Done, answer.value(u"text"_s).toString());
                else if (state == u"service") // with why from a newer Win顺: a key the service refused (GitHub #444)
                    self->m_captureOcr->setTranslation(ticket, Translated::NoService, answer.value(u"message"_s).toString());
                else if (state == u"plugin")
                    self->m_captureOcr->setTranslation(ticket, answer.value(u"off"_s).toBool() ? Translated::PluginOff : Translated::NoPlugin, {});
                else
                    self->m_captureOcr->setTranslation(ticket, Translated::Failed, error.isEmpty() ? answer.value(u"message"_s).toString() : error);
            });
        });
        connect(m_captureOcr.get(), &capture::CaptureOcr::translationSetupRequested, this, [this] {
            if (m_ocrWindow)
                letOver(m_ocrWindow);
            m_protocol.tool(u"translate_text"_s, {{u"setup"_s, true}});
        });
        connect(m_captureOcr.get(), &capture::CaptureOcr::closeRequested, this, [this] { closeCaptureOcr(); });
        connect(m_captureOcr.get(), &capture::CaptureOcr::openLinkRequested, this, [this](const QString& url) {
            // As for Ctrl+click, Win顺 opens it. open_item takes files and folders only (#225).
            m_protocol.tool(u"open_url"_s, {{u"url"_s, url}});
        });
        connect(m_captureOcr.get(), &capture::CaptureOcr::modelUnloaded, this, [this] { reclaimMemory(); });
    }
    return *m_captureOcr;
}

// 智能打码 (SmartRedact.h): the scans go to the OCR window's reader; the rules
// are read from the settings at the moment they are used, plus the names of
// this computer and its user, which are never written anywhere.
capture::SmartHooks CaptureApp::smartHooks()
{
    capture::SmartHooks hooks;
    hooks.scan = [this](const QImage& image, const QRect& region, double dpr, std::function<void(capture::RedactScan)> done) {
        captureOcr().scan(image, region, dpr, std::move(done));
    };
    hooks.cancel = [this] {
        if (m_captureOcr)
            m_captureOcr->cancelScan();
    };
    hooks.rules = [this] {
        const CaptureOptions& o = m_settings.options();
        capture::RedactRules rules;
        rules.ipMac = o.smartIpMac;
        rules.allText = o.smartAllText;
        rules.words = CaptureOptions::normalizedSmartWords(o.smartWords);
        for (const QString& name : {qEnvironmentVariable("USERNAME"), qEnvironmentVariable("COMPUTERNAME"), QDir::home().dirName()}) {
            if (!name.trimmed().isEmpty() && !rules.names.contains(name, Qt::CaseInsensitive))
                rules.names.append(name.trimmed());
        }
        return rules;
    };
    hooks.prescan = [this] { return m_settings.options().smartPrescan && capture::CaptureOcr::available(); };
    return hooks;
}

void CaptureApp::prepareWindow(QQuickWindow* window, bool backdrop, std::function<void()> onIdleRelease)
{
    capture::releaseIdleGraphics(window, 20s, [this, onIdleRelease = std::move(onIdleRelease)] {
        if (onIdleRelease)
            onIdleRelease();
        else
            reclaimMemory();
    });
    connect(window, &QWindow::visibleChanged, this, [this](bool visible) {
        if (!visible && m_idleTrim)
            m_idleTrim->poke();
    });
    if (backdrop)
        prepareBackdrop(window);
    window->create();
    win::styleFramelessWindow(window, backdrop && SystemTheme::backdropAvailable());
    win::setDarkFrame(window, isDarkMode());
    win::keepDarkFrameOnShow(window);
}

// 识别文字 (CaptureOcr, OcrPanel.qml): one window, made the first time,
// beside the picture, taking the focus (the text can be edited).
void CaptureApp::showCaptureOcr(const QImage& image, double dpr, const QRect& where, const QStringList* texts, bool translate,
    const QString& translation, bool allowAutoCopy)
{
    m_resumeOcr = false;
    ensureUiFonts();
    if (!m_ocrWindow) {
        captureOcr();
        m_ocrFrame = std::make_unique<WindowFrame>(false);
        QQmlComponent component(&m_qml, u"WinShun"_s, u"OcrPanel"_s);
        QObject* object = component.createWithInitialProperties({
            {u"ocr"_s, QVariant::fromValue(m_captureOcr.get())},
            {u"frame"_s, QVariant::fromValue(m_ocrFrame.get())},
            {u"pictureWanted"_s, m_settings.options().ocrPicture},
        });
        auto* window = qobject_cast<QQuickWindow*>(object);
        if (!window) {
            qWarning().noquote() << "Screen capture: no OCR window:" << component.errorString();
            delete object;
            return;
        }
        prepareWindow(window, true);
        m_ocrFrame->setWindow(window);
        window->installEventFilter(this);
        // Taller with a translation under the words: not off the bottom of the screen.
        connect(window, &QWindow::heightChanged, window, [window] {
            const QRect area = window->screen()->availableGeometry();
            if (window->y() + window->height() > area.y() + area.height())
                window->setY(std::max(area.y(), area.y() + area.height() - window->height()));
        });
        // Wider with the picture beside the words (the button in the header): not off the screen's right edge.
        connect(window, &QWindow::widthChanged, window, [window] {
            const QRect area = window->screen()->availableGeometry();
            if (window->x() + window->width() > area.x() + area.width())
                window->setX(std::max(area.x(), area.x() + area.width() - window->width()));
        });
        // The button's choice is kept. The signal is the QML property's own: connected by name.
        connect(window, SIGNAL(pictureWantedChanged()), this, SLOT(keepOcrPictureChoice()));
        // Above the others again as soon as it is used, after 设置翻译服务… let the settings over it (letOver).
        connect(window, &QWindow::activeChanged, window, [window] {
            if (window->isActive())
                ::SetWindowPos(reinterpret_cast<HWND>(window->winId()), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        });
        // As high as its words, known only once they are read: beside the picture
        // again then, unless it was moved meanwhile. Later changes leave it where it is.
        connect(m_captureOcr.get(), &capture::CaptureOcr::changed, window, [this, window] {
            if (!m_ocrPlacePending || !m_captureOcr || m_captureOcr->busy())
                return;
            m_ocrPlacePending = false;
            QTimer::singleShot(0, window, [this, window] { // after the window took its words' height
                if (window->isVisible() && window->position() == m_ocrPlaced) {
                    placeNear(window, m_ocrWhere, m_captureOcr->pictureSize());
                    m_ocrPlaced = window->position();
                }
            });
        });
        m_ocrWindow = window;
    }
    m_ocrWhere = where;
    m_ocrPlacePending = true;
    // The words first: a translation left from the last picture goes, and the window is its plain height to place.
    if (texts)
        captureOcr().showTexts(*texts, tr("二维码"), tr("选区里没有找到二维码。"));
    else
        captureOcr().read(image, dpr, translate, translation, allowAutoCopy);
    placeNear(m_ocrWindow, where, m_captureOcr->pictureSize());
    m_ocrPlaced = m_ocrWindow->position();
    m_ocrWindow->show();
    m_ocrWindow->raise();
    win::bringToFront(m_ocrWindow);
    m_ocrWindow->requestActivate();
}

// Beside the picture, on its monitor (physical pixels there, logical for Qt).
// An OCR window with the picture over its words, as large as it is on the
// screen: where the picture is, so that it stays there and its words come
// under it (GitHub #779).
void CaptureApp::placeNear(QQuickWindow* window, const QRect& where, QSize picture)
{
    const RECT anchor {where.left(), where.top(), where.left() + where.width(), where.top() + where.height()};
    const HMONITOR monitor = ::MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info {sizeof info};
    QScreen* screen = nullptr;
    for (QScreen* s : QGuiApplication::screens()) {
        const auto* native = s->nativeInterface<QNativeInterface::QWindowsScreen>();
        if (native && native->handle() == monitor)
            screen = s;
    }
    if (screen && ::GetMonitorInfoW(monitor, &info)) {
        const qreal ratio = screen->devicePixelRatio();
        const QRect work(info.rcWork.left, info.rcWork.top, info.rcWork.right - info.rcWork.left, info.rcWork.bottom - info.rcWork.top);
        window->setScreen(screen); // first: what it measures depends on it
        const QSize box(qRound(window->width() * ratio), qRound(window->height() * ratio));
        const QPointF corner = picture == where.size() ? window->property("pictureCorner").toPointF() : QPointF(-1, -1);
        const QPoint at = corner.x() >= 0 ? capture::placeOver(where, box, (corner * ratio).toPoint(), work)
                                          : capture::placeBeside(where, box, work, qRound(8 * ratio));
        const QPoint monitorOrigin(info.rcMonitor.left, info.rcMonitor.top);
        window->setPosition(screen->geometry().topLeft() + (at - monitorOrigin) / ratio);
    }
}

void CaptureApp::closeCaptureOcr(bool destroy)
{
    m_resumeOcr = false;
    if (m_captureOcr)
        m_captureOcr->discardPending();
    if (m_ocrWindow) {
        if (destroy)
            delete m_ocrWindow.data(); // before its view-model
        else
            m_ocrWindow->hide();
    }
    if (m_captureOcr)
        m_captureOcr->releasePicture(); // shown beside its words: its pixels go with the window
    if (destroy) {
        ++m_quickOcrTicket;
        for (auto& [pin, cancel] : m_pinTranslateCancels) {
            if (cancel)
                cancel->store(true, std::memory_order_release);
        }
        m_pinTranslateCancels.clear();
        m_pinTranslateTickets.clear();
        m_ocrFrame.reset();
        m_captureOcr.reset(); // its thread, and the reader if still loaded
    }
}

void CaptureApp::keepOcrPictureChoice()
{
    if (m_ocrWindow)
        m_settings.setOcrPicture(m_ocrWindow->property("pictureWanted").toBool());
}

capture::CaptureFormula& CaptureApp::captureFormula()
{
    if (m_captureFormula)
        return *m_captureFormula;
    m_captureFormula = std::make_unique<capture::CaptureFormula>(m_appDir);
    capture::CaptureFormula* formula = m_captureFormula.get();
    // The model is Win顺's to fetch: the plugin does not go on the network.
    formula->setModelCall([this](const QString& action, std::function<void(const QJsonObject&, const QString&)> answer) {
        m_protocol.tool(u"formula_model"_s, {{u"action"_s, action}},
            [answer = std::move(answer)](const QJsonValue& result, const QString& error) { answer(result.toObject(), error); });
    });
    formula->setFormat(m_settings.options().formulaFormat);
    connect(formula, &capture::CaptureFormula::formatChanged, this, [this, formula] { m_settings.setFormulaFormat(formula->format()); });
    // Through Win顺, which keeps it in the history drawn (GitHub #514) and,
    // for Word, puts the MathML in the formats Word takes as an equation as
    // well. A Win顺 before that copies the text alone (it does not say
    // `formula` back): the MathML formats are put here then, as they were.
    connect(formula, &capture::CaptureFormula::copyFormulaRequested, this,
        [this](const QString& text, const QString& format, const QByteArray& look) {
            const bool word = format == u"word";
            m_protocol.tool(u"clipboard_copy"_s,
                {{u"text"_s, text}, {u"formula"_s, format}, {u"look"_s, QString::fromLatin1(look.toBase64())}},
                [text, word](const QJsonValue& result, const QString& error) {
                    if (word && (!error.isEmpty() || !result.toObject().value(u"formula"_s).toBool()))
                        copyMathMl(text);
                    else if (!error.isEmpty())
                        QGuiApplication::clipboard()->setText(text);
                });
        });
    connect(formula, &capture::CaptureFormula::copyImageRequested, this,
        [this](const QImage& image) { copyImage(image, {}, true, false); });
    connect(formula, &capture::CaptureFormula::closeRequested, this, [this] { closeFormula(); });
    connect(formula, &capture::CaptureFormula::modelUnloaded, this, [this] { reclaimMemory(); });
    return *formula;
}

// 公式识别: one window, made the first time, beside the picture, taking the
// focus (the LaTeX is edited there).
void CaptureApp::showFormula(const QImage& image, const QRect& where)
{
    ensureUiFonts();
    if (!m_formulaWindow) {
        captureFormula();
        m_formulaFrame = std::make_unique<WindowFrame>(false);
        QQmlComponent component(&m_qml, u"WinShun"_s, u"FormulaPanel"_s);
        QObject* object = component.createWithInitialProperties({
            {u"formula"_s, QVariant::fromValue(m_captureFormula.get())},
            {u"frame"_s, QVariant::fromValue(m_formulaFrame.get())},
        });
        auto* window = qobject_cast<QQuickWindow*>(object);
        if (!window) {
            qWarning().noquote() << "Screen capture: no formula window:" << component.errorString();
            delete object;
            return;
        }
        prepareWindow(window, true);
        m_formulaFrame->setWindow(window);
        window->installEventFilter(this);
        m_formulaWindow = window;
    }
    captureFormula().read(image);
    placeNear(m_formulaWindow, where);
    m_formulaWindow->show();
    m_formulaWindow->raise();
    win::bringToFront(m_formulaWindow);
    m_formulaWindow->requestActivate();
}

void CaptureApp::closeFormula(bool destroy)
{
    if (m_captureFormula)
        m_captureFormula->discard();
    if (m_formulaWindow) {
        if (destroy)
            delete m_formulaWindow.data(); // before its view-model
        else
            m_formulaWindow->hide();
    }
    if (destroy) {
        m_formulaFrame.reset();
        m_captureFormula.reset(); // its thread, and the reader if still loaded
    }
}

CaptureCollage& CaptureApp::collage()
{
    if (m_collage)
        return *m_collage;
    m_collage = std::make_unique<CaptureCollage>();
    CaptureCollage* collage = m_collage.get();
    const CaptureOptions& o = m_settings.options();
    collage->setLayout(o.collage);
    collage->setKeys(o.keys.text(capture::KeyAction::Collage), !o.saveFolder.isEmpty());
    // Kept for next time once the user has stopped changing it (a slider gives a value a frame).
    m_collageKeep.setSingleShot(true);
    m_collageKeep.setInterval(1000);
    connect(&m_collageKeep, &QTimer::timeout, this, [this] {
        if (m_collage && !(m_settings.options().collage == m_collage->layout()))
            m_settings.update([layout = m_collage->layout()](CaptureOptions& next) { next.collage = layout; });
    });
    connect(collage, &CaptureCollage::optionsEdited, this, [this] { m_collageKeep.start(); });
    // Into the history as a screenshot, as what a capture copies.
    connect(collage, &CaptureCollage::copyRequested, this, [this](const QImage& whole) { copyImage(whole, {}, true, true); });
    connect(collage, &CaptureCollage::saveRequested, this, &CaptureApp::saveCollage);
    connect(collage, &CaptureCollage::pinRequested, this, &CaptureApp::pinCollage);
    connect(collage, &CaptureCollage::editRequested, this, [this](const QImage& whole) {
        capture::CaptureEditor* editor = this->editor();
        if (!editor || !editor->openImage(whole))
            m_collage->say(tr("没能打开编辑窗口"), true);
    });
    connect(collage, &CaptureCollage::pasteRequested, this, &CaptureApp::pasteIntoCollage);
    connect(collage, &CaptureCollage::filesDropped, this, &CaptureApp::addFilesToCollage);
    connect(collage, &CaptureCollage::closeRequested, this, [this] { closeCollage(); });
    return *collage;
}

// 加入拼图: the window comes up with it, every time (that is how the user
// sees it went in); the first time on the monitor the picture was on, in its
// bottom right corner, out of the way of what is captured next.
void CaptureApp::addToCollage(const QImage& image, const QRect& where)
{
    if (image.isNull())
        return;
    ensureUiFonts();
    if (!m_collageWindow) {
        collage();
        m_collageFrame = std::make_unique<WindowFrame>(true);
        QQmlComponent component(&m_qml, u"WinShun"_s, u"CollagePanel"_s);
        QObject* object = component.createWithInitialProperties({
            {u"collage"_s, QVariant::fromValue(m_collage.get())},
            {u"frame"_s, QVariant::fromValue(m_collageFrame.get())},
        });
        auto* window = qobject_cast<QQuickWindow*>(object);
        if (!window) {
            qWarning().noquote() << "Screen capture: no collage window:" << component.errorString();
            delete object;
            notify(tr("拼图"), tr("没能打开拼图窗口。"));
            return;
        }
        prepareWindow(window, true);
        m_collageFrame->setWindow(window);
        window->installEventFilter(this);
        m_collageWindow = window;
    }
    m_collage->add(image);
    qInfo().noquote() << u"Screen capture: collage, %1 pictures"_s.arg(m_collage->count());
    if (!m_collageWindow->isVisible()) {
        const RECT anchor {where.left(), where.top(), where.left() + where.width(), where.top() + where.height()};
        const HMONITOR monitor = ::MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info {sizeof info};
        QScreen* screen = nullptr;
        for (QScreen* s : QGuiApplication::screens()) {
            const auto* native = s->nativeInterface<QNativeInterface::QWindowsScreen>();
            if (native && native->handle() == monitor)
                screen = s;
        }
        if (screen && ::GetMonitorInfoW(monitor, &info)) {
            // Logical px on that screen: as large as it is, or as the work area, a margin left round it.
            const qreal ratio = screen->devicePixelRatio();
            const QRect work(screen->geometry().topLeft() + (QPoint(info.rcWork.left, info.rcWork.top)
                                                                 - QPoint(info.rcMonitor.left, info.rcMonitor.top)) / ratio,
                QSize(qRound((info.rcWork.right - info.rcWork.left) / ratio), qRound((info.rcWork.bottom - info.rcWork.top) / ratio)));
            const int margin = 16;
            m_collageWindow->setScreen(screen);
            m_collageWindow->resize(std::min(m_collageWindow->width(), work.width() - 2 * margin),
                std::min(m_collageWindow->height(), work.height() - 2 * margin));
            m_collageWindow->setPosition(work.right() + 1 - margin - m_collageWindow->width(),
                work.bottom() + 1 - margin - m_collageWindow->height());
        }
    }
    if (m_collageWindow->windowStates() & Qt::WindowMinimized)
        m_collageWindow->showNormal();
    else
        m_collageWindow->show();
    m_collageWindow->raise();
    win::bringToFront(m_collageWindow);
    m_collageWindow->requestActivate();
}

void CaptureApp::addFilesToCollage(const QStringList& files)
{
    QPointer<CaptureApp> self(this);
    std::thread([self, files] {
        std::vector<QImage> images;
        int unread = 0;
        for (const QString& file : files) {
            QImage image;
            try {
                image = pinimage::readFile(file);
            } catch (...) {
            }
            if (image.isNull())
                ++unread;
            else
                images.push_back(std::move(image));
        }
        QMetaObject::invokeMethod(qApp, [self, images = std::move(images), unread] {
            if (!self || !self->m_collage)
                return;
            for (const QImage& image : images)
                self->m_collage->add(image);
            if (unread > 0)
                self->m_collage->say(tr("有 %n 个文件不是能读出来的图片，没有加进来", "", unread), true);
        }, Qt::QueuedConnection);
    }).detach();
}

void CaptureApp::pasteIntoCollage()
{
    QPointer<CaptureApp> self(this);
    const auto hostWrite = m_hostClipboardWrite;
    std::thread([self, hostWrite] {
        pinimage::ClipboardPicture picture;
        try {
            // A copy Win顺 is making is read once it is there (pinCurrentImage).
            pinimage::awaitClipboardWrite([&hostWrite] { return hostWrite->writing.load(); });
            picture = pinimage::readClipboard({});
        } catch (...) {
            picture.status = pinimage::ClipboardStatus::Unreadable;
        }
        QMetaObject::invokeMethod(qApp, [self, status = picture.status, image = std::move(picture.image)] {
            if (!self || !self->m_collage)
                return;
            using Status = pinimage::ClipboardStatus;
            if (status == Status::Image && !image.isNull())
                self->m_collage->add(image);
            else if (status == Status::Text)
                self->m_collage->say(tr("剪贴板里是文字，不是图片"), true);
            else if (status == Status::Busy)
                self->m_collage->say(tr("剪贴板正被别的程序占用，请稍后再试"), true);
            else if (status == Status::Unreadable || status == Status::Image)
                self->m_collage->say(tr("剪贴板里的图片读不出来，请重新复制"), true);
            else
                self->m_collage->say(tr("剪贴板里没有图片"), true);
        }, Qt::QueuedConnection);
    }).detach();
}

// 保存 straight into the screenshot folder, 另存为… asking where; written, it
// goes into the history as a screenshot saved does. The pictures stay in the
// window either way: a save that fails loses nothing.
void CaptureApp::saveCollage(const QImage& whole, bool ask)
{
    const CaptureOptions& o = m_settings.options();
    capture::PictureTarget target;
    if (ask) {
        target = capture::chooseScreenshotSavePath(m_collageWindow, o.savePrefs().format, {}, o.saveNameFormat, whole);
        if (target.path.isEmpty())
            return;
    }
    capture::saveImage(m_pinSaver, this, whole, target,
        [this, whole](const QString& saved, const QString& error) {
            notifySaved(saved, error);
            if (error.isEmpty())
                copyImage(whole, {}, false, true);
            if (m_idleTrim)
                m_idleTrim->poke();
        },
        o.savePrefs());
}

// 贴图: by the pointer (over the window's button), larger than the screen fitted.
void CaptureApp::pinCollage(const QImage& whole)
{
    const auto placement = pinimage::cursorPlacement();
    if (!placement)
        return;
    const pinimage::Prepared prepared = pinimage::prepare(whole, *placement);
    if (pins().pinFitted(prepared.image, prepared.origin, prepared.anchor, true))
        copyImage(whole, {}, false, true);
}

void CaptureApp::closeCollage(bool destroy)
{
    if (m_collageKeep.isActive()) {
        m_collageKeep.stop();
        if (m_collage && !(m_settings.options().collage == m_collage->layout()))
            m_settings.update([layout = m_collage->layout()](CaptureOptions& next) { next.collage = layout; });
    }
    if (m_collageWindow) {
        if (destroy)
            delete m_collageWindow.data(); // before its view-model
        else
            m_collageWindow->hide();
    }
    if (m_collage)
        m_collage->clear(); // its pictures go with the window
    if (destroy) {
        m_collageFrame.reset();
        m_collage.reset();
    }
}

void CaptureApp::translateInPlace(const QImage& image, double dpr, const QRect& where,
    const std::optional<QList<capture::RedactLine>>& prescanned)
{
    if (capture::PinWindow* pin = capture::CaptureOcr::available() ? pins().pin(image, where.topLeft()) : nullptr)
        translatePin(pin, true, {}, prescanned);
    else
        showCaptureOcr(image, dpr, where, nullptr, true);
}

namespace {

// Per-batch character budget when splitting large screenshots so they never hit
// the 3000-character single-request limit.
constexpr qsizetype kBatchCharBudget = 2400;
// Bounded concurrency for multi-batch and per-block fallback requests.
constexpr int kMaxTranslateConcurrent = 3;
// Maximum number of blocks in a batch that may fall back to per-block calls
// when a chat model joins or splits lines.
constexpr qsizetype kOneByOne = 36;

QStringList splitTranslationLines(const QString& text, qsizetype expected)
{
    QString normalized = text;
    normalized.replace(u"\r\n"_s, u"\n"_s);
    QStringList lines = normalized.split(u'\n');
    while (lines.size() > expected && lines.last().trimmed().isEmpty())
        lines.removeLast();
    while (lines.size() > expected && lines.first().trimmed().isEmpty())
        lines.removeFirst();
    return lines;
}

QString noTextTranslationError()
{
    if (!ocr::activeLanguageId().isEmpty())
        return CaptureApp::tr("未找到文字（当前为其他语言识别）");
    return CaptureApp::tr("图片里没有找到文字");
}

} // namespace

void CaptureApp::translatePin(capture::PinWindow* pin, bool own, const QString& target,
    const std::optional<QList<capture::RedactLine>>& prescanned)
{
    Q_UNUSED(own);
    const QImage image = pin->readableOriginal(); // original on a page, even when re-translating into another language
    const double dpr = pin->dpr();
    const QRect where = pin->pictureRect();
    if (image.isNull())
        return;
    if (!capture::CaptureOcr::available()) {
        showCaptureOcr(image, dpr, where, nullptr, true); // says how to get the reader
        return;
    }

    const int ticket = ++m_translateTicket;
    const int revision = pin->revision();
    m_pinTranslateTickets[pin] = ticket;
    if (auto it = m_pinTranslateCancels.find(pin); it != m_pinTranslateCancels.end() && it->second)
        it->second->store(true, std::memory_order_release);
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_pinTranslateCancels[pin] = cancel;

    const QString normTarget = target.trimmed().toLower() == u"auto"_s ? QString() : target.trimmed().toLower();
    const QString modelKey = ocr::activeModelKey();

    // 1) Already scanned on this pin with the current OCR model: reuse cached OCR blocks directly (0 ms OCR).
    if (!pin->translateBlocks().isEmpty() && pin->translateModelKey() == modelKey) {
        const QList<capture::TextBlock> cached = pin->translateBlocks();
        pin->setTranslating(tr("正在翻译…"), normTarget);
        translatePinBlocks(pin, ticket, revision, image, cached, normTarget);
        return;
    }

    // 2) Prescanned lines from Capture's smartPrescan or PinWindow's background auto-OCR (0 ms OCR!),
    //    provided they were read by the currently selected OCR model (#861).
    //    Skip an empty auto-OCR cache so an explicit Translate/Retry actually scans again.
    const std::optional<QList<capture::RedactLine>> knownLines = prescanned
        ? prescanned
        : (pin->hasRecognizedLines() && !pin->recognizedLines().isEmpty() && !pin->translationShown()
                  && pin->recognizedModelKey() == modelKey
                  ? std::optional<QList<capture::RedactLine>>(pin->recognizedLines())
                  : std::nullopt);
    if (knownLines) {
        const QList<capture::TextBlock> blocks = capture::ocrBlocks(*knownLines);
        if (blocks.isEmpty()) {
            pin->setTranslationError(noTextTranslationError(), tr("重试"), false, revision, false);
            return;
        }
        pin->setTranslationPending(*knownLines, blocks, normTarget, tr("正在翻译…"), revision, modelKey);
        translatePinBlocks(pin, ticket, revision, image, blocks, normTarget);
        return;
    }

    pin->setTranslating(tr("正在识别文字…"), normTarget);
    QPointer<CaptureApp> self(this);
    captureOcr().scan(image, dpr, [self, pin, ticket, revision, image, normTarget, modelKey](QList<capture::RedactLine> lines) {
        if (!self)
            return;
        auto it = self->m_pinTranslateTickets.find(pin);
        if (it == self->m_pinTranslateTickets.end() || it->second != ticket)
            return;
        if (!self->m_pins || !self->m_pins->contains(pin) || pin->revision() != revision)
            return;
        const QList<capture::TextBlock> blocks = capture::ocrBlocks(lines);
        if (blocks.isEmpty()) {
            pin->setTranslationError(noTextTranslationError(), CaptureApp::tr("重试"), false, revision, false);
            return;
        }
        pin->setTranslationPending(lines, blocks, normTarget, CaptureApp::tr("正在翻译…"), revision, modelKey);
        self->translatePinBlocks(pin, ticket, revision, image, blocks, normTarget);
    }, cancel);
}

void CaptureApp::translatePinBlocks(capture::PinWindow* pin, int ticket, int revision, const QImage& image,
    const QList<capture::TextBlock>& blocks, const QString& target)
{
    // Split blocks into batches within kBatchCharBudget so huge screenshots translate in place too.
    struct Batch {
        QList<qsizetype> indices;
        QString text;
    };
    QList<Batch> batches;
    Batch cur;
    for (qsizetype i = 0; i < blocks.size(); ++i) {
        const QString& w = blocks[i].text;
        const qsizetype add = cur.text.isEmpty() ? w.size() : w.size() + 1;
        if (!cur.indices.isEmpty() && cur.text.size() + add > kBatchCharBudget) {
            batches.append(std::move(cur));
            cur = {};
        }
        if (!cur.text.isEmpty())
            cur.text += u'\n';
        cur.text += w;
        cur.indices.append(i);
    }
    if (!cur.indices.isEmpty())
        batches.append(std::move(cur));

    struct Run {
        QList<capture::TextBlock> blocks;
        QStringList translations;
        QList<bool> pending;
        QList<Batch> batches;
        QList<qsizetype> singleQueue;
        qsizetype nextBatch = 0;
        qsizetype nextSingle = 0;
        int inFlight = 0;
        int doneBlocks = 0;
        bool aborted = false;
        QString firstError;
        QString firstAction;
        bool firstIsSetup = false;
    };
    auto run = std::make_shared<Run>();
    run->blocks = blocks;
    run->translations = QStringList(blocks.size());
    run->pending = QList<bool>(blocks.size(), true);
    run->batches = std::move(batches);

    QPointer<CaptureApp> self(this);
    const auto stillValid = [self, pin, ticket, revision]() -> capture::PinWindow* {
        if (!self || !self->m_pins || !self->m_pins->contains(pin) || pin->revision() != revision)
            return nullptr;
        auto it = self->m_pinTranslateTickets.find(pin);
        if (it == self->m_pinTranslateTickets.end() || it->second != ticket)
            return nullptr;
        return pin;
    };

    const auto pushProgress = [self, stillValid, run, image, target, revision](bool finalUpdate) {
        capture::PinWindow* p = stillValid();
        if (!p)
            return;
        if (finalUpdate) {
            for (qsizetype i = 0; i < run->pending.size(); ++i)
                run->pending[i] = false;
        }
        const bool anyTranslated = std::ranges::any_of(run->translations, [](const QString& s) { return !s.isEmpty(); });
        if (finalUpdate && !anyTranslated && !run->firstError.isEmpty()) {
            p->setTranslationError(run->firstError, run->firstAction, run->firstIsSetup, revision);
            self->m_idleTrim->poke();
            return;
        }
        self->ensureUiFonts();
        const capture::TranslatedLayout layout = capture::buildTranslatedLayout(
            image, run->blocks, run->translations, QGuiApplication::font(), run->pending);
        const QString progress = (!finalUpdate && layout.hasPending())
            ? CaptureApp::tr("正在翻译 %1/%2…").arg(run->doneBlocks).arg(run->blocks.size())
            : QString();
        p->setTranslationLayout(layout, target, progress, revision);
        if (finalUpdate)
            self->m_idleTrim->poke();
    };

    const auto recordFailure = [run](const QJsonObject& answer, const QString& error) {
        if (!run->firstError.isEmpty())
            return;
        const QString state = answer.value(u"state"_s).toString();
        const QString msg = error.isEmpty() ? answer.value(u"message"_s).toString().trimmed() : error.trimmed();
        if (state == u"plugin"_s) {
            const bool off = answer.value(u"off"_s).toBool();
            run->firstError = off ? CaptureApp::tr("翻译插件已关闭") : CaptureApp::tr("未安装翻译插件");
            run->firstAction = off ? CaptureApp::tr("打开翻译插件…") : CaptureApp::tr("安装翻译插件…");
            run->firstIsSetup = true;
        } else if (state == u"service"_s) {
            run->firstError = msg.isEmpty() ? CaptureApp::tr("请先设置翻译服务") : msg;
            run->firstAction = CaptureApp::tr("设置翻译服务…");
            run->firstIsSetup = true;
        } else {
            run->firstError = msg.isEmpty() ? CaptureApp::tr("翻译失败") : msg;
            run->firstAction = CaptureApp::tr("重试");
            run->firstIsSetup = false;
        }
    };

    auto pump = std::make_shared<std::function<void()>>();
    *pump = [self, stillValid, run, target, pushProgress, recordFailure, pump] {
        if (run->aborted || !stillValid()) {
            *pump = nullptr;
            return;
        }
        const auto makeArgs = [&](const QString& text) {
            QJsonObject args {{u"text"_s, text}};
            if (!target.isEmpty())
                args.insert(u"target"_s, target);
            return args;
        };
        while (run->inFlight < kMaxTranslateConcurrent && run->nextBatch < run->batches.size()) {
            const qsizetype bIdx = run->nextBatch++;
            const Batch& batch = run->batches[bIdx];
            ++run->inFlight;
            self->m_protocol.tool(u"translate_text"_s, makeArgs(batch.text),
                [stillValid, run, batch, pushProgress, recordFailure, pump](const QJsonValue& result, const QString& error) {
                    --run->inFlight;
                    if (run->aborted || !stillValid()) {
                        if (run->inFlight == 0)
                            *pump = nullptr;
                        return;
                    }
                    const QJsonObject answer = result.toObject();
                    if (answer.value(u"state"_s).toString() != u"ok"_s) {
                        recordFailure(answer, error);
                        const bool fatalSetup = answer.value(u"state"_s).toString() == u"plugin"_s
                            || answer.value(u"state"_s).toString() == u"service"_s;
                        if (fatalSetup) {
                            run->aborted = true;
                            pushProgress(true);
                            *pump = nullptr;
                            return;
                        }
                        for (qsizetype idx : batch.indices) {
                            run->pending[idx] = false;
                            ++run->doneBlocks;
                        }
                    } else {
                        const QStringList lines = splitTranslationLines(answer.value(u"text"_s).toString(), batch.indices.size());
                        if (lines.size() == batch.indices.size()) {
                            for (qsizetype k = 0; k < batch.indices.size(); ++k) {
                                const qsizetype idx = batch.indices[k];
                                run->translations[idx] = lines[k].simplified();
                                run->pending[idx] = false;
                                ++run->doneBlocks;
                            }
                        } else if (batch.indices.size() <= kOneByOne) {
                            // Model joined/split lines in this batch: fall back to bounded-concurrent per-block calls.
                            for (qsizetype idx : batch.indices)
                                run->singleQueue.append(idx);
                        } else {
                            // Too many blocks for per-block fallback: keep original for this batch.
                            for (qsizetype idx : batch.indices) {
                                run->pending[idx] = false;
                                ++run->doneBlocks;
                            }
                        }
                    }
                    const bool done = run->inFlight == 0 && run->nextBatch >= run->batches.size()
                        && run->nextSingle >= run->singleQueue.size();
                    pushProgress(done);
                    if (done)
                        *pump = nullptr;
                    else if (*pump)
                        (*pump)();
                });
        }
        while (run->inFlight < kMaxTranslateConcurrent && run->nextSingle < run->singleQueue.size()) {
            const qsizetype idx = run->singleQueue[run->nextSingle++];
            ++run->inFlight;
            self->m_protocol.tool(u"translate_text"_s, makeArgs(run->blocks[idx].text),
                [stillValid, run, idx, pushProgress, recordFailure, pump](const QJsonValue& result, const QString& error) {
                    --run->inFlight;
                    if (run->aborted || !stillValid()) {
                        if (run->inFlight == 0)
                            *pump = nullptr;
                        return;
                    }
                    const QJsonObject o = result.toObject();
                    if (o.value(u"state"_s).toString() == u"ok"_s)
                        run->translations[idx] = o.value(u"text"_s).toString().simplified();
                    else
                        recordFailure(o, error);
                    run->pending[idx] = false;
                    ++run->doneBlocks;
                    const bool done = run->inFlight == 0 && run->nextBatch >= run->batches.size()
                        && run->nextSingle >= run->singleQueue.size();
                    pushProgress(done);
                    if (done)
                        *pump = nullptr;
                    else if (*pump)
                        (*pump)();
                });
        }
    };
    (*pump)();
}

// 识别文字并复制 (readScreenText) and the mouse buttons' 搜索 / 网页搜索: reuse
// the single shared CaptureOcr via readText() so we never spin up a second
// PaddleOcr / ONNX Runtime instance or run table structure detection.
void CaptureApp::captureOcrThen(const QImage& image, double dpr, const QRect& where, OcrThen then)
{
    if (!capture::CaptureOcr::available()) {
        showCaptureOcr(image, dpr, where);
        return;
    }
    const int ticket = ++m_quickOcrTicket;
    QPointer<CaptureApp> self(this);
    captureOcr().readText(image, dpr, [self, ticket, then](const QString& read, const QString& error) {
        if (!self || ticket != self->m_quickOcrTicket)
            return;
        // [Capture] OcrMergeLines: copied, and shown in the card, as paragraphs.
        const QString text = self->m_settings.options().ocrMergeLines ? capture::ocrMergeLines(read) : read;
        self->m_idleTrim->poke();
        const QString message = !error.isEmpty() ? CaptureApp::tr("识别失败：%1").arg(error)
                                                 : CaptureApp::tr("图片里没有找到文字。");
        if (then == OcrThen::Bubble) {
            // Said in the card, not a toast: a toast stays in the Action Center, the words too.
            if (text.trimmed().isEmpty()) {
                self->m_quickOcrImage = {};
                self->showOcrBubble(u"none"_s, {}, message);
            } else {
                self->copyText(text);
                if (self->m_settings.options().ocrBubble) {
                    self->showOcrBubble(u"copied"_s, text, {});
                } else {
                    self->m_quickOcrImage = {};
                }
            }
            return;
        }
        if (text.trimmed().isEmpty()) {
            self->notify(CaptureApp::tr("识别文字"), message);
            return;
        }
        if (then == OcrThen::Search)
            self->searchText(capture::CaptureOcr::oneLine(text), false);
        else if (then == OcrThen::Web)
            self->searchText(text, true);
    });
}

// 识别屏幕文字 (#198): the capture with only the shade, the region's words
// copied at once (readScreenText); held back in full screen as the
// screenshot's hotkey is, when the user asked for that (the hotkey only).
// 截图翻译 (#356) is the same picking: its region goes to translateInPlace
// when the mouse is let go, the toolbar's 翻译 pressed for the user.
void CaptureApp::startOcr(OcrMode mode, HotkeyTiming timing)
{
    if (!m_capture)
        return;
    using Purpose = capture::Capture::OcrPurpose;
    m_capture->triggerOcr(mode == OcrMode::Translate ? Purpose::Translate
        : mode == OcrMode::ReadTable                 ? Purpose::ReadTable
                                                     : Purpose::Read, timing);
}

void CaptureApp::startPinCapture(HotkeyTiming timing)
{
    if (m_capture)
        m_capture->triggerPin(timing);
}

void CaptureApp::startCopyCapture(HotkeyTiming timing)
{
    if (m_capture)
        m_capture->triggerCopy(timing);
}

void CaptureApp::startWholeCapture(bool window)
{
    if (!m_capture)
        return;
    const CaptureOptions& o = m_settings.options();
    m_capture->triggerWhole(window ? capture::Capture::Whole::Window : capture::Capture::Whole::Screen,
        window ? o.windowAction : o.screenAction);
}

// 识别文字 on the toolbar, a pin's menu, the editor and the clothesline: always
// opens the full OCR window (with original image, editing and 复制为表格).
// The "复制后显示提示卡片" toggle only controls OcrBubble after quick copy.
void CaptureApp::ocrPressed(const QImage& image, double dpr, const QRect& where)
{
    showCaptureOcr(image, dpr, where);
}

// Without the reader the OCR window opens instead and says how to get it (as
// Shift+C does), going on with this region once it is there.
void CaptureApp::readScreenText(const QImage& image, double dpr, const QRect& where)
{
    if (!capture::CaptureOcr::available()) {
        showCaptureOcr(image, dpr, where);
        return;
    }
    m_quickOcrWhere = where;
    m_quickOcrImage = m_settings.options().ocrBubble ? image : QImage();
    m_quickOcrDpr = dpr;
    if (m_settings.options().ocrBubble) // off: only a failure is said
        showOcrBubble(u"reading"_s, {}, {});
    captureOcrThen(image, dpr, where, OcrThen::Bubble);
}

void CaptureApp::copyTable(const QString& text, const QString& html)
{
    if (text.isEmpty())
        return;
    auto* data = new QMimeData;
    data->setText(text);
    if (!html.isEmpty()) // not setHtml: WPS pasted the header Qt writes (CfHtml.h)
        data->setData(QString::fromUtf16(cfhtml::kMimeType), cfhtml::make(html.toUtf8()));
    QGuiApplication::clipboard()->setMimeData(data);
}

void CaptureApp::readScreenTable(const QImage& image, double dpr, const QRect& where)
{
    if (!capture::CaptureOcr::available()) {
        showCaptureOcr(image, dpr, where);
        return;
    }
    m_quickOcrWhere = where;
    m_quickOcrImage = image;
    m_quickOcrDpr = dpr;
    if (m_settings.options().ocrBubble)
        showOcrBubble(u"reading"_s, {}, {});
    const int ticket = ++m_quickOcrTicket;
    QPointer<CaptureApp> self(this);
    captureOcr().readTable(image, dpr, [self, ticket](capture::CaptureOcr::TableResult result) {
        if (!self || ticket != self->m_quickOcrTicket)
            return;
        self->m_idleTrim->poke();
        if (!result.error.isEmpty()) {
            self->m_quickOcrImage = {};
            self->showOcrBubble(u"none"_s, {}, CaptureApp::tr("识别失败：%1").arg(result.error));
            return;
        }
        if (!result.tableText.isEmpty()) {
            self->copyTable(result.tableText, result.tableHtml);
            if (self->m_settings.options().ocrBubble) {
                const QString summary = result.rows > 0 && result.cols > 0
                    ? CaptureApp::tr("已复制为表格（%1 行 × %2 列）").arg(result.rows).arg(result.cols)
                    : CaptureApp::tr("已复制为表格");
                self->showOcrBubble(u"copiedTable"_s, result.tableText, summary);
            } else {
                self->m_quickOcrImage = {};
            }
            return;
        }
        const QString text = self->m_settings.options().ocrMergeLines ? capture::ocrMergeLines(result.text) : result.text;
        if (text.trimmed().isEmpty()) {
            self->m_quickOcrImage = {};
            self->showOcrBubble(u"none"_s, {}, CaptureApp::tr("图片里没有找到表格或文字。"));
            return;
        }
        // Fallback: no table structure found, copy plain text and inform the user briefly.
        self->copyText(text);
        self->showOcrBubble(u"copiedFallback"_s, text, CaptureApp::tr("未检测到表格，已复制纯文字"));
    });
}

// KeyAgainHint.qml: made the first time and kept. At the top of the screen
// the program in front is on, never activated, the mouse going through it.
void CaptureApp::showKeyAgainHint(int id)
{
    const CaptureOptions& o = m_settings.options();
    QString key;
    QString what = tr("截图");
    switch (id) {
    case CaptureKey: key = o.hotkey; break;
    case PrintScreenKey: key = u"PrtScn"_s; break;
    case OcrKey: key = o.ocrHotkey; what = tr("识别文字"); break;
    case OcrTableKey: key = o.ocrTableHotkey; what = tr("识别表格"); break;
    case TranslateKey: key = o.translateHotkey; what = tr("截图翻译"); break;
    case PinCaptureKey: key = o.pinCaptureHotkey; what = tr("截图并贴图"); break;
    case CopyCaptureKey: key = o.copyCaptureHotkey; what = tr("截图并复制"); break;
    default: return;
    }
    ensureUiFonts();
    if (!m_keyHintWindow) {
        m_keyHintFrame = std::make_unique<WindowFrame>(false);
        QQmlComponent component(&m_qml, u"WinShun"_s, u"KeyAgainHint"_s);
        QObject* object = component.createWithInitialProperties({{u"frame"_s, QVariant::fromValue(m_keyHintFrame.get())}});
        auto* window = qobject_cast<QQuickWindow*>(object);
        if (!window) {
            qWarning().noquote() << "Screen capture: no key hint:" << component.errorString();
            delete object;
            m_keyHintFrame.reset();
            return; // the second press goes all the same
        }
        prepareWindow(window, true);
        m_keyHintFrame->setWindow(window);
        m_keyHintFrame->setNoActivate(true);
        m_keyHintWindow = window;
        m_keyHintTimer.setSingleShot(true);
        m_keyHintTimer.setInterval(static_cast<int>(kKeyAgainMs));
        connect(&m_keyHintTimer, &QTimer::timeout, this, [this] { hideKeyAgainHint(); });
    }
    m_keyHintWindow->setProperty("key", key);
    m_keyHintWindow->setProperty("what", what);
    const HMONITOR monitor = ::MonitorFromWindow(::GetForegroundWindow(), MONITOR_DEFAULTTONEAREST);
    QScreen* screen = QGuiApplication::primaryScreen();
    for (QScreen* s : QGuiApplication::screens()) {
        const auto* native = s->nativeInterface<QNativeInterface::QWindowsScreen>();
        if (native && native->handle() == monitor)
            screen = s;
    }
    if (screen) {
        const QRect area = screen->geometry();
        m_keyHintWindow->setScreen(screen);
        m_keyHintWindow->setPosition(area.x() + (area.width() - m_keyHintWindow->width()) / 2, area.y() + 48);
    }
    m_keyHintWindow->show(); // never raised or activated: the game keeps the keyboard
    m_keyHintTimer.start();
}

bool CaptureApp::hideKeyAgainHint()
{
    m_keyHintTimer.stop();
    if (!m_keyHintWindow || !m_keyHintWindow->isVisible())
        return false;
    m_keyHintWindow->hide();
    return true;
}

// OcrBubble.qml: made the first time and kept; shown without taking the
// focus (as Win顺's SettingsNotice), so Ctrl+V still goes to the window in front.
void CaptureApp::showOcrBubble(const QString& phase, const QString& words, const QString& detail)
{
    ensureUiFonts();
    if (!m_bubbleWindow) {
        m_bubbleFrame = std::make_unique<WindowFrame>(false);
        QQmlComponent component(&m_qml, u"WinShun"_s, u"OcrBubble"_s);
        QObject* object = component.createWithInitialProperties({
            {u"frame"_s, QVariant::fromValue(m_bubbleFrame.get())},
            {u"host"_s, QVariant::fromValue<QObject*>(this)},
            {u"hideSeconds"_s, m_settings.options().ocrBubbleSeconds},
        });
        auto* window = qobject_cast<QQuickWindow*>(object);
        if (!window) {
            qWarning().noquote() << "Screen capture: no OCR card:" << component.errorString();
            delete object;
            m_bubbleFrame.reset();
            if (phase != u"reading") // said the old way
                notify(tr("识别文字"), phase == u"copied" ? tr("已复制识别的文字") : tr("图片里没有找到文字。"));
            return;
        }
        prepareWindow(window, true);
        m_bubbleFrame->setWindow(window);
        m_bubbleFrame->setNoActivate(true);
        m_bubbleWindow = window;
        m_bubbleWatch = std::make_unique<OcrBubbleWatch>(this);
        connect(m_bubbleWatch.get(), &OcrBubbleWatch::outsideActivated, this, [this] { closeOcrBubble(); });
        connect(window, SIGNAL(dismissOnOutsideChanged()), this, SLOT(syncOcrBubbleWatch()));
        const auto markMoved = [this, window] {
            if (!m_placingBubble && window->isVisible())
                m_bubbleMoved = true;
        };
        connect(window, &QWindow::xChanged, window, markMoved);
        connect(window, &QWindow::yChanged, window, markMoved);
        // Its size follows the words a frame later (the Column lays out on
        // polish): placed again then, so it stays on the work area and off the region.
        const auto place = [this, window] {
            if (window->isVisible() && !m_bubbleMoved)
                placeOcrBubble();
        };
        connect(window, &QWindow::heightChanged, window, place);
        connect(window, &QWindow::widthChanged, window, place);
        connect(window, &QWindow::visibleChanged, this, [this](bool visible) {
            if (!visible)
                m_quickOcrImage = {};
        });
    }
    QQuickWindow* window = m_bubbleWindow;
    window->setProperty("hideSeconds", m_settings.options().ocrBubbleSeconds);
    window->setProperty("unsure", phase != u"reading" && captureOcr().textUnsure());
    window->setProperty("activeLanguageName", phase != u"reading" ? captureOcr().textActiveLanguageName() : QString());
    if (!window->isVisible() || phase == u"reading")
        m_bubbleMoved = false;
    QMetaObject::invokeMethod(window, "present", Q_ARG(QVariant, phase), Q_ARG(QVariant, words), Q_ARG(QVariant, detail));
    if (!m_bubbleMoved)
        placeOcrBubble();
    window->setProperty("_q_showWithoutActivating", true);
    window->show();
    window->setProperty("_q_showWithoutActivating", QVariant());
    ::SetWindowPos(reinterpret_cast<HWND>(window->winId()), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    syncOcrBubbleWatch();
}

void CaptureApp::placeOcrBubble()
{
    if (!m_bubbleWindow)
        return;
    m_placingBubble = true;
    placeNear(m_bubbleWindow, m_quickOcrWhere);
    m_placingBubble = false;
}

void CaptureApp::syncOcrBubbleWatch()
{
    if (!m_bubbleWatch)
        return;
    if (m_bubbleWindow && m_bubbleWindow->property("dismissOnOutside").toBool())
        m_bubbleWatch->start(reinterpret_cast<HWND>(m_bubbleWindow->winId()));
    else
        m_bubbleWatch->stop();
}

bool CaptureApp::closeOcrBubble()
{
    if (m_bubbleWatch)
        m_bubbleWatch->stop();
    m_bubbleMoved = false;
    m_quickOcrImage = {};
    if (!m_bubbleWindow || !m_bubbleWindow->isVisible())
        return false;
    QMetaObject::invokeMethod(m_bubbleWindow.data(), "dismiss");
    return true;
}

void CaptureApp::editOcrText(const QString& text)
{
    const QImage image = std::exchange(m_quickOcrImage, {});
    if (m_bubbleWatch)
        m_bubbleWatch->stop();
    if (!image.isNull() && capture::CaptureOcr::available()) {
        showCaptureOcr(image, m_quickOcrDpr, m_quickOcrWhere, nullptr, false, {}, false);
        return;
    }
    if (text.isEmpty())
        return;
    showCaptureOcr(QImage(), 1.0, m_quickOcrWhere, nullptr, false, {}, false);
    captureOcr().showText(text);
}

void CaptureApp::notifySaved(const QString& path, const QString& error, bool toSource, bool silent)
{
    if (!error.isEmpty()) {
        notify(toSource ? tr("没能保存到原文件") : tr("截图没能保存"), error);
        return;
    }
    // Not the file's name: a toast stays in the Action Center.
    const saved::Target target = saved::target(path);
    const QString folder = target.show == saved::Show::File ? QFileInfo(target.path).absolutePath() : target.path;
    // A click selects the file in its folder, as in 0.16 (#194).
    const QString heading = toSource ? tr("已保存到原文件")
        : capture::isPdfExtension(path) ? tr("已保存为 PDF")
                                        : tr("截图已保存");
    // A long screenshot runs past what the chosen kind of file holds: say why it is a PNG.
    const capture::SaveFormat wanted = m_settings.options().savePrefs().format;
    const bool tooLong = !toSource && wanted != capture::SaveFormat::Png && path.endsWith(u".png"_s, Qt::CaseInsensitive)
        && capture::fittingFormat(wanted, QImageReader(path).size()) != wanted;
    notify(heading, tooLong ? tr("图片太长，%1 存不下，存成了 PNG。点击打开所在文件夹").arg(wanted == capture::SaveFormat::Jpeg ? u"JPG"_s : u"WebP"_s)
                            : tr("点击打开所在文件夹"), QDir::toNativeSeparators(folder),
        target.show == saved::Show::File ? QDir::toNativeSeparators(target.path) : QString(), silent);
}

void CaptureApp::saveToSource(capture::PinWindow* pin, const QImage& image, const QString& path)
{
    if (image.isNull() || path.isEmpty())
        return;
    QPointer<CaptureApp> self(this);
    capture::saveImage(
        m_pinSaver, this, image, {path},
        [self, pin](const QString& saved, const QString& error) {
            if (!self)
                return;
            self->notifySaved(saved, error, true);
            if (pin && self->m_pins && self->m_pins->contains(pin)) {
                pin->note(error.isEmpty() ? CaptureApp::tr("已保存到 %1").arg(capture::shortFileName(saved))
                                          : CaptureApp::tr("保存失败"));
            }
            if (self->m_idleTrim)
                self->m_idleTrim->poke();
        });
}

capture::PinManager& CaptureApp::pins()
{
    ensureUiFonts();
    if (!m_pins) {
        capture::PinManager::Callbacks callbacks;
        callbacks.copy = [this](const QImage& image, bool screenshot) { copyImage(image, {}, true, screenshot); };
        callbacks.copyFile = [this](const QImage& image) {
            copyPictureAsFile(this, image, QDir(m_dataDir).filePath(u"copied"_s), [this](const QString& file) {
                if (file.isEmpty())
                    notify(tr("没能复制为文件"), tr("图片没能写到磁盘，或剪贴板正被别的程序占用"), {}, {});
            });
        };
        callbacks.save = [this](const QImage& image, const capture::PictureTarget& target) {
            capture::saveImage(m_pinSaver, this, image, target,
                [this](const QString& saved, const QString& error) {
                    notifySaved(saved, error);
                    if (m_idleTrim)
                        m_idleTrim->poke();
                },
                m_settings.options().savePrefs());
        };
        callbacks.savePrefs = [this] { return m_settings.options().savePrefs(); };
        callbacks.saveSource = [this](capture::PinWindow* pin, const QImage& image, const QString& path) {
            saveToSource(pin, image, path);
        };
        callbacks.ocr = [this](const QImage& image, double dpr, const QRect& where) { ocrPressed(image, dpr, where); };
        callbacks.formula = [this](const QImage& image, const QRect& where) { showFormula(image, where); };
        callbacks.ocrCopy = [this](const QImage& image, double dpr, const QRect& where) { readScreenText(image, dpr, where); };
        callbacks.ocrTable = [this](const QImage& image, double dpr, const QRect& where) { readScreenTable(image, dpr, where); };
        callbacks.ocrTranslated = [this](const QImage& original, double dpr, const QRect& where, const QString& translation) {
            showCaptureOcr(original, dpr, where, nullptr, false, translation);
        };
        callbacks.hang = [this](const QImage& image, const QByteArray& project) { hangByUser(image, project); };
        callbacks.lineAvailable = [this] { return lineOn(); };
        callbacks.collage = [this](const QImage& image, const QRect& where) { addToCollage(image, where); };
        callbacks.edit = [this](capture::PinWindow* pin) { editPin(pin); };
        callbacks.translate = [this](capture::PinWindow* pin) { translatePin(pin, false); };
        callbacks.retranslate = [this](capture::PinWindow* pin, const QString& target) { translatePin(pin, false, target); };
        callbacks.openTranslateSetup = [this] { m_protocol.tool(u"translate_text"_s, {{u"setup"_s, true}}); };
        callbacks.closing = [this](capture::PinWindow* pin) { onPinClosing(pin); };
        callbacks.closed = [this] {
            m_idleTrim->poke();
            refreshPinHistoryWindow();
        }; // its pixels can go back to Windows
        callbacks.dark = [] { return isDarkMode(); };
        // The 界面风格's (Theme's nativeLook), as the launcher's.
        callbacks.accent = [this] {
            ensureTheme();
            return SystemTheme::nativeColor("accentFill", SystemTheme::accentColor());
        };
        callbacks.edge = [this] {
            ensureTheme();
            return SystemTheme::nativeColor("windowEdge", QColor());
        };
        callbacks.pillRadius = [this] {
            ensureTheme();
            return SystemTheme::nativeReal("controlRadius", win::roundedCorners() ? 4 : 0);
        };
        callbacks.popupMenu = [this](HWND owner, const std::vector<shell::MenuItem>& items, POINT at) {
            ensureTheme();
            QObject* theme = m_qml.singletonInstance<QObject*>(u"WinShun"_s, u"Theme"_s);
            // #877: distinguish a menu dismissed while OCR was pending from
            // one that stayed usable through the reply. No text or command.
            const auto* pending = diagnostics::enabled() && m_pins ? m_pins->menuPin() : nullptr;
            if (!pending || !pending->autoOcrPending())
                return traymenu::popup(owner, items, at, theme);
            QElapsedTimer age;
            age.start();
            const int chosen = traymenu::popup(owner, items, at, theme);
            if (m_pins && m_pins->menuPin() == pending) {
                diagnostics::record(u"pin-menu-ocr"_s, {{u"menu_ms"_s, age.elapsed()}, {u"chosen"_s, chosen != 0},
                    {u"ready"_s, pending->hasRecognizedLines()}, {u"owner_front"_s, ::GetForegroundWindow() == owner}});
            }
            return chosen;
        };
        callbacks.copyText = [this](const QString& text) {
            if (!text.isEmpty())
                copyText(text);
        };
        callbacks.ocrAvailable = capture::CaptureOcr::available;
        callbacks.ocrModelKey = ocr::activeModelKey;
        callbacks.readLines = [this](const QImage& image, double dpr, std::function<void(QList<capture::RedactLine>)> done,
                                  std::shared_ptr<const std::atomic<bool>> cancelled) {
            captureOcr().scan(image, dpr, std::move(done), std::move(cancelled));
        };
        // The key card (#343) in the capture card's colours.
        callbacks.keyCardLook = [this] {
            ensureTheme();
            return pinKeyCardLook(m_qml.singletonInstance<QObject*>(u"WinShun"_s, u"Theme"_s), isDarkMode(), win::roundedCorners());
        };
        callbacks.groupsChanged = [this] { persistPinGroups(); };
        callbacks.noneLeft = [this] { notify(tr("贴图已隐藏"), tr("要找回来：右键点托盘图标，在“截图 › 贴图”里选“显示全部贴图”")); };
        callbacks.groupNotice = [this](const QString& text) { notify(tr("贴图分组"), text); };
        callbacks.requestNewGroup = [this](capture::PinWindow* pin) { promptNewPinGroup(pin); };
        m_pins = std::make_unique<capture::PinManager>(std::move(callbacks));
        m_pins->setDoubleClick(capture::pinDoubleClickFromName(m_settings.options().pinDoubleClick));
        m_pins->setKeys(m_settings.options().keys);
        m_pins->setKeyHints(m_settings.options().keyHints);
        m_pins->setAutoOcr(m_settings.options().pinAutoOcr);
        m_pins->setFramed(m_settings.options().pinFrame);
        m_pins->setMergeLines(m_settings.options().ocrMergeLines);
        m_pins->loadGroups(m_settings.options().pinGroups, m_settings.options().activePinGroup);
        applyPinKeep();
    }
    return *m_pins;
}

// [Capture] PinKeep (GitHub #629): the pins on the screen are kept in the
// plugin's data and come back when Win顺 starts again. The manager is made at
// the start only when some are waiting there; off, what was kept is deleted.
void CaptureApp::applyPinKeep()
{
    const QString folder = QDir(m_dataDir).filePath(u"pins"_s);
    const bool keep = m_settings.options().pinKeep;
    if (m_pins) {
        m_pins->setKeepFolder(keep ? folder : QString());
        if (keep)
            m_pins->restoreKept([this] {
                if (m_idleTrim)
                    m_idleTrim->poke(); // the pictures read back were decoded: those pages can go
            });
        return;
    }
    if (std::exchange(m_pinKeepLooked, keep) == keep || !capture::pinkeep::Store::present(folder))
        return;
    capture::pinkeep::Store store(folder);
    store.load();
    if (!keep)
        store.clear();
    else if (!store.items().isEmpty())
        pins(); // which comes back here, and brings them back
}

// The presenter (#189, PresenterHost): made the first time it is asked for.
PresenterHost& CaptureApp::presenter()
{
    ensureUiFonts();
    if (!m_presenter) {
        m_presenter = std::make_unique<PresenterHost>(m_qml, m_dataDir + u"/presenter.ini"_s);
        m_presenter->setHotkeyText(m_settings.options().presentHotkey);
        m_presenter->setOnGraphicsReleased([this] { reclaimMemory(); });
        connect(m_presenter.get(), &PresenterHost::closed, this, [this] {
            if (m_idleTrim)
                m_idleTrim->poke();
        });
    }
    return *m_presenter;
}

bool CaptureApp::presenterOpen() const
{
    return m_presenter && m_presenter->isOpen();
}

bool CaptureApp::lineOn() const
{
    return m_line && m_line->on();
}

// A screenshot copied, saved or pinned: onto the line by itself only when
// the user asked for that ([Capture] LineAuto, off unless turned on).
void CaptureApp::hangOnLine(const QImage& image, const QByteArray& project)
{
    if (m_line && m_settings.options().lineAuto)
        m_line->hang(image, project);
}

// 挂到晾衣绳 (the capture's and the editing window's F4 and button, a pin's
// menu): the line comes down to show it, with LinePeek off too, as the answer
// to what was asked. The line turned off meanwhile: said, with where to turn it on.
void CaptureApp::hangByUser(const QImage& image, const QByteArray& project)
{
    if (!lineOn()) {
        notify(tr("没能挂到晾衣绳"), tr("截图晾衣绳已关闭，请在“截图设置 › 截图 › 截图晾衣绳”里打开。"));
        return;
    }
    m_line->hang(image, project, true);
}

// 晾衣绳: made the first time it is on, and told the settings each time they change.
void CaptureApp::applyLine()
{
    const CaptureOptions& o = m_settings.options();
    if (!m_line) {
        if (!o.line)
            return;
        LineHost::Callbacks callbacks;
        callbacks.copy = [this](const QImage& image, const QByteArray& project) { copyImage(image, project, true, true); };
        callbacks.copyFile = [this](const QString& sourceFile) {
            const QString staged = stageFileCopy(sourceFile, QDir(m_dataDir).filePath(u"copied"_s));
            if (staged.isEmpty())
                return false;
            if (!copyFileToClipboard(staged)) {
                QFile::remove(staged);
                return false;
            }
            return true;
        };
        // In the editing window for a clothesline card: F4 updates it in place
        // (keeping order, kept state and annotations); Enter copies without mutating it.
        callbacks.edit = [this](quint64 id, const QImage& image, const QByteArray& project) {
            capture::CaptureEditor::LineTarget target;
            target.image = image;
            target.project = project;
            target.alive = [this, id] { return m_line && m_line->contains(id); };
            target.copyOriginal = [this, id] {
                if (m_line)
                    m_line->copy(id);
            };
            target.replace = [this, id](const QImage& edited, const QByteArray& editedProject, bool changed) {
                if (!lineOn()) {
                    notify(tr("没能挂到晾衣绳"), tr("截图晾衣绳已关闭，请在“截图设置 › 截图 › 截图晾衣绳”里打开。"));
                    return;
                }
                if (!changed && m_line->contains(id)) {
                    m_line->peekCard(id);
                    return;
                }
                copyImage(edited, editedProject, false, true);
                m_line->replace(id, edited, editedProject, true);
            };
            capture::CaptureEditor* editor = this->editor();
            if (!editor || !editor->openLine(std::move(target)))
                notify(tr("没能编辑这张图片"), tr("读不出这张图片。"));
        };
        callbacks.pin = [this](const QImage& image, const QByteArray& project, QPoint at) {
            if (capture::PinWindow* pin = pins().pin(image, at, true, project)) {
                capture::PinHistoryEntry entry;
                entry.image = image;
                entry.project = project;
                entry.origin = at;
                entry.anchor = at;
                entry.fitted = false;
                entry.screenshot = true;
                recordPinHistory(std::move(entry), pin);
            }
        };
        callbacks.ocr = [this](const QImage& image, double dpr, const QRect& where) { ocrPressed(image, dpr, where); };
        callbacks.collage = [this](const QImage& image, const QRect& where) { addToCollage(image, where); };
        callbacks.saveAs = [this](const QImage& image) {
            const auto target = capture::chooseScreenshotSavePath(
                nullptr, m_settings.options().savePrefs().format, {}, m_settings.options().saveNameFormat, image);
            if (target.path.isEmpty())
                return;
            capture::saveImage(m_pinSaver, this, image, target,
                [this](const QString& saved, const QString& error) {
                    notifySaved(saved, error);
                    if (m_idleTrim)
                        m_idleTrim->poke();
                },
                m_settings.options().savePrefs());
        };
        callbacks.savePdf = [this](const QImage& image) {
            const auto target = capture::chooseScreenshotSavePath(
                nullptr, capture::SaveFormat::Pdf, {}, m_settings.options().saveNameFormat, image);
            if (target.path.isEmpty())
                return;
            capture::saveImage(m_pinSaver, this, image, target,
                [this](const QString& saved, const QString& error) {
                    notifySaved(saved, error);
                    if (m_idleTrim)
                        m_idleTrim->poke();
                },
                m_settings.options().savePrefs());
        };
        callbacks.popupMenu = [this](HWND owner, const std::vector<shell::MenuItem>& items, POINT at) {
            ensureTheme();
            QObject* theme = m_qml.singletonInstance<QObject*>(u"WinShun"_s, u"Theme"_s);
            return traymenu::popup(owner, items, at, theme);
        };
        // Not over a capture, the presenter's ink or a program in full screen
        // on the pointer's monitor. Asked with the pointer at the edge: each
        // new reason goes into the log, for "it does not come down".
        callbacks.blocked = [this, told = QString()]() mutable {
            QString why;
            if (m_capture && m_capture->busy()) {
                why = u"a capture is on"_s;
            } else if (presenterOpen()) {
                why = u"the presenter is open"_s;
            } else if (const ForegroundFacts facts = foreground::facts(); fullScreenShortcutBlocked(facts, true)) {
                POINT at {};
                const HWND front = ::GetForegroundWindow();
                if (!::GetCursorPos(&at) || ::MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST) == ::MonitorFromWindow(front, MONITOR_DEFAULTTONEAREST))
                    why = u"%1 is in full screen"_s.arg(facts.program);
            }
            if (!why.isEmpty() && why != told) {
                told = why;
                qInfo().noquote() << u"Screen capture: the line stays up, %1"_s.arg(why);
            }
            return !why.isEmpty();
        };
        callbacks.settled = [this] {
            if (m_idleTrim)
                m_idleTrim->poke();
        };
        // The 界面风格's colours, as the pins and the tray menu take them.
        callbacks.look = [this] {
            ensureUiFonts();
            ensureTheme();
            const bool dark = isDarkMode();
            LineWindow::Look look;
            look.card = SystemTheme::nativeColor("menuBackground", dark ? QColor(0x2C, 0x2C, 0x2C) : QColor(0xF9, 0xF9, 0xF9));
            look.edge = SystemTheme::nativeColor("menuEdge", dark ? QColor(0x6A, 0x6A, 0x6A) : QColor(0xB4, 0xB4, 0xB4));
            look.text = SystemTheme::nativeColor("text", dark ? QColor(Qt::white) : QColor(0x1A, 0x1A, 0x1A));
            look.subtext = SystemTheme::nativeColor("subtext", QColor(0x8A, 0x8A, 0x8A));
            look.accent = SystemTheme::nativeColor("accentFill", SystemTheme::accentColor());
            look.danger = SystemTheme::nativeColor("dangerFill", QColor(0xC4, 0x2B, 0x1C));
            look.success = SystemTheme::nativeColor("success", dark ? QColor(0x6C, 0xCB, 0x5F) : QColor(0x0F, 0x7B, 0x0F));
            look.font = m_uiFont;
            look.chipRadius = SystemTheme::nativeReal("chipRadius", 4);
            return look;
        };
        m_line = std::make_unique<LineHost>(QDir(m_dataDir).filePath(u"line"_s), std::move(callbacks));
    }
    m_line->setDoubleClick(o.lineDoubleClick == u"pin" ? LineHost::DoubleClick::Pin
            : o.lineDoubleClick == u"ocr" ? LineHost::DoubleClick::Ocr : LineHost::DoubleClick::Edit);
    m_line->setZoom(o.lineZoom);
    m_line->setStyle(o.lineStyle == u"twine" ? capture::line::Style::Twine : capture::line::Style::Glass);
    m_line->setKey(o.lineKey == u"ctrl" ? capture::line::Key::Ctrl
            : o.lineKey == u"shift" ? capture::line::Key::Shift : capture::line::Key::None);
    m_line->setOptions(o.line, o.lineEdge, o.linePeek, o.lineCount);
}

void CaptureApp::togglePresenter()
{
    if (presenterOpen())
        m_presenter->presenter().close();
    else
        presenter().presenter().open();
}

capture::CaptureEditor* CaptureApp::editor()
{
    ensureUiFonts();
    if (m_editor) {
        m_editor->setOcrAvailable(capture::CaptureOcr::available());
        return m_editor.get();
    }
    auto editor = std::make_unique<capture::CaptureEditor>();
    capture::CaptureEditor::Hooks hooks;
    hooks.project = [this](qint64 id) {
        const auto it = m_history.find(id);
        return it == m_history.end() ? QByteArray() : it->second.project;
    };
    hooks.picture = [this](qint64 id) {
        const auto it = m_history.find(id);
        return it == m_history.end() ? QImage() : readPicture(it->second.file);
    };
    hooks.exists = [this](qint64 id) { return m_history.contains(id); };
    // Changed: a new entry and the clipboard, the original left as it is.
    hooks.copy = [this](const QImage& image, const QByteArray& project) {
        copyImage(image, project, true, true);
        hangOnLine(image, project);
    };
    // Not changed: the original again, which moves it to the top.
    hooks.copyOriginal = [this](qint64 id) {
        m_protocol.tool(u"clipboard_copy_entry"_s, {{u"id"_s, id}});
    };
    hooks.record = [this](const QImage& image, const QByteArray& project) {
        copyImage(image, project, false, true);
        hangOnLine(image, project);
    };
    hooks.hang = [this](const QImage& image, const QByteArray& project) {
        copyImage(image, project, false, true);
        hangByUser(image, project);
    };
    hooks.collage = [this](const QImage& image, const QRect& where) { addToCollage(image, where); };
    hooks.save = [this](const QImage& image, const capture::PictureTarget& target) {
        capture::saveImage(m_pinSaver, this, image, target,
            [this](const QString& saved, const QString& error) {
                notifySaved(saved, error);
                if (m_idleTrim)
                    m_idleTrim->poke();
            },
            m_settings.options().savePrefs());
    };
    hooks.saveSource = [this](const QImage& image, const QString& path) { saveToSource(nullptr, image, path); };
    hooks.chooseSavePath = [this](QQuickWindow* owner, const QImage& picture) {
        const capture::SavePrefs prefs = m_settings.options().savePrefs();
        return capture::chooseScreenshotSavePath(owner, prefs.format, {}, prefs.nameFormat, picture);
    };
    hooks.chooseSavePdfPath = [this](QQuickWindow* owner, const QString& base, const QImage& picture) {
        return capture::chooseScreenshotSavePath(owner, capture::SaveFormat::Pdf, base, m_settings.options().saveNameFormat, picture);
    };
    hooks.pin = [this](const QImage& image, const QByteArray& project, QPoint origin) {
        capture::PinWindow* pin = pins().pin(image, origin, true, project);
        if (pin) {
            capture::PinHistoryEntry entry;
            entry.image = image;
            entry.project = project;
            entry.origin = origin;
            entry.anchor = origin;
            entry.fitted = false;
            entry.screenshot = true;
            recordPinHistory(std::move(entry), pin);
        }
    };
    hooks.pinWithSource = [this](const QImage& image, const QByteArray& project, QPoint origin, const QString& sourcePath) {
        const bool fromFile = !sourcePath.isEmpty();
        capture::PinWindow* pin = pins().pin(image, origin, !fromFile, project);
        if (pin) {
            if (fromFile)
                pin->setSourcePath(sourcePath);
            capture::PinHistoryEntry entry;
            entry.image = image;
            entry.project = project;
            entry.origin = origin;
            entry.anchor = origin;
            entry.fitted = false;
            entry.screenshot = !fromFile;
            entry.sourcePath = sourcePath;
            recordPinHistory(std::move(entry), pin);
        }
    };
    hooks.ocr = [this](const QImage& image, double dpr, const QRect& where) { ocrPressed(image, dpr, where); };
    hooks.ocrTable = [this](const QImage& image, double dpr, const QRect& where) { readScreenTable(image, dpr, where); };
    hooks.formula = [this](const QImage& image, const QRect& where) { showFormula(image, where); };
    hooks.smart = smartHooks();
    hooks.styles = [this] { return m_settings.options().annotateStyles; };
    hooks.stylesChanged = [this](const QString& json) {
        if (json != m_settings.options().annotateStyles)
            m_settings.update([&](CaptureOptions& o) { o.annotateStyles = json; });
    };
    hooks.lastTools = [this] { return m_settings.options().lastTools; };
    hooks.lastToolsChanged = [this](const QStringList& names) {
        if (names != m_settings.options().lastTools)
            m_settings.update([&](CaptureOptions& o) { o.lastTools = names; });
    };
    // The picture, the document and the tiles are let go of: the pages go back to Windows.
    hooks.closed = [this] {
        m_history.clear();
        m_idleTrim->poke();
    };
    hooks.window.show = [](QQuickWindow* window) {
        window->showNormal();
        window->raise();
        win::bringToFront(window);
        window->requestActivate();
    };
    hooks.window.showNoActivate = [](QQuickWindow* bar) {
        bar->setProperty("_q_showWithoutActivating", true);
        bar->show();
        const auto hwnd = reinterpret_cast<HWND>(bar->winId());
        ::SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    };
    hooks.window.cloak = [](QQuickWindow* window, bool cloaked) { win::setCloaked(window, cloaked); };
    hooks.window.nativeRect = [](QQuickWindow* window) { return clientRectOf(window); };
    hooks.window.moveTo = [](QQuickWindow* window, QPoint topLeft) { moveClientTo(window, topLeft); };
    hooks.window.cursor = [] {
        POINT at {};
        ::GetCursorPos(&at);
        return QPoint(at.x, at.y);
    };
    // On a pin (#343): the pin grown a toolbar, so like the pin a tool window
    // on top of the others (not in Alt+Tab or the taskbar; changed while it
    // is hidden, so the taskbar follows) and of one size. The styles are set
    // on the handle as it is, not by Qt's flags, which may make a new one.
    hooks.window.pinMode = [this](QQuickWindow* window, bool pin) {
        if (m_editFrame)
            m_editFrame->setFixedSize(pin);
        const auto hwnd = reinterpret_cast<HWND>(window->winId());
        const LONG_PTR exStyle = ::GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        ::SetWindowLongPtrW(hwnd, GWL_EXSTYLE, pin ? exStyle | WS_EX_TOOLWINDOW : exStyle & ~WS_EX_TOOLWINDOW);
        ::SetWindowPos(hwnd, pin ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    };
    // The key list's window and the tips' (shown without the focus), as the clipboard's menus.
    hooks.window.prepareMenu = [](QWindow* menu) {
        menu->setProperty("_q_showWithoutActivating", true);
        win::styleFramelessWindow(menu);
        win::setDarkFrame(menu, isDarkMode());
    };
    editor->setHooks(std::move(hooks));
    editor->setOcrAvailable(capture::CaptureOcr::available());
    editor->setLineAvailable(m_settings.options().line);

    m_editFrame = std::make_unique<WindowFrame>(true); // its own title bar
    QQmlComponent component(&m_qml, u"WinShun"_s, u"EditWindow"_s);
    QObject* object = component.createWithInitialProperties({
        {u"editor"_s, QVariant::fromValue(editor.get())},
        {u"frame"_s, QVariant::fromValue(m_editFrame.get())},
    });
    auto* window = qobject_cast<QQuickWindow*>(object);
    if (!window) {
        qWarning().noquote() << "Screen capture: no editing window:" << component.errorString();
        delete object;
        m_editFrame.reset();
        return nullptr;
    }
    prepareWindow(window, false);
    m_editFrame->setWindow(window);
    editor->attach(window);
    m_editWindow = window;

    // Floating toolbar/style bar window for editing a pin in place: owned by
    // the canvas window so it always stays above it without stealing focus.
    QQmlComponent barComponent(&m_qml, u"WinShun"_s, u"EditPinBar"_s);
    QObject* barObject = barComponent.createWithInitialProperties({
        {u"editor"_s, QVariant::fromValue(editor.get())},
    });
    if (auto* barWindow = qobject_cast<QQuickWindow*>(barObject)) {
        barWindow->setTransientParent(window);
        prepareWindow(barWindow, false);
        m_pinBarFrame = std::make_unique<WindowFrame>(false);
        m_pinBarFrame->setWindow(barWindow);
        m_pinBarFrame->setNoActivate(true);
        const auto barHwnd = reinterpret_cast<HWND>(barWindow->winId());
        const LONG_PTR exStyle = ::GetWindowLongPtrW(barHwnd, GWL_EXSTYLE);
        ::SetWindowLongPtrW(barHwnd, GWL_EXSTYLE, exStyle | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
        ::SetWindowPos(barHwnd, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        editor->attachPinBar(barWindow);
        m_pinBarWindow = barWindow;
    } else {
        qWarning().noquote() << "Screen capture: no pin editing toolbar:" << barComponent.errorString();
        delete barObject;
    }
    editor->setKeepTool(m_settings.options().keepTool);
    editor->setKeys(m_settings.options().keys);
    editor->setSaveDirect(!m_settings.options().saveFolder.isEmpty());
    m_editor = std::move(editor);
    return m_editor.get();
}

// 编辑 on a picture of Win顺's clipboard history (or its screenshot history):
// the picture's file, and its annotations if it has them, handed over by
// Win顺 (the project in a file of this plugin's folder, deleted once read).
void CaptureApp::editPicture(qint64 clipId, const QString& file, const QString& projectFile)
{
    HistoryPicture picture {file, {}};
    if (!projectFile.isEmpty()) {
        QFile project(projectFile);
        if (project.open(QIODevice::ReadOnly))
            picture.project = project.readAll();
        project.close();
        if (QDir::cleanPath(QFileInfo(projectFile).absolutePath()).startsWith(QDir::cleanPath(m_dataDir), Qt::CaseInsensitive))
            QFile::remove(projectFile);
    }
    m_history[clipId] = std::move(picture);
    capture::CaptureEditor* editor = this->editor();
    if (editor && !editor->openHistory(clipId))
        notify(tr("没能编辑这张图片"), tr("它已不在历史里，或读不出来。"));
}

void CaptureApp::editPin(capture::PinWindow* pin)
{
    if (!pin || !m_pins || !m_pins->contains(pin))
        return;
    capture::CaptureEditor* editor = this->editor();
    if (!editor)
        return;
    // The pin is lent for as long as the window is open; it may be closed meanwhile.
    capture::CaptureEditor::PinTarget target;
    target.picture = pin->pictureRect();
    target.zoom = pin->zoom();
    target.sourcePath = pin->sourcePath();
    const auto alive = [this, pin] { return m_pins && m_pins->contains(pin); };
    target.alive = alive;
    target.setShown = [alive, pin](bool shown) {
        if (alive())
            pin->setShown(shown);
    };
    target.moveTo = [alive, pin](QPoint topLeft) {
        if (alive())
            pin->moveTo(topLeft);
    };
    target.replace = [this, alive, pin](const QImage& image, const QByteArray& project) {
        if (!alive())
            return;
        pin->setPicture(image, project);
        if (const quint64 hid = pin->historyId(); hid != 0) {
            if (const quint64 gen = m_pinHistory.updateImage(hid, image, project); gen != 0) {
                encodeHistoryAsync(hid, gen, image);
                refreshPinHistoryWindow();
            }
        }
    };
    target.saveSource = [this, alive, pin](const QImage& image, const QString& path) {
        saveToSource(alive() ? pin : nullptr, image, path);
    };
    if (!editor->openPin(std::move(target), pin->editingProject()))
        notify(tr("没能编辑这张图片"), tr("读不出这张图。"));
}

// 贴到屏幕 on a picture file's row (the launcher) or a picture in the
// clipboard history (its own, or a file a 文件 entry names): read by
// Windows Imaging Component on a thread of its own, pinned round the
// pointer within the work area of its monitor; larger than 90 % of that
// area, shown fitted, its own pixels kept for a zoom. Several at once
// (`slot` 0, 1, …) are set off one another (pinimage::cascaded).
void CaptureApp::pinPicture(const QString& path, bool screenshot, int slot, bool sourceFile)
{
    if (path.isEmpty())
        return;
    const auto placement = pinimage::cursorPlacement();
    if (!placement)
        return;
    const quint64 ticket = m_pinTicket++;
    QPointer<CaptureApp> self(this);
    const QString dataDir = m_dataDir;
    std::thread([self, path, dataDir, placement = pinimage::cascaded(*placement, slot), screenshot, sourceFile, ticket] {
        pinimage::Prepared prepared;
        QString source;
        try {
            bool downscaled = false;
            prepared = pinimage::prepare(pinimage::readFile(path, &downscaled), placement);
            if (sourceFile && !downscaled && capture::isWritableSourceFile(path, dataDir))
                source = path;
        } catch (...) {
        }
        QMetaObject::invokeMethod(qApp,
            [self, prepared = std::move(prepared), screenshot, ticket, source = std::move(source)]() mutable {
                if (self)
                    self->pinInTurn(ticket, std::move(prepared.image), prepared.origin, prepared.anchor, screenshot, std::move(source));
            },
            Qt::QueuedConnection);
    }).detach();
}

// Read side by side, a small picture before a large one: each waits for
// those asked for before it, so the last asked for is on top, as the slots
// step down the screen.
void CaptureApp::pinInTurn(quint64 ticket, QImage image, QPoint origin, QPoint anchor, bool screenshot, QString sourcePath)
{
    m_pinsRead.insert_or_assign(ticket, ReadPin {std::move(image), origin, anchor, screenshot, std::move(sourcePath)});
    for (auto next = m_pinsRead.find(m_pinTurn); next != m_pinsRead.end(); next = m_pinsRead.find(m_pinTurn)) {
        const ReadPin read = std::move(next->second);
        m_pinsRead.erase(next);
        ++m_pinTurn;
        if (read.image.isNull()) {
            notify(tr("没能贴到屏幕"), tr("读不出这张图片。"));
        } else if (capture::PinWindow* pin = pins().pinFitted(read.image, read.origin, read.anchor, read.screenshot)) {
            if (!read.sourcePath.isEmpty())
                pin->setSourcePath(read.sourcePath);
            capture::PinHistoryEntry entry;
            entry.image = read.image;
            entry.origin = read.origin;
            entry.anchor = read.anchor;
            entry.fitted = true;
            entry.screenshot = read.screenshot;
            entry.sourcePath = read.sourcePath;
            recordPinHistory(std::move(entry), pin);
        }
    }
}

// 编辑 on a picture file (a 文件 entry of the clipboard history, a file's
// row): read off this thread and opened in the editor; when the file is a
// writable format and was not downscaled, Ctrl+S saves straight back (#427).
void CaptureApp::editFile(const QString& path)
{
    if (path.isEmpty())
        return;
    QPointer<CaptureApp> self(this);
    const QString dataDir = m_dataDir;
    std::thread([self, path, dataDir] {
        QImage image;
        QString source;
        try {
            bool downscaled = false;
            image = pinimage::readFile(path, &downscaled);
            if (!downscaled && capture::isWritableSourceFile(path, dataDir))
                source = path;
        } catch (...) {
        }
        QMetaObject::invokeMethod(qApp, [self, image = std::move(image), source = std::move(source)] {
            if (!self)
                return;
            if (image.isNull()) {
                self->notify(tr("没能编辑这张图片"), tr("读不出这张图片。"));
                return;
            }
            if (capture::CaptureEditor* editor = self->editor(); !editor || !editor->openImage(image, source))
                self->notify(tr("没能编辑这张图片"), tr("没能打开编辑窗口。"));
        }, Qt::QueuedConnection);
    }).detach();
}

// A picture another plugin lent (Win顺's picture_edit, action "editFor"):
// its file and, when it has one, its project, both in that plugin's data
// folder and only read. 完成 hands the picture and the project back through
// Win顺 (picture_edit_done), which writes them where that plugin asked;
// nothing goes to the clipboard or the history. Closed any other way, or not
// readable: picture_edit_done without a file, so the lender stops waiting.
void CaptureApp::editFor(const QString& session, const QString& file, const QString& projectFile)
{
    if (session.isEmpty())
        return;
    QPointer<CaptureApp> self(this);
    std::thread([self, session, file, projectFile] {
        QImage image;
        QByteArray project;
        try {
            image = pinimage::readFile(file);
            if (QFile in(projectFile); !projectFile.isEmpty() && in.open(QIODevice::ReadOnly))
                project = in.readAll();
        } catch (...) {
        }
        QMetaObject::invokeMethod(qApp, [self, session, image = std::move(image), project = std::move(project)] {
            if (!self)
                return;
            capture::CaptureEditor::OwnerTarget owner;
            owner.finished = [self, session](const QImage& picture, const QByteArray& edited) {
                if (self)
                    self->handBack(session, picture, edited);
            };
            owner.closed = [self, session] {
                if (self)
                    self->m_protocol.tool(u"picture_edit_done"_s, {{u"session"_s, session}});
            };
            capture::CaptureEditor* editor = self->editor();
            if (!editor || !editor->openOwned(image, project, std::move(owner))) {
                self->notify(tr("没能编辑这张图片"), tr("读不出这张图片。"));
                self->m_protocol.tool(u"picture_edit_done"_s, {{u"session"_s, session}});
            }
        }, Qt::QueuedConnection);
    }).detach();
}

// The finished picture as Win顺 reads one (writeClipboardImageFile) and its
// project, in files of this plugin's folder that Win顺 deletes once read.
void CaptureApp::handBack(const QString& session, const QImage& image, const QByteArray& project)
{
    const QString base = QDir(m_dataDir).filePath(u"out/%1-%2"_s.arg(::GetCurrentProcessId()).arg(m_nextOut++));
    QPointer<CaptureApp> self(this);
    std::thread([self, session, image, project, base] {
        const QString file = base + u".wimg"_s;
        QString projectFile;
        bool ok = false;
        try {
            ok = capture::writeClipboardImageFile(file, image);
            if (ok && !project.isEmpty()) {
                projectFile = base + u".wsproj"_s;
                QFile out(projectFile);
                ok = out.open(QIODevice::WriteOnly) && out.write(project) == project.size();
            }
        } catch (...) {
            ok = false;
        }
        QMetaObject::invokeMethod(qApp, [self, session, file, projectFile, ok] {
            const auto discard = [&] {
                QFile::remove(file);
                if (!projectFile.isEmpty())
                    QFile::remove(projectFile);
            };
            if (!self) {
                discard();
                return;
            }
            QJsonObject arguments {{u"session"_s, session}};
            if (ok) {
                arguments.insert(u"file"_s, QDir::toNativeSeparators(file));
                if (!projectFile.isEmpty())
                    arguments.insert(u"project"_s, QDir::toNativeSeparators(projectFile));
            } else {
                qWarning() << "Screen capture: could not write the edited picture for Win顺" << file;
                discard();
            }
            self->m_protocol.tool(u"picture_edit_done"_s, arguments, [self, file, projectFile](const QJsonValue&, const QString& error) {
                if (!error.isEmpty()) {
                    QFile::remove(file);
                    if (!projectFile.isEmpty())
                        QFile::remove(projectFile);
                }
                if (self && self->m_idleTrim)
                    self->m_idleTrim->poke();
            });
        }, Qt::QueuedConnection);
    }).detach();
}

// 挂到晾衣绳 on a picture file (Explorer's right-click menu): read off this
// thread as a pinned file is, and hung as a screenshot just taken; the line
// comes down to show it. The line turned off: said, with where to turn it on.
void CaptureApp::hangPicture(const QString& path)
{
    if (path.isEmpty())
        return;
    if (!lineOn()) {
        notify(tr("没能挂到晾衣绳"), tr("截图晾衣绳已关闭，请在“截图设置 › 截图 › 截图晾衣绳”里打开。"));
        return;
    }
    QPointer<CaptureApp> self(this);
    std::thread([self, path] {
        QImage image;
        try {
            image = pinimage::readFile(path);
        } catch (...) {
        }
        QMetaObject::invokeMethod(qApp, [self, image = std::move(image)] {
            if (!self)
                return;
            if (image.isNull())
                self->notify(tr("没能挂到晾衣绳"), tr("读不出这张图片。"));
            else if (self->m_line)
                self->m_line->hang(image, {}, true);
        }, Qt::QueuedConnection);
    }).detach();
}

capture::PinWindow* CaptureApp::pinText(const QString& text)
{
    const auto placement = pinimage::cursorPlacement();
    if (!placement)
        return nullptr;
    ensureTheme(); // the 界面风格's colours
    const bool dark = isDarkMode();
    const pinimage::TextLook look {SystemTheme::nativeColor("menuBackground", QColor()), SystemTheme::nativeColor("text", QColor()),
        SystemTheme::nativeColor("subtext", QColor()), dark, m_uiFont};
    pinimage::RenderedText rendered = pinimage::renderTextWithLines(text, placement->dpi, look);
    auto prepared = pinimage::prepare(std::move(rendered.image), *placement);
    if (prepared.image.isNull()) {
        notify(tr("贴图"), tr("这段文字只有空白，没有可贴的内容。"));
        return nullptr;
    }
    return pins().pinFitted(prepared.image, prepared.origin, prepared.anchor, false, text, std::move(rendered.lines));
}

quint64 CaptureApp::recordPinHistory(capture::PinHistoryEntry entry, capture::PinWindow* pin)
{
    if (!m_pinHistory.enabled())
        return 0;
    entry.pinned = entry.pinned || pin != nullptr || entry.closedMs > 0;
    const QImage rawImage = entry.image;
    const bool needsEncode = entry.png.isEmpty() && !rawImage.isNull();
    const quint64 id = m_pinHistory.record(std::move(entry));
    if (id == 0)
        return 0;
    if (pin)
        pin->setHistoryId(id);
    if (needsEncode)
        encodeHistoryAsync(id, m_pinHistory.generationOf(id), rawImage);
    refreshPinHistoryWindow();
    return id;
}

void CaptureApp::encodeHistoryAsync(quint64 id, quint64 generation, QImage image)
{
    if (id == 0 || image.isNull())
        return;
    QPointer<CaptureApp> self(this);
    m_historyEncoder = std::jthread([before = std::move(m_historyEncoder), self, id, generation, image = std::move(image)]() mutable {
        if (before.joinable())
            before.join();
        QByteArray png;
        try {
            png = capture::PinHistory::encodePng(image);
        } catch (...) {
            return;
        }
        if (png.isEmpty())
            return;
        QMetaObject::invokeMethod(qApp, [self, id, generation, png = std::move(png)]() mutable {
            if (!self)
                return;
            self->m_pinHistory.setEncodedPng(id, generation, std::move(png));
            self->refreshPinHistoryWindow();
            self->m_idleTrim->poke();
        }, Qt::QueuedConnection);
    });
}

void CaptureApp::onPinClosing(capture::PinWindow* pin)
{
    if (pin) {
        if (auto it = m_pinTranslateCancels.find(pin); it != m_pinTranslateCancels.end()) {
            if (it->second)
                it->second->store(true, std::memory_order_release);
            m_pinTranslateCancels.erase(it);
        }
        m_pinTranslateTickets.erase(pin);
    }
    if (!pin || !m_pinHistory.enabled() || pin->skipHistoryOnClose())
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QByteArray packed = pin->packed();
    const QImage image = packed.isEmpty() ? pin->image() : QImage();
    if (packed.isEmpty() && image.isNull())
        return;
    const QPoint origin = pin->fullOrigin();
    const quint64 hid = pin->historyId();
    if (hid != 0 && m_pinHistory.find(hid)) {
        m_pinHistory.markClosed(hid, now, image, pin->project(), origin, pin->sourcePath());
        const quint64 gen = m_pinHistory.generationOf(hid);
        if (!packed.isEmpty())
            m_pinHistory.setEncodedPng(hid, gen, packed);
        else
            encodeHistoryAsync(hid, gen, image);
        return;
    }
    capture::PinHistoryEntry entry;
    entry.image = image;
    entry.png = packed;
    entry.project = pin->project();
    entry.origin = origin;
    entry.anchor = origin;
    entry.fitted = !pin->screenshot();
    entry.screenshot = pin->screenshot();
    entry.sourcePath = pin->sourcePath();
    entry.copiedText = pin->copiedText();
    entry.createdMs = now;
    entry.closedMs = now;
    recordPinHistory(std::move(entry), nullptr);
}

void CaptureApp::restorePinHistoryEntry(const capture::PinHistoryEntry& entry)
{
    const QImage image = capture::PinHistory::resolveImage(entry);
    if (image.isNull())
        return;
    capture::PinWindow* pin = entry.fitted
        ? pins().pinFitted(image, entry.origin, entry.anchor, entry.screenshot, entry.copiedText)
        : pins().pin(image, entry.origin, entry.screenshot, entry.project);
    if (!pin)
        return;
    pin->setHistoryId(entry.id);
    m_pinHistory.markPinned(entry.id);
    if (!entry.sourcePath.isEmpty())
        pin->setSourcePath(entry.sourcePath);
    refreshPinHistoryWindow();
}

void CaptureApp::pinNextFromHistory(bool clipboardEmpty)
{
    const auto isOpen = [this](quint64 id) { return m_pins && m_pins->hasHistoryPin(id); };
    if (const auto entry = m_pinHistory.nextToRestore(isOpen)) {
        restorePinHistoryEntry(*entry);
        return;
    }
    loadNextDiskHistory(clipboardEmpty);
}

void CaptureApp::loadNextDiskHistory(bool clipboardEmpty)
{
    if (m_historyLoading)
        return;
    QString folder;
    QString nextId;
    const QString pinSource = m_settings.options().pinSource;
    if (pinSource == u"pins"_s) {
        // On-disk CaptureHistory holds raw captures, not pins the user actually put on screen.
        if (m_pinHistory.pinCount() > 0)
            notify(tr("贴图"), tr("历史贴图已全部贴在屏幕上。"));
        else
            notify(tr("贴图"), tr("还没有可找回的历史贴图。请先贴一张图。"));
        return;
    }
    if (m_capture && m_pinHistory.count() < m_pinHistory.limit()) {
        folder = m_capture->historyFolder();
        for (const QString& id : m_capture->historyIds()) {
            if (!m_pinHistory.containsCaptureHistoryId(id) && !m_diskHistoryTried.contains(id)) {
                nextId = id;
                break;
            }
        }
    }
    if (nextId.isEmpty()) {
        if (m_pinHistory.count() > 0) {
            notify(tr("贴图"), tr("历史截图已全部贴在屏幕上。"));
        } else if (clipboardEmpty || !m_capture || !m_capture->hasLast()) {
            notify(tr("贴图"), pinSource == u"no_text"_s
                    ? tr("剪贴板里没有可用图片，也没有最近截图。请先复制图片，或截一张。")
                    : tr("剪贴板里没有可用图片或文字，也没有最近截图。请先复制，或截一张。"));
        } else {
            m_capture->pinLast();
        }
        return;
    }
    m_historyLoading = true;
    QPointer<CaptureApp> self(this);
    std::thread([self, folder, nextId, clipboardEmpty] {
        std::optional<capture::RenderedHistoryShot> rendered;
        try {
            if (const auto shot = capture::CaptureHistory::read(folder, nextId))
                rendered = capture::renderHistoryShot(*shot);
        } catch (...) {
        }
        QMetaObject::invokeMethod(qApp, [self, nextId, clipboardEmpty, rendered = std::move(rendered)]() mutable {
            if (!self)
                return;
            self->m_historyLoading = false;
            if (!rendered || rendered->image.isNull()) {
                self->m_diskHistoryTried.append(nextId);
                self->loadNextDiskHistory(clipboardEmpty);
                return;
            }
            capture::PinHistoryEntry entry;
            entry.image = std::move(rendered->image);
            entry.project = std::move(rendered->project);
            entry.origin = rendered->origin;
            entry.anchor = rendered->origin;
            entry.fitted = false;
            entry.screenshot = true;
            entry.captureHistoryId = nextId;
            bool ok = false;
            const qint64 ts = nextId.toLongLong(&ok);
            entry.createdMs = ok && ts > 0 ? ts : QDateTime::currentMSecsSinceEpoch();
            const quint64 id = self->recordPinHistory(entry, nullptr);
            if (const auto* stored = self->m_pinHistory.find(id))
                self->restorePinHistoryEntry(*stored);
            else
                self->m_diskHistoryTried.append(nextId);
        }, Qt::QueuedConnection);
    }).detach();
}

void CaptureApp::pinCurrentImage()
{
    if (m_pinPending || m_historyLoading)
        return;
    if (m_settings.options().pinSource == u"pins"_s) {
        if (!m_pinHistory.enabled()) {
            notify(tr("贴图"), tr("历史记录已关闭，无法找回历史贴图。请先在设置里开启历史记录。"));
            return;
        }
        pinNextFromHistory(false);
        return;
    }
    const DWORD currentSeq = ::GetClipboardSequenceNumber();
    if (m_pinHistory.enabled() && !m_hostClipboardWrite->writing.load() && currentSeq != 0
        && currentSeq == m_lastPinnedClipboardSeq) {
        // Clipboard has not changed since the last pin hotkey press: cycle through history (#446).
        pinNextFromHistory(false);
        return;
    }
    const auto placement = pinimage::cursorPlacement();
    if (!placement)
        return;
    const pinimage::LastCapture last {m_capture ? m_capture->lastClipboardId() : QString(),
        m_capture ? m_capture->lastClipboardSequence() : 0};
    m_pinPending = true;
    QPointer<CaptureApp> self(this);
    const QString dataDir = m_dataDir;
    const auto hostWrite = m_hostClipboardWrite;
    std::thread([self, last, placement = *placement, dataDir, hostWrite] {
        pinimage::ClipboardPicture picture;
        pinimage::Prepared prepared;
        QString source;
        try {
            // A copy Win顺 made is on the clipboard a moment after the copy
            // (its file, its encoding, its write): read it once it is there,
            // else what is read is the picture before it — or the capture,
            // and the pin goes to the capture instead.
            pinimage::awaitClipboardWrite([&hostWrite] { return hostWrite->writing.load(); });
            picture = pinimage::readClipboard(last);
            prepared = pinimage::prepare(std::move(picture.image), placement);
            if (!picture.sourcePath.isEmpty() && !picture.downscaled && capture::isWritableSourceFile(picture.sourcePath, dataDir))
                source = picture.sourcePath;
        } catch (...) {
            picture.status = pinimage::ClipboardStatus::Unreadable;
        }
        QMetaObject::invokeMethod(qApp,
            [self, last, status = picture.status, text = std::move(picture.text), seq = picture.clipboardSequence,
                source = std::move(source), prepared = std::move(prepared)]() mutable {
                if (!self)
                    return;
                self->m_pinPending = false;
                const QString pinSource = self->m_settings.options().pinSource;
                if (pinSource == u"pins"_s) {
                    self->pinCurrentImage(); // switched to closed pins only while reading the clipboard
                    return;
                }
                if (self->m_capture && self->m_capture->lastClipboardId() != last.id) {
                    self->pinCurrentImage(); // includes an own copy that arrived during this read
                    return;
                }
                using Status = pinimage::ClipboardStatus;
                if (status == Status::Text && pinSource == u"no_text"_s)
                    status = Status::Empty;
                switch (status) {
                case Status::Image:
                    if (prepared.image.isNull()) {
                        self->notify(tr("贴图"), tr("剪贴板里的图片读不出来，请重新复制。"));
                        break;
                    }
                    if (self->m_pinHistory.enabled()) {
                        if (const auto existing = self->m_pinHistory.findByClipboardSeq(seq);
                            existing && self->m_pins && self->m_pins->hasHistoryPin(*existing)) {
                            self->m_lastPinnedClipboardSeq = seq;
                            self->pinNextFromHistory(false);
                            break;
                        }
                    }
                    if (capture::PinWindow* pin = self->pins().pinFitted(prepared.image, prepared.origin, prepared.anchor, false)) {
                        if (!source.isEmpty())
                            pin->setSourcePath(source);
                        if (self->m_pinHistory.enabled()) {
                            capture::PinHistoryEntry entry;
                            entry.image = prepared.image;
                            entry.origin = prepared.origin;
                            entry.anchor = prepared.anchor;
                            entry.fitted = true;
                            entry.screenshot = false;
                            entry.sourcePath = source;
                            entry.clipboardSeq = seq;
                            self->recordPinHistory(std::move(entry), pin);
                            self->m_lastPinnedClipboardSeq = seq;
                        }
                    }
                    break;
                case Status::Text:
                    if (self->m_pinHistory.enabled()) {
                        if (const auto existing = self->m_pinHistory.findByClipboardSeq(seq);
                            existing && self->m_pins && self->m_pins->hasHistoryPin(*existing)) {
                            self->m_lastPinnedClipboardSeq = seq;
                            self->pinNextFromHistory(false);
                            break;
                        }
                    }
                    if (capture::PinWindow* pin = self->pinText(text)) {
                        if (self->m_pinHistory.enabled()) {
                            capture::PinHistoryEntry entry;
                            entry.image = pin->image();
                            entry.origin = pin->fullOrigin();
                            entry.anchor = pin->fullOrigin();
                            entry.fitted = true;
                            entry.screenshot = false;
                            entry.copiedText = text;
                            entry.clipboardSeq = seq;
                            self->recordPinHistory(std::move(entry), pin);
                            self->m_lastPinnedClipboardSeq = seq;
                        }
                    }
                    break;
                case Status::LastCapture:
                case Status::Empty:
                    if (self->m_pinHistory.enabled()) {
                        self->m_lastPinnedClipboardSeq = seq;
                        self->pinNextFromHistory(status == Status::Empty);
                    } else if (!self->m_capture || !self->m_capture->hasLast()) {
                        self->notify(tr("贴图"), pinSource == u"no_text"_s
                                ? tr("剪贴板里没有可用图片，也没有最近截图。请先复制图片，或截一张。")
                                : tr("剪贴板里没有可用图片或文字，也没有最近截图。请先复制，或截一张。"));
                    } else {
                        self->m_capture->pinLast();
                    }
                    break;
                case Status::Busy:
                    self->notify(tr("贴图"), tr("剪贴板正被别的程序占用，请再试一次。"));
                    break;
                case Status::Unreadable:
                    self->notify(tr("贴图"), tr("剪贴板里的图片读不出来，请重新复制。"));
                    break;
                }
            },
            Qt::QueuedConnection);
    }).detach();
}

void CaptureApp::showSettings()
{
    ensureUiFonts();
    if (!m_settingsWindow) {
        m_settingsFrame = std::make_unique<WindowFrame>(true); // its own title bar
        QQmlComponent component(&m_qml, u"WinShun"_s, u"CaptureSettingsWindow"_s);
        QObject* object = component.createWithInitialProperties({
            {u"editor"_s, QVariant::fromValue(&m_settings)},
            {u"frame"_s, QVariant::fromValue(m_settingsFrame.get())},
        });
        auto* window = qobject_cast<QQuickWindow*>(object);
        if (!window) {
            qWarning().noquote() << "Screen capture: no settings window:" << component.errorString();
            delete object;
            m_settingsFrame.reset();
            return;
        }
        prepareWindow(window, true, [this, window = QPointer<QQuickWindow>(window)] {
            if (!window || window->isVisible())
                return;
            QMetaObject::invokeMethod(window, "unloadTabs");
            // destroy() schedules deleteLater; collect JS wrappers & trim once the tabs are gone.
            QTimer::singleShot(1s, this, [this, window] {
                if (window && !window->isVisible())
                    window->releaseResources();
                reclaimMemory();
            });
        });
        m_settingsFrame->setWindow(window);
        m_settings.setWindow(window);
        window->installEventFilter(this);
        connect(window, &QWindow::activeChanged, this, [this] { // Win顺's own settings may have given it back meanwhile
            if (m_settingsWindow && m_settingsWindow->isActive())
                lookAtWinShiftS();
        });
        m_settingsSize = new SavedWindowSize(m_dataDir + u"/state.ini"_s, u"SettingsWindow"_s, window);
        m_settingsSize->setWindow(window);
        m_settingsWindow = window;
    }
    // Opened: on the screen under the mouse, at the size its user left it,
    // the last run too, as Win顺's own settings (GitHub #401). Up already:
    // only brought back if minimized.
    if (!m_settingsWindow->isVisible())
        m_settingsSize->placeOn();
    win::showInItsState(m_settingsWindow);
    applyHotkeys(); // what is said beside a shortcut is of now, Win+Shift+S's too (lookAtWinShiftS)
    m_settingsWindow->raise();
    win::bringToFront(m_settingsWindow);
    m_settingsWindow->requestActivate();
}

void CaptureApp::persistPinGroups()
{
    if (!m_pins)
        return;
    const QString serialized = m_pins->groups().serializeGroups();
    const QString active = m_pins->groups().activeStateToken();
    if (m_settings.options().pinGroups == serialized && m_settings.options().activePinGroup == active)
        return;
    m_persistingPinGroups = true;
    m_settings.update([&](CaptureOptions& next) {
        next.pinGroups = serialized;
        next.activePinGroup = active;
    });
    m_persistingPinGroups = false;
}

capture::PinGroupStore CaptureApp::effectivePinGroups() const
{
    if (m_pins)
        return m_pins->groups();
    capture::PinGroupStore store;
    store.loadGroups(m_settings.options().pinGroups);
    store.setActiveStateToken(m_settings.options().activePinGroup);
    return store;
}

void CaptureApp::cyclePinGroup()
{
    capture::PinManager& manager = pins();
    const std::optional<QString> next = manager.cycleGroup();
    if (!next) {
        notify(tr("贴图分组"), tr("还没有其他贴图分组，可在贴图右键菜单或截图设置里新建。"));
        return;
    }
    const QString name = manager.groups().nameOf(*next);
    const int n = manager.pinCountInGroup(*next);
    notify(tr("贴图分组"), n > 0 ? tr("已切换到「%1」（%2 张贴图）").arg(name).arg(n)
                                 : tr("已切换到「%1」（暂无贴图）").arg(name));
}

void CaptureApp::ensureGroupPrompt()
{
    ensureUiFonts();
    if (m_groupPromptWindow)
        return;
    m_groupPromptFrame = std::make_unique<WindowFrame>(false);
    QQmlComponent component(&m_qml, u"WinShun"_s, u"PinGroupPrompt"_s);
    QObject* created = component.createWithInitialProperties({{u"frame"_s, QVariant::fromValue(m_groupPromptFrame.get())}});
    m_groupPromptWindow = qobject_cast<QQuickWindow*>(created);
    if (!m_groupPromptWindow) {
        qWarning() << "PinGroupPrompt:" << component.errorString();
        delete created;
        m_groupPromptFrame.reset();
        return;
    }
    prepareWindow(m_groupPromptWindow, SystemTheme::backdropAvailable());
    m_groupPromptFrame->setWindow(m_groupPromptWindow);
    m_groupPromptFrame->setFixedSize(true);
    connect(m_groupPromptWindow, SIGNAL(submitted(QString)), this, SLOT(onGroupPromptSubmitted(QString)));
    connect(m_groupPromptWindow, SIGNAL(cancelled()), this, SLOT(onGroupPromptCancelled()));
}

void CaptureApp::promptNewPinGroup(capture::PinWindow* moveTarget)
{
    ensureGroupPrompt();
    if (!m_groupPromptWindow)
        return;
    m_groupPromptRenameId.clear();
    m_groupPromptMovePin = moveTarget;
    const QString heading = moveTarget ? tr("新建分组并移入贴图") : tr("新建贴图分组");
    const QString hint = moveTarget ? tr("为新分组命名，当前贴图将移入该分组")
                                    : tr("输入分组名称，用于按工作场景分组显示贴图");
    const QString initial = effectivePinGroups().suggestedNewName();
    QMetaObject::invokeMethod(m_groupPromptWindow, "openWith",
        Q_ARG(QString, heading), Q_ARG(QString, hint), Q_ARG(QString, initial), Q_ARG(QString, tr("创建")));
    win::bringToFront(m_groupPromptWindow);
}

void CaptureApp::promptRenamePinGroup(const QString& groupId)
{
    if (groupId.isEmpty())
        return;
    ensureGroupPrompt();
    if (!m_groupPromptWindow)
        return;
    m_groupPromptRenameId = groupId;
    m_groupPromptMovePin = nullptr;
    const QString current = effectivePinGroups().nameOf(groupId);
    QMetaObject::invokeMethod(m_groupPromptWindow, "openWith",
        Q_ARG(QString, tr("重命名贴图分组")), Q_ARG(QString, tr("输入新的分组名称")),
        Q_ARG(QString, current), Q_ARG(QString, tr("保存")));
    win::bringToFront(m_groupPromptWindow);
}

void CaptureApp::onGroupPromptSubmitted(const QString& name)
{
    if (!m_groupPromptWindow)
        return;
    QString error;
    if (!m_groupPromptRenameId.isEmpty()) {
        if (!pins().renameGroup(m_groupPromptRenameId, name, &error)) {
            m_groupPromptWindow->setProperty("errorText", error);
            return;
        }
        m_groupPromptRenameId.clear();
        m_groupPromptWindow->hide();
        return;
    }
    capture::PinWindow* target = (m_pins && m_pins->contains(m_groupPromptMovePin)) ? m_groupPromptMovePin : nullptr;
    const std::optional<capture::PinGroup> created = pins().createGroup(name, target, &error);
    if (!created) {
        m_groupPromptWindow->setProperty("errorText", error);
        return;
    }
    m_groupPromptMovePin = nullptr;
    m_groupPromptWindow->hide();
    if (!target) {
        pins().switchGroup(created->id);
        notify(tr("贴图分组"), tr("已新建并切换到分组「%1」").arg(created->name));
    }
}

void CaptureApp::onGroupPromptCancelled()
{
    m_groupPromptRenameId.clear();
    m_groupPromptMovePin = nullptr;
}

// The 截图 submenu of Win顺's tray menu, asked for as it opens (trayMenu);
// what is chosen comes back as menu {id}. Kept short (GitHub #645): what is
// used on its own stands here, the rest in submenus by what it is for — one
// level of them, as Win顺 takes two in all.
QJsonArray CaptureApp::trayMenu() const
{
    const CaptureOptions& o = m_settings.options();
    const QString key = !o.hotkey.isEmpty() ? o.hotkey : o.printScreen ? u"PrtScn"_s : QString();
    const int pinCount = m_pins ? m_pins->count() : 0;
    const capture::PinGroupStore groups = effectivePinGroups();
    const auto submenu = [](const QString& title, const QJsonArray& children) {
        return QJsonObject {{u"title"_s, title}, {u"children"_s, children}};
    };
    QJsonArray items;
    if (m_capture) {
        items.append(menuItem(u"capture"_s, withKey(tr("开始截图"), key)));
        items.append(submenu(tr("其他截图方式"),
            {menuItem(u"capturePin"_s, withKey(tr("截图并贴图"), o.pinCaptureHotkey)),
                menuItem(u"captureCopy"_s, withKey(tr("截图并复制"), o.copyCaptureHotkey)),
                menuItem(u"captureWindow"_s, tr("截当前窗口")), menuItem(u"captureScreen"_s, tr("截当前屏幕")),
                menuItem(u"long"_s, tr("长截图")), separator(), menuItem(u"delay3"_s, tr("3 秒后截图"), o.delay == 3),
                menuItem(u"delay5"_s, tr("5 秒后截图"), o.delay == 5), menuItem(u"delay10"_s, tr("10 秒后截图"), o.delay == 10)}));
        items.append(menuItem(u"record"_s, tr("录屏")));
        items.append(submenu(tr("识别和翻译"),
            {menuItem(u"ocr"_s, withKey(tr("识别屏幕文字"), o.ocrHotkey)),
                menuItem(u"ocrTable"_s, withKey(tr("识别屏幕表格"), o.ocrTableHotkey)),
                menuItem(u"translate"_s, withKey(tr("截图翻译"), o.translateHotkey))}));
    }
    QJsonArray pinChildren;
    if (m_capture) {
        pinChildren.append(menuItem(u"pinLast"_s, withKey(tr("贴到屏幕"), o.lastPinHotkey)));
        pinChildren.append(menuItem(u"pinHistory"_s, withKey(tr("历史贴图…"), o.pinHistoryHotkey)));
        if (o.line)
            pinChildren.append(menuItem(u"line"_s, tr("截图晾衣绳")));
        pinChildren.append(separator());
    }
    pinChildren.append(menuItem(u"hidePins"_s,
        withKey(m_pins && m_pins->noneInSight() ? tr("显示全部贴图") : tr("隐藏全部贴图"), o.pinsHotkey), false, pinCount > 0));
    if (const int away = m_pins && !m_pins->noneInSight() ? m_pins->putAwayCount() : 0; away > 0)
        pinChildren.append(menuItem(u"showPins"_s, tr("显示隐藏的贴图（%1）").arg(away)));
    pinChildren.append(menuItem(u"pinsTopmost"_s, tr("全部置顶"), m_pins && m_pins->allTopmost(), pinCount > 0));
    pinChildren.append(menuItem(u"clickThrough"_s, withKey(tr("取消所有贴图的穿透（单个：按住 Ctrl 点它）"), o.pinsRestoreHotkey),
        false, m_pins && m_pins->anyClickThrough()));
    pinChildren.append(menuItem(u"closePins"_s, tr("关闭全部贴图"), false, pinCount > 0));
    // The groups have a submenu of their own once there are any; until then,
    // only the way to make the first, among the pins' entries.
    if (!groups.hasCustomGroups()) {
        pinChildren.append(separator());
        pinChildren.append(menuItem(u"pinGroupNew"_s, tr("新建分组…")));
    }
    items.append(submenu(tr("贴图", "tray submenu"), pinChildren)); // "Pins": 贴图 elsewhere is the act
    if (groups.hasCustomGroups()) {
        QJsonArray groupChildren;
        for (const capture::PinGroup& g : groups.groups()) {
            const int n = m_pins ? m_pins->pinCountInGroup(g.id) : 0;
            const QString title = n > 0 ? tr("%1（%2）").arg(g.name).arg(n) : g.name;
            groupChildren.append(menuItem(u"pinGroup:"_s + g.id, title, !groups.showingAll() && groups.activeGroupId() == g.id));
        }
        const bool customActive = !groups.showingAll() && !groups.activeGroupId().isEmpty();
        groupChildren.append(separator());
        groupChildren.append(menuItem(u"pinGroup:*"_s, tr("显示全部分组（%1）").arg(pinCount), groups.showingAll()));
        groupChildren.append(separator());
        groupChildren.append(menuItem(u"pinGroupNew"_s, tr("新建分组…")));
        groupChildren.append(menuItem(u"pinGroupRename"_s, tr("重命名当前分组…"), false, customActive));
        groupChildren.append(menuItem(u"pinGroupDelete"_s, tr("删除当前分组"), false, customActive));
        const QString current = groups.showingAll() ? capture::PinGroupStore::allGroupsName() : groups.nameOf(groups.activeGroupId());
        items.append(submenu(withKey(tr("贴图分组（%1）").arg(current), o.pinGroupHotkey), groupChildren));
    }
    if (m_capture) {
        items.append(menuItem(u"present"_s, withKey(presenterOpen() ? tr("结束演示") : tr("演示 / 白板"), o.presentHotkey)));
        if (m_capture->hasDraft()) // there only while there is one to bring back
            items.append(menuItem(u"restoreDraft"_s, tr("找回刚放弃的标注")));
    }
    items.append(separator());
    items.append(menuItem(u"screenshotHistory"_s, tr("截图历史")));
    items.append(menuItem(u"openRecordingFolder"_s, tr("打开录屏文件夹")));
    items.append(menuItem(u"settings"_s, tr("截图设置…")));
    return items;
}

void CaptureApp::menuChosen(const QString& id)
{
    if (id == u"capture") {
        // Once the menu is gone from the screen: not in the picture.
        QTimer::singleShot(200ms, this, [this] {
            if (m_capture)
                m_capture->trigger();
        });
    } else if (id == u"capturePin") {
        QTimer::singleShot(200ms, this, [this] { startPinCapture(); }); // once the menu is gone from the screen
    } else if (id == u"captureCopy") {
        QTimer::singleShot(200ms, this, [this] { startCopyCapture(); });
    } else if (id == u"captureWindow" || id == u"captureScreen") {
        QTimer::singleShot(200ms, this, [this, window = id == u"captureWindow"] { startWholeCapture(window); });
    } else if (id == u"long" || id == u"record") {
        QTimer::singleShot(200ms, this, [this, record = id == u"record"] {
            if (m_capture)
                record ? m_capture->triggerRecord() : m_capture->triggerLong();
        });
    } else if (id == u"ocr") {
        QTimer::singleShot(200ms, this, [this] { startOcr(OcrMode::Read); }); // once the menu is gone from the screen
    } else if (id == u"ocrTable") {
        QTimer::singleShot(200ms, this, [this] { startOcr(OcrMode::ReadTable); });
    } else if (id == u"translate") {
        QTimer::singleShot(200ms, this, [this] { startOcr(OcrMode::Translate); });
    } else if (id == u"pinLast") {
        pinCurrentImage();
    } else if (id == u"pinHistory") {
        showPinHistory();
    } else if (id == u"screenshotHistory") {
        openScreenshotHistory();
    } else if (id == u"openRecordingFolder") {
        openRecordingFolder();
    } else if (id == u"line") {
        QTimer::singleShot(200ms, this, [this] { // once the menu is gone
            if (m_line)
                m_line->toggle();
        });
    } else if (id == u"present") {
        QTimer::singleShot(200ms, this, &CaptureApp::togglePresenter); // once the menu is gone
    } else if (id == u"restoreDraft" && m_capture) {
        m_capture->restoreDraft();
    } else if (id == u"pinGroupNew") {
        promptNewPinGroup();
    } else if (id == u"pinGroupRename") {
        const capture::PinGroupStore groups = effectivePinGroups();
        if (!groups.showingAll() && !groups.activeGroupId().isEmpty())
            promptRenamePinGroup(groups.activeGroupId());
    } else if (id == u"pinGroupDelete") {
        const capture::PinGroupStore groups = effectivePinGroups();
        if (!groups.showingAll() && !groups.activeGroupId().isEmpty()) {
            const QString removedName = groups.nameOf(groups.activeGroupId());
            if (pins().deleteGroup(groups.activeGroupId()))
                notify(tr("贴图分组"), tr("已删除分组「%1」，组内贴图已移回默认分组").arg(removedName));
        }
    } else if (id == u"pinGroup:*") {
        pins().showAllGroups();
    } else if (id.startsWith(u"pinGroup:")) {
        pins().switchGroup(id.mid(9));
    } else if (id == u"clickThrough" && m_pins) {
        m_pins->clearClickThrough();
    } else if (id == u"closePins" && m_pins) {
        m_pins->closeAll();
    } else if (id == u"hidePins" && m_pins) {
        m_pins->toggleAll();
    } else if (id == u"showPins" && m_pins) {
        m_pins->showPutAway();
    } else if (id == u"pinsTopmost" && m_pins) {
        m_pins->setAllTopmost(!m_pins->allTopmost());
    } else if (id == u"delay3" || id == u"delay5" || id == u"delay10") {
        const int seconds = id == u"delay3" ? 3 : id == u"delay5" ? 5 : 10;
        m_settings.setCaptureDelay(seconds); // remembered (Ctrl+Shift+D in the overlay uses it)
        // Once the menu is gone from the screen: the countdown is a window of ours.
        QTimer::singleShot(200ms, this, [this, seconds] {
            if (m_capture)
                m_capture->startDelayed(seconds);
        });
    } else if (id == u"settings") {
        showSettings();
    }
}

// ---- Win顺's side ---------------------------------------------------------------

void CaptureApp::copyImage(const QImage& image, const QByteArray& project, bool copy, bool screenshot, const QString& imageOrigin,
    const std::optional<QList<capture::RedactLine>>& read, bool quiet)
{
    if (image.isNull())
        return;
    // Read here already: the words go with the picture, in the lines the
    // reader itself would give, and Win顺 does not read it again.
    std::optional<QString> words;
    if (read) {
        QList<OcrPiece> pieces;
        pieces.reserve(read->size());
        for (const capture::RedactLine& line : *read)
            pieces.append(OcrPiece {.quad = line.quad, .text = line.text});
        words = ocrLines(pieces).join(u'\n');
    }
    const QString base = QDir(m_dataDir).filePath(u"out/%1-%2"_s.arg(::GetCurrentProcessId()).arg(m_nextOut++));
    QPointer<CaptureApp> self(this);
    std::thread([self, image, project, copy, screenshot, base, imageOrigin, words, quiet] {
        const QString file = base + u".wimg"_s;
        bool ok = false;
        QString projectFile;
        try {
            ok = capture::writeClipboardImageFile(file, image);
            if (ok && !project.isEmpty()) {
                projectFile = base + u".wsproj"_s;
                QFile out(projectFile);
                ok = out.open(QIODevice::WriteOnly) && out.write(project) == project.size();
            }
        } catch (...) {
            ok = false;
        }
        QMetaObject::invokeMethod(qApp, [self, image, copy, screenshot, file, projectFile, ok, imageOrigin, words, quiet] {
            if (!self) {
                QFile::remove(file);
                if (!projectFile.isEmpty())
                    QFile::remove(projectFile);
                return;
            }
            const auto fallback = [image, copy, file, projectFile, imageOrigin] {
                QFile::remove(file);
                if (!projectFile.isEmpty())
                    QFile::remove(projectFile);
                if (copy) {
                    auto* data = new QMimeData;
                    data->setImageData(image);
                    if (!imageOrigin.isEmpty())
                        data->setData(QString::fromLatin1(kImageOriginMime), imageOrigin.toUtf8() + '\0');
                    QGuiApplication::clipboard()->setMimeData(data);
                }
            };
            if (!ok) {
                qWarning() << "Screen capture: could not write the picture for Win顺" << file;
                fallback();
                if (self->m_idleTrim)
                    self->m_idleTrim->poke();
                return;
            }
            QJsonObject arguments {{u"file"_s, QDir::toNativeSeparators(file)}, {u"copy"_s, copy}, {u"screenshot"_s, screenshot}};
            if (quiet)
                arguments.insert(u"quiet"_s, true);
            if (!imageOrigin.isEmpty())
                arguments.insert(u"origin"_s, imageOrigin);
            if (!projectFile.isEmpty())
                arguments.insert(u"project"_s, QDir::toNativeSeparators(projectFile));
            if (words)
                arguments.insert(u"words"_s, *words);
            self->m_protocol.tool(u"clipboard_add_image"_s, arguments, [self, fallback](const QJsonValue&, const QString& error) {
                if (!error.isEmpty())
                    fallback();
                if (self && self->m_idleTrim)
                    self->m_idleTrim->poke();
            });
        }, Qt::QueuedConnection);
    }).detach();
}

void CaptureApp::copyText(const QString& text)
{
    if (text.isEmpty())
        return;
    m_protocol.tool(u"clipboard_copy"_s, {{u"text"_s, text}}, [text](const QJsonValue&, const QString& error) {
        if (!error.isEmpty())
            QGuiApplication::clipboard()->setText(text);
    });
}

bool CaptureApp::shutter()
{
    if (!m_settings.options().shutterSound)
        return false;
    playShutter();
    return true;
}

void CaptureApp::notify(const QString& title, const QString& text, const QString& folder, const QString& file, bool silent)
{
    QJsonObject params {{u"toast"_s, true}, {u"title"_s, title}, {u"text"_s, text}};
    if (silent)
        params.insert(u"silent"_s, true);
    // A click goes to one place, the first the host knows: reveal, else open.
    QJsonArray click;
    if (!file.isEmpty())
        click.append(QJsonObject {{u"type"_s, u"reveal"_s}, {u"path"_s, file}});
    if (!folder.isEmpty())
        click.append(QJsonObject {{u"type"_s, u"open"_s}, {u"path"_s, folder}});
    if (!click.isEmpty())
        params.insert(u"click"_s, click);
    m_protocol.notify(u"winshun/notify"_s, params);
}

void CaptureApp::searchText(const QString& text, bool web)
{
    if (text.trimmed().isEmpty())
        return;
    if (!web) {
        m_protocol.tool(u"show_launcher"_s, {{u"text"_s, text}});
        return;
    }
    const auto query = capture::CaptureOcr::webQuery(text);
    m_protocol.tool(u"web_search"_s, {{u"text"_s, query.text}, {u"truncated"_s, query.truncated}});
}

// ---- the message window -----------------------------------------------------------

LRESULT CALLBACK CaptureApp::windowProc(HWND hwnd, UINT message, WPARAM w, LPARAM l)
{
    auto* self = reinterpret_cast<CaptureApp*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && message == WM_HOTKEY) {
        const auto time = static_cast<std::uint32_t>(::GetMessageTime());
        self->hotkey(static_cast<int>(w), HotkeyTiming::local(time, ::GetTickCount64()));
        return 0;
    }
    return ::DefWindowProcW(hwnd, message, w, l);
}

void CaptureApp::hotkey(int id, HotkeyTiming timing, bool listened)
{
    if (listened && m_settings.recordingHotkey())
        return; // a key box is recording: what is pressed is its shortcut, not ours
    // 游戏和全屏程序里按截图快捷键 (GameGuard.h): at once, only pressed again
    // while the hint is up, or not at all. A press that does nothing on
    // purpose still leaves a trace, or "the key does nothing" has nothing to
    // tell it by.
    const auto heldInFullScreen = [this, id, listened] {
        const auto mode = static_cast<GuardedKeys>(m_settings.options().guardedKeys);
        if (!m_capture || m_capture->busy() || mode == GuardedKeys::Go) {
            m_keyAgain = {};
            return false;
        }
        const ForegroundFacts facts = foreground::facts();
        const KeyVerdict verdict = guardedKeyPress(mode, shortcutGuarded(facts), id,
            static_cast<qint64>(::GetTickCount64()), m_keyAgain);
        if (verdict == KeyVerdict::Go)
            return false; // its hint, if up, goes as the capture starts (callbacks.starting)
        const bool said = verdict == KeyVerdict::Hint && keyAgainHintShown(facts);
        if (said)
            showKeyAgainHint(id);
        else
            hideKeyAgainHint();
        diagnostics::record(u"capture-hotkey-held"_s, {{u"key"_s, id}, {u"program"_s, facts.program},
            {u"again"_s, verdict == KeyVerdict::Hint}, {u"said"_s, said}, {u"listened"_s, listened}});
        return true;
    };
    switch (id) {
    case CaptureKey:
    case PrintScreenKey:
        if (heldInFullScreen())
            break;
        if (m_capture)
            m_capture->trigger(timing);
        break;
    case OcrKey: // held back in full screen as the screenshot's
    case OcrTableKey:
    case TranslateKey:
    case PinCaptureKey:
    case CopyCaptureKey:
        if (heldInFullScreen())
            break;
        if (id == PinCaptureKey)
            startPinCapture(timing);
        else if (id == CopyCaptureKey)
            startCopyCapture(timing);
        else
            startOcr(id == TranslateKey ? OcrMode::Translate
                : id == OcrTableKey     ? OcrMode::ReadTable
                                        : OcrMode::Read, timing);
        break;
    case LastPinKey:
        // One key for both (#469): while capturing it pins the selection, in
        // the editing window in front the picture being edited (a global
        // hotkey takes the key before either window hears it); else the clipboard.
        if (m_capture && m_capture->pinByHotkey())
            break;
        if (m_editor && m_editor->isOpen() && m_editor->window() && m_editor->window()->isActive()) {
            m_editor->act(static_cast<int>(capture::CaptureSession::Action::Pin));
            break;
        }
        pinCurrentImage();
        break;
    case PresentKey: // never held back in full screen: a slide show is what it is for
        presenter().hotkey();
        break;
    case PinsKey:
        if (m_pins)
            m_pins->toggleAll();
        break;
    case PinsRestoreKey:
        if (m_pins)
            m_pins->clearClickThrough();
        break;
    case PinGroupKey:
        cyclePinGroup();
        break;
    case PinHistoryKey:
        showPinHistory();
        break;
    default:
        break;
    }
}

} // namespace ws::captureplugin

#include "moc_CaptureApp.cpp"
