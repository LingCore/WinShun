// --preview-results' checks of the clipboard window.
#include "Preview.h"
#include "PreviewParts.h"
#include "UiLanguage.h"
#include "NavigationProbe.h"
#include "ForegroundUseProbe.h"
#include "IdleOpenProbe.h"
#include "platform/AllocationTrace.h"
#include "platform/IniStore.h"
#include "ContentPaneProbe.h"
#include "BackupFiles.h"
#include "BackupSecrets.h"
#include "AiSettings.h"
#include "App.h"
#include "Clipboard.h"
#include "DiagnosticLog.h"
#include "AppCatalog.h"
#include "History.h"
#include "Host.h"
#include "IndexService.h"
#include "Launcher.h"
#include "Placement.h"
#include "SystemCatalog.h"
#include "TrayPrograms.h"
#include "FilePreview.h"
#include "SettingsSyncFiles.h"
#include "SystemTheme.h"
#include "WindowFrame.h"
#include "Secrets.h"
#include "platform/FileDialog.h"
#include "platform/Shell.h"
#include "platform/TypeToSearch.h"
#include "platform/OcrFiles.h"

#include <QAccessible>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QClipboard>
#include <QBuffer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QScopeGuard>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QtMath>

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
#include <array>
#include <cmath>
#include <functional>
#include <thread>

// Half the time this file takes to compile went into optimizing it, after every edit. On again at the
// end, where the templates it shares with the rest of the program are made.
#pragma optimize("", off)

using namespace Qt::StringLiterals;

