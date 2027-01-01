// --preview-settings: the settings window's pages.
#include "Preview.h"
#include "PreviewParts.h"
#include "UiLanguage.h"
#include "FileDropTarget.h"
#include "WebFavorites.h"
#include "NavigationProbe.h"
#include "ForegroundUseProbe.h"
#include "IdleOpenProbe.h"
#include "platform/AllocationTrace.h"
#include "platform/IniStore.h"
#include "platform/MemoryCensus.h"
#include "UiFont.h"
#include "HealthMonitor.h"
#include "ContentPaneProbe.h"
#include "Backup.h"
#include "BackupFiles.h"
#include "BackupSecrets.h"
#include "AiSettings.h"
#include "App.h"
#include "Clipboard.h"
#include "ClipboardDisplay.h"
#include "DisplayRows.h"
#include "DiagnosticLog.h"
#include "DialogBar.h"
#include "platform/DialogJump.h"
#include "SearchEngine.h"
#include "AppCatalog.h"
#include "UserAppsSettings.h"
#include "IndexService.h"
#include "Launcher.h"
#include "Placement.h"
#include "SystemCatalog.h"
#include "platform/WindowSearch.h"
#include "CommandLine.h"
#include "FileIconProvider.h"
#include "PluginSettings.h"
#include "ResultModel.h"
#include "Settings.h"
#include "SettingsCommand.h"
#include "SettingsEditor.h"
#include "SettingsSearch.h"
#include "SettingsSyncFiles.h"
#include "StyleHook.h"
#include "SystemTheme.h"
#include "Updater.h"
#include "WindowAvoidance.h"
#include "WindowFrame.h"
#include "FolderMenu.h"
#include "Secrets.h"
#include "platform/SiteIcons.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/Shell.h"
#include "platform/WindowEffects.h"
#include "platform/OcrFiles.h"
#include "platform/OcrPackage.h"
#include "CliSetup.h"
#include "FavoritesSettings.h"

#include <QAccessible>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QClipboard>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJSValue>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QLibraryInfo>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlIncubationController>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTimer>
#include <QTranslator>
#include <QUuid>

#include <windows.h>
#include <dbt.h>
#include <winioctl.h>
#include <ncrypt.h>
#include <ole2.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <exdisp.h>
#include <uiautomation.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>

// Half the time this file takes to compile went into optimizing it, after every edit. On again at the
// end, where the templates it shares with the rest of the program are made.
#pragma optimize("", off)

using namespace Qt::StringLiterals;

