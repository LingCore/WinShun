#include "Recorder.h"
#include "IdleGraphics.h"

#include "CaptureExclusion.h"
#include "Geometry.h"
#include "GifExport.h"
#include "KeyStream.h"
#include "PanelShadow.h"
#include "RecordingFolder.h"
#include "RecordingPointer.h"
#include "RecordingWorker.h"
#include "platform/Shell.h"
#include "platform/WindowEffects.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QGuiApplication>
#include <QLocale>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QScreen>
#include <QStandardPaths>

#include <algorithm>
#include <array>
#include <utility>

using namespace Qt::StringLiterals;

namespace ws::capture {

class Recorder::Border {
public:
    Border(const QRect& region, int edge) // `edge` pixels thick, outside the region
    {
        static const bool registered = [] {
            WNDCLASSW wc {};
            wc.hInstance = ::GetModuleHandleW(nullptr);
            wc.lpszClassName = L"WinShunRecordingEdge";
            wc.lpfnWndProc = [](HWND window, UINT message, WPARAM wp, LPARAM lp) -> LRESULT {
                if (message == WM_PAINT) {
                    PAINTSTRUCT paint {};
                    const HDC dc = ::BeginPaint(window, &paint);
                    ::SetDCBrushColor(dc, RGB(220, 55, 55));
                    ::FillRect(dc, &paint.rcPaint, static_cast<HBRUSH>(::GetStockObject(DC_BRUSH)));
                    ::EndPaint(window, &paint);
                    return 0;
                }
                return ::DefWindowProcW(window, message, wp, lp);
            };
            return ::RegisterClassW(&wc) != 0;
        }();
        if (!registered) return;
        const QRect outer = region.adjusted(-edge, -edge, edge, edge);
        const std::array<QRect, 4> strips {{
            QRect(outer.left(), outer.top(), outer.width(), edge),
            QRect(outer.left(), region.bottom() + 1, outer.width(), edge),
            QRect(outer.left(), region.top(), edge, region.height()),
            QRect(region.right() + 1, region.top(), edge, region.height())}};
        for (size_t i = 0; i < strips.size(); ++i) {
            const QRect& r = strips[i];
            m_windows[i] = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                L"WinShunRecordingEdge", L"", WS_POPUP, r.x(), r.y(), r.width(), r.height(),
                nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
            if (m_windows[i]) {
                ::ShowWindow(m_windows[i], SW_SHOWNOACTIVATE);
            }
        }
    }
    ~Border() { for (HWND window : m_windows) if (window) ::DestroyWindow(window); }
private:
    std::array<HWND, 4> m_windows {};
};

Recorder::Recorder(QQmlEngine* engine, Hooks hooks, QObject* parent)
    : QObject(parent), m_engine(engine), m_hooks(std::move(hooks))
{
    m_timer.setInterval(1000);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        if (--m_countdown <= 0) {
            m_timer.stop();
            begin();
        } else {
            emit changed();
        }
    });
}

Recorder::~Recorder()
{
    m_timer.stop();
    if (m_control) m_control->stop = true; // keep the recording when the feature is switched off
    if (m_worker.joinable()) m_worker.join();
    releaseClicks();
    releaseKeys();
    m_border.reset();
    delete m_panel.data();
}

bool Recorder::active() const
{
    return m_control || m_stage == Counting || (m_stage == Ready && m_panel && m_panel->isVisible());
}

HWND Recorder::panelHwnd() const
{
    return m_panel && m_panel->isVisible() ? reinterpret_cast<HWND>(m_panel->winId()) : nullptr;
}

QString Recorder::status() const
{
    switch (m_stage) {
    case Ready: return tr("准备录屏");
    case Counting: return tr("%1 秒后开始").arg(m_countdown);
    case Starting: return m_compatibilityFallback ? tr("正在切换到兼容编码…") : tr("正在准备录制…");
    case Recording: return tr("正在录制");
    case Paused: return tr("已暂停");
    case Saving:
        if (m_exporting)
            return m_progress.percent < 0 ? tr("正在生成 GIF…") : tr("正在生成 GIF… %1%").arg(m_progress.percent);
        return tr("正在完成保存…");
    case Done: return tr("录屏已保存");
    case Failed: return tr("录屏未完成");
    }
    return {};
}

