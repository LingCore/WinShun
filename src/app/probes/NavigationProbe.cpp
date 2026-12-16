#include "NavigationProbe.h"

#include "AppCatalog.h"
#include "Clipboard.h"
#include "DialogBar.h"
#include "DialogRuleStore.h"
#include "ClipboardDisplay.h"
#include "Favorites.h"
#include "FolderMenu.h"
#include "History.h"
#include "IndexService.h"
#include "ContentPane.h"
#include "Launcher.h"
#include "Placement.h"
#include "PointerAfterKeys.h"
#include "PluginReadme.h"
#include "PluginSettings.h"
#include "ResultModel.h"
#include "Host.h"
#include "Preview.h"
#include "SearchEngine.h"
#include "Settings.h"
#include "SettingsEditor.h"
#include "RunLine.h"
#include "SystemCatalog.h"
#include "SystemTheme.h"
#include "Updater.h"
#include "WindowFrame.h"
#include "platform/ClipboardWatcher.h"
#include "platform/DialogJump.h"
#include "platform/DialogRules.h"
#include "platform/WindowEffects.h"

#include <QCoreApplication>
#include <cstdlib>
#include <QBuffer>
#include <QGuiApplication>
#include <QHash>
#include <QImage>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QProcess>
#include <QThread>
#include <QInputMethodEvent>
#include <QPainter>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlExpression>
#include <QAbstractTextDocumentLayout>
#include <QQuickItem>
#include <QQuickTextDocument>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QScreen>
#include <QSet>
#include <QSettings>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <atomic>
#include <thread>
#include <cmath>
#include <functional>
#include <memory>
#include <dwmapi.h>
#include <psapi.h>

// Half the time this file takes to compile went into optimizing it, after every edit. On again at the
// end, where the templates it shares with the rest of the program are made.
#pragma optimize("", off)

using namespace Qt::StringLiterals;

namespace ws::preview {
namespace {
struct Checks {
    bool passed = true;
    QJsonArray rows;
    void operator()(bool okay, const QString& name)
    {
        passed &= okay;
        rows.append(QJsonObject {{u"check"_s, name}, {u"passed"_s, okay}});
        note((okay ? u"ok: "_s : u"FAILED: "_s) + name);
    }
};

QQuickItem* item(QQuickItem* root, const QString& name)
{
    if (root->objectName() == name)
        return root;
    for (auto* child : root->childItems())
        if (auto* found = item(child, name))
            return found;
    return nullptr;
}

void settle(QQuickWindow* window)
{
    for (int i = 0; i < 3; ++i) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 70)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        window->grabWindow();
    }
}

void showOffscreen(QQuickWindow* window)
{
    window->setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    window->setProperty("_q_showWithoutActivating", true);
    const int offset = static_cast<int>(std::floor(24000 / window->devicePixelRatio()));
    window->setPosition(offset, offset);
    window->show();
    settle(window);
}

void key(QQuickItem* field, int code, Qt::KeyboardModifiers modifiers = {})
{
    QKeyEvent event(QEvent::KeyPress, code, modifiers);
    QCoreApplication::sendEvent(field, &event);
}