namespace ws::preview {

// Clipboard's paste as far as what it would put on the clipboard
// (Clipboard::startPaste), let go before its timer could write it or press
// a key: the native clipboard untouched.
struct PasteWriteProbe {
    // Keeps every write for takeWrite() or written(). Left to its 10 ms timer,
    // it reached the real clipboard while a check was still settling.
    static void hold(Clipboard& clipboard)
    {
        clipboard.m_holdWrites = true;
        clipboard.m_keysTimer.setInterval(std::chrono::hours(1));
    }
    static ClipWrite takeWrite(Clipboard& clipboard)
    {
        clipboard.m_keysTimer.stop();
        clipboard.m_pasting = false;
        clipboard.m_pasteGuard.reset();
        return std::exchange(clipboard.m_write, {});
    }
    static bool pending(const Clipboard& clipboard) { return !clipboard.m_write.empty(); } // a paste on its way
    // The write done, as the clipboard's thread would say it (a copy only: a paste would go on to press keys).
    static QString written(Clipboard& clipboard)
    {
        clipboard.m_keysTimer.stop();
        const ClipWrite write = std::exchange(clipboard.m_write, {});
        clipboard.onWritten(DWORD {1});
        return write.text;
    }
};

bool checkClipboardSizing(QQuickWindow* window, Clipboard& clipboard, Placement& placement,
    ClipStore& store, QQuickItem* page, const QDir& output)
{
    bool ok = true;
    QJsonObject results;
    const auto check = [&](const char* name, bool passed) {
        results.insert(QString::fromLatin1(name), passed);
        ok = ok && passed;
        if (!passed) qWarning("clipboard sizing: %s", name);
    };
    const HWND hwnd = reinterpret_cast<HWND>(window->winId());
    for (int i = 0; i < 25; ++i)
        store.add(ClipCapture {.kind = ClipKind::Text,
            .text = u"第 %1 条剪贴板记录：整理项目资料，检查窗口大小与滚动体验。\n"_s.arg(i + 1).repeated(50)},
            QDateTime::currentMSecsSinceEpoch() + i);
    clipboard.historyChanged();
    clipboard.handleShown();
    // Use the largest work area for the unconstrained resize assertions.
    // An offscreen preview may start on a smaller secondary monitor.
    auto* screen = QGuiApplication::primaryScreen();
    for (auto* candidate : QGuiApplication::screens()) {
        const auto a = candidate->availableGeometry();
        const auto b = screen->availableGeometry();
        if (qint64(a.width()) * a.height() > qint64(b.width()) * b.height())
            screen = candidate;
    }
    window->setScreen(screen);
    const auto area = screen->availableGeometry();
    // Place through the production API so `room` matches the actual spot.
    // A direct setPosition left the old room limit behind; releasing the
    // first width drag then legitimately changed the automatic row count.
    placement.attach(QRect(area.topLeft() + QPoint(50, 20), QSize(1, 0)), screen);
    settle(window);
    auto* numberedRow = visualNamed(page, u"clipboardRow-0"_s);
    auto* numberSlot = numberedRow ? visualNamed(numberedRow, u"clipboardNumberSlot"_s) : nullptr;
    auto* number = numberedRow ? visualNamed(numberedRow, u"clipboardNumber"_s) : nullptr;
    auto* icon = numberedRow ? visualNamed(numberedRow, u"clipboardIconSlot"_s) : nullptr;
    check("number_column_separate_from_thumbnail", numberSlot && icon
        && numberSlot->x() + numberSlot->width() + 6 <= icon->x());
    check("number_column_centred_and_digit_only", number && numberSlot && numberedRow
        && number->property("text").toString() == u"1"
        && numberSlot->height() == numberedRow->height());
    const qreal numberedIconX = icon ? icon->x() : -1;
    clipboard.setNumberHints(u"held"_s);
    settle(window);
    pump(200);
    check("held_number_keeps_column_alignment", icon && numberSlot
        && icon->x() == numberedIconX && numberSlot->opacity() == 0);
    clipboard.setNumberHints(u"off"_s);
    settle(window);
    check("disabled_numbers_release_column", icon && numberSlot
        && icon->x() == numberedIconX - 28 && !numberSlot->isVisible());
    clipboard.setNumberHints(u"always"_s);
    clipboard.setNumberKeys(u"ctrl"_s);
    clipboard.setNumberKeysLeft(1u << 1);
    settle(window);
    check("occupied_number_is_struck_through", number && numberedRow
        && numberedRow->property("hintModifier").toString() == u"Ctrl"
        && number->property("font").value<QFont>().strikeOut());
    clipboard.setNumberKeysLeft(0);
    // With clipboard number keys off and 字母直达 on, passive letters preview calmly and arm into keycaps.
    clipboard.setNumberKeys(u"off"_s);
    clipboard.setLetterJump(true, u"auto"_s, u"ASDFGHJKLQWERTYUIOPZXCVBNM"_s);
    settle(window);
    auto* clipHints = visualNamed(page, u"clipboardNumberHints"_s);
    auto* clipCap = numberSlot ? visualNamed(numberSlot, u"hintKeyCap"_s) : nullptr;
    check("clipboard_passive_letter_preview", number && numberSlot && clipCap
        && numberSlot->isVisible() && number->property("text").toString() == u"A" && !clipCap->isVisible());
    if (clipHints) {
        clipHints->setProperty("jumping", true);
        settle(window);
        check("clipboard_armed_letter_keycap", number && clipCap
            && number->property("text").toString() == u"A" && clipCap->isVisible());
        clipHints->setProperty("jumping", false);
        settle(window);
    }
    clipboard.setLetterJump(false, u"auto"_s, u"ASDFGHJKLQWERTYUIOPZXCVBNM"_s);
    clipboard.setNumberKeys(u"alt"_s);
    settle(window);
    const auto resize = [&](int edge, int dw, int dh, bool cancel = false) {
        RECT original {};
        ::GetWindowRect(hwnd, &original);
        RECT proposed = original;
        const LONG dx = qRound(dw * window->devicePixelRatio());
        const LONG dy = qRound(dh * window->devicePixelRatio());
        if (edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT) proposed.left -= dx;
        else proposed.right += dx;
        if (edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT) proposed.top -= dy;
        else proposed.bottom += dy;
        ::SendMessageW(hwnd, WM_ENTERSIZEMOVE, 0, 0);
        ::SendMessageW(hwnd, WM_SIZING, edge, reinterpret_cast<LPARAM>(&proposed));
        ::SetWindowPos(hwnd, nullptr, proposed.left, proposed.top, proposed.right - proposed.left, proposed.bottom - proposed.top,
            SWP_NOZORDER | SWP_NOACTIVATE);
        pump(35);
        check("live_page_tracks_window", std::abs(page->height() - window->height()) < 1 && std::abs(page->width() - window->width()) < 1);
        if (cancel)
            ::SetWindowPos(hwnd, nullptr, original.left, original.top, original.right - original.left, original.bottom - original.top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        ::SendMessageW(hwnd, WM_EXITSIZEMOVE, 0, 0);
        settle(window, 2);
    };
    const auto hit = [&](int x, int y) {
        RECT rect {};
        ::GetWindowRect(hwnd, &rect);
        const int px = x < 0 ? rect.right + x : rect.left + x;
        const int py = y < 0 ? rect.bottom + y : rect.top + y;
        return ::SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(px, py));
    };
    const int midX = qRound(window->width() * window->devicePixelRatio() / 2);
    const int midY = qRound(window->height() * window->devicePixelRatio() / 2);
    check("all_eight_resize_edges", hit(1, 1) == HTTOPLEFT && hit(-2, 1) == HTTOPRIGHT
        && hit(1, -2) == HTBOTTOMLEFT && hit(-2, -2) == HTBOTTOMRIGHT
        && hit(midX, 1) == HTTOP && hit(midX, -2) == HTBOTTOM
        && hit(1, midY) == HTLEFT && hit(-2, midY) == HTRIGHT);
    const auto scrollbarWorks = [&](const QString& name) {
        auto* bar = visualNamed(page, name);
        if (!bar || !bar->isVisible()) return false;
        const auto at = bar->mapToGlobal(QPointF(bar->width() - 3, bar->height() / 2));
        const auto origin = window->mapToGlobal(QPoint(0, 0));
        const auto code = hit(qRound((at.x() - origin.x()) * window->devicePixelRatio()),
                   qRound((at.y() - origin.y()) * window->devicePixelRatio()));
        return code == HTCLIENT;
    };
    check("list_scrollbar_does_not_resize", scrollbarWorks(u"clipboardListScrollBar"_s));
    const int initialHeight = window->height();
    resize(WMSZ_RIGHT, 100, 0);
    say(u"clipboard sizing: work %1x%2, DPR %3; initial height %4; width drag -> %5x%6, saved %7x%8"_s
        .arg(area.width()).arg(area.height()).arg(window->devicePixelRatio()).arg(initialHeight)
        .arg(window->width()).arg(window->height()).arg(clipboard.listWidth()).arg(clipboard.windowHeight()));
    check("width_saved_without_fixing_auto_height", clipboard.listWidth() == 580 && window->width() == 580
        && clipboard.windowHeight() == 0 && window->height() == initialHeight && store.value(u"listWidth"_s) == u"580");
    resize(WMSZ_BOTTOM, 0, 60);
    const int chosenHeight = window->height();
    say(u"clipboard sizing: height drag -> %1, saved %2, expected %3"_s
        .arg(chosenHeight).arg(clipboard.windowHeight()).arg(initialHeight + 60));
    check("height_saved", chosenHeight == initialHeight + 60 && clipboard.windowHeight() == chosenHeight
        && store.value(u"windowHeight"_s).toInt() == chosenHeight);
    resize(WMSZ_TOPLEFT, 20, 20);
    check("corner_resize", clipboard.listWidth() == 600 && clipboard.windowHeight() == chosenHeight + 20);
    const QSize chosen = window->size();
    resize(WMSZ_BOTTOMRIGHT, 40, 40, true);
    check("cancel_keeps_preferences", window->size() == chosen && clipboard.listWidth() == chosen.width()
        && clipboard.windowHeight() == chosen.height());
    clipboard.resumeHistory();
    check("preferences_reload", clipboard.listWidth() == chosen.width() && clipboard.windowHeight() == chosen.height());
    window->hide();
    window->show();
    settle(window);
    check("reopen_keeps_size", window->size() == chosen);
    QMetaObject::invokeMethod(page, "showPreview");
    settle(window);
    const int previewWidth = window->property("previewWidth").toInt();
    const int beforeList = window->property("listWidth").toInt();
    resize(WMSZ_RIGHT, 30, 0);
    check("preview_resize_keeps_preview_width", window->property("previewWidth").toInt() == previewWidth
        && clipboard.listWidth() == beforeList + 30);
    check("preview_scrollbar_does_not_resize", scrollbarWorks(u"clipboardPreviewScrollBar"_s));
    check("preview_screenshot", saveGrab(window, output.filePath(u"clipboard-sizing-preview.png"_s)));
    QMetaObject::invokeMethod(page, "closePreview", Q_ARG(QVariant, QVariant(false))); // closePreview(keepWanted)
    settle(window);
    check("preview_close_keeps_list_size", window->width() == clipboard.listWidth() && window->height() == clipboard.windowHeight());
    clipboard.setWindowHeight(qRound(area.height() * 0.75));
    settle(window);
    const int rememberedHeight = clipboard.windowHeight();
    placement.attach(QRect(area.center(), QSize(1, 0)), window->screen());
    settle(window);
    check("temporary_room_does_not_overwrite_height", window->height() < rememberedHeight
        && clipboard.windowHeight() == rememberedHeight);
    placement.placeOn(window->screen());
    settle(window);
    check("larger_room_restores_height", window->height() == rememberedHeight);
    clipboard.setLayoutOptions(true, true);
    placement.attach(QRect(QPoint(area.left() + 50, area.bottom() - 1), QSize(1, 0)), window->screen());
    settle(window);
    check("above_caret_layout_is_flipped", placement.above() && page->property("flipped").toBool());
    check("flipped_layout_screenshot", saveGrab(window, output.filePath(u"clipboard-sizing-flipped.png"_s)));
    clipboard.setLayoutOptions(false, false);
    placement.placeOn(window->screen());
    ::SendMessageW(hwnd, WM_NCLBUTTONDBLCLK, HTRIGHT, 0);
    settle(window);
    check("edge_double_click_resets", clipboard.listWidth() == 480 && clipboard.windowHeight() == 0 && window->width() == 480);
    clipboard.setWindowHeight(-1);
    check("invalid_height_clamped", clipboard.windowHeight() == 0);
    check("default_screenshot", saveGrab(window, output.filePath(u"clipboard-sizing-default.png"_s)));
    {
        // Real mouse input exercises the system size loop and its no-activate
        // route. Only this fixture is on screen; the cursor is put back.
        const HWND foreground = ::GetForegroundWindow();
        POINT cursor {};
        ::GetCursorPos(&cursor);
        const auto restoreCursor = qScopeGuard([&] { ::SetCursorPos(cursor.x, cursor.y); });
        ::SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        settle(window);
        RECT rect {};
        ::GetWindowRect(hwnd, &rect);
        const QSize before = window->size();
        // The pointer goes to the corner first: where the user left it, it
        // may be on a row, and that row's hover preview would lie over the
        // corner and take the press. Until the corner is the window's own.
        const POINT corner {rect.right - 2, rect.bottom - 2};
        ::SetCursorPos(corner.x, corner.y);
        QElapsedTimer clear;
        clear.start();
        while (::GetAncestor(::WindowFromPoint(corner), GA_ROOT) != hwnd && clear.elapsed() < 3000)
            pump(50);
        const HWND atCorner = ::GetAncestor(::WindowFromPoint(corner), GA_ROOT);
        check("corner_is_the_windows_own", atCorner == hwnd);
        if (atCorner != hwnd) {
            // Another window lies over it (one of the user's, always on top):
            // no press there, which would land on that window. Said by name.
            wchar_t className[128] {};
            wchar_t title[128] {};
            ::GetClassNameW(atCorner, className, int(std::size(className)));
            ::GetWindowTextW(atCorner, title, int(std::size(title)));
            DWORD process = 0;
            ::GetWindowThreadProcessId(atCorner, &process);
            results.insert(u"corner_covered_by"_s, u"%1 \"%2\" (process %3)"_s.arg(QString::fromWCharArray(className),
                                                     QString::fromWCharArray(title)).arg(process));
            check("real_mouse_corner_drag", false);
        } else {
            std::jthread input([rect] {
                const auto button = [](DWORD flags) {
                    INPUT event {};
                    event.type = INPUT_MOUSE;
                    event.mi.dwFlags = flags;
                    ::SendInput(1, &event, sizeof event);
                };
                ::SetCursorPos(rect.right - 2, rect.bottom - 2);
                ::Sleep(50);
                button(MOUSEEVENTF_LEFTDOWN);
                ::Sleep(100);
                ::SetCursorPos(rect.right + 28, rect.bottom + 28);
                ::Sleep(100);
                button(MOUSEEVENTF_LEFTUP);
            });
            pump(600);
            input.join();
            settle(window);
            check("real_mouse_corner_drag", window->width() > before.width() && window->height() > before.height()
                && clipboard.listWidth() == window->width() && clipboard.windowHeight() == window->height() && !placement.windowSizing());
            check("resize_does_not_activate", ::GetForegroundWindow() == foreground && !window->isActive());
        }
    }
    QFile report(output.filePath(u"clipboard-sizing.json"_s));
    if (report.open(QIODevice::WriteOnly)) report.write(QJsonDocument(results).toJson(QJsonDocument::Indented));
    say(u"clipboard native edge/corner sizing, persistence, preview and temporary fitting: isolated production QML"_s);
    return ok;
}

bool checkClipboardInteractions(QQmlEngine* engine, const QDir& output, ClipboardCheck mode)
{
    QTemporaryDir temporary;
    ClipStore store(temporary.path());
    bool ok = true;
    const auto check = [&](bool condition, const char* reason) {
        ok = condition && ok;
        if (!condition) qWarning("clipboard regression: %s", reason);
    };
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) { check(false, "temporary history could not open"); return false; }
    // Missing files stop before the native clipboard writer. The double
    // click still runs the production paste handler, safely on this fixture.
    if (mode == ClipboardCheck::Sync) {
        const auto now = QDateTime::currentMSecsSinceEpoch();
        store.add(ClipCapture {.kind = ClipKind::Text, .text = u"周五前确认印刷数量和装订方式"_s}, now - 180000);
        store.add(ClipCapture {.kind = ClipKind::Text, .text = u"https://example.org/design"_s}, now - 120000);
        store.add(ClipCapture {.kind = ClipKind::Text, .text = u"设计评审 · 周四下午三点 · 会议室 A"_s}, now - 60000);
    } else {
        store.add(ClipCapture {.kind = ClipKind::Files,
            .text = QDir::toNativeSeparators(temporary.filePath(u"不存在的演示文件.txt"_s))}, QDateTime::currentMSecsSinceEpoch());
    }
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    clipboard.setRowOptions(u"select"_s, u"standard"_s, SystemTheme::uiSize());
    clipboard.setPreviewOpen(false);
    clipboard.setActive(true);
    clipboard.handleShown();
    Placement placement(temporary.filePath(u"state.ini"_s), u"Clipboard"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"ClipboardWindow"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"placement"_s, QVariant::fromValue(&placement)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << "clipboard regression:" << component.errorString(); return false; }
    window->create();
    frame.setWindow(window);
    placement.setWindow(window);
    placement.enableWindowSizing();
    frame.setResizable(true);
    frame.setNoActivate(true);
    showOffScreen(window);
    clipboard.handlePlaced();
    settle(window);
    auto* row = visualNamed(window->contentItem(), u"clipboardRow-0"_s);
    auto* page = visualNamed(window->contentItem(), u"clipboardPage"_s);
    if (!row || !page) { check(false, "production clipboard row missing"); return false; }
    auto* logo = visualNamed(window->contentItem(), u"clipboardSearchLogo"_s);
    auto* searchField = visualNamed(window->contentItem(), u"clipboardSearchField"_s);
    check(logo && logo->isVisible() && logo->property("status").toInt() == 1
            && logo->property("source").toUrl() == QUrl(u"qrc:/branding/logo.svg"_s),
        "clipboard search must load the shared program logo");
    if (mode == ClipboardCheck::Sync) {
        auto* button = visualNamed(window->contentItem(), u"clipboardSyncButton"_s);
        auto* groups = visualNamed(window->contentItem(), u"clipboardGroupButton"_s);
        check(button && groups && button->isVisible() && groups->x() + groups->width() <= button->x(),
            "sync button missing or overlapped");
        int requests = 0;
        QString selected;
        const auto connection = QObject::connect(&clipboard, &Clipboard::syncRequested, &clipboard,
            [&](const QString& text, const QStringList&) { ++requests; selected = text; });
        if (button)
            QMetaObject::invokeMethod(button, "clicked");
        check(requests == 1 && selected.isEmpty(), "setup must not share anything");
        const auto sample = u"项目资料 · 第二版"_s;
        store.add(ClipCapture {.kind = ClipKind::Text, .text = sample, .source = u"Win顺 · Laptop"_s},
            QDateTime::currentMSecsSinceEpoch() + 1);
        clipboard.historyChanged();
        clipboard.trigger(0, Clipboard::SendSync);
        check(requests == 1, "offline history must stay local");
        auto* badge = visualNamed(window->contentItem(), u"clipboardSyncPending"_s);
        check(badge && !badge->isVisible(), "empty inbox must have no badge");
        const auto report = plugin::Host::reportFrom({{u"text"_s, u"1 online · 12 pending"_s}, {u"badge"_s, 12}});
        check(report && report->badge == 12, "plugin inbox count lost in host");
        if (report)
            clipboard.setSyncStatus(report->text, true, report->badge);
        settle(window);
        check(badge && badge->isVisible() && badge->width() > badge->height(), "two-digit inbox count missing");
        check(button && button->property("accent").toBool() && button->property("tip").toString().contains(u"1 online"),
            "online status missing");
        clipboard.trigger(0, Clipboard::SendSync);
        check(requests == 2 && selected == sample, "wrong history selection");
        QObject::disconnect(connection);
        check(saveGrab(window, output.filePath(u"clipboard-sync.png"_s)), "sync button did not render");
        window->resize(760, window->height());
        settle(window);
        check(saveGrab(window, output.filePath(u"clipboard-wide.png"_s)), "wide clipboard did not render");
        clipboard.setSyncStatus(u"1 online"_s, true);
        check(badge && !badge->isVisible(), "clearing inbox must hide its badge");
        check(!watcher.running(), "must not watch the native clipboard");
        window->hide();
        return ok;
    }
    if (logo && searchField) {
        for (const bool searchAtBottom : {false, true}) {
            clipboard.setLayoutOptions(true, searchAtBottom);
            settle(window);
            const QRectF mark(logo->mapToScene(QPointF()), logo->size());
            const QRectF field(searchField->mapToScene(QPointF()), searchField->size());
            check(qAbs(field.left() - mark.right() - 14) < 0.01
                    && qAbs(field.center().y() - mark.center().y()) <= 1 && field.width() > 0,
                "clipboard logo must preserve the search field spacing in either header position");
            check(QMetaObject::invokeMethod(page, "focusSearch") && searchField->hasFocus(),
                "clipboard search must retain its logical input focus");
            check(saveGrab(window, output.filePath(searchAtBottom ? u"clipboard-search-bottom.png"_s : u"clipboard-search-top.png"_s)),
                "clipboard search logo must render in either header position");
        }
        clipboard.setLayoutOptions(true, false);
        // 搜索框显示 Logo off (GitHub #547): no Logo, the words where its left edge was.
        {
            settle(window);
            const qreal logoLeft = logo->mapToScene(QPointF()).x();
            clipboard.setSearchLogo(false);
            settle(window);
            check(!logo->isVisible() && qAbs(searchField->mapToScene(QPointF()).x() - logoLeft) < 0.01,
                "clipboard without its Logo must start the words where the Logo's left edge was");
            check(saveGrab(window, output.filePath(u"clipboard-search-no-logo.png"_s)), "clipboard search without the Logo must render");
            clipboard.setSearchLogo(true);
            settle(window);
            check(logo->isVisible() && qAbs(searchField->mapToScene(QPointF()).x() - (logo->mapToScene(QPointF()).x() + logo->width() + 14)) < 0.01,
                "clipboard Logo back on must restore the search field spacing");
        }
        // An entry's note (GitHub #267): 备注 in its menu opens the box the
        // groups are named in; the note then leads the entry's line.
        if (!store.clips().empty()) {
            const qint64 id = store.clips().front().id;
            qint64 asked = 0;
            const QMetaObject::Connection heard
                = QObject::connect(&clipboard, &Clipboard::noteRequested, &clipboard, [&asked](qint64 entry) { asked = entry; });
            clipboard.trigger(0, Clipboard::EditNote);
            settle(window);
            QObject::disconnect(heard);
            check(asked == id, "备注 did not ask for the entry's note");
            check(saveGrab(window, output.filePath(u"clipboard-note-box.png"_s)), "the note's box did not render");
            // The box offers the colours (GitHub #398): Tab picks the next one.
            QQuickItem* tabs = page->findChild<QQuickItem*>(u"clipTabs"_s);
            check(tabs && tabs->property("colored").toBool(), "the note's box offers no colours");
            if (tabs) {
                const auto press = [&](int code, Qt::KeyboardModifiers modifiers = {}) {
                    QKeyEvent down(QEvent::KeyPress, code, modifiers), up(QEvent::KeyRelease, code, modifiers);
                    QCoreApplication::sendEvent(window, &down);
                    QCoreApplication::sendEvent(window, &up);
                };
                press(Qt::Key_Tab);
                press(Qt::Key_Tab);
                check(tabs->property("noteColor").toInt() == 2, "Tab does not pick the next colour");
                for (int i = 0; i < 3; ++i)
                    press(Qt::Key_Backtab, Qt::ShiftModifier);
                check(tabs->property("noteColor").toInt() == ClipStore::kNoteColors, "Shift+Tab does not go round to the last colour");
                check(tabs->property("naming").toBool(), "Tab left the note's box");
                tabs->setProperty("noteColor", 5);
                settle(window);
            }
            check(saveGrab(window, output.filePath(u"clipboard-note-colors.png"_s)), "the note's colours did not render");
            clipboard.setNote(id, u"学校 收件地址"_s, 0);
            QMetaObject::invokeMethod(page, "focusSearch");
            settle(window);
            const QString title = clipboard.items()->data(clipboard.items()->index(0), ClipModel::TitleRole).toString();
            check(title.startsWith(u"<b>学校 收件地址</b>"), "the note does not lead the entry's line");
            check(saveGrab(window, output.filePath(u"clipboard-note.png"_s)), "the noted entry did not render");
            // In a colour of the theme's own (Theme.noteColors), the rest of the line as it was.
            const QStringList palette = clipboard.items()->notePalette();
            check(palette.size() == ClipStore::kNoteColors, "the clipboard has no note colours");
            clipboard.setNote(id, u"学校 收件地址"_s, 5);
            settle(window);
            const QString blue = clipboard.items()->data(clipboard.items()->index(0), ClipModel::TitleRole).toString();
            check(palette.size() == ClipStore::kNoteColors
                    && blue.startsWith(u"<font color=\"%1\"><b>学校 收件地址</b></font>"_s.arg(QColor::fromString(palette.at(4)).name())),
                "the note is not in its colour");
            check(saveGrab(window, output.filePath(u"clipboard-note-blue.png"_s)), "the coloured note did not render");
            clipboard.setNote(id, QString(), 5); // no note, no colour
            check(store.clip(id) && store.clip(id)->noteColor == 0, "a colour stayed without its note");
            clipboard.setNote(id, u"学校 收件地址"_s, 0);
        }
        // An entry's own words changed (GitHub #267): 修改文字 in its menu puts
        // an editor where the preview is; Ctrl+Enter saves, Esc does not, and
        // words another entry has already are refused with the editor open.
        {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            const qint64 other = store.add(ClipCapture {.kind = ClipKind::Text, .text = u"another entry"_s}, now + 5);
            const qint64 id = store.add(ClipCapture {.kind = ClipKind::Text, .text = u"sk-old-key"_s}, now + 6);
            clipboard.historyChanged();
            settle(window);
            const auto findEditor = [&] { return window->findChild<QQuickItem*>(u"clipboardTextEditor"_s); };
            const auto editing = [&] { return page->property("editingId").toLongLong(); };
            const auto key = [&](int code, Qt::KeyboardModifiers modifiers, const QString& text = {}) {
                QKeyEvent press(QEvent::KeyPress, code, modifiers, text);
                QCoreApplication::sendEvent(window, &press);
                QKeyEvent release(QEvent::KeyRelease, code, modifiers, text);
                QCoreApplication::sendEvent(window, &release);
            };
            const auto type = [&](const QString& words) {
                key(Qt::Key_A, Qt::ControlModifier);
                for (const QChar c : words)
                    key(0, {}, QString(c));
            };
            const auto listed = [&] {
                for (const QVariant& item : clipboard.menuItems(0)) {
                    if (item.toMap().value(u"action"_s).toInt() == Clipboard::EditText)
                        return true;
                }
                return false;
            };
            check(listed(), "修改文字 is not in a text entry's menu");
            clipboard.trigger(0, Clipboard::EditText);
            settle(window);
            QQuickItem* const editor = findEditor();
            check(editing() == id && page->property("previewOpen").toBool() && !clipboard.previewOpen(),
                "修改文字 did not open the editor in the preview's place");
            check(editor && editor->isVisible() && window->activeFocusItem()
                    && window->activeFocusItem()->parentItem() && window->activeFocusItem()->property("text").toString() == u"sk-old-key",
                "the editor does not hold the entry's words and the keys");
            check(saveGrab(window, output.filePath(u"clipboard-edit-text.png"_s)), "the editor did not render");
            type(u"another entry"_s);
            key(Qt::Key_Return, Qt::ControlModifier);
            settle(window);
            check(editing() == id && store.clip(id)->text == u"sk-old-key"
                    && clipboard.statusText() == Clipboard::tr("已有一条内容相同的记录"),
                "another entry's words were not refused with the editor open");
            type(u"sk-new-key"_s);
            key(Qt::Key_Return, Qt::ControlModifier);
            settle(window);
            check(editing() == 0 && store.clip(id)->text == u"sk-new-key" && !page->property("previewOpen").toBool(),
                "Ctrl+Enter did not save the words and close the editor");
            check(clipboard.items()->data(clipboard.items()->index(0), ClipModel::TitleRole).toString().contains(u"sk-new-key"),
                "the list does not show the new words");
            check(saveGrab(window, output.filePath(u"clipboard-edit-saved.png"_s)), "the edited entry did not render");
            // Esc: as it was, and nothing put by for the next time.
            clipboard.trigger(0, Clipboard::EditText);
            settle(window);
            type(u"thrown away"_s);
            key(Qt::Key_Escape, {});
            settle(window);
            check(editing() == 0 && store.clip(id)->text == u"sk-new-key", "Esc did not leave the words as they were");
            clipboard.trigger(0, Clipboard::EditText);
            settle(window);
            check(window->activeFocusItem() && window->activeFocusItem()->property("text").toString() == u"sk-new-key",
                "words thrown away with Esc came back");
            // Left for the search field: put by, and there again.
            type(u"half done"_s);
            QMetaObject::invokeMethod(page, "focusSearch");
            settle(window);
            check(editing() == 0 && store.clip(id)->text == u"sk-new-key", "leaving the editor saved or kept it open");
            clipboard.trigger(0, Clipboard::EditText);
            settle(window);
            check(window->activeFocusItem() && window->activeFocusItem()->property("text").toString() == u"half done",
                "words typed and left were lost");
            key(Qt::Key_Escape, {});
            settle(window);
            std::vector<qint64> gone {id, other};
            store.remove(gone);
            clipboard.historyChanged();
            QMetaObject::invokeMethod(page, "focusSearch");
            settle(window);
        }
        // 显示搜索框 off (feedback 2026-11-08): the row keeps its buttons, the
        // field is hidden yet still takes the keys; letters search nothing,
        // arrows move through the list, and naming a group shows it again.
        {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            const std::vector<qint64> added {store.add(ClipCapture {.kind = ClipKind::Text, .text = u"第一条"_s}, now + 10),
                store.add(ClipCapture {.kind = ClipKind::Text, .text = u"第二条"_s}, now + 11)};
            clipboard.historyChanged();
            clipboard.setLayoutOptions(true, false, false);
            QMetaObject::invokeMethod(page, "focusSearch");
            settle(window);
            auto* list = visualNamed(window->contentItem(), u"clipboardEntries"_s);
            const auto press = [&](int code, const QString& text = {}) {
                QKeyEvent down(QEvent::KeyPress, code, {}, text);
                QCoreApplication::sendEvent(window, &down);
                QKeyEvent up(QEvent::KeyRelease, code, {}, text);
                QCoreApplication::sendEvent(window, &up);
            };
            check(!page->property("fieldShown").toBool() && searchField->opacity() == 0
                    && searchField->property("readOnly").toBool() && searchField->hasFocus(),
                "with the search box off the field must be hidden, read-only and still take the keys");
            for (const QChar c : u"abc"_s)
                press(0, QString(c));
            settle(window);
            check(clipboard.query().isEmpty() && searchField->property("text").toString().isEmpty(),
                "with the search box off typed letters must search nothing");
            // From the middle row ↑ moves one way or the other (flipped or not).
            if (list) list->setProperty("currentIndex", 1);
            press(Qt::Key_Up);
            settle(window);
            check(list && qAbs(list->property("currentIndex").toInt() - 1) == 1,
                "with the search box off the arrows must still move through the list");
            check(saveGrab(window, output.filePath(u"clipboard-no-search.png"_s)), "the window without a search box did not render");
            QMetaObject::invokeMethod(page, "beginGroupSearch");
            settle(window);
            check(page->property("fieldShown").toBool() && searchField->opacity() == 1 && !searchField->property("readOnly").toBool(),
                "naming a group to find must show the field even with the search box off");
            check(saveGrab(window, output.filePath(u"clipboard-no-search-group.png"_s)), "naming a group without a search box did not render");
            QMetaObject::invokeMethod(page, "cancelGroupSearch");
            settle(window);
            check(!page->property("fieldShown").toBool(), "the field must hide again once the group is named");
            clipboard.setLayoutOptions(true, false, true);
            settle(window);
            check(page->property("fieldShown").toBool() && searchField->opacity() == 1 && !searchField->property("readOnly").toBool(),
                "the search box must come back when switched on");
            std::vector<qint64> gone = added;
            store.remove(gone);
            clipboard.historyChanged();
            QMetaObject::invokeMethod(page, "focusSearch");
            settle(window);
        }
        // 简洁样式 (feedback 2026-11-30): what was copied alone. No buttons on
        // the top row, no sign on words (long ones on two lines), a picture
        // without its name or 截图 tag, no footer (its room the list's) until
        // something is said in it or rows are picked; off, all as before.
        {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            QByteArray png;
            {
                QBuffer buffer(&png);
                QImage picture(320, 180, QImage::Format_RGB32);
                picture.fill(QColor(0x2f, 0x7d, 0xd8));
                check(buffer.open(QIODevice::WriteOnly) && picture.save(&buffer, "PNG"), "the picture could not be made");
            }
            const std::vector<qint64> added {
                store.add(ClipCapture {.kind = ClipKind::Image, .imageData = png, .hash = "simple-style", .width = 320, .height = 180,
                              .source = u"Win顺 截图"_s, .screenshot = true}, now + 30),
                store.add(ClipCapture {.kind = ClipKind::Text, .text = u"篡改猴"_s, .source = u"Photos"_s}, now + 31),
                store.add(ClipCapture {.kind = ClipKind::Text,
                              .text = u"简洁样式下，一段很长的文字最多显示两行：后面放不下的部分用省略号收尾，和 Windows 自带的剪贴板一样，一眼能认出是哪一条，又不会占满整个窗口。"_s,
                              .source = u"记事本"_s}, now + 32)};
            clipboard.historyChanged();
            QMetaObject::invokeMethod(page, "focusSearch");
            settle(window);
            auto* list = visualNamed(window->contentItem(), u"clipboardEntries"_s);
            const auto shown = [&](const QString& name) { return shownNamed(window->contentItem(), name) != nullptr; };
            const auto rowPart = [&](int index, const QString& name) -> QQuickItem* {
                QQuickItem* entry = visualNamed(window->contentItem(), u"clipboardRow-"_s + QString::number(index));
                return entry ? visualNamed(entry, name) : nullptr;
            };
            const qreal listBefore = list ? list->height() : 0;
            const int windowBefore = window->height();
            check(shown(u"clipboardGroupButton"_s) && shown(u"clipboardFooter"_s) && shown(u"clipboardTextTile"_s),
                "the usual look must have its buttons, footer and signs");
            clipboard.setSimple(true);
            settle(window);
            check(!shown(u"clipboardGroupButton"_s) && !shown(u"clipboardFooter"_s) && !shown(u"shortcutsButton"_s),
                "simple: no buttons on the top row and no footer while nothing is said");
            check(!shown(u"clipboardTextTile"_s), "simple: words must have no sign");
            // As many rows as before in a window shorter by the footer; one sized by hand keeps its height, the list taller.
            check(list && (window->height() < windowBefore || list->height() > listBefore),
                "simple: the footer's room must go (a shorter window, or a taller list)");
            QQuickItem* longTitle = rowPart(0, u"clipboardRowTitle"_s);
            QQuickItem* shortTitle = rowPart(1, u"clipboardRowTitle"_s);
            QQuickItem* pictureTitle = rowPart(2, u"clipboardRowTitle"_s);
            check(longTitle && longTitle->property("lineCount").toInt() == 2 && longTitle->property("truncated").toBool(),
                "simple: long words must take two lines, the rest elided");
            check(shortTitle && shortTitle->isVisible() && shortTitle->property("lineCount").toInt() == 1,
                "simple: short words stay one line");
            check(pictureTitle && !pictureTitle->isVisible(), "simple: a picture must show without its name");
            check(!rowPart(0, u"clipboardRowFormula"_s) && !rowPart(2, u"clipboardRowFormula"_s),
                "ordinary text and picture rows should not create a formula renderer");
            check(saveGrab(window, output.filePath(u"clipboard-simple.png"_s)), "the simple look did not render");
            clipboard.setRowOptions(u"select"_s, u"small"_s, SystemTheme::uiSize());
            settle(window);
            QQuickItem* pictureRow = visualNamed(window->contentItem(), u"clipboardRow-2"_s);
            QQuickItem* wordsRow = visualNamed(window->contentItem(), u"clipboardRow-1"_s);
            QQuickItem* thumbnail = rowPart(2, u"clipboardThumbnail"_s);
            check(pictureRow && wordsRow && pictureRow->height() == wordsRow->height(), "simple + small: a picture's row as high as words'");
            check(thumbnail && thumbnail->height() > 32, "simple + small: the thumbnail as high as its row allows, not an icon's");
            check(saveGrab(window, output.filePath(u"clipboard-simple-small.png"_s)), "the simple look with small pictures did not render");
            clipboard.setRowOptions(u"select"_s, u"standard"_s, SystemTheme::uiSize());
            // Something said: the footer comes for it, its room taken from the list.
            const qreal listQuiet = list ? list->height() : 0;
            clipboard.setPinnedFirst(!clipboard.pinnedFirst());
            settle(window);
            check(shown(u"clipboardFooter"_s) && list && list->height() < listQuiet,
                "simple: a passing message must bring the footer, out of the list's room");
            clipboard.setPinnedFirst(!clipboard.pinnedFirst());
            pump(3200); // the message passes (3 s)
            settle(window);
            check(!shown(u"clipboardFooter"_s) && list && list->height() == listQuiet,
                "simple: the footer must go again once the message has passed");
            clipboard.toggleSelected(0);
            settle(window);
            check(shown(u"clipboardFooter"_s), "simple: picked rows must bring the footer (what joins them)");
            clipboard.clearSelection();
            clipboard.setSimple(false);
            settle(window);
            check(shown(u"clipboardGroupButton"_s) && shown(u"clipboardFooter"_s) && shown(u"clipboardTextTile"_s)
                    && pictureTitle && pictureTitle->isVisible(),
                "switched off, the usual look must come back");
            std::vector<qint64> gone = added;
            store.remove(gone);
            clipboard.historyChanged();
            QMetaObject::invokeMethod(page, "focusSearch");
            settle(window);
        }
        // A formula 公式识别 copied (GitHub #514): listed drawn where words show
        // their first line (not its code), the form it was copied in where a
        // text's count of letters is; the preview shows it over its source
        // and says the form too. A long one fits the row's width.
        {
            // As 公式识别 draws a look: 11 pt letters 3 times over, black on
            // white, a small margin around.
            const auto drawnLook = [&](ClipCapture& capture, const QString& formula) {
                QFont font(u"Cambria Math"_s);
                font.setPixelSize(44);
                const QRect bounds = QFontMetrics(font).boundingRect(formula).adjusted(-6, -6, 6, 6);
                QImage drawn(bounds.size(), QImage::Format_RGB32);
                drawn.fill(Qt::white);
                QPainter painter(&drawn);
                painter.setRenderHint(QPainter::TextAntialiasing);
                painter.setFont(font);
                painter.setPen(Qt::black);
                painter.drawText(-bounds.left(), -bounds.top(), formula);
                painter.end();
                QBuffer buffer(&capture.look);
                check(buffer.open(QIODevice::WriteOnly) && drawn.save(&buffer, "PNG"), "the formula's picture could not be made");
                capture.width = drawn.width();
                capture.height = drawn.height();
            };
            ClipCapture copied {.kind = ClipKind::Text, .text = u"E = mc^{2}"_s, .source = u"Win顺"_s};
            drawnLook(copied, u"E = mc²"_s);
            copied.formula = ClipFormula::Latex;
            ClipCapture longer {.kind = ClipKind::Text,
                .text = u"$$\n\\Delta C_{\\mathrm{GAIN},t} = \\sum_i \\left[A_{i,t} \\times \\left(1 - CC_{\\mathrm{E},i,t}\\right)\\right] \\times \\frac{44}{12}\n$$"_s,
                .source = u"Win顺"_s};
            drawnLook(longer, u"ΔC₍GAIN,t₎ = Σᵢ [Aᵢ,ₜ × (1 − CC₍E,i,t₎) × Δc₍BIOM,i,t₎] × 44⁄12"_s);
            longer.formula = ClipFormula::Markdown;
            const qint64 longId = store.add(longer, QDateTime::currentMSecsSinceEpoch() + 39);
            const qint64 id = store.add(copied, QDateTime::currentMSecsSinceEpoch() + 40);
            for (int wait = 0; wait < 60 && (store.imagePending(id) || store.imagePending(longId)); ++wait)
                pump(50);
            check(!store.imagePending(id) && !store.imagePending(longId), "the formula's picture was not written");
            clipboard.historyChanged();
            QMetaObject::invokeMethod(page, "focusSearch");
            settle(window);
            QQuickItem* entry = visualNamed(window->contentItem(), u"clipboardRow-0"_s);
            QQuickItem* drawn = entry ? visualNamed(entry, u"clipboardFormula"_s) : nullptr;
            QQuickItem* title = entry ? visualNamed(entry, u"clipboardRowTitle"_s) : nullptr;
            QQuickItem* thumbnail = entry ? visualNamed(entry, u"clipboardThumbnail"_s) : nullptr;
            QQuickItem* detail = entry ? visualNamed(entry, u"clipboardRowDetail"_s) : nullptr;
            const QString form = ClipModel::formulaName(ClipFormula::Latex);
            check(drawn && drawn->isVisible() && drawn->property("status").toInt() == 1 && title && !title->isVisible()
                    && thumbnail && !thumbnail->isVisible(),
                "a formula must be listed drawn where words show their first line, not as its code");
            check(detail && detail->property("text").toString().endsWith(form)
                    && !detail->property("text").toString().contains(u"字"_s),
                "a formula's row must say its form, not its count of letters");
            QQuickItem* longEntry = visualNamed(window->contentItem(), u"clipboardRow-1"_s);
            QQuickItem* longDrawn = longEntry ? visualNamed(longEntry, u"clipboardFormula"_s) : nullptr;
            QQuickItem* longLine = longEntry ? visualNamed(longEntry, u"clipboardRowFormula"_s) : nullptr;
            const int rowHeight = page->property("rowHeight").toInt();
            const auto* metrics = page->property("metrics").value<QObject*>();
            check(longDrawn && longLine && metrics && longDrawn->property("status").toInt() == 1
                    && (longDrawn->width() <= longEntry->property("textRoom").toReal() + 0.5 || longLine->property("cut").toBool())
                    && longEntry->property("formulaLetters").toReal() >= metrics->property("uiCaption").toReal()
                    && longEntry->height() >= rowHeight && longEntry->height() <= page->property("pictureRowHeight").toInt()
                    && entry->height() >= rowHeight,
                "a long formula must fit the row's width or be cut short, its letters no smaller than the detail line's, "
                "its row from a text's height to a picture's");
            const QVariantMap shownPreview = clipboard.preview(0);
            check(!shownPreview.value(u"look"_s).toString().isEmpty() && shownPreview.value(u"text"_s).toString() == copied.text
                    && shownPreview.value(u"size"_s).toString().startsWith(form + u" · "_s),
                "a formula's preview must show it drawn over its source, and its form");
            check(saveGrab(window, output.filePath(u"clipboard-formula.png"_s)), "the formula's row did not render");
            QMetaObject::invokeMethod(page, "togglePreview", Q_ARG(QVariant, QVariant(0)));
            settle(window, 3);
            check(page->property("previewOpen").toBool() && saveGrab(window, output.filePath(u"clipboard-formula-preview.png"_s)),
                "the formula's preview did not render");
            // Simulate a background completion first on the neighbouring
            // entry, then on the entry the preview actually shows.
            const auto revision = [&] { return page->property("previewRevision").toInt(); };
            const int before = revision();
            clipboard.items()->pictureRead(clipboard.items()->idAt(1));
            check(revision() == before, "an unrelated row rebuilt the open preview");
            clipboard.items()->pictureRead(clipboard.items()->idAt(0));
            check(revision() == before + 1, "the open preview missed a change to its own row");
            QMetaObject::invokeMethod(page, "togglePreview", Q_ARG(QVariant, QVariant(0)));
            std::vector<qint64> gone {id, longId};
            store.remove(gone);
            clipboard.historyChanged();
            QMetaObject::invokeMethod(page, "focusSearch");
            settle(window);
        }
        // A screenshot recorded by Win顺 itself (GitHub #862): sourcePath uses
        // native separators so Windows returns WinShun.exe's own icon rather
        // than falling back to the generic blank .exe icon.
        {
            QImage shot(320, 180, QImage::Format_RGB32);
            shot.fill(QColor(0x22, 0x55, 0x99));
            const qint64 beforeId = store.clips().empty() ? 0 : store.clips().front().id;
            clipboard.recordImage(shot, {}, true, u"截图中的文字"_s);
            qint64 shotId = 0;
            for (int wait = 0; wait < 80; ++wait) {
                if (!store.clips().empty() && store.clips().front().id != beforeId) {
                    shotId = store.clips().front().id;
                    if (!store.imagePending(shotId))
                        break;
                }
                pump(50);
            }
            const Clip* recorded = shotId > 0 ? store.clip(shotId) : nullptr;
            const QString expectedExe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
            check(recorded && recorded->screenshot && recorded->sourcePath == expectedExe && !recorded->sourcePath.contains(u'/'),
                "a recorded Win顺 screenshot must store native separators in sourcePath");
            const QVariantMap shotPreview = clipboard.preview(0);
            check(shotPreview.value(u"sourceIcon"_s).toString().startsWith(u"image://fileicon/file/"_s),
                "a recorded Win顺 screenshot must ask for WinShun.exe's own icon");
            QMetaObject::invokeMethod(page, "togglePreview", Q_ARG(QVariant, QVariant(0)));
            settle(window, 6);
            check(page->property("previewOpen").toBool()
                    && saveGrab(window, output.filePath(u"clipboard-screenshot-preview.png"_s)),
                "the screenshot preview did not render");
            QMetaObject::invokeMethod(page, "togglePreview", Q_ARG(QVariant, QVariant(0)));
            if (shotId > 0) {
                store.remove(std::array {shotId});
                clipboard.historyChanged();
            }
            QMetaObject::invokeMethod(page, "focusSearch");
            settle(window);
        }
        // The tab it opens on (GitHub #404): 全部 as before, a group chosen in
        // the settings or in its tab's menu, or the one it was left on.
        {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            const qint64 work = store.addGroup(u"常用回复"_s);
            const qint64 entry = store.add(ClipCapture {.kind = ClipKind::Text, .text = u"收到，马上处理"_s}, now + 20);
            store.setGroup(std::array {entry}, work);
            clipboard.historyChanged();
            const auto indexOf = [&](qint64 group) {
                const QVariantList tabs = clipboard.categories();
                for (int i = 0; i < tabs.size(); ++i)
                    if (tabs[i].toMap().value(u"group"_s).toLongLong() == group)
                        return i;
                return -1;
            };
            const int workTab = indexOf(work);
            const auto reopen = [&] {
                clipboard.handleHidden();
                clipboard.handleShown();
                settle(window);
            };
            check(workTab > 0, "a new group must have a tab");
            clipboard.setCategory(workTab);
            reopen();
            check(clipboard.category() == 0, "by default the clipboard must open on 全部 whatever tab it was left on");

            const QString workKey = u"group:"_s + QString::number(work);
            const QVariantList choices = clipboard.openTabChoices();
            const auto choice = [&](int i, const char* field) { return choices.value(i).toMap().value(QString::fromLatin1(field)).toString(); };
            check(choices.size() == clipboard.categories().size() + 1 && choice(0, "value") == u"all" && choice(1, "value") == u"last"
                    && choice(1, "text") == u"上次看的" && choice(workTab + 1, "value") == workKey && choice(workTab + 1, "text") == u"常用回复",
                "the settings must offer 全部, 上次看的 and then every tab, groups by their names");

            clipboard.setOpenTab(workKey);
            reopen();
            check(clipboard.category() == workTab && clipboard.items()->count() == 1,
                "a group chosen in the settings must be the tab the clipboard opens on");
            check(saveGrab(window, output.filePath(u"clipboard-open-tab.png"_s)), "the clipboard opened on a group did not render");

            clipboard.setOpenTab(u"last"_s);
            clipboard.setCategory(1); // 固定
            reopen();
            store.flush();
            check(clipboard.category() == 1 && store.value(u"lastTab"_s) == u"pinned",
                "上次看的 must open on the tab it was left on, and keep it for the next run");

            // Legacy type openTab ("links") migrates to 全部 + typeFilter("links").
            clipboard.setOpenTab(u"links"_s);
            reopen();
            check(clipboard.category() == 0 && clipboard.typeFilter() == u"links"_s,
                "legacy type openTab must open 全部 with that type filter active");
            clipboard.setOpenTab(u"all"_s);
            reopen();
            check(clipboard.category() == 0 && clipboard.typeFilter() == u"all"_s,
                "opening on 全部 must reset the type filter");

            QString told;
            const auto connection = QObject::connect(&clipboard, &Clipboard::openTabChosen, [&](const QString& key) { told = key; });
            QVariantList menu = clipboard.categoryMenuItems(workTab);
            check(!menu.isEmpty() && menu.first().toMap().value(u"action"_s).toInt() == Clipboard::OpenHere
                    && !menu.first().toMap().value(u"checked"_s).toBool() && menu.size() == 4,
                "a group's tab menu must start with 打开时显示这里, then rename and remove");
            check(clipboard.categoryMenuItems(0).size() == 1,
                "全部 must have 打开时显示这里 alone in its menu");
            const QVariantList pinnedMenu = clipboard.categoryMenuItems(indexOf(ClipStore::kPinned));
            check(pinnedMenu.size() == 3 && pinnedMenu.value(2).toMap().value(u"action"_s).toInt() == Clipboard::HideTab,
                "固定 must offer 隐藏 like the other built-in tabs");
            // Through the tab's own menu, as a right click opens it and a click picks the entry.
            const QPoint at = window->mapToGlobal(QPoint(200, 60));
            check(QMetaObject::invokeMethod(page, "openCategoryMenu", Q_ARG(QVariant, QVariant(workTab)), Q_ARG(QVariant, QVariant(QPointF(at)))),
                "a group's tab menu did not open");
            if (auto* tabMenu = qobject_cast<QQuickWindow*>(page->property("contextMenu").value<QObject*>())) {
                settle(tabMenu);
                check(saveGrab(tabMenu, output.filePath(u"clipboard-tab-menu.png"_s)), "a group's tab menu did not render");
                QMetaObject::invokeMethod(tabMenu, "triggered", Q_ARG(int, workTab), Q_ARG(int, Clipboard::OpenHere));
                QMetaObject::invokeMethod(tabMenu, "dismiss");
                settle(window);
            } else {
                check(false, "the production tab menu is missing");
            }
            menu = clipboard.categoryMenuItems(workTab);
            check(told == workKey && clipboard.openTab() == workKey && menu.first().toMap().value(u"checked"_s).toBool(),
                "打开时显示这里 must choose that tab, tell the settings and be checked afterwards");
            clipboard.triggerCategory(workTab, Clipboard::OpenHere);
            check(told == u"all" && clipboard.openTab() == u"all", "打开时显示这里 picked again must go back to 全部");
            QObject::disconnect(connection);

            clipboard.setOpenTab(workKey);
            store.removeGroup(work);
            clipboard.historyChanged();
            reopen();
            check(clipboard.category() == 0, "a chosen group since removed must open on 全部");
            store.discardImages(std::array {entry});
            clipboard.setOpenTab(u"all"_s);
            reopen();
            QMetaObject::invokeMethod(page, "focusSearch");
        }
        settle(window);
        say(u"clipboard search logo: shared SVG loaded; spacing, focus and both header positions checked"_s);
    } else {
        check(false, "clipboard search logo and field must be present");
    }
    if (mode == ClipboardCheck::Rows) {
        check(!watcher.running(), "row probe must not capture the native clipboard");
        window->hide();
        return ok;
    }
    if (mode == ClipboardCheck::Sizing) {
        const bool passed = checkClipboardSizing(window, clipboard, placement, store, page, output);
        check(!watcher.running(), "sizing probe must never capture or write the native clipboard");
        window->hide();
        return ok && passed;
    }
    const auto mouse = [&](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons held) {
        QMouseEvent event(type, at, window->mapToGlobal(at.toPoint()), button, held, {});
        QCoreApplication::sendEvent(window, &event);
    };
    const QPointF at = row->mapToScene(QPointF(130, row->height() / 2));
    mouse(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, at, Qt::LeftButton, {});
    check(!page->property("previewOpen").toBool(), "first click widened the window before a possible double click");
    mouse(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
    mouse(QEvent::MouseButtonDblClick, at, Qt::LeftButton, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, at, Qt::LeftButton, {});
    pump(QGuiApplication::styleHints()->mouseDoubleClickInterval() + 80);
    check(!clipboard.previewOpen() && !page->property("previewOpen").toBool(), "double click opened or remembered a preview");
    check(clipboard.statusText() == Clipboard::tr("这些文件已经不存在了"), "double click did not reach the file paste handler");
    check(checkClipboardSizing(window, clipboard, placement, store, page, output), "clipboard sizing regression");
    showOffScreen(window);
    settle(window);
    check(saveGrab(window, output.filePath(u"clipboard-resized.png"_s)), "clipboard window did not render");
    {
        const QString words = u"历史里选中的文字，直接发送。"_s;
        store.add(ClipCapture {.kind = ClipKind::Text, .text = words}, QDateTime::currentMSecsSinceEpoch() + 1);
        clipboard.historyChanged();
        int setup = 0;
        QString sent;
        QStringList sentFiles;
        const auto setupConnection = QObject::connect(&clipboard, &Clipboard::lanSendSetupRequested, &clipboard, [&] { ++setup; });
        const auto sendConnection = QObject::connect(&clipboard, &Clipboard::lanSendRequested, &clipboard,
            [&](const QString& text, const QStringList& files) { sent = text; sentFiles = files; });
        clipboard.trigger(0, Clipboard::SendLan);
        check(setup == 1 && sent.isEmpty(), "disabled plugin did not offer setup");
        clipboard.setLanSendAvailable(true);
        settle(window);
        check(QMetaObject::invokeMethod(page, "openContextMenu", Q_ARG(QVariant, QVariant(0)), Q_ARG(QVariant, QVariant())),
            "clipboard context menu did not open");
        auto* menu = qobject_cast<QQuickWindow*>(page->property("contextMenu").value<QObject*>());
        if (menu) {
            settle(menu);
            check(saveGrab(menu, output.filePath(u"clipboard-send-menu.png"_s)), "send menu did not render");
            QMetaObject::invokeMethod(menu, "triggered", Q_ARG(int, 0), Q_ARG(int, Clipboard::SendLan));
            QMetaObject::invokeMethod(menu, "dismiss");
        } else {
            check(false, "production send menu is missing");
        }
        check(sent == words && sentFiles.isEmpty(), "menu did not send the chosen history text");
        QObject::disconnect(setupConnection);
        QObject::disconnect(sendConnection);
    }
    {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const qint64 multiId = store.add(ClipCapture {.kind = ClipKind::Text, .text = u"Unified stat\r\nlog guard\r\n"_s}, now + 2);
        const qint64 linkId = store.add(ClipCapture {.kind = ClipKind::Link, .text = u"https://example.com"_s}, now + 3);
        clipboard.historyChanged();
        const auto hasTranslate = [&](int row) {
            for (const QVariant& item : clipboard.menuItems(row)) {
                if (item.toMap().value(u"action"_s).toInt() == Clipboard::TranslateText)
                    return true;
            }
            return false;
        };
        const int multiRow = clipboard.items()->rowOf(multiId);
        const int linkRow = clipboard.items()->rowOf(linkId);
        check(multiRow >= 0 && linkRow >= 0, "translate fixture rows missing");
        check(!hasTranslate(multiRow), "translate offered while no translator is enabled");
        clipboard.setTranslateAvailable(true);
        check(hasTranslate(multiRow), "translate missing for unmasked text entry");
        check(!hasTranslate(linkRow), "translate unexpectedly offered for link entry");
        QString translated;
        const auto trConn = QObject::connect(&clipboard, &Clipboard::translateTextRequested, &clipboard,
            [&](const QString& text) { translated = text; });
        settle(window);
        check(QMetaObject::invokeMethod(page, "openContextMenu", Q_ARG(QVariant, QVariant(multiRow)), Q_ARG(QVariant, QVariant())),
            "clipboard translate context menu did not open");
        if (auto* menu = qobject_cast<QQuickWindow*>(page->property("contextMenu").value<QObject*>())) {
            settle(menu);
            check(saveGrab(menu, output.filePath(u"clipboard-translate-menu.png"_s)), "translate menu did not render");
            QMetaObject::invokeMethod(menu, "triggered", Q_ARG(int, multiRow), Q_ARG(int, Clipboard::TranslateText));
            QMetaObject::invokeMethod(menu, "dismiss");
        } else {
            check(false, "production translate menu is missing");
        }
        check(translated == u"Unified stat log guard"_s, "translate did not emit normalized text");
        // Masked entries and multi-selection must not offer translate.
        const std::array<qint64, 1> maskedIds {multiId};
        store.setMasked(maskedIds, true);
        clipboard.historyChanged();
        check(!hasTranslate(clipboard.items()->rowOf(multiId)), "translate offered for masked text");
        store.setMasked(maskedIds, false);
        clipboard.historyChanged();
        clipboard.toggleSelected(0);
        clipboard.toggleSelected(1);
        check(!hasTranslate(0), "translate offered for multi-selection");
        clipboard.clearSelection();
        clipboard.setTranslateAvailable(false);
        QObject::disconnect(trConn);
    }
    {
        // #137: own-window browsing uses the actual QML selection and wraps
        // without the external-target hold's release-to-paste hint.
        auto* entries = visualNamed(window->contentItem(), u"clipboardEntries"_s);
        check(entries && entries->property("count").toInt() >= 2, "browse fixture needs multiple entries");
        if (entries) {
            QMetaObject::invokeMethod(page, "selectFirst");
            const int count = entries->property("count").toInt();
            const QString before = clipboard.statusText();
            for (int i = 1; i <= count + 2; ++i) {
                emit clipboard.browseStepRequested();
                check(entries->property("currentIndex").toInt() == i % count, "hotkey browsing did not cycle rows");
            }
            check(!clipboard.holdHint() && clipboard.statusText() == before, "browsing started a paste or a release hint");
            say(u"clipboard browse hotkey: production QML cycles and wraps without a release paste"_s);
        }
    }
    {
        // The tabs' row now holds 全部, 固定 and custom groups (content types live
        // in the orthogonal filter button): a tab dragged over another changes
        // places, 固定 can be hidden and shown again from another tab's menu,
        // and 全部 stays first and cannot be hidden (Clipboard::moveTab,
        // hideTab, restoreTab; kept in the state's "tabs").
        const qint64 made = clipboard.addGroup(u"演示分组"_s);
        const qint64 second = clipboard.addGroup(u"第二分组"_s);
        clipboard.handleShown();
        settle(window);
        const auto titles = [&] {
            QStringList names;
            for (const QVariant& c : clipboard.categories())
                names.append(c.toMap().value(u"title"_s).toString());
            return names;
        };
        QStringList tabsRow = titles();
        const int pinnedAt = int(tabsRow.indexOf(u"固定"_s));
        const int demoAt = int(tabsRow.indexOf(u"演示分组"_s));
        check(made > 0 && second > 0 && pinnedAt == 1 && demoAt == 2
                && tabsRow.first() == u"全部"_s && tabsRow.last() == u"第二分组"_s,
            "the tabs must come out as 全部 first, 固定 then custom groups");
        clipboard.moveTab(pinnedAt, demoAt);
        settle(window);
        tabsRow = titles();
        check(tabsRow.indexOf(u"固定"_s) == 2 && tabsRow.indexOf(u"演示分组"_s) == 1,
            "a dragged tab did not change places");
        check(tabsRow.first() == u"全部"_s && tabsRow.last() == u"第二分组"_s,
            "moving a tab disturbed the ends of the row");
        // Held with the mouse and taken back over 演示分组, as the user does it
        // (ClipTabs' drag: slotAt, dragTo, endDrag).
        const auto tabChip = [&](int i) { return visualNamed(window->contentItem(), u"clipTab%1"_s.arg(i)); };
        QQuickItem* pinnedChip = tabChip(2);
        QQuickItem* demoChip = tabChip(1);
        check(pinnedChip && demoChip, "the tab chips are not there to drag");
        if (pinnedChip && demoChip) {
            const QPointF start = pinnedChip->mapToScene(QPointF(pinnedChip->width() / 2, pinnedChip->height() / 2));
            const QPointF end = demoChip->mapToScene(QPointF(demoChip->width() / 2 - 6, demoChip->height() / 2));
            const qreal demoLeft = demoChip->mapToScene(QPointF(0, 0)).x();
            const qreal pinnedRight = pinnedChip->mapToScene(QPointF(pinnedChip->width(), 0)).x();
            systemMouse(window, QEvent::MouseButtonPress, start);
            for (int step = 1; step <= 8; ++step) {
                systemMouse(window, QEvent::MouseMove, start + (end - start) * step / 8.0);
                QCoreApplication::processEvents();
            }
            settle(window, 2);
            // In hand: a copy of the chip under the pointer, its own place
            // left empty (ClipTabs' ghost).
            auto* ghost = visualNamed(window->contentItem(), u"clipTabGhost"_s);
            check(ghost && ghost->isVisible(), "the dragged tab is not in hand");
            check(pinnedChip->opacity() == 0, "the dragged tab's own chip must not show while it is in hand");
            // The tab it is dragged before makes way: it stands where the
            // one in hand was, the gap left for it as wide as that one.
            pump(200); // the tabs' 120 ms
            const qreal gapMade = demoChip->mapToScene(QPointF(0, 0)).x() - demoLeft;
            check(std::abs(demoChip->mapToScene(QPointF(demoChip->width(), 0)).x() - pinnedRight) <= 1
                    && gapMade >= pinnedChip->width(),
                "the tab dragged over did not make way for the one in hand");
            if (ghost) {
                const QPointF inHand = ghost->mapToScene(QPointF(ghost->width() / 2, ghost->height() / 2));
                check(std::abs(inHand.x() - end.x()) <= 24 && std::abs(inHand.y() - end.y()) <= 24,
                    "the tab in hand did not follow the pointer");
                check(saveGrab(window, output.filePath(u"clipboard-tab-drag.png"_s)), "the tab in hand did not render");
            }
            systemMouse(window, QEvent::MouseButtonRelease, end);
            // Let go, it slides into the gap (ClipTabs' settling, 120 ms) and
            // is put there: where it slid to is where its chip then stands.
            QQuickItem* tabsItem = visualNamed(window->contentItem(), u"clipTabs"_s);
            const bool slides = tabsItem && tabsItem->property("settling").toBool();
            if (!slides)
                say(u"clipboard tabs: no slide into the gap (Windows' animations are off)"_s);
            pump(300);
            settle(window);
            check(ghost && !ghost->isVisible(), "the tab in hand stayed after it was let go");
            if (QQuickItem* landed = slides ? tabChip(1) : nullptr) {
                const qreal slidTo = tabsItem->property("settleX").toReal();
                check(std::abs(landed->mapToItem(tabsItem, QPointF(0, 0)).x() - slidTo) <= 1,
                    "the tab slid to another place than the one it was put in");
            }
            tabsRow = titles();
            check(tabsRow.indexOf(u"固定"_s) == 1 && tabsRow.indexOf(u"演示分组"_s) == 2,
                "a tab dragged with the mouse did not change places");
            check(tabsRow.first() == u"全部"_s && tabsRow.last() == u"第二分组"_s,
                "a mouse drag disturbed the ends of the row");
        }
        const auto hasAction = [&](const QVariantList& menu, int from, int to = -1) {
            for (const QVariant& item : menu) {
                const int action = item.toMap().value(u"action"_s).toInt();
                if (to < 0 ? action == from : action >= from && action < to)
                    return true;
            }
            return false;
        };
        const int hideIdx = int(tabsRow.indexOf(u"固定"_s));
        check(hideIdx > 0 && hasAction(clipboard.categoryMenuItems(hideIdx), Clipboard::HideTab),
            "固定's menu must offer 隐藏");
        check(!hasAction(clipboard.categoryMenuItems(0), Clipboard::HideTab),
            "全部 must not be offered to be hidden");
        const auto openTabMenu = [&](int category) -> QQuickWindow* {
            const QPointF at(200, 60);
            if (!QMetaObject::invokeMethod(page, "openCategoryMenu", Q_ARG(QVariant, QVariant(category)),
                    Q_ARG(QVariant, QVariant(at))))
                return nullptr;
            auto* menu = qobject_cast<QQuickWindow*>(page->property("contextMenu").value<QObject*>());
            if (menu)
                settle(menu);
            return menu;
        };
        // The tab the window opens on, put away: it opens on 全部 again.
        clipboard.setOpenTab(u"pinned"_s);
        if (auto* menu = openTabMenu(hideIdx)) {
            check(saveGrab(menu, output.filePath(u"clipboard-tab-hide-menu.png"_s)), "the tab's menu did not render");
            QMetaObject::invokeMethod(menu, "triggered", Q_ARG(int, hideIdx), Q_ARG(int, Clipboard::HideTab));
            QMetaObject::invokeMethod(menu, "dismiss");
            settle(window);
        } else {
            check(false, "固定's menu did not open");
        }
        tabsRow = titles();
        check(!tabsRow.contains(u"固定"_s), "a hidden tab must leave the row");
        const int groupIdx = int(tabsRow.indexOf(u"演示分组"_s));
        const QVariantList groupMenu = clipboard.categoryMenuItems(groupIdx);
        check(hasAction(groupMenu, Clipboard::ShowTab, Clipboard::ShowTab + 16) && hasAction(groupMenu, Clipboard::RemoveGroup),
            "a group's menu must offer the put-away tab back too, after its own entries");
        check(clipboard.openTab() == u"all"_s, "the tab the window opens on was put away: it must open on 全部");
        if (auto* menu = openTabMenu(groupIdx)) {
            check(saveGrab(menu, output.filePath(u"clipboard-tab-show-menu.png"_s)), "the menu with 显示 did not render");
            QMetaObject::invokeMethod(menu, "triggered", Q_ARG(int, groupIdx), Q_ARG(int, Clipboard::ShowTab));
            QMetaObject::invokeMethod(menu, "dismiss");
            settle(window);
        } else {
            check(false, "the menu offering the put-away tab back did not open");
        }
        tabsRow = titles();
        check(tabsRow.indexOf(u"固定"_s) > 0 && tabsRow.indexOf(u"固定"_s) < tabsRow.indexOf(u"演示分组"_s),
            "a shown tab must come back to its place in the row");
        check(!hasAction(clipboard.categoryMenuItems(int(tabsRow.indexOf(u"演示分组"_s))), Clipboard::HideTab),
            "a group's menu must not offer 隐藏 (删除分组 takes it away)");
        check(saveGrab(window, output.filePath(u"clipboard-tabs.png"_s)), "the reworked tab row did not render");
        store.removeGroup(second);
        store.removeGroup(made);
        clipboard.historyChanged();
    }
    check(!watcher.running(), "fixture must never start the native clipboard writer");
    window->hide();
    say(u"clipboard double-click preview and list resizing: real QML, temporary history; native clipboard untouched"_s);
    return ok;
}

bool checkClipboardHoldPick(QQmlEngine* engine, const QDir& output)
{
    QTemporaryDir temporary;
    ClipStore store(temporary.filePath(u"history"_s));
    bool ok = true;
    const auto check = [&](bool condition, const char* reason) {
        ok = condition && ok;
        if (!condition) qWarning("clipboard hold pick regression: %s", reason);
    };
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) { check(false, "temporary history could not open"); return false; }
    // Newest first: row 0 is 第 1 条.
    const QStringList words {u"第 1 条：会议室在三楼"_s, u"第 2 条：下午三点开会"_s, u"第 3 条：带上笔记本"_s,
        u"第 4 条：记得订午饭"_s, u"第 5 条：周五交周报"_s};
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (qsizetype i = words.size() - 1; i >= 0; --i)
        store.add(ClipCapture {.kind = ClipKind::Text, .text = words[i], .source = u"记事本"_s}, now - 1000 * i);

    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    PasteWriteProbe::hold(clipboard);
    clipboard.setNumberKeys(u"ctrl"_s);
    clipboard.setListWidth(360);
    clipboard.setRowOptions(u"paste"_s, u"standard"_s, SystemTheme::uiSize()); // 单击粘贴: a click pastes, unless held
    clipboard.setActive(true);
    clipboard.handleShown();
    Placement placement(temporary.filePath(u"state.ini"_s), u"Clipboard"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"ClipboardWindow"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"placement"_s, QVariant::fromValue(&placement)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << "clipboard hold pick regression:" << component.errorString(); return false; }
    window->create();
    frame.setWindow(window);
    placement.setWindow(window);
    placement.enableWindowSizing();
    showOffScreen(window);
    clipboard.handlePlaced();
    clipboard.setSeen(true);
    settle(window);
    auto* page = visualNamed(window->contentItem(), u"clipboardPage"_s);
    if (!page || !visualNamed(window->contentItem(), u"clipboardRow-4"_s)) { check(false, "production clipboard rows missing"); return false; }