QString Recorder::timeText() const
{
    const qint64 seconds = m_progress.elapsedMs / 1000;
    return u"%1:%2"_s.arg(seconds / 60, 2, 10, QChar(u'0')).arg(seconds % 60, 2, 10, QChar(u'0'));
}

QString Recorder::sizeText() const
{
    if (m_control && m_progress.bytes < 1024) return tr("编码中");
    return QLocale().formattedDataSize(m_progress.bytes);
}

QString Recorder::defaultFolder()
{
    return defaultRecordingFolder();
}

QString Recorder::folder() const
{
    return m_preferences.folder.isEmpty() ? defaultFolder() : m_preferences.folder;
}

QString Recorder::fileName() const { return QFileInfo(m_path).fileName(); }
Recorder::Encoding Recorder::encoding() const
{
    const QSize region = m_region.size();
    const size_t choice = size_t(quality());
    if (format() == Gif) {
        // 超清 keeps the region's size (gifSize's own limit), the others fit a longest side.
        static constexpr std::array rates {10, 15, 20, 20};
        static constexpr std::array edges {960, 1280, 1920, 4096};
        const QSize size = recording::gifSize(region, edges[choice]);
        // A GIF that keeps the region's size is made from a doubled video:
        // each of its pixels then has its own colour, as in an 超清 MP4. The
        // video is deleted afterwards, so it is as good as the encoder makes it.
        const int scale = size == region ? recording::sharpScale(region, rates[choice]) : 1;
        return {rates[choice], recording::kQualities.back(), scale, edges[choice], size};
    }
    const int scale = quality() == UltraQuality ? recording::sharpScale(region, frameRate()) : 1;
    return {frameRate(), recording::kQualities[choice], scale, 0, region * scale};
}

QString Recorder::dimensions() const
{
    const Encoding saved = encoding();
    return tr("%1 × %2 · %3 帧/秒").arg(saved.size.width()).arg(saved.size.height()).arg(saved.fps);
}

void Recorder::remember()
{
    if (m_hooks.remember) m_hooks.remember(m_preferences);
    emit changed();
}

void Recorder::setSystemAudio(bool on)
{
    if (m_stage != Ready || m_preferences.systemAudio == on) return;
    m_preferences.systemAudio = on;
    remember();
}

void Recorder::setMicrophone(bool on)
{
    if (m_stage != Ready || m_preferences.microphone == on) return;
    m_preferences.microphone = on;
    remember();
}

void Recorder::setQuality(Quality value)
{
    if (m_stage != Ready || value < SmallFile || value > UltraQuality || m_preferences.quality == value) return;
    m_preferences.quality = value;
    remember();
}

void Recorder::setFrameRate(int value)
{
    if (m_stage != Ready || (value != 15 && value != 30 && value != 60) || m_preferences.frameRate == value) return;
    m_preferences.frameRate = value;
    remember();
}

void Recorder::setFormat(Format value)
{
    if (m_stage != Ready || value < Mp4 || value > Gif || m_preferences.format == value) return;
    m_preferences.format = value;
    remember();
}

void Recorder::setCursor(bool on)
{
    if (m_stage != Ready || m_preferences.cursor == on) return;
    m_preferences.cursor = on;
    remember();
}

void Recorder::setCountdown(bool on)
{
    if (m_stage != Ready || m_preferences.countdown == on) return;
    m_preferences.countdown = on;
    remember();
}

void Recorder::setClickHighlights(bool on)
{
    if (m_stage != Ready || m_preferences.clickHighlights == on) return;
    m_preferences.clickHighlights = on;
    remember();
}

void Recorder::setCursorTrail(bool on)
{
    if (m_stage != Ready || m_preferences.cursorTrail == on) return;
    m_preferences.cursorTrail = on;
    remember();
}

void Recorder::setKeys(KeyDisplay value)
{
    if (m_stage != Ready || value < KeysOff || value > KeysAll || m_preferences.keys == value) return;
    m_preferences.keys = value;
    remember();
}

void Recorder::setMouseButtons(bool on)
{
    if (m_stage != Ready || m_preferences.mouseButtons == on) return;
    m_preferences.mouseButtons = on;
    remember();
}

void Recorder::setKeysPlace(KeyPlace value)
{
    if (m_stage != Ready || value < KeysBottomRight || value > KeysTopRight || m_preferences.keysPlace == value) return;
    m_preferences.keysPlace = value;
    remember();
}