void clipboardGroups(QQmlEngine* engine, const QDir& output, Checks& check)
{
    QTemporaryDir profile;
    ClipStore store(profile.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) {
        check(false, u"open isolated clipboard database"_s);
        return;
    }
    const qint64 work = store.addGroup(u"工作资料"_s);
    const qint64 personal = store.addGroup(u"Personal notes"_s);
    const qint64 empty = store.addGroup(u"空组"_s);
    store.addGroup(u"客户项目与交付文档：一个很长的分组名称，检查省略与对齐"_s);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 workEntry = store.add(ClipCapture {.kind = ClipKind::Text, .text = u"meeting: work agenda"_s}, now);
    const qint64 privateEntry = store.add(ClipCapture {.kind = ClipKind::Text, .text = u"meeting: private plans"_s}, now + 1);
    store.setGroup(std::span(&workEntry, 1), work);
    store.setGroup(std::span(&privateEntry, 1), personal);
    ClipboardWatcher watcher({.record = false}, {});
    Clipboard clipboard(&store, &watcher);
    clipboard.setRowOptions(u"select"_s, u"standard"_s, SystemTheme::uiSize());
    clipboard.setState(true, false, u"Win+V"_s);
    clipboard.setActive(true);
    Placement placement(profile.filePath(u"state.ini"_s), u"Clipboard"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"ClipboardWindow"_s);
    std::unique_ptr<QObject> root(component.createWithInitialProperties({
        {u"clipboard"_s, QVariant::fromValue(&clipboard)}, {u"placement"_s, QVariant::fromValue(&placement)},
        {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    check(window != nullptr, u"production clipboard window loads: "_s + component.errorString());
    if (!window) return;
    window->create();
    frame.setWindow(window);
    clipboard.handleShown();
    showOffscreen(window);
    auto* page = item(window->contentItem(), u"clipboardPage"_s);
    auto* field = item(window->contentItem(), u"clipboardSearchField"_s);
    auto* picker = item(window->contentItem(), u"clipboardGroupPicker"_s);
    auto* list = item(window->contentItem(), u"clipboardGroupResults"_s);
    check(page && field && picker && list, u"group picker and search field exist"_s);
    if (!page || !field || !picker || !list) return;
    page->setProperty("above", false);
    clipboard.setLayoutOptions(false, false);
    field->setProperty("text", u"meeting"_s);
    key(field, Qt::Key_G, Qt::ControlModifier);
    check(page->property("findingGroup").toBool() && clipboard.query() == u"meeting", u"Ctrl+G opens groups and preserves the content query"_s);
    field->setProperty("text", u"工作"_s);
    settle(window);
    check(picker->property("matches").toList().size() == 1 && clipboard.query() == u"meeting", u"group names are searched independently"_s);
    key(field, Qt::Key_Return);
    settle(window);
    check(!page->property("findingGroup").toBool() && clipboard.query().isEmpty()
        && clipboard.categories().value(clipboard.category()).toMap().value(u"group"_s).toLongLong() == work,
        u"Enter enters the group and clears only the group-name query"_s);
    field->setProperty("text", u"meeting"_s);
    settle(window);
    check(clipboard.items()->count() == 1 && clipboard.items()->idAt(0) == workEntry,
        u"subsequent content search excludes the same words in other groups"_s);
    key(field, Qt::Key_G, Qt::ControlModifier);
    field->setProperty("text", u"不存在的分组"_s);
    key(field, Qt::Key_Return);
    check(page->property("findingGroup").toBool() && clipboard.query() == u"meeting", u"Enter on an empty group search cannot paste a content row"_s);
    key(field, Qt::Key_Escape);
    check(!page->property("findingGroup").toBool() && field->property("text").toString() == u"meeting"
        && clipboard.items()->idAt(0) == workEntry, u"Escape restores the scoped content search"_s);
    emit clipboard.groupSearchRequested(); // same route as owned Ctrl+G above a file dialog
    field->setProperty("text", u"PERSONAL"_s);
    settle(window);
    check(picker->property("matches").toList().size() == 1, u"group matching ignores Latin case"_s);
    field->setProperty("text", QString());
    settle(window);
    const int before = list->property("currentIndex").toInt();
    key(field, Qt::Key_Down);
    check(list->property("currentIndex").toInt() == before + 1, u"arrow navigation follows the group's visual direction"_s);
    check(window->grabWindow().save(output.filePath(u"clipboard-groups.png"_s)), u"capture the group picker"_s);
    field->setProperty("text", u"空组"_s);
    key(field, Qt::Key_Return);
    settle(window);
    check(!page->property("findingGroup").toBool() && clipboard.items()->count() == 0
        && clipboard.categories().value(clipboard.category()).toMap().value(u"group"_s).toLongLong() == empty,
        u"an empty group opens as an empty group"_s);
    check(!clipboard.enterGroup(999999) && clipboard.items()->count() == 0, u"a removed or unknown group cannot change the current scope"_s);
    clipboard.enterGroup(work);
    field->setProperty("text", u"meeting"_s);
    settle(window);
    check(window->grabWindow().save(output.filePath(u"clipboard-group-content.png"_s)), u"capture searching within the chosen group"_s);
    check(!window->isActive(), u"clipboard checks keep the native window inactive"_s);
    window->hide();
}

// GitHub #598: "@" in the clipboard's search puts the programs entries were
// copied from where the categories are; a click, Tab or an entry's menu
// names one, and the list is its entries.
void clipboardSources(QQmlEngine* engine, const QDir& output, Checks& check)
{
    QTemporaryDir profile;
    ClipStore store(profile.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) {
        check(false, u"open isolated clipboard database for the sources"_s);
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QString windows = qEnvironmentVariable("SystemRoot", u"C:\\Windows"_s); // as a copy's program is recorded
    const auto add = [&](const QString& text, const QString& source, const QString& path, int at) {
        ClipCapture capture;
        capture.kind = ClipKind::Text;
        capture.text = text;
        capture.source = source;
        capture.sourcePath = path;
        return store.add(capture, now + at);
    };
    add(u"会议纪要 第一版"_s, u"微信"_s, {}, 0);
    add(u"购物清单：牛奶、面包"_s, u"记事本"_s, windows + u"\\System32\\notepad.exe"_s, 1);
    add(u"D:\\资料\\年度报告.docx"_s, u"文件资源管理器"_s, windows + u"\\explorer.exe"_s, 2);
    add(u"const answer = 42;"_s, u"Visual Studio Code"_s, {}, 3);
    add(u"周报 已发"_s, u"微信"_s, {}, 4);
    ClipboardWatcher watcher({.record = false}, {});
    Clipboard clipboard(&store, &watcher);
    clipboard.setRowOptions(u"select"_s, u"standard"_s, SystemTheme::uiSize());
    clipboard.setState(true, false, u"Win+V"_s);
    clipboard.setActive(true);
    Placement placement(profile.filePath(u"state.ini"_s), u"Clipboard"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"ClipboardWindow"_s);
    std::unique_ptr<QObject> root(component.createWithInitialProperties({
        {u"clipboard"_s, QVariant::fromValue(&clipboard)}, {u"placement"_s, QVariant::fromValue(&placement)},
        {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    check(window != nullptr, u"clipboard window loads for the sources: "_s + component.errorString());
    if (!window) return;
    window->create();
    frame.setWindow(window);
    clipboard.handleShown();
    showOffscreen(window);
    auto* page = item(window->contentItem(), u"clipboardPage"_s);
    auto* field = item(window->contentItem(), u"clipboardSearchField"_s);
    auto* tabs = item(window->contentItem(), u"clipTabs"_s);
    auto* strip = item(window->contentItem(), u"clipSources"_s);
    auto* chips = item(window->contentItem(), u"clipSourceChips"_s);
    check(page && field && tabs && strip && chips, u"the sources' row and the categories exist"_s);
    if (!page || !field || !tabs || !strip || !chips) return;
    const auto click = [&](QQuickItem* target) {
        const QPointF at = target->mapToScene({target->width() / 2, target->height() / 2});
        QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
        QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
        QCoreApplication::sendEvent(window, &press);
        QCoreApplication::sendEvent(window, &release);
        settle(window);
    };
    const auto type = [&](const QString& text) {
        field->setProperty("text", text);
        settle(window);
    };
    const auto shown = [&] { return chips->property("count").toInt(); };
    const auto chosen = [&] {
        QStringList names;
        for (const QVariant& choice : clipboard.sourceChoices()) {
            if (choice.toMap().value(u"chosen"_s).toBool())
                names.append(choice.toMap().value(u"name"_s).toString());
        }
        return names.join(u'|');
    };
    check(tabs->isVisible() && !strip->isVisible() && clipboard.items()->count() == 5, u"no program named: the categories, every entry"_s);
    type(u"@"_s);
    check(page->property("choosingSource").toBool() && strip->isVisible() && !tabs->isVisible() && shown() == 4
            && clipboard.items()->count() == 5 && chosen().isEmpty(),
        u"@ alone lists the 4 programs and still every entry (%1 chips, %2 rows)"_s.arg(shown()).arg(clipboard.items()->count()));
    check(clipboard.sourceChoices().value(0).toMap().value(u"name"_s).toString() == u"微信"
            && clipboard.sourceChoices().value(0).toMap().value(u"count"_s).toInt() == 2,
        u"the program copied from last comes first, with its entries counted"_s);
    check(window->grabWindow().save(output.filePath(u"clipboard-sources.png"_s)), u"capture the programs to choose from"_s);
    type(u"@wx"_s);
    check(shown() == 1 && clipboard.items()->count() == 2, u"letters after @ keep the programs they fit, by pinyin too"_s);
    auto* first = item(window->contentItem(), u"clipSource0"_s);
    check(first != nullptr, u"a chip for the program found"_s);
    if (!first) return;
    click(first);
    check(clipboard.query() == u"@微信 " && field->property("text").toString() == u"@微信 " && chosen() == u"微信" && shown() == 4
            && clipboard.items()->count() == 2,
        u"a click names that program alone: \"%1\", %2 rows, all %3 programs stay to change to"_s
            .arg(clipboard.query()).arg(clipboard.items()->count()).arg(shown()));
    type(u"@微信 周报"_s);
    check(clipboard.items()->count() == 1 && chosen() == u"微信", u"more words search within that program's entries"_s);
    check(window->grabWindow().save(output.filePath(u"clipboard-source-chosen.png"_s)), u"capture one program chosen"_s);
    key(field, Qt::Key_Tab);
    settle(window);
    check(clipboard.query() == u"@VisualStudioCode 周报 " && chosen() == u"Visual Studio Code" && clipboard.items()->count() == 0,
        u"Tab goes to the next program, the other words kept: \"%1\""_s.arg(clipboard.query()));
    key(field, Qt::Key_Backtab, Qt::ShiftModifier);
    settle(window);
    check(clipboard.query() == u"@微信 周报 " && clipboard.items()->count() == 1, u"Shift+Tab goes back: \"%1\""_s.arg(clipboard.query()));
    // The entry's menu: the same, by the program of that entry; again, it is taken out.
    const auto menuText = [&] {
        for (const QVariant& entry : clipboard.menuItems(0)) {
            if (entry.toMap().value(u"action"_s).toInt() == Clipboard::OnlySource)
                return entry.toMap().value(u"text"_s).toString();
        }
        return QString();
    };
    check(menuText().contains(u"不再只看") && menuText().contains(u"微信"), u"the menu of an entry of the program named offers to stop: "_s + menuText());
    clipboard.trigger(0, Clipboard::OnlySource);
    settle(window);
    check(clipboard.query() == u"周报 " && !page->property("choosingSource").toBool() && tabs->isVisible() && !strip->isVisible(),
        u"taken out, the categories are back and the words stay: \"%1\""_s.arg(clipboard.query()));
    type(QString());
    check(menuText().contains(u"只看从") && menuText().contains(u"微信"), u"the menu offers the entry's program: "_s + menuText());
    clipboard.trigger(0, Clipboard::OnlySource);
    settle(window);
    check(clipboard.query() == u"@微信 " && chosen() == u"微信" && clipboard.items()->count() == 2, u"the menu names the entry's program"_s);
    auto* again = item(window->contentItem(), u"clipSource0"_s);
    if (again)
        click(again);
    check(again && clipboard.query().isEmpty() && tabs->isVisible(), u"a click on the program named takes it out"_s);
    check(!window->isActive(), u"the sources' checks keep the native window inactive"_s);
    window->hide();
}

// GitHub #633: the clipboard narrowed until its row of categories (and the
// programs after "@") does not fit: the mouse's wheel, which only turns up and
// down, takes the row to its last chip and back to its first.
void clipboardRowsWheel(QQmlEngine* engine, const QDir& output, Checks& check)
{
    QTemporaryDir profile;
    ClipStore store(profile.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) {
        check(false, u"open isolated clipboard database for the rows' wheel"_s);
        return;
    }
    for (const QString& name : {u"工作资料"_s, u"常用回复"_s, u"代码片段"_s, u"收货地址"_s})
        store.addGroup(name);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QStringList programs {u"微信"_s, u"记事本"_s, u"文件资源管理器"_s, u"Visual Studio Code"_s, u"Google Chrome"_s, u"企业微信"_s};
    for (qsizetype i = 0; i < programs.size(); ++i) {
        ClipCapture capture;
        capture.kind = ClipKind::Text;
        capture.text = u"第 %1 条"_s.arg(i + 1);
        capture.source = programs[i];
        store.add(capture, now + i);
    }
    ClipboardWatcher watcher({.record = false}, {});
    Clipboard clipboard(&store, &watcher);
    clipboard.setRowOptions(u"select"_s, u"standard"_s, SystemTheme::uiSize());
    clipboard.setState(true, false, u"Win+V"_s);
    clipboard.setActive(true);
    Placement placement(profile.filePath(u"state.ini"_s), u"Clipboard"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"ClipboardWindow"_s);
    std::unique_ptr<QObject> root(component.createWithInitialProperties({
        {u"clipboard"_s, QVariant::fromValue(&clipboard)}, {u"placement"_s, QVariant::fromValue(&placement)},
        {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    check(window != nullptr, u"clipboard window loads for the rows' wheel: "_s + component.errorString());
    if (!window) return;
    window->create();
    frame.setWindow(window);
    frame.setResizable(true); // as the app's: a sizing border along its sides
    clipboard.handleShown();
    showOffscreen(window);
    window->resize(window->minimumWidth(), window->height());
    settle(window);
    auto* field = item(window->contentItem(), u"clipboardSearchField"_s);
    auto* tabs = item(window->contentItem(), u"clipTabsView"_s);
    auto* chips = item(window->contentItem(), u"clipSourceChips"_s);
    check(field && tabs && chips, u"the two rows exist"_s);
    if (!field || !tabs || !chips) return;

    const auto wheel = [&](QQuickItem* over, int notches) { // down (towards the user): negative
        const QPointF at = over->mapToScene({over->width() / 2, over->height() / 2});
        for (int i = 0; i < std::abs(notches); ++i) {
            QWheelEvent turn(at, window->mapToGlobal(at), {}, QPoint(0, notches > 0 ? 120 : -120), Qt::NoButton,
                Qt::NoModifier, Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(window, &turn);
            QCoreApplication::processEvents();
        }
        settle(window);
    };
    const auto at = [](QQuickItem* row) { return row->property("contentX").toReal() - row->property("originX").toReal(); };
    const auto room = [](QQuickItem* row) { return row->property("contentWidth").toReal() - row->width(); };
    const auto click = [&](QQuickItem* target) {
        const QPointF to = target->mapToScene({target->width() / 2, target->height() / 2});
        QMouseEvent press(QEvent::MouseButtonPress, to, window->mapToGlobal(to), Qt::LeftButton, Qt::LeftButton, {});
        QMouseEvent release(QEvent::MouseButtonRelease, to, window->mapToGlobal(to), Qt::LeftButton, {}, {});
        QCoreApplication::sendEvent(window, &press);
        QCoreApplication::sendEvent(window, &release);
        settle(window);
    };

    const int last = int(clipboard.categories().size()) - 1;
    const auto caret = [&](const QString& name) {
        auto* end = item(window->contentItem(), name);
        return end && end->isVisible() ? end : nullptr;
    };
    // As Windows takes a press in its middle: the window's own, not its sizing
    // border (events sent to the window, as click() does, never ask).
    const auto pressable = [&](QQuickItem* target) {
        const auto hwnd = reinterpret_cast<HWND>(window->winId());
        const QPointF middle = target->mapToScene({target->width() / 2, target->height() / 2}) * window->devicePixelRatio();
        POINT at {qRound(middle.x()), qRound(middle.y())};
        ::ClientToScreen(hwnd, &at);
        return ::SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(at.x, at.y)) == HTCLIENT;
    };
    check(room(tabs) > 1 && at(tabs) == 0,
        u"the narrowed window does not fit the categories (%1 px more than the row)"_s.arg(room(tabs)));
    check(caret(u"clipTabsViewForward"_s) && !caret(u"clipTabsViewBack"_s), u"at the start only the right caret says there is more"_s);
    check(window->grabWindow().save(output.filePath(u"clipboard-tabs-narrow.png"_s)), u"capture the narrow row"_s);
    if (auto* forward = caret(u"clipTabsViewForward"_s)) click(forward);
    check(at(tabs) > 60 && caret(u"clipTabsViewBack"_s), u"a click on it turns the row on, and the left caret comes (%1 px)"_s.arg(at(tabs)));
    auto* back = caret(u"clipTabsViewBack"_s);
    check(back && pressable(back), u"the left caret is not on the window's sizing border"_s);
    check(window->grabWindow().save(output.filePath(u"clipboard-tabs-middle.png"_s)), u"capture the row in the middle"_s);
    wheel(tabs, 20);
    wheel(tabs, -1);
    check(at(tabs) > 0 && at(tabs) < room(tabs), u"one notch down moves the categories along, a step (%1 px)"_s.arg(at(tabs)));
    wheel(tabs, -20);
    check(std::abs(at(tabs) - room(tabs)) < 1, u"more notches reach the end and stop there (%1 of %2 px)"_s.arg(at(tabs)).arg(room(tabs)));
    check(window->grabWindow().save(output.filePath(u"clipboard-tabs-scrolled.png"_s)), u"capture the row at its end"_s);
    check(caret(u"clipTabsViewBack"_s) && !caret(u"clipTabsViewForward"_s), u"at the end only the left caret stays"_s);
    auto* lastChip = item(window->contentItem(), u"clipTab%1"_s.arg(last));
    if (lastChip) click(lastChip);
    check(lastChip && clipboard.category() == last, u"the last group can be clicked"_s);
    wheel(tabs, 20);
    check(std::abs(at(tabs)) < 1, u"the wheel up goes back to the start (%1 px)"_s.arg(at(tabs)));
    auto* all = item(window->contentItem(), u"clipTab0"_s);
    if (all) click(all);
    check(all && clipboard.category() == 0, u"全部 can be clicked again"_s);
    const int narrow = window->width();
    window->resize(900, window->height());
    settle(window);
    check(room(tabs) <= 0 && !caret(u"clipTabsViewForward"_s) && !caret(u"clipTabsViewBack"_s), u"widened until all fit: no caret"_s);
    window->resize(narrow, window->height());
    settle(window);

    field->setProperty("text", u"@"_s);
    settle(window);
    check(chips->isVisible() && room(chips) > 1, u"the programs do not fit either (%1 px more)"_s.arg(room(chips)));
    check(caret(u"clipSourceChipsForward"_s) && !caret(u"clipSourceChipsBack"_s), u"the programs' row says so the same way"_s);
    auto* more = caret(u"clipSourceChipsForward"_s);
    check(more && pressable(more), u"its right caret is not on the window's sizing border"_s);
    check(window->grabWindow().save(output.filePath(u"clipboard-sources-narrow.png"_s)), u"capture the programs narrow"_s);
    wheel(chips, -20);
    check(std::abs(at(chips) - room(chips)) < 1, u"the wheel reaches the last program (%1 of %2 px)"_s.arg(at(chips)).arg(room(chips)));
    auto* less = caret(u"clipSourceChipsBack"_s);
    check(less && pressable(less), u"nor is its left caret"_s);
    wheel(chips, 20);
    check(std::abs(at(chips)) < 1, u"and comes back to the first (%1 px)"_s.arg(at(chips)));
    window->hide();
}

// GitHub #599: with Settings::typeKeywordSpace, a space typed in the search
// box right after a keyword puts its colon in; a second space takes it back.
void keywordSpace(QQmlEngine* engine, Checks& check)
{
    QTemporaryDir profile;
    IndexService index(profile.filePath(u"index"_s), {});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    SearchEngine search(&index, &apps, &places);
    History history(profile.filePath(u"history.txt"_s));
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setFolderKeyword(u"folder"_s);
    ClipStore store(profile.filePath(u"clipboard"_s));
    store.open(QDateTime::currentMSecsSinceEpoch());
    ClipboardWatcher watcher({.record = false}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(profile.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> root(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"placement"_s, QVariant::fromValue(&placement)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    check(window != nullptr, u"search window loads for the keyword's space: "_s + component.errorString());
    if (!window) return;
    window->create();
    frame.setWindow(window);
    launcher.setWindow(window);
    showOffscreen(window);
    auto* field = item(window->contentItem(), u"searchField"_s);
    check(field != nullptr, u"the search box exists"_s);
    if (!field) return;
    const auto typed = [&](const QString& text) {
        field->setProperty("text", text);
        field->setProperty("cursorPosition", text.size());
        key(field, Qt::Key_Space);
        settle(window);
        return field->property("text").toString();
    };
    check(typed(u"folder"_s) == u"folder" && launcher.query() == u"folder", u"switched off, a space after a keyword changes nothing"_s);
    launcher.setTypeKeywordSpace(true);
    const QString completed = typed(u"folder"_s);
    check(completed == u"folder: " && launcher.query() == u"folder: " && launcher.scope() == Launcher::Folders,
        u"a space after the keyword puts its colon in and narrows the search: \"%1\""_s.arg(completed));
    key(field, Qt::Key_Space);
    settle(window);
    check(field->property("text").toString() == u"folder " && launcher.query() == u"folder " && launcher.scope() != Launcher::Folders,
        u"a second space takes the colon back: \"%1\""_s.arg(launcher.query()));
    check(launcher.keywordSpaceCompletion(u"folder "_s).isEmpty(), u"a third space is a space"_s);
    check(typed(u"my folder"_s) == u"my folder" && typed(u"folders"_s) == u"folders", u"only a keyword alone in the box is completed"_s);
    field->setProperty("text", u"folder x"_s);
    field->setProperty("cursorPosition", 6); // the caret right after the keyword, words after it
    key(field, Qt::Key_Space);
    settle(window);
    check(field->property("text").toString() == u"folder x", u"not in the middle of what is typed"_s);
    window->hide();
}

void panelSidebar(QQmlEngine* engine, const QDir& output, Checks& check)
{
    QTemporaryDir profile;
    IndexService index(profile.filePath(u"index"_s), {});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    SearchEngine search(&index, &apps, &places);
    History history(profile.filePath(u"history.txt"_s));
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setPanel(true);
    launcher.setPanelSidebarVisible(true);
    ClipStore store(profile.filePath(u"clipboard"_s));
    store.open(QDateTime::currentMSecsSinceEpoch());
    ClipboardWatcher watcher({.record = false}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(profile.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> root(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"placement"_s, QVariant::fromValue(&placement)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    check(window != nullptr, u"production full search window loads: "_s + component.errorString());
    if (!window) return;
    window->create();
    window->resize(1100, 650);
    frame.setWindow(window);
    launcher.setWindow(window);
    showOffscreen(window);
    auto* sidebar = item(window->contentItem(), u"panelSidebar"_s);
    auto* toggle = item(window->contentItem(), u"panelSidebarToggle"_s);
    auto* results = item(window->contentItem(), u"panelResultList"_s);
    auto* field = item(window->contentItem(), u"panelSearchField"_s);
    check(sidebar && toggle && results && field, u"full-panel controls are available"_s);
    if (!sidebar || !toggle || !results || !field) return;
    const QPointF buttonPoint = toggle->mapToScene(QPointF(toggle->width() / 2, toggle->height() / 2));
    POINT screenPoint {std::lround(buttonPoint.x() * window->devicePixelRatio()),
        std::lround(buttonPoint.y() * window->devicePixelRatio())};
    const auto handle = reinterpret_cast<HWND>(window->winId());
    ::ClientToScreen(handle, &screenPoint);
    check(::SendMessageW(handle, WM_NCHITTEST, 0, MAKELPARAM(screenPoint.x, screenPoint.y)) == HTCLIENT,
        u"native title-bar hit testing treats the sidebar toggle as a control, not a drag area"_s);
    launcher.setQuery(u"report"_s);
    launcher.setDateChoice(2);
    settle(window);
    const qreal shownWidth = results->width();
    check(sidebar->isVisible() && sidebar->width() > 0, u"filter sidebar starts visible"_s);
    check(window->grabWindow().save(output.filePath(u"panel-sidebar.png"_s)), u"capture the expanded filter sidebar"_s);
    QMetaObject::invokeMethod(toggle, "activate");
    settle(window);
    check(!launcher.panelSidebarVisible() && !sidebar->isVisible() && sidebar->width() == 0
        && results->width() >= shownWidth + 175, u"hiding filters gives their width to results"_s);
    check(launcher.query() == u"report" && launcher.filtersActive() && launcher.dateChoice() == 2,
        u"hiding filters keeps the query and active criteria"_s);
    auto* indicator = item(window->contentItem(), u"panelActiveFiltersIndicator"_s);
    check(indicator && indicator->isVisible(), u"active filters remain visibly indicated while their sidebar is hidden"_s);
    check(window->activeFocusItem() == field, u"the sidebar control returns keyboard focus to search"_s);
    Launcher reopened(&index, &apps, &places, &search, &history);
    check(!reopened.panelSidebarVisible(), u"sidebar visibility survives a new controller"_s);
    check(window->grabWindow().save(output.filePath(u"panel-no-sidebar.png"_s)), u"capture full-width results with the sidebar hidden"_s);
    QMetaObject::invokeMethod(toggle, "activate");
    settle(window);
    check(sidebar->isVisible() && std::abs(results->width() - shownWidth) < 1, u"showing the sidebar restores the layout"_s);
    auto* strip = item(window->contentItem(), u"panelFilterBar"_s);
    launcher.setPanelFiltersOnTop(true);
    settle(window);
    check(strip && strip->isVisible() && strip->height() > 0 && !sidebar->isVisible() && results->width() >= shownWidth + 175,
        u"filters on top leave the rows the whole width"_s);
    check(window->grabWindow().save(output.filePath(u"panel-filters-top.png"_s)), u"capture the filters as a strip over the rows"_s);
    launcher.setPanelFiltersOnTop(false);
    settle(window);
    check(strip && !strip->isVisible() && sidebar->isVisible() && std::abs(results->width() - shownWidth) < 1,
        u"filters back at the left restore the layout"_s);
    launcher.setPanel(false);
    settle(window);
    check(!toggle->isVisible(), u"the compact launcher does not show the panel-only control"_s);
    check(!window->isActive(), u"panel checks keep the native window inactive"_s);
    window->hide();
}

// The panel's quick filters: the chips, a real click on one, the rows it
// leaves, several at once, 清除全部, and the + with what is typed.
void panelQuickFilters(QQmlEngine* engine, const QDir& output, Checks& check)
{
    QTemporaryDir profile;
    IndexService index(profile.filePath(u"index"_s), {});
    {
        const auto files = index.index();
        const auto lock = files->writeLock();
        const EntryId drive = files->addRoot("Q:");
        const EntryId work = files->add(drive, "work", EntryFlag::Directory);
        const EntryId bin = files->add(drive, "$RECYCLE.BIN", EntryFlag::Directory);
        files->add(work, "wsquick report.docx", 0);
        files->add(work, "wsquick report.log", 0);
        files->add(bin, "wsquick report.docx", 0);
        files->add(bin, "wsquick report.log", 0);
    }
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    SearchEngine search(&index, &apps, &places);
    History history(profile.filePath(u"history.txt"_s));
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setPanel(true);
    launcher.setPanelSidebarVisible(true);
    ClipStore store(profile.filePath(u"clipboard"_s));
    store.open(QDateTime::currentMSecsSinceEpoch());
    ClipboardWatcher watcher({.record = false}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(profile.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> root(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"placement"_s, QVariant::fromValue(&placement)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    check(window != nullptr, u"quick filters: the search window loads: "_s + component.errorString());
    if (!window) return;
    window->create();
    window->resize(1100, 650);
    frame.setWindow(window);
    launcher.setWindow(window);
    showOffscreen(window);
    const auto files = [&] {
        QStringList paths;
        for (int i = 0; i < launcher.results()->count(); ++i) {
            if (const QString path = launcher.results()->pathAt(i); path.contains(u"wsquick"_s))
                paths.append(path);
        }
        paths.sort();
        return paths;
    };
    const auto click = [&](QQuickItem* target) {
        const QPointF at = target->mapToScene({target->width() / 2, target->height() / 2});
        QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
        QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
        QCoreApplication::sendEvent(window, &press);
        QCoreApplication::sendEvent(window, &release);
        settle(window);
    };
    const auto on = [&](int i) { return launcher.activeQuickFilters().contains(launcher.quickFilters().value(i).toMap().value(u"name"_s).toString()); };

    // None yet: the + is there all the same, saying what it is for.
    launcher.setPanelFiltersOnTop(false);
    settle(window);
    auto* add = item(window->contentItem(), u"panelQuickFilterAdd"_s);
    check(add && add->isVisible() && add->property("text").toString().size() > 1, u"quick filters: with none saved the + names itself"_s);
    check(item(window->contentItem(), u"panelQuickFilter_0"_s) == nullptr, u"quick filters: no chip before one is saved"_s);

    launcher.setQuickFilters({{u"排除回收站"_s, u"!$RECYCLE.BIN\\"_s}, {u"只看日志"_s, u"ext:log"_s}});
    launcher.setQuery(u"wsquick"_s);
    settle(window);
    auto* first = item(window->contentItem(), u"panelQuickFilter_0"_s);
    auto* second = item(window->contentItem(), u"panelQuickFilter_1"_s);
    add = item(window->contentItem(), u"panelQuickFilterAdd"_s);
    check(first && second && add && first->isVisible() && second->isVisible(), u"quick filters: a chip for each saved filter"_s);
    if (!first || !second || !add) return;
    auto* sidebar = item(window->contentItem(), u"panelSidebar"_s);
    for (QQuickItem* chip : {first, second, add}) {
        const qreal right = chip->mapToItem(sidebar, QPointF(chip->width(), 0)).x();
        check(sidebar && right <= sidebar->width() + 0.5, u"quick filters: rows stay inside the side bar"_s);
    }
    check(files().size() == 4 && !launcher.filtersActive(), u"quick filters: off, every match is listed"_s);

    click(first);
    check(on(0) && !on(1) && launcher.filtersActive(), u"quick filters: a click switches one on"_s);
    check(first->property("active").toBool(), u"quick filters: the chip shows it is on"_s);
    check(files() == QStringList({u"Q:\\work\\wsquick report.docx"_s, u"Q:\\work\\wsquick report.log"_s}),
        u"quick filters: what the filter excludes leaves the rows: "_s + files().join(u" | "_s));
    check(launcher.query() == u"wsquick", u"quick filters: the search box keeps what was typed"_s);
    click(second);
    check(on(0) && on(1), u"quick filters: a second one goes on beside the first"_s);
    check(files() == QStringList({u"Q:\\work\\wsquick report.log"_s}), u"quick filters: two on, both hold: "_s + files().join(u" | "_s));
    check(window->grabWindow().save(output.filePath(u"panel-quick-filters.png"_s)), u"capture the quick filters, two on"_s);
    click(first);
    check(!on(0) && on(1), u"quick filters: a click on one that is on switches it off"_s);
    check(files() == QStringList({u"Q:\\$RECYCLE.BIN\\wsquick report.log"_s, u"Q:\\work\\wsquick report.log"_s}),
        u"quick filters: the rest holds alone: "_s + files().join(u" | "_s));

    // Nothing typed: the panel's list, narrowed all the same.
    launcher.setQuery({});
    settle(window);
    check(files() == QStringList({u"Q:\\$RECYCLE.BIN\\wsquick report.log"_s, u"Q:\\work\\wsquick report.log"_s}),
        u"quick filters: with nothing typed the list is narrowed: "_s + files().join(u" | "_s));

    // Edited in the settings while on: its rows, in place; removed: off.
    launcher.setQuery(u"wsquick"_s);
    launcher.setQuickFilters({{u"排除回收站"_s, u"!$RECYCLE.BIN\\"_s}, {u"只看日志"_s, u"ext:docx"_s}});
    settle(window);
    check(on(1) && files() == QStringList({u"Q:\\$RECYCLE.BIN\\wsquick report.docx"_s, u"Q:\\work\\wsquick report.docx"_s}),
        u"quick filters: one edited while on takes effect at once: "_s + files().join(u" | "_s));
    launcher.setQuickFilters({{u"排除回收站"_s, u"!$RECYCLE.BIN\\"_s}});
    settle(window);
    check(!launcher.filtersActive() && files().size() == 4, u"quick filters: one removed is off"_s);

    // 清除全部 switches them off with the other filters.
    launcher.toggleQuickFilter(0);
    launcher.setSizeChoice(1);
    settle(window);
    check(launcher.filtersActive() && on(0), u"quick filters: on again"_s);
    launcher.clearFilters();
    settle(window);
    check(!on(0) && !launcher.filtersActive() && launcher.sizeChoice() == 0 && files().size() == 4, u"quick filters: 清除全部 switches them off"_s);

    // 名称 (GitHub #457): three boxes under its row, what they say a condition as a quick filter's.
    auto* nameRow = item(window->contentItem(), u"panelFilterName"_s);
    auto* nameStarts = item(window->contentItem(), u"panelNameStarts"_s);
    auto* nameLacks = item(window->contentItem(), u"panelNameLacks"_s);
    check(nameRow && nameRow->isVisible() && nameStarts && nameLacks && !nameStarts->isVisible(), u"name filter: a row, its boxes away until asked for"_s);
    if (!nameRow || !nameStarts || !nameLacks) return;
    click(nameRow);
    check(nameStarts->isVisible() && nameLacks->isVisible() && !launcher.filtersActive(), u"name filter: a click shows the boxes, nothing narrowed yet"_s);
    check(nameLacks->mapToItem(sidebar, QPointF(nameLacks->width(), 0)).x() <= sidebar->width() + 0.5, u"name filter: the boxes stay inside the side bar"_s);
    click(nameRow);
    check(!nameStarts->isVisible(), u"name filter: empty, a second click puts the boxes away"_s);
    launcher.setNameFilter({}, u"REPORT"_s, {});
    settle(window);
    check(launcher.filtersActive() && launcher.nameFilterSet() && nameStarts->isVisible() && files().size() == 4,
        u"name filter: an end is the end before the extension, any case: "_s + files().join(u" | "_s));
    launcher.setNameFilter(u"report"_s, {}, {});
    settle(window);
    check(files().isEmpty(), u"name filter: a beginning is not found in the middle: "_s + files().join(u" | "_s));
    launcher.setNameFilter(u"WSQuick rep"_s, u".log"_s, {});
    settle(window);
    check(files() == QStringList({u"Q:\\$RECYCLE.BIN\\wsquick report.log"_s, u"Q:\\work\\wsquick report.log"_s}),
        u"name filter: a beginning with a space in it and an extension as the end: "_s + files().join(u" | "_s));
    launcher.toggleQuickFilter(0);
    launcher.setNameFilter(u"wsquick"_s, {}, u"docx !nothing"_s);
    settle(window);
    check(files() == QStringList({u"Q:\\work\\wsquick report.log"_s}), u"name filter: words kept out, beside a quick filter: "_s + files().join(u" | "_s));
    check(nameRow->property("value").toString() == u"2 项" && nameRow->property("marked").toBool(),
        u"name filter: the row says how many of its boxes are set: "_s + nameRow->property("value").toString());
    check(launcher.query() == u"wsquick", u"name filter: the search box keeps what was typed"_s);
    check(window->grabWindow().save(output.filePath(u"panel-name-filter.png"_s)), u"capture the name filter, set"_s);
    click(nameRow);
    check(nameStarts->isVisible(), u"name filter: set, its boxes stay"_s);
    launcher.clearFilters();
    settle(window);
    check(!launcher.filtersActive() && !launcher.nameFilterSet() && launcher.nameStarts().isEmpty() && files().size() == 4,
        u"name filter: 清除全部 empties it"_s);
    click(nameRow);
    settle(window);

    // The +: the settings, with what is typed as a new one's query when it can be one.
    QStringList drafts;
    QObject::connect(&launcher, &Launcher::quickFilterSettingsRequested, window, [&](const QString& draft) { drafts.append(draft); });
    launcher.setQuery(u"!node_modules\\ ext:js"_s);
    settle(window);
    click(item(window->contentItem(), u"panelQuickFilterAdd"_s));
    launcher.setQuery(u"regex:("_s);
    settle(window);
    click(item(window->contentItem(), u"panelQuickFilterAdd"_s));
    check(drafts == QStringList({u"!node_modules\\ ext:js"_s, QString()}), u"quick filters: the + hands over a usable query only: "_s + drafts.join(u" | "_s));

    // Named by keyword among what is typed: in the plain box too, with no chip.
    launcher.setQuickFilters({{u"排除回收站"_s, u"!$RECYCLE.BIN\\"_s, u"nobin"_s}, {u"只看日志"_s, u"ext:log"_s, u"logs"_s}});
    launcher.setPanel(false);
    launcher.setQuery(u"wsquick"_s);
    settle(window);
    check(files().size() == 4, u"quick filter keywords: none typed, every match"_s);
    launcher.setQuery(u":nobin wsquick"_s);
    settle(window);
    check(files() == QStringList({u"Q:\\work\\wsquick report.docx"_s, u"Q:\\work\\wsquick report.log"_s}),
        u"quick filter keywords: one typed in the box narrows it: "_s + files().join(u" | "_s));
    check(launcher.query() == u":nobin wsquick" && !launcher.filtersActive(), u"quick filter keywords: the box keeps what was typed, no chip goes on"_s);
    launcher.setQuery(u"wsquick logs: :NOBIN"_s);
    settle(window);
    check(files() == QStringList({u"Q:\\work\\wsquick report.log"_s}), u"quick filter keywords: two typed, both hold: "_s + files().join(u" | "_s));
    launcher.setQuery(u"wsquick"_s);
    settle(window);
    check(files().size() == 4, u"quick filter keywords: taken out of the box, the rows come back: "_s + files().join(u" | "_s));
    // A keyword taken away in the settings: the word is text again.
    launcher.setQuery(u":nobin wsquick"_s);
    launcher.setQuickFilters({{u"排除回收站"_s, u"!$RECYCLE.BIN\\"_s}});
    settle(window);
    check(files().isEmpty(), u"quick filter keywords: without its keyword the word is searched for"_s);
    launcher.setQuickFilters({{u"排除回收站"_s, u"!$RECYCLE.BIN\\"_s, u"nobin"_s}});
    settle(window);
    check(files().size() == 2, u"quick filter keywords: given back, it narrows at once"_s);
    // In the panel a chip and a keyword together.
    launcher.setPanel(true);
    launcher.setQuickFilters({{u"排除回收站"_s, u"!$RECYCLE.BIN\\"_s, u"nobin"_s}, {u"只看日志"_s, u"ext:log"_s, u"logs"_s}});
    launcher.toggleQuickFilter(1);
    settle(window);
    check(files() == QStringList({u"Q:\\work\\wsquick report.log"_s}), u"quick filter keywords: a chip and a keyword together: "_s + files().join(u" | "_s));
    launcher.clearFilters();
    settle(window);

    // The filters over the rows: the same as chips in the one line.
    launcher.setQuery(u"wsquick"_s);
    launcher.setPanelFiltersOnTop(true);
    settle(window);
    auto* chip = item(window->contentItem(), u"panelQuickFilter_0"_s);
    auto* bar = item(window->contentItem(), u"panelFilterBar"_s);
    check(chip && bar && chip->isVisible() && item(bar, u"panelQuickFilter_0"_s) == chip && item(bar, u"panelQuickFilterAdd"_s),
        u"quick filters: chips in the line over the rows"_s);
    if (chip) {
        click(chip);
        check(on(0) && chip->property("active").toBool() && files().size() == 2, u"quick filters: a chip over the rows switches one on"_s);
        check(window->grabWindow().save(output.filePath(u"panel-quick-filters-top.png"_s)), u"capture the quick filters over the rows"_s);
    }
    // 名称 there: a chip, its boxes beside it in the line.
    launcher.clearFilters();
    settle(window);
    auto* nameChip = item(bar, u"panelFilterName"_s);
    auto* topStarts = item(bar, u"panelNameStarts"_s);
    check(nameChip && topStarts && nameChip->isVisible() && !topStarts->isVisible(), u"name filter: a chip over the rows, its boxes away"_s);
    if (nameChip && topStarts) {
        click(nameChip);
        check(topStarts->isVisible(), u"name filter: the chip shows the boxes in the line"_s);
        auto* topLacks = item(bar, u"panelNameLacks"_s);
        auto* clear = item(bar, u"panelFilterLayoutKey"_s);
        const qreal right = topLacks ? topLacks->mapToItem(bar, QPointF(topLacks->width(), 0)).x() : 0;
        check(topLacks && clear && right > 0 && right <= clear->mapToItem(bar, QPointF(0, 0)).x(),
            u"name filter: in a narrow window the line moves to show the boxes: right edge at %1"_s.arg(right));
        launcher.setNameFilter(u"wsquick"_s, u".log"_s, {});
        settle(window);
        check(nameChip->property("active").toBool() && files().size() == 2, u"name filter: set over the rows, the chip is on: "_s + files().join(u" | "_s));
        auto* clearLink = item(bar, u"panelFilterClear"_s);
        const qreal edge = topLacks ? topLacks->mapToItem(bar, QPointF(topLacks->width(), 0)).x() : 0;
        check(clearLink && clearLink->isVisible() && edge <= clearLink->mapToItem(bar, QPointF(0, 0)).x(),
            u"name filter: the boxes stay in view when 清除全部 comes beside them: right edge at %1"_s.arg(edge));
        check(window->grabWindow().save(output.filePath(u"panel-name-filter-top.png"_s)), u"capture the name filter over the rows"_s);
    }
    launcher.clearFilters();
    launcher.setPanelFiltersOnTop(false);
    settle(window);
    check(!window->isActive(), u"quick filter checks keep the native window inactive"_s);
    window->hide();
}

void displayGroups(Checks& check)
{
    QTemporaryDir profile;
    ClipStore store(profile.filePath(u"clipboard"_s));
    store.open(QDateTime::currentMSecsSinceEpoch());
    const qint64 group = store.addGroup(u"Personal notes"_s);
    // Empty history also makes a failed group-navigation assertion incapable
    // of copying or pasting into the user's real clipboard.
    ClipboardWatcher watcher({.record = false}, {});
    Clipboard clipboard(&store, &watcher);
    clipboard.setState(true, false, u"Win+V"_s);
    clipboard.setActive(true);
    QQuickWindow source;
    source.create();
    const int offset = static_cast<int>(std::floor(24000 / source.devicePixelRatio()));
    Placement placement(profile.filePath(u"state.ini"_s), u"Clipboard"_s);
    source.setGeometry(offset, offset, 480, 640);
    ClipboardDisplay display(&clipboard, &source, &placement, true);
    display.start();
    const auto pump = [](int milliseconds) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < milliseconds)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    };
    QElapsedTimer startup;
    startup.start();
    while (!display.ready() && startup.elapsed() < 6000) pump(20);
    check(display.ready(), u"independent clipboard display authenticates with the isolated controller"_s);
    if (!display.ready()) return;
    DWORD cloak = 0;
    const bool cloaked = SUCCEEDED(::DwmGetWindowAttribute(display.handle(), DWMWA_CLOAKED, &cloak, sizeof cloak)) && cloak != 0;
    check(cloaked, u"test display is cloaked before it can show"_s);
    if (!cloaked) return;
    check(display.show(), u"independent display opens without activation"_s);
    pump(300);
    RECT bounds {};
    const bool invisible = SUCCEEDED(::DwmGetWindowAttribute(display.handle(), DWMWA_CLOAKED, &cloak, sizeof cloak))
        && cloak != 0 && ::GetForegroundWindow() != display.handle();
    check(invisible, u"independent display stays cloaked and never takes foreground focus"_s);
    ::GetWindowRect(display.handle(), &bounds);
    note(u"display bounds %1,%2; source %3,%4; peer: %5"_s.arg(bounds.left).arg(bounds.top)
        .arg(source.x()).arg(source.y()).arg(display.probeOutput()));
    if (!invisible) { display.hide(); pump(50); return; }
    clipboard.setQuery(u"old content"_s);
    pump(100);
    emit clipboard.groupSearchRequested();
    pump(100);
    display.key({.key = Qt::Key_P, .text = u"PERSONAL"_s});
    pump(100);
    check(clipboard.query() == u"old content", u"display-side group typing does not mutate the controller's content query"_s);
    display.key({.key = Qt::Key_Return});
    pump(300);
    check(clipboard.categories().value(clipboard.category()).toMap().value(u"group"_s).toLongLong() == group
        && clipboard.query().isEmpty(), u"display Enter reaches enterGroup over IPC and acknowledges the new scope"_s);
    display.key({.key = Qt::Key_M, .text = u"meeting"_s});
    pump(200);
    check(clipboard.query() == u"meeting", u"display returns to content search after entering the group"_s);
    display.key({.key = Qt::Key_G, .modifiers = Qt::ControlModifier});
    pump(100);
    display.key({.key = Qt::Key_X, .text = u"missing group"_s});
    display.key({.key = Qt::Key_Escape});
    pump(200);
    check(clipboard.query() == u"meeting" && display.active(), u"display Escape leaves group search without closing or losing the content query"_s);
    note(u"display final query '%1', category %2; peer: %3"_s.arg(clipboard.query()).arg(clipboard.category()).arg(display.probeOutput()));
    display.hide();
    pump(50);
}

// The menu's columns as they stand on the screen, side by side, each its own
// grab (off the screen, nothing else is there to take).
bool saveColumns(const QList<QQuickWindow*>& windows, const QString& path)
{
    QRect bounds;
    for (const QQuickWindow* window : windows)
        bounds |= window->geometry();
    const qreal dpr = windows.first()->devicePixelRatio();
    QImage image(bounds.size() * dpr, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    for (QQuickWindow* window : windows) {
        QImage grab = window->grabWindow();
        grab.setDevicePixelRatio(1);
        painter.drawImage(QPointF((window->x() - bounds.x()) * dpr, (window->y() - bounds.y()) * dpr), grab);
    }
    painter.end();
    return image.save(path);
}

void folderGroups(QQmlEngine* engine, const QDir& output, Checks& check)
{
    FolderMenu menu(nullptr, nullptr);
    QPoint pointer(-100000, -100000); // where the menu sees the system's pointer (#348)
    menu.setCursorSource([&pointer] { return pointer; });
    QVariantList children;
    for (int i = 0; i < 12; ++i)
        children.append(QVariantMap {{u"text"_s, u"项目资料 %1"_s.arg(i + 1)}, {u"action"_s, i}, {u"glyph"_s, u"\uE8B7"_s}});
    menu.previewEntries(FolderMenu::groupEntries(u"最近的文件夹"_s, u"\uE81C"_s, children, 3));
    QQmlComponent component(engine, u"WinShun"_s, u"FolderMenuWindow"_s);
    std::unique_ptr<QObject> root(component.createWithInitialProperties({{u"folderMenu"_s, QVariant::fromValue(&menu)}}));
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    check(window != nullptr, u"folder menu with direct rows loads: "_s + component.errorString());
    if (!window) return;
    const int offset = static_cast<int>(std::floor(24000 / window->devicePixelRatio()));
    root->setProperty("availableArea", QRectF(offset, offset, 1200, 1000));
    root->setProperty("popupAnchor", QPointF(offset + 8, offset + 8));
    showOffscreen(window);
    const auto value = [&](const QString& script) {
        return QQmlExpression(qmlContext(root.get()), root.get(), script).evaluate();
    };
    const auto depth = [&] { return root->property("depth").toInt(); };
    const auto columnAt = [&](int visual) { return root->findChild<QQuickWindow*>(u"folderMenuColumn%1"_s.arg(visual)); };
    const auto rowTop = [](QQuickWindow* shown, int row) {
        QQuickItem* entry = shown ? item(shown->contentItem(), u"folderMenuEntry%1"_s.arg(row)) : nullptr;
        return entry ? entry->mapToGlobal(QPointF()).y() : -1e6;
    };
    QMetaObject::invokeMethod(root.get(), "handleKey", Q_ARG(QVariant, Qt::Key_Down), Q_ARG(QVariant, QString()));
    check(root->property("highlighted").toInt() == 1, u"keyboard navigation skips the inline section heading"_s);
    check(window->grabWindow().save(output.filePath(u"folder-direct.png"_s)), u"capture direct folders and More"_s);
    // More, chosen by the keys: the remaining folders in a column of their
    // own beside the menu (#348), the first one chosen, More still highlighted.
    QMetaObject::invokeMethod(root.get(), "activate", Q_ARG(QVariant, 0), Q_ARG(QVariant, 4), Q_ARG(QVariant, false));
    settle(window);
    QQuickWindow* more = columnAt(1);
    check(more && more->isVisible() && depth() == 2, u"More opens a column beside the menu"_s);
    if (!more) {
        menu.dismiss();
        return;
    }
    settle(more);
    check(value(u"pages[0].pageTitle"_s).toString() == u"最近的文件夹" && value(u"pages[0].children.length"_s).toInt() == 9,
        u"More opens the remaining folders under their original group title"_s);
    check(root->property("highlighted").toInt() == 0 && value(u"rowShown(0)"_s).toInt() == 4,
        u"its first folder is chosen and More stays highlighted"_s);
    // Over its edge by the border they share: Windows' own, 2 px at 144 dpi
    // while Qt's scale here is 1 (tst_foldermenu checks it on the screen's pixels).
    const int overlap = window->x() + window->width() - more->x();
    check(more->width() == window->width() && overlap >= 1 && overlap <= 2,
        u"the column is as wide as the menu, beside it over its edge (x %1, menu %2 + %3)"_s.arg(more->x())
            .arg(window->x()).arg(window->width()));
    check(std::abs(rowTop(more, 0) - rowTop(window, 4)) <= 1,
        u"its first row is level with More (%1, %2)"_s.arg(rowTop(more, 0)).arg(rowTop(window, 4)));
    check(saveColumns({window, more}, output.filePath(u"folder-more.png"_s)), u"capture the menu and the column of the remaining folders"_s);
    QMetaObject::invokeMethod(root.get(), "handleKey", Q_ARG(QVariant, Qt::Key_Left), Q_ARG(QVariant, QString()));
    check(depth() == 1 && !more->isVisible() && root->property("highlighted").toInt() == 4,
        u"Left closes the column, back on More"_s);

    // The menu stays where it went while columns come and go beside it
    // (#349: a shorter page used to drop below a pointer near the foot).
    QVariantList rows;
    for (int i = 0; i < 10; ++i)
        rows.append(QVariantMap {{u"text"_s, u"文件夹 %1"_s.arg(i + 1)}, {u"action"_s, i}, {u"glyph"_s, u"\uE8B7"_s}});
    rows.append(QVariantMap {{u"text"_s, u"收藏夹"_s}, {u"glyph"_s, u"\uE734"_s},
        {u"children"_s, QVariantList {QVariantMap {{u"text"_s, u"v10-dto"_s}, {u"action"_s, 10}},
                            QVariantMap {{u"text"_s, u"Repos"_s}, {u"action"_s, 11}}}}});
    menu.previewEntries(rows);
    root->setProperty("popupAnchor", QPointF(offset + 400, offset + 900));
    settle(window);
    QMetaObject::invokeMethod(root.get(), "place");
    settle(window);
    const QPoint at = window->position();
    check(at.y() + window->height() <= offset + 900 + 1, u"a tall menu near the screen's foot opens above the pointer"_s);
    QMetaObject::invokeMethod(root.get(), "activate", Q_ARG(QVariant, 0), Q_ARG(QVariant, 10), Q_ARG(QVariant, false));
    settle(window);
    settle(more);
    check(depth() == 2 && more->isVisible() && window->position() == at,
        u"a column coming keeps the menu where it was (%1,%2, was %3,%4)"_s.arg(window->x()).arg(window->y()).arg(at.x()).arg(at.y()));
    check(more->y() >= offset + 8 && more->y() + more->height() <= offset + 1000 - 8
            && std::abs(rowTop(more, 0) - rowTop(window, 10)) <= 1,
        u"the column's first row is level with its row, inside the work area (%1, %2)"_s.arg(rowTop(more, 0)).arg(rowTop(window, 10)));
    QMetaObject::invokeMethod(root.get(), "back");
    settle(window);
    check(depth() == 1 && !more->isVisible() && window->position() == at,
        u"closing it leaves the menu where it was (%1,%2, was %3,%4)"_s.arg(window->x()).arg(window->y()).arg(at.x()).arg(at.y()));

    // A column that comes under a pointer at rest opens nothing until the
    // pointer moves (#348: one hover went all the way down).
    const QVariantMap deepest {{u"text"_s, u"最深"_s}, {u"children"_s, QVariantList {QVariantMap {{u"text"_s, u"底"_s}, {u"action"_s, 13}}}}};
    const QVariantMap deeper {{u"text"_s, u"更深"_s}, {u"children"_s, QVariantList {deepest}}};
    const QVariantMap deep {{u"text"_s, u"深"_s}, {u"children"_s, QVariantList {deeper}}};
    menu.previewEntries({deep});
    settle(window);
    const auto pump = [](int milliseconds) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < milliseconds)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    };
    const QVariant noRow = QVariant::fromValue<QObject*>(nullptr);
    QMetaObject::invokeMethod(root.get(), "open", Q_ARG(QVariant, 0), Q_ARG(QVariant, 0), Q_ARG(QVariant, true));
    settle(window);
    QMetaObject::invokeMethod(root.get(), "pointed", Q_ARG(QVariant, 1), Q_ARG(QVariant, 0), Q_ARG(QVariant, noRow));
    pump(600);
    check(depth() == 2, u"a row that comes under the pointer at rest opens nothing (%1 columns)"_s.arg(depth()));
    pointer += QPoint(10, 0); // the pointer moved since
    QMetaObject::invokeMethod(root.get(), "pointed", Q_ARG(QVariant, 1), Q_ARG(QVariant, 0), Q_ARG(QVariant, noRow));
    pump(600);
    check(depth() == 3 && value(u"pages[1].text"_s).toString() == u"更深",
        u"once the pointer moves, resting on the row opens its column (%1 columns)"_s.arg(depth()));
    menu.dismiss();
    check(!window->isVisible() && !more->isVisible(), u"closing the menu hides every column"_s);
}
} // namespace

bool checkNavigationWorkflows(QQmlEngine* engine, const QDir& output)
{
    Checks check;
    QObject context;
    int warnings = 0;
    QObject::connect(engine, &QQmlEngine::warnings, &context, [&](const QList<QQmlError>& errors) { warnings += errors.size(); });
    clipboardGroups(engine, output, check);
    clipboardSources(engine, output, check);
    clipboardRowsWheel(engine, output, check);
    keywordSpace(engine, check);
    displayGroups(check);
    panelSidebar(engine, output, check);
    panelQuickFilters(engine, output, check);
    folderGroups(engine, output, check);
    check(warnings == 0, u"production QML emits no warnings"_s);
    QFile file(output.filePath(u"navigation-workflows.json"_s));
    if (!file.open(QIODevice::WriteOnly)) return false;
    file.write(QJsonDocument(QJsonObject {{u"passed"_s, check.passed}, {u"checks"_s, check.rows}}).toJson());
    return check.passed;
}

namespace {
// A believable folder of office files under D: (sizes and dates filled,
// nothing real), for the posters below.
struct DemoReport {
    QString folder; // under D:, split by /
    QString name;
    std::uint64_t kilobytes;
    int daysAgo;
    int minute; // of the day, local time
    bool listed; // what the name filter's boxes let through
};
const QList<DemoReport> kDemoReports {
    {u"工作/2026 年度/总结"_s, u"2026 年度工作报告.docx"_s, 1280, 1, 17 * 60 + 42, true},
    {u"工作/2026 年度/总结"_s, u"2026 年度工作报告 草稿.docx"_s, 1236, 6, 11 * 60 + 5, false},
    {u"工作/2026 年度/总结"_s, u"2026 年度工作报告.pdf"_s, 2410, 1, 17 * 60 + 50, false},
    {u"工作/2026 年度/销售"_s, u"2026 Q1 销售报告.docx"_s, 482, 62, 10 * 60 + 14, true},
    {u"工作/2026 年度/销售"_s, u"2026 Q1 销售报告 旧.docx"_s, 455, 70, 15 * 60 + 30, false},
    {u"工作/2026 年度/销售"_s, u"2026 Q2 销售报告.docx"_s, 516, 33, 9 * 60 + 48, true},
    {u"工作/2026 年度/销售"_s, u"2026 Q3 销售报告.docx"_s, 538, 5, 14 * 60 + 26, true},
    {u"工作/2026 年度/市场"_s, u"2026 市场调研报告.docx"_s, 2348, 12, 16 * 60 + 8, true},
    {u"工作/2026 年度/项目"_s, u"2026 项目验收报告.docx"_s, 724, 3, 11 * 60 + 36, true},
    {u"工作/2026 年度/财务"_s, u"2026 财务分析报告.docx"_s, 356, 8, 13 * 60 + 52, true},
    {u"工作/2026 年度/财务"_s, u"2026 财务分析报告.xlsx"_s, 218, 8, 13 * 60 + 40, false},
    {u"工作/2026 年度/人事"_s, u"2026 年中述职报告.docx"_s, 118, 143, 9 * 60 + 20, true},
    {u"工作/2025 年度/总结"_s, u"2025 年度工作报告.docx"_s, 1192, 330, 16 * 60 + 15, false},
    {u"工作/模板"_s, u"报告模板.docx"_s, 64, 210, 10 * 60 + 2, false},
};

// The search window (Main.qml) on those files, in a profile of its own,
// shown off screen at the posters' size; `panel`: the folder panel's layout.
struct DemoSearch {
    DemoSearch(QQmlEngine* engine, bool panel);

    QTemporaryDir profile;
    IndexService index {profile.filePath(u"index"_s), {}};
    AppCatalog apps;
    SystemCatalog places;
    SearchEngine search {&index, &apps, &places};
    History history {profile.filePath(u"history.txt"_s)};
    Launcher launcher {&index, &apps, &places, &search, &history};
    ClipStore store {profile.filePath(u"clipboard"_s)};
    ClipboardWatcher watcher {{.record = false}, {}};
    Clipboard clipboard {&store, &watcher};
    Placement placement {profile.filePath(u"state.ini"_s), u"Launcher"_s};
    WindowFrame frame {false};
    QString error; // the window did not load
    std::unique_ptr<QObject> root; // last: gone first
    QQuickWindow* window = nullptr;
};

DemoSearch::DemoSearch(QQmlEngine* engine, bool panel)
{
    constexpr qint64 today = 1795132800 + 4 * 86400 - 8 * 3600; // 2026-11-24 00:00 in UTC+8
    {
        const auto files = index.index();
        const auto lock = files->writeLock();
        const EntryId drive = files->addRoot("D:");
        QHash<QString, EntryId> folders;
        for (const DemoReport& entry : kDemoReports) {
            EntryId parent = drive;
            QString path;
            for (const QString& part : entry.folder.split(u'/')) {
                path += u'/' + part;
                if (!folders.contains(path))
                    folders.insert(path, files->add(parent, part.toStdString(), EntryFlag::Directory));
                parent = folders.value(path);
            }
            const EntryId id = files->add(parent, entry.name.toStdString(), 0);
            files->setModified(id, static_cast<FileTime>(today - entry.daysAgo * 86400 + entry.minute * 60));
            files->setSize(id, packSize(entry.kilobytes * 1024));
        }
    }
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    launcher.setPanel(panel);
    launcher.setPanelSidebarVisible(panel);
    store.open(QDateTime::currentMSecsSinceEpoch());
    QQmlComponent component(engine, u"WinShun"_s, u"Main"_s);
    root.reset(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"placement"_s, QVariant::fromValue(&placement)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    window = qobject_cast<QQuickWindow*>(root.get());
    if (!window) {
        error = component.errorString();
        return;
    }
    window->create();
    window->resize(1060, 560);
    frame.setWindow(window);
    launcher.setWindow(window);
    showOffscreen(window);
    launcher.results()->setThumbnails(false); // synthetic paths: no thumbnail handler or real file access
    launcher.setScope(Launcher::Files); // names only: no hint about files whose content was not searched
    launcher.setQuery(u"报告"_s);
    launcher.sortBy(static_cast<int>(SortKey::Modified)); // the newest first, as clicking 修改时间 does
    settle(window);
}

bool writeChecks(const Checks& check, const QDir& output, const QString& name)
{
    QFile file(output.filePath(name));
    if (!file.open(QIODevice::WriteOnly)) return false;
    file.write(QJsonDocument(QJsonObject {{u"passed"_s, check.passed}, {u"checks"_s, check.rows}}).toJson());
    return check.passed;
}
} // namespace

bool checkRowStatesPoster(QQmlEngine* engine, const QDir& output)
{
    Checks check;
    DemoSearch demo(engine, false);
    check(demo.window != nullptr, u"row states: the search window loads: "_s + demo.error);
    if (!demo.window) return false;
    QQuickWindow* window = demo.window;
    Launcher& launcher = demo.launcher;
    check(launcher.results()->count() >= 3, u"row states: the reports are listed: "_s + QString::number(launcher.results()->count()));
    launcher.setCurrentRow(0);
    settle(window);
    // Off screen the window has room for three rows: the keyboard's, one at rest, the pointer's.
    QQuickItem* pointed = item(window->contentItem(), u"resultRow-2"_s);
    check(pointed != nullptr, u"row states: the third row is drawn"_s);
    if (pointed) {
        const QPointF at = pointed->mapToScene(QPointF(pointed->width() * 0.6, pointed->height() / 2));
        QMouseEvent move(QEvent::MouseMove, at, window->mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &move);
    }
    for (int i = 0; i < 3; ++i) // the hover's fade, the file icons
        settle(window);
    check(launcher.currentRow() == 0, u"row states: the pointer leaves the keyboard's row where it was"_s);
    check(pointed && pointed->mapToScene(QPointF(0, pointed->height())).y() <= window->height(), u"row states: the pointer's row is in the window"_s);
    check(window->grabWindow().save(output.filePath(u"row-states.png"_s)), u"row states: picture saved"_s);
    window->hide();
    return writeChecks(check, output, u"row-states.json"_s);
}

namespace {
// The pointer of --pointer-row-keys: a stand-in the windows read in place of
// the real one (PointerAfterKeys::setSource), moved onto a row with a mouse
// move sent there, as a hand moves it. The real mouse is never touched.
struct StandInPointer {
    StandInPointer() { PointerAfterKeys::setSource([this] { return at; }); }
    ~StandInPointer() { PointerAfterKeys::setSource({}); }
    StandInPointer(const StandInPointer&) = delete;
    StandInPointer& operator=(const StandInPointer&) = delete;

    // Onto `row` of `window` (its middle, left of the buttons at its end).
    void moveOnto(QQuickWindow* window, QQuickItem* row)
    {
        const QPointF scene = row->mapToScene({row->width() * 0.3, row->height() / 2});
        const QPointF global = window->mapToGlobal(scene);
        at = global.toPoint();
        QMouseEvent move(QEvent::MouseMove, scene, global, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &move);
        settle(window);
    }

    QPoint at {0, 0}; // global, logical
};

// A row of a list (ListView or GridView) as drawn.
QQuickItem* rowOf(QObject* view, int index)
{
    QQuickItem* row = nullptr;
    if (view)
        QMetaObject::invokeMethod(view, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, row), Q_ARG(int, index));
    return row;
}
} // namespace

// --approximate-note: nothing is named as typed, so the rows are guesses and a
// note over them says so (a gray 12 px line was read past: 659208 listed
// 658499-208.xlsx and was taken for found). The search window's note, drawn
// as it is and measured; the dialog bar's, as far as off screen goes (its room
// comes from DialogBar::place, in front of a real dialog: --probe-runtime
// --file-dialog-window … --file-dialog-approximate). Pictures: approximate-note-*.png.
bool checkApproximateNote(QQmlEngine* engine, const QDir& output)
{
    Checks check;
    DemoSearch demo(engine, false);
    check(demo.window != nullptr, u"approximate note: the search window loads: "_s + demo.error);
    if (!demo.window) return false;
    QQuickWindow* window = demo.window;
    Launcher& launcher = demo.launcher;
    QQuickItem* root = window->contentItem();
    const auto waitFor = [&](const auto& done) {
        QElapsedTimer limit;
        limit.start();
        while (!done() && limit.elapsed() < 6000)
            settle(window);
        return done();
    };
    auto* note = item(root, u"launcherApproximateNote"_s);
    auto* text = item(root, u"launcherApproximateText"_s);
    auto* lead = item(root, u"launcherApproximateLead"_s);
    auto* leadText = item(root, u"launcherApproximateLeadText"_s);
    auto* list = item(root, u"launcherResults"_s);
    auto* field = item(root, u"searchField"_s);
    check(note && text && lead && leadText && list && field, u"approximate note: its controls are drawn"_s);
    if (!note || !text || !lead || !leadText || !list || !field) return false;
    const auto luminance = [](const QColor& c) {
        const auto linear = [](qreal v) { return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * linear(c.redF()) + 0.7152 * linear(c.greenF()) + 0.0722 * linear(c.blueF());
    };
    const auto contrast = [&](const QColor& a, const QColor& b) {
        const qreal x = luminance(a), y = luminance(b);
        return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
    };
    check(launcher.approximateHeading().isEmpty() && !note->isVisible() && window->property("headingHeight").toInt() == 0,
        u"approximate note: files named as typed, no note and no room for one"_s);

    const auto measure = [&](const QString& query, const QString& word, const QString& picture) {
        launcher.setQuery(query);
        const bool shown = waitFor([&] { return !launcher.approximateHeading().isEmpty() && note->isVisible() && list->height() > 0; });
        check(shown, u"approximate note: %1 is a guess, the note shows"_s.arg(query));
        if (!shown)
            return;
        settle(window);
        const QString heading = launcher.approximateHeading();
        const bool inSource = launcher.approximateLead() == u"没找到"_s; // the words below are the source's: another language has its own
        check((!inSource || heading.contains(word)) && text->property("text").toString() == launcher.approximateRest()
                && leadText->property("text").toString() == launcher.approximateLead() && !launcher.approximateLead().isEmpty(),
            u"approximate note: it says [%1] | [%2]"_s.arg(launcher.approximateLead(), launcher.approximateRest()));
        const QRectF noteBox(note->mapToItem(root, QPointF(0, 0)), QSizeF(note->width(), note->height()));
        const QRectF listBox(list->mapToItem(root, QPointF(0, 0)), QSizeF(list->width(), list->height()));
        check(note->height() >= 28 && qFuzzyCompare(note->height(), window->property("headingHeight").toReal()),
            u"approximate note: %1 px high (a hint row's, not a caption's)"_s.arg(note->height()));
        const int pixels = text->property("font").value<QFont>().pixelSize();
        check(pixels >= 14, u"approximate note: its text is %1 px, the body's size"_s.arg(pixels));
        check(text->property("color").value<QColor>() == field->property("color").value<QColor>(),
            u"approximate note: in the typed text's colour, not the caption gray"_s);
        check(!text->property("truncated").toBool() && noteBox.right() <= window->width(), u"approximate note: not cut off"_s);
        check(listBox.top() >= noteBox.bottom() - 0.5, u"approximate note: the rows start under it, nothing overlaps"_s);
        if (QQuickItem* first = rowOf(list, 0))
            check(first->mapToItem(root, QPointF(0, 0)).y() >= noteBox.bottom() - 0.5, u"approximate note: the first row is under it"_s);
        else
            check(false, u"approximate note: a first row is drawn"_s);
        // The answer with a colour under it: white words (accentText) that read on it, inside the band, before the rest.
        const QRectF leadBox(lead->mapToItem(root, QPointF(0, 0)), QSizeF(lead->width(), lead->height()));
        const QRectF textBox(text->mapToItem(root, QPointF(0, 0)), QSizeF(text->width(), text->height()));
        const QColor leadFill = lead->property("color").value<QColor>();
        const qreal readable = contrast(leadFill, leadText->property("color").value<QColor>());
        check(readable >= 4.5, u"approximate note: the answer reads on its colour (contrast %1)"_s.arg(readable, 0, 'f', 1));
        check(leadText->property("font").value<QFont>().pixelSize() >= 14 && leadBox.height() >= 18, u"approximate note: the answer's block is %1 px high"_s.arg(leadBox.height()));
        check(leadBox.top() >= noteBox.top() && leadBox.bottom() <= noteBox.bottom() && leadBox.left() > noteBox.left()
                && textBox.left() >= leadBox.right() + 4,
            u"approximate note: the colour block sits inside the band, the rest after it"_s);
        // Seen: the band is not the window's own fill, and the block's colour is on the screen, not just in the properties.
        const QImage shot = window->grabWindow();
        const qreal dpr = shot.devicePixelRatio();
        const auto at = [&](qreal x, qreal y) { return shot.pixelColor(qRound(x * dpr), qRound(y * dpr)); };
        const auto apartBy = [](const QColor& a, const QColor& b) {
            return qAbs(a.red() - b.red()) + qAbs(a.green() - b.green()) + qAbs(a.blue() - b.blue());
        };
        const QColor band = at(leadBox.left() - 2, noteBox.center().y());
        const QColor beside = at(noteBox.left() + 1, noteBox.center().y());
        check(apartBy(band, beside) >= 6, u"approximate note: the band is a fill of its own (%1 apart)"_s.arg(apartBy(band, beside)));
        const QColor block = at(leadBox.left() + 3, leadBox.center().y());
        check(apartBy(block, leadFill) <= 24 && apartBy(block, band) >= 120,
            u"approximate note: the answer's colour is drawn and stands out of the band (%1 from the band)"_s.arg(apartBy(block, band)));
        check(shot.save(output.filePath(picture)), u"approximate note: picture "_s + picture);
    };
    measure(u"26q3"_s, u"相近"_s, u"approximate-note-fuzzy.png"_s);
    window->resize(440, 560); // the narrowest the box is used at
    settle(window);
    measure(u"26q3"_s, u"相近"_s, u"approximate-note-narrow.png"_s);
    window->resize(1060, 560);
    settle(window);
    measure(u"销售报高"_s, u"读音"_s, u"approximate-note-reading.png"_s);

    launcher.setQuery(u"报告"_s);
    check(waitFor([&] { return launcher.approximateHeading().isEmpty() && !note->isVisible(); }),
        u"approximate note: files named as typed again, the note goes"_s);
    check(window->property("headingHeight").toInt() == 0, u"approximate note: and its room with it"_s);

    // The dialog bar: what it would say (the line's room is in front of a real dialog).
    {
        QTemporaryDir profile;
        Favorites favorites(profile.filePath(u"favorites.json"_s));
        DialogBar bar(&demo.search, &demo.history, &favorites, {});
        bar.results()->setThumbnails(false);
        QQmlComponent component(engine, u"WinShun"_s, u"DialogBarWindow"_s);
        std::unique_ptr<QObject> barRoot(component.createWithInitialProperties({{u"bar"_s, QVariant::fromValue(&bar)}}));
        auto* barWindow = qobject_cast<QQuickWindow*>(barRoot.get());
        check(barWindow != nullptr, u"approximate note: the dialog bar loads: "_s + component.errorString());
        if (!barWindow)
            return false;
        bar.setWindow(barWindow);
        barWindow->resize(760, 360);
        showOffscreen(barWindow);
        const auto barWaits = [&](const auto& done) {
            QElapsedTimer limit;
            limit.start();
            while (!done() && limit.elapsed() < 6000)
                settle(barWindow);
            return done();
        };
        check(item(barWindow->contentItem(), u"dialogApproximateNote"_s) && item(barWindow->contentItem(), u"dialogApproximateText"_s),
            u"approximate note: the bar has its line"_s);
        bar.setQuery(u"报告"_s);
        check(barWaits([&] { return bar.results()->rowCount() > 0; }) && bar.approximateNote().isEmpty() && bar.noteHeight() == 0,
            u"approximate note: the bar, files named as typed: no line"_s);
        bar.setQuery(u"26q3"_s);
        const bool fuzzyNoted = barWaits([&] { return !bar.approximateNote().isEmpty(); });
        const QString fuzzyNote = bar.approximateNote(); // whatever the language: the two guesses say different things
        check(fuzzyNoted && !bar.approximateLead().isEmpty() && (bar.approximateLead() != u"没找到"_s || fuzzyNote.contains(u"相近"_s)),
            u"approximate note: the bar says a fuzzy guess is one: [%1] [%2]"_s.arg(bar.approximateLead(), fuzzyNote));
        bar.setQuery(u"销售报高"_s);
        const bool readingNoted = barWaits([&] { return !bar.approximateNote().isEmpty() && bar.approximateNote() != fuzzyNote; });
        check(readingNoted && (bar.approximateLead() != u"没找到"_s || bar.approximateNote().contains(u"读音"_s)),
            u"approximate note: the bar says a reading is one: [%1]"_s.arg(bar.approximateNote()));
        bar.setQuery(u"报告"_s);
        check(barWaits([&] { return bar.approximateNote().isEmpty() && bar.approximateLead().isEmpty() && bar.results()->rowCount() > 0; }),
            u"approximate note: the bar, typed on to files named: the line goes"_s);
        barWindow->hide();
    }
    return writeChecks(check, output, u"approximate-note.json"_s);
}

// --pointer-row-keys: with the keyboard on one row and the pointer moved onto
// another, the keys for a row (Ctrl+Enter, F2, Ctrl+O; Delete in the
// clipboard) take the pointer's; the arrows, typing, a hand's tremor and
// picked rows leave them the keyboard's. The search window, its panel, the
// clipboard and the dialog bar, on made-up files and an isolated history.
bool checkPointerRowKeys(QQmlEngine* engine, const QDir& output)
{
    Checks check;
    StandInPointer pointer;
    // GitHub #716: a short word marked where no other word is.
    {
        ResultModel model;
        model.setThumbnails(false);
        model.setHighlightColor(Qt::red);
        SearchResult row;
        row.name = u"Cheat Engine"_s;
        row.path = u"D:\\Cheat Engine\\Cheat Engine.exe"_s;
        model.assign({row}, {u"cheat"_s, u"e"_s});
        const QString marked = model.data(model.index(0), ResultModel::NameHtmlRole).toString();
        static const QRegularExpression engine(u"</font> <font[^>]*>(<b>)?E(</b>)?</font>ngine"_s);
        check(marked.contains(engine), u"highlight: \"cheat e\" marks the E of Engine: "_s + marked);
    }
    // Files that are there (Ctrl+Enter shows only those), the newest first:
    // the made-up reports would be forgotten as gone.
    QTemporaryDir folder;
    QStringList made;
    for (int i = 1; i <= 6; ++i) {
        QFile file(folder.filePath(u"指针行 %1.txt"_s.arg(i)));
        if (file.open(QIODevice::WriteOnly))
            made.append(QDir::toNativeSeparators(file.fileName()));
    }
    check(folder.isValid() && made.size() == 6, u"six files to point at"_s);
    if (made.size() != 6) return false;
    for (const bool panel : {false, true}) {
        const QString where = panel ? u"panel: "_s : u"search window: "_s;
        DemoSearch demo(engine, panel);
        check(demo.window != nullptr, where + u"loads: "_s + demo.error);
        if (!demo.window) return false;
        QQuickWindow* window = demo.window;
        Launcher& launcher = demo.launcher;
        {
            const auto files = demo.index.index();
            const auto lock = files->writeLock();
            const QStringList parts = QDir::toNativeSeparators(folder.path()).split(u'\\', Qt::SkipEmptyParts);
            EntryId parent = files->addRoot(parts.first().toStdString());
            for (const QString& part : parts.mid(1))
                parent = files->add(parent, part.toStdString(), EntryFlag::Directory);
            const auto now = static_cast<FileTime>(QDateTime::currentSecsSinceEpoch());
            for (int i = 0; i < made.size(); ++i)
                files->setModified(files->add(parent, QFileInfo(made[i]).fileName().toStdString(), 0), now - i * 60);
        }
        launcher.setQuery(u"指针行"_s);
        settle(window);
        QString revealed;
        launcher.setRevealer([&revealed](const QString& path) { revealed = path; return true; }); // never Explorer
        auto* field = item(window->contentItem(), panel ? u"panelSearchField"_s : u"searchField"_s);
        QObject* view = window->property("view").value<QObject*>();
        check(field && view && launcher.results()->count() == 6 && launcher.results()->pathAt(0) == made[0],
            where + u"the six files are listed, the newest first"_s);
        if (!field || !view || launcher.results()->count() != 6) return false;
        field->forceActiveFocus();
        const auto onto = [&](int row) {
            if (QQuickItem* drawn = rowOf(view, row))
                pointer.moveOnto(window, drawn);
            else
                check(false, where + u"row %1 is drawn"_s.arg(row));
        };
        // Ctrl+Enter: the row whose folder it showed (-1 for none) and the
        // current row after it, as `what` expects.
        const auto reveal = [&](int shown, int current, const QString& what) {
            revealed.clear();
            key(field, Qt::Key_Return, Qt::ControlModifier);
            settle(window);
            int got = -1;
            for (int row = 0; row < launcher.results()->count() && got < 0 && !revealed.isEmpty(); ++row)
                got = launcher.results()->pathAt(row) == revealed ? row : -1;
            check(got == shown && launcher.currentRow() == current,
                where + u"%1 (row %2 shown, row %3 current)"_s.arg(what).arg(got).arg(launcher.currentRow()));
        };
        check(launcher.currentRow() == 0, where + u"the keyboard starts on the first row"_s);

        onto(2); // the issue: the keyboard on row 1, the pointer on row 3
        reveal(2, 2, u"Ctrl+Enter shows the folder of the row under the pointer, and that row is the current one"_s);
        key(field, Qt::Key_Up); // the pointer stays on row 3
        reveal(1, 1, u"after an arrow, Ctrl+Enter is the keyboard's row again"_s);
        pointer.at += QPoint(1, 1); // a hand resting on the mouse
        reveal(1, 1, u"a tremor of the pointer leaves the keys the keyboard's"_s);

        onto(0);
        key(field, Qt::Key_F2);
        settle(window);
        auto* rename = item(window->contentItem(), u"renameBox"_s);
        check(launcher.currentRow() == 0 && rename && rename->isVisible(), where + u"F2 renames the row under the pointer"_s);
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier); // through the window: up to the box's Keys
        QCoreApplication::sendEvent(window, &escape);
        settle(window);
        check(!rename || !rename->isVisible(), where + u"Esc leaves the name as it was"_s);
        field->forceActiveFocus();

        onto(2);
        key(field, Qt::Key_O, Qt::ControlModifier);
        settle(window);
        check(window->property("menuOpen").toBool() && launcher.currentRow() == 2, where + u"Ctrl+O opens the menu of the row under the pointer"_s);
        key(field, Qt::Key_Escape);
        settle(window);
        onto(0);
        QMetaObject::invokeMethod(field, "deselect");
        field->setProperty("cursorPosition", field->property("length")); // Right at the end of the words
        key(field, Qt::Key_Right);
        settle(window);
        check(window->property("menuOpen").toBool() && launcher.currentRow() == 2,
            where + u"Right, an arrow, opens the keyboard's row's menu"_s);
        key(field, Qt::Key_Escape);
        settle(window);

        onto(1);
        launcher.setQuery(u"指针行 txt"_s); // typed: the rows it brings, under a pointer that stayed
        settle(window);
        check(launcher.results()->count() == 6, where + u"typed: the six files again"_s);
        reveal(0, 0, u"after typing, Ctrl+Enter is the first row's"_s);

        launcher.toggleSelected(0); // picked, by Ctrl+click
        onto(2);
        reveal(0, 0, u"with rows picked, the keys stay theirs"_s);
        check(launcher.results()->selectedCount() == 1, where + u"the picked row stays picked"_s);
        launcher.clearSelection();

        if (!panel) { // nothing typed: the six files kept as favorites, drawn as tiles
            Favorites favorites(demo.profile.filePath(u"favorites.json"_s));
            favorites.load();
            for (const QString& file : made)
                favorites.add(favoriteForPath(file, false));
            launcher.setFavorites(&favorites);
            launcher.setStartOptions(5, true);
            launcher.setFavoriteTiles(true);
            launcher.setScope(Launcher::All); // the start list, with the favorites
            launcher.setQuery({});
            launcher.handleShown();
            settle(window);
            QVariant tile;
            QQuickItem* tiles = item(window->contentItem(), u"favoriteTiles"_s);
            if (tiles)
                QMetaObject::invokeMethod(tiles, "tileAt", Q_RETURN_ARG(QVariant, tile), Q_ARG(QVariant, 3));
            auto* fourth = tile.value<QQuickItem*>();
            check(launcher.tileRows() == 6 && fourth && fourth->isVisible(),
                where + u"the favorites are tiles (%1 tile rows, tiles shown %2)"_s.arg(launcher.tileRows()).arg(tiles && tiles->isVisible()));
            if (fourth) {
                pointer.moveOnto(window, fourth);
                reveal(3, 3, u"Ctrl+Enter shows the folder of the tile under the pointer"_s);
            }
            launcher.setFavorites(nullptr); // before they go
        }
        window->hide();
    }

    // The clipboard: Delete on the entry under the pointer.
    {
        QTemporaryDir profile;
        ClipStore store(profile.filePath(u"clipboard"_s));
        check(store.open(QDateTime::currentMSecsSinceEpoch()), u"clipboard: an isolated history opens"_s);
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        QList<qint64> ids; // the newest first, as listed
        for (int i = 0; i < 4; ++i)
            ids.prepend(store.add(ClipCapture {.kind = ClipKind::Text, .text = u"第 %1 段文字"_s.arg(4 - i), .source = u"记事本"_s}, now + i));
        ClipboardWatcher watcher({.record = false}, {});
        Clipboard clipboard(&store, &watcher);
        clipboard.setRowOptions(u"select"_s, u"standard"_s, SystemTheme::uiSize());
        clipboard.setState(true, false, u"Win+V"_s);
        clipboard.setActive(true);
        Placement placement(profile.filePath(u"state.ini"_s), u"Clipboard"_s);
        WindowFrame frame(false);
        QQmlComponent component(engine, u"WinShun"_s, u"ClipboardWindow"_s);
        std::unique_ptr<QObject> root(component.createWithInitialProperties({
            {u"clipboard"_s, QVariant::fromValue(&clipboard)}, {u"placement"_s, QVariant::fromValue(&placement)},
            {u"frame"_s, QVariant::fromValue(&frame)}}));
        auto* window = qobject_cast<QQuickWindow*>(root.get());
        check(window != nullptr, u"clipboard: loads: "_s + component.errorString());
        if (!window) return false;
        window->create();
        frame.setWindow(window);
        clipboard.handleShown();
        showOffscreen(window);
        auto* field = item(window->contentItem(), u"clipboardSearchField"_s);
        auto* list = item(window->contentItem(), u"clipboardEntries"_s);
        check(field && list && clipboard.items()->count() == 4, u"clipboard: the four entries are listed"_s);
        if (!field || !list || clipboard.items()->count() != 4) return false;
        field->forceActiveFocus();
        const auto listed = [&] {
            QList<qint64> now;
            for (int i = 0; i < clipboard.items()->count(); ++i)
                now.append(clipboard.items()->idAt(i));
            return now;
        };
        if (QQuickItem* row = rowOf(list, 2))
            pointer.moveOnto(window, row);
        key(field, Qt::Key_Delete);
        settle(window);
        check(listed() == QList<qint64> {ids[0], ids[1], ids[3]}, u"clipboard: Delete removes the entry under the pointer"_s);
        const int first = list->property("currentIndex").toInt(); // the row of the entry deleted, the pointer still on it
        key(field, Qt::Key_Up);
        const int after = list->property("currentIndex").toInt();
        pointer.at += QPoint(1, 0);
        key(field, Qt::Key_Delete);
        settle(window);
        QStringList left;
        for (const qint64 id : listed())
            left.append(QString::number(ids.indexOf(id)));
        check(first == 2 && after == 1 && listed() == QList<qint64> {ids[0], ids[3]},
            u"clipboard: after an arrow, Delete is the keyboard's entry (row %1 → %2, left %3)"_s.arg(first).arg(after).arg(left.join(u',')));
        window->hide();
    }

    // Menu aim (GitHub #713): on its way to the preview beside the rows the
    // pointer passes them; the preview stays with the row it came from.
    {
        DemoSearch demo(engine, true);
        check(demo.window != nullptr, u"panel preview: loads: "_s + demo.error);
        if (!demo.window) return false;
        FilePreview preview;
        preview.setBuiltInOnly(true);
        demo.launcher.setPreview(&preview);
        demo.launcher.togglePreview(0);
        settle(demo.window);
        QRectF area;
        QMetaObject::invokeMethod(demo.window, "previewArea", Q_RETURN_ARG(QRectF, area));
        check(demo.launcher.panelPreviewOpen() && !area.isEmpty(), u"panel preview: beside the rows"_s);
        const auto hover = [&](int row, QPointF at) {
            QMetaObject::invokeMethod(demo.window, "rowHoverMoved", Q_ARG(QVariant, row), Q_ARG(QVariant, at));
        };
        const auto shows = [&](int row) {
            return demo.launcher.contentPane()->isPreviewingResult(demo.launcher.results()->pathAt(row));
        };
        const auto pump = [](int milliseconds) {
            QElapsedTimer timer;
            timer.start();
            while (timer.elapsed() < milliseconds)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        };
        QPointF at(area.left() - 300, area.top() + 40);
        hover(0, at);
        hover(1, at += {30, 6});
        for (int step = 0; step < 4; ++step) { // 240 ms over two rows, past the 200 ms dwell
            pump(60);
            hover(1 + step / 2, at += {40, 8});
        }
        check(shows(0), u"panel preview: rows passed on the way to it do not take it"_s);
        pump(500);
        check(shows(2), u"panel preview: stopped on one of them, it is taken"_s);
        hover(1, at += {0, 40});
        pump(350);
        check(shows(1), u"panel preview: moving down the list follows as before"_s);
        demo.window->hide();
    }

    // The dialog bar: Ctrl+O on the row under the pointer.
    {
        DemoSearch demo(engine, false);
        demo.window->hide();
        QTemporaryDir profile;
        Favorites favorites(profile.filePath(u"favorites.json"_s));
        DialogBar bar(&demo.search, &demo.history, &favorites, {});
        bar.results()->setThumbnails(false); // made-up paths
        QQmlComponent component(engine, u"WinShun"_s, u"DialogBarWindow"_s);
        std::unique_ptr<QObject> root(component.createWithInitialProperties({{u"bar"_s, QVariant::fromValue(&bar)}}));
        auto* window = qobject_cast<QQuickWindow*>(root.get());
        check(window != nullptr, u"dialog bar: loads: "_s + component.errorString());
        if (!window) return false;
        bar.setWindow(window);
        window->resize(760, 360);
        showOffscreen(window);
        bar.setQuery(u"报告"_s);
        settle(window);
        auto* field = item(window->contentItem(), u"dialogSearchField"_s);
        auto* list = item(window->contentItem(), u"dialogResults"_s);
        check(field && list, u"dialog bar: its field and list"_s);
        if (!field || !list) return false;
        // Open, as in front of a dialog (DialogBar::place gives it rows only
        // then; off screen it never is): visible, three rows high.
        list->setProperty("visible", true);
        list->setHeight(3 * bar.rowHeight());
        settle(window);
        field->forceActiveFocus();
        if (QQuickItem* row = rowOf(list, 2))
            pointer.moveOnto(window, row);
        else
            check(false, u"dialog bar: its third row is drawn"_s);
        key(field, Qt::Key_O, Qt::ControlModifier);
        settle(window);
        check(window->property("menuOpen").toBool() && list->property("currentIndex").toInt() == 2,
            u"dialog bar: Ctrl+O opens the menu of the row under the pointer (row %1 current)"_s
                .arg(list->property("currentIndex").toInt()));
        key(field, Qt::Key_Escape);
        window->hide();

        // The tab chosen over 最近 is there the next time (GitHub #708).
        const QString state = profile.filePath(u"bar-state.ini"_s);
        bar.setStateFile(state);
        bar.setRecentGroup(u"files"_s);
        DialogBar again(&demo.search, &demo.history, &favorites, {});
        again.setStateFile(state);
        check(again.recentGroup() == u"files", u"dialog bar: 最近's tab chosen is kept"_s);
    }
    // A pill rested on is picked where hover picks (the dialog bar with
    // 悬停打开列表, GitHub #708); elsewhere only a click does.
    {
        QQmlComponent component(engine);
        component.setData(R"(import QtQuick
import WinShun
FavoriteGroupStrip {
    width: 300; height: 28; current: ""; hoverSelects: true
    groups: [{ id: "", name: "文件夹", count: 3 }, { id: "files", name: "文件", count: 2 }]
    property var picked: []
    onSelected: (groupId) => picked = picked.concat([groupId])
})", QUrl(u"qrc:/qt/qml/WinShun/probe.qml"_s));
        std::unique_ptr<QObject> root(component.create());
        auto* strip = qobject_cast<QQuickItem*>(root.get());
        check(strip != nullptr, u"pills: load: "_s + component.errorString());
        if (!strip) return false;
        QQuickWindow window;
        window.resize(300, 28);
        strip->setParentItem(window.contentItem());
        showOffscreen(&window);
        settle(&window);
        QQuickItem* pill = item(window.contentItem(), u"favoriteGroupChip-files"_s);
        check(pill != nullptr, u"pills: the second one is drawn"_s);
        if (!pill) return false;
        const auto restOn = [&](qreal across) {
            const QPointF at = pill->mapToScene({pill->width() * across, pill->height() / 2});
            QMouseEvent move(QEvent::MouseMove, at, window.mapToGlobal(at), Qt::NoButton, {}, {});
            QCoreApplication::sendEvent(&window, &move);
            QElapsedTimer timer;
            timer.start();
            while (timer.elapsed() < 300)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            return strip->property("picked").toStringList();
        };
        check(restOn(0.5) == QStringList {u"files"_s}, u"pills: rested on with hover picking, picked once"_s);
        strip->setProperty("hoverSelects", false);
        check(restOn(0.6).size() == 1, u"pills: without it, resting picks nothing"_s);
        window.hide();
        strip->setParentItem(nullptr); // the window goes first
    }
    return writeChecks(check, output, u"pointer-row-keys.json"_s);
}

bool checkPureSearch(QQmlEngine* engine, const QDir& output)
{
    Checks check;
    QTemporaryDir profile;
    IndexService index(profile.filePath(u"index"_s), {});
    {
        const auto lock = index.index()->writeLock();
        const auto drive = index.index()->addRoot("D:");
        index.index()->add(drive, "report.txt", 0);
        for (int i = 0; i < 25; ++i) // more than the most rows the box can be set to
            index.index()->add(drive, QByteArray("ledger-") + QByteArray::number(i) + ".txt", 0);
    }
    AppCatalog apps;
    apps.setApps(std::make_shared<const AppList>());
    SystemCatalog places;
    places.setPlaces(std::make_shared<const PlaceList>());
    SearchEngine search(&index, &apps, &places);
    History history(profile.filePath(u"history.txt"_s));
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.results()->setThumbnails(false);
    launcher.setContentOptions(false, {}, {}, true, true);
    ClipStore store(profile.filePath(u"clipboard"_s));
    store.open(QDateTime::currentMSecsSinceEpoch());
    ClipboardWatcher watcher({.record = false}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(profile.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> root(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"placement"_s, QVariant::fromValue(&placement)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    check(window != nullptr, u"pure search loads production Main: "_s + component.errorString());
    if (!window) return false;
    window->create();
    frame.setWindow(window);
    launcher.setWindow(window);
    placement.setWindow(window);
    placement.rememberWidth(760, 640);
    showOffscreen(window);
    auto* field = item(window->contentItem(), u"searchField"_s);
    auto* footer = item(window->contentItem(), u"launcherFooter"_s);
    auto* tabs = item(window->contentItem(), u"searchScopeTabs"_s);
    auto* expand = item(window->contentItem(), u"searchExpandButton"_s);
    check(field && footer && tabs && expand, u"production controls are available"_s);
    if (!field || !footer || !tabs || !expand) return false;
    check(footer->isVisible() && tabs->isVisible() && expand->isVisible(), u"default keeps familiar controls"_s);
    launcher.setPureSearch(true);
    launcher.setQuery(u"   "_s);
    settle(window);
    check(window->property("pureEmpty").toBool() && !footer->isVisible() && !tabs->isVisible() && !expand->isVisible(),
        u"whitespace-only query hides auxiliary controls"_s);
    check(launcher.results()->count() == 0 && !launcher.searching(), u"empty pure search has no hidden actionable results or pending search"_s);
    const int emptyHeight = window->height();
    check(field->width() > window->width() * 0.8, u"input reclaims the controls' width"_s);
    check(emptyHeight < 100, u"empty launcher keeps no results or footer gap"_s);
    launcher.setQuery({});
    settle(window);
    check(window->grabWindow().save(output.filePath(u"pure-empty.png"_s)), u"capture empty pure search"_s);
    QInputMethodEvent composing(u"zhong"_s, {});
    QCoreApplication::sendEvent(field, &composing);
    check(!window->property("pureEmpty").toBool(), u"IME composition restores controls before committing the query"_s);
    // Its letters are searched before a candidate is chosen (GitHub #157), Microsoft Pinyin's separators left out.
    check(launcher.query() == u"zhong"_s && field->property("text").toString().isEmpty(),
        u"IME composition: the letters are the query, the field's text is the input method's"_s);
    QInputMethodEvent separated(u"re'port"_s, {});
    QCoreApplication::sendEvent(field, &separated);
    settle(window);
    check(launcher.query() == u"report"_s && launcher.results()->count() == 1, u"IME composition finds rows by its letters"_s);
    QInputMethodEvent endComposition;
    QCoreApplication::sendEvent(field, &endComposition);
    check(launcher.query().isEmpty(), u"IME composition given up: nothing typed"_s);
    launcher.setQuery(u"report"_s);
    settle(window);
    check(launcher.results()->count() == 1, u"typing searches the real index"_s);
    // The scope tabs and the footer come back; the two keys right of the tabs
    // (the history, the panel) stay away in this mode (GitHub #185, #244),
    // and the tabs take their place at the box's edge.
    check(!window->property("pureEmpty").toBool() && footer->isVisible() && tabs->isVisible(),
        u"typing restores the results' controls"_s);
    {
        auto* historyKey = item(window->contentItem(), u"queryHistoryButton"_s);
        check(!expand->isVisible() && historyKey && !historyKey->isVisible(), u"pure search keeps the history and panel keys away while typing"_s);
        const qreal tabsRight = tabs->mapToItem(window->contentItem(), QPointF(tabs->width(), 0)).x();
        check(window->width() - tabsRight < 32, u"the scope tabs end at the box's edge"_s);
    }
    check(window->height() > emptyHeight, u"results expand the window"_s);
    check(window->grabWindow().save(output.filePath(u"pure-results.png"_s)), u"capture populated search"_s);
    launcher.setQuery({});
    settle(window);
    check(window->height() == emptyHeight && launcher.results()->count() == 0, u"clearing returns to one input and removes stale results"_s);
    bool dismissed = false;
    const auto connection = QObject::connect(&launcher, &Launcher::dismissRequested, [&] { dismissed = true; });
    key(field, Qt::Key_Return);
    check(!dismissed, u"Enter on the empty input cannot open a hidden result"_s);
    QObject::disconnect(connection);
    key(field, Qt::Key_Tab);
    check(launcher.scope() == Launcher::Files, u"hidden scope controls keep Tab navigation"_s);
    launcher.setPanel(true);
    settle(window);
    check(!window->property("pureEmpty").toBool(), u"full search panel is not collapsed by pure mode"_s);
    launcher.setPanel(false);
    launcher.setFolderSearch(true);
    settle(window);
    check(!window->property("pureEmpty").toBool() && footer->isVisible(), u"folder search keeps its context and controls"_s);
    launcher.setFolderSearch(false);
    launcher.setInTaskbarBox(true);
    settle(window);
    check(!window->property("pureEmpty").toBool(), u"taskbar input keeps its existing presentation"_s);
    launcher.setInTaskbarBox(false);
    launcher.setPureSearch(false);
    {
        // 范围标签 › 合成一个按钮 (GitHub #185, #244): one key saying the
        // current scope in the tabs' place; a click goes to the next, as Tab does.
        launcher.setQuery(u"report"_s);
        launcher.setScope(Launcher::All);
        settle(window);
        auto* scopeKey = item(window->contentItem(), u"searchScopeKey"_s);
        check(scopeKey && !scopeKey->isVisible() && tabs->isVisible(), u"the scopes are tabs side by side unless chosen"_s);
        launcher.setScopeButton(true);
        settle(window);
        check(scopeKey && scopeKey->isVisible() && !tabs->isVisible(), u"one scope key takes the tabs' place"_s);
        if (scopeKey) {
            const qreal keyRight = scopeKey->mapToItem(window->contentItem(), QPointF(scopeKey->width(), 0)).x();
            const qreal fieldRight = field->mapToItem(window->contentItem(), QPointF(field->width(), 0)).x();
            check(fieldRight <= scopeKey->mapToItem(window->contentItem(), QPointF(0, 0)).x() && keyRight <= window->width(),
                u"the field ends before the scope key, the key inside the box"_s);
            const Launcher::Scope before = launcher.scope();
            QMetaObject::invokeMethod(scopeKey, "next");
            settle(window);
            check(launcher.scope() != before, u"a click on the scope key goes to the next scope"_s);
            check(window->grabWindow().save(output.filePath(u"scope-key.png"_s)), u"capture the scope key"_s);
            key(field, Qt::Key_Tab);
            settle(window);
            check(scopeKey->isVisible(), u"Tab moves through the scopes with the key as with the tabs"_s);
        }
        launcher.setScopeButton(false);
        launcher.setScope(Launcher::All);
        launcher.setQuery({});
        settle(window);
    }
    settle(window);
    check(footer->isVisible() && tabs->isVisible(), u"switching off restores the original presentation"_s);
    // 设置 › 外观 › 搜索框显示行数 (Settings::maxRows): the box is as tall as
    // that many rows, where the screen has the room.
    launcher.setScope(Launcher::All);
    launcher.setQuery(u"ledger"_s);
    settle(window);
    const int rowHeight = window->property("rowHeight").toInt();
    const auto rows = [&] { return window->property("listRows").toInt(); };
    check(launcher.results()->count() == 25, u"rows: 25 found, got %1"_s.arg(launcher.results()->count()));
    check(window->property("maxRows").toInt() == 8 && rows() == 8, u"rows: 8 by default, shows %1"_s.arg(rows()));
    const int eightHeight = window->height();
    launcher.setMaxRows(12);
    settle(window);
    const int fit = window->property("fitRows").toInt();
    check(window->property("maxRows").toInt() == 12 && fit > 8 && rows() == fit,
        u"rows: set to 12, fits %1, shows %2"_s.arg(fit).arg(rows()));
    check(window->height() == eightHeight + (fit - 8) * rowHeight,
        u"rows: the window grows by the rows added (%1 -> %2, rows of %3)"_s.arg(eightHeight).arg(window->height()).arg(rowHeight));
    check(window->grabWindow().save(output.filePath(u"rows-12.png"_s)), u"capture 12 rows"_s);
    launcher.setMaxRows(4);
    settle(window);
    check(rows() == 4 && window->height() == eightHeight - 4 * rowHeight, u"rows: set to 4, shows %1"_s.arg(rows()));
    launcher.setFolderSearch(true);
    settle(window);
    check(window->property("maxRows").toInt() == 4, u"rows: a folder's box follows a setting under 6"_s);
    launcher.setMaxRows(20);
    settle(window);
    check(window->property("maxRows").toInt() == 6, u"rows: a folder's box stays at 6"_s);
    launcher.setFolderSearch(false);
    launcher.setMaxRows(99);
    check(launcher.maxRows() == 20, u"rows: never more than 20"_s);
    launcher.setMaxRows(8);
    launcher.setQuery({});
    settle(window);
    {
        // Web searches (GitHub #320): a site's keyword after the words puts
        // its search on top as before them; nothing found, a row searches the
        // first site that does (没有结果时用网页搜索), unless switched off.
        const auto shows = [&](int count) {
            QElapsedTimer waiting;
            waiting.start();
            while ((launcher.searching() || launcher.results()->count() != count) && waiting.elapsed() < 3000)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            settle(window);
            return !launcher.searching() && launcher.results()->count() == count;
        };
        const auto first = [&] { return launcher.results()->at(0); };
        launcher.setWebShortcuts({{u"page"_s, u"A page"_s, u"https://example.com/page"_s, {}},
            {u"gg"_s, u"Google"_s, u"https://www.google.com/search?q=%s"_s, {}},
            {u"bd"_s, u"Baidu"_s, u"https://www.baidu.com/s?wd=%s"_s, {}}});
        launcher.setQuery(u"report gg"_s);
        check(shows(1) && first()->isWeb() && first()->keyword == u"gg" && first()->words == u"report",
            u"web: the keyword after the words searches its site for them"_s);
        launcher.setQuery(u"how to cook eggs"_s);
        check(shows(1) && first()->isWeb() && first()->keyword == u"gg"
                && first()->target == u"https://www.google.com/search?q=how%20to%20cook%20eggs",
            u"web: nothing found, a row searches the first site that searches"_s);
        check(!window->property("showEmptyState").toBool(), u"web: that row stands in for the empty state"_s);
        check(window->grabWindow().save(output.filePath(u"web-fallback.png"_s)), u"capture the web search row"_s);
        launcher.setQuery(u"report"_s);
        check(shows(1) && !first()->isWeb(), u"web: something found, no such row"_s);
        launcher.setWebFallback(false);
        launcher.setQuery(u"how to cook eggs"_s);
        check(shows(0), u"web: switched off, nothing found lists nothing"_s);
        settle(window);
        check(window->property("showEmptyState").toBool(), u"web: and says so as before"_s);
        launcher.setWebFallback(true);
        launcher.setWebShortcuts({});
        launcher.setQuery({});
        settle(window);
    }
    {
        // 搜索面板空着时列出全部文件 (Settings::panelListsAll, GitHub #321):
        // on, the empty panel lists every file as Everything does; off,
        // nothing until something is typed or a filter chosen.
        const auto lists = [&](int count) {
            QElapsedTimer waiting;
            waiting.start();
            while ((launcher.searching() || launcher.results()->count() != count) && waiting.elapsed() < 3000)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            settle(window);
            return !launcher.searching() && launcher.results()->count() == count;
        };
        window->resize(900, 600);
        launcher.setPanel(true);
        launcher.handleShown(); // asks again, as the app does after sizing the window
        check(lists(26), u"panel: empty, it lists every file by default"_s);
        launcher.setPanelListsAll(false);
        check(lists(0), u"panel: set so, empty it lists nothing"_s);
        check(window->grabWindow().save(output.filePath(u"panel-empty.png"_s)), u"capture the empty panel"_s);
        launcher.setQuery(u"ledger"_s);
        check(lists(25), u"panel: words typed are searched as ever"_s);
        launcher.setQuery({});
        check(lists(0), u"panel: cleared, nothing again"_s);
        launcher.setFolderFilter(u"D:\\"_s);
        check(lists(26), u"panel: a folder chosen is something asked for, and lists"_s);
        launcher.setFolderFilter({});
        check(lists(0), u"panel: the filter gone, nothing again"_s);
        launcher.setPanelListsAll(true);
        check(lists(26), u"panel: switched back on, every file at once"_s);
        launcher.setPanel(false);
        launcher.handleShown(); // asks again, as the app does after sizing the window
        settle(window);
    }
    check(!window->isActive(), u"probe never activates the user's desktop"_s);
    QFile report(output.filePath(u"pure-search.json"_s));
    if (!report.open(QIODevice::WriteOnly)) return false;
    report.write(QJsonDocument(QJsonObject {{u"passed"_s, check.passed}, {u"checks"_s, check.rows}}).toJson());
    return check.passed;
}

bool checkPluginReviewSettings(QQuickWindow* window, SettingsEditor* editor, const QDir& output)
{
    Checks check;
    QMetaObject::invokeMethod(window, "showSetting", Q_ARG(QVariant, u"appearance"_s), Q_ARG(QVariant, 0),
        Q_ARG(QVariant, QCoreApplication::translate("SettingsWindow", "纯净搜索模式")));
    settle(window);
    auto* toggle = item(window->contentItem(), u"pureSearchToggle"_s);
    check(toggle && toggle->isVisible(), u"pure mode has a searchable settings entry"_s);
    if (!toggle) return false;
    QMetaObject::invokeMethod(toggle, "toggled", Q_ARG(bool, true));
    Settings restored;
    restored.load();
    check(restored.pureSearch && editor->pureSearch(), u"the real toggle saves pure mode"_s);
    check(window->grabWindow().save(output.filePath(u"pure-setting.png"_s)), u"capture pure mode setting"_s);
    QTemporaryDir temporary;
    plugin::Host host({.userPluginDir = temporary.filePath(u"installed"_s), .dataRoot = temporary.filePath(u"data"_s),
        .elevatedHost = false});
    editor->plugins()->setHost(&host);
    const auto detach = qScopeGuard([&] { editor->plugins()->setHost(nullptr); });
    const QString candidate = temporary.filePath(u"candidate"_s);
    QDir().mkpath(candidate);
    const auto manifest = [&](const QString& version) {
        QFile file(QDir(candidate).filePath(u"plugin.json"_s));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        file.write(QJsonDocument(QJsonObject {{u"manifest"_s, 1}, {u"id"_s, u"probe.native"_s},
            {u"name"_s, u"社区原生工具 / Community native tool"_s}, {u"version"_s, version},
            {u"homepage"_s, u"https://example.test/native"_s},
            {u"runtime"_s, QJsonObject {{u"mode"_s, u"once"_s}, {u"program"_s, u"tool.exe"_s}}},
            {u"commands"_s, QJsonArray {QJsonObject {{u"id"_s, u"go"_s}, {u"keyword"_s, u"probe"_s}}}}}).toJson());
        return true;
    };
    check(manifest(u"1.0.0"_s), u"create isolated native candidate"_s);
    QFile executable(QDir(candidate).filePath(u"tool.exe"_s));
    if (!executable.open(QIODevice::WriteOnly)) return false;
    executable.write("MZ not executable: this probe must never run a plugin");
    executable.close();
    const auto request = [&] { editor->plugins()->installFrom(candidate, u"probe.native"_s, u"Native"_s, false, true); settle(window); };
    request();
    // The dialog's parts, looked for each time: closing it destroys them
    // (PluginDialog.qml's Loader), and one kept from before is gone.
    const auto part = [&](const QString& name) { return item(window->contentItem(), name); };
    const auto shown = [&](const QString& name) {
        const QQuickItem* found = part(name);
        return found && found->isVisible();
    };
    const auto escape = [&] {
        if (QQuickItem* card = part(u"pluginDialogCard"_s))
            key(card, Qt::Key_Escape);
        settle(window);
    };
    const auto accept = [&] {
        if (QQuickItem* button = part(u"pluginDialogAccept"_s))
            QMetaObject::invokeMethod(button, "clicked");
        settle(window);
    };
    check(shown(u"unreviewedPluginWarning"_s) && part(u"pluginDialogAccept"_s) && part(u"pluginDialogCard"_s),
        u"first install shows the real risk confirmation"_s);
    check(shown(u"pluginInstallSource"_s), u"the confirmation provides an explicit web-source action"_s);
    check(!host.catalog().find(u"probe.native"_s), u"nothing installed before confirmation"_s);
    check(window->grabWindow().save(output.filePath(u"native-confirm.png"_s)), u"capture native installation warning"_s);
    escape();
    check(!shown(u"unreviewedPluginWarning"_s) && !host.catalog().find(u"probe.native"_s), u"Escape cancels without installing"_s);
    request();
    accept();
    const auto installedVersion = [&] {
        const auto* entry = host.catalog().find(u"probe.native"_s);
        return entry && entry->manifest ? entry->manifest->version : QString();
    };
    check(installedVersion() == u"1.0.0", u"explicit confirmation installs the candidate"_s);
    check(!host.catalog().enabled(u"probe.native"_s), u"installation does not enable or execute the native plugin"_s);
    check(manifest(u"1.1.0"_s), u"prepare an update with identical permissions"_s);
    // Confirmed once, when installed: an update is no unreviewed install (as the library asks it).
    const auto update = [&] { editor->plugins()->installFrom(candidate, u"probe.native"_s, u"Native"_s, false, false); settle(window); };
    update();
    check(shown(u"pluginDialogAccept"_s) && !shown(u"unreviewedPluginWarning"_s) && installedVersion() == u"1.0.0",
        u"an update asks to replace, without the unreviewed warning"_s);
    escape();
    check(installedVersion() == u"1.0.0", u"rejecting an update preserves the old version"_s);
    update();
    accept();
    check(installedVersion() == u"1.1.0", u"confirmed update reaches the installed catalog"_s);
    // Read a local index through the production gallery. Preview sample rows
    // cannot prove that new model roles reach the actual delegate.
    const QString indexPath = temporary.filePath(u"插件库索引.json"_s);
    QFile indexFile(indexPath);
    if (!indexFile.open(QIODevice::WriteOnly)) return false;
    indexFile.write(QJsonDocument(QJsonObject {{u"schema"_s, 1}, {u"plugins"_s, QJsonArray {QJsonObject {
        {u"id"_s, u"probe.native"_s}, {u"name"_s, u"Community native tool"_s}, {u"version"_s, u"1.2.0"_s},
        {u"description"_s, u"An open-source native utility. Review its source before installing."_s},
        {u"runtime"_s, QJsonObject {{u"mode"_s, u"once"_s}, {u"program"_s, u"tool.exe"_s}}},
        {u"review"_s, u"unreviewed-native"_s}, {u"url"_s, temporary.filePath(u"unused.wsplugin"_s)},
        {u"size"_s, 1}, {u"sha256"_s, QString(64, u'a')}}}}}).toJson());
    indexFile.close();
    const std::wstring oldIndex = qEnvironmentVariable("WINSHUN_PLUGIN_INDEX").toStdWString();
    const bool hadIndex = qEnvironmentVariableIsSet("WINSHUN_PLUGIN_INDEX");
    // qputenv interprets bytes in the Windows ANSI code page. Keep the local
    // index path Unicode even when that code page cannot represent its name.
    check(::_wputenv_s(L"WINSHUN_PLUGIN_INDEX", indexPath.toStdWString().c_str()) == 0
            && qEnvironmentVariable("WINSHUN_PLUGIN_INDEX") == indexPath,
        u"configure a Unicode local plugin index"_s);
    const auto restoreIndex = qScopeGuard([&] {
        ::_wputenv_s(L"WINSHUN_PLUGIN_INDEX", hadIndex ? oldIndex.c_str() : L"");
    });
    Settings gallerySettings;
    SettingsEditor galleryEditor(gallerySettings, u"software"_s);
    galleryEditor.plugins()->setHost(&host);
    auto* gallery = galleryEditor.plugins()->gallery();
    gallery->refresh();
    QElapsedTimer fetchTime;
    fetchTime.start();
    while (gallery->fetching() && fetchTime.elapsed() < 5000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    auto* model = gallery->list();
    check(model->rowCount() == 1, u"production gallery loads the unreviewed native index entry"_s);
    check(gallery->updatableCount() == 1, u"an unreviewed native plugin's update is in Update all (confirmed when installed)"_s);
    QVariantMap properties {{u"gallery"_s, QVariant::fromValue(gallery)}};
    const auto roles = model->roleNames();
    for (auto it = roles.begin(); it != roles.end(); ++it)
        properties.insert(QString::fromUtf8(it.value()), model->data(model->index(0), it.key()));
    check(properties.value(u"unreviewed"_s).toBool() && !properties.value(u"reviewLabel"_s).toString().isEmpty(),
        u"gallery exposes the real risk flag and readable label"_s);
    QQmlComponent entry(qmlEngine(window), u"WinShun"_s, u"PluginGalleryEntry"_s);
    std::unique_ptr<QObject> entryObject(entry.createWithInitialProperties(properties));
    auto* entryItem = qobject_cast<QQuickItem*>(entryObject.get());
    check(entryItem != nullptr, u"production gallery delegate accepts the actual model roles: "_s + entry.errorString());
    if (entryItem) {
        QQuickWindow galleryWindow;
        galleryWindow.setColor(window->color()); // the card's transparent surface belongs on the current theme
        galleryWindow.setWidth(640);
        entryItem->setParentItem(galleryWindow.contentItem());
        entryItem->setPosition({20, 20});
        entryItem->setWidth(600);
        galleryWindow.setHeight(static_cast<int>(std::ceil(entryItem->implicitHeight())) + 40);
        showOffscreen(&galleryWindow);
        check(galleryWindow.grabWindow().save(output.filePath(u"native-gallery-card.png"_s)), u"capture native classification on the real card"_s);
        entryItem->setParentItem(nullptr);
    }
    galleryEditor.plugins()->setHost(nullptr);
    check(!window->isActive(), u"settings checks leave desktop focus untouched"_s);
    QFile report(output.filePath(u"plugin-review-settings.json"_s));
    if (!report.open(QIODevice::WriteOnly)) return false;
    report.write(QJsonDocument(QJsonObject {{u"passed"_s, check.passed}, {u"checks"_s, check.rows}}).toJson());
    return check.passed;
}

bool checkPluginGallerySettings(QQuickWindow* window, SettingsEditor* editor, const QDir& output)
{
    Checks check;
    QTemporaryDir temporary;
    const QString userDir = temporary.filePath(u"installed"_s);
    const QString bundledDir = temporary.filePath(u"bundled"_s);
    const auto writePlugin = [&](const QString& root, const QString& id, const QJsonObject& manifest, bool dummyExe = false) {
        const QString dir = QDir(root).filePath(id);
        QDir().mkpath(dir);
        QFile file(QDir(dir).filePath(u"plugin.json"_s));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return false;
        file.write(QJsonDocument(manifest).toJson());
        if (dummyExe) {
            QFile exe(QDir(dir).filePath(u"tool.exe"_s));
            if (!exe.open(QIODevice::WriteOnly))
                return false;
            exe.write("MZ dummy");
        }
        return true;
    };
    const auto zeroCmd = [](const QString& kw) {
        return QJsonObject {{u"id"_s, u"go"_s}, {u"title"_s, u"运行"_s}, {u"keyword"_s, kw},
            {u"run"_s, QJsonObject {{u"folder"_s, u"C:\\"_s}}}};
    };
    check(writePlugin(userDir, u"probe.manifest"_s, QJsonObject {
              {u"manifest"_s, 1}, {u"id"_s, u"probe.manifest"_s},
              {u"name"_s, QJsonObject {{u"zh"_s, u"配置插件"_s}, {u"en"_s, u"Configured plugin"_s}}},
              {u"version"_s, u"1.0.0"_s}, {u"author"_s, u"LingCore"_s},
              {u"description"_s, u"带有清单设置项的已安装插件"_s},
              {u"commands"_s, QJsonArray {zeroCmd(u"cfg"_s)}},
              {u"settings"_s, QJsonArray {QJsonObject {{u"key"_s, u"token"_s}, {u"type"_s, u"text"_s},
                                  {u"title"_s, u"令牌"_s}, {u"default"_s, u"abc"_s}}}}}),
        u"write installed manifest-settings plugin fixture"_s);
    check(writePlugin(userDir, u"probe.window"_s, QJsonObject {
              {u"manifest"_s, 1}, {u"id"_s, u"probe.window"_s},
              {u"name"_s, QJsonObject {{u"zh"_s, u"独立设置插件"_s}, {u"en"_s, u"Window settings plugin"_s}}},
              {u"version"_s, u"1.0.0"_s}, {u"author"_s, u"LingCore"_s},
              {u"description"_s, u"带独立设置窗口的已安装插件"_s},
              {u"runtime"_s, QJsonObject {{u"mode"_s, u"resident"_s}, {u"program"_s, u"tool.exe"_s}, {u"start"_s, u"lazy"_s}}},
              {u"permissions"_s, QJsonArray {u"ui"_s}},
              {u"settingsWindow"_s, true},
              {u"commands"_s, QJsonArray {QJsonObject {{u"id"_s, u"cap"_s}, {u"title"_s, u"独立设置"_s}, {u"keyword"_s, u"cap"_s}}}}}, true),
        u"write installed settingsWindow plugin fixture"_s);
    check(writePlugin(userDir, u"probe.disabled"_s, QJsonObject {
              {u"manifest"_s, 1}, {u"id"_s, u"probe.disabled"_s},
              {u"name"_s, QJsonObject {{u"zh"_s, u"已停用插件"_s}, {u"en"_s, u"Disabled plugin"_s}}},
              {u"version"_s, u"1.0.0"_s}, {u"author"_s, u"LingCore"_s},
              {u"description"_s, u"安装但当前已停用的插件"_s},
              {u"runtime"_s, QJsonObject {{u"mode"_s, u"resident"_s}, {u"program"_s, u"tool.exe"_s}, {u"start"_s, u"lazy"_s}}},
              {u"permissions"_s, QJsonArray {u"ui"_s}},
              {u"settingsWindow"_s, true},
              {u"commands"_s, QJsonArray {QJsonObject {{u"id"_s, u"off"_s}, {u"title"_s, u"停用"_s}, {u"keyword"_s, u"off"_s}}}}}, true),
        u"write installed disabled plugin fixture"_s);
    check(writePlugin(userDir, u"probe.update"_s, QJsonObject {
              {u"manifest"_s, 1}, {u"id"_s, u"probe.update"_s},
              {u"name"_s, QJsonObject {{u"zh"_s, u"可更新插件"_s}, {u"en"_s, u"Updatable plugin"_s}}},
              {u"version"_s, u"1.0.0"_s}, {u"author"_s, u"LingCore"_s},
              {u"description"_s, u"已安装且插件库有新版本"_s},
              {u"commands"_s, QJsonArray {zeroCmd(u"upd"_s)}},
              {u"settings"_s, QJsonArray {QJsonObject {{u"key"_s, u"flag"_s}, {u"type"_s, u"bool"_s},
                                  {u"title"_s, u"开关选项"_s}, {u"default"_s, true}}}}}),
        u"write updatable plugin fixture"_s);
    check(writePlugin(bundledDir, u"probe.bundled"_s, QJsonObject {
              {u"manifest"_s, 1}, {u"id"_s, u"probe.bundled"_s},
              {u"name"_s, QJsonObject {{u"zh"_s, u"随包插件"_s}, {u"en"_s, u"Bundled plugin"_s}}},
              {u"version"_s, u"1.0.0"_s}, {u"author"_s, u"LingCore"_s},
              {u"description"_s, u"随 Win顺 自带的插件"_s},
              {u"commands"_s, QJsonArray {zeroCmd(u"bnd"_s)}},
              {u"settings"_s, QJsonArray {QJsonObject {{u"key"_s, u"mode"_s}, {u"type"_s, u"text"_s},
                                  {u"title"_s, u"模式"_s}, {u"default"_s, u"fast"_s}}}}}),
        u"write bundled plugin fixture"_s);

    plugin::Host host({.userPluginDir = userDir, .bundledPluginDir = bundledDir, .dataRoot = temporary.filePath(u"data"_s),
        .version = QStringLiteral(WINSHUN_VERSION), .elevatedHost = false});
    host.catalog().scan();
    editor->plugins()->setHost(&host);
    const auto detach = qScopeGuard([&] { editor->plugins()->setHost(nullptr); });
    const auto applyEnabled = [&] {
        for (const QString& id : {u"probe.manifest"_s, u"probe.window"_s, u"probe.update"_s, u"probe.bundled"_s}) {
            editor->plugins()->confirmEnable(id);
            host.setEnabled(id, true);
        }
        editor->plugins()->setEnabled(u"probe.disabled"_s, false);
        host.setEnabled(u"probe.disabled"_s, false);
    };
    applyEnabled();

    const auto indexItem = [&](const QString& id, const QString& name, const QString& version, bool bundled = false, bool fullLinks = false) {
        QJsonObject obj {
            {u"id"_s, id}, {u"name"_s, name}, {u"version"_s, version}, {u"author"_s, u"LingCore"_s},
            {u"description"_s, name + u" 的功能说明"_s}, {u"homepage"_s, u"https://github.com/LingCore/WinShun"_s},
            {u"review"_s, u"official"_s}, {u"url"_s, temporary.filePath(id + u".wsplugin"_s)},
            {u"size"_s, 1}, {u"sha256"_s, QString(64, u'a')}, {u"bundled"_s, bundled}};
        if (fullLinks) {
            obj.insert(u"readme"_s, u"https://example.test/README.md"_s);
            obj.insert(u"readmeSha256"_s, QString(64, u'b'));
            obj.insert(u"notes"_s, u"修复了一些问题"_s);
        }
        return obj;
    };
    const QString indexPath = temporary.filePath(u"gallery-settings-index.json"_s);
    QFile indexFile(indexPath);
    if (!indexFile.open(QIODevice::WriteOnly)) return false;
    indexFile.write(QJsonDocument(QJsonObject {{u"schema"_s, 1}, {u"plugins"_s, QJsonArray {
        indexItem(u"probe.manifest"_s, u"配置插件"_s, u"1.0.0"_s, false, true),
        indexItem(u"probe.window"_s, u"独立设置插件"_s, u"1.0.0"_s, false, true),
        indexItem(u"probe.disabled"_s, u"已停用插件"_s, u"1.0.0"_s, false, true),
        indexItem(u"probe.update"_s, u"可更新插件"_s, u"1.2.0"_s, false, true),
        indexItem(u"probe.bundled"_s, u"随包插件"_s, u"1.0.0"_s, true, true),
        indexItem(u"probe.uninstalled"_s, u"未安装插件"_s, u"1.0.0"_s, false, true)
    }}}).toJson());
    indexFile.close();
    const std::wstring oldIndex = qEnvironmentVariable("WINSHUN_PLUGIN_INDEX").toStdWString();
    const bool hadIndex = qEnvironmentVariableIsSet("WINSHUN_PLUGIN_INDEX");
    check(::_wputenv_s(L"WINSHUN_PLUGIN_INDEX", indexPath.toStdWString().c_str()) == 0,
        u"configure local gallery index for settings probe"_s);
    const auto restoreIndex = qScopeGuard([&] {
        ::_wputenv_s(L"WINSHUN_PLUGIN_INDEX", hadIndex ? oldIndex.c_str() : L"");
    });

    auto* gallery = editor->plugins()->gallery();
    gallery->refresh();
    QElapsedTimer fetchTime;
    fetchTime.start();
    while (gallery->fetching() && fetchTime.elapsed() < 5000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);

    QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, u"plugins"_s), Q_ARG(QVariant, 1));
    settle(window);

    auto* gallerySection = item(window->contentItem(), u"pluginGallerySection"_s);
    check(gallerySection != nullptr && window->property("currentTab").toInt() == 1,
        u"settings window opens the 插件库 tab"_s);
    if (!gallerySection) return false;

    auto* manifestBtn = item(window->contentItem(), u"gallerySettings-probe.manifest"_s);
    auto* manifestAction = item(window->contentItem(), u"installPlugin-probe.manifest"_s);
    auto* manifestStatus = item(window->contentItem(), u"pluginStatus-probe.manifest"_s);
    check(manifestBtn && manifestBtn->isVisible() && manifestBtn->property("text").toString() == u"设置"
            && manifestAction && !manifestAction->isVisible()
            && manifestStatus && manifestStatus->isVisible() && manifestStatus->property("text").toString().contains(u"已安装"_s),
        u"installed plugin shows 设置 button and 已安装 status in 插件库"_s);

    auto* windowBtn = item(window->contentItem(), u"gallerySettings-probe.window"_s);
    auto* disabledBtn = item(window->contentItem(), u"gallerySettings-probe.disabled"_s);
    auto* disabledStatus = item(window->contentItem(), u"pluginStatus-probe.disabled"_s);
    check(windowBtn && windowBtn->isVisible() && windowBtn->property("text").toString() == u"设置",
        u"settingsWindow plugin shows 设置 button in 插件库"_s);
    check(disabledBtn && disabledBtn->isVisible() && disabledStatus && disabledStatus->property("text").toString().contains(u"已停用"_s),
        u"disabled installed plugin shows 已停用 status and 设置 button"_s);

    auto* updateBtn = item(window->contentItem(), u"gallerySettings-probe.update"_s);
    auto* updateAction = item(window->contentItem(), u"installPlugin-probe.update"_s);
    check(updateBtn && updateBtn->isVisible() && updateBtn->property("text").toString().isEmpty()
            && updateAction && updateAction->isVisible() && updateAction->property("text").toString() == u"更新到 1.2.0",
        u"updatable plugin shows compact gear button alongside 更新到 button"_s);

    auto* bundledBtn = item(window->contentItem(), u"gallerySettings-probe.bundled"_s);
    auto* bundledStatus = item(window->contentItem(), u"pluginStatus-probe.bundled"_s);
    check(bundledBtn && bundledBtn->isVisible() && bundledBtn->property("text").toString() == u"设置"
            && bundledStatus && bundledStatus->property("text").toString().contains(u"自带"_s),
        u"bundled plugin shows 自带 status and 设置 button in 插件库"_s);

    auto* uninstalledBtn = item(window->contentItem(), u"gallerySettings-probe.uninstalled"_s);
    auto* uninstalledAction = item(window->contentItem(), u"installPlugin-probe.uninstalled"_s);
    check(uninstalledBtn && !uninstalledBtn->isVisible()
            && uninstalledAction && uninstalledAction->isVisible() && uninstalledAction->property("text").toString() == u"安装",
        u"uninstalled plugin hides 设置 button and shows 安装"_s);

    // Verify no overlap between the left link icons and the right action buttons on every visible card.
    bool noOverlap = true;
    for (const QString& id : {u"probe.manifest"_s, u"probe.window"_s, u"probe.disabled"_s, u"probe.update"_s, u"probe.bundled"_s}) {
        auto* notes = item(window->contentItem(), u"pluginNotes-"_s + id);
        auto* gear = item(window->contentItem(), u"gallerySettings-"_s + id);
        if (!notes || !gear) {
            noOverlap = false;
            continue;
        }
        const QRectF notesRect = notes->mapRectToScene(QRectF(0, 0, notes->width(), notes->height()));
        const QRectF gearRect = gear->mapRectToScene(QRectF(0, 0, gear->width(), gear->height()));
        if (notesRect.intersects(gearRect))
            noOverlap = false;
    }
    check(noOverlap, u"footer links and settings/update buttons never overlap on gallery cards"_s);
    check(window->grabWindow().save(output.filePath(u"gallery-grid.png"_s)), u"capture 插件库 grid with settings actions"_s);

    // 1. Clicking 设置 on a manifest-settings plugin opens its PluginCard in-place right inside 插件库.
    QMetaObject::invokeMethod(manifestBtn, "clicked");
    settle(window);
    auto* backBtn = item(window->contentItem(), u"galleryPluginBack"_s);
    auto* tokenInput = item(window->contentItem(), u"pluginSetting-probe.manifest/token"_s);
    check(window->property("currentTab").toInt() == 1
            && gallerySection->property("detailOpen").toBool()
            && gallerySection->property("detailPluginId").toString() == u"probe.manifest"
            && backBtn && backBtn->isVisible()
            && tokenInput && tokenInput->isVisible(),
        u"clicking 设置 opens manifest-settings PluginCard in-place on 插件库 tab"_s);
    check(window->grabWindow().save(output.filePath(u"gallery-detail.png"_s)), u"capture in-place PluginCard in 插件库"_s);

    // 2. Titlebar/history Back returns to the 插件库 grid without switching tabs.
    check(window->property("canNavigateBack").toBool()
            && window->property("backTargetLabel").toString().contains(u"插件库"_s),
        u"navigation history points back to 插件库 from opened plugin card"_s);
    QMetaObject::invokeMethod(window, "navigateBack");
    settle(window);
    check(window->property("currentTab").toInt() == 1 && !gallerySection->property("detailOpen").toBool(),
        u"navigateBack closes in-place detail and returns to 插件库 grid"_s);

    // 3. Clicking 设置 on a disabled settingsWindow plugin opens its PluginCard in-place so the user can enable it.
    QMetaObject::invokeMethod(disabledBtn, "clicked");
    settle(window);
    check(window->property("currentTab").toInt() == 1
            && gallerySection->property("detailPluginId").toString() == u"probe.disabled",
        u"disabled settingsWindow plugin opens PluginCard in-place"_s);
    QMetaObject::invokeMethod(backBtn, "clicked");
    settle(window);
    check(!gallerySection->property("detailOpen").toBool(), u"返回插件库 button closes detail card"_s);

    // 4. Clicking 设置 on an enabled settingsWindow plugin calls showSettings directly without leaving the grid.
    editor->plugins()->clearMessage();
    QMetaObject::invokeMethod(windowBtn, "clicked");
    settle(window);
    check(window->property("currentTab").toInt() == 1
            && !gallerySection->property("detailOpen").toBool()
            && !editor->plugins()->message().isEmpty(),
        u"enabled settingsWindow plugin invokes showSettings directly from 插件库"_s);
    editor->plugins()->clearMessage();

    // 4b. Clicking the card body of an enabled settingsWindow plugin opens its PluginCard in-place (for toggle/keyword/uninstall).
    if (QQuickItem* cardBody = windowBtn->parentItem() ? windowBtn->parentItem()->parentItem() : nullptr) {
        if (QQuickItem* entryItem = cardBody->parentItem()) {
            const QPointF pt = entryItem->mapToScene(QPointF(entryItem->width() / 2.0, 28.0));
            QMouseEvent press(QEvent::MouseButtonPress, pt, window->mapToGlobal(pt), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, pt, window->mapToGlobal(pt), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &press);
            QCoreApplication::sendEvent(window, &release);
            settle(window);
        }
    }
    check(window->property("currentTab").toInt() == 1
            && gallerySection->property("detailPluginId").toString() == u"probe.window",
        u"clicking installed settingsWindow card body opens its PluginCard in-place"_s);
    QMetaObject::invokeMethod(backBtn, "clicked");
    settle(window);

    // 5. Clicking the compact gear button on an updatable plugin opens its PluginCard in-place.
    QMetaObject::invokeMethod(updateBtn, "clicked");
    settle(window);
    check(window->property("currentTab").toInt() == 1
            && gallerySection->property("detailPluginId").toString() == u"probe.update",
        u"updatable plugin gear button opens PluginCard in-place"_s);
    QMetaObject::invokeMethod(backBtn, "clicked");
    settle(window);

    // 6. Narrow card (248 px) with 3 links + gear + 更新到 1.2.0 stacks footer cleanly with zero overlap.
    {
        auto* model = gallery->list();
        int updateRow = -1;
        for (int i = 0; i < model->rowCount(); ++i) {
            if (model->data(model->index(i), PluginGalleryModel::IdRole).toString() == u"probe.update") {
                updateRow = i;
                break;
            }
        }
        check(updateRow >= 0, u"find probe.update row in gallery model"_s);
        if (updateRow >= 0) {
            QVariantMap props {{u"gallery"_s, QVariant::fromValue(gallery)}};
            const auto roles = model->roleNames();
            for (auto it = roles.begin(); it != roles.end(); ++it)
                props.insert(QString::fromUtf8(it.value()), model->data(model->index(updateRow), it.key()));
            QQmlComponent comp(qmlEngine(window), u"WinShun"_s, u"PluginGalleryEntry"_s);
            std::unique_ptr<QObject> obj(comp.createWithInitialProperties(props));
            auto* cardItem = qobject_cast<QQuickItem*>(obj.get());
            check(cardItem != nullptr, u"instantiate narrow PluginGalleryEntry"_s);
            if (cardItem) {
                QQuickWindow narrowWin;
                narrowWin.setColor(window->color());
                narrowWin.setWidth(288);
                cardItem->setParentItem(narrowWin.contentItem());
                cardItem->setPosition({20, 20});
                cardItem->setWidth(248);
                narrowWin.setHeight(static_cast<int>(std::ceil(cardItem->implicitHeight())) + 40);
                showOffscreen(&narrowWin);
                auto* notes = item(cardItem, u"pluginNotes-probe.update"_s);
                auto* gear = item(cardItem, u"gallerySettings-probe.update"_s);
                const QRectF notesRect = notes ? notes->mapRectToScene(QRectF(0, 0, notes->width(), notes->height())) : QRectF();
                const QRectF gearRect = gear ? gear->mapRectToScene(QRectF(0, 0, gear->width(), gear->height())) : QRectF();
                check(notes && gear && !notesRect.intersects(gearRect),
                    u"narrow 248px card stacks footer links and actions without overlap"_s);
                check(narrowWin.grabWindow().save(output.filePath(u"gallery-narrow.png"_s)), u"capture narrow stacked gallery card"_s);
                cardItem->setParentItem(nullptr);
            }
        }
    }

    // 6b. 不感兴趣 (GitHub #442): the eye on a tile puts a plugin not installed
    // away, kept in the settings; typing finds it all the same; the count by
    // the filter lists those alone, where the eye brings it back.
    {
        auto* hide = item(window->contentItem(), u"pluginHide-probe.uninstalled"_s);
        auto* hideInstalled = item(window->contentItem(), u"pluginHide-probe.manifest"_s);
        auto* hiddenButton = item(window->contentItem(), u"galleryHiddenButton"_s);
        auto* hiddenChip = item(window->contentItem(), u"galleryHiddenChip"_s);
        auto* hiddenStatus = item(window->contentItem(), u"pluginStatus-probe.uninstalled"_s);
        check(hide && hide->isVisible() && hideInstalled && !hideInstalled->isVisible()
                && hiddenButton && !hiddenButton->isVisible() && hiddenChip && !hiddenChip->isVisible() && gallery->hiddenCount() == 0,
            u"only a plugin not installed offers 不感兴趣; nothing by the filter before one is put away"_s);
        if (hide && hiddenButton && hiddenChip && hiddenStatus) {
            const int all = gallery->shownCount();
            const QRectF hideRect = hide->mapRectToScene(QRectF(0, 0, hide->width(), hide->height()));
            const QRectF installRect = uninstalledAction->mapRectToScene(QRectF(0, 0, uninstalledAction->width(), uninstalledAction->height()));
            check(!hideRect.intersects(installRect), u"不感兴趣 and 安装 do not overlap on the tile"_s);
            QMetaObject::invokeMethod(hide, "clicked");
            settle(window);
            Settings saved;
            saved.load();
            check(saved.pluginGalleryHidden == QStringList {u"probe.uninstalled"_s} && gallery->hiddenCount() == 1
                    && gallery->shownCount() == all - 1 && !uninstalledAction->isVisible()
                    && hiddenButton->isVisible() && hiddenButton->property("text").toString().contains(u"1"_s),
                u"不感兴趣 puts the tile away, saves it and shows the count by the filter"_s);
            check(window->grabWindow().save(output.filePath(u"gallery-hidden-count.png"_s)), u"capture the 不感兴趣 count by the filter"_s);
            gallery->setFilter(u"未安装"_s);
            settle(window);
            check(uninstalledAction->isVisible() && hiddenStatus->property("text").toString().contains(u"不感兴趣"_s),
                u"a plugin put away is still found by typing for it, and says so"_s);
            gallery->setFilter({});
            settle(window);
            QMetaObject::invokeMethod(hiddenButton, "clicked");
            settle(window);
            check(gallery->hiddenOnly() && gallery->shownCount() == 1 && uninstalledAction->isVisible()
                    && hiddenChip->isVisible() && !hiddenButton->isVisible(),
                u"the count lists the plugins put away alone"_s);
            check(window->grabWindow().save(output.filePath(u"gallery-hidden-only.png"_s)), u"capture the 不感兴趣 view"_s);
            QMetaObject::invokeMethod(hide, "clicked");
            settle(window);
            Settings restored;
            restored.load();
            check(restored.pluginGalleryHidden.isEmpty() && gallery->hiddenCount() == 0 && !gallery->hiddenOnly()
                    && gallery->shownCount() == all && !hiddenChip->isVisible() && !hiddenButton->isVisible(),
                u"the eye brings the last one back, and the whole list with it"_s);
            // Installed all the same: never away.
            gallery->setHidden(u"probe.manifest"_s, true);
            settle(window);
            check(gallery->hiddenCount() == 0 && gallery->shownCount() == all, u"an installed plugin is never put away"_s);
            gallery->setHidden(u"probe.manifest"_s, false);
            settle(window);
        }
    }

    // 7. Removing an open plugin closes the in-place detail card automatically.
    QMetaObject::invokeMethod(manifestBtn, "clicked");
    settle(window);
    check(gallerySection->property("detailPluginId").toString() == u"probe.manifest", u"reopen probe.manifest in 插件库"_s);
    QDir(QDir(userDir).filePath(u"probe.manifest"_s)).removeRecursively();
    host.catalog().scan();
    settle(window);
    check(!gallerySection->property("detailOpen").toBool(), u"uninstalling open plugin returns 插件库 to grid"_s);

    check(!window->isActive(), u"gallery settings probe leaves desktop focus untouched"_s);
    QFile report(output.filePath(u"plugin-gallery-settings.json"_s));
    if (!report.open(QIODevice::WriteOnly)) return false;
    report.write(QJsonDocument(QJsonObject {{u"passed"_s, check.passed}, {u"checks"_s, check.rows}}).toJson());
    return check.passed;
}

// The offline setup's library (官网 反馈: a PC in an intranet reaches no
// GitHub), `library` the folder tools/make_offline_library.py made. The
// published list is out of reach here (a file that is not there), so the 插件库
// tab shows the offline list, and each plugin of it installs from its package
// beside the list, checked against its entry as any package is.
bool checkPluginOfflineGallery(QQuickWindow* window, SettingsEditor* editor, const QDir& output, const QString& library)
{
    Checks check;
    QString error;
    const std::optional<plugin::gallery::Index> offline = plugin::gallery::readOffline(QDir(library).filePath(u"index.json"_s), &error);
    check(offline.has_value() && !offline->items.empty(), u"the offline library given reads: "_s + error);
    if (!offline)
        return false;
    QTemporaryDir temporary;
    plugin::Host host({.userPluginDir = temporary.filePath(u"installed"_s), .dataRoot = temporary.filePath(u"data"_s),
        .version = QStringLiteral(WINSHUN_VERSION), .elevatedHost = false});
    host.catalog().scan();
    editor->plugins()->setHost(&host);
    const auto detach = qScopeGuard([&] { editor->plugins()->setHost(nullptr); });
    // qputenv interprets bytes in the Windows ANSI code page: the paths stay Unicode.
    const bool hadIndex = qEnvironmentVariableIsSet("WINSHUN_PLUGIN_INDEX");
    const std::wstring oldIndex = qEnvironmentVariable("WINSHUN_PLUGIN_INDEX").toStdWString();
    const bool hadOffline = qEnvironmentVariableIsSet("WINSHUN_PLUGIN_OFFLINE");
    const std::wstring oldOffline = qEnvironmentVariable("WINSHUN_PLUGIN_OFFLINE").toStdWString();
    const auto restore = qScopeGuard([&] {
        ::_wputenv_s(L"WINSHUN_PLUGIN_INDEX", hadIndex ? oldIndex.c_str() : L"");
        ::_wputenv_s(L"WINSHUN_PLUGIN_OFFLINE", hadOffline ? oldOffline.c_str() : L"");
    });
    check(::_wputenv_s(L"WINSHUN_PLUGIN_INDEX", temporary.filePath(u"no-such-list.json"_s).toStdWString().c_str()) == 0
            && ::_wputenv_s(L"WINSHUN_PLUGIN_OFFLINE", QDir::toNativeSeparators(library).toStdWString().c_str()) == 0,
        u"the published list is out of reach, the offline library is named"_s);

    const auto waitFor = [&](const std::function<bool()>& done, int ms) {
        QElapsedTimer timer;
        timer.start();
        while (!done() && timer.elapsed() < ms)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        return done();
    };
    auto* gallery = editor->plugins()->gallery();
    gallery->refresh();
    check(waitFor([&] { return !gallery->fetching(); }, 8000), u"the fetch ends"_s);
    check(gallery->count() == static_cast<int>(offline->items.size()), u"the offline list's plugins are the 插件库's rows"_s);
    check(gallery->problem().isEmpty()
            && gallery->status() == QCoreApplication::translate("ws::PluginGallery", "%n 个插件；没连上插件库，这是安装包自带的列表", "", gallery->count())
            && gallery->status() != QCoreApplication::translate("ws::PluginGallery", "%n 个插件", "", gallery->count()),
        u"no error is shown, the status says whose list this is: "_s + gallery->status());
    QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, u"plugins"_s), Q_ARG(QVariant, 1));
    settle(window);
    check(window->grabWindow().save(output.filePath(u"offline-gallery.png"_s)), u"capture the 插件库 with the offline list"_s);

    // Every plugin of it installs (off: installing does not enable), as the version listed.
    for (const plugin::gallery::Item& item : offline->items) {
        std::optional<PluginInstalled> outcome;
        gallery->installFor(item.id, [&](PluginInstalled result) { outcome = std::move(result); });
        check(waitFor([&] { return outcome.has_value(); }, 20000), u"install answers: "_s + item.id);
        check(outcome && outcome->step == PluginInstalled::Step::Done, u"installed from the offline package: "_s + item.id
                + (outcome ? u" - "_s + outcome->message : QString()));
        host.catalog().scan();
        const auto* entry = host.catalog().find(item.id);
        check(entry && entry->manifest && entry->manifest->version == item.version, u"in the catalog as the listed version: "_s + item.id);
    }
    settle(window);
    check(window->grabWindow().save(output.filePath(u"offline-gallery-installed.png"_s)), u"capture it with the plugins installed"_s);
    QFile report(output.filePath(u"plugin-offline-gallery.json"_s));
    if (!report.open(QIODevice::WriteOnly))
        return false;
    report.write(QJsonDocument(QJsonObject {{u"passed"_s, check.passed}, {u"checks"_s, check.rows}}).toJson());
    return check.passed;
}

bool checkSearchExperience(QQmlEngine* engine, const QDir& output)
{
    Checks check;
    QTemporaryDir profile;
    IndexService index(profile.filePath(u"index"_s), {});
    {
        const auto lock = index.index()->writeLock();
        const auto root = index.index()->addRoot("D:");
        index.index()->add(root, "report.docx", 0);
        index.index()->add(root, "report.png", 0);
        index.index()->add(root, "report-folder", EntryFlag::Directory);
    }
    AppCatalog apps;
    AppInfo app {.name = u"Report"_s, .id = u"WinShun.Probe.Report"_s, .target = u"D:\\Report.exe"_s, .elevatable = true};
    app.prepare();
    apps.setApps(std::make_shared<const AppList>(AppList {app}));
    SystemCatalog places;
    places.setPlaces(std::make_shared<const PlaceList>());
    SearchEngine search(&index, &apps, &places);
    History history(profile.filePath(u"history.txt"_s));
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setRecordHistory(true);
    launcher.results()->setThumbnails(false); // synthetic index paths have no image files on disk
    launcher.setFileTypes({{u"文档"_s, {u"docx"_s}, u"docs"_s, u"doc"_s},
        {u"图片"_s, {u"png"_s}, u"pictures"_s, u"pic"_s}});
    launcher.setFolderKeyword(u"folder"_s);
    launcher.setContentOptions(false, {}, {}, true, true);
    ClipStore store(profile.filePath(u"clipboard"_s));
    store.open(QDateTime::currentMSecsSinceEpoch());
    ClipboardWatcher watcher({.record = false}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(profile.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> root(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"placement"_s, QVariant::fromValue(&placement)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    check(window != nullptr, u"production search window loads: "_s + component.errorString());
    if (!window) return false;
    window->create();
    frame.setWindow(window);
    launcher.setWindow(window);
    showOffscreen(window);
    auto* field = item(window->contentItem(), u"searchField"_s);
    auto* strip = item(window->contentItem(), u"searchTypeStrip"_s);
    auto* button = item(window->contentItem(), u"queryHistoryButton"_s);
    check(field && strip && button, u"history and type controls exist"_s);
    if (!field || !strip || !button) return false;
    launcher.setScope(Launcher::All);
    check(!strip->property("shown").toBool(), u"default keeps separate All and Files tabs"_s);
    launcher.cycleScope(1);
    check(launcher.scope() == Launcher::Files, u"default Tab still reaches Files"_s);
    launcher.setScope(Launcher::All);
    launcher.setMergeFileScope(true);
    launcher.setQuery(u"report"_s);
    settle(window);
    check(strip->property("shown").toBool(), u"merged All keeps the type strip visible"_s);
    check(launcher.results()->count() == 4 && launcher.results()->at(0)->isApp(),
        u"merged All finds both files and applications, with the application first"_s);
    {
        // 记住以管理员身份运行 (GitHub #313): only with the setting on does
        // a program last run so say 管理员 and offer the way back.
        const QString appPath = launcher.results()->pathAt(0);
        const auto menuHas = [&](Launcher::Action action) {
            const QVariantList items = launcher.menuItems(0);
            return std::ranges::any_of(items, [&](const QVariant& i) { return i.toMap().value(u"action"_s).toInt() == action; });
        };
        const auto adminRow = [&] {
            return launcher.results()->data(launcher.results()->index(0), ResultModel::AdminRunRole).toBool();
        };
        const auto searchAgain = [&] {
            launcher.setQuery(u"repor"_s);
            settle(window);
            launcher.setQuery(u"report"_s);
            settle(window);
        };
        history.record(appPath, u"report"_s, QDateTime::currentMSecsSinceEpoch());
        history.setAdmin(appPath, true);
        searchAgain();
        check(launcher.results()->pathAt(0) == appPath && !adminRow() && menuHas(Launcher::RunAsAdmin) && !menuHas(Launcher::RunAsUser),
            u"remembering administrator runs is off by default"_s);
        launcher.setRememberAdmin(true);
        searchAgain();
        check(adminRow() && menuHas(Launcher::RunAsUser) && !menuHas(Launcher::RunAsAdmin),
            u"a program last run as administrator says so and offers normal rights"_s);
        check(launcher.currentRow() == 0
                && launcher.keyHints().value(u"enter"_s).toString() == QCoreApplication::translate("ws::Launcher", "以管理员身份运行"),
            u"the footer says what Enter does on it"_s);
        check(window->grabWindow().save(output.filePath(u"remembered-admin-enter.png"_s)), u"capture the footer's hint"_s);
        key(field, Qt::Key_Down);
        settle(window);
        check(launcher.currentRow() == 1
                && launcher.keyHints().value(u"enter"_s).toString() == QCoreApplication::translate("ws::Launcher", "打开"),
            u"and on the row after it"_s);
        check(!launcher.results()->data(launcher.results()->index(1), ResultModel::AdminRunRole).toBool(),
            u"other rows are not marked"_s);
        check(window->grabWindow().save(output.filePath(u"remembered-admin.png"_s)), u"capture the administrator mark"_s);
        key(field, Qt::Key_Up);
        settle(window);
        history.setAdmin(appPath, false);
        searchAgain();
        check(!adminRow() && menuHas(Launcher::RunAsAdmin) && !menuHas(Launcher::RunAsUser),
            u"run with normal rights, it is an ordinary row again"_s);
        launcher.setRememberAdmin(false);
        history.remove(appPath);
        searchAgain();
    }
    {
        // A command whose words find files (GitHub #319): "ed report" lists
        // the files and folders "report" finds, Enter hands the one chosen
        // to the command; its own row, the words as they are, comes last.
        // No app is listed: a command cannot be handed one. A command
        // without the choice is as before.
        Favorites favorites(profile.filePath(u"favorites.json"_s));
        Favorite editor {Favorite::Kind::Command, u"winshun-command:probe-editor"_s, u"编辑器"_s, u"ed"_s, u"D:\\Editor.exe {query}"_s};
        editor.searchFiles = true;
        Favorite plain {Favorite::Kind::Command, u"winshun-command:probe-plain"_s, u"回显"_s, u"pl"_s, u"D:\\Echo.exe {query}"_s};
        favorites.add(editor);
        favorites.add(plain);
        launcher.setFavorites(&favorites);
        const auto typed = [&](const QString& text) {
            launcher.setQuery(text);
            QElapsedTimer waiting;
            waiting.start();
            do {
                settle(window);
            } while (launcher.searching() && waiting.elapsed() < 3000);
        };
        const auto enterHint = [&] { return launcher.keyHints().value(u"enter"_s).toString(); };
        typed(u"ed report"_s);
        const int count = launcher.results()->count();
        QStringList paths;
        for (int row = 0; row < count; ++row)
            paths.append(launcher.results()->pathAt(row));
        check(count == 4 && paths.last() == editor.path, u"a command's words list the files found, its own row last: "_s + paths.join(u" | "_s));
        check(std::ranges::none_of(paths, [](const QString& p) { return p.contains(u"Report.exe") || p.startsWith(u"shell:"); }),
            u"no app among a command's files"_s);
        launcher.setCurrentRow(0);
        settle(window);
        check(enterHint() == QCoreApplication::translate("ws::Launcher", "用“%1”打开").arg(editor.name),
            u"Enter on a file found says the command it goes to: "_s + enterHint());
        check(window->grabWindow().save(output.filePath(u"command-files.png"_s)), u"capture a command's files"_s);
        launcher.setCurrentRow(count - 1);
        settle(window);
        check(enterHint() == QCoreApplication::translate("ws::Launcher", "原样传入“%1”").arg(u"report"_s),
            u"Enter on the command's own row says the words go as they are: "_s + enterHint());
        typed(u"ed"_s);
        check(launcher.results()->count() >= 1 && launcher.results()->pathAt(0) == editor.path,
            u"its keyword alone is the command, as before: "_s + launcher.results()->pathAt(0));
        typed(u"pl report"_s);
        launcher.setCurrentRow(0);
        settle(window);
        check(launcher.results()->count() >= 1 && launcher.results()->pathAt(0) == plain.path
                && enterHint() == QCoreApplication::translate("ws::Launcher", "打开"),
            u"a command without the choice takes its words as before: "_s + enterHint());
        launcher.setFavorites(nullptr);
        typed(u"report"_s);
    }
    {
        // A line to run (GitHub #582): ">" and the line make one row that Enter
        // runs, nothing else is searched for; the lines run before come under
        // it, all of them for the sign alone. Words without the sign are never
        // a program's row, a shell location is one by itself.
        const auto typed = [&](const QString& text) {
            launcher.setQuery(text);
            QElapsedTimer waiting;
            waiting.start();
            do {
                settle(window);
            } while (launcher.searching() && waiting.elapsed() < 3000);
        };
        const auto enterHint = [&] { return launcher.keyHints().value(u"enter"_s).toString(); };
        const auto rows = [&] {
            QStringList paths;
            for (int row = 0; row < launcher.results()->count(); ++row)
                paths.append(launcher.results()->pathAt(row));
            return paths;
        };
        const auto origin = [&](int row) { return launcher.results()->data(launcher.results()->index(row), ResultModel::FolderRole).toString(); };
        const QString ipconfig = runline::pathOf(u"ipconfig /all"_s);
        const QString ping = runline::pathOf(u"ping 127.0.0.1"_s);
        typed(u">ipconfig /all"_s);
        check(rows() == QStringList {ipconfig}, u"a line after the sign is one row, nothing searched: "_s + rows().join(u" | "_s));
        check(launcher.currentRow() == 0 && enterHint() == QCoreApplication::translate("ws::Launcher", "运行"),
            u"Enter runs it, the footer says: "_s + enterHint());
        check(origin(0) == QCoreApplication::translate("ws::ResultModel", "运行命令"), u"the row says what it is: "_s + origin(0));
        check(window->grabWindow().save(output.filePath(u"run-line.png"_s)), u"capture the line's row"_s);
        typed(u">"_s);
        check(rows().isEmpty() && launcher.runPrompt() && window->property("emptyHint").toString().contains(u"ipconfig")
                && !window->property("emptyTitle").toString().contains(u'>'),
            u"the sign alone, nothing run yet: what to type, not that nothing was found: "_s + window->property("emptyTitle").toString());
        check(window->grabWindow().save(output.filePath(u"run-line-empty.png"_s)), u"capture the sign alone"_s);
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        history.record(ipconfig, u">ipconfig"_s, now - 2000);
        history.record(ping, u">ping"_s, now - 1000);
        typed(u"> "_s);
        typed(u">"_s);
        check(rows() == QStringList {ping, ipconfig}, u"the sign alone lists the lines run before, newest first: "_s + rows().join(u" | "_s));
        check(origin(0) == QCoreApplication::translate("ws::ResultModel", "运行过的命令"), u"marked as run before: "_s + origin(0));
        check(window->grabWindow().save(output.filePath(u"run-line-before.png"_s)), u"capture the lines run before"_s);
        typed(u"＞pi"_s);
        check(rows() == QStringList {runline::pathOf(u"pi"_s), ping}, u"typed on: its own row, then those that hold it: "_s + rows().join(u" | "_s));
        typed(u"shell:startup"_s);
        check(rows() == QStringList {runline::pathOf(u"shell:startup"_s)}, u"a shell location needs no sign: "_s + rows().join(u" | "_s));
        typed(u"ping 127.0.0.1"_s);
        check(std::ranges::none_of(rows(), [](const QString& p) { return runline::isPath(p); }),
            u"words without the sign are never a line to run: "_s + rows().join(u" | "_s));
        typed(QString());
        check(std::ranges::none_of(rows(), [](const QString& p) { return runline::isPath(p); }),
            u"nor are the lines run before among the recent items: "_s + rows().join(u" | "_s));
        launcher.setScope(Launcher::Files);
        typed(u">ipconfig /all"_s);
        check(launcher.scope() == Launcher::All && rows().value(0) == ipconfig, u"typed in 文件, it is 全部's all the same"_s);
        history.remove(ipconfig);
        history.remove(ping);
        typed(u"report"_s);
        check(launcher.scope() == Launcher::Files, u"and the tab comes back with the line gone"_s);
        launcher.setScope(Launcher::All);
        typed(u"report"_s);
        // The poster's shot (tools/screenshots/release071.py): lines of every
        // kind run before, the sign alone typed.
        const QStringList shown {u"%appdata%"_s, u"services.msc"_s, u"ping 127.0.0.1"_s, u"shell:startup"_s, u"regedit"_s, u"ipconfig /all"_s};
        for (qsizetype i = 0; i < shown.size(); ++i)
            history.record(runline::pathOf(shown[i]), u">"_s, now + i);
        typed(u">"_s);
        check(rows().size() == shown.size(), u"the poster's lines are listed: "_s + rows().join(u" | "_s));
        check(!strip->property("shown").toBool(), u"the type strip is away while a line is typed"_s);
        check(window->grabWindow().save(output.filePath(u"run-line-poster.png"_s)), u"capture the poster's lines"_s);
        for (const QString& line : shown)
            history.remove(runline::pathOf(line));
        // GitHub #626: ">" in folder typing, after a path prefix, and with a
        // foreground file-manager context folder.
        launcher.setFolderSearch(true);
        launcher.setTypingFolder(uR"(D:\work\ )"_s);
        typed(uR"(D:\work\ >mkdir folder01)"_s);
        check(rows() == QStringList {runline::pathOf(u"mkdir folder01"_s)},
            u"folder typing recognizes '>' as a run line: "_s + rows().join(u" | "_s));
        check(origin(0) == QCoreApplication::translate("ws::ResultModel", "在 %1 中运行").arg(u"work"_s),
            u"folder-typing run line shows target folder: "_s + origin(0));
        check(enterHint() == QCoreApplication::translate("ws::Launcher", "在此文件夹运行"),
            u"folder-typing run line footer says run in folder: "_s + enterHint());
        typed(uR"(D:\work\ >)"_s);
        check(rows().isEmpty() && launcher.runPrompt() && launcher.runFolder() == u"work"_s
                && window->property("emptyTitle").toString().contains(u"work"_s),
            u"empty folder-typing run prompt names the folder: "_s + window->property("emptyTitle").toString());
        launcher.setTypingFolder({});
        launcher.setFolderSearch(false);

        typed(uR"(D:\work\ >code .)"_s);
        check(rows() == QStringList {runline::pathOf(u"code ."_s)},
            u"explicit path prefix recognizes '>' as a run line: "_s + rows().join(u" | "_s));
        check(origin(0) == QCoreApplication::translate("ws::ResultModel", "在 %1 中运行").arg(u"work"_s),
            u"explicit path run line shows target folder: "_s + origin(0));

        launcher.setContextFolder(uR"(D:\work)"_s);
        typed(u">git pull"_s);
        check(rows() == QStringList {runline::pathOf(u"git pull"_s)},
            u"context folder run line shows row: "_s + rows().join(u" | "_s));
        check(origin(0) == QCoreApplication::translate("ws::ResultModel", "在 %1 中运行").arg(u"work"_s),
            u"context folder run line shows target folder: "_s + origin(0));
        typed(u"shell:startup"_s);
        check(origin(0) == QCoreApplication::translate("ws::ResultModel", "运行命令"),
            u"bare shell location does not claim the context folder: "_s + origin(0));
        launcher.resetContextFolder();

        typed(u"report"_s);
        check(strip->property("shown").toBool() == launcher.mergeFileScope(), u"and back with words to find"_s);
    }
    launcher.toggleFileType(0);
    settle(window);
    check(launcher.scope() == Launcher::Files && launcher.results()->count() == 1
        && launcher.results()->pathAt(0).endsWith(u"report.docx"), u"a document chip filters actual search results"_s);
    launcher.toggleFileType(0);
    settle(window);
    check(launcher.scope() == Launcher::All && launcher.results()->count() == 4, u"clearing the last chip restores applications and files"_s);
    key(field, Qt::Key_Tab);
    check(launcher.scope() == Launcher::All, u"merged Tab skips the redundant Files scope"_s);
    launcher.setContentOptions(true, {}, {}, true, true);
    key(field, Qt::Key_Tab);
    check(launcher.scope() == Launcher::Content, u"merged Tab still reaches enabled content search"_s);
    key(field, Qt::Key_Backtab, Qt::ShiftModifier);
    check(launcher.scope() == Launcher::All, u"Shift+Tab returns from content to merged All"_s);
    launcher.setContentOptions(false, {}, {}, true, true);
    auto* documentChip = item(window->contentItem(), u"searchTypeChip0"_s);
    const qreal chipWidth = documentChip ? documentChip->width() : 0;
    // Ctrl held by itself a moment, not each press of it (GitHub #279).
    const auto heldAWhile = [window] {
        for (int i = 0; i < 3; ++i) // over Main.qml's keywordPeek
            settle(window);
    };
    key(field, Qt::Key_Control, Qt::ControlModifier);
    check(!strip->property("showKeywords").toBool(), u"a press of Ctrl leaves the type names"_s);
    key(field, Qt::Key_F24, Qt::ControlModifier); // a shortcut: a key of no meaning here
    heldAWhile();
    check(!strip->property("showKeywords").toBool(), u"a shortcut with Ctrl never brings the prefixes"_s);
    QKeyEvent tapEnd(QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier);
    QCoreApplication::sendEvent(field, &tapEnd);
    key(field, Qt::Key_Control, Qt::ControlModifier);
    QCoreApplication::sendEvent(field, &tapEnd);
    heldAWhile();
    check(!strip->property("showKeywords").toBool(), u"a tap of Ctrl never brings the prefixes"_s);
    key(field, Qt::Key_Control, Qt::ControlModifier);
    for (int i = 0; i < 3; ++i) { // held, the keyboard repeats it: no new press each time
        QKeyEvent repeat(QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier, QString(), true);
        QCoreApplication::sendEvent(field, &repeat);
        settle(window);
    }
    check(strip->property("showKeywords").toBool(), u"holding Ctrl exposes type prefixes"_s);
    check(window->grabWindow().save(output.filePath(u"merged-scope-prefixes.png"_s)), u"capture merged type prefixes"_s);
    QKeyEvent release(QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier);
    QCoreApplication::sendEvent(field, &release);
    check(!strip->property("showKeywords").toBool(), u"releasing Ctrl restores type names"_s);
    settle(window);
    // (A prefix is as wide as it is: the chips make room while it is read.)
    check(documentChip && documentChip->width() == chipWidth, u"the chips are back at their widths with the names"_s);
    launcher.chooseFileType(-2);
    settle(window);
    check(launcher.scope() == Launcher::Folders && launcher.results()->count() == 1, u"folder chip remains available"_s);
    launcher.chooseFileType(-1);
    launcher.setQuery(u":doc \"Annual  Report\""_s);
    launcher.rememberQuery();
    launcher.setQuery(u"中文 搜索"_s);
    launcher.rememberQuery();
    launcher.setQuery(u"unfinished draft"_s);
    key(field, Qt::Key_Up, Qt::ControlModifier);
    check(launcher.query() == u"中文 搜索", u"Ctrl+Up recalls the latest complete query"_s);
    key(field, Qt::Key_Up, Qt::ControlModifier);
    check(launcher.query() == u":doc \"Annual  Report\"", u"older query preserves case, spacing, quotes and prefix"_s);
    key(field, Qt::Key_Down, Qt::ControlModifier);
    key(field, Qt::Key_Down, Qt::ControlModifier);
    check(launcher.query() == u"unfinished draft", u"Ctrl+Down restores unfinished input"_s);
    launcher.setHistoryKeys(u"alt"_s);
    key(field, Qt::Key_Up, Qt::AltModifier);
    check(launcher.query() == u"中文 搜索", u"configured Alt+Up recalls history"_s);
    launcher.setHistoryKeys(u"off"_s);
    launcher.setQuery(u"keyboard navigation off"_s);
    key(field, Qt::Key_Up, Qt::AltModifier);
    check(launcher.query() == u"keyboard navigation off", u"disabled history shortcut leaves input alone"_s);
    launcher.setHistoryKeys(u"ctrl"_s);
    // Cloak the native popup before showing it; it calculates a real monitor's
    // bounds and must never cover another agent's or the user's window. The
    // pickers make their windows on first use: made here, still hidden.
    for (QObject* picker : window->findChildren<QObject*>(u"queryHistoryPicker"_s))
        QMetaObject::invokeMethod(picker, "prepare");
    auto* popup = window->findChild<QQuickWindow*>(u"queryHistoryPopup"_s);
    check(popup != nullptr, u"native history popup is available"_s);
    if (popup) {
        popup->create();
        win::setCloaked(popup, true);
        DWORD cloaked = 0;
        const bool hidden = SUCCEEDED(::DwmGetWindowAttribute(reinterpret_cast<HWND>(popup->winId()), DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked;
        check(hidden, u"history popup is cloaked before opening"_s);
        if (hidden) {
            QMetaObject::invokeMethod(button, "clicked");
            settle(popup);
            check(popup->isVisible(), u"history button opens browsable query list"_s);
            const int shortWidth = popup->width();
            check(shortWidth >= 240 && shortWidth < 440, u"short query history shrinks to its content"_s);
            check(popup->grabWindow().save(output.filePath(u"search-history.png"_s)), u"capture the history list"_s);
            launcher.setQuery(u"查询包含很长的文件名、完整文件夹路径，以及需要省略显示的多组搜索条件 "_s.repeated(4));
            launcher.rememberQuery();
            settle(popup);
            check(popup->isVisible() && popup->width() > shortWidth && popup->width() <= 440,
                u"long query history grows within the width limit while open"_s);
            check(popup->grabWindow().save(output.filePath(u"search-history-long.png"_s)), u"capture long history entries"_s);
            const int originalWidth = window->width();
            window->setWidth(320);
            settle(popup);
            auto* anchor = popup->property("anchor").value<QQuickItem*>();
            check(anchor && anchor->width() <= 320 && popup->width() <= anchor->width(),
                u"open query history follows a narrower search bar"_s);
            const QRectF area = popup->property("area").toRectF();
            check(popup->x() >= area.left() + 8 && popup->x() + popup->width() <= area.right() - 8,
                u"history width changes preserve screen edge clearance"_s);
            check(popup->grabWindow().save(output.filePath(u"search-history-narrow.png"_s)), u"capture narrow history popup"_s);
            window->setWidth(originalWidth);
            launcher.removeQuery(0);
            settle(popup);
            check(popup->width() == shortWidth, u"removing the longest history entry shrinks the open popup"_s);
            key(field, Qt::Key_Down);
            key(field, Qt::Key_Return);
            check(!popup->isVisible() && launcher.query() == u":doc \"Annual  Report\"", u"popup arrows and Enter recall the selected query"_s);
            QMetaObject::invokeMethod(button, "clicked");
            key(field, Qt::Key_Delete);
            check(launcher.queryHistoryCount() == 1, u"Delete removes only the selected query"_s);
            key(field, Qt::Key_Escape);
            check(!popup->isVisible() && window->isVisible(), u"Escape closes only the history popup"_s);

            // Resting on the button (GitHub #686; off by default): the list up
            // while the pointer is there, the box's keys its own; a click keeps it.
            {
                StandInPointer pointer;
                QObject* picker = nullptr;
                for (QObject* one : window->findChildren<QObject*>(u"queryHistoryPicker"_s)) {
                    if (one->property("popupName").toString() == u"queryHistoryPopup")
                        picker = one; // the box's (the panel has its own)
                }
                const auto wait = [window](int ms) {
                    QElapsedTimer timer;
                    timer.start();
                    while (timer.elapsed() < ms)
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                    window->grabWindow();
                };
                const auto rest = [&] {
                    pointer.moveOnto(window, field); // away, then onto the button
                    wait(400);
                    pointer.moveOnto(window, button);
                    wait(600);
                };
                rest();
                check(picker && !popup->isVisible(), u"with hover off, resting on the history button opens nothing"_s);
                launcher.setHistoryHover(true);
                rest();
                auto* rows = item(popup->contentItem(), u"queryHistoryList"_s);
                check(popup->isVisible() && picker && picker->property("peeking").toBool() && rows
                        && rows->property("currentIndex").toInt() == -1,
                    u"with hover on, resting on the history button opens the list, no row the keys'"_s);
                pointer.moveOnto(window, field);
                wait(600);
                check(!popup->isVisible(), u"the pointer gone, the list closes"_s);
                rest();
                key(field, Qt::Key_Down);
                settle(window);
                check(!popup->isVisible(), u"a key closes the hovered list and is the box's"_s);
                rest();
                QMetaObject::invokeMethod(button, "clicked");
                pointer.moveOnto(window, field);
                wait(600);
                check(popup->isVisible() && picker && !picker->property("peeking").toBool() && rows
                        && rows->property("currentIndex").toInt() == 0,
                    u"a click on the button keeps the hovered list, its first row the keys'"_s);
                key(field, Qt::Key_Escape);
                launcher.setHistoryHover(false);
            }

            // As a menu under its button: the right edges in line, the top under
            // the search bar. Many rows: the scroll bar beside the rows' buttons,
            // not over them; a notch of the wheel moves whole rows, never back;
            // the broom forgets them all at its second click, the searches only.
            const QString kept = launcher.queryHistory().value(0);
            const int historyBefore = launcher.queryHistoryCount();
            for (int i = 1; i <= 24; ++i) {
                launcher.setQuery(u"滚动记录 %1"_s.arg(i, 2, 10, QLatin1Char('0')));
                launcher.rememberQuery();
            }
            check(launcher.queryHistoryCount() == historyBefore + 24, u"the probe's searches are remembered"_s);
            QMetaObject::invokeMethod(button, "clicked");
            settle(popup);
            auto* bar = popup->property("anchor").value<QQuickItem*>();
            auto* list = item(popup->contentItem(), u"queryHistoryList"_s);
            auto* clear = item(popup->contentItem(), u"queryHistoryClear"_s);
            check(popup->isVisible() && bar && list && clear && clear->isVisible(), u"long history opens with its list and the broom"_s);
            if (popup->isVisible() && bar && list && clear) {
                const qreal buttonRight = button->mapToGlobal(QPointF(button->width(), 0)).x();
                const qreal barBottom = bar->mapToGlobal(QPointF(0, bar->height())).y();
                // (The probe's window is off the screen, and the menu is kept on it:
                // where it hangs from is read, and that it goes there when it can.)
                const QPointF origin = popup->property("origin").toPointF();
                const QRectF screen = popup->property("area").toRectF();
                check(std::abs(origin.x() - buttonRight) <= 1,
                    u"the history menu's right edge hangs from its button's (from %1, button at %2)"_s.arg(origin.x()).arg(buttonRight));
                check(origin.y() >= barBottom && origin.y() - barBottom <= 8,
                    u"the history menu hangs right under the search bar (from %1, bar ends at %2)"_s.arg(origin.y()).arg(barBottom));
                const qreal wantedX = std::max(screen.x() + 8, std::min(origin.x() - popup->width(), screen.right() - popup->width() - 8));
                check(std::abs(popup->x() - wantedX) <= 1, u"the history menu ends at where it hangs from, kept on the screen"_s);
                const qreal rowHeight = popup->property("rowHeight").toReal();
                const qreal dpr = popup->effectiveDevicePixelRatio();
                check(std::abs(rowHeight * dpr - std::round(rowHeight * dpr)) < 0.01, u"a history row is whole device pixels tall"_s);
                check(list->property("contentHeight").toReal() > list->height() + rowHeight, u"24 searches make the list scroll"_s);
                // The first row's button against the scroll bar's strip (as wide as it gets).
                QQuickItem* remove = nullptr;
                QQuickItem* track = item(list, u"scrollBarTrack"_s);
                QQuickItem* strip = track ? track->parentItem() : nullptr;
                for (QQuickItem* row : list->property("contentItem").value<QQuickItem*>()->childItems()) {
                    if (!row->isVisible() || row->height() < 10) continue;
                    for (QQuickItem* child : row->childItems()) {
                        if (child->metaObject()->indexOfSignal("clicked()") >= 0 && child->width() <= 40)
                            remove = child;
                    }
                    if (remove) break;
                }
                check(remove && strip && strip->isVisible(), u"a history row's button and the scroll bar are there"_s);
                if (remove && strip) {
                    const QRectF buttonBox = remove->mapRectToScene(QRectF(0, 0, remove->width(), remove->height()));
                    const QRectF stripBox = strip->mapRectToScene(QRectF(0, 0, strip->width(), strip->height()));
                    check(buttonBox.right() <= stripBox.left() + 0.01,
                        u"a row's button ends before the scroll bar (button to %1, bar from %2)"_s.arg(buttonBox.right()).arg(stripBox.left()));
                    const QRectF clearBox = clear->mapRectToScene(QRectF(0, 0, clear->width(), clear->height()));
                    check(clearBox.bottom() <= list->y() && clearBox.right() <= popup->width() - 6, u"the broom sits in the heading"_s);
                }
                check(popup->grabWindow().save(output.filePath(u"search-history-many.png"_s)), u"capture the long history"_s);
                // Three notches down, one up: at a row's edge each time, no step back on the way.
                const QPointF middle = list->mapToScene(QPointF(list->width() / 2, list->height() / 2));
                const auto notch = [&](int delta, const QString& name) {
                    const qreal from = list->property("contentY").toReal();
                    QWheelEvent wheel(middle, popup->mapToGlobal(middle), QPoint(), QPoint(0, delta), Qt::NoButton, Qt::NoModifier,
                        Qt::NoScrollPhase, false);
                    QCoreApplication::sendEvent(popup, &wheel);
                    qreal last = from;
                    bool back = false;
                    QElapsedTimer watching;
                    watching.start();
                    while (watching.elapsed() < 450) {
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 8);
                        const qreal now = list->property("contentY").toReal();
                        back = back || (delta < 0 ? now < last - 0.01 : now > last + 0.01);
                        last = now;
                    }
                    const qreal rows = (last - list->property("originY").toReal()) / rowHeight;
                    check(std::abs(last - from) >= rowHeight - 0.01, name + u": the wheel did not move a row"_s);
                    check(!back, name + u": the list stepped back while it scrolled"_s);
                    check(std::abs(rows - std::round(rows)) < 0.01, name + u": the list rests %1 rows down, inside a row"_s.arg(rows));
                };
                notch(-120, u"wheel down 1"_s);
                notch(-120, u"wheel down 2"_s);
                notch(-120, u"wheel down 3"_s);
                notch(120, u"wheel up"_s);
                check(popup->grabWindow().save(output.filePath(u"search-history-scrolled.png"_s)), u"capture the scrolled history"_s);

                history.record(u"C:/Probe/opened-before-clearing.txt"_s, QDateTime::currentSecsSinceEpoch());
                const qsizetype opened = history.items().size();
                QMetaObject::invokeMethod(clear, "clicked");
                settle(popup);
                check(clear->property("armed").toBool() && launcher.queryHistoryCount() == historyBefore + 24 && popup->isVisible(),
                    u"the broom's first click only arms it"_s);
                check(popup->grabWindow().save(output.filePath(u"search-history-clear-armed.png"_s)), u"capture the armed broom"_s);
                QMetaObject::invokeMethod(clear, "clicked");
                settle(window);
                check(launcher.queryHistoryCount() == 0 && !popup->isVisible(), u"the broom's second click forgets every search and closes the menu"_s);
                check(opened > 0 && history.items().size() == opened, u"clearing the searches leaves what was opened"_s);
                QMetaObject::invokeMethod(button, "clicked");
                settle(popup);
                check(popup->isVisible() && !clear->isVisible() && !clear->property("armed").toBool(), u"an empty history shows no broom"_s);
                key(field, Qt::Key_Escape);
            }
            // As it was for what follows.
            launcher.setQuery(kept);
            launcher.rememberQuery();
        }
    }
    launcher.setPanel(true);
    window->resize(1100, 650);
    settle(window);
    auto* panelField = item(window->contentItem(), u"panelSearchField"_s);
    check(panelField && panelField->isVisible(), u"full panel uses the same history-enabled search field"_s);
    if (panelField) {
        launcher.setQuery(u"panel draft"_s);
        key(panelField, Qt::Key_Up, Qt::ControlModifier);
        check(launcher.query() == u":doc \"Annual  Report\"", u"history recall also works in the full panel"_s);
        key(panelField, Qt::Key_Down, Qt::ControlModifier);
        check(launcher.query() == u"panel draft", u"full-panel recall also restores its draft"_s);
    }
    launcher.setQuery(u"report"_s);
    launcher.chooseFileType(-1);
    settle(window);
    check(window->grabWindow().save(output.filePath(u"merged-panel.png"_s)), u"capture merged full-panel filters"_s);
    launcher.clearHistory();
    launcher.handleHidden();
    check(launcher.queryHistoryCount() == 0, u"clearing history is not undone when the search window hides"_s);
    launcher.setRecordHistory(false);
    launcher.setQuery(u"not recorded"_s);
    launcher.rememberQuery();
    auto* panelHistory = item(window->contentItem(), u"panelHistoryButton"_s);
    check(launcher.queryHistoryCount() == 0 && !launcher.queryHistoryEnabled() && panelHistory && !panelHistory->isVisible(),
        u"history disabled hides the control and saves no queries"_s);
    check(!window->isActive(), u"search probes never activate the native window"_s);
    window->hide();
    QFile file(output.filePath(u"search-experience.json"_s));
    if (!file.open(QIODevice::WriteOnly)) return false;
    file.write(QJsonDocument(QJsonObject {{u"passed"_s, check.passed}, {u"checks"_s, check.rows}}).toJson());
    return check.passed;
}

// The 捐赠 button's two places (GitHub #402), by mouse events to the window
// on the preview's own profile: the × beside it in the title bar asks first
// (DonateMoveDialog), and Esc or a click beside the card leave it there;
// 确认 moves it, saved; on the 拾穗计划 page the arrow beside it puts it
// back. 捐赠 opens the ways to donate (DonateDialog): the WeChat code on its
// white plate, then 爱发电, closed by Esc; neither the click nor the card's
// making holds the interface up (--donate-cold: clicked the moment the
// pointer arrives, nothing made ahead). The website and 爱发电 are not
// clicked (they open the browser); in the question, the thanks 捐赠 brings
// is set directly.
bool checkDonatePlace(QQuickWindow* window, SettingsEditor* editor, const QDir& output)
{
    Checks check;
    const auto wait = [window](int ms) {
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < ms)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        settle(window);
    };
    const auto clickAt = [window](QPointF at) {
        const QPointF global = window->mapToGlobal(at);
        QMouseEvent move(QEvent::MouseMove, at, global, Qt::NoButton, Qt::NoButton, {});
        QCoreApplication::sendEvent(window, &move);
        QMouseEvent press(QEvent::MouseButtonPress, at, global, Qt::LeftButton, Qt::LeftButton, {});
        QCoreApplication::sendEvent(window, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, at, global, Qt::LeftButton, Qt::NoButton, {});
        QCoreApplication::sendEvent(window, &release);
    };
    const auto click = [&](QQuickItem* target) {
        clickAt(target->mapToScene({target->width() / 2, target->height() / 2}));
        wait(250); // past the dialog's fade
    };
    const auto hover = [&](QQuickItem* target) {
        const QPointF at = target->mapToScene({target->width() / 2, target->height() / 2});
        QMouseEvent move(QEvent::MouseMove, at, window->mapToGlobal(at), Qt::NoButton, Qt::NoButton, {});
        QCoreApplication::sendEvent(window, &move);
        wait(700); // past the tip's delay
    };
    const auto saved = [] {
        Settings settings;
        settings.load();
        return settings.donateOnGleaningPage;
    };
    QQuickItem* root = window->contentItem();
    auto* titleButton = item(root, u"titleDonateButton"_s);
    auto* tuck = item(root, u"titleDonateTuck"_s);
    auto* dialog = item(root, u"donateMove"_s);
    check(titleButton && tuck && dialog && !item(root, u"donateMoveCard"_s),
        u"the title bar's button, its × and the dialog are there, its card not made yet"_s);
    if (!titleButton || !tuck || !dialog)
        return false;
    check(!editor->donateOnGleaningPage() && !saved() && titleButton->isVisible() && tuck->isVisible(),
        u"a new profile has the button and its × in the title bar"_s);
    hover(tuck);
    check(window->grabWindow().save(output.filePath(u"donate-tuck.png"_s)), u"capture the × under the pointer"_s);

    auto* donate = titleButton->childItems().value(0);
    auto* ways = item(root, u"donateWays"_s);
    check(donate && ways && !item(root, u"donateCard"_s), u"the ways to donate are there, their card not made yet"_s);
    // How long 捐赠 holds the interface up. The card is made in the
    // background from the moment the pointer is on the button, so a click
    // finds it there; with --donate-cold the click comes with the pointer,
    // nothing made yet, and the card follows the dimming. Either way: the
    // click itself, and the longest turn of the event loop while the card is
    // made and comes up (a slice of its making, a frame's hand-over to the
    // render thread).
    if (QQmlEngine* engine = qmlEngine(window); engine && !engine->incubationController())
        engine->setIncubationController(window->incubationController()); // as the app's first window does
    const bool cold = QCoreApplication::arguments().contains(u"--donate-cold"_s);
    qint64 clickMs = 0;
    qint64 longestTurnMs = 0;
    const auto turns = [&](int ms, const std::function<bool()>& done = {}) {
        QElapsedTimer all;
        all.start();
        QElapsedTimer held;
        while (all.elapsed() < ms && !(done && done())) {
            held.start();
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            longestTurnMs = qMax(longestTurnMs, held.elapsed());
        }
        return all.elapsed();
    };
    if (donate && ways) {
        const QPointF at = donate->mapToScene({donate->width() / 2, donate->height() / 2});
        qint64 madeMs = -1;
        if (!cold) {
            QMouseEvent move(QEvent::MouseMove, at, window->mapToGlobal(at), Qt::NoButton, Qt::NoButton, {});
            QCoreApplication::sendEvent(window, &move);
            madeMs = turns(1000, [&] { return item(root, u"donateCard"_s) != nullptr; });
            check(item(root, u"donateCard"_s) != nullptr,
                u"the pointer on 捐赠 makes the card in the background (%1 ms, the longest turn %2 ms)"_s.arg(madeMs).arg(longestTurnMs));
        }
        QElapsedTimer held;
        held.start();
        clickAt(at);
        clickMs = held.elapsed();
        check(ways->property("open").toBool(), u"the click opens the ways at once"_s);
        if (cold)
            madeMs = turns(1000, [&] { return item(root, u"donateCard"_s) != nullptr; });
        turns(400); // past the dialog's fade
        settle(window);
        check(clickMs <= 4 && longestTurnMs <= 16,
            u"捐赠 does not hold the interface up (%1: the click %2 ms, the card made in %3 ms, the longest turn %4 ms)"_s
                .arg(cold ? u"clicked at once"_s : u"pointed at first"_s).arg(clickMs).arg(madeMs).arg(longestTurnMs));
    }
    auto* code = item(root, u"donateCode"_s);
    auto* page = item(root, u"donatePage"_s);
    check(code && page, u"捐赠 makes the card"_s);
    if (donate && ways && code && page) {
        check(ways->property("open").toBool() && code->isVisible() && page->isVisible(),
            u"捐赠 shows the WeChat code first, with 爱发电 under it"_s);
        wait(700); // the three notes 音 gives off are on their way
        const QImage shot = window->grabWindow();
        const qreal dpr = shot.devicePixelRatio();
        const QRectF plate = code->mapRectToScene(QRectF(0, 0, code->width(), code->height()));
        // Its picture loaded: ink on the white plate.
        int dark = 0;
        for (int y = int(plate.top() * dpr); y < int(plate.bottom() * dpr); ++y)
            for (int x = int(plate.left() * dpr); x < int(plate.right() * dpr); ++x)
                dark += qGray(shot.pixel(x, y)) < 96;
        check(dark > plate.width() * plate.height() * dpr * dpr / 20, u"the code is drawn on its plate"_s);
        check(shot.save(output.filePath(u"donate-ways.png"_s)), u"capture the ways to donate"_s);
        key(ways, Qt::Key_Escape);
        wait(250);
        check(!ways->property("open").toBool(), u"Esc closes them"_s);
    }

    click(tuck);
    check(dialog->property("open").toBool(), u"the × asks first"_s);
    auto* confirm = item(root, u"donateMoveConfirm"_s);
    auto* word = item(root, u"donateMoveWord"_s);
    auto* site = item(root, u"donateMoveSite"_s);
    check(confirm && word && site, u"asking makes the card"_s);
    if (!confirm || !word || !site)
        return false;
    check(site->isVisible(), u"the question offers the website"_s);
    check(window->grabWindow().save(output.filePath(u"donate-dialog.png"_s)), u"capture the question"_s);
    key(dialog, Qt::Key_Escape);
    wait(250);
    check(!dialog->property("open").toBool() && !editor->donateOnGleaningPage() && titleButton->isVisible(),
        u"Esc leaves the button where it is"_s);

    click(tuck);
    clickAt(QPointF(12, window->height() - 12));
    wait(250);
    check(!dialog->property("open").toBool() && !editor->donateOnGleaningPage(), u"a click beside the card leaves it there too"_s);

    click(tuck);
    const QString before = word->property("text").toString();
    dialog->setProperty("thanked", true);
    settle(window);
    check(word->property("text").toString() != before && dialog->property("open").toBool(),
        u"after 捐赠 the question stays up and thanks"_s);
    check(window->grabWindow().save(output.filePath(u"donate-dialog-thanked.png"_s)), u"capture the thanks"_s);
    click(confirm);
    check(!dialog->property("open").toBool() && editor->donateOnGleaningPage() && saved() && !titleButton->isVisible(),
        u"确认 moves it off the title bar, saved"_s);

    QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, window->property("gleaningPage")), Q_ARG(QVariant, 0));
    wait(3600); // the avatar's greeting (AuthorClock) has played out
    auto* pageButton = item(root, u"pageDonateButton"_s);
    auto* back = item(root, u"pageDonateBack"_s);
    check(pageButton && pageButton->isVisible() && back && back->isVisible(), u"the 拾穗计划 page shows it, with the arrow back"_s);
    check(window->grabWindow().save(output.filePath(u"donate-on-page.png"_s)), u"capture the page"_s);
    if (pageButton && back) {
        hover(back);
        check(window->grabWindow().save(output.filePath(u"donate-page-back.png"_s)), u"capture the arrow under the pointer"_s);
        click(back);
        check(!editor->donateOnGleaningPage() && !saved() && titleButton->isVisible() && !pageButton->isVisible(),
            u"the arrow puts it back in the title bar, saved"_s);
    }
    check(!window->isActive(), u"the probe leaves desktop focus untouched"_s);
    QFile report(output.filePath(u"donate-place.json"_s));
    if (!report.open(QIODevice::WriteOnly))
        return false;
    report.write(QJsonDocument(QJsonObject {{u"passed"_s, check.passed}, {u"checks"_s, check.rows}}).toJson());
    return check.passed;
}

// A new work told of once (--gleaning-announce, NewWorkDialog): the first
// opening of the settings takes the works there as seen and tells of none; a
// work added later is told of the next time the window opens, a moment after
// it has come up, and noted as shown that moment (no 新 left in the list); Esc
// closes it and the next opening says nothing. With the update dialog up
// first it waits for the next opening, nothing noted. Then a made-up work
// with every field (intro, four features, a price tag of its own), for the
// picture: the card fits the window, its keys on it. The window is hidden and
// shown again as the app does. Written to gleaning-announce.json.
bool checkGleaningAnnounce(QQuickWindow* window, SettingsEditor* editor, const QDir& output)
{
    Checks check;
    const auto wait = [window](int ms) {
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < ms)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        settle(window);
    };
    const auto saved = [] {
        Settings settings;
        settings.load();
        return settings.gleaningSeenWorks;
    };
    QQuickItem* root = window->contentItem();
    auto* dialog = item(root, u"newWork"_s);
    check(dialog && !item(root, u"newWorkCard"_s), u"the dialog is there, its card not made yet"_s);
    if (!dialog)
        return false;
    const auto isOpen = [dialog] { return dialog->property("open").toBool(); };
    const auto waitOpen = [&](int ms) {
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < ms && !isOpen())
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        return clock.elapsed();
    };
    const auto reopen = [&] {
        window->hide();
        wait(100);
        window->show();
    };
    const auto visibleCount = [&](const QString& name) {
        const std::function<qsizetype(QQuickItem*)> count = [&](QQuickItem* from) -> qsizetype {
            qsizetype found = from->objectName() == name && from->isVisible() ? 1 : 0;
            for (auto* child : from->childItems())
                found += count(child);
            return found;
        };
        return count(root);
    };
    const auto badge = [&] {
        auto* nav = item(root, u"navItem_gleaning"_s);
        auto* found = nav ? item(nav, u"navBadge"_s) : nullptr;
        return found && found->isVisible();
    };

    wait(900);
    const QStringList first = editor->gleaningSeenWorks();
    check(!first.isEmpty() && saved() == first && !isOpen(), u"the first opening notes the works on the page and tells of none"_s);
    QString added; // a work besides this program's, made new as an update would
    for (const QString& id : first)
        if (id != u"winshun"_s)
            added = id;
    check(!added.isEmpty(), u"the page has a work besides this program's to be new"_s);
    if (added.isEmpty())
        return false;
    const auto forget = [&] {
        Settings now;
        now.load();
        now.gleaningSeenWorks.removeAll(added);
        now.save();
        editor->setSettings(now);
    };

    if (auto* engine = qmlEngine(dialog))
        engine->setIncubationController(window->incubationController());
    forget();
    reopen();
    const qint64 after = waitOpen(2000);
    check(isOpen() && after >= 450, u"a moment after the window opens, not as it comes up, the new work is told of (%1 ms)"_s.arg(after));
    check(saved().contains(added) && editor->gleaningSeenWorks().contains(added), u"noted as shown the moment it comes up, saved"_s);
    check(window->property("modalOpen").toBool(), u"the settings shortcuts are suspended while the card is up"_s);
    wait(600);
    auto* single = item(root, u"newWorkCard"_s);
    check(single && visibleCount(u"newWorkBlock"_s) == 1, u"its card shows the one work"_s);
    auto* visit = item(root, u"newWorkVisit"_s);
    check(visit && visit->isVisible(), u"with 去官网看看, the work having an address"_s);
    check(!badge(), u"no 新 left on the list's entry"_s);
    check(window->grabWindow().save(output.filePath(u"gleaning-announce.png"_s)), u"capture it"_s);
    if (single && added == u"macshun") {
        QPointer<QQuickItem> examples = item(dialog, u"workShortcuts"_s);
        QPointer<QQuickItem> next = item(dialog, u"workNextShortcut"_s);
        check(examples && next && next->isVisible(), u"the work offers shortcut examples"_s);
        if (examples && next) {
            const auto showing = [&] { return examples ? examples->property("description").toString() : QString(); };
            const auto firstTip = showing();
            const auto size = single->size();
            const auto at = next->mapToScene(next->boundingRect().center());
            const auto global = window->mapToGlobal(at);
            QMouseEvent press(QEvent::MouseButtonPress, at, global, Qt::LeftButton, Qt::LeftButton, {});
            QMouseEvent release(QEvent::MouseButtonRelease, at, global, Qt::LeftButton, Qt::NoButton, {});
            QCoreApplication::sendEvent(window, &press);
            QCoreApplication::sendEvent(window, &release);
            wait(240);
            check(isOpen() && next && !firstTip.isEmpty() && showing() != firstTip, u"a click advances the example in place"_s);
            if (!next)
                return false;
            key(next, Qt::Key_Space);
            wait(240);
            check(showing().startsWith(u"Win + V") && single->size() == size,
                u"the longest tip fits without moving the card"_s);
            check(window->grabWindow().save(output.filePath(u"gleaning-announce-tip.png"_s)), u"capture the last tip"_s);
            if (!next)
                return false;
            key(next, Qt::Key_Return);
            check(isOpen() && showing() == firstTip, u"the last example wraps to the first"_s);
            key(dialog, Qt::Key_Tab);
            check(next->hasFocus(), u"Tab reaches the next example"_s);
            key(dialog, Qt::Key_Backtab, Qt::ShiftModifier);
            check(visit && visit->hasFocus(), u"backward traversal wraps within the card"_s);
        }
    }
    key(dialog, Qt::Key_Escape);
    wait(300);
    check(!isOpen(), u"Esc closes it"_s);
    check(!item(root, u"newWorkCard"_s), u"closing releases the card while settings stays open"_s);

    reopen();
    wait(1500);
    check(!isOpen(), u"the next opening tells of nothing"_s);

    forget();
    reopen();
    QMetaObject::invokeMethod(window, "showUpdateDialog"); // as App::showUpdate: right after the window shows
    wait(1500);
    check(!isOpen() && !saved().contains(added), u"with the update dialog up it waits, nothing noted"_s);
    reopen();
    check(waitOpen(2000) < 2000 && isOpen() && saved().contains(added), u"and tells of it at the next opening"_s);
    wait(300);
    key(dialog, Qt::Key_Escape);
    wait(300);

    // Every field, for the picture.
    const QVariantMap sample {
        {u"id"_s, u"sample"_s},
        {u"name"_s, u"新作品（示例）"_s},
        {u"summary"_s, u"一句话说清它是做什么的"_s},
        {u"openSource"_s, false},
        {u"price"_s, u"免费 + 买断"_s},
        {u"url"_s, u"https://lcstp.com"_s},
        {u"icon"_s, u"qrc:/qt/qml/WinShun/gleaning/winshun.png"_s},
        {u"intro"_s, u"这是我第一款收费的软件：基础功能免费，买断一次解锁全部功能。卖软件的收入让我能一直做下去。"_s},
        {u"features"_s, QStringList {u"打开就能用，不用注册账号"_s, u"基础功能一直免费"_s, u"买断一次，解锁全部功能"_s,
                             u"支持 Windows 10 和 Windows 11"_s}},
    };
    QMetaObject::invokeMethod(dialog, "ask", Q_ARG(QVariant, QVariant(QVariantList {sample})));
    wait(600);
    auto* card = item(root, u"newWorkCard"_s);
    auto* ok = item(root, u"newWorkOk"_s);
    visit = item(root, u"newWorkVisit"_s);
    check(card && ok && visit && isOpen(), u"the made-up work is shown"_s);
    if (card && ok && visit) {
        const QRectF at = card->mapRectToScene(QRectF(0, 0, card->width(), card->height()));
        check(at.top() >= 8 && at.bottom() <= window->height() - 8,
            u"the card fits the window (y %1 to %2 of %3)"_s.arg(at.top()).arg(at.bottom()).arg(window->height()));
        const auto inside = [&](QQuickItem* key) {
            return at.contains(key->mapRectToScene(QRectF(0, 0, key->width(), key->height())));
        };
        check(inside(ok) && inside(visit) && ok->height() == visit->height(), u"its two keys are on it, of one height"_s);
        check(visibleCount(u"newWorkFeature"_s) == 4 && visibleCount(u"newWorkIntro"_s) == 1, u"its intro and four features show"_s);
        auto* price = item(card, u"newWorkPrice"_s);
        check(price && price->isVisible(), u"with its own price tag"_s);
    }
    check(window->grabWindow().save(output.filePath(u"gleaning-announce-full.png"_s)), u"capture it"_s);
    window->resize(window->minimumSize());
    wait(300);
    check(card && card->height() <= window->height() && visit
            && visit->mapToScene({0, visit->height()}).y() <= window->height(),
        u"the card and site button still fit at the minimum window size"_s);
    check(window->grabWindow().save(output.filePath(u"gleaning-announce-small.png"_s)), u"capture the small window"_s);
    auto* view = item(dialog, u"newWorkContent"_s);
    key(dialog, Qt::Key_PageDown);
    wait(250);
    check(view && view->property("contentY").toReal() > 0 && view->property("atYEnd").toBool(),
        u"Page Down reveals the last feature at minimum height"_s);
    key(dialog, Qt::Key_Return);
    wait(300);
    check(!isOpen() && !window->property("modalOpen").toBool(), u"Enter dismisses and restores settings shortcuts"_s);

    check(!window->isActive(), u"the probe leaves desktop focus untouched"_s);
    QFile report(output.filePath(u"gleaning-announce.json"_s));
    if (!report.open(QIODevice::WriteOnly))
        return false;
    report.write(QJsonDocument(QJsonObject {{u"passed"_s, check.passed}, {u"checks"_s, check.rows}}).toJson());
    return check.passed;
}

bool checkUpdateFailed(QQuickWindow* window, Updater* updater, const QDir& output)
{
    Checks check;
    const auto wait = [window](int ms) {
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < ms)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        settle(window);
    };
    QMetaObject::invokeMethod(window, "showUpdateDialog"); // its card is made when first shown
    wait(400);
    QQuickItem* root = window->contentItem();
    auto* card = item(root, u"updateCard"_s);
    auto* text = item(root, u"updateText"_s);
    auto* skip = item(root, u"updateSkip"_s);
    auto* manual = item(root, u"updateManual"_s);
    auto* later = item(root, u"updateLater"_s);
    auto* primary = item(root, u"updatePrimary"_s);
    check(card && text && skip && manual && later && primary, u"the dialog's words and buttons are there"_s);
    if (!card || !text || !skip || !manual || !later || !primary)
        return false;
    const auto left = [card](QQuickItem* button) { return button->mapToItem(card, QPointF(0, 0)).x(); };
    const auto right = [card](QQuickItem* button) { return button->mapToItem(card, QPointF(button->width(), 0)).x(); };
    const auto top = [card](QQuickItem* button) { return button->mapToItem(card, QPointF(0, 0)).y(); };
    const qreal margin = 24; // UpdateDialog's content.x
    QString problems[2];
    for (const bool blocked : {true, false}) {
        const QString which = blocked ? u"blocked"_s : u"mismatch"_s;
        updater->showFailedForPreview(u"9.9.0"_s, u"这一版改进了更新：安装包被安全软件拦下时说清楚原因，并给出下载页。"_s, blocked);
        QMetaObject::invokeMethod(window, "showUpdateDialog");
        wait(400); // past the dialog's fade
        problems[blocked ? 0 : 1] = text->property("text").toString();
        check(!problems[blocked ? 0 : 1].isEmpty() && problems[blocked ? 0 : 1] == updater->installProblem(),
            u"%1: the dialog says why it was not installed"_s.arg(which));
        check(manual->isVisible() && later->isVisible() && primary->isVisible() && skip->isVisible(),
            u"%1: 打开下载页, 以后再说 and 重试 are offered, 跳过 too"_s.arg(which));
        check(primary->property("text").toString() == QCoreApplication::translate("UpdateDialog", "重试"),
            u"%1: the main button says 重试"_s.arg(which));
        check(left(skip) >= margin - 0.5 && right(primary) <= card->width() - margin + 0.5,
            u"%1: the buttons stay inside the card (%2..%3 of %4)"_s.arg(which).arg(left(skip)).arg(right(primary)).arg(card->width()));
        check(right(skip) + 8 <= left(later) + 0.5,
            u"%1: 跳过这个版本 and 以后再说 keep apart (%2 / %3)"_s.arg(which).arg(right(skip)).arg(left(later)));
        check(qAbs(top(skip) - top(later)) < 0.5 && qAbs(top(later) - top(primary)) < 0.5, u"%1: the buttons in one row"_s.arg(which));
        check(left(manual) >= margin - 0.5 && right(manual) <= card->width() - margin + 0.5 && top(manual) < top(skip) - 8,
            u"%1: 打开下载页 is a link above the buttons, inside the card (%2..%3)"_s.arg(which).arg(left(manual)).arg(right(manual)));
        check(window->grabWindow().save(output.filePath(u"update-failed-%1.png"_s.arg(which))), u"capture %1"_s.arg(which));
    }
    check(problems[0] != problems[1], u"blocked here and a bad package read differently"_s);
    QFile report(output.filePath(u"update-failed.json"_s));
    if (!report.open(QIODevice::WriteOnly))
        return false;
    report.write(QJsonDocument(QJsonObject {{u"passed"_s, check.passed}, {u"checks"_s, check.rows}}).toJson());
    return check.passed;
}

// The row 程序自己的选文件窗口 and what stands behind it (GitHub #272), with
// a WPF window in another process standing in for a program's own file
// window (`fixture`: tests/fixtures/wpf-file-window.ps1): 识别窗口 counts
// down and writes a rule for the window brought to the front, the dialogs'
// following (DialogJump) takes the window from then on, a folder and a file
// go into its box, and a rule taken out of the file lets the window go.
bool checkDialogRuleSettings(QQuickWindow* window, SettingsEditor* editor, const QDir& output, const QString& fixture)
{
    Checks check;
    const auto waitUntil = [](const std::function<bool()>& done, int ms) {
        QElapsedTimer clock;
        clock.start();
        while (!done()) {
            if (clock.elapsed() > ms)
                return false;
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            QThread::msleep(10);
        }
        return true;
    };
    QMetaObject::invokeMethod(window, "showSetting", Q_ARG(QVariant, u"integration"_s), Q_ARG(QVariant, 2), // 系统整合 › 对话框
        Q_ARG(QVariant, QCoreApplication::translate("SettingsWindow", "程序自己的选文件窗口")));
    settle(window);
    auto* row = item(window->contentItem(), u"dialogRulesRow"_s);
    auto* learn = item(window->contentItem(), u"dialogRuleLearnButton"_s);
    auto* fileButton = item(window->contentItem(), u"dialogRuleFileButton"_s);
    check(row && row->isVisible() && learn && learn->isVisible() && fileButton && fileButton->isVisible(),
        u"the row and its two buttons are on the dialogs tab"_s);
    if (!row || !learn || !fileButton)
        return false;
    const auto inside = [&](QQuickItem* button) {
        const QPointF at = button->mapToItem(row, QPointF());
        return at.x() >= 0 && at.x() + button->width() <= row->width() + 1 && at.y() >= 0 && at.y() + button->height() <= row->height() + 1;
    };
    check(inside(learn) && inside(fileButton), u"both buttons fit inside the row"_s);

    // The store as App wires it, on a folder of its own.
    const QString folder = output.filePath(u"rules"_s);
    QDir(folder).removeRecursively();
    QDir().mkpath(folder);
    DialogRuleStore store(folder);
    QObject::connect(editor, &SettingsEditor::dialogRuleLearnRequested, &store, [&] { store.learn(); });
    QObject::connect(&store, &DialogRuleStore::status, editor,
        [&](const QString& text, bool done) { editor->setDialogRuleStatus(text, !done); });
    HWND followed = nullptr;
    DialogJump::Callbacks callbacks;
    callbacks.setHotkey = [](bool) { return true; };
    callbacks.dialogChanged = [&](HWND dialog) { followed = dialog; };
    DialogJump jump(std::move(callbacks));
    QObject::connect(&store, &DialogRuleStore::changed, editor, [&] { jump.lookAgain(); });

    const QString starter = store.ensureFile();
    QFile started(starter);
    check(!starter.isEmpty() && started.open(QIODevice::ReadOnly) && dialogrules::parse(started.readAll()).size() == 1,
        u"规则文件 makes a file with one example rule in it"_s);
    started.close();

    QTemporaryDir places;
    const QString went = places.filePath(u"went.txt"_s);
    const QString target = places.filePath(u"工程 数据.gdb"_s);
    QDir().mkpath(target);
    QFile data(QDir(target).filePath(u"roads.shp"_s));
    check(data.open(QIODevice::WriteOnly), u"a folder and a file to go to"_s);
    data.close();
    QProcess program;
    program.start(u"powershell.exe"_s, {u"-NoProfile"_s, u"-STA"_s, u"-ExecutionPolicy"_s, u"Bypass"_s, u"-File"_s,
                                           QDir::toNativeSeparators(fixture), u"-Result"_s, QDir::toNativeSeparators(went)});
    const auto stop = qScopeGuard([&] {
        program.kill();
        program.waitForFinished(3000);
    });
    HWND other = nullptr;
    check(waitUntil([&] { return (other = ::FindWindowW(nullptr, L"WsRuleFixture 添加数据")) != nullptr; }, 20000),
        u"the stand-in window is up"_s);
    if (!other)
        return false;
    const auto toFront = [&] {
        INPUT nothing {};
        nothing.type = INPUT_MOUSE;
        ::SendInput(1, &nothing, sizeof nothing); // as a user's input: Windows then lets the front be handed on
        ::SetForegroundWindow(other);
        return waitUntil([&] { return ::GetForegroundWindow() == other; }, 3000);
    };
    check(toFront(), u"the stand-in window comes to the front"_s);
    waitUntil([] { return false; }, 400);
    check(!followed, u"without a rule the window is nobody's file dialog"_s);

    QMetaObject::invokeMethod(learn, "clicked");
    settle(window);
    check(editor->dialogRuleLearning() && editor->dialogRuleStatus().contains(u'5') && !learn->property("enabled").toBool(),
        u"识别窗口 counts down and cannot be clicked twice: "_s + editor->dialogRuleStatus());
    check(window->grabWindow().save(output.filePath(u"dialog-rule-learning.png"_s)), u"capture the countdown"_s);
    check(toFront(), u"the user switches to the window meanwhile"_s);
    check(waitUntil([&] { return !editor->dialogRuleLearning(); }, 12000), u"the countdown ends"_s);
    check(editor->dialogRuleStatus().contains(u"WsRuleFixture 添加数据"_s) && editor->dialogRuleStatus().contains(u"powershell.exe"_s),
        u"the row says which window it learned: "_s + editor->dialogRuleStatus());
    settle(window);
    check(inside(learn) && inside(fileButton), u"the buttons still fit with the status line shown"_s);
    check(window->grabWindow().save(output.filePath(u"dialog-rule-learned.png"_s)), u"capture the learned state"_s);
    QFile written(store.filePath());
    const std::vector<dialogrules::Rule> rules = written.open(QIODevice::ReadOnly) ? dialogrules::parse(written.readAll()) : std::vector<dialogrules::Rule>();
    written.close();
    check(rules.size() == 2 && rules.back().program == L"powershell.exe" && rules.back().box.id == L"NameBox",
        u"the rule is in the file beside the example, with the box that takes the name"_s);
    check(waitUntil([&] { return followed == other; }, 3000), u"the window is followed at once, still in front"_s);

    const std::wstring folderPath = QDir::toNativeSeparators(target).toStdWString();
    const auto wentTo = [&] {
        QFile file(went);
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
    };
    jump.go(other, folderPath, filedialog::Destination::Folder);
    check(waitUntil([&] { return wentTo() == QString::fromStdWString(folderPath + L'\\'); }, 5000),
        u"a folder is typed into its box with a trailing backslash and confirmed"_s);
    const std::wstring filePath = folderPath + L"\\roads.shp";
    jump.go(other, filePath, filedialog::Destination::OpenFile);
    check(waitUntil([&] { return wentTo() == QString::fromStdWString(filePath); }, 5000),
        u"a file goes in as its whole path and is confirmed when asked"_s);

    // The rule taken out again, in an editor: the window is let go without a restart.
    QFile emptied(store.filePath());
    check(emptied.open(QIODevice::WriteOnly | QIODevice::Truncate) && emptied.write("{\"dialogs\": []}") > 0, u"the file is edited"_s);
    emptied.close();
    check(waitUntil([&] { return followed == nullptr; }, 5000), u"a saved change applies at once: the window is let go"_s);
    dialogrules::setRules({});

    QFile report(output.filePath(u"dialog-rule-settings.json"_s));
    if (!report.open(QIODevice::WriteOnly)) return false;
    report.write(QJsonDocument(QJsonObject {{u"passed"_s, check.passed}, {u"checks"_s, check.rows}}).toJson());
    return check.passed;
}

namespace {
} // namespace

bool checkNavigationSettings(QQuickWindow* window, SettingsEditor* editor, const QDir& output)
{
    Checks check;
    const auto reveal = [&](const QString& page, const char* title, int tab) {
        QMetaObject::invokeMethod(window, "showSetting", Q_ARG(QVariant, page), Q_ARG(QVariant, tab),
            Q_ARG(QVariant, QCoreApplication::translate("SettingsWindow", title)));
        settle(window);
    };
    reveal(u"keys"_s, "直接打开搜索面板", 0); // 快捷键 › 打开 Win顺
    auto* recorder = item(window->contentItem(), u"panelHotkeyRecorder"_s);
    auto* settingsRecorder = item(window->contentItem(), u"settingsHotkeyRecorder"_s);
    auto* favoritesMode = item(window->contentItem(), u"folderMenuFavoritesInlineMode"_s);
    auto* recentMode = item(window->contentItem(), u"folderMenuRecentInlineMode"_s);
    auto* windowsMode = item(window->contentItem(), u"folderMenuWindowsInlineMode"_s);
    auto* favorites = item(window->contentItem(), u"folderMenuFavoritesInline"_s);
    auto* recent = item(window->contentItem(), u"folderMenuRecentInline"_s);
    auto* windows = item(window->contentItem(), u"folderMenuWindowsInline"_s);
    check(recorder && settingsRecorder && favoritesMode && recentMode && windowsMode && favorites && recent && windows,
        u"new settings use production controls"_s);
    if (!recorder || !settingsRecorder || !favoritesMode || !recentMode || !windowsMode || !favorites || !recent || !windows)
        return false;
    check(editor->panelHotkey().isEmpty(), u"full-panel shortcut defaults to unassigned"_s);
    check(editor->settingsHotkey().isEmpty(), u"settings shortcut defaults to unassigned"_s);
    // Deliver to the real recorder's QML handler without starting its global
    // keyboard capture or registering shortcuts in another user's session.
    key(recorder, Qt::Key_Home, Qt::AltModifier);
    Settings saved;
    saved.load();
    check(editor->panelHotkey() == u"Alt+Home" && saved.panelHotkey == u"Alt+Home"
        && saved.hotkey == u"Alt+Space", u"recording Alt+Home for the full panel preserves the launcher chord"_s);
    settle(window);
    check(window->grabWindow().save(output.filePath(u"panel-hotkey-settings.png"_s)), u"capture the full-panel shortcut setting"_s);
    key(recorder, Qt::Key_Backspace);
    saved.load();
    check(editor->panelHotkey().isEmpty() && saved.panelHotkey.isEmpty() && saved.hotkey == u"Alt+Space",
        u"clearing the full-panel chord preserves the launcher shortcut"_s);
    // Shift alone with a key that types makes a hotkey (Shift+A, as other
    // capture tools take it); with one that edits it makes none, and says so.
    key(recorder, Qt::Key_A, Qt::ShiftModifier);
    saved.load();
    check(editor->panelHotkey() == u"Shift+A" && saved.panelHotkey == u"Shift+A", u"Shift+A is recorded as a hotkey"_s);
    key(recorder, Qt::Key_Tab, Qt::ShiftModifier);
    key(recorder, Qt::Key_Home, Qt::ShiftModifier);
    check(editor->panelHotkey() == u"Shift+A" && recorder->property("partialIsHint").toBool(),
        u"Shift+Tab and Shift+Home are refused with a hint"_s);
    key(recorder, Qt::Key_Backspace);
    check(editor->panelHotkey().isEmpty(), u"the Shift+A chord is cleared again"_s);
    // The keys beside the letters: Ctrl+] (the key itself, as the capture sends it), Ctrl+Shift+]
    // (the } Qt delivers when Shift is held and the capture is not running), and Shift+, alone, which
    // is 《 in Chinese input and not given away.
    key(recorder, Qt::Key_BracketRight, Qt::ControlModifier);
    saved.load();
    check(editor->panelHotkey() == u"Ctrl+]" && saved.panelHotkey == u"Ctrl+]", u"Ctrl+] is recorded as a hotkey"_s);
    settle(window);
    check(window->grabWindow().save(output.filePath(u"panel-hotkey-bracket.png"_s)), u"capture the Ctrl+] shortcut setting"_s);
    key(recorder, Qt::Key_BraceRight, Qt::ControlModifier | Qt::ShiftModifier);
    saved.load();
    check(editor->panelHotkey() == u"Ctrl+Shift+]" && saved.panelHotkey == u"Ctrl+Shift+]",
        u"Ctrl+Shift+] arriving as the } it types is recorded as ]"_s);
    key(recorder, Qt::Key_Comma, Qt::ShiftModifier);
    check(editor->panelHotkey() == u"Ctrl+Shift+]" && recorder->property("partialIsHint").toBool(),
        u"Shift+, alone is refused with a hint"_s);
    key(recorder, Qt::Key_Backspace);
    check(editor->panelHotkey().isEmpty(), u"the Ctrl+Shift+] chord is cleared again"_s);
    key(settingsRecorder, Qt::Key_PageDown, Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier);
    saved.load();
    check(editor->settingsHotkey() == u"Ctrl+Alt+Shift+PgDown" && saved.settingsHotkey == u"Ctrl+Alt+Shift+PgDown"
        && saved.hotkey == u"Alt+Space", u"recording a settings chord persists independently"_s);
    key(settingsRecorder, Qt::Key_Backspace);
    saved.load();
    check(editor->settingsHotkey().isEmpty() && saved.settingsHotkey.isEmpty() && saved.hotkey == u"Alt+Space",
        u"clearing the settings chord preserves the launcher shortcut"_s);
    reveal(u"integration"_s, "中键单击托盘图标", 0); // 系统整合 › 任务栏 (托盘图标)
    auto* trayLeft = item(window->contentItem(), u"trayLeftActionPicker"_s);
    auto* trayMiddle = item(window->contentItem(), u"trayMiddleActionPicker"_s);
    check(trayLeft && trayMiddle, u"tray click action pickers render under System integration › Taskbar"_s);
    if (trayLeft && trayMiddle) {
        const auto hasAction = [](const QVariantList& list, const QString& value) {
            return std::ranges::any_of(list, [&](const QVariant& item) {
                return item.toMap().value(u"value"_s).toString() == value;
            });
        };
        check(editor->trayLeftAction() == u"launcher" && editor->trayMiddleAction() == u"settings",
            u"tray clicks default to launcher on left and settings on middle"_s);
        check(!hasAction(editor->trayMiddleActions(), u"screenshots"_s),
            u"screenshot history stays hidden when the screenshot plugin is off"_s);
        settle(window);
        check(window->grabWindow().save(output.filePath(u"tray-click-settings.png"_s)),
            u"capture the tray click settings section"_s);
        editor->setScreenshotPlugin(true, true, {u"F1"_s});
        check(hasAction(editor->trayMiddleActions(), u"screenshots"_s),
            u"enabling the screenshot plugin adds screenshot history to tray click actions"_s);
        editor->setTrayLeftAction(u"panel"_s);
        editor->setTrayMiddleAction(u"screenshots"_s);
        saved.load();
        check(saved.trayLeftAction == u"panel" && saved.trayMiddleAction == u"screenshots",
            u"tray click actions persist independently"_s);
        editor->setScreenshotPlugin(true, false, {});
        settle(window);
        check(hasAction(editor->trayMiddleActions(), u"screenshots"_s)
                && !hasAction(editor->trayLeftActions(), u"screenshots"_s)
                && trayMiddle->property("currentIndex").toInt() >= 0,
            u"disabling the screenshot plugin keeps a fallback entry only on the picker using it"_s);
        const QString pluginAction = u"plugin:winshun.capture/F1"_s;
        editor->setDoubleTapPluginActions({QVariantMap {{u"value"_s, pluginAction}, {u"text"_s, u"截图 · F1"_s}}});
        editor->setTrayMiddleAction(pluginAction);
        saved.load();
        check(saved.trayMiddleAction == pluginAction, u"tray middle click accepts and persists a plugin action"_s);
        editor->setTrayMiddleAction(u"plugin:unknown/Alt+Z"_s);
        check(editor->trayMiddleAction() == pluginAction, u"unregistered plugin actions are rejected for tray clicks"_s);
        editor->setDoubleTapPluginActions({});
        settle(window);
        check(hasAction(editor->trayMiddleActions(), pluginAction)
                && !hasAction(editor->trayLeftActions(), pluginAction)
                && trayMiddle->property("currentIndex").toInt() >= 0,
            u"removing a plugin action keeps a fallback entry only on the picker using it"_s);
        editor->setTrayLeftAction(u"launcher"_s);
        editor->setTrayMiddleAction(u"settings"_s);
    }
    reveal(u"integration"_s, "收藏夹显示方式", 1); // 系统整合 › 文件管理器 (文件夹快捷菜单)
    // All directly (-1), first N (3), first N (20).
    QMetaObject::invokeMethod(favoritesMode, "activated", Q_ARG(int, 2));
    QMetaObject::invokeMethod(recentMode, "activated", Q_ARG(int, 1));
    recent->setProperty("text", u"3"_s);
    QMetaObject::invokeMethod(recent, "editingFinished");
    QMetaObject::invokeMethod(windowsMode, "activated", Q_ARG(int, 1));
    windows->setProperty("text", u"20"_s);
    QMetaObject::invokeMethod(windows, "editingFinished");
    saved.load();
    check(saved.folderMenuFavoritesInline == Settings::kFolderMenuInlineAll && saved.folderMenuRecentInline == 3
            && saved.folderMenuWindowsInline == 20,
        u"favorites all-inline, recent and open-window counts persist independently"_s);
    recent->setProperty("text", u"21"_s);
    QMetaObject::invokeMethod(recent, "editingFinished");
    windows->setProperty("text", QString());
    QMetaObject::invokeMethod(windows, "editingFinished");
    check(recent->property("text").toString() == u"3" && windows->property("text").toString() == u"20",
        u"invalid and empty counts restore the saved values"_s);
    settle(window);
    auto* actions = item(window->contentItem(), u"folderMenuActionChoices"_s);
    bool choicesFit = actions != nullptr;
    for (int i = 0; i < 6; ++i) {
        auto* choice = item(window->contentItem(), u"folderMenuAction%1"_s.arg(i));
        choicesFit &= choice && choice->x() >= 0 && choice->x() + choice->width() <= actions->width() + 1;
    }
    check(choicesFit, u"all six menu action choices fit and wrap within the settings page"_s);
    if (auto* choice = item(window->contentItem(), u"folderMenuAction0"_s)) {
        QMetaObject::invokeMethod(choice, "toggled", Q_ARG(int, 0), Q_ARG(bool, false));
        saved.load();
        check(!saved.folderMenuItemSearch, u"wrapped action choices still persist their individual switches"_s);
        QMetaObject::invokeMethod(choice, "toggled", Q_ARG(int, 0), Q_ARG(bool, true));
    }
    check(window->grabWindow().save(output.filePath(u"folder-count-settings.png"_s)), u"capture direct-folder count settings"_s);
    QMetaObject::invokeMethod(favoritesMode, "activated", Q_ARG(int, 0));
    QMetaObject::invokeMethod(recentMode, "activated", Q_ARG(int, 0));
    saved.load();
    check(saved.folderMenuFavoritesInline == 0 && saved.folderMenuRecentInline == 0 && saved.folderMenuWindowsInline == 20,
        u"submenu restores favorites and recent-folders submenus without changing open windows"_s);
    // GitHub #493: the menu's rows go with its switch, as under every other
    // switch, and a group's own rows with the group; none stays greyed out.
    auto* filesSwitch = item(window->contentItem(), u"folderMenuFilesSwitch"_s);
    check(filesSwitch && filesSwitch->isVisible() && favoritesMode->isVisible() && actions && actions->isVisible(),
        u"the folder menu's rows show while it is on"_s);
    editor->setProperty("folderMenuFavorites", false);
    settle(window);
    check(!favoritesMode->isVisible() && recentMode->isVisible() && windowsMode->isVisible()
            && !item(window->contentItem(), u"folderMenuFavoriteKindChoices"_s)->isVisible(),
        u"a group not listed takes its own rows with it, the other groups' stay"_s);
    editor->setProperty("folderMenuFavorites", true);
    editor->setProperty("folderMenu", false);
    settle(window);
    check(filesSwitch && !filesSwitch->isVisible() && !favoritesMode->isVisible() && !recentMode->isVisible()
            && !windowsMode->isVisible() && actions && !actions->isVisible(),
        u"the folder menu turned off, its rows are gone"_s);
    check(window->grabWindow().save(output.filePath(u"folder-menu-off.png"_s)), u"capture the folder menu turned off"_s);
    editor->setProperty("folderMenu", true);
    settle(window);
    check(filesSwitch && filesSwitch->isVisible() && favoritesMode->isVisible(), u"turned on again, they are back"_s);
    check(!window->isActive(), u"settings checks keep the native window inactive"_s);
    QFile file(output.filePath(u"navigation-settings.json"_s));
    if (!file.open(QIODevice::WriteOnly)) return false;
    file.write(QJsonDocument(QJsonObject {{u"passed"_s, check.passed}, {u"checks"_s, check.rows}}).toJson());
    return check.passed;
}

// 打开即直达 (GitHub #494, #508; --letter-jump-open): the production windows on
// throwaway data, keys sent to their own fields. Nothing is pasted, opened or
// activated: the controllers' keysRouted stands in for the focus the
// off-screen windows never get. Off by default; on, the letters come with each
// opening and Esc closes as ever; a tap puts them away and then Esc only does
// that; words in the box open as words, and the bar under a dialog only takes
// the letters from the keyboard's way in.
bool checkLetterJumpOnOpen(QQmlEngine* engine, const QDir& output)
{
    Checks check;
    QObject context;
    int warnings = 0;
    QObject::connect(engine, &QQmlEngine::warnings, &context, [&](const QList<QQmlError>& errors) { warnings += errors.size(); });
    const auto flag = [](QQuickItem* hints, const char* name) { return hints && hints->property(name).toBool(); };
    const auto send = [](QQuickItem* field, QEvent::Type type, int code, Qt::KeyboardModifiers modifiers = {}) {
        QKeyEvent event(type, code, modifiers);
        QCoreApplication::sendEvent(field, &event);
    };
    const auto tap = [&](QQuickItem* field, int code, Qt::KeyboardModifier modifier) {
        send(field, QEvent::KeyPress, code, modifier);
        send(field, QEvent::KeyRelease, code);
    };

    const auto delayed = [&](QQuickWindow* window, QQuickItem* hints, const QString& panel) {
        check(hints->property("openDelayMs").toInt() == 120, panel + u": the controller delay reaches production QML"_s);
        settle(window); // longer than 120 ms, without a native presentation notification
        check(flag(hints, "openPending") && !flag(hints, "openPresented") && !flag(hints, "openDelayElapsed")
                && !flag(hints, "jumping"),
            panel + u": preparing an opening does not start its delay"_s);
        check(QMetaObject::invokeMethod(window, "presentNumberHints"), panel + u": the root forwards presentation"_s);
        check(flag(hints, "openPresented") && flag(hints, "openPending") && !flag(hints, "openDelayElapsed")
                && !flag(hints, "jumping"),
            panel + u": presentation starts a wait instead of entering immediately"_s);
        settle(window);
        check(flag(hints, "openDelayElapsed") && !flag(hints, "openPending")
                && flag(hints, "jumping") && flag(hints, "jumpedOnOpen"),
            panel + u": the letters enter after the presentation delay"_s);
    };
    // An IME may own the input before it has any preedit text to show.
    const auto composedDuringWait = [&](QQuickWindow* window, QQuickItem* hints, QQuickItem* field, const QString& panel) {
        check(hints->property("openDelayMs").toInt() == 500, panel + u": the IME regression uses a 500 ms wait"_s);
        check(QMetaObject::invokeMethod(window, "presentNumberHints") && flag(hints, "openPending")
                && !flag(hints, "jumping"),
            panel + u": the IME starts while automatic entry is pending"_s);
        QInputMethodEvent composing(QString(), {QInputMethodEvent::Attribute(QInputMethodEvent::Cursor, 0, 1, QVariant())});
        QCoreApplication::sendEvent(field, &composing);
        check(field->property("preeditText").toString().isEmpty() && field->property("inputMethodComposing").toBool(),
            panel + u": the input method is composing without preedit text"_s);
        check(flag(hints, "composing") && !flag(hints, "openPending") && !flag(hints, "jumping"),
            panel + u": an empty-preedit composition cancels this opening's letters"_s);
        for (int i = 0; i < 3; ++i)
            settle(window); // at least 630 ms, beyond the original deadline
        check(field->property("inputMethodComposing").toBool() && !field->property("readOnly").toBool() && !flag(hints, "jumping"),
            panel + u": the IME retains the input beyond the opening deadline"_s);
        QInputMethodEvent committed;
        committed.setCommitString(u"中文"_s);
        QCoreApplication::sendEvent(field, &committed);
        check(field->property("text").toString() == u"中文" && !field->property("inputMethodComposing").toBool(),
            panel + u": the candidate can still be committed after the deadline"_s);
        field->setProperty("text", QString());
        settle(window);
        check(!flag(hints, "openPending") && !flag(hints, "jumping"),
            panel + u": clearing the committed input does not rearm automatic entry"_s);
    };
    // Opened again and revealed: a click into the box during the wait is for
    // typing, as a key would be; the letters do not come after it.
    const auto clickedDuringWait = [&](QQuickWindow* window, QQuickItem* hints, QQuickItem* field, const QString& panel) {
        check(QMetaObject::invokeMethod(window, "presentNumberHints") && flag(hints, "openPending")
                && !flag(hints, "jumping"),
            panel + u": opened again, a new wait"_s);
        const QPointF at = field->mapToScene(QPointF(field->width() / 2, field->height() / 2));
        QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &press);
        QCoreApplication::sendEvent(window, &release);
        QString watch;
        if (auto* w = item(window->contentItem(), u"letterJumpClickWatch"_s))
            watch = u" watch %1,%2 %3×%4 z%5 visible %6 enabled %7 parent %8"_s.arg(w->x()).arg(w->y()).arg(w->width()).arg(w->height())
                        .arg(w->z()).arg(w->isVisible()).arg(w->isEnabled()).arg(w->parentItem() == window->contentItem());
        check(!flag(hints, "openPending"), panel + u": a click during the wait cancels this opening's letters (at %1,%2 in %3×%4%5)"_s
                .arg(at.x()).arg(at.y()).arg(window->width()).arg(window->height()).arg(watch));
        settle(window); // past the delay
        check(!flag(hints, "jumping"), panel + u": after the click, no letters when the delay is over"_s);
    };

    {
        QTemporaryDir profile;
        ClipStore store(profile.filePath(u"clipboard"_s));
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        check(store.open(now), u"clipboard: an isolated database"_s);
        for (int i = 0; i < 3; ++i)
            store.add(ClipCapture {.kind = ClipKind::Text, .text = u"letter jump %1"_s.arg(i)}, now + i);
        ClipboardWatcher watcher({.record = false}, {});
        Clipboard clipboard(&store, &watcher);
        clipboard.setRowOptions(u"select"_s, u"standard"_s, SystemTheme::uiSize());
        clipboard.setState(true, false, u"Win+V"_s);
        clipboard.setActive(true);
        clipboard.setLetterJump(true, u"alt"_s, Settings::defaultJumpKeys());
        clipboard.setKeysRouted(true);
        Placement placement(profile.filePath(u"state.ini"_s), u"Clipboard"_s);
        WindowFrame frame(false);
        QQmlComponent component(engine, u"WinShun"_s, u"ClipboardWindow"_s);
        std::unique_ptr<QObject> root(component.createWithInitialProperties({
            {u"clipboard"_s, QVariant::fromValue(&clipboard)}, {u"placement"_s, QVariant::fromValue(&placement)},
            {u"frame"_s, QVariant::fromValue(&frame)}}));
        auto* window = qobject_cast<QQuickWindow*>(root.get());
        check(window != nullptr, u"clipboard: the production window loads: "_s + component.errorString());
        QQuickItem* hints = nullptr;
        QQuickItem* field = nullptr;
        if (window) {
            window->create();
            frame.setWindow(window);
            clipboard.handleShown();
            showOffscreen(window);
            hints = item(window->contentItem(), u"clipboardNumberHints"_s);
            field = item(window->contentItem(), u"clipboardSearchField"_s);
        }
        check(hints && field, u"clipboard: its letters and its search field"_s);
        if (hints && field) {
            int dismissed = 0;
            QObject::connect(&clipboard, &Clipboard::dismissRequested, &context, [&] { ++dismissed; });
            const auto show = [&] {
                clipboard.handleShown();
                settle(window);
            };
            show();
            check(!flag(hints, "jumping") && !flag(hints, "openPending"), u"clipboard: off (the default), it opens for a search"_s);
            clipboard.setLetterJumpOnOpen(true);
            show();
            check(flag(hints, "jumping") && flag(hints, "jumpedOnOpen"), u"clipboard: on, it opens with the letters"_s);
            send(field, QEvent::KeyPress, Qt::Key_Escape);
            check(dismissed == 1 && !flag(hints, "jumping"), u"clipboard: Esc closes it, as without the letters"_s);
            show();
            tap(field, Qt::Key_Alt, Qt::AltModifier);
            check(!flag(hints, "jumping") && !field->property("readOnly").toBool(),
                u"clipboard: a tap of the key puts the letters away, the box takes words"_s);
            tap(field, Qt::Key_Alt, Qt::AltModifier);
            check(flag(hints, "jumping") && !flag(hints, "jumpedOnOpen"), u"clipboard: tapped back into the letters"_s);
            send(field, QEvent::KeyPress, Qt::Key_Escape);
            check(dismissed == 1 && !flag(hints, "jumping"), u"clipboard: after a tap, Esc only puts the letters away"_s);
            show();
            show();
            check(flag(hints, "jumping"), u"clipboard: each showing has them, a pinned one called again too"_s);
            clipboard.setLetterJumpOnOpenDelayMs(120);
            clipboard.handleShown();
            delayed(window, hints, u"clipboard"_s);
            clipboard.handleShown();
            clickedDuringWait(window, hints, field, u"clipboard"_s);
            clipboard.setLetterJumpOnOpenDelayMs(500);
            clipboard.handleShown();
            composedDuringWait(window, hints, field, u"clipboard"_s);
            clipboard.setLetterJumpOnOpenDelayMs(120);
            clipboard.handleShown();
            check(QMetaObject::invokeMethod(window, "cancelNumberHints"), u"clipboard: a display peer owns its opening"_s);
            check(QMetaObject::invokeMethod(window, "presentNumberHints"), u"clipboard: a display fallback can reveal the source"_s);
            settle(window);
            check(!flag(hints, "openPending") && !flag(hints, "jumping"),
                u"clipboard: a failed display peer falls back to input without rearming its cancelled intent"_s);
            clipboard.setLetterJumpOnOpenDelayMs(0);
            clipboard.setLetterJump(false, u"alt"_s, Settings::defaultJumpKeys());
            show();
            check(!flag(hints, "jumping"), u"clipboard: 字母直达 itself off, no letters"_s);
        }
    }

    DemoSearch demo(engine, false);
    check(demo.window != nullptr, u"launcher: the production window loads: "_s + demo.error);
    if (demo.window) {
        QQuickWindow* window = demo.window;
        Launcher& launcher = demo.launcher;
        launcher.setLetterJump(true, u"ctrl"_s, Settings::defaultJumpKeys());
        launcher.setLetterJumpOnOpen(true);
        launcher.setKeysRouted(true);
        auto* hints = item(window->contentItem(), u"launcherNumberHints"_s);
        auto* field = item(window->contentItem(), u"searchField"_s);
        check(hints && field, u"launcher: its letters and its search box"_s);
        int dismissed = 0;
        QObject::connect(&launcher, &Launcher::dismissRequested, &context, [&] { ++dismissed; });
        if (hints && field) {
            launcher.handleShown();
            settle(window);
            check(launcher.results()->count() > 0 && !flag(hints, "jumping") && !flag(hints, "openPending"),
                u"launcher: opened with words in the box, the next keys are more words"_s);
            launcher.setScope(Launcher::All);
            launcher.setStartList(Launcher::RecentlyModified);
            launcher.setQuery({});
            launcher.handleShown();
            settle(window);
            check(launcher.results()->count() > 0, u"launcher: the start list has rows (%1)"_s.arg(launcher.results()->count()));
            check(flag(hints, "jumping") && flag(hints, "jumpedOnOpen"), u"launcher: opened empty, the letters"_s);
            send(field, QEvent::KeyPress, Qt::Key_Escape);
            check(dismissed == 1 && !flag(hints, "jumping"), u"launcher: Esc closes it"_s);
            launcher.setLetterJumpOnOpenDelayMs(120);
            launcher.handleShown();
            delayed(window, hints, u"launcher"_s);
            launcher.handleShown();
            clickedDuringWait(window, hints, field, u"launcher"_s);
            launcher.setLetterJumpOnOpenDelayMs(500);
            launcher.handleShown();
            composedDuringWait(window, hints, field, u"launcher"_s);
            launcher.setLetterJumpOnOpenDelayMs(0);
        }

        QTemporaryDir profile;
        Favorites favorites(profile.filePath(u"favorites.json"_s));
        DialogBar bar(&demo.search, &demo.history, &favorites, {});
        bar.results()->setThumbnails(false); // synthetic paths, as the launcher's above
        bar.setLetterJump(true, u"ctrl"_s, Settings::defaultJumpKeys());
        bar.setLetterJumpOnOpen(true);
        QQmlComponent component(engine, u"WinShun"_s, u"DialogBarWindow"_s);
        std::unique_ptr<QObject> root(component.createWithInitialProperties({{u"bar"_s, QVariant::fromValue(&bar)}}));
        auto* barWindow = qobject_cast<QQuickWindow*>(root.get());
        check(barWindow != nullptr, u"dialog bar: the production window loads: "_s + component.errorString());
        if (barWindow) {
            bar.setWindow(barWindow);
            barWindow->resize(760, 360);
            showOffscreen(barWindow);
            auto* barHints = item(barWindow->contentItem(), u"dialogNumberHints"_s);
            check(barHints != nullptr, u"dialog bar: its letters"_s);
            emit bar.enteredByKey();
            check(flag(barHints, "openPending") && !flag(barHints, "jumping"),
                u"dialog bar: gone into with the keyboard, the letters wait for it to be in front"_s);
            bar.setQuery(u"报告"_s);
            settle(barWindow);
            check(!flag(barHints, "openPending"), u"dialog bar: words typed meanwhile, no letters"_s);
            emit bar.enteredByKey();
            check(!flag(barHints, "openPending"), u"dialog bar: gone into with words in its box, they stay words"_s);
            // In front as double Ctrl brings it (offscreen it never is): it
            // takes the keys a moment before its list opens (DialogBar holds
            // the list for a click that may come), and the letters wait for the list.
            bar.setQuery({});
            settle(barWindow);
            auto* list = item(barWindow->contentItem(), u"dialogResults"_s);
            check(list && !list->isVisible(), u"dialog bar: its list closed before it is in front"_s);
            emit bar.enteredByKey();
            if (list && barHints) {
                barHints->setProperty("listening", true); // the window active, the list not open yet
                check(flag(barHints, "openPending") && !flag(barHints, "jumping"),
                    u"dialog bar: in front before its list opens, the letters wait for the list"_s);
                list->setProperty("visible", true); // the list opened
                check(flag(barHints, "jumping") && flag(barHints, "jumpedOnOpen"),
                    u"dialog bar: its list open, the letters are on it (GitHub #508)"_s);
                bar.setLetterJumpOnOpenDelayMs(120);
                emit bar.enteredByKey();
                delayed(barWindow, barHints, u"dialog bar"_s);
                emit bar.enteredByKey();
                if (auto* barField = item(barWindow->contentItem(), u"dialogSearchField"_s)) {
                    clickedDuringWait(barWindow, barHints, barField, u"dialog bar"_s);
                    bar.setLetterJumpOnOpenDelayMs(500);
                    emit bar.enteredByKey();
                    composedDuringWait(barWindow, barHints, barField, u"dialog bar"_s);
                } else {
                    check(false, u"dialog bar: its search field"_s);
                }
                bar.setLetterJumpOnOpenDelayMs(0);
            }
            bar.setLetterJumpOnOpen(false);
            settle(barWindow);
            emit bar.enteredByKey();
            check(!flag(barHints, "openPending"), u"dialog bar: off, nothing waits"_s);
        }
    }
    check(warnings == 0, u"production QML emits no warnings (%1)"_s.arg(warnings));
    return writeChecks(check, output, u"letter-jump-open.json"_s);
}

// 打开即直达's three rows (--letter-jump-open-settings): under 字母直达, shown
// only while it is on, each switch saved on its own, the switch inside its
// row; pictures for the scales the probe is run at.
bool checkLetterJumpOnOpenSettings(QQuickWindow* window, SettingsEditor* editor, const QDir& output)
{
    Checks check;
    const QList<std::pair<QString, QString>> rows {
        {u"letterJumpLauncherOnOpenRow"_s, u"letterJumpLauncherOnOpenSwitch"_s},
        {u"letterJumpClipboardOnOpenRow"_s, u"letterJumpClipboardOnOpenSwitch"_s},
        {u"letterJumpDialogBarOnOpenRow"_s, u"letterJumpDialogBarOnOpenSwitch"_s}};
    const auto saved = [] {
        Settings settings;
        settings.load();
        return std::array {settings.letterJumpLauncherOnOpen, settings.letterJumpClipboardOnOpen, settings.letterJumpDialogBarOnOpen};
    };
    check(!editor->letterJump() && saved() == std::array {false, false, false}, u"字母直达 and all three are off by default"_s);
    QMetaObject::invokeMethod(window, "showSetting", Q_ARG(QVariant, u"results"_s), Q_ARG(QVariant, 2), // 结果列表 › 操作习惯
        Q_ARG(QVariant, QCoreApplication::translate("SettingsWindow", "字母直达")));
    settle(window);
    for (const auto& [row, toggle] : rows) {
        auto* found = item(window->contentItem(), row);
        check(found && !found->isVisible(), row + u": put away while 字母直达 is off"_s);
    }
    auto* delayRow = item(window->contentItem(), u"letterJumpOnOpenDelayRow"_s);
    auto* delayInput = item(window->contentItem(), u"letterJumpOnOpenDelayInput"_s);
    check(delayRow && delayInput && !delayRow->isVisible() && delayInput->property("text").toString() == u"0",
        u"the shared delay defaults to zero and is hidden with 字母直达 off"_s);
    editor->setLetterJump(true);
    QMetaObject::invokeMethod(window, "showSetting", Q_ARG(QVariant, u"results"_s), Q_ARG(QVariant, 2),
        Q_ARG(QVariant, QCoreApplication::translate("SettingsWindow", "剪贴板打开即直达")));
    settle(window);
    for (int i = 0; i < rows.size(); ++i) {
        auto* row = item(window->contentItem(), rows[i].first);
        auto* toggle = item(window->contentItem(), rows[i].second);
        check(row && toggle && row->isVisible() && toggle->isVisible(), rows[i].first + u": shown under 字母直达"_s);
        if (!row || !toggle)
            continue;
        const QPointF start = toggle->mapToItem(row, QPointF());
        check(start.x() > 0 && start.x() + toggle->width() <= row->width() + 1 && start.y() >= 0
                && start.y() + toggle->height() <= row->height() + 1,
            rows[i].first + u": the switch sits inside its row"_s);
        QMetaObject::invokeMethod(toggle, "toggled", Q_ARG(bool, true));
        settle(window);
        auto expected = std::array {false, false, false};
        expected[i] = true;
        check(saved() == expected && toggle->property("checked").toBool(), rows[i].first + u": on is saved, alone"_s);
        check(delayRow && delayInput && delayRow->isVisible() && delayInput->isVisible(),
            rows[i].first + u": enabling this switch reveals the shared delay"_s);
        if (i == 0 && delayInput) {
            delayInput->setProperty("text", u"1000"_s);
            check(QMetaObject::invokeMethod(delayInput, "editingFinished"), u"the delay input accepts editing"_s);
            Settings settings;
            settings.load();
            check(settings.letterJumpOnOpenDelayMs == 1000 && editor->property("letterJumpOnOpenDelayMs").toInt() == 1000,
                u"1000 milliseconds from the shared input reaches the editor and saved settings"_s);
            editor->setLetterJumpOnOpenDelayMs(120);
            check(delayInput->property("text").toString() == u"120", u"editing restores the delay input binding"_s);
            editor->setLetterJumpOnOpenDelayMs(1000);
        }
        if (i == 1)
            check(window->grabWindow().save(output.filePath(u"letter-jump-open-settings.png"_s)), u"capture the rows"_s);
        QMetaObject::invokeMethod(toggle, "toggled", Q_ARG(bool, false));
        settle(window);
        check(saved() == std::array {false, false, false} && !toggle->property("checked").toBool(), rows[i].first + u": off again"_s);
        check(delayRow && !delayRow->isVisible(), u"the shared delay hides when all three opening switches are off"_s);
    }
    auto* bar = item(window->contentItem(), rows[2].first);
    const QString withTap = bar ? bar->property("description").toString() : QString();
    editor->setDoubleCtrl(false);
    settle(window);
    const QString withoutTap = bar ? bar->property("description").toString() : QString();
    check(withTap.contains(u"Ctrl"_s) && withoutTap != withTap, u"the dialog bar's row says when the double tap is off"_s);
    editor->setDoubleCtrl(true);
    if (auto* toggle = item(window->contentItem(), rows[0].second))
        QMetaObject::invokeMethod(toggle, "toggled", Q_ARG(bool, true));
    settle(window);
    check(delayRow && delayRow->isVisible(), u"the shared delay shows with an opening switch enabled"_s);
    editor->setLetterJump(false);
    settle(window);
    check(delayRow && !delayRow->isVisible(), u"字母直达 off hides the delay even with an opening switch enabled"_s);
    if (auto* toggle = item(window->contentItem(), rows[0].second))
        QMetaObject::invokeMethod(toggle, "toggled", Q_ARG(bool, false));
    editor->setLetterJumpOnOpenDelayMs(0);
    check(!window->isActive(), u"the probe leaves the desktop's focus alone"_s);
    QFile report(output.filePath(u"letter-jump-open-settings.json"_s));
    if (!report.open(QIODevice::WriteOnly)) return false;
    report.write(QJsonDocument(QJsonObject {{u"passed"_s, check.passed}, {u"checks"_s, check.rows}}).toJson());
    return check.passed;
}

bool checkLiveRefresh(QQmlEngine* engine, const QDir& output)
{
    Checks check;
    QTemporaryDir profile;
    if (!profile.isValid()) return false;
    IndexService::Options options;
    options.content.enabled = false;
    options.volumeAccess = std::make_shared<ntfs::NoVolumeAccess>();
    options.selectedDrives = std::vector<std::wstring> {}; // no disk of this computer is read
    options.rescanOnStartup = false;
    IndexService index(profile.filePath(u"index"_s), options);
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    SearchEngine search(&index, &apps, &places);
    History history(profile.filePath(u"history.tsv"_s));
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.results()->setThumbnails(false); // synthetic index paths have no image files on disk
    launcher.setContentOptions(false, {}, {}, false, false);
    ClipStore store(profile.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) return false;
    ClipboardWatcher watcher({.record = false}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(profile.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> root(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"placement"_s, QVariant::fromValue(&placement)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    check(window != nullptr, u"production search window loads: "_s + component.errorString());
    if (!window) return false;
    window->create();
    frame.setWindow(window);
    launcher.setWindow(window);
    showOffscreen(window);
    auto* field = item(window->contentItem(), u"searchField"_s);
    check(field != nullptr, u"the search box exists"_s);
    if (!field) return false;

    const auto waitFor = [&](const auto& ready, int ms) {
        QElapsedTimer timer;
        timer.start();
        while (!ready() && timer.elapsed() < ms)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        return ready();
    };
    const auto wait = [&](int ms) { waitFor([] { return false; }, ms); };
    const auto listed = [&] { return !launcher.searching() && !launcher.stale(); };

    launcher.setScope(Launcher::Files);
    launcher.handleShown(); // the window is up: the half-second watch runs
    index.start();
    check(waitFor([&] { return index.state() == IndexService::State::Ready; }, 30000), u"the index is ready"_s);
    EntryId folder = kNoEntry;
    const auto addFile = [&](const char* name) {
        const auto files = index.index();
        const auto lock = files->writeLock();
        if (folder == kNoEntry)
            folder = files->addRoot("Q:");
        files->add(folder, name, 0);
    };
    addFile("liveref-a.txt");
    addFile("liveref-b.txt");
    launcher.setQuery(u"liveref"_s);
    check(waitFor([&] { return listed() && launcher.results()->count() == 2; }, 10000), u"two files are listed"_s);

    // 1. Off (turned off by the user: the window is on as it comes, from
    // Settings, which this launcher is not given): a file added while the
    // window is open is not there until it is opened again (or the words change).
    launcher.setLiveRefresh(false);
    check(!launcher.liveRefresh(), u"it can be turned off"_s);
    addFile("liveref.txt");
    wait(3500); // the half-second watch and the once-a-second limit, with room to spare
    check(launcher.results()->count() == 2, u"off: the list stays as it was found"_s);

    // 2. On: the list searches again by itself, the chosen row stays chosen.
    key(field, Qt::Key_Down);
    settle(window);
    check(launcher.currentRow() == 1, u"the keyboard moves to the second row"_s);
    const QString chosen = launcher.results()->pathAt(launcher.currentRow());
    launcher.setLiveRefresh(true);
    addFile("liveref-d.txt");
    const bool refreshed = waitFor([&] { return listed() && launcher.results()->count() == 4; }, 8000);
    check(refreshed, u"on: files added while the window is open are listed by themselves (%1 rows)"_s.arg(launcher.results()->count()));
    // At once, within the 800 ms a row that changed is held back for (the
    // settling below takes longer): the row under the pointer a moment ago is
    // another file now, so a click on it does nothing and says so. The file
    // does not exist: were it opened, it would only be "not found".
    const int movedRow = launcher.results()->indexOf(chosen);
    launcher.clickRow(movedRow);
    check(launcher.statusText() == QCoreApplication::translate("ws::Launcher", "这一行刚刚变了，看清楚再点一次"),
        u"a click on a row that has just changed is held back (the footer says: %1)"_s.arg(launcher.statusText()));
    settle(window); // the keyboard's move reaches the list
    const int now = launcher.currentRow();
    const QString after = launcher.results()->pathAt(now);
    check(now >= 0 && after == chosen, u"the chosen row is the same file after the refresh (was %1, now %2 at row %3)"_s.arg(chosen, after).arg(now));
    check(launcher.results()->indexOf(chosen) != 1, u"the file did move to another row, so keeping it chosen means something"_s);
    check(window->grabWindow().save(output.filePath(u"live-refresh.png"_s)), u"capture the refreshed list"_s);

    // 3. A file renamed or removed goes the same way (the index takes both as writes).
    {
        const auto files = index.index();
        const auto lock = files->writeLock();
        files->remove(files->findChild(folder, "liveref-d.txt"));
    }
    check(waitFor([&] { return listed() && launcher.results()->count() == 3; }, 8000), u"a file removed is gone from the list"_s);

    // 4. Nothing typed, 最近修改: the files written last, listed as they are
    // written (feedback 2026-12-13: a txt saved on the desktop did not come up
    // until the window was opened again).
    FileTime clock = static_cast<FileTime>(QDateTime::currentSecsSinceEpoch()) - 1000;
    const auto written = [&](const char* name) {
        const auto files = index.index();
        const auto lock = files->writeLock();
        files->setModified(files->findChild(folder, name), clock += 10);
    };
    const auto top = [&] { return launcher.results()->pathAt(0); };
    const auto topIs = [&](const char* name) { return listed() && top().endsWith(QLatin1String(name)); };
    const auto selected = [&] { return launcher.results()->pathAt(launcher.currentRow()); };
    const auto comesToTop = [&](const char* name, const QString& what) {
        const bool ok = waitFor([&] { return topIs(name); }, 10000);
        check(ok, u"%1 (top: %2)"_s.arg(what, top()));
    };
    written("liveref.txt");
    written("liveref-a.txt");
    written("liveref-b.txt");
    launcher.setStartList(Launcher::RecentlyModified);
    launcher.setQuery({});
    comesToTop("liveref-b.txt", u"最近修改: the newest file is on top"_s);
    settle(window);
    written("liveref-a.txt");
    comesToTop("liveref-a.txt", u"nothing typed: a file written comes to the top by itself"_s);
    // No row chosen: the newest is the selected one, as watched; Enter does not
    // open what came under it a moment ago.
    launcher.trigger(launcher.currentRow(), Launcher::Open);
    check(launcher.statusText() == QCoreApplication::translate("ws::Launcher", "这一行刚刚变了，看清楚再按一次"),
        u"Enter on a row that has just changed is held back (the footer says: %1)"_s.arg(launcher.statusText()));
    settle(window);
    check(launcher.currentRow() == 0, u"no row chosen: the newest stays selected (row %1)"_s.arg(launcher.currentRow()));
    // A row the user went to is followed (gone to after a moment: onto a row
    // that had just changed, it would not count as chosen).
    wait(1000);
    key(field, Qt::Key_Down);
    settle(window);
    const QString mine = selected();
    written("liveref.txt");
    comesToTop("liveref.txt", u"a second write comes up too"_s);
    settle(window);
    check(selected() == mine, u"a chosen row stays chosen (was %1, now %2)"_s.arg(mine, selected()));
    // A menu open on a row: the rows stay until it is shut.
    QMetaObject::invokeMethod(window, "openContextMenu", Q_ARG(QVariant, 0), Q_ARG(QVariant, QVariant()));
    check(waitFor([&] { return window->property("menuOpen").toBool(); }, 3000), u"a row's menu opens"_s);
    written("liveref-b.txt");
    wait(3000);
    check(top().endsWith(u"liveref.txt"_s) && window->property("menuOpen").toBool(),
        u"a menu open: the rows stay, the menu with them (top %1, open %2)"_s.arg(top()).arg(window->property("menuOpen").toBool()));
    check(QMetaObject::invokeMethod(window, "closeContextMenu", Q_ARG(QVariant, false)), u"the menu is shut"_s);
    comesToTop("liveref-b.txt", u"the menu shut: what changed meanwhile is listed"_s);

    // A kind of file chosen, nothing typed: that kind's files, not the start
    // list (最近打开 here): sorted as chosen, and refreshed.
    launcher.setStartList(Launcher::RecentlyOpened);
    launcher.setFileTypes({{u"文本"_s, {u"txt"_s}, u"text"_s, u"txt"_s}});
    launcher.chooseFileType(0);
    launcher.setSort(Launcher::NewestFirst);
    comesToTop("liveref-b.txt", u"a kind chosen: the newest first"_s);
    written("liveref-a.txt");
    comesToTop("liveref-a.txt", u"a kind chosen, nothing typed: a file written comes to the top"_s);
    written("liveref-b.txt");
    comesToTop("liveref-b.txt", u"a kind chosen: and again"_s);
    launcher.setSort(Launcher::ByName);
    comesToTop("liveref-a.txt", u"a kind chosen, nothing typed: sorted by name when chosen so"_s);
    launcher.setSort(Launcher::BestMatch);
    launcher.chooseFileType(-1);
    settle(window);

    // 5. The panel lists every file with nothing typed, the newest first.
    launcher.setPanel(true);
    comesToTop("liveref-b.txt", u"the panel lists the files"_s);
    settle(window);
    written("liveref-a.txt");
    comesToTop("liveref-a.txt", u"panel: a file written comes to the top by itself"_s);
    // By a column, the chosen file is followed as rows come in above it.
    launcher.sortBy(1); // by name
    check(waitFor([&] { return topIs("liveref-a.txt") && launcher.results()->count() == 3; }, 8000), u"panel: by name"_s);
    settle(window);
    auto* panelView = window->property("view").value<QObject*>();
    check(panelView != nullptr, u"the panel's list is there"_s);
    if (!panelView) return false;
    panelView->setProperty("currentIndex", 1);
    launcher.chooseRow(1);
    settle(window);
    const QString panelRow = selected();
    addFile("liveref-0.txt");
    comesToTop("liveref-0.txt", u"panel by name: the new file is listed"_s);
    settle(window);
    check(selected() == panelRow, u"panel by name: the chosen file stays selected (was %1, now %2)"_s.arg(panelRow, selected()));
    launcher.setPanel(false);
    settle(window);

    // 6. 全部 with contents searched. A quick scan (an index) runs again with
    // the names; after a slow one a change lists the names alone: on a real disk
    // a scan runs for as long as the disk takes, the names waiting behind it.
    int scans = 0;
    QObject::connect(&search, &SearchEngine::contentProgress, &launcher,
        [&](quint64, int, int, bool finished) { scans += finished ? 1 : 0; });
    launcher.setContentOptions(true, {u"txt"_s}, {}, false, false);
    launcher.setScope(Launcher::All);
    launcher.setQuery(u"liveref"_s);
    check(waitFor([&] { return listed() && scans >= 1; }, 10000), u"contents are searched after the names"_s);
    const auto listedName = [&](const char* name) {
        addFile(name);
        const QString path = u"Q:\\"_s + QLatin1String(name);
        const bool ok = waitFor([&] { return listed() && launcher.results()->indexOf(path) >= 0; }, 10000);
        wait(1500);
        return ok;
    };
    wait(1500);
    launcher.setContentRescanLimit(std::chrono::seconds(30));
    int scanned = scans;
    check(listedName("liveref-f.txt"), u"contents on: the new name is listed"_s);
    check(scans > scanned, u"a quick scan runs again as files change (%1 scans, was %2)"_s.arg(scans).arg(scanned));
    launcher.setContentRescanLimit(std::chrono::milliseconds(0));
    scanned = scans;
    check(listedName("liveref-g.txt"), u"after a slow scan: the new name is listed"_s);
    check(scans == scanned, u"after a slow scan: a change does not read every file again (%1 scans, was %2)"_s.arg(scans).arg(scanned));

    // 7. Not with the window shut: nothing is searched for nobody.
    const int shown = launcher.results()->count();
    launcher.handleHidden();
    window->hide();
    addFile("liveref-e.txt");
    wait(3500);
    check(launcher.results()->count() == shown, u"shut: the list is left alone"_s);

    QFile report(output.filePath(u"live-refresh.json"_s));
    if (!report.open(QIODevice::WriteOnly)) return false;
    report.write(QJsonDocument(QJsonObject {{u"passed"_s, check.passed}, {u"checks"_s, check.rows}}).toJson());
    return check.passed;
}

namespace {
double cpuSeconds(const FILETIME& kernel, const FILETIME& user)
{
    const auto ticks = [](const FILETIME& t) { return static_cast<double>((static_cast<quint64>(t.dwHighDateTime) << 32) | t.dwLowDateTime); };
    return (ticks(kernel) + ticks(user)) / 1e7;
}

double processCpuSeconds()
{
    FILETIME created, exited, kernel, user;
    ::GetProcessTimes(::GetCurrentProcess(), &created, &exited, &kernel, &user);
    return cpuSeconds(kernel, user);
}
} // namespace

bool checkLiveRefreshStress(QQmlEngine* engine, const QDir& output)
{
    Checks check;
    QTemporaryDir profile;
    if (!profile.isValid()) return false;
    IndexService::Options options;
    options.content.enabled = false;
    options.volumeAccess = std::make_shared<ntfs::NoVolumeAccess>();
    options.selectedDrives = std::vector<std::wstring> {};
    options.rescanOnStartup = false;
    IndexService index(profile.filePath(u"index"_s), options);
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    SearchEngine search(&index, &apps, &places);
    History history(profile.filePath(u"history.tsv"_s));
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.results()->setThumbnails(false);
    launcher.setContentOptions(false, {}, {}, false, false);
    ClipStore store(profile.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) return false;
    ClipboardWatcher watcher({.record = false}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(profile.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> root(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"placement"_s, QVariant::fromValue(&placement)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    if (!window) return false;
    window->create();
    frame.setWindow(window);
    launcher.setWindow(window);
    showOffscreen(window);

    const auto waitFor = [&](const auto& ready, int ms) {
        QElapsedTimer timer;
        timer.start();
        while (!ready() && timer.elapsed() < ms)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        return ready();
    };
    launcher.setScope(Launcher::Files);
    launcher.handleShown();
    index.start();
    check(waitFor([&] { return index.state() == IndexService::State::Ready; }, 30000), u"the index is ready"_s);

    // As many files as a real index holds, not a handful: a search over them
    // is what each refresh costs.
    constexpr int kFolders = 1000;
    constexpr int kPerFolder = 1000;
    const FileTime now = static_cast<FileTime>(QDateTime::currentSecsSinceEpoch());
    EntryId folder = kNoEntry;
    {
        const auto files = index.index();
        const auto lock = files->writeLock();
        folder = files->addRoot("Q:");
        for (int d = 0; d < kFolders; ++d) {
            const EntryId dir = files->add(folder, "dir" + std::to_string(d), EntryFlag::Directory);
            for (int f = 0; f < kPerFolder; ++f)
                files->setModified(files->add(dir, "file-" + std::to_string(f) + ".dat", 0), now - 2'000'000 + d * kPerFolder + f);
        }
        for (int i = 0; i < 5; ++i)
            files->setModified(files->add(folder, "liveref-seed-" + std::to_string(i) + ".txt", 0), now - 100 + i);
    }
    launcher.setQuery(u"liveref"_s);
    check(waitFor([&] { return !launcher.searching() && !launcher.stale() && launcher.results()->count() == 5; }, 20000),
        u"five files are listed among %1"_s.arg(kFolders * kPerFolder));

    struct Phase {
        int searches = 0;
        int bursts = 0;
        double wall = 0;
        double appCpu = 0;
        qint64 stallMs = 0;
        int rows = 0;
    };
    FileTime written = 0;
    // A writer that takes the lock a hundred times a second for twenty files
    // each, a fifth of the bursts adding one the words match: a busy disk (the
    // computer that told the index of changes hundreds of times a second).
    const auto run = [&](bool on, int seconds) {
        Phase phase;
        launcher.setLiveRefresh(on);
        int searches = 0;
        const QMetaObject::Connection shown = QObject::connect(&launcher, &Launcher::namesShown, &launcher, [&] { ++searches; });
        qint64 stall = 0;
        QElapsedTimer gap;
        gap.start();
        QTimer tick;
        tick.setInterval(10);
        QObject::connect(&tick, &QTimer::timeout, &tick, [&] { stall = std::max(stall, gap.restart()); });
        std::atomic<bool> stop {false};
        std::atomic<int> bursts {0};
        std::atomic<double> writerCpu {0};
        const auto files = index.index();
        std::thread writer([&] {
            while (!stop.load()) {
                {
                    const auto lock = files->writeLock();
                    for (int i = 0; i < 20; ++i)
                        files->setModified(files->add(folder, "other-" + std::to_string(written++) + ".dat", 0), now + written);
                    if (bursts.load() % 5 == 0)
                        files->setModified(files->add(folder, "liveref-s" + std::to_string(written++) + ".txt", 0), now + written);
                }
                ++bursts;
                ::Sleep(10);
            }
            FILETIME created, exited, kernel, user;
            ::GetThreadTimes(::GetCurrentThread(), &created, &exited, &kernel, &user);
            writerCpu = cpuSeconds(kernel, user);
        });
        QElapsedTimer wall;
        wall.start();
        const double before = processCpuSeconds();
        tick.start();
        gap.restart();
        QEventLoop loop;
        QTimer::singleShot(seconds * 1000, &loop, &QEventLoop::quit);
        loop.exec();
        tick.stop();
        phase.wall = wall.elapsed() / 1000.0;
        stop = true;
        writer.join();
        phase.appCpu = processCpuSeconds() - before - writerCpu.load();
        QObject::disconnect(shown);
        phase.searches = searches;
        phase.bursts = bursts.load();
        phase.stallMs = stall;
        phase.rows = launcher.results()->count();
        return phase;
    };
    const auto line = [](const QString& name, const Phase& p) {
        return QStringLiteral("%1: %2 bursts, %3 searches in %4 s, app CPU %5 s (%6 % of a core), longest wait %7 ms, %8 rows")
            .arg(name).arg(p.bursts).arg(p.searches).arg(p.wall, 0, 'f', 1).arg(p.appCpu, 0, 'f', 2)
            .arg(p.appCpu / p.wall * 100, 0, 'f', 1).arg(p.stallMs).arg(p.rows);
    };
    QJsonArray lines;
    // One list, off and on: what it costs to keep it fresh.
    const auto measure = [&](const QString& name, int warmUp, int seconds) {
        run(false, warmUp);
        const Phase off = run(false, seconds);
        const Phase on = run(true, seconds);
        for (const QString& text : {line(name + u" off"_s, off), line(name + u" on"_s, on)}) {
            note(text);
            lines.append(text);
        }
        check(off.searches == 0, u"%1, off: the writer's files do not touch the list (%2 searches)"_s.arg(name).arg(off.searches));
        check(on.bursts >= 100 && on.searches >= 3 && on.searches <= on.wall + 3,
            u"%1, on: searched again by itself, at most once a second (%2 searches in %3 s)"_s.arg(name).arg(on.searches).arg(on.wall, 0, 'f', 1));
        check(on.appCpu - off.appCpu < 0.15 * on.wall,
            u"%1, on: the cost is under 15 % of a core over off (%2 s against %3 s)"_s.arg(name).arg(on.appCpu, 0, 'f', 2).arg(off.appCpu, 0, 'f', 2));
        check(on.stallMs < 250, u"%1, on: the window never waits more than 250 ms (%2 ms; off %3 ms)"_s.arg(name).arg(on.stallMs).arg(off.stallMs));
        return on;
    };
    const auto settled = [&] {
        check(waitFor([&] { return !launcher.searching() && !launcher.stale(); }, 20000), u"the list is shown"_s);
    };
    launcher.setLiveRefresh(false);
    // Words typed. The first list is warmed up longer: the index just loaded,
    // the first searches and the window's first frames cost more than any later second.
    const Phase words = measure(u"words"_s, 3, 8);
    check(words.rows > 5, u"on: the matching files the writer made are listed (%1 rows)"_s.arg(words.rows));
    // Nothing typed: the newest files, and the panel's list of all of them.
    launcher.setLiveRefresh(false);
    launcher.setStartList(Launcher::RecentlyModified);
    launcher.setQuery({});
    settled();
    measure(u"newest files"_s, 1, 8);
    launcher.setLiveRefresh(false);
    launcher.setPanel(true);
    settled();
    measure(u"panel"_s, 1, 8);
    QFile report(output.filePath(u"live-refresh-stress.json"_s));
    if (!report.open(QIODevice::WriteOnly)) return false;
    report.write(QJsonDocument(QJsonObject {{u"passed"_s, check.passed}, {u"checks"_s, check.rows}, {u"lists"_s, lines}}).toJson());
    return check.passed;
}
}

#pragma optimize("", on)
