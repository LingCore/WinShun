// --preview-results' checks of the drop pie.
#include "Preview.h"
#include "PreviewParts.h"
#include "NavigationProbe.h"
#include "ForegroundUseProbe.h"
#include "IdleOpenProbe.h"
#include "platform/AllocationTrace.h"
#include "platform/IniStore.h"
#include "ContentPaneProbe.h"
#include "BackupFiles.h"
#include "BackupSecrets.h"
#include "App.h"
#include "Clipboard.h"
#include "platform/WindowSearch.h"
#include "FilePreview.h"
#include "Settings.h"
#include "SettingsCommand.h"
#include "SettingsSyncFiles.h"
#include "DropPieHelper.h"
#include "DropPie.h"
#include "Secrets.h"
#include "platform/Integrity.h"
#include "platform/SiteIcons.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/DragOut.h"
#include "platform/Shell.h"
#include "platform/OcrFiles.h"
#include "platform/OcrPackage.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QScreen>
#include <QSaveFile>
#include <QTemporaryDir>

#include <windows.h>
#include <dbt.h>
#include <winioctl.h>
#include <ncrypt.h>
#include <ole2.h>
#include <shellapi.h>
#include <exdisp.h>
#include <uiautomation.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>

// Half the time this file takes to compile went into optimizing it, after every edit. On again at the
// end, where the templates it shares with the rest of the program are made.
#pragma optimize("", off)

using namespace Qt::StringLiterals;