    // Capture the five meeting notes before the formatting checks add whitespace samples.
    clipboard.setLayoutOptions(true, false, false);
    settle(window);
    check(page->property("directDigits").toBool() && saveGrab(window, output.filePath(u"clipboard-quick-paste.png"_s)),
        "quick paste with numbered meeting notes did not render");
    clipboard.setLayoutOptions(true, false, true);
    settle(window);

    int picks = 0;
    int interrupted = 0;
    QObject::connect(&clipboard, &Clipboard::holdPicked, &clipboard, [&picks] { ++picks; });
    QObject::connect(&clipboard, &Clipboard::holdInterrupted, &clipboard, [&interrupted] { ++interrupted; });
    const auto key = [&](int code, Qt::KeyboardModifiers modifiers) {
        QMetaObject::invokeMethod(page, "focusSearch"); // the keys go to the search field, as the window's do
        QKeyEvent down(QEvent::KeyPress, code, modifiers), up(QEvent::KeyRelease, code, modifiers);
        QCoreApplication::sendEvent(window, &down);
        QCoreApplication::sendEvent(window, &up);
        settle(window);
    };
    const auto click = [&](int row, Qt::KeyboardModifiers modifiers) {
        auto* item = visualNamed(window->contentItem(), u"clipboardRow-%1"_s.arg(row));
        if (!item)
            return false;
        const QPointF at = item->mapToScene({item->width() * 0.3, item->height() / 2});
        QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, modifiers);
        QCoreApplication::sendEvent(window, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, modifiers);
        QCoreApplication::sendEvent(window, &release);
        settle(window);
        return true;
    };
    const auto pasting = [&] { return PasteWriteProbe::pending(clipboard); };
    const auto state = [&](const char* when) {
        qInfo("clipboard hold pick %s: picks %d, held row %d, picked rows %d, pasting %d, holding %d", when, picks,
            clipboard.heldRow(), clipboard.items()->selectedCount(), int(pasting()), int(clipboard.holding()));
    };
    const auto taken = [&] { return PasteWriteProbe::takeWrite(clipboard).text; };

    // Not held: Ctrl+2 pastes the second row at once, as ever.
    check(!clipboard.holding(), "held before the hotkey was");
    key(Qt::Key_2, Qt::ControlModifier);
    check(taken() == words[1], "Ctrl+2 without the hold did not paste the second row at once");

    // Held: Ctrl+3 picks the third row; nothing goes until it is let go.
    clipboard.beginSteps(u"Ctrl"_s);
    check(clipboard.holding(), "the hold is not said to the page");
    key(Qt::Key_3, Qt::ControlModifier);
    state("after Ctrl+3");
    check(picks == 1 && !pasting() && clipboard.heldRow() == 2 && clipboard.holdHint(),
        "held, Ctrl+3 pasted at once or did not pick the third row");
    check(saveGrab(window, output.filePath(u"clipboard-hold-pick.png"_s)), "the window did not render");
    check(clipboard.finishSteps() && taken() == words[2] && !clipboard.holding(), "letting go did not paste the row Ctrl+3 picked");

    // Held: Ctrl+click two rows, then let go: both, joined as Enter joins them.
    clipboard.beginSteps(u"Ctrl"_s);
    check(click(1, Qt::ControlModifier) && click(3, Qt::ControlModifier), "the rows could not be clicked");
    state("after two Ctrl+clicks");
    check(picks == 3 && !pasting() && clipboard.items()->selectedCount() == 2, "held, Ctrl+click did not pick the rows");
    const QString joined = clipboard.finishSteps() ? taken() : QString();
    check(joined.contains(words[1]) && joined.contains(words[3]) && !joined.contains(words[0]),
        "letting go did not paste the two rows Ctrl+click picked");
    clipboard.clearSelection();

    // Held: a plain click, which pastes at once with 单击粘贴, picks the row instead.
    clipboard.beginSteps(u"Ctrl"_s);
    check(click(4, {}), "the row could not be clicked");
    state("after a click");
    check(picks == 4 && !pasting() && clipboard.heldRow() == 4, "held, a click pasted at once or did not pick its row");
    check(clipboard.finishSteps() && taken() == words[4], "letting go did not paste the clicked row");

    // Held: a step after a pick goes on from the picked row; a paste of its
    // own (a double click, the row's button) ends the hold.
    clipboard.beginSteps(u"Ctrl"_s);
    key(Qt::Key_2, Qt::ControlModifier);
    clipboard.step();
    check(clipboard.heldRow() == 2, "a step after Ctrl+2 did not go on to the next row");
    clipboard.paste(0, false);
    check(interrupted == 1 && !clipboard.holding() && taken() == words[0], "a paste of its own did not end the hold");
    check(!clipboard.finishSteps(), "letting go after a paste of its own pasted again");

    // The number keys Alt's (as they are at first) or off: Ctrl+` held, Ctrl+3
    // is still the third row (it went to the program in front, a browser's
    // third tab, and ended the hold); not held, it is none of the page's.
    for (const QString& numberKeys : {u"alt"_s, u"off"_s}) {
        clipboard.setNumberKeys(numberKeys);
        settle(window);
        key(Qt::Key_3, Qt::ControlModifier);
        check(!pasting(), "not held, Ctrl+3 pasted though the number keys are not Ctrl's");
        clipboard.beginSteps(u"Ctrl"_s);
        const int before = picks;
        key(Qt::Key_3, Qt::ControlModifier);
        state(qPrintable(u"after Ctrl+3, number keys %1"_s.arg(numberKeys)));
        check(picks == before + 1 && !pasting() && clipboard.heldRow() == 2,
            "held with Ctrl, Ctrl+3 did not pick the third row when the number keys are Alt's or off");
        key(Qt::Key_5, Qt::ControlModifier | Qt::AltModifier); // not the hotkey's modifiers alone
        check(picks == before + 1 && clipboard.heldRow() == 2, "held with Ctrl, Ctrl+Alt+5 picked a row");
        check(clipboard.finishSteps() && taken() == words[2], "letting go did not paste the row Ctrl+3 picked");
    }
    // Ctrl+Shift+V held: its digits come with Shift. Win+V held: Win+3 is the taskbar's.
    clipboard.beginSteps(u"Ctrl+Shift"_s);
    int before = picks;
    key(Qt::Key_4, Qt::ControlModifier | Qt::ShiftModifier);
    check(picks == before + 1 && clipboard.heldRow() == 3, "held with Ctrl+Shift, Ctrl+Shift+4 did not pick the fourth row");
    check(clipboard.finishSteps() && taken() == words[3], "letting go did not paste the row Ctrl+Shift+4 picked");
    clipboard.beginSteps(u"Win"_s);
    before = picks;
    key(Qt::Key_3, Qt::MetaModifier);
    check(picks == before && !pasting(), "held with Win, Win+3 picked a row");
    clipboard.endSteps();
    clipboard.setNumberKeys(u"ctrl"_s);

    // 单击一条时 = 复制: a click copies the row, and the window goes once it is
    // on the clipboard; pinned, it stays, says so and gives the keys back.
    clipboard.setRowOptions(u"copy"_s, u"standard"_s, SystemTheme::uiSize());
    settle(window);
    int dismissed = 0;
    int released = 0;
    QObject::connect(&clipboard, &Clipboard::dismissRequested, &clipboard, [&dismissed] { ++dismissed; });
    QObject::connect(&clipboard, &Clipboard::keysReleased, &clipboard, [&released] { ++released; });
    check(click(1, {}) && pasting() && dismissed == 0, "set to copy, a click did not write the row, or went before it was written");
    check(PasteWriteProbe::written(clipboard) == words[1] && dismissed == 1 && clipboard.statusText() == Clipboard::tr("已复制"),
        "set to copy, the window did not go once the clicked row was on the clipboard");
    check(click(2, Qt::ControlModifier) && !pasting() && clipboard.items()->selectedCount() == 1,
        "set to copy, Ctrl+click copied instead of picking the row");
    clipboard.clearSelection();
    clipboard.setPinned(true);
    clipboard.setRowOptions(u"select"_s, u"standard"_s, SystemTheme::uiSize());
    clipboard.setRowOptions(u"copy"_s, u"standard"_s, SystemTheme::uiSize());
    settle(window);
    check(click(3, {}) && PasteWriteProbe::written(clipboard) == words[3] && dismissed == 1 && released == 1,
        "set to copy and pinned, a click did not copy, closed the window, or kept the keys");
    check(saveGrab(window, output.filePath(u"clipboard-click-copy.png"_s)), "the window did not render");
    clipboard.setPinned(false);

    // A fixed letter follows the entry even when its group isn't on screen.
    const qint64 phone = clipboard.items()->idAt(2);
    const auto group = store.addGroup(u"报表"_s);
    store.setGroup(std::span(&phone, 1), group);
    store.setHotkey(phone, u"P"_s);
    const QString column = u" Ab\r\n\r\n中\nc\rD\r\n"_s;
    const qint64 sheet = store.add(ClipCapture {.kind = ClipKind::Text, .text = column, .html = "table"}, now + 1);
    clipboard.historyChanged();
    clipboard.handleShown();
    settle(window);
    check(clipboard.entryHotkeys().empty(), "a panel letter would be registered globally");
    key(Qt::Key_P, {});
    check(taken() == words[2], "P did not paste its entry");
    if (auto* field = visualNamed(window->contentItem(), u"clipboardSearchField"_s)) {
        const QPointF at = field->mapToScene({6, field->height() / 2});
        QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
        QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
        QCoreApplication::sendEvent(window, &press);
        QCoreApplication::sendEvent(window, &release);
        QKeyEvent type(QEvent::KeyPress, Qt::Key_P, Qt::NoModifier, u"p"_s);
        QCoreApplication::sendEvent(window, &type);
        check(!pasting() && clipboard.query() == u"p", "a click in the search field did not reserve P for typing");
    } else {
        check(false, "search field missing");
    }
    clipboard.handleShown();
    clipboard.setQuery(u"Ab"_s);
    key(Qt::Key_P, {});
    check(!pasting(), "P pasted while searching");
    clipboard.setQuery({});
    clipboard.handleShown();
    settle(window);
    key(Qt::Key_P, Qt::ShiftModifier);
    check(!pasting(), "Shift+P pasted P");
    QKeyEvent repeat(QEvent::KeyPress, Qt::Key_P, Qt::NoModifier, u"p"_s, true);
    QCoreApplication::sendEvent(window, &repeat);
    check(!pasting() && clipboard.query().isEmpty(), "a repeated P pasted or typed again");
    const auto placeholderFits = [&] {
        auto* hint = visualNamed(window->contentItem(), u"clipboardSearchPlaceholder"_s);
        return hint && hint->isVisible() && !hint->property("text").toString().isEmpty() && !hint->property("truncated").toBool();
    };
    check(placeholderFits(), "search hint cut off at minimum width");
    check(saveGrab(window, output.filePath(u"clipboard-letter.png"_s)), "entry badge missing");
    clipboard.setKeysRouted(true);
    settle(window);
    check(placeholderFits(), "routed search hint cut off at minimum width");
    check(saveGrab(window, output.filePath(u"clipboard-routed.png"_s)), "routed search hint missing");
    clipboard.setKeysRouted(false);
    store.setHotkey(phone, {});
    clipboard.historyChanged();
    key(Qt::Key_P, {});
    check(!pasting(), "P pasted after clearing its binding");

    clipboard.setQuery(u"Ab"_s);
    settle(window);
    check(clipboard.items()->idAt(0) == sheet, "column missing");
    const QVariantList menu = clipboard.menuItems(0);
    QVariantList choices;
    int index = 0;
    for (const auto& item : menu) {
        choices = item.toMap().value(u"choices"_s).toList();
        if (!choices.isEmpty())
            break;
        ++index;
    }
    check(choices.size() == 7, "special paste choices missing");
    if (choices.size() == 7) {
        clipboard.contextMenuKeyPressed();
        settle(window);
        auto* popup = qobject_cast<QQuickWindow*>(page->property("contextMenu").value<QObject*>());
        check(popup && popup->isVisible(), "context menu missing");
        if (popup) {
            check(saveGrab(popup, output.filePath(u"paste-menu.png"_s)), "cannot render paste menu");
            for (int i = 0; i < index; ++i)
                key(Qt::Key_Down, {});
            key(Qt::Key_Right, {});
            check(saveGrab(popup, output.filePath(u"paste-choices.png"_s)), "cannot render paste choices");
            key(Qt::Key_Escape, {});
            check(popup->isVisible() && !pasting(), "Esc failed to go back without pasting");
            key(Qt::Key_Return, {});
            key(Qt::Key_Return, {});
            check(taken() == column.trimmed(), "Enter did not paste trimmed text");
        }
        const QStringList expected {column.trimmed(), u" Ab  中 c D"_s, u" Ab\t\t中\tc\tD"_s,
            u" Ab中cD"_s, column.toUpper(), column.toLower()};
        for (int i = 0; i < expected.size(); ++i) {
            clipboard.trigger(0, choices[i + 1].toMap().value(u"action"_s).toInt());
            const auto write = PasteWriteProbe::takeWrite(clipboard);
            check(write.text == expected[i] && write.html.isEmpty() && write.id == sheet, "wrong special paste");
        }
        clipboard.paste(0, false);
        check(taken() == column && store.payload(sheet).html == "table", "special paste changed the original");
        clipboard.setQuery({});
        clipboard.toggleSelected(1);
        clipboard.toggleSelected(0);
        clipboard.trigger(0, Clipboard::PasteUpper);
        check(taken() == words[0] + u"\r\n" + column.toUpper(), "special paste lost selection order");
        clipboard.clearSelection();
        store.add(ClipCapture {.kind = ClipKind::Text, .text = u"  \t "_s}, now + 2);
        clipboard.historyChanged();
        clipboard.trigger(0, Clipboard::PasteTrimmed);
        check(!pasting() && clipboard.statusText() == Clipboard::tr("处理后没有可粘贴的文字"),
            "empty result tried to overwrite the clipboard");
    }

    // GitHub #936: hiding the search box enables bare 1–9 pasting (and Shift+1–9
    // for plain/formatted toggle) without Alt/Ctrl, shows row numbers even in the
    // default "held" hint mode, clears struck-through modifier conflicts, and
    // yields while naming a group/note or when number keys are turned off.
    {
        clipboard.setQuery({});
        clipboard.setNumberKeys(u"alt"_s);
        clipboard.setNumberHints(u"held"_s);
        clipboard.setNumberKeysLeft(1 << 1); // Alt+1 taken by a global shortcut
        clipboard.setLayoutOptions(true, false, false); // 显示搜索框 off
        clipboard.handleShown();
        settle(window);
        auto* hints = visualNamed(window->contentItem(), u"clipboardNumberHints"_s);
        auto* row0 = visualNamed(window->contentItem(), u"clipboardRow-0"_s);
        check(page->property("directDigits").toBool(), "hiding the search box must enable direct 1–9 pasting");
        check(hints && hints->property("shown").toBool(), "direct 1–9 mode must show row numbers even when hints are set to held");
        check(row0 && row0->property("hintModifier").toString().isEmpty() && !row0->property("hintTaken").toBool(),
            "direct 1–9 mode must show bare digits without Alt+ conflict strikeout");
        check(saveGrab(window, output.filePath(u"clipboard-no-search-direct.png"_s)),
            "direct 1–9 clipboard without a search box did not render");
        // Row 1 is `sheet` (added at now+1; row 0 is the whitespace entry added at now+2).
        key(Qt::Key_2, Qt::NoModifier);
        const auto rich = PasteWriteProbe::takeWrite(clipboard);
        check(rich.id == sheet && rich.text == column && rich.html == "table",
            "bare 2 did not paste row 2 with its original formatting");
        // Shift+2 (US shifted Key_At) pastes the same row as plain text.
        key(Qt::Key_At, Qt::ShiftModifier);
        const auto plain = PasteWriteProbe::takeWrite(clipboard);
        check(plain.id == sheet && plain.text == column && plain.html.isEmpty(),
            "Shift+2 did not paste row 2 as plain text");
        // Keypad 2 works the same as main-row 2.
        key(Qt::Key_2, Qt::KeypadModifier);
        const auto keypad = PasteWriteProbe::takeWrite(clipboard);
        check(keypad.id == sheet && keypad.text == column, "keypad 2 did not paste row 2");
        // Auto-repeat of a held bare digit does not paste again.
        {
            QMetaObject::invokeMethod(page, "focusSearch");
            QKeyEvent repeat(QEvent::KeyPress, Qt::Key_2, Qt::NoModifier, u"2"_s, true);
            QCoreApplication::sendEvent(window, &repeat);
            settle(window);
            check(!pasting(), "auto-repeated bare 2 pasted again");
        }
        // "off" hides row hints even in direct mode, while bare 2 still pastes.
        clipboard.setNumberHints(u"off"_s);
        settle(window);
        check(hints && !hints->property("shown").toBool(), "numberHints off must still hide row numbers in direct mode");
        clipboard.setNumberHints(u"held"_s);
        // Entering group search temporarily restores the search field and suspends direct digits.
        QMetaObject::invokeMethod(page, "beginGroupSearch");
        settle(window);
        check(!page->property("directDigits").toBool(), "group search must suspend direct 1–9 pasting");
        key(Qt::Key_2, Qt::NoModifier);
        check(!pasting(), "2 pasted while searching groups");
        QMetaObject::invokeMethod(page, "cancelGroupSearch");
        settle(window);
        check(page->property("directDigits").toBool(), "cancelling group search must restore direct 1–9 pasting");
        // Turning panel number keys off disables bare 1–9 pasting as well.
        clipboard.setNumberKeys(u"off"_s);
        settle(window);
        check(!page->property("directDigits").toBool(), "turning number keys off must disable direct 1–9 pasting");
        key(Qt::Key_2, Qt::NoModifier);
        check(!pasting(), "bare 2 pasted when number keys were turned off");
        // Turning the search box back on disables direct digits and lets 2 search again.
        clipboard.setNumberKeys(u"alt"_s);
        clipboard.setLayoutOptions(true, false, true);
        settle(window);
        check(!page->property("directDigits").toBool(), "restoring the search box must disable direct 1–9 pasting");
        {
            QMetaObject::invokeMethod(page, "focusSearch");
            QKeyEvent type2(QEvent::KeyPress, Qt::Key_2, Qt::NoModifier, u"2"_s);
            QCoreApplication::sendEvent(window, &type2);
            settle(window);
            check(!pasting() && clipboard.query() == u"2", "with the search box back on, typing 2 must search instead of pasting");
        }
        clipboard.setQuery({});
        clipboard.setNumberKeysLeft(0);
    }

    check(!watcher.running(), "fixture must never start the native clipboard writer");
    window->hide();
    say(u"clipboard hold pick: held, Ctrl+3 / a click / Ctrl+click pick rows and letting go pastes them, Ctrl+3 also with the number keys Alt's or off; Ctrl+2 unheld pastes at once; set to copy, a click copies and the window goes (pinned: stays); native clipboard untouched"_s);
    return ok;
}