// The hooks out at once: nothing pressed after the stop is looked at.
void Recorder::releaseKeys()
{
    m_keyHook.reset();
}

void Recorder::releaseClicks()
{
    if (std::exchange(m_clicksActive, false) && m_hooks.clicks) m_hooks.clicks({});
}

void Recorder::createPanel()
{
    if (m_panel) return;
    QQmlComponent component(m_engine, u"WinShun"_s, u"RecordingPanel"_s);
    QObject* object = component.createWithInitialProperties({{u"recorder"_s, QVariant::fromValue(this)}});
    m_panel = qobject_cast<QQuickWindow*>(object);
    if (!m_panel) {
        qWarning().noquote() << "Recording panel:" << component.errorString();
        delete object;
        return;
    }
    releaseIdleGraphics(m_panel, std::chrono::seconds(20), m_hooks.graphicsReleased);
    m_panel->create();
    win::styleFramelessWindow(m_panel, false);
    // Out of the frames only while it is in them: recording, over the region.
    for (auto changed : {&QWindow::xChanged, &QWindow::yChanged, &QWindow::widthChanged, &QWindow::heightChanged})
        connect(m_panel, changed, this, &Recorder::updatePanelExclusion);
    connect(m_panel, &QWindow::visibleChanged, this, &Recorder::updatePanelExclusion);
    connect(this, &Recorder::changed, this, &Recorder::updatePanelExclusion);
    connect(m_panel, &QWindow::widthChanged, this, &Recorder::keepPanelVisible, Qt::QueuedConnection);
    connect(m_panel, &QWindow::heightChanged, this, &Recorder::keepPanelVisible, Qt::QueuedConnection);
}

void Recorder::updatePanelExclusion()
{
    if (!m_panel) return;
    // Until the recording child has ended (completed, or the GIF export after
    // it): after 完成 it takes frames until it reads the stop, the panel
    // saying 保存中 meanwhile.
    const bool taking = m_control && !m_exporting;
    excludeFromCapture(reinterpret_cast<HWND>(m_panel->winId()), m_region, taking, m_panelShadow);
}