namespace ws::preview {

namespace {

Microsoft::WRL::ComPtr<IDataObject> draggedLink(const QString& url, const QString& title);

// ---- --preview-settings -----------------------------------------------------------------

// A share's status as the app would report it (SettingsEditor::setShareStatuses).
ShareIndexer::Status shareStatus(const QString& path, ShareIndexer::State state, share::Problem problem, std::size_t items)
{
    ShareIndexer::Status status;
    status.path = path.toStdWString();
    status.state = state;
    status.problem = problem;
    status.items = items;
    status.lastVerified = state == ShareIndexer::State::Online ? static_cast<FileTime>(QDateTime::currentSecsSinceEpoch() - 1800) : 0;
    status.watching = state == ShareIndexer::State::Online;
    return status;
}

// A row or section of a page of SettingsWindow.qml, by its name in that page's
// parts (SettingsWindow.part): the page is made if it is not yet. `page`: its
// index (window->property("scopePage")) or its id ("scope").
QObject* partOf(QQuickWindow* window, const QVariant& page, const char* name)
{
    QVariant found;
    QMetaObject::invokeMethod(window, "part", Q_RETURN_ARG(QVariant, found), Q_ARG(QVariant, page),
        Q_ARG(QVariant, QVariant(QString::fromLatin1(name))));
    QObject* object = found.metaType() == QMetaType::fromType<QJSValue>() ? found.value<QJSValue>().toQObject() : found.value<QObject*>();
    if (!object)
        qWarning("preview: no part '%s' on settings page %s", name, qUtf8Printable(page.toString()));
    return object;
}

// A choice (ScopeTabs) wider than the SettingRow that holds it is cut off at the card's edge: the words of
// a language are longer than the room (Russian's, most). One warning for each one shown; how many there are.
int choicesPastTheirRows(QQuickItem* root, const QString& where)
{
    int count = 0;
    const std::function<void(QQuickItem*, QQuickItem*)> walk = [&](QQuickItem* item, QQuickItem* row) {
        if (!item->isVisible())
            return;
        const QString name = QString::fromLatin1(item->metaObject()->className()).section(u'_', 0, 0);
        if (name == u"SettingRow")
            row = item;
        if (row && name == u"ScopeTabs" && item->width() > 0) {
            const auto rightEdge = [](QQuickItem* of) { return of->mapRectToScene(QRectF(0, 0, of->width(), of->height())).right(); };
            if (const qreal over = rightEdge(item) - rightEdge(row); over > 0.5) {
                qWarning("preview: %s: a choice runs %.0f px past the right edge of its row", qUtf8Printable(where), over);
                ++count;
            }
        }
        for (QQuickItem* child : item->childItems())
            walk(child, row);
    };
    walk(root, nullptr);
    return count;
}

// The chip or line a style draws for a choice (ScopeTabs) belongs under its words: it stayed where they had
// been while the page was being made (GitHub #750). One warning for each choice shown where they differ.
void choicesOffTheirWords(QQuickItem* root, const QString& where)
{
    const auto isA = [](const QQuickItem* item, QLatin1StringView type) {
        return QString::fromLatin1(item->metaObject()->className()).section(u'_', 0, 0) == type;
    };
    // The left and width of every tab and of every segment drawn, in order, from the choice's own left.
    const auto placesIn = [](QQuickItem* tabs, QList<std::pair<qreal, qreal>>& words, QList<std::pair<qreal, qreal>>& drawn) {
        const std::function<void(QQuickItem*)> walk = [&](QQuickItem* item) {
            if (!item->isVisible())
                return;
            if (item->metaObject()->indexOfProperty("labelWidth") >= 0)
                words.emplaceBack(item->mapToItem(tabs, QPointF()).x(), item->width());
            if (qobject_cast<StyleHook*>(item)) {
                const QVariant value = item->property("segments");
                for (const QVariant& one : (value.canConvert<QJSValue>() ? value.value<QJSValue>().toVariant() : value).toList()) {
                    const QVariantMap segment = one.toMap();
                    drawn.emplaceBack(item->mapToItem(tabs, QPointF(segment.value(u"x"_s).toReal(), 0)).x(), segment.value(u"width"_s).toReal());
                }
            }
            for (QQuickItem* child : item->childItems())
                walk(child);
        };
        walk(tabs);
    };
    const std::function<void(QQuickItem*)> walk = [&](QQuickItem* item) {
        if (!item->isVisible())
            return;
        if (isA(item, "ScopeTabs"_L1) && !item->property("multiSelect").toBool()) {
            QList<std::pair<qreal, qreal>> words;
            QList<std::pair<qreal, qreal>> drawn;
            placesIn(item, words, drawn);
            const bool same = std::ranges::equal(words, drawn, [](const auto& a, const auto& b) {
                return std::abs(a.first - b.first) < 0.5 && std::abs(a.second - b.second) < 0.5;
            });
            if (!same)
                qWarning("preview: %s: the chip of a choice is at %.1f, its words at %.1f", qUtf8Printable(where),
                    drawn.isEmpty() ? -1.0 : drawn.first().first, words.isEmpty() ? -1.0 : words.first().first);
            return;
        }
        for (QQuickItem* child : item->childItems())
            walk(child);
    };
    walk(root);
}

// Exercise the real add/edit actions and form on the preview's temporary
// profile. In particular, a whole-page screenshot cannot detect a form
// appended below the viewport, or a Loader whose contents failed to appear.
bool previewWebForms(QQuickWindow* window, SettingsEditor* editor, const QDir& out, bool tree)
{
    QMetaObject::invokeMethod(window, "showWebPage");
    settle(window);
    QObject* add = visualNamed(window->contentItem(), u"webAddButton"_s);
    QObject* loader = named(window, "webDialog");
    QObject* pageFlick = named(window, "flick");
    if (!add || !loader || !pageFlick)
        return false;
    const auto check = [](bool condition, const char* message) {
        if (!condition)
            qWarning("web form: %s", message);
        return condition;
    };
    const auto click = [](QObject* button) {
        return button && QMetaObject::invokeMethod(button, "clicked");
    };
    const auto key = [&](int code, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QKeyEvent press(QEvent::KeyPress, code, modifiers);
        QCoreApplication::sendEvent(window, &press);
        QKeyEvent release(QEvent::KeyRelease, code, modifiers);
        QCoreApplication::sendEvent(window, &release);
        pump(20);
    };
    const auto form = [&] { return qobject_cast<QQuickItem*>(loader->property("item").value<QObject*>()); };
    const auto child = [&](const char* name) -> QQuickItem* {
        return form() ? form()->findChild<QQuickItem*>(QString::fromLatin1(name)) : nullptr;
    };
    const auto inside = [](QQuickItem* item, QQuickItem* ancestor) {
        for (; item; item = item->parentItem()) {
            if (item == ancestor)
                return true;
        }
        return false;
    };
    bool saved = true;
    const auto grab = [&](const QString& name) {
        settle(window);
        const QString file = out.filePath(name + u".png"_s);
        if (tree)
            writeTree(window, file + u".tree.txt"_s);
        saved = saveGrab(window, file) && saved;
    };
    const auto visibleIn = [](QQuickItem* item, QQuickItem* viewport) {
        if (!item || !viewport || !item->isVisible() || item->width() <= 0 || item->height() <= 0)
            return false;
        const QPointF top = item->mapToItem(viewport, QPointF());
        return QRectF(QPointF(), viewport->size()).contains(QRectF(top, item->size()));
    };
    const qsizetype before = editor->webShortcuts().size();
    click(add);
    settle(window);
    if (!check(form() && child("keywordField") && child("urlField") && child("webFormSave"), "add form did not load"))
        return false;
    check(visibleIn(child("webFormCard"), window->contentItem()), "card extends outside the window");
    check(visibleIn(child("keywordField"), child("webFormViewport")), "first field is outside the viewport");
    check(visibleIn(child("webFormSave"), window->contentItem()), "save button is outside the window");
    check(inside(window->activeFocusItem(), child("keywordField")), "keyword did not receive focus");
    const qreal listHeight = pageFlick->property("contentHeight").toReal();
    grab(u"web-add"_s);

    // Tab through a full cycle in each direction, without entering the
    // settings behind the overlay, and bring lower fields into view.
    for (int direction : {1, -1}) {
        for (int step = 0; step < 12; ++step) {
            key(direction > 0 ? Qt::Key_Tab : Qt::Key_Backtab, direction > 0 ? Qt::NoModifier : Qt::ShiftModifier);
            check(inside(window->activeFocusItem(), form()), "Tab left the modal");
        }
    }
    if (!check(child("webFormSvgInput"), "SVG input did not load"))
        return false;
    QMetaObject::invokeMethod(child("webFormSvgInput"), "takeFocus");
    settle(window);
    check(visibleIn(window->activeFocusItem(), child("webFormViewport")), "focused input was not scrolled into view");
    grab(u"web-scrolled"_s);
    click(child("webFormSave"));
    settle(window);
    check(form() && !form()->property("error").toString().isEmpty(), "empty form did not report validation error");
    check(visibleIn(child("webFormError"), window->contentItem()), "validation error is outside the window");
    check(editor->webShortcuts().size() == before, "invalid form changed settings");
    grab(u"web-error"_s);
    key(Qt::Key_Escape);
    check(!loader->property("active").toBool(), "Escape did not close the form");
    check(window->activeFocusItem() == add, "focus did not return to Add");

    // Reopening must create a fresh draft. Enter saves through the actual
    // TextInput, including a model reset when the shortcut is appended.
    click(add);
    settle(window);
    if (!check(child("keywordField") && child("urlField"), "reopened form is blank"))
        return false;
    check(form()->property("error").toString().isEmpty(), "old error survived reopening");
    child("keywordField")->setProperty("text", u"previewweb"_s);
    child("nameField")->setProperty("text", u"表单验证"_s);
    child("urlField")->setProperty("text", u"https://example.com/search?q=%s"_s);
    QMetaObject::invokeMethod(child("urlField"), "takeFocus");
    key(Qt::Key_Return);
    settle(window);
    check(!loader->property("active").toBool() && editor->webShortcuts().size() == before + 1, "Enter did not add the shortcut");

    QList<QQuickItem*> edits;
    std::function<void(QQuickItem*)> collectEdits = [&](QQuickItem* item) {
        if (item->objectName() == u"webEditButton")
            edits.append(item);
        for (auto* child : item->childItems())
            collectEdits(child);
    };
    collectEdits(window->contentItem()); // Repeater delegates have visual, not QObject, parents
    if (!check(!edits.isEmpty(), "no edit button in the list"))
        return false;
    // The last row is below the initial viewport: its editor must still
    // appear in the center, without changing the page's scroll position.
    pageFlick->setProperty("contentY", std::max(0.0, pageFlick->property("contentHeight").toDouble() - pageFlick->property("height").toDouble()));
    const qreal scrollY = pageFlick->property("contentY").toReal();
    click(edits.constLast());
    settle(window);
    if (!check(child("urlField"), "edit form is blank"))
        return false;
    check(child("keywordField")->property("text").toString() == u"previewweb", "edit did not load the selected shortcut");
    check(inside(window->activeFocusItem(), child("urlField")), "edit URL did not receive focus");
    check(visibleIn(child("webFormCard"), window->contentItem()), "edit card is off screen");
    check(pageFlick->property("contentY").toReal() == scrollY, "opening the edit form moved the list");
    grab(u"web-edit"_s);
    child("nameField")->setProperty("text", u"已修改"_s);
    click(child("webFormSave"));
    settle(window);
    check(!loader->property("active").toBool() && editor->webShortcuts().constLast().toMap().value(u"name"_s).toString() == u"已修改", "edit did not save");
    click(add);
    settle(window);
    click(child("webFormCancel"));
    settle(window);
    check(!loader->property("active").toBool() && editor->webShortcuts().size() == before + 1, "Cancel changed settings or left the form open");
    check(pageFlick->property("contentHeight").toReal() == listHeight + 58, "form changed the list layout");

    // An empty list must not collapse the dialog, and resizing must retain
    // the unsaved draft while keeping both its first field and actions usable.
    while (!editor->webShortcuts().isEmpty())
        editor->removeWebShortcut(0);
    click(add);
    settle(window);
    if (!check(child("keywordField"), "empty-list add form is blank"))
        return false;
    child("keywordField")->setProperty("text", u"draft"_s);
    const QSize initialSize = window->size();
    window->resize(760, 420);
    settle(window);
    check(child("keywordField")->property("text").toString() == u"draft", "resizing lost the draft");
    check(visibleIn(child("webFormCard"), window->contentItem()) && visibleIn(child("webFormSave"), window->contentItem()), "resized form is off screen");
    grab(u"web-add-empty-compact"_s);
    click(child("webFormCancel"));
    window->resize(initialSize);
    check(editor->webShortcuts().isEmpty(), "cancel saved the draft");
    say(u"web forms checked at %1x%2, DPR %3"_s.arg(window->width()).arg(window->height()).arg(window->devicePixelRatio()));
    return saved;
}

bool previewCommandIcons(QQuickWindow* window, SettingsEditor* editor, Favorites& favorites, QObject* section, const QDir& out)
{
    const auto check = [](bool condition, const char* message) {
        if (!condition)
            qWarning("command icons: %s", message);
        return condition;
    };
    const auto form = [&] { return visualNamed(qobject_cast<QQuickItem*>(section), u"favoriteForm"_s); };
    const auto load = [&](const QString& path) {
        QPointer<QObject> current = form();
        if (!current)
            return false;
        current->setProperty("iconRequest", editor->favorites()->loadCommandIcon(path));
        QElapsedTimer wait;
        wait.start();
        while (current && current->property("iconLoading").toBool() && wait.elapsed() < 5000)
            pump(10);
        return check(current && !current->property("iconLoading").toBool(), "icon worker did not finish");
    };
    QTemporaryDir pictures;
    const QString path = pictures.filePath(u"icon.svg"_s);
    QFile svg(path);
    if (!check(svg.open(QIODevice::WriteOnly), "cannot write the SVG fixture"))
        return false;
    svg.write("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'>"
              "<rect x='8' y='8' width='48' height='48' rx='10' fill='#1268b9'/>"
              "<path d='M22 17h20v30H22z' fill='white'/></svg>");
    svg.close();
    if (!load(path) || !check(form()->property("error").toString().isEmpty(), "valid SVG was rejected"))
        return false;
    const QString icon = form()->property("iconData").toString();
    check(!favoriteIconPng(icon).isEmpty(), "SVG was not normalized to a bounded PNG");
    check(favorites.items().size() == 4, "picking an icon saved the draft");
    QFile::remove(path); // the draft must already own the picture
    settle(window, 3);
    if (auto* flick = named(window, "flick"))
        flick->setProperty("contentY", std::max(0.0, flick->property("contentHeight").toDouble() - flick->property("height").toDouble()));
    settle(window, 3);
    auto* preview = form()->findChild<QQuickItem*>(u"favoriteIconPreview"_s);
    check(preview && preview->property("status").toInt() == 1 && preview->property("implicitWidth").toReal() > 0,
        "custom preview did not load after its original file was deleted");
    bool saved = saveGrab(window, out.filePath(u"command-custom-icon.png"_s));
    QMetaObject::invokeMethod(form(), "save");
    if (!check(favorites.items().size() == 5 && favorites.items().constLast().icon == icon, "form did not save the icon"))
        return false;
    const Favorite command = favorites.items().constLast();
    const auto exported = readFavoritesFile(writeFavoritesFile(favorites.items()));
    check(exported && exported->favorites.constLast().icon == icon, "export lost the custom icon");

    SearchResult row;
    row.path = command.path;
    row.app = AppKind::Tool;
    row.target = command.command;
    row.workingDirectory = command.workingDirectory;
    row.icon = command.icon;
    ResultModel results;
    results.assign({row}, {});
    check(results.data(results.index(0), ResultModel::IconRole).toString()
            == editor->favorites()->items().constLast().toMap().value(u"icon"_s).toString(),
        "search results and settings disagree on the command icon");

    const auto reopen = [&] {
        QMetaObject::invokeMethod(window, "showFavoritesPage", Q_ARG(QVariant, QVariant(command.path)));
        settle(window, 3);
        return check(form() && form()->property("iconData").toString() == icon, "editing did not restore the saved icon");
    };
    if (!reopen())
        return false;
    // A failed import preserves the previous custom picture and reports why.
    if (!load(pictures.filePath(u"missing.png"_s)))
        return false;
    check(!form()->property("error").toString().isEmpty() && form()->property("iconData").toString() == icon,
        "failed selection discarded the current icon or hid the error");
    auto* reset = form()->findChild<QObject*>(u"favoriteResetIcon"_s);
    if (!check(reset, "reset button is missing"))
        return false;
    QMetaObject::invokeMethod(reset, "clicked");
    check(form()->property("iconData").toString().isEmpty(), "reset did not select automatic extraction");
    QMetaObject::invokeMethod(form(), "finished");
    check(favorites.items().constLast().icon == icon, "cancelling reset changed the saved icon");
    if (!reopen())
        return false;
    reset = form()->findChild<QObject*>(u"favoriteResetIcon"_s);
    QMetaObject::invokeMethod(reset, "clicked");
    QMetaObject::invokeMethod(form(), "save");
    check(favorites.items().constLast().icon.isEmpty(), "saving reset kept the custom icon");
    favorites.remove(command.path);
    say(u"command icons: real form, asynchronous SVG load, source deletion, search model, export, reopen, cancel and reset checked"_s);
    return saved;
}

// ---- The pages ----------------------------------------------------------------------------
// The settings window makes a page when first needed (SettingsWindow.loadPage,
// PageSlot): with the window only the page on show; a way in from elsewhere only
// its own; the search those with the results in view (lookUp). The previews
// keep every page once made (pagesKept).

// The ids of SettingsWindow.pageSlots' PageSlots, in the order of the pages (the
// page's index in `pages` is its place here); the last, 运行状况's, is not counted.
constexpr const char* kSlotIds[] = {"generalSlot", "keysSlot", "appearanceSlot", "scopeSlot", "resultsSlot", "integrationSlot",
    "favoritesSlot", "clipboardSlot", "pluginsSlot", "aiSlot", "healthSlot"};

QList<int> madePages(QQuickWindow* window)
{
    QList<int> pages;
    for (int i = 0; i < kSettingsPages; ++i) {
        QObject* slot = named(window, kSlotIds[i]);
        if (slot && slot->property("item").value<QObject*>())
            pages.append(i);
    }
    return pages;
}

QString pagesText(const QList<int>& pages)
{
    QStringList list;
    for (int page : pages)
        list.append(QString::number(page));
    return u"["_s + list.join(u',') + u"]"_s;
}

// ---- --preview-settings --page-memory [--page-memory-trace <page>] ------------------------
// What each page of the settings window costs, one after another on a window
// that has only made its first: private memory committed and in use, this
// process's share of the graphics memory (in the PC's own memory on an
// integrated card), how many objects the page is and of which types. With
// --page-memory-trace <page> (a number, or "all"), who asked for the heap
// memory that page (or all of them) brought, by call stack (allocationTrace,
// started before the window is made: the numbers of such a run are not the
// app's). Written to page-memory.json.
bool previewPageMemory(QQuickWindow* window, const QStringList& args, const QDir& out)
{
    namespace trace = memory::allocationTrace;
    const auto mb = [](std::uint64_t bytes) { return std::round(static_cast<double>(bytes) / 1048576.0 * 10) / 10; };
    const QString traced = valueAfter(args, u"--page-memory-trace");
    const int pageCount = static_cast<int>(std::size(kSlotIds));
    QJsonArray rows;
    QJsonObject sitesOf;
    memory::Census last = memory::census(false);
    const auto sites = [&](const trace::Totals* before) {
        std::int64_t total = 0;
        QJsonArray list;
        const auto held = trace::sites(trace::held(), before, 4000, &total);
        list.append(QJsonObject {{u"total_mb"_s, mb(static_cast<std::uint64_t>(std::max<std::int64_t>(0, total)))},
            {u"untold_blocks"_s, trace::untold()}});
        for (const auto& site : held) {
            list.append(QJsonObject {{u"mb"_s, std::round(static_cast<double>(site.bytes) / 1048576.0 * 100) / 100},
                {u"blocks"_s, site.blocks}, {u"frames"_s, QJsonArray::fromStringList(site.frames)}});
        }
        return list;
    };
    const auto row = [&](const QString& stage, QObject* page) {
        const memory::Census now = memory::census(false);
        QJsonObject r {{u"stage"_s, stage}, {u"commit_mb"_s, mb(now.commit)}, {u"private_mb"_s, mb(now.privateWorkingSet)},
            {u"video_dedicated_mb"_s, mb(now.videoDedicated)}, {u"video_shared_mb"_s, mb(now.videoShared)},
            {u"commit_grew_mb"_s, std::round((static_cast<double>(now.commit) - static_cast<double>(last.commit)) / 104857.6) / 10},
            {u"video_grew_mb"_s, std::round((static_cast<double>(now.videoDedicated + now.videoShared)
                                                - static_cast<double>(last.videoDedicated + last.videoShared)) / 104857.6) / 10}};
        if (page) {
            const QList<QObject*> objects = page->findChildren<QObject*>();
            QHash<QString, int> classes;
            int items = 0;
            for (QObject* object : objects) {
                QString name = QString::fromLatin1(object->metaObject()->className());
                if (const qsizetype cut = name.indexOf(u"_QML"_s); cut > 0)
                    name.truncate(cut);
                ++classes[name];
                items += qobject_cast<QQuickItem*>(object) != nullptr;
            }
            QList<std::pair<int, QString>> most;
            for (auto it = classes.cbegin(); it != classes.cend(); ++it)
                most.append({it.value(), it.key()});
            std::ranges::sort(most, std::greater<>());
            QJsonObject top;
            for (const auto& [count, name] : most.first(std::min<qsizetype>(most.size(), 24)))
                top[name] = count;
            r[u"objects"_s] = objects.size();
            r[u"items"_s] = items;
            r[u"classes"_s] = top;
        }
        say(u"page memory: %1: commit %2 MB (%3), private %4 MB, video %5 + %6 MB%7"_s.arg(stage).arg(r[u"commit_mb"_s].toDouble())
                .arg(r[u"commit_grew_mb"_s].toDouble(), 0, 'f', 1, u'+').arg(r[u"private_mb"_s].toDouble())
                .arg(r[u"video_dedicated_mb"_s].toDouble()).arg(r[u"video_shared_mb"_s].toDouble())
                .arg(page ? u", %1 objects (%2 items)"_s.arg(r[u"objects"_s].toInt()).arg(r[u"items"_s].toInt()) : QString()));
        rows.append(r);
        last = now;
    };
    const auto pageOf = [&](int index) { return named(window, kSlotIds[index])->property("item").value<QObject*>(); };

    window->setProperty("pagesKept", pageCount + 1); // none put away until the end
    row(u"window, page 0"_s, pageOf(0));
    { // What the window is made of besides its pages: each part's objects, the largest first.
        QList<std::pair<int, QString>> parts;
        const auto count = [&parts](QObject* part) {
            QString name = QString::fromLatin1(part->metaObject()->className());
            if (const qsizetype cut = name.indexOf(u"_QML"_s); cut > 0)
                name.truncate(cut);
            if (!part->objectName().isEmpty())
                name += u" '"_s + part->objectName() + u'\'';
            parts.append({static_cast<int>(part->findChildren<QObject*>().size()) + 1, name});
        };
        for (QObject* child : window->children())
            count(child);
        for (QQuickItem* child : window->contentItem()->childItems())
            count(child);
        std::ranges::sort(parts, std::greater<>());
        QStringList text;
        for (const auto& [objects, name] : parts.first(std::min<qsizetype>(parts.size(), 16)))
            text.append(u"%1 %2"_s.arg(objects).arg(name));
        say(u"page memory: the window's %1 objects, by part: %2"_s.arg(window->findChildren<QObject*>().size()).arg(text.join(u"; "_s)));
    }
    const memory::Census atFirst = memory::census(true);
    const trace::Totals atWindow = traced.isEmpty() ? trace::Totals() : trace::held();
    if (traced == u"0" || traced == u"window")
        sitesOf[u"window"_s] = sites(nullptr);
    for (int page = 1; page < pageCount; ++page) {
        const trace::Totals before = traced == QString::number(page) ? trace::held() : trace::Totals();
        const int tabs = std::max(1, evaluateIn(window, u"pageTabs[%1]?.length ?? 1"_s.arg(page)).toInt());
        for (int tab = 0; tab < tabs; ++tab) {
            QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, page), Q_ARG(QVariant, tab));
            settle(window);
        }
        row(u"page %1 (%2)"_s.arg(page).arg(QLatin1StringView(kSlotIds[page])), pageOf(page));
        if (traced == QString::number(page))
            sitesOf[QString::number(page)] = sites(&before);
    }
    if (traced == u"all")
        sitesOf[u"all"_s] = sites(&atWindow);
    // Every page made: what they are made of. Each object counted once, by the
    // file that declares it (a component's own objects, not those of the
    // components it uses) and by its type; delegates and popups are reached
    // through the items as well, they are not QObject children of their page.
    QJsonObject madeOf;
    {
        QSet<QObject*> seen;
        QList<QObject*> open;
        for (int page = 0; page < pageCount; ++page) {
            if (QObject* made = pageOf(page))
                open.append(made);
        }
        QHash<QString, int> byFile;
        QHash<QString, int> byType;
        int items = 0;
        while (!open.isEmpty()) {
            QObject* object = open.takeLast();
            if (seen.contains(object))
                continue;
            seen.insert(object);
            QString type = QString::fromLatin1(object->metaObject()->className());
            if (const qsizetype cut = type.indexOf(u"_QML"_s); cut > 0)
                type.truncate(cut);
            ++byType[type];
            const QQmlContext* context = qmlContext(object);
            ++byFile[context ? context->baseUrl().fileName() : u"(none)"_s];
            open.append(object->children());
            if (const auto* item = qobject_cast<QQuickItem*>(object)) {
                ++items;
                for (QQuickItem* child : item->childItems())
                    open.append(child);
            }
        }
        const auto sorted = [](const QHash<QString, int>& counts) {
            QList<std::pair<int, QString>> most;
            for (auto it = counts.cbegin(); it != counts.cend(); ++it)
                most.append({it.value(), it.key()});
            std::ranges::sort(most, std::greater<>());
            QJsonArray list;
            for (const auto& [count, name] : most)
                list.append(QJsonObject {{u"name"_s, name}, {u"count"_s, count}});
            return list;
        };
        madeOf = QJsonObject {{u"objects"_s, seen.size()}, {u"items"_s, items}, {u"by_file"_s, sorted(byFile)}, {u"by_type"_s, sorted(byType)}};
        say(u"page memory: every page made: %1 objects (%2 items) in %3 types, declared in %4 files"_s.arg(seen.size()).arg(items)
                .arg(byType.size()).arg(byFile.size()));
    }
    // Left for half a minute (leftPages), all but the one on show go: what stays.
    window->setProperty("pagesKept", 3);
    window->setProperty("leftPagesMs", 50);
    QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, 0), Q_ARG(QVariant, 0));
    settle(window);
    pump(600);
    settle(window);
    row(u"left, back on page 0 (made %1)"_s.arg(pagesText(madePages(window))), nullptr);
    say(u"page memory: heap in use with the first page only: %1 MB in %2 blocks"_s.arg(mb(atFirst.heapBytes)).arg(atFirst.heapBlocks));
    if (!traced.isEmpty())
        sitesOf[u"kept"_s] = sites(&atWindow); // what the pages left behind when they went

    const memory::Census walked = memory::census(true);
    QJsonArray buckets;
    static constexpr const char* kNames[] = {"<=64 B", "<=256 B", "<=1 KB", "<=4 KB", "<=64 KB", "<=1 MB", ">1 MB"};
    for (std::size_t i = 0; i < walked.heap.size(); ++i) {
        buckets.append(QJsonObject {{u"size"_s, QLatin1StringView(kNames[i])}, {u"blocks"_s, static_cast<qint64>(walked.heap[i].count)},
            {u"mb"_s, mb(walked.heap[i].bytes)}});
    }
    QJsonArray large;
    for (std::size_t i = 0; i < std::min<std::size_t>(walked.large.size(), 60); ++i)
        large.append(u"%1%2"_s.arg(mb(walked.large[i].bytes)).arg(walked.large[i].heap ? u" heap"_s : walked.large[i].code ? u" code"_s : QString()));
    QFile file(out.filePath(u"page-memory.json"_s));
    const bool written = file.open(QIODevice::WriteOnly | QIODevice::Truncate)
        && file.write(QJsonDocument(QJsonObject {{u"scale"_s, window->devicePixelRatio()}, {u"traced"_s, traced}, {u"stages"_s, rows},
                                        {u"heap_mb"_s, mb(walked.heapBytes)}, {u"heap_committed_mb"_s, mb(walked.heapCommitted)}, {u"outside_heaps_mb"_s, mb(walked.privateOutsideHeaps)}, {u"first_heap_committed_mb"_s, mb(atFirst.heapCommitted)}, {u"first_outside_heaps_mb"_s, mb(atFirst.privateOutsideHeaps)}, {u"heap_blocks"_s, static_cast<qint64>(walked.heapBlocks)},
                                        {u"heap_by_size"_s, buckets}, {u"large_private_mb"_s, large}, {u"made_of"_s, madeOf}, {u"sites"_s, sitesOf}})
                          .toJson()) > 0;
    say(u"page memory: heap %1 MB in %2 blocks; %3"_s.arg(mb(walked.heapBytes)).arg(walked.heapBlocks)
            .arg(written ? u"written "_s + file.fileName() : u"NOT written"_s));
    return written;
}