bool checkClipboardClear(QQmlEngine* engine, const QDir& output)
{
    keepWindowsUnseen();
    QTemporaryDir temporary;
    ClipStore store(temporary.filePath(u"history"_s));
    bool ok = true;
    const auto check = [&](bool condition, const char* reason) {
        ok = condition && ok;
        if (!condition) qWarning("clipboard clear regression: %s", reason);
    };
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!store.open(now)) { check(false, "temporary history could not open"); return false; }
    std::vector<qint64> ids;
    for (int i = 4; i >= 0; --i)
        ids.push_back(store.add(ClipCapture {.kind = ClipKind::Text, .text = u"第 %1 条"_s.arg(i + 1), .source = u"记事本"_s}, now - 1000 * i));
    const qint64 group = store.addGroup(u"常用"_s);
    store.setGroup(std::array {ids[0]}, ClipStore::kPinned);
    store.setGroup(std::array {ids[1]}, group);

    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    clipboard.setActive(true);
    clipboard.handleShown();
    Placement placement(temporary.filePath(u"state.ini"_s), u"Clipboard"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"ClipboardWindow"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"placement"_s, QVariant::fromValue(&placement)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << "clipboard clear regression:" << component.errorString(); return false; }
    window->create();
    frame.setWindow(window);
    showOffScreen(window);
    clipboard.handlePlaced();
    settle(window);
    QQuickItem* key = visualNamed(window->contentItem(), u"clipClearKey"_s);
    QQuickItem* footer = visualNamed(window->contentItem(), u"clipboardFooter"_s);
    if (!key || !footer) { check(false, "the footer has no 清空 key"); return false; }
    check(group != 0 && store.clips().size() == 5 && clipboard.clearable() == 3 && key->property("able").toBool() && key->isVisible(),
        "three entries in no group are not what the key would take");
    // Whole in the footer, in its left half after the count; the tabs' row as it was (its + is not pushed out).
    const QRectF where = key->mapRectToItem(footer, QRectF(0, 0, key->width(), key->height()));
    check(where.left() > 18 + 20 && where.right() < footer->width() / 2 && where.top() >= 0 && where.bottom() <= footer->height(),
        "the key is not whole after the count in the footer");
    check(saveGrab(window, output.filePath(u"clipboard-clear.png"_s)), "the window did not render");
    const auto click = [&] {
        const QPointF at = key->mapToScene(QPointF(key->width() / 2, key->height() / 2));
        for (const auto& [type, buttons] : {std::pair {QEvent::MouseButtonPress, Qt::MouseButtons(Qt::LeftButton)},
                 {QEvent::MouseButtonRelease, Qt::MouseButtons()}}) {
            QMouseEvent event(type, at, window->mapToGlobal(at), Qt::LeftButton, buttons, {});
            QCoreApplication::sendEvent(window, &event);
        }
        settle(window);
    };
    const auto left = [&] {
        QList<qint64> groups;
        for (const Clip& c : store.clips())
            groups.append(c.group);
        std::ranges::sort(groups);
        return groups;
    };
    // In another tab (文本): the same key takes the same entries.
    clipboard.cycleCategory(1);
    settle(window);
    click();
    check(left() == (QList<qint64> {ClipStore::kPinned, group}), "the click did not leave 固定's and the group's entries alone");
    check(clipboard.clearable() == 0 && !key->property("able").toBool() && !key->isVisible() && clipboard.canUndo(),
        "with nothing more to clear the key is still there");
    check(clipboard.statusText().contains(u"3"_s) && clipboard.statusText().contains(u"Ctrl+Z"_s),
        "nothing says how many went and how to bring them back");
    clipboard.undo();
    settle(window);
    check(store.clips().size() == 5 && clipboard.clearable() == 3 && key->property("able").toBool(), "Ctrl+Z did not bring the three back");
    // A message has the line to itself ("已恢复 3 条"): the key is back with the count.
    check(clipboard.flashing() && !key->isVisible(), "the key stands beside a message");

    // Ctrl+A in 全部 selects only entries in no group, never escalating to
    // pinned or grouped entries (even when held or pressed twice).
    clipboard.handleShown(); // the list afresh: no message over the line
    settle(window);
    const auto press = [&](int code, Qt::KeyboardModifiers modifiers, bool autoRepeat = false) {
        if (autoRepeat) {
            QKeyEvent event(QEvent::KeyPress, code, modifiers, {}, true);
            QCoreApplication::sendEvent(window, &event);
            settle(window);
            return;
        }
        for (const QEvent::Type type : {QEvent::KeyPress, QEvent::KeyRelease}) {
            QKeyEvent event(type, code, modifiers);
            QCoreApplication::sendEvent(window, &event);
        }
        settle(window);
    };
    // A shown line of the footer with these words, whole in it.
    const std::function<QQuickItem*(QQuickItem*, const QString&)> line = [&](QQuickItem* item, const QString& words) -> QQuickItem* {
        if (item->isVisible() && item->property("text").toString().contains(words))
            return item;
        for (QQuickItem* child : item->childItems()) {
            if (QQuickItem* found = line(child, words))
                return found;
        }
        return nullptr;
    };
    const auto whole = [&](QQuickItem* item) {
        const QRectF at = item->mapRectToItem(footer, QRectF(0, 0, item->width(), item->height()));
        return at.left() >= 0 && at.right() <= footer->width() && at.top() >= 0 && at.bottom() <= footer->height();
    };
    press(Qt::Key_A, Qt::ControlModifier);
    check(clipboard.items()->selectedCount() == 3 && clipboard.items()->keptLeft() == 2, "Ctrl+A did not take the three in no group");
    // Holding Ctrl+A or pressing it again in 全部 must never pull pinned/grouped entries in.
    press(Qt::Key_A, Qt::ControlModifier, true);
    check(clipboard.items()->selectedCount() == 3 && clipboard.items()->keptLeft() == 2,
        "held Ctrl+A auto-repeated into selecting pinned and grouped entries");
    press(Qt::Key_A, Qt::ControlModifier);
    check(clipboard.items()->selectedCount() == 3 && clipboard.items()->keptLeft() == 2,
        "a second Ctrl+A in 全部 must still keep pinned and grouped entries out");
    QQuickItem* const said = line(footer, QString::number(clipboard.items()->keptLeft()));
    check(said && whole(said) && !said->property("truncated").toBool(),
        "the footer does not say, whole, that pinned and grouped entries are kept");
    check(saveGrab(window, output.filePath(u"clipboard-select-kept.png"_s)), "the window did not render the picked line");
    // Holding Delete after removing the selection must not cascade into the
    // remaining pinned/grouped entries or overwrite the batch undo buffer.
    press(Qt::Key_Delete, Qt::NoModifier);
    press(Qt::Key_Delete, Qt::NoModifier, true);
    check(left() == (QList<qint64> {ClipStore::kPinned, group}),
        "Delete or held Delete took pinned or grouped entries");
    // With only pinned/grouped entries left in 全部, Ctrl+A selects none and explains why.
    press(Qt::Key_A, Qt::ControlModifier);
    check(clipboard.items()->selectedCount() == 0 && clipboard.flashing()
            && clipboard.statusText() == Clipboard::tr("固定和分组里的内容不会被全选，可切到对应分组操作"),
        "Ctrl+A in 全部 with only kept entries must select none and explain");
    clipboard.undo();
    settle(window);
    check(store.clips().size() == 5 && clipboard.clearable() == 3,
        "Ctrl+Z did not restore the three ungrouped entries");
    // Inside a group's tab, Ctrl+A selects that group's entries.
    clipboard.setCategory(2); // 常用
    settle(window);
    press(Qt::Key_A, Qt::ControlModifier);
    check(clipboard.items()->selectedCount() == 1, "Ctrl+A inside a group tab did not select its entries");
    // #903: a type is a one-click filter when the tabs leave enough room.
    // With less room, the same selection belongs to the compact menu.
    clipboard.handleShown();
    settle(window);
    const int savedWidth = window->width();
    window->resize(760, window->height());
    settle(window);
    auto* filterBtn = visualNamed(window->contentItem(), u"clipTypeFilterButton"_s);
    const auto clickType = [&](const QString& type) {
        auto* item = visualNamed(window->contentItem(), u"clipType-"_s + type);
        if (!item || !item->isVisible()) {
            check(false, "missing direct type choice in a wide clipboard");
            return;
        }
        const QPointF at = item->mapToScene(item->boundingRect().center());
        systemMouse(window, QEvent::MouseButtonPress, at);
        systemMouse(window, QEvent::MouseButtonRelease, at);
        settle(window);
    };
    check(filterBtn && !filterBtn->isVisible(), "wide clipboard still shows the type menu");
    for (const QString& type : {u"text"_s, u"images"_s, u"files"_s}) {
        clickType(type);
        check(clipboard.typeFilter() == type && clipboard.category() == 0, "direct type choice changed scope or did not filter");
    }
    clickType(u"files"_s);
    check(clipboard.typeFilter() == u"all"_s, "clicking a selected type again did not clear it");
    const qint64 linkInGroup = store.add(ClipCapture {.kind = ClipKind::Link, .text = u"https://example.org/work"_s, .source = u"记事本"_s}, now + 10);
    store.setGroup(std::array {linkInGroup}, group);
    clipboard.historyChanged();
    clipboard.setCategory(2); // 常用 (has 1 text + 1 link)
    settle(window);
    check(clipboard.items()->count() == 2, "group tab did not list both its text and link");
    clickType(u"links"_s);
    check(clipboard.items()->count() == 1 && clipboard.items()->idAt(0) == linkInGroup,
        "orthogonal type filter did not narrow the active group tab to links");
    check(saveGrab(window, output.filePath(u"clipboard-type-filter.png"_s)), "active type filter chip did not render");
    // Narrowest window (360 px): active type filter chip and keptLeft footer must fit without overlap or truncation.
    window->resize(window->minimumWidth(), window->height());
    settle(window);
    check(filterBtn && filterBtn->isVisible() && clipboard.typeFilter() == u"links"_s && clipboard.category() == 2,
        "narrow clipboard lost the active type or group");
    const auto* view = visualNamed(window->contentItem(), u"clipTabsView"_s);
    const auto* selected = visualNamed(window->contentItem(), u"clipTab2"_s);
    const QRectF bounds = view && selected ? selected->mapRectToItem(view, selected->boundingRect()) : QRectF();
    check(view && !bounds.isEmpty() && bounds.left() >= -1 && bounds.right() <= view->width() + 1,
        "shrinking the clipboard scrolled the selected group out of sight");
    check(saveGrab(window, output.filePath(u"clipboard-narrow-filter.png"_s)), "narrow window with type filter did not render");
    window->resize(savedWidth, window->height());
    settle(window);
    check(saveGrab(window, output.filePath(u"clipboard-default-filter.png"_s)), "default window with type filter did not render");
    window->resize(window->minimumWidth(), window->height());
    clipboard.setCategory(0);
    clipboard.setTypeFilter(u"all"_s);
    settle(window);
    press(Qt::Key_A, Qt::ControlModifier);
    QQuickItem* const narrowSaid = line(footer, QString::number(clipboard.items()->keptLeft()));
    check(narrowSaid && whole(narrowSaid) && !narrowSaid->property("truncated").toBool(),
        "narrowest window truncated the kept-entries selection footer");
    check(saveGrab(window, output.filePath(u"clipboard-narrow-kept.png"_s)), "narrow window selection footer did not render");
    clipboard.clearSelection();
    clipboard.setCategory(2);
    clipboard.setTypeFilter(u"links"_s);
    settle(window);
    if (filterBtn) {
        const QPointF at = filterBtn->mapToScene(QPointF(filterBtn->width() / 2, filterBtn->height() / 2));
        for (const auto& [type, buttons] : {std::pair {QEvent::MouseButtonPress, Qt::MouseButtons(Qt::RightButton)},
                 {QEvent::MouseButtonRelease, Qt::MouseButtons()}}) {
            QMouseEvent event(type, at, window->mapToGlobal(at), Qt::RightButton, buttons, {});
            QCoreApplication::sendEvent(window, &event);
        }
        settle(window);
    }
    check(clipboard.typeFilter() == u"all"_s && clipboard.items()->count() == 2,
        "right-clicking the active type filter chip did not clear it");
    if (filterBtn && filterBtn->isVisible()) {
        const QPointF at = filterBtn->mapToScene(filterBtn->boundingRect().center());
        systemMouse(window, QEvent::MouseButtonPress, at);
        systemMouse(window, QEvent::MouseButtonRelease, at);
        settle(window);
        auto* page = visualNamed(window->contentItem(), u"clipboardPage"_s);
        check(page && page->property("menuOpen").toBool() && page->property("menuTypeFilter").toBool(),
            "compact type control did not open its menu");
        if (page)
            QMetaObject::invokeMethod(page, "closeContextMenu");
    }
    window->resize(savedWidth, window->height());
    store.remove(std::array {linkInGroup});
    clipboard.historyChanged();

    // Dragging entries onto tabs: move a single entry to a custom group, a
    // multi-selection to 固定, drag out of a group onto 全部, ignore no-op
    // targets, drop onto + to create a new group, and cancel cleanly inside
    // the list without starting an external drag.
    {
        clipboard.handleShown();
        clipboard.setCategory(0);
        clipboard.setTypeFilter(u"all"_s);
        clipboard.clearSelection();
        settle(window);

        const auto rowItem = [&](int i) { return visualNamed(window->contentItem(), u"clipboardRow-%1"_s.arg(i)); };
        const auto tabItem = [&](int i) { return visualNamed(window->contentItem(), u"clipTab%1"_s.arg(i)); };
        QQuickItem* addTab = visualNamed(window->contentItem(), u"clipTabAdd"_s);
        QQuickItem* tabsBar = visualNamed(window->contentItem(), u"clipTabs"_s);
        QQuickItem* ghost = visualNamed(window->contentItem(), u"clipEntryDragGhost"_s);
        check(addTab && tabsBar && ghost, "entry drag UI items are missing");

        const auto dragPoint = [&](QQuickItem* from, QQuickItem* to, const QPointF& offset = QPointF(),
                                   const QString& grabAs = {}, bool* sawDropTarget = nullptr, QString* ghostText = nullptr) {
            const QPointF start = from->mapToScene(QPointF(from->width() * 0.4, from->height() / 2));
            const QPointF end = to->mapToScene(QPointF(to->width() / 2, to->height() / 2)) + offset;
            systemMouse(window, QEvent::MouseButtonPress, start);
            for (int step = 1; step <= 8; ++step) {
                systemMouse(window, QEvent::MouseMove, start + (end - start) * step / 8.0);
                QCoreApplication::processEvents();
            }
            settle(window, 2);
            if (sawDropTarget)
                *sawDropTarget = tabsBar && (tabsBar->property("entryDropTab").toInt() >= 0 || tabsBar->property("entryDropNew").toBool());
            if (ghostText && ghost)
                *ghostText = ghost->property("labelText").toString();
            if (!grabAs.isEmpty())
                check(saveGrab(window, output.filePath(grabAs)), "entry drag screenshot did not render");
            systemMouse(window, QEvent::MouseButtonRelease, end);
            settle(window, 2);
        };

        // 1. Single ungrouped entry dragged onto 常用 (tab 2).
        const qint64 firstId = clipboard.items()->idAt(0);
        QQuickItem* firstRow = rowItem(0);
        QQuickItem* groupTab = tabItem(2);
        check(firstRow && groupTab && store.clip(firstId)->group == 0, "fixture row 0 must be ungrouped for drag test");
        if (firstRow && groupTab) {
            bool targeted = false;
            QString badge;
            dragPoint(firstRow, groupTab, QPointF(), u"clipboard-entry-drag-group.png"_s, &targeted, &badge);
            check(targeted && badge.contains(u"常用"_s), "dragging onto 常用 did not highlight target or label");
            check(store.clip(firstId)->group == group, "dropping row onto 常用 did not move it into that group");
            check(ghost && !ghost->isVisible(), "drag ghost stayed visible after drop");
        }

        // 2. Same ungrouped entry dragged onto 全部 (tab 0) must not highlight or flash.
        clipboard.handleShown();
        settle(window);
        QQuickItem* ungroupedRow = rowItem(1); // still ungrouped
        QQuickItem* allTab = tabItem(0);
        const qint64 ungroupedId = clipboard.items()->idAt(1);
        check(ungroupedRow && allTab && store.clip(ungroupedId)->group == 0, "fixture row 1 must be ungrouped");
        if (ungroupedRow && allTab) {
            bool targeted = true;
            dragPoint(ungroupedRow, allTab, QPointF(), {}, &targeted);
            check(!targeted && !clipboard.flashing() && store.clip(ungroupedId)->group == 0,
                "dropping an ungrouped entry onto 全部 must be a silent no-op");
        }

        // 3. Narrowest window (360 px): drag ghost stays inside bounds and never overlaps/overflows.
        const int wideBefore = window->width();
        window->resize(window->minimumWidth(), window->height());
        settle(window);
        QQuickItem* narrowRow = rowItem(1);
        QQuickItem* narrowPinned = tabItem(1);
        if (narrowRow && narrowPinned) {
            const QPointF start = narrowRow->mapToScene(QPointF(narrowRow->width() * 0.4, narrowRow->height() / 2));
            const QPointF end = narrowPinned->mapToScene(QPointF(narrowPinned->width() / 2, narrowPinned->height() / 2));
            systemMouse(window, QEvent::MouseButtonPress, start);
            for (int step = 1; step <= 6; ++step) {
                systemMouse(window, QEvent::MouseMove, start + (end - start) * step / 6.0);
                QCoreApplication::processEvents();
            }
            settle(window, 2);
            const QRectF gRect = ghost->mapRectToScene(QRectF(0, 0, ghost->width(), ghost->height()));
            check(ghost->isVisible() && gRect.left() >= 0 && gRect.right() <= window->width()
                    && gRect.top() >= 0 && gRect.bottom() <= window->height(),
                "drag ghost overflowed the narrowest window");
            check(saveGrab(window, output.filePath(u"clipboard-narrow-entry-drag.png"_s)),
                "narrow window entry drag did not render");
            // Cancel with Escape before release: entry stays untouched.
            press(Qt::Key_Escape, Qt::NoModifier);
            systemMouse(window, QEvent::MouseButtonRelease, end);
            settle(window, 2);
            check(!ghost->isVisible() && store.clip(ungroupedId)->group == 0,
                "Escape during entry drag did not cancel cleanly");
        }
        window->resize(wideBefore, window->height());
        settle(window);

        // 4. Multi-select (2 ungrouped entries) dragged onto 固定 (tab 1).
        const qint64 secondId = clipboard.items()->idAt(1);
        const qint64 thirdId = clipboard.items()->idAt(2);
        clipboard.toggleSelected(1);
        clipboard.toggleSelected(2);
        settle(window);
        QQuickItem* pickRow = rowItem(1);
        QQuickItem* pinTab = tabItem(1);
        if (pickRow && pinTab) {
            bool targeted = false;
            QString badge;
            dragPoint(pickRow, pinTab, QPointF(), u"clipboard-entry-drag-multi.png"_s, &targeted, &badge);
            check(targeted && badge.contains(u"2"_s), "multi-entry drag ghost did not show selection count");
            check(store.clip(secondId)->group == ClipStore::kPinned && store.clip(thirdId)->group == ClipStore::kPinned,
                "dropping a multi-selection onto 固定 did not pin all selected entries");
        }
        clipboard.clearSelection();

        // 5. Inside 常用 tab: drag an entry onto 全部 to leave its group, and
        // verify dragging onto 常用 itself is rejected.
        clipboard.setCategory(2); // 常用
        settle(window);
        QQuickItem* groupedRow = rowItem(0);
        QQuickItem* selfTab = tabItem(2);
        const qint64 movedBackId = clipboard.items()->idAt(0);
        if (groupedRow && selfTab) {
            bool selfTargeted = true;
            dragPoint(groupedRow, selfTab, QPointF(), {}, &selfTargeted);
            check(!selfTargeted && store.clip(movedBackId)->group == group,
                "dragging an entry onto its current group tab must not target it");
        }
        groupedRow = rowItem(0);
        allTab = tabItem(0);
        if (groupedRow && allTab) {
            bool targeted = false;
            QString badge;
            dragPoint(groupedRow, allTab, QPointF(), u"clipboard-entry-drag-leave.png"_s, &targeted, &badge);
            check(targeted && badge == QCoreApplication::translate("ClipboardPage", "移出分组"),
                "dragging grouped entry onto 全部 did not show leave-group action");
            check(store.clip(movedBackId)->group == 0, "dropping grouped entry onto 全部 did not remove it from its group");
        }

        // 6. Dragging onto + opens group naming and moves the entry into the new group on Enter.
        clipboard.setCategory(0);
        settle(window);
        QQuickItem* newRow = rowItem(0);
        addTab = visualNamed(window->contentItem(), u"clipTabAdd"_s);
        const qint64 forNewGroupId = clipboard.items()->idAt(0);
        if (newRow && addTab) {
            bool targeted = false;
            dragPoint(newRow, addTab, QPointF(), {}, &targeted);
            check(targeted && tabsBar->property("naming").toBool(),
                "dropping entry onto + did not start naming a new group");
            QMetaObject::invokeMethod(tabsBar, "nameCommitted", Q_ARG(QString, u"拖拽新建"_s));
            settle(window);
            const qint64 createdGroup = store.clip(forNewGroupId)->group;
            check(createdGroup > ClipStore::kPinned && store.group(createdGroup)->name == u"拖拽新建"_s,
                "committing name after dropping onto + did not move entry into the new group");
            // Restore fixture state cleanly for subsequent checks.
            store.setGroup(std::array {firstId, secondId, thirdId, forNewGroupId}, 0);
            store.removeGroup(createdGroup);
            clipboard.historyChanged();
            settle(window);
        }

        // 7. Short in-list drag released over the list cancels without moving or dragging out.
        QQuickItem* stayRow = rowItem(0);
        const qint64 stayId = clipboard.items()->idAt(0);
        if (stayRow) {
            bool targeted = true;
            dragPoint(stayRow, stayRow, QPointF(24, 18), {}, &targeted);
            check(!targeted && !clipboard.dragging() && store.clip(stayId)->group == 0,
                "releasing a short drag inside the list must cancel silently");
        }
    }

    // Same width, different group count: the group tabs take precedence.
    clipboard.setCategory(0);
    const qint64 extraGroup = store.addGroup(u"常用的工作资料和项目链接"_s);
    clipboard.historyChanged();
    settle(window);
    check(filterBtn && filterBtn->isVisible(), "long group tabs did not collapse the type choices");
    store.removeGroup(extraGroup);
    store.removeGroup(group);
    clipboard.historyChanged();
    settle(window);
    check(saveGrab(window, output.filePath(u"clipboard-types.png"_s)), "clipboard without custom groups did not render");

    // Dragged, while it opens elsewhere next time: a key in the footer keeps it there.
    clipboard.handleShown();
    int kept = 0;
    QObject::connect(&clipboard, &Clipboard::keepSpotRequested, &clipboard, [&] { ++kept; });
    clipboard.offerSpot();
    settle(window);
    QQuickItem* const spot = visualNamed(window->contentItem(), u"clipSpotKey"_s);
    check(spot && spot->isVisible() && whole(spot), "no whole 记住这个位置 key in the footer");
    check(saveGrab(window, output.filePath(u"clipboard-spot.png"_s)), "the window did not render the offer");
    if (spot) {
        const QPointF at = spot->mapToScene(QPointF(spot->width() / 2, spot->height() / 2));
        for (const auto& [type, buttons] : {std::pair {QEvent::MouseButtonPress, Qt::MouseButtons(Qt::LeftButton)},
                 {QEvent::MouseButtonRelease, Qt::MouseButtons()}}) {
            QMouseEvent event(type, at, window->mapToGlobal(at), Qt::LeftButton, buttons, {});
            QCoreApplication::sendEvent(window, &event);
        }
        settle(window);
    }
    check(kept == 1 && spot && !spot->isVisible(), "a click on the key did not keep the spot, or the key stayed");

    // The window: opened by the pointer, dragged (told of), kept: it opens there again.
    int dragged = 0;
    QObject::connect(&placement, &Placement::userMoved, &placement, [&] { ++dragged; });
    window->setOpacity(0); // on the screen for this, unseen
    placement.setWindow(window);
    QScreen* const screen = QGuiApplication::primaryScreen();
    const QRect work = screen->availableGeometry();
    placement.attach(QRect(work.topLeft() + QPoint(80, 80), QSize(1, 0)), screen);
    settle(window);
    placement.adoptDisplayGeometry(window->geometry().translated(140, 60));
    const QPoint there = window->position();
    check(dragged == 1, "a drag of the window was not told of");
    placement.keepHere();
    placement.placeOn(screen);
    settle(window);
    check((window->position() - there).manhattanLength() <= 2,
        "kept, the window does not open where it was dragged to");

    check(!watcher.running(), "fixture must never start the native clipboard writer");
    window->hide();
    say(u"clipboard clear: the key takes what is in no group from any tab, leaves 固定 and the groups, and Ctrl+Z brings it back"_s);
    return ok;
}