void Recorder::keepPanelVisible()
{
    if (!m_panel || !m_panel->isVisible()) return;
    const auto window = reinterpret_cast<HWND>(m_panel->winId());
    MONITORINFO monitor {sizeof monitor};
    RECT bounds {};
    if (!::GetMonitorInfoW(::MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)
        || !::GetWindowRect(window, &bounds)) return;
    const auto& work = monitor.rcWork;
    const LONG x = std::clamp(bounds.left, work.left, std::max(work.left, work.right - (bounds.right - bounds.left)));
    const LONG y = std::clamp(bounds.top, work.top, std::max(work.top, work.bottom - (bounds.bottom - bounds.top)));
    if (x != bounds.left || y != bounds.top)
        ::SetWindowPos(window, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void Recorder::prepare(const QRect& region, HMONITOR monitor, double dpr)
{
    if (active()) return;
    if (m_worker.joinable()) m_worker.join();
    m_region = region;
    m_selectedRegion = region;
    m_fullScreen = false;
    m_monitor = monitor;
    m_dpr = dpr;
    m_preferences = m_hooks.preferences ? m_hooks.preferences() : Preferences {};
    if (m_preferences.quality < SmallFile || m_preferences.quality > UltraQuality)
        m_preferences.quality = Standard;
    if (m_preferences.frameRate != 15 && m_preferences.frameRate != 60)
        m_preferences.frameRate = 30;
    if (m_preferences.format < Mp4 || m_preferences.format > Gif)
        m_preferences.format = Mp4;
    if (m_preferences.keys < KeysOff || m_preferences.keys > KeysAll)
        m_preferences.keys = KeysOff;
    if (m_preferences.keysPlace < KeysBottomRight || m_preferences.keysPlace > KeysTopRight)
        m_preferences.keysPlace = KeysBottomRight;
    m_exporting = false;
    m_discarded = false;
    m_compatibilityFallback = false;
    m_progress = {};
    m_path.clear();
    m_error.clear();
    m_advice.clear();
    m_stage = Ready;
    createPanel();
    if (!m_panel) return;
    m_panelShadow = panelShadowReach(m_panel);
    QScreen* target = nullptr;
    for (QScreen* screen : QGuiApplication::screens()) {
        const auto native = screen->nativeInterface<QNativeInterface::QWindowsScreen>();
        if (native && native->handle() == monitor) { target = screen; break; }
    }
    if (target) m_panel->setScreen(target);
    MONITORINFO info {sizeof info};
    if (::GetMonitorInfoW(monitor, &info)) {
        const QRect work(info.rcWork.left, info.rcWork.top, info.rcWork.right - info.rcWork.left, info.rcWork.bottom - info.rcWork.top);
        const QSize extent(qRound(m_panel->width() * dpr), qRound(m_panel->height() * dpr));
        const QPoint at = placeBeside(region, extent, work, qRound(12 * dpr));
        ::SetWindowPos(reinterpret_cast<HWND>(m_panel->winId()), HWND_TOPMOST, at.x(), at.y(), extent.width(), extent.height(), SWP_NOACTIVATE);
    }
    m_border = std::make_unique<Border>(region, selectionLine(dpr, m_lineWeight));
    emit changed();
    m_panel->show();
    m_panel->requestActivate();
}

void Recorder::setFullScreen(bool on)
{
    if (m_stage != Ready) return;
    MONITORINFO info {sizeof info};
    if (!::GetMonitorInfoW(m_monitor, &info)) {
        m_error = tr("录制屏幕不可用，请重新选择录屏区域。");
        emit changed();
        return;
    }
    const QRect screen(info.rcMonitor.left, info.rcMonitor.top,
        info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top);
    if (!on && !screen.contains(m_selectedRegion)) {
        m_error = tr("屏幕布局已改变，请重新选择录屏区域。");
        emit changed();
        return;
    }
    m_region = on ? screen : m_selectedRegion;
    m_fullScreen = on;
    m_error.clear();
    m_border = std::make_unique<Border>(m_region, selectionLine(m_dpr, m_lineWeight));
    emit changed();
}

void Recorder::start()
{
    if (m_stage != Ready) return;
    if (!QDir::isAbsolutePath(folder())) {
        m_error = tr("请选择完整的录屏保存文件夹路径。");
        emit changed();
        return;
    }
    if (!QDir().mkpath(folder())) {
        m_error = tr("无法写入 %1，请选择其他保存文件夹。").arg(folder());
        emit changed();
        return;
    }
    m_error.clear();
    if (m_hooks.starting) m_hooks.starting();
    if (!countdown()) { begin(); return; }
    m_countdown = 3;
    m_stage = Counting;
    m_timer.start();
    emit changed();
}

void Recorder::skipCountdown()
{
    if (m_stage != Counting) return;
    m_timer.stop();
    begin();
}

void Recorder::begin()
{
    recording::Options options;
    options.region = m_region;
    const bool gif = format() == Gif;
    const Encoding saved = encoding();
    options.fps = saved.fps;
    options.quality = saved.quality;
    options.scale = saved.scale;
    options.cursor = cursor();
    options.systemAudio = !gif && systemAudio();
    options.microphone = !gif && microphone();
    options.clickHighlights = clickHighlights();
    options.cursorTrail = cursor() && cursorTrail();
    options.pointerScale = m_dpr;
    if (options.clickHighlights) {
        options.clickInput = std::make_shared<recording::ClickStream>(m_region, m_panel ? quintptr(m_panel->winId()) : 0);
        if (!m_hooks.clicks || !m_hooks.clicks(options.clickInput)) {
            if (m_hooks.clicks) m_hooks.clicks({});
            recording::Result failure;
            failure.error = tr("无法启用点击高亮，请关闭该选项后重试。");
            completed(failure);
            return;
        }
        m_clicksActive = true;
    }
    const auto keyMode = static_cast<keycaps::Mode>(keys());
    if (keyMode != keycaps::Mode::Off || mouseButtons()) {
        // GitHub #98: the keys and buttons pressed, drawn into the frames.
        options.keys.mode = keyMode;
        options.keys.mouse = mouseButtons();
        options.keys.place = static_cast<keycaps::Place>(keysPlace());
        options.keys.words = {tr("空格"), tr("左键"), tr("右键"), tr("中键"), tr("后退键"), tr("前进键")};
        if (m_hooks.ownKeys) options.keys.own = m_hooks.ownKeys();
        options.keys.doubleTap = qint64(std::clamp<UINT>(::GetDoubleClickTime(), 400, 900)) * 10'000;
        options.keyFont = QGuiApplication::font();
        // A GIF is scaled down: its keycaps are drawn larger to stay legible.
        if (gif)
            options.outputScale = std::min(1.0, double(saved.size.width()) / m_region.width());
        options.keyInput = std::make_shared<recording::KeyStream>();
        m_keyHook = std::make_unique<recording::KeyHook>(recording::KeyHook::Setup {
            keyMode, m_region, m_panel ? quintptr(m_panel->winId()) : 0, options.keyInput});
        if (m_keyHook->failed()) {
            releaseKeys();
            recording::Result failure;
            failure.error = keyMode != keycaps::Mode::Off ? tr("无法显示按键，请选“不显示按键”后重试。")
                                                          : tr("无法显示鼠标按键，请关闭该选项后重试。");
            completed(failure);
            return;
        }
    }
    const QString base = u"WinShun_%1"_s.arg(QDateTime::currentDateTime().toString(u"yyyyMMdd_HHmmss_zzz"_s));
    QString name = base + u".mp4"_s;
    for (int i = 2; QFileInfo::exists(QDir(folder()).filePath(name))
            || (gif && QFileInfo::exists(QDir(folder()).filePath(QFileInfo(name).completeBaseName() + u".gif"_s))); ++i)
        name = base + u"_%1.mp4"_s.arg(i);
    options.path = QDir(folder()).filePath(name);
    const recording::GifOptions gifOptions {QDir(folder()).filePath(QFileInfo(name).completeBaseName() + u".gif"_s),
        options.fps, saved.gifEdge};
    m_control = std::make_unique<recording::Control>();
    m_stage = Starting;
    emit changed();
    m_worker = std::jthread([this, options, gif, gifOptions, control = m_control.get()] {
        const auto update = [this](const recording::Progress& progress) {
            QMetaObject::invokeMethod(this, [this, progress] {
                if (!m_control) return;
                const qint64 capturedMs = m_progress.elapsedMs;
                m_progress = progress;
                if (m_exporting) m_progress.elapsedMs = capturedMs;
                if (progress.stage == u"software fallback" && m_stage != Saving) {
                    m_compatibilityFallback = true;
                    m_stage = Starting;
                }
                if (m_stage == Starting && progress.frames) m_stage = Recording;
                emit changed();
            }, Qt::QueuedConnection);
        };
        const recording::WorkerProgram worker {QCoreApplication::applicationFilePath(),
            {u"--app-dir"_s, qEnvironmentVariable("WS_APP_DIR", QCoreApplication::applicationDirPath())}};
        auto result = recording::recordIsolated(worker, options, *control, update);
        // Fewer frames than the time at this rate holds: the computer did not
        // keep up (a GIF's few frames a second are not looked at).
        const Outcome outcome {gif ? 1 : options.scale, gif ? 0 : recording::fallenShortFps(result.frames, result.elapsedMs, options.fps)};
        if (gif && !control->discard && result.error.isEmpty() && !result.path.isEmpty()) {
            QMetaObject::invokeMethod(this, [this, elapsedMs = result.elapsedMs] {
                m_exporting = true;
                m_stage = Saving;
                m_progress.elapsedMs = elapsedMs;
                m_border.reset();
                releaseClicks();
                releaseKeys();
                emit changed();
            }, Qt::QueuedConnection);
            recording::GifOptions sized = gifOptions;
            sized.sourceScale = result.scale; // 2 only where the encoder took the doubled size
            auto exported = recording::exportGifIsolated(worker, result.path, sized, *control, update);
            if (control->discard) {
                QFile::remove(result.path);
                result = {};
            } else if (!exported.path.isEmpty() && exported.error.isEmpty()) {
                QFile::remove(result.path); // this worker created the intermediate video
                result = std::move(exported);
            } else {
                result.error = tr("%1\n已保留原始视频：%2").arg(exported.error, QDir::toNativeSeparators(result.path));
            }
        } else if (control->discard && !result.path.isEmpty()) {
            QFile::remove(result.path);
            result = {};
        }
        QMetaObject::invokeMethod(this, [this, result, outcome] { completed(result, outcome); }, Qt::QueuedConnection);
    });
}

void Recorder::pause()
{
    if (!m_control || (m_stage != Recording && m_stage != Paused)) return;
    m_stage = m_stage == Recording ? Paused : Recording;
    m_control->paused = m_stage == Paused;
    if (m_keyHook) m_keyHook->setPaused(m_stage == Paused); // out while paused: nothing typed then is looked at
    emit changed();
}

void Recorder::finish()
{
    if (m_control) {
        m_control->stop = true;
        releaseKeys();
        m_stage = Saving;
        emit changed();
    } else {
        close();
    }
}

void Recorder::discard()
{
    if (m_control) {
        m_discarded = true;
        m_control->discard = true;
        m_control->stop = true;
        releaseKeys();
        releaseClicks();
        m_stage = Saving;
        emit changed();
    } else {
        close();
    }
}

void Recorder::completed(const recording::Result& result, Outcome outcome)
{
    if (m_worker.joinable()) m_worker.join();
    releaseClicks(); // detach before a changed handler can begin the next take
    releaseKeys();
    m_control.reset();
    const bool discarded = std::exchange(m_discarded, false);
    m_progress = result;
    m_path = result.path;
    m_error = result.error;
    // Never silently less than what was chosen: said here, and in the log
    // (RecordingWorker) with what refused.
    const bool softwareUsed = recording::isConfirmedSoftwareEncoder(result) || m_compatibilityFallback;
    QStringList advice;
    if (outcome.askedScale == 2 && result.scale == 1 && result.frames)
        advice += tr("这台电脑录不了 2 倍尺寸，这一段按原尺寸保存。");
    if (outcome.achievedFps && result.scale == 2) {
        advice += softwareUsed
            ? tr("这台电脑没跟上 %1 帧/秒，实际约 %2 帧/秒（本次使用软件编码）。下次可以把画质换成“高清”，或选低一档的帧率。").arg(frameRate()).arg(outcome.achievedFps)
            : tr("这台电脑没跟上 %1 帧/秒，实际约 %2 帧/秒。下次可以把画质换成“高清”，或选低一档的帧率。").arg(frameRate()).arg(outcome.achievedFps);
    } else if (outcome.achievedFps) {
        advice += softwareUsed
            ? tr("这台电脑没跟上 %1 帧/秒，实际约 %2 帧/秒（本次使用软件编码）。下次可以选低一档的帧率，或检查显卡驱动后重试。").arg(frameRate()).arg(outcome.achievedFps)
            : tr("这台电脑没跟上 %1 帧/秒，实际约 %2 帧/秒。下次可以选低一档的帧率。").arg(frameRate()).arg(outcome.achievedFps);
    }
    m_advice = advice.join(u'\n');
    m_stage = result.error.isEmpty() && !result.path.isEmpty() ? Done : Failed;
    if (discarded || (!result.frames && result.error.isEmpty())) {
        close();
        if (m_hooks.finished) m_hooks.finished();
        return;
    }
    m_border.reset();
    emit changed();
    if (m_panel) m_panel->requestActivate();
    if (m_hooks.finished) m_hooks.finished();
}

void Recorder::close()
{
    if (m_control) { finish(); return; }
    m_timer.stop();
    m_border.reset();
    m_stage = Ready;
    if (m_panel) m_panel->hide(); // releaseIdleGraphics handles the idle interval
    emit changed();
}

void Recorder::chooseFolder()
{
    if (m_stage != Ready) return;
    // Opens where the recordings go now (a folder not made yet: where the dialog was last).
    const QString picked = shell::pickFolder(m_panel ? reinterpret_cast<HWND>(m_panel->winId()) : nullptr, tr("选择录屏保存文件夹"), folder());
    if (!picked.isEmpty()) { m_preferences.folder = picked; m_error.clear(); remember(); }
}

void Recorder::play() { if (!m_path.isEmpty()) shell::open(m_path); }
void Recorder::copy() { if (!m_path.isEmpty()) shell::copyFiles({m_path}); }
void Recorder::reveal() { if (!m_path.isEmpty()) shell::reveal(m_path); }
void Recorder::again()
{
    if (m_stage != Done && m_stage != Failed) return;
    const bool fullScreen = m_fullScreen;
    prepare(m_selectedRegion, m_monitor, m_dpr);
    if (fullScreen) setFullScreen(true);
}

} // namespace ws::capture

#include "moc_Recorder.cpp"