// ---- --preview-settings --component-memory "FlatButton;ToggleSwitch;..." ----------------
// What one of a control costs: 200 of each made beside the settings window
// (not shown), the heap they hold by the allocation trace and how many
// objects each is, the dearest first; then they go. With every property at
// its default, so a button has no words and a row no controls: what the
// control is before anyone uses it, which is what a page pays for each.
// Written to component-memory.json.
bool previewComponentMemory(QQmlEngine* engine, QQuickWindow* window, const QStringList& args, const QDir& out)
{
    namespace trace = memory::allocationTrace;
    constexpr int kCount = 200;
    const auto heldBytes = [](const trace::Totals& totals) {
        trace::Sum sum;
        for (const auto& [stack, held] : totals) {
            sum.bytes += held.bytes;
            sum.blocks += held.blocks;
        }
        return sum;
    };
    const auto objectsOf = [](QObject* root) {
        QSet<QObject*> seen;
        QList<QObject*> open {root};
        while (!open.isEmpty()) {
            QObject* object = open.takeLast();
            if (seen.contains(object))
                continue;
            seen.insert(object);
            open.append(object->children());
            if (const auto* item = qobject_cast<QQuickItem*>(object)) {
                for (QQuickItem* child : item->childItems())
                    open.append(child);
            }
        }
        return seen.size();
    };
    struct Row {
        QString name;
        double bytes = 0;
        double blocks = 0;
        qsizetype objects = 0;
    };
    QList<Row> rows;
    bool ok = true;
    auto* holder = new QQuickItem(window->contentItem());
    holder->setVisible(false);
    holder->setSize(QSizeF(600, 400));
    QString wanted = valueAfter(args, u"--component-memory");
    if (QFile list(wanted); wanted.endsWith(u".txt") && list.open(QIODevice::ReadOnly)) // one a line, in a file: sources have ; and quotes
        wanted = QString::fromUtf8(list.readAll()).remove(u'\r');
    const QChar between = wanted.contains(u'\n') ? u'\n' : u';';
    for (const QString& name : wanted.split(between, Qt::SkipEmptyParts)) {
        // "qml:<source>": that source's root instead of a type of the module (what a
        // plain Item, a Text, one binding costs: the measure the controls are held against).
        QQmlComponent component(engine);
        if (name.startsWith(u"qml:"))
            component.setData("import QtQuick\nimport WinShun\n" + name.mid(4).toUtf8(), QUrl(u"qrc:/qt/qml/WinShun/qml/Measured.qml"_s));
        else
            component.loadFromModule(u"WinShun"_s, name);
        const auto make = [&]() -> QObject* {
            QObject* made = component.create(qmlContext(window));
            if (auto* item = qobject_cast<QQuickItem*>(made)) {
                item->setParentItem(holder);
                item->setParent(holder);
            }
            return made;
        };
        QObject* first = make(); // the type and what it brings, loaded once: not an instance's
        if (!first) {
            say(u"component memory: %1 could not be made: %2"_s.arg(name, component.errorString()));
            ok = false;
            continue;
        }
        pump(50);
        const qsizetype objects = objectsOf(first);
        delete first;
        pump(50);
        engine->collectGarbage();
        const trace::Sum before = heldBytes(trace::held());
        QList<QObject*> made;
        for (int i = 0; i < kCount; ++i)
            made.append(make());
        pump(100); // what they do once made (a Hook's part, a positioner's layout)
        const trace::Sum after = heldBytes(trace::held());
        rows.append({name, double(after.bytes - before.bytes) / kCount, double(after.blocks - before.blocks) / kCount, objects});
        qDeleteAll(made);
        pump(50);
        engine->collectGarbage();
    }
    delete holder;
    std::ranges::sort(rows, [](const Row& a, const Row& b) { return a.bytes > b.bytes; });
    QJsonArray list;
    for (const Row& row : rows) {
        say(u"component memory: %1: %2 KB in %3 blocks, %4 objects"_s.arg(row.name, -22).arg(row.bytes / 1024, 0, 'f', 1)
                .arg(row.blocks, 0, 'f', 0).arg(row.objects));
        list.append(QJsonObject {{u"name"_s, row.name}, {u"kb"_s, std::round(row.bytes / 102.4) / 10}, {u"blocks"_s, std::round(row.blocks)},
            {u"objects"_s, row.objects}});
    }
    QFile file(out.filePath(u"component-memory.json"_s));
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(QJsonDocument(list).toJson()) > 0 && ok;
}

// The settings search: a word typed, the page it narrows to pictured,
// then Enter (goToCurrent), which must land on the right page and tab.
bool checkSettingsSearch(QQuickWindow* window, QQuickItem* input, QObject* settingsSearch, const QStringList& args, int height,
    const QDir& out, bool pictures, bool& saved, int onlyPage = -1)
{
    struct Probe {
        QString word;
        int page;
        int tab;
    };
    // Words in the language the window is in (--english, --russian, --traditional): a word typed in another
    // one finds nothing. A probe of Chinese words only is left out in the others (no word).
    const QString language = previewLanguage(args);
    const bool chinese = language == u"zh";
    const bool traditional = language == u"zh_TW";
    const bool english = language == u"en";
    // The English keywords of 命令行 and 终端 keep the Chinese words, typed by those who read
    // Chinese with the window in English; the Russian ones do not.
    const bool keepsChinese = chinese || english;
    const QVariantList pages = window->property("pages").toList();
    const QString quickPasteProbe = chinese
        ? u"无需面板"_s : QCoreApplication::translate("SettingsWindow", "不打开面板直接粘贴");
    const int aiPage = window->property("aiPage").toInt();
    const int pluginsPage = window->property("pluginsPage").toInt();
    const int favoritesPage = window->property("favoritesPage").toInt();
    const int scopePage = window->property("scopePage").toInt();
    const int resultsPage = window->property("resultsPage").toInt();
    const int integrationPage = window->property("integrationPage").toInt();
    const int syntaxPage = window->property("keysPage").toInt();
    const int syntaxTab = window->property("keysSyntaxTab").toInt();
    const Probe probes[] = {
        {u"Русский"_s, window->property("appearancePage").toInt(), 0},
        {u"繁體中文"_s, window->property("appearancePage").toInt(), 0},
        {quickPasteProbe, window->property("clipboardPage").toInt(), 1},
        // 快捷键 › 搜索语法 (GitHub #516): by its name, and by what one of its rows does
        {QCoreApplication::translate("SettingsWindow", "搜索语法"), syntaxPage, syntaxTab},
        {QCoreApplication::translate("SearchSyntax", "按正则表达式匹配名字"), syntaxPage, syntaxTab},
        // Searching for screen-OCR hotkeys reaches the capture hotkey entry under 快捷键.
        {chinese ? u"识别屏幕文字"_s : traditional ? u"辨識螢幕文字"_s : english ? u"OCR hotkeys"_s : u"Клавиши снимков и OCR"_s,
            syntaxPage, 0},
        {QCoreApplication::translate("SettingsWindow", "插件"), pluginsPage, 0},
        {QCoreApplication::translate("SettingsWindow", "插件库"), pluginsPage, 1},
        {QCoreApplication::translate("PluginDevSection", "消息记录"), pluginsPage, 2}, // the 开发者 tab
        {PluginSettings::tr("API 密钥"), pluginsPage, 0}, // a plugin's own setting
        {chinese ? u"子进程"_s : traditional ? u"子處理程序"_s : u"PID"_s, pluginsPage, 0}, // an installed plugin's description remains searchable after install
        {QCoreApplication::translate("PasteFileCard", "粘贴为文件"), pluginsPage, 0}, // a built-in card
        // Shown as 内置功能 cards too, the rows of their own page first (open_settings searches them by title).
        {QCoreApplication::translate("SettingsWindow", "在空白处弹出文件夹快捷菜单"), integrationPage, 2}, // 文件夹菜单
        {QCoreApplication::translate("SettingsWindow", "菜单里列出的内容"), integrationPage, 2},
        {chinese ? u"快速启动"_s : traditional ? u"快速啟動"_s : english ? u"quick launch"_s : u"быстрый запуск"_s, integrationPage, 2},
        {QCoreApplication::translate("SettingsWindow", "收藏夹里显示的类型"), integrationPage, 2},
        {QCoreApplication::translate("SettingsWindow", "收藏夹显示方式"), integrationPage, 2},
        {QCoreApplication::translate("SettingsWindow", "文件夹的子列也列出文件"), integrationPage, 2}, // GitHub #384
        {QCoreApplication::translate("SettingsWindow", "对话框旁的搜索框"), integrationPage, 3}, // 对话框
        {QCoreApplication::translate("SettingsWindow", "在 Directory Opus 里直接打字搜索"), integrationPage, 1},
        {QCoreApplication::translate("SettingsWindow", "在 Arke 里直接打字搜索"), integrationPage, 1},
        {QCoreApplication::translate("SettingsWindow", "结果行按钮"), resultsPage, 1}, // its keys, with their icons
        {chinese ? u"只搜应用"_s : traditional ? u"只搜尋應用程式"_s : english ? u"apps only"_s : u"только приложения"_s,
            resultsPage, 1}, // the optional Apps tab (#909)
        // Apart from 自动检查更新 since 0.56.0; "自动更新" finds both.
        {QCoreApplication::translate("SettingsWindow", "自动更新插件"), window->property("generalPage").toInt(), 0},
        {chinese ? u"静默启动"_s : traditional ? u"靜默啟動"_s : english ? u"silent startup"_s : u"тихий запуск"_s,
            window->property("generalPage").toInt(), 0},
        {u"AI"_s, aiPage, 0},
        {keepsChinese ? u"命令行"_s : traditional ? u"命令列"_s : QString(), aiPage, 0},
        {u"ws"_s, aiPage, 0}, // the word itself before the WSL folders it starts (Russian: "Команда ws")
        {u"command line"_s, aiPage, 0},
        // A setting titled with the word comes first: 在终端中打开 (GitHub #386), above the AI page's keyword.
        {keepsChinese ? u"终端"_s : traditional ? u"終端機"_s : QString(), resultsPage, 2},
        {english ? u"terminal"_s : QCoreApplication::translate("SettingsWindow", "在终端中打开"), resultsPage, 2},
        // "Favorites" also matches the opening-menu option; use this page's exact setting title.
        {QCoreApplication::translate("FavoritesSection", "拖文件时按 ` 键或点中键，弹出收藏圆盘"), favoritesPage, 0},
        {QCoreApplication::translate("SettingsWindow", "网络与 WSL 文件夹"), scopePage, 3},
        // Where the search box's link to the data folder lands (GitHub #714).
        {QCoreApplication::translate("SettingsWindow", "也搜索 Win顺 自己的数据文件夹"), scopePage, 0},
        // Under 建立内容索引, which brings it up while the index is off.
        {QCoreApplication::translate("SettingsWindow", "只在电脑空闲时建立索引"), scopePage, 4},
        {QCoreApplication::translate("SettingsWindow", "排序"), resultsPage, 0},
        {QCoreApplication::translate("SettingsWindow", "显示修改日期"), resultsPage, 1},
        {QCoreApplication::translate("SettingsWindow", "显示文件大小"), resultsPage, 1},
        {QCoreApplication::translate("SettingsWindow", "选中收藏文件夹时按 Tab"), resultsPage, 1},
        {QCoreApplication::translate("SettingsWindow", "收藏图标最多显示行数"), resultsPage, 1}, // feedback 2026-11-28
        {QCoreApplication::translate("SettingsWindow", "重新打开时清空搜索"), resultsPage, 2},
        // "File types" also matches preferred types in English; its visible prefix is unambiguous.
        {chinese ? u"文件类型"_s : u":folder"_s, resultsPage, 3},
    };
    QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(u"general"_s)), Q_ARG(QVariant, QVariant(0)));
    window->setHeight(height);
    settle(window, 2);
    bool passed = true;
    int tried = 0;
    int countsEmitted = 0;
    int maxCountsPerQuery = 0;
    QMetaObject::Connection countsConn;
    if (auto* searchObj = qobject_cast<SettingsSearch*>(settingsSearch))
        countsConn = QObject::connect(searchObj, &SettingsSearch::countsChanged, [&countsEmitted] { ++countsEmitted; });
    for (const Probe& probe : probes) {
        if (probe.word.isEmpty() || (onlyPage >= 0 && probe.page != onlyPage))
            continue;
        ++tried;
        const bool readyBefore = window->property("searchReady").toBool();
        countsEmitted = 0;
        input->setProperty("text", probe.word);
        settle(window, 3);
        pump(300);
        if (readyBefore) {
            maxCountsPerQuery = std::max(maxCountsPerQuery, countsEmitted);
            if (countsEmitted > 2) {
                passed = false;
                qWarning("preview: settings search '%s' emitted countsChanged %d times (expected batched <= 2)",
                    qUtf8Printable(probe.word), countsEmitted);
            }
        }
        QObject* current = settingsSearch->property("current").value<QObject*>();
        const int total = settingsSearch->property("total").toInt();
        const QString rowTitle = current ? current->property("title").toString() : u"(none)"_s;
        QObject* section = current ? current->property("section").value<QObject*>() : nullptr;
        const int sectionPage = section ? section->property("page").toInt() : -1;
        const int sectionTab = section ? section->property("tab").toInt() : -1;
        say(u"search '%1': %2 row(s), best '%3' on page %4 tab %5, searching %6"_s.arg(probe.word).arg(total).arg(rowTitle)
                .arg(sectionPage).arg(sectionTab).arg(window->property("searching").toBool()));
        if (pictures) {
            QString name = probe.word; // ":folder" is no file name
            for (QChar& c : name) {
                if (u"<>:\"/|?*"_s.contains(c) || c == QChar(0x5c))
                    c = u'_';
            }
            saved = saveGrab(window, out.filePath(u"search-%1.png"_s.arg(name))) && saved;
        }
        QMetaObject::invokeMethod(window, "goToCurrent");
        pump(100);
        const int landedPage = window->property("currentPage").toInt();
        const int landedTab = window->property("currentTab").toInt();
        say(u"search '%1': Enter went to page %2 tab %3 (%4), searching %5"_s.arg(probe.word).arg(landedPage).arg(landedTab)
                .arg(pages.value(landedPage).toMap().value(u"title"_s).toString()).arg(window->property("searching").toBool()));
        if (total == 0 || !current) {
            passed = false;
            qWarning("preview: the search for '%s' found nothing", qUtf8Printable(probe.word));
        } else if (landedPage != probe.page || landedTab != probe.tab) {
            passed = false;
            qWarning("preview: '%s' went to page %d tab %d, not %d/%d", qUtf8Printable(probe.word), landedPage, landedTab, probe.page, probe.tab);
        }
        if (window->property("searching").toBool()) {
            passed = false;
            qWarning("preview: still searching after Enter on '%s'", qUtf8Printable(probe.word));
        }
        input->setProperty("text", QString());
        settle(window, 2);
    }
    if (countsConn)
        QObject::disconnect(countsConn);
    // Uninstalled plugin library fallback in Settings search (SettingsNoResults + SettingsPluginMatches).
    if (onlyPage < 0) {
        const QString galleryWord = QCoreApplication::translate("ws::PluginGallery", "天气");
        input->setProperty("text", galleryWord);
        settle(window, 3);
        pump(200);
        const QVariantList matches = window->property("gallerySearchMatches").toList();
        const bool foundWeather = std::ranges::any_of(matches, [](const QVariant& item) {
            return item.toMap().value(u"id"_s).toString() == u"lingcore.weather";
        });
        if (!foundWeather) {
            passed = false;
            qWarning("preview: gallery search fallback for '%s' missed lingcore.weather (got %lld)",
                qUtf8Printable(galleryWord), static_cast<long long>(matches.size()));
        }
        if (pictures)
            saved = saveGrab(window, out.filePath(u"search-gallery-fallback.png"_s)) && saved;
        input->setProperty("text", QString());
        settle(window, 2);

        // GuidePage colloquial phrasing is searchable and Enter lands on 功能一览.
        const QString guideWord = QCoreApplication::translate("GuidePage", "展开完整搜索面板筛选和看大图");
        const int guidePage = window->property("guidePage").toInt();
        input->setProperty("text", guideWord);
        settle(window, 3);
        pump(200);
        QMetaObject::invokeMethod(window, "goToCurrent");
        pump(100);
        if (window->property("currentPage").toInt() != guidePage) {
            passed = false;
            qWarning("preview: guide search '%s' went to page %d, not %d",
                qUtf8Printable(guideWord), window->property("currentPage").toInt(), guidePage);
        }
        input->setProperty("text", QString());
        settle(window, 2);
    }
    say(u"settings search: %1 word(s) tried, max countsChanged/query=%2, %3"_s.arg(tried).arg(maxCountsPerQuery)
            .arg(passed ? u"all landed"_s : u"FAILED"_s));
    return passed && tried > 0;
}

} // namespace