namespace ws::preview {

int checkDropPieHit(const QDir& output, const QStringList& args)
{
    const QString renderer = valueAfter(args, u"--renderer", u"d3d11"_s);
    QQuickWindow::setGraphicsApi(renderer == u"software" ? QSGRendererInterface::Software : QSGRendererInterface::Direct3D11);
    QQuickWindow::setTextRenderType(QQuickWindow::NativeTextRendering);
    QTemporaryDir temporary;
    QQmlEngine engine;
    Favorites favorites(temporary.filePath(u"pie-favorites.json"_s));
    for (const QString& name : {u"项目资料"_s, u"年度报告"_s, u"设计素材"_s, u"客户合同"_s, u"归档备份"_s}) {
        const QString folder = temporary.filePath(name);
        QDir().mkpath(folder);
        favorites.add({Favorite::Kind::Folder, QDir::toNativeSeparators(folder), name});
    }
    piedrop::FileOperations operations;
    DropPie pie(&favorites, nullptr, &operations, {});
    QQmlComponent component(&engine, u"WinShun"_s, u"DropPieWindow"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"dropPie"_s, QVariant::fromValue(&pie)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) {
        qWarning().noquote() << u"drop pie hit: no window: "_s + component.errorString();
        return 4;
    }
    pie.setWindow(window);
    QElapsedTimer waiting;
    waiting.start();
    while (pie.sectors().size() < 5 && waiting.elapsed() < 5000)
        pump(20);
    QScreen* primary = QGuiApplication::primaryScreen();
    const qreal scale = primary->devicePixelRatio();
    const QPoint middle = primary->geometry().center();
    // The window takes real drops while it is up, into folders that go with
    // this run: never shown while a button is held (a drag of the user's
    // could be under way).
    for (const int button : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON}) {
        if (::GetAsyncKeyState(button) & 0x8000) {
            qWarning("drop pie hit: a mouse button is held; not shown");
            return 5;
        }
    }
    const POINT at {LONG(std::lround(middle.x() * scale)), LONG(std::lround(middle.y() * scale))};
    // --unrevealed: the window as a summons leaves it until a drag comes
    // over it, shown with nothing of it drawn yet (DropPieWindow's reveal at
    // 0). Not through the summons itself: that waits for the drag where the
    // pointer is, and hides the window 150 ms on when the pointer has moved
    // (a person at the PC: the measure was of a hidden window, twice). Put
    // at the middle of the screen as it would lie there, and shown; the
    // pointer is not asked about, nor touched.
    const bool unrevealed = args.contains(u"--unrevealed"_s);
    if (unrevealed) {
        // Never opened, the pie is not revealed and takes no drop
        // (DropPie::dragEnter). About the size it has revealed.
        const QSize size(360, 240);
        window->setGeometry(QRect(middle - QPoint(size.width() / 2, size.height() / 2), size));
    } else {
        pie.preview(at, -1);
    }
    window->show();
    window->raise();
    pump(600); // its reveal if any, and the frame that carries it
    const bool shownStill = window->isVisible(); // hidden meanwhile, the answer would be about nothing
    const auto hwnd = reinterpret_cast<HWND>(window->winId());
    RECT rect {};
    ::GetWindowRect(hwnd, &rect);
    const auto ours = [hwnd](POINT pt) {
        const HWND under = ::WindowFromPoint(pt);
        return under && ::GetAncestor(under, GA_ROOT) == hwnd;
    };
    int points = 0;
    int hits = 0;
    for (LONG y = rect.top + 3; y < rect.bottom; y += 6) {
        for (LONG x = rect.left + 3; x < rect.right; x += 6) {
            ++points;
            hits += ours({x, y}) ? 1 : 0;
        }
    }
    // Unrevealed, it has no middle laid out (and nothing drawn to tell one
    // point from another): the middle of its rectangle.
    const POINT centre = unrevealed ? POINT {(rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2}
        : POINT {rect.left + LONG(std::lround(pie.centre().x() * scale)), rect.top + LONG(std::lround(pie.centre().y() * scale))};
    const POINT besideHub {centre.x + LONG(std::lround((pie.hubRadius() + 6) * scale)), centre.y};
    // What the window draws with, as it says itself: asked for is not had.
    const QSGRendererInterface* drawing = window->rendererInterface();
    const auto api = drawing ? drawing->graphicsApi() : QSGRendererInterface::Unknown;
    const QJsonObject report {
        {u"renderer"_s, renderer},
        {u"renderer_in_use"_s, api == QSGRendererInterface::Software ? u"software"_s
                               : api == QSGRendererInterface::Direct3D11 ? u"d3d11"_s : u"other (%1)"_s.arg(int(api))},
        {u"layered"_s, bool(::GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_LAYERED)},
        {u"state"_s, unrevealed ? u"unrevealed"_s : u"revealed"_s},
        {u"revealed"_s, pie.revealed()},
        {u"visible_when_measured"_s, shownStill && window->isVisible()},
        {u"window"_s, QJsonArray {int(rect.left), int(rect.top), int(rect.right - rect.left), int(rect.bottom - rect.top)}},
        {u"scale"_s, scale},
        {u"sectors"_s, int(pie.sectors().size())},
        {u"points"_s, points},
        {u"points_ours"_s, hits},
        {u"centre_ours"_s, ours(centre)},
        {u"beside_hub_ours"_s, ours(besideHub)},
    };
    window->hide();
    // All of it its own, in the state asked for and seen until measured, by
    // the renderer asked for: anything less and a drag may miss it. A
    // window of another program above it there fails this too (run again).
    const bool measured = report.value(u"visible_when_measured"_s).toBool() && pie.sectors().size() >= 5
        && report.value(u"renderer_in_use"_s).toString() == renderer && report.value(u"revealed"_s).toBool() != unrevealed;
    const bool passed = measured && hits == points && points > 0 && report.value(u"centre_ours"_s).toBool();
    QJsonObject written = report;
    written.insert(u"measured"_s, measured);
    written.insert(u"passed"_s, passed);
    QFile file(output.filePath(u"drop-pie-hit.json"_s));
    if (file.open(QIODevice::WriteOnly))
        file.write(QJsonDocument(written).toJson());
    say(u"drop pie hit (%1): layered %2, %3 of %4 points its own, centre %5, beside the hub %6"_s.arg(renderer)
            .arg(report.value(u"layered"_s).toBool() ? u"yes"_s : u"no"_s).arg(hits).arg(points)
            // From the report: asked again here, the window hidden by now, every point is another's.
            .arg(report.value(u"centre_ours"_s).toBool() ? u"yes"_s : u"no"_s,
                report.value(u"beside_hub_ours"_s).toBool() ? u"yes"_s : u"no"_s));
    say(!measured ? u"drop pie hit: NOT MEASURED (hidden meanwhile, not the state or the renderer asked for)"_s
            : passed ? u"drop pie hit: passed"_s : u"drop pie hit: FAILED"_s);
    return passed ? 0 : measured ? 4 : 6;
}

void checkDropPieHelper(const QDir& output)
{
    // Elevated, the helper gets the desktop user's environment, not this run's
    // PATH to Qt: from a build folder it cannot even load.
    if (integrity::processElevated()) {
        say(u"drop pie: skipped, elevated (run it with normal rights)"_s);
        return;
    }
    QTemporaryDir profile;
    Favorites favorites(profile.filePath(u"favorites.json"_s));
    favorites.load();
    for (int i = 0; i < 2; ++i) {
        const QString folder = profile.filePath(u"folder-%1"_s.arg(i));
        QDir().mkpath(folder);
        favorites.add({Favorite::Kind::Folder, folder, u"Folder %1"_s.arg(i)});
    }
    QStringList notices;
    std::function<void()> clickRetry; // the last notification's 重试
    // Each helper started says it runs (GitHub #150): its lines reach this
    // process's log, one warning each, counted below.
    const int before = g_warnings;
    qputenv("WINSHUN_LOG_INFO", "1");
    auto helper = std::make_unique<DropPieHelper>(&favorites,
        [&](const QString& title, const QString& text, std::function<void()> retry) {
            notices.push_back(title + u": "_s + text);
            clickRetry = std::move(retry);
        });
    Settings settings = Settings::defaults();
    helper->update(settings);
    const auto waitFor = [&](const std::function<bool(const QJsonObject&)>& wanted, int ms = 6000) {
        QElapsedTimer waiting;
        waiting.start();
        while (waiting.elapsed() < ms) {
            const auto state = helper->state();
            if (state.value(u"ready"_s).toBool() && wanted(state)) return true;
            pump(20);
        }
        return false;
    };
    const auto folders = [](int count) { return [count](const QJsonObject& state) { return state.value(u"folders"_s).toInt() == count; }; };
    bool passed = waitFor(folders(2));
    QJsonObject state = helper->state();
    passed = passed && !state.value(u"elevated"_s).toBool(true);
    const QString folder = profile.filePath(u"third-folder"_s);
    QDir().mkpath(folder);
    favorites.add({Favorite::Kind::Folder, folder, u"Third folder"_s});
    const bool updatedFavorites = waitFor(folders(3));
    // The appearance reaches it too (its ini where Settings::useProfile has it).
    settings.uiSize = u"compact"_s;
    settings.theme = u"dark"_s;
    helper->update(settings);
    const bool updatedAppearance = waitFor([](const QJsonObject& state) {
        return state.value(u"folders"_s).toInt() == 3 && state.value(u"theme"_s).toString() == u"dark";
    });
    // 收藏 let go on in the helper's pie (GitHub #505): its request, as the
    // helper writes it, becomes a favorite here, and the file favorite is in
    // the helper's snapshot (to tell what is there already) though no chip.
    const QString file = QDir::toNativeSeparators(profile.filePath(u"report.txt"_s));
    {
        FavoriteRequest request;
        request.add = {favoriteForPath(file, false)};
        QSaveFile asked(helper->profilePath() + u"/favorite-request.json"_s); // whole, as the helper's
        if (asked.open(QIODevice::WriteOnly) && asked.write(writeFavoriteRequest(request)) > 0 && !asked.commit())
            say(u"drop pie: the request not written"_s);
    }
    QElapsedTimer relaying;
    relaying.start();
    while (!favorites.contains(file) && relaying.elapsed() < 3000)
        pump(20);
    const auto snapshotted = [&]() -> std::optional<FavoritesFile> {
        QFile snapshot(helper->profilePath() + u"/favorites.json"_s); // closed at once: the folder goes at the end
        return snapshot.open(QIODevice::ReadOnly) ? readFavoritesFile(snapshot.readAll()) : std::nullopt;
    }();
    const bool relayedFavorite = favorites.contains(file) && snapshotted
        && indexOfFavorite(snapshotted->favorites, file) >= 0
        && waitFor(folders(3)) && !QFile::exists(helper->profilePath() + u"/favorite-request.json"_s);
    // 对选中的文件弹出 while Win顺 runs as administrator: the files are read
    // there and handed to the helper's pie (GitHub #687); again, it goes.
    POINT at {};
    ::GetPhysicalCursorPos(&at);
    QFile picked(file);
    const bool written = picked.open(QIODevice::WriteOnly) && picked.write("x") == 1;
    picked.close();
    pump(600); // the lines so far relayed
    const int linesBefore = helper->state().value(u"relayed_lines"_s).toInt();
    const bool opened = helper->pick(at, {file.toStdWString()})
        && waitFor([](const QJsonObject& state) { return state.value(u"picking"_s).toBool(); }) && helper->picking();
    const bool closed = helper->pick(at, {}) && waitFor([](const QJsonObject& state) { return !state.value(u"picking"_s).toBool(); });
    pump(600);
    const int pickLines = helper->state().value(u"relayed_lines"_s).toInt() - linesBefore; // what its pie said
    say(u"drop pie: the helper's pie for files picked: opened %1, closed %2"_s.arg(written && opened).arg(closed));
    passed = passed && written && opened && closed;
    // Ended from outside (or crashed): started again by itself (GitHub #172).
    // Its two log lines (the exit, then running again) are expected here.
    const qint64 first = helper->state().value(u"pid"_s).toInteger();
    QElapsedTimer restarting;
    restarting.start();
    if (win32::UniqueHandle killed(::OpenProcess(PROCESS_TERMINATE, FALSE, DWORD(first))); killed.valid())
        ::TerminateProcess(killed.get(), 1);
    const bool restarted = waitFor([first](const QJsonObject& state) {
        return state.value(u"pid"_s).toInteger() != first && state.value(u"folders"_s).toInt() == 3;
    }, 12000); // a second after it ended, then a start as slow as the first may be
    const qint64 restartMs = restarting.elapsed();
    // Ended twice more, the third time in a row: told, with 重试 to click.
    // The notification outlives the helper (turned off, Win顺 no longer
    // elevated): clicked then, it does nothing. Three more log lines. Told
    // only with the desktop shell up a minute: not checked right after it started.
    const bool noticeChecked = [] {
        DWORD pid = 0;
        ::GetWindowThreadProcessId(::GetShellWindow(), &pid);
        const win32::UniqueHandle shell(pid ? ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr);
        FILETIME created {}, exited {}, kernel {}, user {}, now {};
        if (!shell.valid() || !::GetProcessTimes(shell.get(), &created, &exited, &kernel, &user))
            return false;
        ::GetSystemTimeAsFileTime(&now);
        const auto ticks = [](const FILETIME& time) { return (quint64(time.dwHighDateTime) << 32) | time.dwLowDateTime; };
        return ticks(now) - ticks(created) > 65 * 10'000'000ull; // 100 ns ticks
    }();
    bool toldOnce = true;
    for (int failures = 2; failures <= 3; ++failures) {
        const qint64 pid = helper->state().value(u"pid"_s).toInteger();
        if (win32::UniqueHandle killed(::OpenProcess(PROCESS_TERMINATE, FALSE, DWORD(pid))); killed.valid())
            ::TerminateProcess(killed.get(), 1);
        toldOnce = waitFor([pid](const QJsonObject& state) {
            return state.value(u"pid"_s).toInteger() != pid && state.value(u"folders"_s).toInt() == 3;
        }, 15000) && toldOnce && (!noticeChecked || notices.size() == failures - 2);
    }
    toldOnce = toldOnce && (!noticeChecked || (notices.size() == 1 && clickRetry));
    // Four started (the first, again after each of three ends): four lines,
    // the last one's a poll after it was ready.
    pump(600);
    state = helper->state();
    const int relayed = state.value(u"relayed_lines"_s).toInt();
    const bool relayedAll = relayed == 4 + pickLines;
    qunsetenv("WINSHUN_LOG_INFO");
    g_warnings = before + std::max(0, g_warnings - before - 5 - relayed);
    win32::UniqueHandle child(::OpenProcess(SYNCHRONIZE, FALSE, DWORD(state.value(u"pid"_s).toInteger())));
    QElapsedTimer stopping;
    stopping.start();
    helper.reset();
    const bool stopped = child.valid() && ::WaitForSingleObject(child.get(), 10'000) == WAIT_OBJECT_0;
    state.insert(u"stop_ms"_s, stopping.elapsed());
    if (clickRetry)
        clickRetry(); // the helper gone: nothing (it once was a use after free)
    passed = passed && updatedFavorites && updatedAppearance && relayedFavorite && restarted && toldOnce && stopped
        && relayedAll;
    state.insert(u"relayedAll"_s, relayedAll);
    state.insert(u"relayedFavorite"_s, relayedFavorite);
    state.insert(u"updatedFavorites"_s, updatedFavorites);
    state.insert(u"updatedAppearance"_s, updatedAppearance);
    state.insert(u"restarted"_s, restarted);
    state.insert(u"restart_ms"_s, restartMs);
    state.insert(u"toldOnce"_s, toldOnce);
    state.insert(u"notice_checked"_s, noticeChecked);
    state.insert(u"stopped"_s, stopped);
    state.insert(u"passed"_s, passed);
    QFile report(output.filePath(u"drop-pie-helper.json"_s));
    if (report.open(QIODevice::WriteOnly)) report.write(QJsonDocument(state).toJson());
    if (!passed) qWarning().noquote() << "Drop pie helper regression failed:" << notices << state;
    else say(u"drop pie: real ordinary-user helper, OLE target registration, favorite and appearance refresh, restart after it ends, the notice after three failures (its retry harmless once the helper is gone), 收藏's request taken in, its log lines relayed and shutdown checked"_s);
}

namespace {

// A shell data object dropped asynchronously, as File Explorer's and the
// desktop's drags are (the shell's own, made here in process, does not keep
// what SetAsyncMode tells it).
class AsyncDataObject : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                            IDataObject, IDataObjectAsyncCapability> {
public:
    explicit AsyncDataObject(IDataObject* inner) : m_inner(inner) { }
    bool inOperation() const noexcept { return m_inOperation; }
    int started() const noexcept { return m_started; }

    STDMETHODIMP GetData(FORMATETC* f, STGMEDIUM* m) override { return m_inner->GetData(f, m); }
    STDMETHODIMP GetDataHere(FORMATETC* f, STGMEDIUM* m) override { return m_inner->GetDataHere(f, m); }
    STDMETHODIMP QueryGetData(FORMATETC* f) override { return m_inner->QueryGetData(f); }
    STDMETHODIMP GetCanonicalFormatEtc(FORMATETC* in, FORMATETC* out) override { return m_inner->GetCanonicalFormatEtc(in, out); }
    STDMETHODIMP SetData(FORMATETC* f, STGMEDIUM* m, BOOL release) override { return m_inner->SetData(f, m, release); }
    STDMETHODIMP EnumFormatEtc(DWORD direction, IEnumFORMATETC** out) override { return m_inner->EnumFormatEtc(direction, out); }
    STDMETHODIMP DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP SetAsyncMode(BOOL) override { return S_OK; }
    STDMETHODIMP GetAsyncMode(BOOL* on) override { *on = TRUE; return S_OK; }
    STDMETHODIMP StartOperation(IBindCtx*) override { ++m_started; m_inOperation = true; return S_OK; }
    STDMETHODIMP InOperation(BOOL* on) override { *on = m_inOperation; return S_OK; }
    STDMETHODIMP EndOperation(HRESULT, IBindCtx*, DWORD) override { m_inOperation = false; return S_OK; }

private:
    Microsoft::WRL::ComPtr<IDataObject> m_inner;
    bool m_inOperation = false; // called on this thread, the others' by COM
    int m_started = 0;
};

} // namespace

bool checkDropPieSources(QQmlEngine* engine, const QDir& output)
{
    bool passed = true;
    const auto check = [&](bool condition, const QString& what) {
        if (!condition)
            say(u"drop pie sources: %1 FAILED"_s.arg(what));
        passed = passed && condition;
    };
    QTemporaryDir temporary; // the folder dropped on
    // Outside %TEMP%, as such a program's own folder is: taken for lasting files.
    QTemporaryDir source(output.absoluteFilePath(u"source-XXXXXX"_s));
    check(temporary.isValid() && source.isValid(), u"temporary folders"_s);
    const QString folder = QDir::toNativeSeparators(temporary.filePath(u"项目资料"_s));
    QDir().mkpath(folder);
    Favorites favorites(temporary.filePath(u"favorites.json"_s));
    favorites.add({Favorite::Kind::Folder, folder, u"项目资料"_s});
    piedrop::FileOperations operations; // gone, its copies over, before the folders
    DropPie pie(&favorites, nullptr, &operations, DropPie::Notify {});
    QQmlComponent component(engine, u"WinShun"_s, u"DropPieWindow"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"dropPie"_s, QVariant::fromValue(&pie)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    check(window, component.errorString());
    if (!window)
        return false;
    pie.setWindow(window);
    const auto wait = [&](const auto& done) {
        QElapsedTimer timer;
        timer.start();
        while (!done() && timer.elapsed() < 5000)
            pump(20);
        return done();
    };
    check(wait([&] { return pie.folderCount() == 1; }), u"its folder"_s);
    QScreen* primary = QGuiApplication::primaryScreen();
    const QPoint middle = primary->availableGeometry().center();
    const qreal scale = primary->devicePixelRatio();
    const POINT at {LONG(std::lround(middle.x() * scale)), LONG(std::lround(middle.y() * scale))};

    const auto make = [&](const QString& name) {
        const QString path = QDir::toNativeSeparators(source.filePath(name));
        QFile file(path);
        check(file.open(QIODevice::WriteOnly) && file.write(name.toUtf8()) > 0, name + u" made"_s);
        return path;
    };
    const auto arrived = [&](const QStringList& files) {
        return std::ranges::all_of(files, [&](const QString& path) {
            QFile copy(QDir(folder).filePath(QFileInfo(path).fileName()));
            return copy.open(QIODevice::ReadOnly) && copy.readAll() == QFileInfo(path).fileName().toUtf8();
        });
    };
    // A drag of `data` over the chip and let go with `key` held (MK_CONTROL:
    // a copy, MK_SHIFT: a move): the effect the source is told.
    const auto drop = [&](IDataObject* data, DWORD key = MK_CONTROL) -> DWORD {
        pie.preview(at, -1);
        IDropTarget* target = pie.dropSite();
        check(target, u"the drop site"_s);
        if (!target)
            return DROPEFFECT_NONE;
        const DWORD allowed = DROPEFFECT_COPY | DROPEFFECT_MOVE;
        DWORD effect = allowed;
        target->DragEnter(data, MK_LBUTTON | key, POINTL {at.x, at.y}, &effect);
        const QVariantMap sector = pie.sectors().value(0).toMap();
        const QPointF chip = pie.centre() + QPointF(sector.value(u"x"_s).toReal() + sector.value(u"width"_s).toReal() / 2,
            sector.value(u"y"_s).toReal() + pie.chipHeight() / 2);
        RECT rect {};
        ::GetWindowRect(reinterpret_cast<HWND>(window->winId()), &rect);
        const POINTL over {rect.left + static_cast<LONG>(std::lround(chip.x() * scale)),
            rect.top + static_cast<LONG>(std::lround(chip.y() * scale))};
        effect = allowed;
        target->DragOver(MK_LBUTTON | key, over, &effect);
        check(pie.picked() == 0, u"the chip chosen"_s);
        effect = allowed;
        target->Drop(data, key, over, &effect);
        return effect;
    };

    { // Foxmail's and the like: CF_HDROP, not asynchronous
        const QStringList files {make(u"电子发票.zip"_s), make(u"电子发票 (1).zip"_s)};
        const auto data = dragout::fileNamesObject(files, false);
        check(piedrop::readItems(data.Get()).plain, u"the fixture's files look lasting"_s);
        const DWORD effect = drop(data.Get());
        check(arrived(files), u"a source keeping its files only till Drop returns: there when it does"_s);
        check(effect == DROPEFFECT_NONE, u"... told nothing was dropped, so it deletes nothing itself (%1)"_s.arg(effect));
        check(wait([&] { return arrived(files); }), u"... and there in the end"_s);
    }
    check(wait([&] { return !pie.revealed(); }), u"the pie gone after it"_s);
    { // ... moved with Shift: the folder's drop target moves them itself
        const QStringList files {make(u"合同.pdf"_s)};
        const auto data = dragout::fileNamesObject(files, false);
        const DWORD effect = drop(data.Get(), MK_SHIFT);
        check(arrived(files) && !QFile::exists(files.front()), u"a move: in the folder and gone from where it was"_s);
        // Never "move": the shell says that even when its question of a name
        // taken was cancelled, and a source would delete the only copy.
        check(effect == DROPEFFECT_NONE, u"... and the source told nothing to delete (%1)"_s.arg(effect));
    }
    check(wait([&] { return !pie.revealed(); }), u"the pie gone after the move"_s);
    { // File Explorer's way: asynchronous, held until the copy is over
        const QStringList files {make(u"报告.docx"_s)};
        const auto inner = dragout::fileNamesObject(files, false);
        const auto data = Microsoft::WRL::Make<AsyncDataObject>(inner.Get());
        const DWORD effect = drop(data.Get());
        check(effect == DROPEFFECT_NONE, u"an asynchronous source: copied by our own operation (%1)"_s.arg(effect));
        check(data->started() == 1, u"... told the drop goes on"_s);
        check(wait([&] { return arrived(files); }), u"... and there"_s);
        check(wait([&] { return !data->inOperation(); }), u"... and the source let go after"_s);
    }
    say(passed ? u"drop pie sources: passed"_s : u"drop pie sources: failed"_s);
    return passed;
}

bool checkDropPieFavorite(QQmlEngine* engine, const QDir& output)
{
    bool passed = true;
    const auto check = [&](bool condition, const QString& what) {
        if (!condition)
            say(u"drop pie favorite: %1 FAILED"_s.arg(what));
        passed = passed && condition;
    };
    QTemporaryDir temporary;
    const auto make = [&](const QString& path, bool folder) {
        const QString full = temporary.filePath(path);
        if (folder) {
            QDir().mkpath(full);
        } else {
            QFile file(full);
            if (!file.open(QIODevice::WriteOnly))
                say(u"drop pie favorite: %1 not made"_s.arg(path));
        }
        return QDir::toNativeSeparators(full);
    };
    Favorites favorites(temporary.filePath(u"favorites.json"_s));
    for (const QString& name : {u"年度报告"_s, u"项目资料"_s, u"照片"_s, u"下载"_s, u"客户合同"_s, u"设计素材"_s})
        favorites.add({Favorite::Kind::Folder, make(name, true), name});
    const QString report = make(u"下载/季度报告.docx"_s, false);
    const QString travel = make(u"旅行计划"_s, true);

    piedrop::FileOperations operations;
    QQmlComponent component(engine, u"WinShun"_s, u"DropPieWindow"_s);
    QScreen* primary = QGuiApplication::primaryScreen();
    const qreal scale = primary->devicePixelRatio();
    const auto physical = [&](QPoint logical) {
        return POINT {LONG(std::lround(logical.x() * scale)), LONG(std::lround(logical.y() * scale))};
    };
    // A pie on `store`, opened at `at` (logical, on the primary screen) and shown off the screen.
    struct Shown {
        std::unique_ptr<DropPie> pie;
        std::unique_ptr<QObject> window;
    };
    const auto show = [&](Favorites* store, int folders) -> Shown {
        Shown shown;
        shown.pie = std::make_unique<DropPie>(store, nullptr, &operations, DropPie::Notify {});
        shown.window.reset(component.createWithInitialProperties({{u"dropPie"_s, QVariant::fromValue(shown.pie.get())}}));
        auto* window = qobject_cast<QQuickWindow*>(shown.window.get());
        check(window, component.errorString());
        if (!window)
            return shown;
        shown.pie->setWindow(window);
        QElapsedTimer waiting;
        waiting.start();
        while (shown.pie->folderCount() < folders && waiting.elapsed() < 5000)
            pump(20);
        pump(200); // none: gathered all the same (a pie up then would go)
        check(shown.pie->folderCount() == folders, u"its %1 folders"_s.arg(folders));
        return shown;
    };
    const auto open = [&](Shown& shown, QPoint at, const QStringList& items) {
        auto* window = qobject_cast<QQuickWindow*>(shown.window.get());
        shown.pie->preview(physical(at), -1);
        const QSize size = window->size();
        showOffScreen(window);
        window->resize(size);
        shown.pie->previewItems(items);
        pump(300);
    };
    const auto shoot = [&](Shown& shown, const QString& name) {
        auto* window = qobject_cast<QQuickWindow*>(shown.window.get());
        settle(window);
        pump(300);
        settle(window, 2);
        check(saveGrab(window, output.filePath(name + u".png"_s), shown.pie->drawnRect()), name);
    };

    Shown main = show(&favorites, 6);
    if (!main.pie || !main.window)
        return false;
    DropPie& pie = *main.pie;
    const QPoint middle = primary->availableGeometry().center();
    open(main, middle, {report});
    const QRectF star = pie.starRect();
    const QRectF line = pie.statusRect();
    check(!star.isEmpty() && star.top() >= line.bottom() && std::abs(star.center().x() - line.center().x()) < 1,
        u"收藏 under the line, in its middle"_s);
    check(pie.starText() == u"收藏" && !pie.starDisabled() && !pie.starRemoves(), u"a file not there yet: 收藏"_s);

    // The chip below the middle (sector 3 of six), let go a little past it: still its folder.
    const QVariantMap below = pie.sectors().value(3).toMap();
    const QPointF chipBottom = pie.centre() + QPointF(below.value(u"x"_s).toReal() + below.value(u"width"_s).toReal() / 2,
        below.value(u"y"_s).toReal() + pie.chipHeight());
    pie.previewPointer(chipBottom + QPointF(0, 20));
    check(pie.hovered() == 3 && pie.revealed(), u"a little past the chip below: its folder"_s);
    // On the line, and between it and 收藏: on the pie, nothing chosen.
    pie.previewPointer(QPointF(line.center().x(), line.bottom() - 4));
    check(pie.revealed() && pie.hovered() == -1 && !pie.onStar(), u"on the line: nothing chosen, the pie stays"_s);
    pie.previewPointer(QPointF(star.left() - 12, (line.bottom() + star.top()) / 2));
    check(pie.revealed() && !pie.onStar(), u"beside the way to 收藏: the pie stays, nothing chosen"_s);
    // On 收藏: the line says what letting go does.
    const DWORD effect = pie.previewPointer(star.center());
    check(pie.onStar() && effect == DROPEFFECT_COPY, u"on 收藏: chosen, a copy's pointer (no link allowed)"_s);
    check(pie.statusVerb() == u"收藏" && pie.statusName() == u"季度报告.docx" && pie.statusDetail().contains(u"季度报告"),
        u"on 收藏: the line names the file (%1 %2)"_s.arg(pie.statusVerb(), pie.statusName()));
    shoot(main, u"droppie-favorite-add"_s);
    pie.previewDrop(star.center());
    check(favorites.contains(report) && favorites.items().constLast().kind == Favorite::Kind::File,
        u"let go: the file is a favorite"_s);
    check(pie.confirming() && pie.statusVerb() == u"已收藏" && pie.starFilled(), u"let go: the line says so, the star filled"_s);
    // Grabbed at once: it goes in under a second.
    settle(qobject_cast<QQuickWindow*>(main.window.get()));
    check(saveGrab(qobject_cast<QQuickWindow*>(main.window.get()), output.filePath(u"droppie-favorite-done.png"_s),
              pie.drawnRect()),
        u"droppie-favorite-done"_s);
    check(pie.revealed() && pie.folderCount() == 6, u"let go: the pie stays a moment, its chips as they were"_s);
    QElapsedTimer waiting;
    waiting.start();
    while (pie.revealed() && waiting.elapsed() < 3000)
        pump(50);
    check(!pie.revealed(), u"let go: then it goes"_s);

    // The same file again: taken out.
    open(main, middle, {report});
    check(pie.starText() == u"取消收藏" && pie.starRemoves(), u"a favorite file: 取消收藏"_s);
    pie.previewPointer(star.center());
    check(pie.statusVerb() == u"取消收藏", u"on 取消收藏: the line says so"_s);
    shoot(main, u"droppie-favorite-remove"_s);
    pie.previewDrop(star.center());
    check(!favorites.contains(report) && pie.statusVerb() == u"已取消收藏" && !pie.starFilled(),
        u"let go: it is a favorite no more, the star empty"_s);
    waiting.restart();
    while (pie.revealed() && waiting.elapsed() < 3000)
        pump(50);

    // A folder: a chip of the pie once it has gone.
    open(main, middle, {travel});
    pie.previewDrop(star.center());
    check(favorites.contains(travel) && favorites.items().constLast().kind == Favorite::Kind::Folder,
        u"a folder let go there: a folder favorite"_s);
    pump(100);
    check(pie.revealed() && pie.folderCount() == 6, u"... no chip moves while the line says so"_s);
    waiting.restart();
    while ((pie.revealed() || pie.folderCount() < 7) && waiting.elapsed() < 3000)
        pump(50);
    check(pie.folderCount() == 7, u"... and a chip once the pie has gone"_s);

    // Eleven files, and items with no lasting path: nothing it can take.
    QStringList many;
    for (int i = 1; i <= 11; ++i)
        many.append(make(u"下载/照片 %1.jpg"_s.arg(i), false));
    open(main, middle, many);
    check(pie.starDisabled() && pie.previewPointer(star.center()) == DROPEFFECT_NONE
            && pie.statusDetail().contains(u"10"_s),
        u"eleven: more than it takes (%1)"_s.arg(pie.statusDetail()));
    open(main, middle, {});
    check(pie.starDisabled(), u"nothing with a path: nothing it takes"_s);
    qobject_cast<QQuickWindow*>(main.window.get())->hide();

    // No favorites yet: 收藏 is how to have one.
    Favorites none(temporary.filePath(u"none.json"_s));
    Shown empty = show(&none, 0);
    if (empty.pie) {
        open(empty, middle, {travel});
        check(empty.pie->statusDetail().contains(u"收藏"_s), u"none yet: the line says to drop on 收藏"_s);
        shoot(empty, u"droppie-favorite-empty"_s);
        qobject_cast<QQuickWindow*>(empty.window.get())->hide();
    }

    // By the screen's bottom: the line and 收藏 above the chips.
    const QRect area = primary->availableGeometry();
    open(main, QPoint(area.center().x(), area.bottom() - 20), {report});
    const QRectF high = pie.starRect();
    check(high.bottom() <= pie.statusRect().top() && pie.statusRect().bottom() <= pie.centre().y(),
        u"by the bottom: 收藏 above the line, the line above the chips"_s);
    pie.previewPointer(high.center());
    check(pie.onStar(), u"by the bottom: 收藏 chosen"_s);
    shoot(main, u"droppie-favorite-flipped"_s);
    qobject_cast<QQuickWindow*>(main.window.get())->hide();

    say(u"drop pie favorite: %1"_s.arg(passed ? u"passed"_s : u"FAILED"_s));
    return passed;
}

} // namespace ws::preview

#pragma optimize("", on)