bool checkListRowNames(QQmlEngine* engine, const QDir& output)
{
    QTemporaryDir temporary;
    bool ok = true;
    const auto check = [&](bool condition, const QString& reason) {
        ok = condition && ok;
        if (!condition) qWarning().noquote() << "list row names regression:" << reason;
    };
    static QStringList announced;
    announced.clear();
    const bool wasActive = QAccessible::isActive();
    const QAccessible::UpdateHandler previous = QAccessible::installUpdateHandler([](QAccessibleEvent* event) {
        if (event->type() == QAccessible::Announcement)
            announced.append(static_cast<QAccessibleAnnouncementEvent*>(event)->message());
    });
    QAccessible::setActive(true);
    const auto restore = qScopeGuard([&] {
        QAccessible::installUpdateHandler(previous);
        QAccessible::setActive(wasActive);
    });
    const auto told = [](QQuickItem* item, QAccessible::Text text) {
        QAccessibleInterface* face = item ? QAccessible::queryAccessibleInterface(item) : nullptr;
        return face ? face->text(text) : QString();
    };
    const auto roleOf = [](QQuickItem* item) {
        QAccessibleInterface* face = item ? QAccessible::queryAccessibleInterface(item) : nullptr;
        return face ? face->role() : QAccessible::NoRole;
    };
    // The row the keyboard comes to (RowAnnouncer): unsaid while the window
    // does not have the keyboard; said when the keyboard comes; rows passed
    // quickly (a held key) said once, at the last; quiet again once it goes.
    const auto announces = [&](QQuickWindow* window, QQuickItem* list, const QStringList& names, const QString& which) {
        QObject* announcer = window->findChild<QObject*>(which + u"RowAnnouncer"_s);
        check(announcer, which + u": the list has no RowAnnouncer"_s);
        if (!announcer || !list || names.size() < 3)
            return;
        const auto heard = [&] { return u"["_s + announced.join(u" | "_s) + u"]"_s; };
        announced.clear();
        list->setProperty("currentIndex", 1);
        pump(300);
        check(announced.isEmpty(), which + u": said "_s + heard() + u" though its window does not have the keyboard"_s);
        announcer->setProperty("listening", true); // the keyboard comes
        pump(300);
        check(announced == QStringList {names[1]}, which + u": the keyboard come, said "_s + heard() + u", not ["_s + names[1] + u"]"_s);
        announced.clear();
        for (int row = 0; row < names.size(); ++row) {
            list->setProperty("currentIndex", row);
            pump(20);
        }
        pump(300);
        check(announced == QStringList {names.back()}, which + u": rows passed quickly said "_s + heard() + u", not once ["_s + names.back() + u"]"_s);
        announced.clear();
        announcer->setProperty("listening", false);
        list->setProperty("currentIndex", 0);
        pump(300);
        check(announced.isEmpty(), which + u": said "_s + heard() + u" after the keyboard went"_s);
    };

    // The clipboard: newest first.
    ClipStore store(temporary.filePath(u"history"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) { check(false, u"temporary history could not open"_s); return false; }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const auto words = [](const QString& text, const QString& source) {
        return ClipCapture {.kind = ClipKind::Text, .text = text, .source = source};
    };
    const qint64 hidden = store.add(words(u"sk-live-51HqTestKey"_s, u"浏览器"_s), now - 4000);
    store.setNote(hidden, u"支付接口的密钥"_s);
    store.setMasked(std::array {hidden}, true);
    ClipCapture picture {.kind = ClipKind::Image, .source = u"截图工具"_s};
    picture.width = 320;
    picture.height = 240;
    {
        QImage pixels(320, 240, QImage::Format_RGB32);
        pixels.fill(QColor(u"#2b6f77"_s));
        QBuffer png(&picture.imageData);
        png.open(QIODevice::WriteOnly);
        pixels.save(&png, "PNG");
    }
    store.add(picture, now - 3000);
    store.add(words(u"<b>会议纪要</b> & 待办"_s, u"记事本"_s), now - 2000);
    const qint64 noted = store.add(words(u"下午三点在三楼开周会"_s, u"微信"_s), now - 1000);
    store.setNote(noted, u"提醒"_s);
    const QStringList names {u"提醒，下午三点在三楼开周会"_s, u"<b>会议纪要</b> & 待办"_s, u"图片 320 × 240"_s, u"支付接口的密钥"_s};
    const QStringList sources {u"微信"_s, u"记事本"_s, u"截图工具"_s, u"浏览器"_s};
    {
        ClipboardWatcher watcher({}, {});
        Clipboard clipboard(&store, &watcher);
        PasteWriteProbe::hold(clipboard);
        clipboard.setRowOptions(u"paste"_s, u"standard"_s, SystemTheme::uiSize());
        clipboard.setActive(true);
        clipboard.handleShown();
        Placement placement(temporary.filePath(u"clipboard-state.ini"_s), u"Clipboard"_s);
        WindowFrame frame(false);
        QQmlComponent component(engine, u"WinShun"_s, u"ClipboardWindow"_s);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"clipboard"_s, QVariant::fromValue(&clipboard)},
            {u"placement"_s, QVariant::fromValue(&placement)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        if (!window) { qWarning().noquote() << "list row names regression:" << component.errorString(); return false; }
        window->create();
        frame.setWindow(window);
        placement.setWindow(window);
        placement.enableWindowSizing();
        showOffScreen(window);
        clipboard.handlePlaced();
        clipboard.setSeen(true);
        settle(window);
        auto* list = visualNamed(window->contentItem(), u"clipboardEntries"_s);
        check(roleOf(list) == QAccessible::List && told(list, QAccessible::Name) == u"剪贴板历史", u"clipboard: the list is not a named list"_s);
        for (int i = 0; i < names.size(); ++i) {
            QQuickItem* row = visualNamed(window->contentItem(), u"clipboardRow-%1"_s.arg(i));
            const QString name = told(row, QAccessible::Name);
            const QString description = told(row, QAccessible::Description);
            say(u"clipboard row %1: [%2] [%3]"_s.arg(i).arg(name, description));
            check(roleOf(row) == QAccessible::ListItem, u"clipboard: row %1 is not a list item"_s.arg(i));
            check(name == names[i], u"clipboard: row %1 is named [%2], not [%3]"_s.arg(i).arg(name, names[i]));
            check(description.startsWith(sources[i]), u"clipboard: row %1 is described as [%2]"_s.arg(i).arg(description));
        }
        check(!told(visualNamed(window->contentItem(), u"clipboardRow-3"_s), QAccessible::Name).contains(u"sk-live"_s),
            u"clipboard: an entry kept from view is said aloud"_s);
        // A picture under 1 KB: its size as the launcher writes one ("802 B"),
        // not Qt's untranslated "802 bytes".
        const QString pictureSize = told(visualNamed(window->contentItem(), u"clipboardRow-2"_s), QAccessible::Description);
        check(pictureSize.endsWith(u" B"_s), u"clipboard: the picture's size reads [%1]"_s.arg(pictureSize));
        announces(window, list, names, u"clipboard"_s);
        // Pressed (a screen reader's default action): it pastes, as Enter.
        QAccessibleInterface* face = QAccessible::queryAccessibleInterface(visualNamed(window->contentItem(), u"clipboardRow-1"_s));
        QAccessibleActionInterface* actions = face ? face->actionInterface() : nullptr;
        check(actions && actions->actionNames().contains(QAccessibleActionInterface::pressAction()), u"clipboard: a row cannot be pressed"_s);
        if (actions)
            actions->doAction(QAccessibleActionInterface::pressAction());
        const QString pasted = PasteWriteProbe::takeWrite(clipboard).text;
        check(pasted == u"<b>会议纪要</b> & 待办", u"clipboard: pressing the second row pasted [%1]"_s.arg(pasted));
        check(saveGrab(window, output.filePath(u"list-row-names-clipboard.png"_s)), u"clipboard: the window did not render"_s);
        check(!watcher.running(), u"fixture must never start the native clipboard writer"_s);
        window->hide();
    }

    // The launcher's results.
    IndexService index(temporary.path(), IndexService::Options {});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    ClipStore launcherStore(temporary.filePath(u"launcher-clipboard"_s));
    launcherStore.open(QDateTime::currentMSecsSinceEpoch());
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&launcherStore, &watcher);
    Placement placement(temporary.filePath(u"launcher-state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << "list row names regression:" << component.errorString(); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    placement.rememberWidth(760, 640);
    showOffScreen(window);
    placement.placeOn(window->screen());
    const QString folder = QDir::toNativeSeparators(temporary.filePath(u"项目资料"_s));
    const QStringList files {u"会议纪要.docx"_s, u"报销单.xlsx"_s, u"新版本发布说明.md"_s};
    QList<SearchResult> results;
    for (const QString& file : files)
        results.append(SearchResult {.name = file, .path = folder + u'\\' + file});
    launcher.setQuery(u"实测"_s);
    pump(200); // its own (empty) search done first, so it does not replace the rows
    launcher.results()->assign(results, {});
    launcher.setCurrentRow(0);
    settle(window);
    auto* list = visualNamed(window->contentItem(), u"launcherResults"_s);
    check(roleOf(list) == QAccessible::List && told(list, QAccessible::Name) == u"搜索结果", u"launcher: the list is not a named list"_s);
    for (int i = 0; i < files.size(); ++i) {
        QQuickItem* row = visualNamed(window->contentItem(), u"resultRow-%1"_s.arg(i));
        const QString name = told(row, QAccessible::Name);
        const QString description = told(row, QAccessible::Description);
        say(u"launcher row %1: [%2] [%3]"_s.arg(i).arg(name, description));
        check(roleOf(row) == QAccessible::ListItem, u"launcher: row %1 is not a list item"_s.arg(i));
        check(name == files[i], u"launcher: row %1 is named [%2], not [%3]"_s.arg(i).arg(name, files[i]));
        check(description.contains(u"项目资料"_s), u"launcher: row %1 is described as [%2]"_s.arg(i).arg(description));
    }
    announces(window, list, files, u"launcher"_s);
    check(saveGrab(window, output.filePath(u"list-row-names-launcher.png"_s)), u"launcher: the window did not render"_s);
    window->hide();
    say(u"list row names: clipboard and launcher rows are named list items, the current row said aloud, a clipboard row pressed pastes"_s);
    return ok;
}

} // namespace ws::preview

#pragma optimize("", on)