struct DialogJumpProbe {
    static bool check(QQmlEngine* engine, QQuickWindow* dialog, const QDir& out)
    {
        // Exercise replacement and release without taking any real system
        // shortcut. The preview window stands in for the followed dialog.
        QStringList changes;
        DialogJump::Callbacks callbacks;
        callbacks.setHotkey = [&](const QString& keys) { changes.append(keys); return true; };
        {
            DialogJump jump(std::move(callbacks));
            jump.setHotkey(u"Ctrl+G"_s);
            if (jump.registered())
                return false;
            const auto hwnd = reinterpret_cast<HWND>(dialog->winId());
            jump.setDialog(hwnd, false);
            jump.setHotkey(u"Ctrl+Q"_s);
            jump.setHotkey(u"Ctrl+Q"_s);
            jump.setHotkey({}); // clipboard takes the keys
            jump.setHotkey(u"Ctrl+Q"_s);
            jump.setDialog(nullptr, false);
        }
        if (changes != QStringList {u"Ctrl+G"_s, {}, u"Ctrl+Q"_s, {}, u"Ctrl+Q"_s, {}})
            return false;

        QTemporaryDir dir;
        if (!dir.isValid())
            return false;
        IndexService index(dir.path(), {});
        SearchEngine search(&index);
        DialogBar bar(&search, nullptr, nullptr, {});
        bar.m_explorer = {u"C:\\Documents\\Project files"_s};
        bar.setJumpHotkey(u"Ctrl+Q"_s);
        QQmlComponent component(engine, u"WinShun"_s, u"DialogBarWindow"_s);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"bar"_s, QVariant::fromValue(&bar)}}));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        if (!window)
            return false;
        bar.setWindow(window);
        window->resize(760, bar.barHeight());
        showOffScreen(window);
        settle(window);
        if (!saveGrab(window, out.filePath(u"bar.png"_s)))
            return false;
        window->setWidth(480);
        settle(window);
        return saveGrab(window, out.filePath(u"bar-narrow.png"_s));
    }
};

int runSettings(const QStringList& args)
{
    const QDir out(valueAfter(args, kSettingsFlag));
    siteicons::setFolder(Settings::dataDir() + u"/icons/web"_s);
    const bool dark = args.contains(u"--dark"_s);
    const bool tree = args.contains(u"--tree"_s);
    QTranslator translator;
    applyPreviewLanguage(translator, args);
    if ((args.contains(u"--page-memory-trace"_s) || args.contains(u"--component-memory"_s))
        && !memory::allocationTrace::start()) // before anything of the window is made
        return 4;
    say(u"starting (dark %1, scale %2)"_s.arg(dark).arg(qEnvironmentVariable("QT_SCALE_FACTOR")));
    // Where Qt came from and what the text is set in: two runs of the same
    // build can differ in line heights when they resolve these differently.
    const QFont font = QGuiApplication::font();
    const QFontMetricsF metrics(font);
    say(u"platform %1, plugins %2, qml %3, library paths %4"_s.arg(QGuiApplication::platformName(), QLibraryInfo::path(QLibraryInfo::PluginsPath),
            QLibraryInfo::path(QLibraryInfo::QmlImportsPath), QCoreApplication::libraryPaths().join(u"; "_s)));
    say(u"font '%1' -> '%2' %3px: ascent %4, descent %5, height %6, line spacing %7, hinting %8"_s.arg(font.family(), QFontInfo(font).family())
            .arg(QFontInfo(font).pixelSize()).arg(metrics.ascent()).arg(metrics.descent()).arg(metrics.height()).arg(metrics.lineSpacing())
            .arg(static_cast<int>(font.hintingPreference())));

    QQmlApplicationEngine engine;
    engine.addImageProvider(u"fileicon"_s, new FileIconProvider);
    // The settings as the window gets them: the defaults, plus what makes
    // every row show (the AI switches on, two network shares).
    Settings settings = Settings::defaults();
    const QString corners = valueAfter(args, u"--corners", settings.corners);
    if (corners == u"round" || corners == u"square")
        settings.corners = corners;
    SystemTheme::setRoundedCorners(settings.corners == u"round");
    settings.uiStyle = SystemTheme::uiStyle();
    settings.seasonalTheme = SystemTheme::seasonalMode();
    settings.seasonalFullTheme = SystemTheme::seasonalFullTheme();
    settings.uiSize = valueAfter(args, u"--size", settings.uiSize);
    settings.uiFont = valueAfter(args, u"--font", settings.uiFont);
    uifont::apply(settings.uiFont);
    SystemTheme::setUiSize(settings.uiSize);
    settings.mcp = true;
    settings.mcpPlugins = true;
    if (args.contains(u"--russian"_s) || args.contains(u"--english"_s) || args.contains(u"--traditional"_s))
        settings.language = uiLanguage::code(QLocale());
    settings.taskbarSearchBox = true; // its style row
    settings.pasteFileEnabled = true; // its card's two ways in
    settings.dialogBar = true; // the rows they keep away when off, whatever the defaults
    settings.folderMenu = u"auto"_s;
    settings.favoriteStyle = u"tiles"_s; // 收藏图标最多显示行数 shows only for the icons
    settings.homeAppsHidden = {uR"(C:\Windows\System32\cmd.exe)"_s, uR"(C:\Windows\regedit.exe)"_s}; // the row that restores them shows
    settings.pluginBuiltinsExpanded = args.contains(u"--builtins"_s); // 内置功能's cards on show
    const QString shareOnline = u"\\\\192.168.1.10\\资料"_s;
    const QString shareSignIn = u"\\\\nas\\photos"_s;
    const QString shareWsl = u"\\\\wsl.localhost\\Ubuntu-24.04\\home\\me\\项目"_s;
    settings.shares = {{shareOnline, u"公司资料"_s}, {shareSignIn, {}}, {shareWsl, {}}};
    if (args.contains(u"--preferred-folders"_s)) { // 优先显示的文件夹 filled in: one too long for its line, one not in the index
        settings.preferredFolders = {u"D:\\Work\\客户资料"_s, u"%USERPROFILE%\\Documents\\2026 年度合同与补充协议\\华东区\\已签署\\扫描件与归档副本"_s,
            u"E:\\旧项目"_s};
        settings.startList = u"modified"_s; // 最近修改's folders too, one of those offered chosen
        settings.newestFolders = {u"D:\\Work\\客户资料"_s, u"C:\\Users\\me\\Documents\\WXWork\\1688850000000000\\Cache\\File"_s};
    }
    if (args.contains(u"--share-excluded"_s)) { // a share in a folder of 排除目录: its card says so
        settings.shares.append({u"\\\\nas\\video"_s, {}});
        settings.excludedPaths.append(u"\\\\nas\\video"_s);
    }
    // --launcher-hotkey Win+Shift+F23: the dedicated key in the recorder and shortcut list.
    settings.hotkey = valueAfter(args, u"--launcher-hotkey", u"Alt+Space"_s);
    // --folder-menu-hotkey Ctrl+Alt+Shift+F12: the assigned key on the Shortcuts page and in the folder menu recorder.
    settings.folderMenuHotkey = valueAfter(args, u"--folder-menu-hotkey");
    settings.doubleCtrlExcludedApps = {u"TheFinals.exe"_s};
    settings.clipboardHotkey = u"Win+Alt+V"_s;
    if (args.contains(u"--clipboard-disabled"_s))
        settings.clipboard = false;
    settings.mcpExcludedPaths = {u"%USERPROFILE%\\Documents\\私人"_s};
    // 搜索范围 › 应用 (#505): a folder of portable programs, one of them named
    // and one hidden; an installed app named; a named one gone since.
    const QString portable = uR"(D:\PortableApps)"_s;
    const QString goneSince = uR"(E:\Tools\OldTool.exe)"_s;
    g_madeUpPrograms = {portable + u'\\', goneSince};
    settings.portableFolders = {portable};
    settings.appNames = {{portable + uR"(\RevokeMsgPatcher\RevokeMsgPatcher.exe)"_s, u"微信防撤回"_s},
        {u"shell:AppsFolder\\Microsoft.Office.WINWORD.EXE.15"_s, u"文档"_s},
        {goneSince, u"旧工具"_s}};
    settings.hiddenApps = {portable + uR"(\Everything\Everything-uninstall.exe)"_s};
    // The real view-model and its real neighbours, as App::showSettings makes
    // them; the renderer "running" is the one set, so that no restart is asked for.
    auto* editor = new SettingsEditor(settings, Settings::resolveRenderer(settings.renderer), &engine);
    QObject::connect(editor, &SettingsEditor::changed, editor, [editor] {
        SystemTheme::setRoundedCorners(editor->corners() == u"round");
        SystemTheme::setUiStyle(editor->uiStyle());
        SystemTheme::setSeasonalMode(editor->seasonalTheme());
        SystemTheme::setSeasonalFullTheme(editor->seasonalFullTheme());
        SystemTheme::setGlassAppearance(editor->glassTransparency(), editor->glassClarity());
        SystemTheme::setBackdropOn(editor->transparency() == u"on");
        SystemTheme::setUiSize(editor->uiSize());
    });
    // --double-tap-note: the line under 双击修饰键呼出 as with no index service
    // (GitHub #695), which a PC with one never shows.
    if (args.contains(u"--double-tap-note"_s))
        editor->setDoubleTapNote(App::tr("任务管理器、注册表编辑器这类管理员窗口在前面时，Windows 不让普通程序听到按键：%1组合键在那些窗口里照常能用。")
                                     .arg(App::tr("还没装索引服务，装上就好。")));
    // --service-missing: 索引服务 as when WinShunService.exe was quarantined or
    // deleted from an all-users install (GitHub #860).
    if (args.contains(u"--service-missing"_s)) {
        SettingsEditor::IndexAccessState s;
        s.effective = u"walk"_s;
        s.status = App::tr("现在：%1").arg(App::tr("缺少 WinShunService.exe（可能被安全软件误报隔离），现在按文件夹遍历整个磁盘。"));
        s.administrator = true;
        s.serviceInstalled = true;
        s.serviceShipped = false;
        s.serviceState = u"stopped"_s;
        s.serviceInstallable = true;
        s.serviceBinaryMissing = true;
        editor->setIndexAccessState(s);
    }
    // --ocr-missing: 增强文字识别 and its models as on a computer without
    // them, whatever this one has (their 下载并安装, 从本地安装 and
    // 复制下载地址, GitHub #595): an empty components folder beside the
    // pictures, and the screenshot plugin there for 公式识别模型's row.
    if (args.contains(u"--ocr-missing"_s)) {
        const QString none = QDir(valueAfter(args, kSettingsFlag)).filePath(u"no-components"_s);
        ocr::setComponentsRoot(none);
        editor->useOcrPackage(new OcrPackage(editor, none));
        editor->setScreenshotPlugin(true, false, {});
    } else {
        editor->setScreenshotPlugin(true, true, {u"Ctrl+Alt+A"_s});
    }
    auto* frame = new WindowFrame(true, editor);
    auto* updater = new Updater(editor); // never setAutomatic() or check(): no network
    { // the apps the 应用 tab lists: made up, nothing read from this PC
        auto* previewApps = new AppCatalog(editor);
        AppList programs;
        for (const QString& file : {uR"(RevokeMsgPatcher\RevokeMsgPatcher.exe)"_s, uR"(Everything\Everything.exe)"_s,
                 uR"(Everything\Everything-uninstall.exe)"_s, uR"(Snipaste\Snipaste.exe)"_s, uR"(Sysinternals\procexp64.exe)"_s})
            programs.push_back(programApp(portable + u'\\' + file));
        AppInfo office;
        office.name = u"Word"_s;
        office.id = u"Microsoft.Office.WINWORD.EXE.15"_s;
        office.target = uR"(C:\Program Files\Microsoft Office\root\Office16\WINWORD.EXE)"_s;
        office.prepare();
        previewApps->setPrograms(std::make_shared<const AppList>(programs));
        previewApps->setApps(std::make_shared<const AppList>(withUserApps({office}, programs, settings.userApps())));
        editor->userApps()->setCatalog(previewApps);
    }
    editor->plugins()->setLocale(settings.language == u"system" ? u"zh"_s : settings.language);
    if (!args.contains(u"--plugin-offline-gallery"_s) && !args.contains(u"--plugin-detail-scroll"_s))
        editor->plugins()->loadPreview(); // a plugin::Host would start WinShunPluginHost.exe: made-up cards instead
    editor->setMcpStatus(u"已连接：Claude Desktop（12 次调用）"_s);
    if (!args.contains(u"--no-cli-tally"_s)) // (the row's text before any run)
        editor->setCliTally(u"38 次调用，最近 14:32（search_files）"_s);
    // The command line as the page would read it off this PC, made up so that
    // the longest texts and every button can be seen whatever this PC has:
    // rich (the default: on the user's PATH by WinShun, another ws in front),
    // notonpath, missing, system, pending (the PATH not looked at yet) or unreadable (--cli-state).
    {
        cli::Status status;
        status.bin = u"C:\\Program Files\\WinShun\\bin"_s;
        const QString which = valueAfter(args, u"--cli-state", u"rich"_s);
        if (which != u"missing")
            status.exe = status.bin + u"\\ws.exe"_s;
        if (which == u"rich") {
            status.where = cli::Status::Where::User;
            status.removable = true;
            status.shadow = u"C:\\Users\\me\\AppData\\Local\\Microsoft\\WindowsApps\\ws.exe"_s;
        } else if (which == u"system") {
            status.where = cli::Status::Where::System;
        }
        if (which == u"unreadable")
            status.pathError = ERROR_UNSUPPORTED_TYPE; // a PATH that is not text in the registry
        // "pending": the PATH not looked at yet (the first look is on its way): ws.exe known, the PATH not.
        if (which == u"pending") {
            editor->cli()->setNeverLooks(true);
        } else {
            editor->cli()->setProbe([status] { return status; });
            editor->cli()->refresh();
        }
        if (args.contains(u"--cli-message"_s))
            editor->cli()->enable(); // there is no ws.exe by this program: it says so (the result row)
    }
    // A Skill installed, for Claude Code's row (--skill): in a configuration folder of its own.
    QTemporaryDir claudeConfig;
    if (args.contains(u"--skill"_s) && claudeConfig.isValid()) {
        _wputenv_s(L"CLAUDE_CONFIG_DIR", QDir::toNativeSeparators(claudeConfig.path()).toStdWString().c_str()); // not qputenv: that is the ANSI code page
        QDir().mkpath(claudeConfig.filePath(u"skills/winshun"_s));
        QFile skill(claudeConfig.filePath(u"skills/winshun/SKILL.md"_s));
        if (skill.open(QIODevice::WriteOnly))
            skill.write("---\nname: winshun\n---\n");
    }
    editor->setShareStatuses({
        shareStatus(shareOnline, ShareIndexer::State::Online, share::Problem::None, 48213),
        shareStatus(shareSignIn, ShareIndexer::State::Problem, share::Problem::NeedsSignIn, 0),
        shareStatus(shareWsl, ShareIndexer::State::Problem, share::Problem::WslStopped, 1230),
    });
    SettingsEditor::IndexFolderState indexState;
    indexState.folder = u"C:\\Users\\me\\AppData\\Local\\WinShun"_s;
    indexState.size = u"112 MB"_s;
    editor->setIndexFolderState(indexState);
    editor->setProperty("pluginFolder", u"C:\\Users\\me\\AppData\\Local\\WinShun\\plugins"_s);
    // --plugin-move: the relocation confirmation at minimum window width, no disk changes.
    if (args.contains(u"--plugin-move"_s))
        editor->setProperty("pluginTarget", u"D:\\Apps and data\\WinShun\\plugins"_s);
    editor->setContentIndexStatus(u"已收录 337,215 个文件，其中 5,815 个文档"_s);
    // The 运行状况 page (settings page 10): made-up current readings, indexing content or (--health-idle) at rest;
    // --health-memory-load <percent>: Windows' memory that much in use (IdleTrim::kShortOfMemoryLoad and up: the
    // page says what stays then, GitHub #471, #500); --health-held resumed|busy|window: the memory kept
    // for that reason since an hour and a half (the page says since when and why).
    const qsizetype memoryLoadAt = args.indexOf(u"--health-memory-load"_s);
    const int memoryLoad = memoryLoadAt >= 0 && memoryLoadAt + 1 < args.size() ? std::clamp(args[memoryLoadAt + 1].toInt(), 0, 100) : -1;
    const qsizetype heldAt = args.indexOf(u"--health-held"_s);
    const QString heldName = heldAt >= 0 ? args.value(heldAt + 1) : QString();
    const IdleTrim::Held held = heldName == u"resumed" ? IdleTrim::Held::Resumed : heldName == u"busy" ? IdleTrim::Held::Busy
        : heldName == u"window" ? IdleTrim::Held::WindowUp : IdleTrim::Held::No;
    editor->setMonitor(HealthMonitor::demo(editor, args.contains(u"--health-idle"_s), memoryLoad, held));
    editor->setHistoryCount(128);
    editor->setClipboardCount(args.contains(u"--clipboard-disabled"_s) ? -1 : 57);
    if (!settings.newestFolders.isEmpty()) {
        const QString documents = u"C:\\Users\\me\\Documents\\"_s;
        editor->setReceivedFolders({{u"微信收到的文件"_s, {documents + u"xwechat_files\\wxid_1\\msg\\file"_s}},
            {u"企业微信收到的文件"_s, {documents + u"WXWork\\1688850000000000\\Cache\\File"_s}}});
    }
    if (!settings.preferredFolders.isEmpty())
        editor->setIdleFolders({settings.preferredFolders.last()}, {});
    { // 打开时显示's list, as Clipboard::openTabChoices gives it with two groups of the user's
        QVariantList tabs;
        for (const auto& [value, text] : std::initializer_list<std::pair<QString, QString>> {{u"all"_s, u"全部"_s},
                 {u"last"_s, u"上次看的"_s}, {u"pinned"_s, u"固定"_s}, {u"group:2"_s, u"常用回复"_s}, {u"group:3"_s, u"地址"_s}})
            tabs.append(QVariantMap {{u"value"_s, value}, {u"text"_s, text}});
        editor->setClipboardOpenTabs(tabs);
    }
    if (!args.contains(u"--no-entry-hotkeys"_s)) { // 单条内容的快捷键 as App::entryHotkeyRows gives it: one set,
        // one refused by the system, the one 设置快捷键 was just chosen for
        QVariantList rows;
        const auto row = [&rows](qint64 id, const QString& title, const QString& detail, const QString& hotkey,
                             const QString& error = {}) {
            rows.append(QVariantMap {{u"id"_s, id}, {u"title"_s, title}, {u"detail"_s, detail}, {u"hotkey"_s, hotkey},
                {u"error"_s, error}});
        };
        row(12, u"lingcore@example.com"_s, u"文字 · 20 字"_s, u"Ctrl+Alt+1"_s);
        row(31, u"收货地址：上海市浦东新区世纪大道 100 号"_s, u"文字 · 21 字"_s, u"Ctrl+Alt+D"_s,
            u"“Ctrl+Alt+D” 已被其他程序或系统占用，请换一个。"_s);
        row(47, u"会议纪要.docx"_s, u"1 个文件"_s, {});
        editor->setClipboardEntryHotkeys(rows);
    }
    editor->setHotkeyError({});
    // What the app reads off this PC, read-only: the file managers
    // installed, the taskbar, the AI clients and their configurations.
    // Not refreshNumberKeys(): it probes with RegisterHotKey.
    editor->refreshFileManagers();
    editor->refreshTaskbarState();
    editor->refreshMcpClients();
    editor->refreshAutostart(); // the switch as this PC has it (App reads it in the background)
    // A few favorites, in a file of their own that goes with the preview:
    // a folder renamed and with a keyword, a file, a folder that is gone.
    QTemporaryDir favoritesDir;
    Favorites favorites(favoritesDir.filePath(u"favorites.json"_s));
    favorites.add({Favorite::Kind::Folder, QDir::toNativeSeparators(QDir::tempPath()), u"临时文件"_s, u"tmp"_s});
    favorites.add({Favorite::Kind::File, QDir::toNativeSeparators(QCoreApplication::applicationFilePath()), {}, {}});
    favorites.add({Favorite::Kind::Folder, u"Z:\\项目\\已删除的文件夹"_s, {}, u"xm"_s});
    editor->favorites()->setStore(&favorites);
    const QString command = u"\"C:\\Tools\\Code.exe\" {query}"_s;
    if (editor->favorites()->saveCommand(-1, u"编辑器"_s, u"tmp"_s, command, {}).isEmpty()
        || editor->favorites()->saveCommand(-1, {}, u"code"_s, command, {}).isEmpty()
        || editor->favorites()->saveCommand(-1, u"编辑器"_s, u"code"_s, u"{query}"_s, {}).isEmpty()
        || favorites.items().size() != 3)
        qWarning("preview: invalid custom command changed favorites");
    if (!editor->favorites()->saveCommand(-1, u"用编辑器打开"_s, u"code"_s, command, u"D:\\Projects"_s).isEmpty()
        || favorites.items().size() != 4)
        qWarning("preview: custom command was not saved");
    say(u"loading SettingsWindow.qml"_s);

    // The Credential Manager entries of a preview are its own, never the user's.
    backupsecrets::useRoot(u"WinShunPreview-%1/"_s.arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    Backup backup; // no folder: never backs anything up
    QQmlComponent component(&engine, u"WinShun"_s, u"SettingsWindow"_s);
    QObject* object = component.createWithInitialProperties({
        {u"editor"_s, QVariant::fromValue(editor)},
        {u"frame"_s, QVariant::fromValue(frame)},
        {u"updater"_s, QVariant::fromValue(updater)},
        {u"backup"_s, QVariant::fromValue(&backup)},
    });
    auto* window = qobject_cast<QQuickWindow*>(object);
    if (!window) {
        say(component.errorString());
        delete object;
        return 3;
    }
    editor->setWindow(window);
    QTimer watchdog;
    armWatchdog(watchdog, 600);
    if ((args.contains(u"--command-form"_s) || args.contains(u"--keys-form"_s)) && args.contains(u"--compact"_s))
        window->resize(760, 420);
    if (const int width = valueAfter(args, u"--width").toInt(); width >= window->minimumWidth()) // narrower than usual, down to the window's least
        window->resize(width, window->height());
    showOffScreen(window);
    const int baseHeight = window->height(); // 720: what the page column gets on a screen
    settle(window);
    say(u"showing %1x%2 (dpr %3), active %4"_s.arg(window->width()).arg(window->height()).arg(window->devicePixelRatio()).arg(window->isActive()));
    if (args.contains(u"--page-memory"_s))
        return finish(window, previewPageMemory(window, args, out));
    if (args.contains(u"--component-memory"_s))
        return finish(window, previewComponentMemory(&engine, window, args, out));
    // The pages made as users have them, a piece at a time in the background (PageSlot.prefetch): one
    // made at once can look right where that one does not (GitHub #750).
    engine.setIncubationController(window->incubationController());
    window->setProperty("pagesKept", kSettingsPages + 2); // more than there are: all stay as they were made
    QMetaObject::invokeMethod(window, "fillInBackground");
    QElapsedTimer filling;
    filling.start();
    while (!window->property("searchReady").toBool() && filling.elapsed() < 60'000)
        pump(20);
    if (!window->property("searchReady").toBool())
        qWarning("preview: the pages were not made in the background");
    engine.setIncubationController(nullptr);
    QMetaObject::invokeMethod(window, "loadAllPages");
    settle(window);

    if (args.contains(u"--chinese-names"_s)) {
        window->resize(window->minimumWidth(), window->minimumHeight());
        QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, window->property("resultsPage")), Q_ARG(QVariant, 1));
        settle(window);
        auto* toggle = visualNamed(window->contentItem(), u"chineseVariantsSwitch"_s);
        auto* flick = qobject_cast<QQuickItem*>(named(window, "flick"));
        auto* content = flick ? qvariant_cast<QQuickItem*>(flick->property("contentItem")) : nullptr;
        if (!toggle || !toggle->isVisible() || !content || toggle->property("checked").toBool())
            return finish(window, false);
        const auto center = toggle->mapToItem(content, toggle->boundingRect().center());
        flick->setProperty("contentY", std::max(0.0, center.y() - flick->height() / 2));
        settle(window);
        const bool off = saveGrab(window, out.filePath(u"off.png"_s));
        QMetaObject::invokeMethod(toggle, "toggled", Q_ARG(bool, true));
        settle(window);
        return finish(window, off && editor->matchChineseVariants() && toggle->property("checked").toBool()
                && saveGrab(window, out.filePath(u"on.png"_s)));
    }

    // --reveal-recorder checks the local shortcut and conflict message at minimum size.
    const bool revealKey = args.contains(u"--reveal-recorder"_s);
    if (revealKey || args.contains(u"--dialog-jump-recorder"_s)) {
        if (revealKey)
            window->resize(window->minimumWidth(), window->minimumHeight());
        const auto page = window->property(revealKey ? "resultsPage" : "integrationPage");
        QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, page), Q_ARG(QVariant, revealKey ? 2 : 3));
        settle(window);
        auto* recorder = visualNamed(window->contentItem(), revealKey ? u"revealHotkeyRecorder"_s : u"dialogJumpRecorder"_s);
        if (!recorder || !recorder->isVisible())
            return finish(window, false);
        const auto press = [&](int key, Qt::KeyboardModifiers mods) {
            recorder->forceActiveFocus();
            QKeyEvent down(QEvent::KeyPress, key, mods);
            QKeyEvent up(QEvent::KeyRelease, key, mods);
            QCoreApplication::sendEvent(window, &down);
            QCoreApplication::sendEvent(window, &up);
            settle(window);
            return !editor->recordingHotkey();
        };
        if (revealKey) {
            auto* flick = qobject_cast<QQuickItem*>(named(window, "flick"));
            auto* content = flick ? qvariant_cast<QQuickItem*>(flick->property("contentItem")) : nullptr;
            if (!content)
                return finish(window, false);
            const auto y = recorder->mapToItem(content, QPointF()).y();
            flick->setProperty("contentY", std::max(0.0, y - flick->height() / 2));
            settle(window);
            const auto inView = [&](QQuickItem* item) {
                if (!item || !item->isVisible())
                    return false;
                const auto bounds = item->mapRectToItem(flick, item->boundingRect());
                return bounds.top() >= -1 && bounds.bottom() <= flick->height() + 1;
            };
            const bool ok = recorder->property("hotkey").toString().isEmpty()
                && press(Qt::Key_G, Qt::ControlModifier) && editor->revealHotkey() == u"Ctrl+G"
                && editor->dialogJumpHotkey() == u"Ctrl+G" && saveGrab(window, out.filePath(u"reveal.png"_s))
                && press(Qt::Key_Escape, Qt::NoModifier) && editor->revealHotkey() == u"Ctrl+G"
                && press(Qt::Key_P, Qt::AltModifier) && !editor->revealHotkeyError().isEmpty()
                && recorder->property("hotkey").toString() == u"Ctrl+G" && saveGrab(window, out.filePath(u"conflict.png"_s))
                && inView(recorder) && inView(visualNamed(window->contentItem(), u"revealHotkeyRecorderError"_s))
                && press(Qt::Key_Backspace, Qt::NoModifier) && editor->revealHotkey().isEmpty()
                && editor->revealHotkeyError().isEmpty();
            return finish(window, ok);
        }
        if (!saveGrab(window, out.filePath(u"jump.png"_s)))
            return finish(window, false);
        // A chord held by another program. Do not probe the user's real shortcuts.
        editor->setHotkeyProbe([](unsigned, unsigned vk) { return vk != 'W'; });
        const auto shows = [&](QStringView keys) {
            return editor->dialogJumpHotkey() == keys && recorder->property("hotkey").toString() == keys;
        };
        bool ok = shows(u"Ctrl+G") && press(Qt::Key_Q, Qt::ControlModifier) && shows(u"Ctrl+Q")
            && press(Qt::Key_Escape, Qt::NoModifier) && shows(u"Ctrl+Q")
            && press(Qt::Key_W, Qt::ControlModifier) && !editor->dialogJumpHotkeyError().isEmpty() && shows(u"Ctrl+Q")
            && saveGrab(window, out.filePath(u"jump-conflict.png"_s));
        editor->setDialogJump(false);
        ok = ok && !recorder->isVisible();
        editor->setDialogJump(true);
        ok = ok && recorder->isVisible() && shows(u"Ctrl+Q") && press(Qt::Key_Backspace, Qt::NoModifier)
            && shows(u"Ctrl+G") && editor->dialogJumpHotkeyError().isEmpty();
        ok = ok && DialogJumpProbe::check(&engine, window, out);
        if (!ok)
            qWarning("dialog jump: recording, conflict, toggle or reset failed");
        return finish(window, ok);
    }
    if (args.contains(u"--entry-recorder"_s)) {
        QString recorded;
        const auto connection = QObject::connect(editor, &SettingsEditor::clipboardEntryHotkeyRequested, window,
            [&](qint64 id, const QString& keys) { if (id == 47) recorded = keys; });
        QMetaObject::invokeMethod(window, "showClipboardEntryHotkey", Q_ARG(QVariant, 47));
        settle(window);
        const auto checkRecorder = [&](const auto& self, QQuickItem* item, bool recording) -> bool {
            if (!item->isVisible())
                return false;
            if (item->objectName() == u"entryHotkeyRecorder"
                && (recording ? item->property("recording").toBool() : item->property("hotkey").toString() == u"P")) {
                const auto box = item->mapRectToScene(item->boundingRect());
                return box.bottom() <= window->height() && box.top() >= 0 && box.right() <= window->width();
            }
            for (auto* child : item->childItems()) {
                if (self(self, child, recording))
                    return true;
            }
            return false;
        };
        if (!checkRecorder(checkRecorder, window->contentItem(), true))
            qWarning("preview: the recorder opened outside the visible window");
        bool saved = saveGrab(window, out.filePath(u"entry-recording.png"_s));
        QKeyEvent down(QEvent::KeyPress, Qt::Key_P, Qt::NoModifier, u"p"_s);
        QKeyEvent up(QEvent::KeyRelease, Qt::Key_P, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &down);
        QCoreApplication::sendEvent(window, &up);
        QObject::disconnect(connection);
        if (recorded != u"P" || editor->recordingHotkey())
            qWarning("preview: the entry recorder did not accept P");
        auto rows = editor->clipboardEntryHotkeys();
        auto row = rows.last().toMap();
        row.insert(u"hotkey"_s, recorded);
        row.insert(u"local"_s, true);
        rows.last() = row;
        editor->setClipboardEntryHotkeys(rows);
        settle(window);
        if (!checkRecorder(checkRecorder, window->contentItem(), false))
            qWarning("preview: the recorded letter moved outside the visible window");
        return finish(window, saved && saveGrab(window, out.filePath(u"entry-recorded.png"_s)));
    }
    if (args.contains(u"--navigation-settings"_s))
        return finish(window, checkNavigationSettings(window, editor, out));
    if (args.contains(u"--plugin-offline-gallery"_s))
        return finish(window, checkPluginOfflineGallery(window, editor, out, valueAfter(args, u"--offline-library")));
    if (args.contains(u"--plugin-detail-scroll"_s)) // returning from a plugin card keeps the grid scroll position (GitHub #830)
        return finish(window, checkPluginDetailScroll(window, editor, out));
    if (args.contains(u"--dialog-rule-settings"_s)) // + --fixture tests\fixtures\wpf-file-window.ps1
        return finish(window, checkDialogRuleSettings(window, editor, out, valueAfter(args, u"--fixture")));
    if (args.contains(u"--donate-place"_s)) // the 捐赠 button to the 拾穗计划 page and back (GitHub #402)
        return finish(window, checkDonatePlace(window, editor, out));
    if (args.contains(u"--gleaning-announce"_s)) // a work new on the 拾穗计划 page told of once (NewWorkDialog)
        return finish(window, checkGleaningAnnounce(window, editor, out));
    if (args.contains(u"--update-failed"_s)) // the update dialog after a failed install
        return finish(window, checkUpdateFailed(window, updater, out));
    if (args.contains(u"--update-stages"_s)) // the update dialog across downloading/verifying/plugins/installing
        return finish(window, checkUpdateStages(window, updater, out));
    if (args.contains(u"--update-notes"_s)) { // <release-notes.md>: the update dialog as it shows that version
        QFile notes(valueAfter(args, u"--update-notes"));
        if (!notes.open(QIODevice::ReadOnly))
            return finish(window, false);
        updater->showFoundForPreview(u"9.9.0"_s, QString::fromUtf8(notes.readAll()));
        QMetaObject::invokeMethod(window, "showUpdateDialog");
        pump(400); // past the dialog's fade
        settle(window);
        return finish(window, window->grabWindow().save(out.filePath(u"update-notes.png"_s)));
    }

    // The three tables, side by side: a page without a keyword entry or a
    // tabs entry would read undefined.
    const QVariantList pages = window->property("pages").toList();
    const QVariantList keywords = window->property("pageKeywords").toList();
    const QVariantList tabs = window->property("pageTabs").toList();
    const int gleaningPage = window->property("gleaningPage").toInt();
    const int aiPage = window->property("aiPage").toInt();
    const int pluginsPage = window->property("pluginsPage").toInt();
    const int favoritesPage = window->property("favoritesPage").toInt();
    say(u"pages %1, pageKeywords %2, pageTabs %3"_s.arg(pages.size()).arg(keywords.size()).arg(tabs.size()));
    if (pages.size() != keywords.size() || pages.size() != tabs.size())
        qWarning("preview: pages, pageKeywords and pageTabs differ in length");
    if (pages.value(aiPage).toMap().value(u"title"_s).toString() != QCoreApplication::translate("SettingsWindow", "AI 助手"))
        qWarning("preview: aiPage is not the AI 助手 page");
    if (pages.value(pluginsPage).toMap().value(u"title"_s).toString() != QCoreApplication::translate("SettingsWindow", "插件"))
        qWarning("preview: pluginsPage is not the 插件 page");
    if (pages.value(favoritesPage).toMap().value(u"title"_s).toString() != QCoreApplication::translate("SettingsWindow", "收藏夹和命令"))
        qWarning("preview: favoritesPage is not the 收藏夹和命令 page");
    if (!pages.value(gleaningPage).toMap().value(u"gleaning"_s).toBool() || gleaningPage != pages.size() - 1)
        qWarning("preview: gleaningPage is not the last page, or not marked gleaning");

    QObject* flick = named(window, "flick");
    QObject* searchBox = named(window, "searchBox");
    QObject* settingsSearch = named(window, "settingsSearch");
    if (!flick || !searchBox || !settingsSearch)
        return finish(window, false);
    QQuickItem* input = nullptr; // the box's TextInput, what the user types into
    for (QQuickItem* item : searchBox->findChildren<QQuickItem*>()) {
        if (item->inherits("QQuickTextInput"))
            input = item;
    }
    if (!input) {
        qWarning("preview: no TextInput in the search box");
        return finish(window, false);
    }
    if (args.contains(u"--web-form"_s)) {
        if (args.contains(u"--compact"_s))
            window->resize(760, 420); // the supported minimum, also used on high-DPI screens
        return finish(window, previewWebForms(window, editor, out, tree));
    }

    if (args.contains(u"--content-formats"_s)) {
        // #916: turning off the built-in set still leaves explicitly listed
        // documents subject to the document size limit.
        QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(u"scope"_s)), Q_ARG(QVariant, QVariant(4)));
        settle(window);
        auto* limit = visualNamed(window->contentItem(), u"documentSizeRow"_s);
        if (!limit || !limit->isVisible())
            return finish(window, false);
        editor->setContentDocuments(false);
        settle(window);
        bool ok = !limit->isVisible() && editor->addContentExtensions(u"*.DOCX, xlsx, pptx"_s);
        settle(window);
        Settings saved;
        saved.load();
        if (saved.contentDocuments || !saved.contentExtensions.contains(u"docx"_s)
            || !limit->isVisible() || !limit->property("description").toString().contains(u".docx")) {
            qWarning("content formats: document size limit missing or wrong for explicitly selected formats");
            ok = false;
        }
        window->setHeight(qCeil(flick->property("contentHeight").toReal() + flick->property("y").toReal()));
        settle(window);
        ok = saveGrab(window, out.filePath(u"formats.png"_s)) && ok;
        window->resize(window->minimumWidth(), window->minimumHeight());
        settle(window);
        auto* folders = visualNamed(window->contentItem(), u"contentFoldersRow"_s);
        if (!folders)
            return finish(window, false);
        flick->setProperty("contentY", folders->mapToItem(qobject_cast<QQuickItem*>(flick), {0, folders->height()}).y());
        settle(window);
        ok = saveGrab(window, out.filePath(u"formats-narrow.png"_s)) && ok;
        editor->setContentDocuments(true);
        settle(window);
        return finish(window, saveGrab(window, out.filePath(u"formats-all.png"_s)) && ok);
    }
    if (args.contains(u"--wsl-folders"_s)) {
        bool saved = true;
        const auto check = [](bool condition, const char* message) {
            if (!condition)
                qWarning("WSL folders: %s", message);
        };
        const int count = editor->shares().size();
        check(!editor->addShare(u"\"\\\\wsl$\\Ubuntu-24.04\\home\\me\\项目\""_s).isEmpty(),
            "the second WSL host alias was not recognized as the same folder");
        check(editor->shares().size() == count, "a duplicate WSL folder was added");
        check(editor->addShare(u"\\\\wsl.localhost\\Ubuntu-24.04\\home\\me\\Case"_s).isEmpty(), "adding Case failed");
        check(editor->addShare(u"\\\\wsl.localhost\\Ubuntu-24.04\\home\\me\\case"_s).isEmpty(), "adding case failed");
        check(editor->shares().size() == count + 2, "case-sensitive folders were merged");
        editor->removeShare(count + 1);
        editor->removeShare(count);
        const auto stopped = editor->shares().last().toMap();
        check(stopped.value(u"startable"_s).toBool() && !stopped.value(u"signIn"_s).toBool(), "a stopped WSL folder must offer Start, never Sign in");
        QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(u"scope"_s)), Q_ARG(QVariant, QVariant(3))); // 搜索范围 › 网络与 WSL
        window->setWidth(args.contains(u"--compact"_s) ? 760 : 920);
        window->setHeight(args.contains(u"--compact"_s) ? 420 : 780);
        settle(window, 3);
        saved = saveGrab(window, out.filePath(u"wsl-stopped.png"_s)) && saved;
        editor->setShareStatuses({
            shareStatus(shareOnline, ShareIndexer::State::Online, share::Problem::None, 48213),
            shareStatus(shareSignIn, ShareIndexer::State::Problem, share::Problem::NeedsSignIn, 0),
            shareStatus(shareWsl, ShareIndexer::State::Online, share::Problem::None, 1234),
        });
        check(!editor->shares().last().toMap().value(u"startable"_s).toBool(), "a running WSL folder still offers Start");
        settle(window, 3);
        saved = saveGrab(window, out.filePath(u"wsl-online.png"_s)) && saved;
        if (args.contains(u"--compact"_s)) {
            flick->setProperty("contentY", std::max(0.0, flick->property("contentHeight").toDouble() - flick->property("height").toDouble()));
            settle(window, 3);
            saved = saveGrab(window, out.filePath(u"wsl-bottom.png"_s)) && saved;
        }
        return finish(window, saved);
    }

    // A file type dragged down two places by its grip (FileTypesSection), on a
    // page that scrolls: the drag is the row's, not the page's. A page taking
    // a drag up or down over scrolled instead and left the row where it was.
    if (args.contains(u"--file-type-drag"_s)) {
        bool ok = true;
        const auto check = [&](bool condition, const QString& message) {
            say((condition ? u"ok: "_s : u"FAILED: "_s) + message);
            ok = condition && ok;
        };
        QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(window->property("resultsPage").toInt())),
            Q_ARG(QVariant, QVariant(3))); // 结果 › 文件类型
        window->setWidth(760);
        window->setHeight(420); // the supported minimum: the page scrolls
        settle(window, 3);
        // The handle: the item the DragHandler is in (Repeater rows are in the visual tree only).
        std::function<QQuickItem*(QQuickItem*, const QString&)> handleOf = [&](QQuickItem* item, const QString& name) -> QQuickItem* {
            for (QObject* child : item->children())
                if (child->objectName() == name)
                    return item;
            for (QQuickItem* inner : item->childItems())
                if (QQuickItem* found = handleOf(inner, name))
                    return found;
            return nullptr;
        };
        const auto nameAt = [&](int row) {
            QQuickItem* item = visualNamed(window->contentItem(), u"fileTypeRow_%1"_s.arg(row));
            QVariant data = item ? item->property("modelData") : QVariant();
            if (data.metaType() == QMetaType::fromType<QJSValue>())
                data = data.value<QJSValue>().toVariant();
            return data.toMap().value(u"name"_s).toString();
        };
        QQuickItem* grip = handleOf(window->contentItem(), u"fileTypeGrip_0"_s);
        auto* content = flick ? qvariant_cast<QQuickItem*>(flick->property("contentItem")) : nullptr;
        if (!grip || !content) {
            check(false, u"the first file type's handle and the page"_s);
            return finish(window, false);
        }
        // The handle in the middle of the page, room to scroll either way.
        const qreal handleY = grip->mapToItem(content, QPointF(0, grip->height() / 2)).y();
        flick->setProperty("contentY", std::clamp(handleY - flick->property("height").toReal() / 2, 1.0,
                                                  flick->property("contentHeight").toReal() - flick->property("height").toReal() - 1));
        settle(window, 2);
        const QString first = nameAt(0);
        const QString third = nameAt(2);
        const qreal pageAt = flick->property("contentY").toReal();
        const QQuickItem* row = visualNamed(window->contentItem(), u"fileTypeRow_0"_s);
        const qreal down = 2.6 * (row->height() + 6); // past the middle of the third row
        const QPointF from = grip->mapToScene(QPointF(grip->width() / 2, grip->height() / 2));
        systemMouse(window, QEvent::MouseMove, from);
        systemMouse(window, QEvent::MouseButtonPress, from);
        for (int step = 1; step <= 10; ++step) {
            systemMouse(window, QEvent::MouseMove, from + QPointF(0, down * step / 10));
            pump(15);
        }
        systemMouse(window, QEvent::MouseButtonRelease, from + QPointF(0, down));
        settle(window, 3);
        const qreal pageMoved = flick->property("contentY").toReal() - pageAt;
        check(qFuzzyIsNull(std::round(pageMoved)), u"the page stayed where it was (moved %1 px)"_s.arg(pageMoved));
        check(!first.isEmpty() && nameAt(2) == first && nameAt(1) == third,
            u"%1 went from the first place to the third (%2, %3, %4)"_s.arg(first, nameAt(0), nameAt(1), nameAt(2)));
        ok = saveGrab(window, out.filePath(u"file-type-drag.png"_s)) && ok;
        return finish(window, ok);
    }

    // A key of 结果行按钮 (RowActionsEditor) dragged two places on, the hand
    // wandering down a little on the way, on a page that scrolls: the key's
    // drag, not the page's (as with the screenshot settings' toolbar keys).
    if (args.contains(u"--row-action-drag"_s)) {
        bool ok = true;
        const auto check = [&](bool condition, const QString& message) {
            say((condition ? u"ok: "_s : u"FAILED: "_s) + message);
            ok = condition && ok;
        };
        QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(window->property("resultsPage").toInt())),
            Q_ARG(QVariant, QVariant(1))); // 结果 › 结果行按钮
        window->setWidth(760);
        window->setHeight(420); // the supported minimum: the page scrolls
        settle(window, 3);
        const QStringList before = editor->property("rowActions").toStringList();
        QQuickItem* key = before.isEmpty() ? nullptr : visualNamed(window->contentItem(), u"rowActionKey_"_s + before.first());
        auto* content = flick ? qvariant_cast<QQuickItem*>(flick->property("contentItem")) : nullptr;
        if (before.size() < 3 || !key || !content) {
            check(false, u"three keys shown and the page (%1)"_s.arg(before.join(u',')));
            return finish(window, false);
        }
        const qreal keyY = key->mapToItem(content, QPointF(0, key->height() / 2)).y();
        flick->setProperty("contentY", std::clamp(keyY - flick->property("height").toReal() / 2, 1.0,
                                                  flick->property("contentHeight").toReal() - flick->property("height").toReal() - 1));
        settle(window, 2);
        const qreal pageAt = flick->property("contentY").toReal();
        const QPointF from = key->mapToScene(QPointF(key->width() / 2, key->height() / 2));
        const QQuickItem* third = visualNamed(window->contentItem(), u"rowActionKey_"_s + before.at(2));
        const QPointF to = third->mapToScene(QPointF(third->width() * 0.75, third->height() / 2));
        systemMouse(window, QEvent::MouseMove, from);
        systemMouse(window, QEvent::MouseButtonPress, from);
        for (int step = 1; step <= 10; ++step) { // down 14 px half way, back up by the end
            const qreal wander = 14 * std::sin(std::numbers::pi * step / 10);
            systemMouse(window, QEvent::MouseMove, from + (to - from) * (step / 10.0) + QPointF(0, wander));
            pump(15);
        }
        systemMouse(window, QEvent::MouseButtonRelease, to);
        settle(window, 3);
        const QStringList after = editor->property("rowActions").toStringList();
        const qreal pageMoved = flick->property("contentY").toReal() - pageAt;
        check(qFuzzyIsNull(std::round(pageMoved)), u"the page stayed where it was (moved %1 px)"_s.arg(pageMoved));
        check(after.indexOf(before.first()) >= 2, u"%1 went two places on (%2 -> %3)"_s.arg(before.first(), before.join(u','), after.join(u',')));
        ok = saveGrab(window, out.filePath(u"row-action-drag.png"_s)) && ok;
        return finish(window, ok);
    }

    // GitHub #609: a clipboard history of tens of thousands of entries and
    // the display process (--clipboard-display-rows [--clip-count N]). The
    // real helper, its window never shown: the list is as long as the
    // history, only its top and the rows around the view are sent, and
    // going to the end brings those rows.
    if (args.contains(u"--clipboard-display-rows"_s)) {
        bool ok = true;
        const auto check = [&](bool condition, const QString& message) {
            say((condition ? u"ok: "_s : u"FAILED: "_s) + message);
            ok = condition && ok;
        };
        const int entries = std::max(1000, valueAfter(args, u"--clip-count").toInt());
        QTemporaryDir clipProfile;
        ClipStore store(clipProfile.filePath(u"clipboard"_s));
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        check(store.open(now), u"a history of its own"_s);
        ClipStore::Limits unlimited;
        unlimited.maxItems = 0;
        unlimited.maxDays = 0;
        store.setLimits(unlimited, now);
        // Build the long history in one batch. Adding 60,000 entries to
        // the front one at a time made setup dominate the actual probe.
        std::vector<ClipImportItem> history(entries);
        for (int i = 0; i < entries; ++i) {
            auto& clip = history[static_cast<std::size_t>(i)];
            clip.text = u"display rows entry %1"_s.arg(i);
            clip.source = u"Display probe"_s;
            clip.created = clip.used = now - (entries - i) * 1000LL;
        }
        check(store.importClips(std::move(history), u"Display probe"_s).added == entries, u"fixture imported"_s);
        store.flush();
        ClipboardWatcher watcher({}, {});
        Clipboard clipboard(&store, &watcher);
        clipboard.setQuery(QString());
        check(clipboard.items()->count() == entries, u"%1 entries listed"_s.arg(clipboard.items()->count()));
        check(DisplayRows().roleNames() == clipboard.items()->roleNames(), u"both processes expose the same row roles"_s);
        Placement placement(clipProfile.filePath(u"placement.ini"_s), u"Clipboard"_s);
        ClipboardDisplay display(&clipboard, window, &placement, true);
        display.start();
        QElapsedTimer deadline;
        deadline.start();
        while (!display.ready() && deadline.elapsed() < 6000)
            pump(25);
        check(display.ready(), u"the display process is there"_s);
        QString output = display.probeOutput();
        QElapsedTimer shown;
        shown.start();
        check(display.show(), u"the list sent as the window opens"_s);
        say(u"sending the list took %1 ms"_s.arg(shown.elapsed()));
        check(shown.elapsed() < 1000, u"it does not take the time of the whole list"_s);
        const auto told = [&](const QString& line, int ms) {
            QElapsedTimer wait;
            wait.start();
            while (wait.elapsed() < ms) {
                pump(25);
                output += display.probeOutput();
                if (output.contains(line))
                    return true;
            }
            return false;
        };
        using namespace clipdisplay;
        const Spans top = spans(entries, 0);
        const int topHeld = (top.head.to - top.head.from) + (top.around.to - top.around.from);
        check(told(u"clipboard-display-rows: count=%1 held=%2 holds-last=0"_s.arg(entries).arg(topHeld), 3000),
            u"the display's list is %1 long and holds %2 rows"_s.arg(entries).arg(topHeld));
        // To the end, as its user scrolls there.
        display.event(u"probeShowRow"_s, {entries - 1});
        check(told(u"clipboard-display-rows-wanted: "_s, 3000), u"rows it does not hold are asked for"_s);
        check(told(u"holds-last=1"_s, 3000), u"the rows at the end came"_s);
        display.event(u"probeShowRow"_s, {entries - 1});
        check(told(u"clipboard-display-delegate: %1 ready"_s.arg(entries - 1), 3000),
            u"the last row has a live delegate with the right id and accessible text"_s);
        // A new copy: the list starts over, one longer.
        ClipCapture more;
        more.text = u"display rows entry, new"_s;
        more.source = u"Display probe"_s;
        store.add(more, now);
        clipboard.setQuery(u"x"_s);
        clipboard.setQuery(QString());
        check(told(u"clipboard-display-rows: count=%1 "_s.arg(entries + 1), 3000), u"a new entry makes it one longer"_s);
        // A search: as long as what is found.
        clipboard.setQuery(u"entry 123"_s);
        const int found = clipboard.items()->count();
        check(found > 0 && found < entries && told(u"clipboard-display-rows: count=%1 "_s.arg(found), 3000),
            u"a search lists the %1 found"_s.arg(found));
        clipboard.trigger(0, Clipboard::EditText);
        check(told(u"clipboard-display-edit: first row"_s, 3000), u"the text edit request reached the display"_s);
        check(!output.contains(u"Cannot create delegate") && !output.contains(u"no signal of the target matches"),
            u"the display created the rows and connected the panel signals"_s);
        say(output);
        DWORD cloaked = 0;
        check(!display.handle() || (::DwmGetWindowAttribute(display.handle(), DWMWA_CLOAKED, &cloaked, sizeof cloaked) == S_OK && cloaked != 0),
            u"its window stayed out of sight"_s);
        display.hide();
        return finish(window, ok);
    }

    // Every page, every tab: the window as tall as the page, so the
    // picture has all of it.
    bool saved = true;
    bool onePage = false;
    const int wantedPage = valueAfter(args, u"--page").toInt(&onePage);
    for (int page = 0; page < pages.size(); ++page) {
        if (args.contains(u"--command-form"_s) || args.contains(u"--keys-form"_s))
            break;
        if ((onePage && page != wantedPage) || (args.contains(u"--web-favorites"_s) && page != favoritesPage))
            continue;
        const QVariantList pageTabs = tabs.value(page).toList();
        const int count = std::max<int>(1, static_cast<int>(pageTabs.size()));
        for (int tab = 0; tab < count; ++tab) {
            const QString title = pages[page].toMap().value(u"title"_s).toString() + (pageTabs.isEmpty() ? QString() : u" / "_s + pageTabs[tab].toString());
            QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(page)), Q_ARG(QVariant, QVariant(tab)));
            if (page == pluginsPage && tab == 0 && args.contains(u"--open"_s)) { // one plugin opened (翻译: settings, permissions), 粘贴为文件's 设置 unfolded
                if (QObject* section = partOf(window, pluginsPage, "pluginsSection"))
                    QMetaObject::invokeMethod(section, "expandAt", Q_ARG(QVariant, QVariant(1)));
                if (auto* paste = window->findChild<QQuickItem*>(u"pasteFileSettingsCard"_s))
                    paste->setProperty("expanded", true);
                else
                    qWarning("preview: no 粘贴为文件 card on the 插件 page");
            }
            // --favorites-by name|modified|type|size: 收藏夹 pictured sorted, its caret on (GitHub #397);
            // back to the order of before once grabbed, for the checks after the pages.
            const QString favoritesBy = page == favoritesPage ? valueAfter(args, u"--favorites-by") : QString();
            if (!favoritesBy.isEmpty()) {
                editor->favorites()->sortBy(favoritesBy);
                QElapsedTimer waited;
                waited.start();
                while (favorites.sort() == FavoriteSort::None && waited.elapsed() < 5000)
                    pump(50);
                if (favorites.sort() == FavoriteSort::None)
                    qWarning("preview: --favorites-by %s did not sort the favorites", qUtf8Printable(favoritesBy));
            }
            window->setHeight(baseHeight);
            settle(window, 3);
            int height = baseHeight;
            if (page != gleaningPage) { // the warm page is one screen of its own
                const int needed = static_cast<int>(std::ceil(flick->property("contentHeight").toReal() + flick->property("y").toReal()));
                height = std::max(baseHeight, needed);
                window->setHeight(height);
                settle(window, 3);
            } else {
                pump(3600); // the avatar's greeting (AuthorClock) has played out
            }
            pump(400); // the sliding marker, the asynchronous icons
            const QString file = out.filePath(u"p%1-t%2.png"_s.arg(page, 2, 10, u'0').arg(tab));
            say(u"page %1 tab %2 (%3): window %4x%5 asked %6, current %7/%8, content %9"_s.arg(page).arg(tab).arg(title)
                    .arg(window->width()).arg(window->height()).arg(height).arg(window->property("currentPage").toInt())
                    .arg(window->property("currentTab").toInt()).arg(flick->property("contentHeight").toReal()));
            if (window->property("currentPage").toInt() != page || window->property("currentTab").toInt() != tab)
                qWarning("preview: showPage(%d, %d) did not land there", page, tab);
            if (window->height() != height)
                qWarning("preview: the window is %d high, not %d", window->height(), height);
            if (tree)
                writeTree(window, file + u".tree.txt"_s);
            choicesPastTheirRows(window->contentItem(), title);
            choicesOffTheirWords(window->contentItem(), title);
            saved = saveGrab(window, file) && saved;
            if (!favoritesBy.isEmpty())
                favorites.restoreOrder();
            // --hover x,y (logical): the pointer resting there, as a second picture.
            if (const QStringList at = valueAfter(args, u"--hover").split(u','); at.size() == 2) {
                const QPointF point(at[0].toDouble(), at[1].toDouble());
                QMouseEvent move(QEvent::MouseMove, point, window->mapToGlobal(point), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(window, &move);
                pump(400); // past the hover fade
                saved = saveGrab(window, out.filePath(u"p%1-t%2-hover.png"_s.arg(page, 2, 10, u'0').arg(tab))) && saved;
                QMouseEvent away(QEvent::MouseMove, QPointF(-50, -50), window->mapToGlobal(QPointF(-50, -50)), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(window, &away);
                pump(400);
            }
            if (page == window->property("integrationPage").toInt() && tab == 1) { // 系统整合 › 文件管理器
                QObject* toggle = visualNamed(window->contentItem(), u"opusTypingToggle"_s);
                const bool explorerBefore = editor->explorerTyping();
                if (!toggle) {
                    qWarning("preview: Opus typing toggle missing");
                } else {
                    for (const bool enabled : {true, false}) {
                        QMetaObject::invokeMethod(toggle, "toggled", Q_ARG(bool, enabled));
                        settle(window, 2);
                        Settings read;
                        read.load();
                        if (editor->opusTyping() != enabled || read.opusTyping != enabled
                            || toggle->property("checked").toBool() != enabled || read.explorerTyping != explorerBefore)
                            qWarning("preview: Opus typing did not save independently or update its binding");
                    }
                    say(u"Opus typing setting: actual QML toggle, editor and isolated settings checked"_s);
                }
            }
            if (page == window->property("resultsPage").toInt() && tab == 1) { // 结果列表 › 显示与预览
                QObject* choice = visualNamed(window->contentItem(), u"favoriteFolderTabChoice"_s);
                if (!choice) {
                    qWarning("preview: favorite folder Tab choice missing");
                } else {
                    for (const bool enabled : {true, false}) {
                        if (!QMetaObject::invokeMethod(choice, "activated", Q_ARG(int, enabled ? 1 : 0)))
                            qWarning("preview: favorite folder Tab choice could not be activated");
                        settle(window, 2);
                        Settings read;
                        read.load();
                        if (editor->tabEntersFavoriteFolder() != enabled || read.tabEntersFavoriteFolder != enabled
                            || choice->property("current").toInt() != int(enabled))
                            qWarning("preview: favorite folder Tab choice did not save or update its binding");
                    }
                    say(u"favorite folder Tab setting: real QML control, editor and isolated settings round trip checked"_s);
                }
                QObject* sizeToggle = visualNamed(window->contentItem(), u"showFileSizeToggle"_s);
                if (!sizeToggle) {
                    qWarning("preview: file size toggle missing");
                } else {
                    for (const bool enabled : {true, false}) {
                        if (!QMetaObject::invokeMethod(sizeToggle, "toggled", Q_ARG(bool, enabled)))
                            qWarning("preview: file size toggle could not be activated");
                        settle(window, 2);
                        Settings read;
                        read.load();
                        if (editor->showFileSize() != enabled || read.showFileSize != enabled
                            || sizeToggle->property("checked").toBool() != enabled)
                            qWarning("preview: file size toggle did not save or update its binding");
                    }
                    say(u"file size setting: real QML control, editor and isolated settings round trip checked"_s);
                }
            }
        }
    }

    // A favorite's form open, as the launcher's 编辑收藏 opens it.
    if (!onePage) {
        QMetaObject::invokeMethod(window, "showFavoritesPage", Q_ARG(QVariant, QVariant(favorites.items().constFirst().path)));
        window->setHeight(baseHeight);
        settle(window, 3);
        pump(300);
        if (window->property("currentPage").toInt() != favoritesPage)
            qWarning("preview: showFavoritesPage() did not land on the 收藏夹 page");
        saved = saveGrab(window, out.filePath(u"favorite-form.png"_s)) && saved;
        QMetaObject::invokeMethod(window, "showFavoritesPage", Q_ARG(QVariant, QVariant(favorites.items().constLast().path)));
        settle(window, 3);
        pump(300);
        saved = saveGrab(window, out.filePath(u"command-form.png"_s)) && saved;
        flick->setProperty("contentY", std::max(0.0, flick->property("contentHeight").toDouble()
            - flick->property("height").toDouble()));
        settle(window, 3);
        saved = saveGrab(window, out.filePath(u"command-form-bottom.png"_s)) && saved;
        // 收藏夹 › 添加快捷键: the form as a hand fills it in, its recorder
        // given Ctrl+Shift+N, saved; its row, and its form as 编辑 opens it.
        if (args.contains(u"--keys-form"_s)) {
            QObject* section = partOf(window, favoritesPage, "favoritesSection");
            if (!section) {
                qWarning("preview: favorites section missing");
                return finish(window, false);
            }
            section->setProperty("editing", -1);
            section->setProperty("addingKeys", true);
            flick->setProperty("contentY", 0);
            settle(window, 3);
            saved = saveGrab(window, out.filePath(u"keys-new.png"_s)) && saved;
            QObject* form = visualNamed(qobject_cast<QQuickItem*>(section), u"favoriteForm"_s);
            auto* recorder = form ? form->findChild<QQuickItem*>(u"favoriteKeysRecorder"_s) : nullptr;
            QObject* name = form ? form->findChild<QObject*>(u"favoriteName"_s) : nullptr;
            QObject* keyword = form ? form->findChild<QObject*>(u"favoriteKeyword"_s) : nullptr;
            QObject* commandBox = form ? form->findChild<QObject*>(u"favoriteCommand"_s) : nullptr;
            if (!recorder || !name || !keyword || !commandBox) {
                qWarning("preview: shortcut form fields missing");
                return finish(window, false);
            }
            if (!recorder->isVisible() || commandBox->property("visible").toBool())
                qWarning("preview: the shortcut form shows a command line, or no recorder");
            name->setProperty("text", u"新建文件夹"_s);
            keyword->setProperty("text", u"xj"_s);
            recorder->forceActiveFocus(Qt::MouseFocusReason); // clicked
            settle(window, 2);
            const bool recording = section->property("recordingKeys").toBool() && editor->recordingHotkey();
            saved = saveGrab(window, out.filePath(u"keys-recording.png"_s)) && saved;
            const auto press = [&](int code, Qt::KeyboardModifiers modifiers) {
                QKeyEvent down(QEvent::KeyPress, code, modifiers);
                QKeyEvent up(QEvent::KeyRelease, code, modifiers);
                QCoreApplication::sendEvent(window, &down);
                QCoreApplication::sendEvent(window, &up);
                settle(window, 1);
            };
            press(Qt::Key_Control, Qt::ControlModifier); // a modifier alone records nothing
            const bool waited = form->property("keys").toString().isEmpty() && section->property("recordingKeys").toBool();
            press(Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
            const QString recorded = form->property("keys").toString();
            const bool stopped = !section->property("recordingKeys").toBool() && !editor->recordingHotkey();
            say(u"shortcut form: recording %1 (the window takes the keyboard), a modifier alone waited %2, recorded \"%3\", stopped %4"_s
                    .arg(recording).arg(waited).arg(recorded).arg(stopped));
            if (!recording || !waited || recorded != u"Ctrl+Shift+N"_s || !stopped)
                qWarning("preview: the shortcut's recorder did not record Ctrl+Shift+N as a hand presses it");
            saved = saveGrab(window, out.filePath(u"keys-filled.png"_s)) && saved;
            const qsizetype before = favorites.items().size();
            QMetaObject::invokeMethod(form, "save");
            settle(window, 3);
            if (favorites.items().size() != before + 1 || section->property("addingKeys").toBool()) {
                qWarning("preview: the shortcut form did not save and close");
                return finish(window, false);
            }
            const Favorite added = favorites.items().constLast();
            if (!added.pressesKeys() || added.command != u"winshun:keys/Ctrl+Shift+N"_s || added.keyword != u"xj"_s)
                qWarning("preview: the shortcut was saved as %s", qPrintable(added.command));
            flick->setProperty("contentY", std::max(0.0, flick->property("contentHeight").toDouble()
                - flick->property("height").toDouble()));
            settle(window, 3);
            saved = saveGrab(window, out.filePath(u"keys-row.png"_s)) && saved;
            section->setProperty("editing", static_cast<int>(favorites.items().size() - 1));
            settle(window, 3);
            flick->setProperty("contentY", std::max(0.0, flick->property("contentHeight").toDouble()
                - flick->property("height").toDouble()));
            settle(window, 3);
            saved = saveGrab(window, out.filePath(u"keys-edit.png"_s)) && saved;
            form = visualNamed(qobject_cast<QQuickItem*>(section), u"favoriteForm"_s);
            recorder = form ? form->findChild<QQuickItem*>(u"favoriteKeysRecorder"_s) : nullptr;
            if (!recorder || recorder->property("hotkey").toString() != u"Ctrl+Shift+N"_s)
                qWarning("preview: the shortcut's form does not show its keys again");
            section->setProperty("editing", -1);
            favorites.remove(added.path);
            return finish(window, saved);
        }
        // 收藏夹 › 添加网址 (--web-favorites): an address as one types it, kept with
        // https and named by its page (a stand-in reader), its form to change
        // it, links as a browser drops them, the same page refused twice.
        if (args.contains(u"--web-favorites"_s)) {
            QObject* section = partOf(window, favoritesPage, "favoritesSection");
            if (!section) {
                qWarning("preview: favorites section missing");
                return finish(window, false);
            }
            webfavorites::setPageReader([](const QString& url) {
                linkpage::Page page;
                if (url.contains(u"zhihu"))
                    page.title = u"知乎 - 有问题，就会有答案"_s;
                return page;
            });
            const auto restoreReader = qScopeGuard([] { webfavorites::setPageReader({}); });
            const auto say_ = [&](const char* what) {
                qWarning("preview: web favorites: %s", what);
            };
            const auto waitFor = [&](const auto& ready, int ms) {
                QElapsedTimer timer;
                timer.start();
                while (!ready() && timer.elapsed() < ms)
                    pump(50);
                return ready();
            };
            const auto top = [&] {
                flick->setProperty("contentY", 0.0);
                settle(window, 3);
            };
            const qsizetype before = favorites.items().size();
            window->setHeight(1500); // the form and the list both in the picture
            section->setProperty("editing", -1);
            section->setProperty("addingAddress", true);
            settle(window, 3);
            auto* sectionItem = qobject_cast<QQuickItem*>(section);
            QQuickItem* form = visualNamed(sectionItem, u"favoriteForm"_s);
            QQuickItem* address = form ? visualNamed(form, u"favoriteAddress"_s) : nullptr;
            if (!address) {
                say_("no address field in the add form");
                return finish(window, false);
            }
            address->setProperty("text", u"zhihu.com"_s);
            if (!waitFor([&] { return !form->property("pageTitle").toString().isEmpty(); }, 3000))
                say_("the page's title did not reach the form");
            pump(3000); // the site's icon (the real one, from the network)
            top();
            saved = saveGrab(window, out.filePath(u"web-favorite-add.png"_s)) && saved;
            QMetaObject::invokeMethod(form, "save");
            settle(window, 3);
            const Favorite added = favorites.items().size() == before + 1 ? favorites.items().last() : Favorite();
            if (added.command != u"https://zhihu.com"_s || added.name != u"知乎 - 有问题，就会有答案"_s)
                say_("the address was not kept as typed with its page's title");
            auto* settings = editor->favorites();
            if (settings->saveAddress(-1, {}, {}, u"https://zhihu.com/"_s).isEmpty())
                say_("the same page was kept twice");
            if (settings->saveAddress(-1, {}, {}, u"这不是网址"_s).isEmpty())
                say_("words were kept as an address");
            // Dropped on the window as a browser drags them: its drop target
            // takes them on this page and hands them to 收藏夹.
            auto* target = window->findChild<FileDropTarget*>();
            const auto drop = [&](const QString& url, const QString& title) {
                const auto data = draggedLink(url, title);
                if (!target || !data || target->take(data.Get(), {0, 0}, DROPEFFECT_COPY | DROPEFFECT_LINK) != DROPEFFECT_LINK)
                    say_("the window did not take a browser's link");
                settle(window, 3);
            };
            drop(u"https://github.com/LingCore/WinShun"_s, u"LingCore/WinShun：Windows 上的快速启动器"_s);
            drop(u"https://www.bilibili.com/"_s, {});
            if (favorites.items().size() != before + 3 || favorites.items().last().name != u"bilibili.com"_s)
                say_("the dropped links were not kept");
            settings->addLink(u"https://www.bilibili.com"_s, {});
            if (favorites.items().size() != before + 3)
                say_("a dropped link already kept was added again");
            pump(3000);
            flick->setProperty("contentY", std::max(0.0, flick->property("contentHeight").toDouble()
                - flick->property("height").toDouble()));
            settle(window, 3);
            saved = saveGrab(window, out.filePath(u"web-favorites.png"_s)) && saved;
            section->setProperty("editing", static_cast<int>(before));
            settle(window, 3);
            flick->setProperty("contentY", std::max(0.0, flick->property("contentHeight").toDouble()
                - flick->property("height").toDouble()));
            settle(window, 3);
            saved = saveGrab(window, out.filePath(u"web-favorite-form.png"_s)) && saved;
            section->setProperty("editing", -1);
            // As an administrator's window says it: no links dragged in.
            section->setProperty("linksDroppable", false);
            top();
            saved = saveGrab(window, out.filePath(u"web-favorites-elevated.png"_s)) && saved;
            return finish(window, saved);
        }

        if (args.contains(u"--command-form"_s)) {
            if (QObject* section = partOf(window, favoritesPage, "favoritesSection")) {
                section->setProperty("editing", -1);
                section->setProperty("addingCommand", true);
                flick->setProperty("contentY", 0);
                settle(window, 3);
                QQuickItem* form = visualNamed(qobject_cast<QQuickItem*>(section), u"favoriteForm"_s);
                if (form) // the rows above it fill the window
                    flick->setProperty("contentY", std::max(0.0, form->mapToItem(flick->property("contentItem").value<QQuickItem*>(), QPointF()).y() - 16));
                settle(window, 3);
                saved = saveGrab(window, out.filePath(u"command-new.png"_s)) && saved;
                QObject* name = form ? form->findChild<QObject*>(u"favoriteName"_s) : nullptr;
                QObject* keyword = form ? form->findChild<QObject*>(u"favoriteKeyword"_s) : nullptr;
                QObject* commandBox = form ? form->findChild<QObject*>(u"favoriteCommand"_s) : nullptr;
                if (name && keyword && commandBox) {
                    name->setProperty("text", u"Preview command"_s);
                    keyword->setProperty("text", u"preview-command"_s);
                    commandBox->setProperty("text", u"notepad.exe {query}"_s);
                    saved = previewCommandIcons(window, editor, favorites, section, out) && saved;
                    section->setProperty("addingCommand", true);
                    settle(window, 3);
                    form = visualNamed(qobject_cast<QQuickItem*>(section), u"favoriteForm"_s);
                    name = form ? form->findChild<QObject*>(u"favoriteName"_s) : nullptr;
                    keyword = form ? form->findChild<QObject*>(u"favoriteKeyword"_s) : nullptr;
                    commandBox = form ? form->findChild<QObject*>(u"favoriteCommand"_s) : nullptr;
                    if (!name || !keyword || !commandBox)
                        return finish(window, false);
                    name->setProperty("text", u"Preview command"_s);
                    keyword->setProperty("text", u"preview-command"_s);
                    commandBox->setProperty("text", u"notepad.exe {query}"_s);
                    QMetaObject::invokeMethod(form, "save");
                    if (favorites.items().size() != 5 || section->property("addingCommand").toBool())
                        qWarning("preview: form did not save and close");
                    else
                        favorites.remove(favorites.items().constLast().path);
                } else {
                    qWarning("preview: command form fields missing");
                }
                section->setProperty("addingCommand", false);
                if (favorites.items().size() != 4)
                    qWarning("preview: cancelling the form added a command");
            } else {
                qWarning("preview: favorites section missing");
            }
            return finish(window, saved);
        }
    }

    // The settings search, the pictures too (checkSettingsSearch).
    saved = checkSettingsSearch(window, input, settingsSearch, args, baseHeight, out, true, saved, onePage ? wantedPage : -1) && saved;
    const int scopePage = window->property("scopePage").toInt();
    const int resultsPage = window->property("resultsPage").toInt();
    const int integrationPage = window->property("integrationPage").toInt();

    // Cross-page SettingsLinkRow jumps and 快捷键 › 按键一览: every jump lands on
    // the expected page and tab, scrolls its target into view, and restores cleanly.
    if (!onePage) {
        const int generalPage = window->property("generalPage").toInt();
        const int keysPage = window->property("keysPage").toInt();
        const int appearancePage = window->property("appearancePage").toInt();
        const int clipboardPage = window->property("clipboardPage").toInt();
        struct LinkCheck {
            int fromPage;
            int fromTab;
            const char* objectName;
            const char* method;
            int expectedPage;
            int expectedTab;
        };
        const LinkCheck links[] = {
            {favoritesPage, 0, "favoritesFolderMenuLink", "trigger", integrationPage, 2},
            {favoritesPage, 0, "favoritesLauncherLink", "trigger", resultsPage, 1},
            {integrationPage, 2, "folderMenuManageFavoritesButton", "clicked", favoritesPage, 0},
            {keysPage, 0, "keysClipboardLink", "trigger", clipboardPage, 1},
            {keysPage, 0, "keysFolderMenuLink", "trigger", integrationPage, 2},
            {keysPage, 0, "keysWinSLink", "trigger", integrationPage, 0},
            {appearancePage, 0, "appearanceClipboardSizeLink", "trigger", clipboardPage, 0},
            {scopePage, 2, "scopeIndexFolderLink", "trigger", generalPage, 0},
            {clipboardPage, 1, "clipboardLetterJumpLink", "trigger", resultsPage, 2},
        };
        for (const LinkCheck& link : links) {
            QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(link.fromPage)), Q_ARG(QVariant, QVariant(link.fromTab)));
            settle(window, 2);
            QQuickItem* control = visualNamed(window->contentItem(), QString::fromLatin1(link.objectName));
            if (!control) {
                qWarning("preview: link '%s' missing on page %d tab %d", link.objectName, link.fromPage, link.fromTab);
                continue;
            }
            if (!QMetaObject::invokeMethod(control, link.method))
                qWarning("preview: link '%s' could not invoke %s", link.objectName, link.method);
            settle(window, 3);
            const int landedPage = window->property("currentPage").toInt();
            const int landedTab = window->property("currentTab").toInt();
            if (landedPage != link.expectedPage || landedTab != link.expectedTab)
                qWarning("preview: link '%s' went to page %d tab %d, expected %d/%d",
                    link.objectName, landedPage, landedTab, link.expectedPage, link.expectedTab);
        }
        // Smart contextual target from 收藏夹 when folder menu is turned off: lands on the main switch.
        const bool menuWasOn = editor->folderMenu();
        editor->setFolderMenu(false);
        QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(favoritesPage)), Q_ARG(QVariant, QVariant(0)));
        settle(window, 2);
        if (QQuickItem* link = visualNamed(window->contentItem(), u"favoritesFolderMenuLink"_s)) {
            if (link->property("targetPart").toString() != u"folderMenuRow"_s)
                qWarning("preview: favoritesFolderMenuLink targetPart when off was '%s'",
                    qUtf8Printable(link->property("targetPart").toString()));
        }
        editor->setFolderMenu(menuWasOn);
        // 按键一览 reflects Win+V, Win+S, and folderMenuHotkey.
        const bool winVBefore = editor->clipboardWinV();
        const bool winSBefore = editor->taskbarWinS();
        const QString fmKeyBefore = editor->folderMenuHotkey();
        editor->setClipboardWinV(true);
        editor->setTaskbarWinS(true);
        editor->setFolderMenuHotkey(u"Ctrl+Alt+D"_s);
        settle(window, 2);
        const QVariantList sections = window->property("shortcutSections").toList();
        bool sawWinS = false, sawWinV = false, sawFolderMenu = false;
        for (const QVariant& secVar : sections) {
            for (const QVariant& rowVar : secVar.toMap().value(u"rows"_s).toList()) {
                const QString keys = rowVar.toMap().value(u"keys"_s).toString();
                if (keys.contains(u"Win+S"_s)) sawWinS = true;
                if (keys.contains(u"Win+V"_s)) sawWinV = true;
                if (keys == u"Ctrl+Alt+D"_s) sawFolderMenu = true;
            }
        }
        if (!sawWinS || !sawWinV || !sawFolderMenu)
            qWarning("preview: shortcutSections missing global keys (Win+S=%d Win+V=%d folderMenu=%d)",
                int(sawWinS), int(sawWinV), int(sawFolderMenu));
        editor->setClipboardWinV(winVBefore);
        editor->setTaskbarWinS(winSBefore);
        editor->setFolderMenuHotkey(fmKeyBefore);
        // PluginSettings::canShowSettings distinguishes healthy standalone-settings cards from crashed/missing/windowless ones.
        if (PluginSettings* ps = editor->plugins()) {
            const bool healthy = ps->canShowSettings(u"winshun.web"_s);
            const bool noWindow = ps->canShowSettings(u"lingcore.kill"_s);
            const bool crashed = ps->canShowSettings(u"winshun.tools"_s);
            const bool missing = ps->canShowSettings(u"nonexistent.plugin"_s);
            if (!healthy || noWindow || crashed || missing)
                qWarning("preview: canShowSettings unexpected (healthy=%d noWindow=%d crashed=%d missing=%d)",
                    int(healthy), int(noWindow), int(crashed), int(missing));
        }
        // 序号提示 stays accessible whenever either number keys or 字母直达 is enabled.
        {
            const QString numKeysBefore = editor->numberKeys();
            const QString clipNumKeysBefore = editor->clipboardNumberKeys();
            const bool jumpBefore = editor->letterJump();
            editor->setNumberKeys(u"off"_s);
            editor->setClipboardNumberKeys(u"off"_s);
            editor->setLetterJump(true);
            QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(resultsPage)), Q_ARG(QVariant, QVariant(2)));
            settle(window, 2);
            QQuickItem* resultHintsRow = visualNamed(window->contentItem(), u"resultNumberHintsRow"_s);
            if (!resultHintsRow || !resultHintsRow->property("shown").toBool())
                qWarning("preview: resultNumberHintsRow hidden when numberKeys=off and letterJump=true");
            QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(clipboardPage)), Q_ARG(QVariant, QVariant(1)));
            settle(window, 2);
            QQuickItem* clipHintsRow = visualNamed(window->contentItem(), u"clipNumberHintsRow"_s);
            if (!clipHintsRow || !clipHintsRow->property("shown").toBool())
                qWarning("preview: clipNumberHintsRow hidden when clipboardNumberKeys=off and letterJump=true");
            editor->setLetterJump(false);
            settle(window, 2);
            if (clipHintsRow && clipHintsRow->property("shown").toBool())
                qWarning("preview: clipNumberHintsRow still shown when both clipboardNumberKeys=off and letterJump=false");
            QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(resultsPage)), Q_ARG(QVariant, QVariant(2)));
            settle(window, 2);
            if (resultHintsRow && resultHintsRow->property("shown").toBool())
                qWarning("preview: resultNumberHintsRow still shown when both numberKeys=off and letterJump=false");
            editor->setNumberKeys(numKeysBefore);
            editor->setClipboardNumberKeys(clipNumKeysBefore);
            editor->setLetterJump(jumpBefore);
            settle(window, 2);
        }
        // Derived signal hygiene: unrelated edits must not fire drivesChanged (Win32 storage IOCTLs)
        // or clipboardKeysChanged (full conflict map rebuild).
        {
            int drivesCount = 0;
            int clipKeysCount = 0;
            const auto c1 = QObject::connect(editor, &SettingsEditor::drivesChanged, [&drivesCount] { ++drivesCount; });
            const auto c2 = QObject::connect(editor, &SettingsEditor::clipboardKeysChanged, [&clipKeysCount] { ++clipKeysCount; });
            const bool showModBefore = editor->showModified();
            editor->setShowModified(!showModBefore);
            editor->setShowModified(showModBefore);
            if (drivesCount != 0 || clipKeysCount != 0) {
                saved = false;
                qWarning("preview: unrelated showModified edit emitted drivesChanged=%d clipboardKeysChanged=%d",
                    drivesCount, clipKeysCount);
            }
            const bool remBefore = editor->includeRemovableDrives();
            editor->setIncludeRemovableDrives(!remBefore);
            if (drivesCount != 1) {
                saved = false;
                qWarning("preview: includeRemovableDrives edit emitted drivesChanged=%d (expected 1)", drivesCount);
            }
            editor->setIncludeRemovableDrives(remBefore);
            QObject::disconnect(c1);
            QObject::disconnect(c2);
        }
        // Guard against duplicate tipBadge creation in SettingRow (e.g. signal firing before tipBadge: null initializer).
        {
            QHash<QObject*, int> tipCounts;
            for (QObject* obj : window->contentItem()->findChildren<QObject*>()) {
                if (QString::fromLatin1(obj->metaObject()->className()).startsWith(u"SettingRowTip"_s)) {
                    if (QObject* p = obj->parent())
                        ++tipCounts[p];
                }
            }
            for (auto it = tipCounts.cbegin(); it != tipCounts.cend(); ++it) {
                if (it.value() > 1) {
                    saved = false;
                    qWarning("preview: SettingRow titleRow has %d SettingRowTip badges (expected 1)", it.value());
                }
            }
        }
        say(u"cross-page settings links & global shortcuts list checked"_s);
    }
    return finish(window, saved);
}

namespace {

// What Chrome and Edge offer for a link dragged out: its address, and a
// shortcut file named after the page.
Microsoft::WRL::ComPtr<IDataObject> draggedLink(const QString& url, const QString& title)
{
    Microsoft::WRL::ComPtr<IDataObject> data;
    if (FAILED(::SHCreateDataObject(nullptr, 0, nullptr, nullptr, IID_PPV_ARGS(&data))))
        return {};
    const auto put = [&](const wchar_t* name, const void* bytes, std::size_t size) {
        HGLOBAL memory = ::GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size);
        std::memcpy(::GlobalLock(memory), bytes, size);
        ::GlobalUnlock(memory);
        FORMATETC format {static_cast<CLIPFORMAT>(::RegisterClipboardFormatW(name)), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM medium {};
        medium.tymed = TYMED_HGLOBAL;
        medium.hGlobal = memory;
        if (FAILED(data->SetData(&format, &medium, TRUE)))
            ::GlobalFree(memory);
    };
    put(CFSTR_INETURLW, url.utf16(), (url.size() + 1) * sizeof(char16_t));
    if (!title.isEmpty()) {
        FILEGROUPDESCRIPTORW group {};
        group.cItems = 1;
        (title + u".url"_s).left(MAX_PATH - 1).toWCharArray(group.fgd[0].cFileName);
        put(CFSTR_FILEDESCRIPTORW, &group, sizeof group);
    }
    return data;
}

} // namespace

} // namespace ws::preview

#pragma optimize("", on)
