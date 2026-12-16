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
#include "DiagnosticLog.h"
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
#include "SettingsSyncFiles.h"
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
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QLibraryInfo>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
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

// Drive the Apps page against the preview catalog and its isolated settings.
bool previewAppVisibility(QQuickWindow* window, const QDir& out)
{
    QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(u"scope"_s)), Q_ARG(QVariant, QVariant(5)));
    settle(window);
    auto* section = qobject_cast<QQuickItem*>(partOf(window, u"scope"_s, "userAppsSection"));
    if (!section)
        return false;
    const auto shows = [&](const QString& text) {
        const auto find = [&](const auto& self, QQuickItem* item) -> bool {
            return item->isVisible() && (item->property("text").toString() == text
                || std::ranges::any_of(item->childItems(), [&](QQuickItem* child) { return self(self, child); }));
        };
        return find(find, section);
    };
    const auto check = [](bool ok, const char* reason) {
        if (!ok)
            qWarning("app lists: %s", reason);
        return ok;
    };
    const QString hidden = u"Everything-uninstall"_s;
    const QString alias = u"微信防撤回"_s;
    const QString missing = u"旧工具"_s;
    if (!check(shows(alias) && !shows(hidden) && !shows(missing), "the default list mixes hidden and visible apps"))
        return false;
    auto* tabs = visualNamed(section, u"appVisibilityTabs"_s);
    if (!check(tabs != nullptr, "visibility selector missing"))
        return false;
    const auto click = [&](QQuickItem* item, const QPointF& local) {
        const QPointF at = item->mapToScene(local);
        systemMouse(window, QEvent::MouseButtonPress, at);
        systemMouse(window, QEvent::MouseButtonRelease, at);
        settle(window);
    };
    const auto switchTo = [&](int index) {
        click(tabs, {index ? tabs->width() - 18 : 18, tabs->height() / 2});
        return tabs->property("current").toInt() == index;
    };
    const auto pressAction = [&](const QString& path, const QString& action) {
        auto* row = visualNamed(section, path);
        auto* button = row ? visualNamed(row, action) : nullptr;
        if (!button || !button->isVisible())
            return false;
        // A long list scrolls with the page. Bring its action inside the viewport.
        auto* flick = qobject_cast<QQuickItem*>(named(window, "flick"));
        if (!flick)
            return false;
        const qreal y = button->mapToItem(flick, QPointF()).y();
        flick->setProperty("contentY", std::clamp(flick->property("contentY").toReal() + y - flick->height() / 2,
            0.0, std::max(0.0, flick->property("contentHeight").toReal() - flick->height())));
        settle(window);
        click(button, {button->width() / 2, button->height() / 2});
        flick->setProperty("contentY", 0);
        settle(window);
        return true;
    };
    const QString namedPath = uR"(D:\PortableApps\RevokeMsgPatcher\RevokeMsgPatcher.exe)"_s;
    const QString original = u"Everything"_s;
    const QString editPath = uR"(D:\PortableApps\Everything\Everything.exe)"_s;
    const auto rowIndex = [&](const QString& path) {
        auto* row = visualNamed(section, path);
        return row ? row->property("index").toInt() : -1;
    };
    const int originalIndex = rowIndex(editPath);
    auto* filter = visualNamed(section, u"appListFilter"_s);
    if (!check(filter != nullptr, "list filter missing"))
        return false;
    const auto editAlias = [&](const QString& draft, int key) {
        if (!check(pressAction(editPath, u"appRename"_s), "Rename button missing"))
            return false;
        auto* input = window->activeFocusItem();
        if (!check(input && input->inherits("QQuickTextInput") && input->setProperty("text", draft),
                "Rename did not focus the input"))
            return false;
        if (key == 0) {
            click(filter, {filter->width() / 2, filter->height() / 2});
        } else {
            QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &press);
            QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &release);
            settle(window);
        }
        return section->property("editing").toString().isEmpty();
    };
    const QString newAlias = u"ZZZ 工具"_s;
    if (!check(editAlias(newAlias, Qt::Key_Return) && shows(newAlias), "Return did not save the alias"))
        return false;
    Settings renamed;
    renamed.load();
    if (!check(renamed.appNames.contains(AppName {editPath, newAlias}), "Return did not persist the alias")
        || !check(originalIndex >= 0 && rowIndex(editPath) == originalIndex, "renaming reordered the program")
        || !check(editAlias(u"Discard me"_s, Qt::Key_Escape) && shows(newAlias), "Escape changed the alias"))
        return false;
    auto* sort = visualNamed(section, u"appListSort"_s);
    if (!check(sort && sort->property("currentIndex").toInt() == UserAppsSettings::OriginalAscending,
            "sort control does not default to original name ascending"))
        return false;
    const auto chooseSort = [&](UserAppsSettings::SortOrder order, bool screenshot = false) {
        click(sort, {sort->width() / 2, sort->height() / 2});
        auto* popup = sort->property("popup").value<QObject*>();
        auto* content = popup ? popup->property("contentItem").value<QQuickItem*>() : nullptr;
        auto* list = content ? content->property("list").value<QQuickItem*>() : nullptr;
        QQuickItem* option = nullptr;
        if (list)
            QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, option), Q_ARG(int, int(order)));
        if (!option || !option->isVisible())
            return false;
        if (screenshot && !saveGrab(window, out.filePath(u"sort-options.png"_s)))
            return false;
        click(option, {option->width() / 2, option->height() / 2});
        return !popup->property("visible").toBool() && sort->property("currentIndex").toInt() == order;
    };
    const QString snipastePath = uR"(D:\PortableApps\Snipaste\Snipaste.exe)"_s;
    if (!check(chooseSort(UserAppsSettings::DisplayAscending, true)
            && rowIndex(editPath) > rowIndex(snipastePath), "display-name sort did not move the renamed app"))
        return false;
    const int sortedIndex = rowIndex(editPath);
    if (!check(editAlias(u"AAA Tools"_s, Qt::Key_Return) && rowIndex(editPath) == sortedIndex,
            "editing in display-name order moved the program")
        || !check(chooseSort(UserAppsSettings::DisplayAscending) && rowIndex(editPath) < rowIndex(snipastePath),
            "reselecting the same sort did not use the new alias")
        || !check(chooseSort(UserAppsSettings::DisplayDescending) && rowIndex(editPath) > rowIndex(snipastePath),
            "display name descending order failed")
        || !check(chooseSort(UserAppsSettings::OriginalDescending) && rowIndex(editPath) > rowIndex(snipastePath),
            "original name descending order failed")
        || !check(chooseSort(UserAppsSettings::OriginalAscending) && rowIndex(editPath) == originalIndex,
            "original name ascending order was not restored")
        || !check(editAlias(newAlias, Qt::Key_Return) && shows(newAlias), "second alias edit did not save"))
        return false;
    const QString hiddenPath = uR"(D:\PortableApps\Everything\Everything-uninstall.exe)"_s;
    const auto hiddenCount = [&](int count) {
        return shows(QCoreApplication::translate("UserAppsSection", "已隐藏（%1）").arg(count));
    };
    const auto filterBy = [&](const QString& query) {
        filter->setProperty("text", query);
        settle(window);
    };
    filterBy(u"zzz"_s);
    if (!check(shows(newAlias) && !shows(alias) && hiddenCount(0), "alias filter failed"))
        return false;
    filterBy(u"eVeRyThInG"_s);
    if (!check(shows(newAlias) && hiddenCount(1) && switchTo(1) && shows(hidden) && !shows(missing),
            "original-name filter or switching lists lost matches"))
        return false;
    filterBy(u"portableapps/SYSinternals/"_s);
    if (!check(hiddenCount(0) && switchTo(0) && shows(u"procexp64"_s) && !shows(newAlias), "path filter failed"))
        return false;
    filterBy({});
    if (!check(editAlias(u"Saved on blur"_s, 0) && shows(u"Saved on blur"_s), "clicking outside did not save the alias")
        || !check(editAlias({}, Qt::Key_Enter) && shows(original) && rowIndex(editPath) == originalIndex,
            "keypad Enter did not clear the alias in place"))
        return false;
    if (!saveGrab(window, out.filePath(u"listed.png"_s)))
        return false;
    filterBy(u"nothing matches this"_s);
    QMetaObject::invokeMethod(window, "showSetting", Q_ARG(QVariant, QVariant(u"scope"_s)),
        Q_ARG(QVariant, QVariant(5)), Q_ARG(QVariant, QVariant(hidden)));
    settle(window);
    if (!check(shows(hidden) && !shows(alias), "settings search did not reveal the matching hidden app")
        || !check(switchTo(0), "could not return to the default list")
        || !check(pressAction(namedPath, u"appVisibility"_s) && !shows(alias) && hiddenCount(3), "hiding a named program did not move it")
        || !check(switchTo(1) && shows(alias) && shows(hidden) && shows(missing) && !shows(u"Snipaste"_s), "hidden list has the wrong rows")
        || !saveGrab(window, out.filePath(u"hidden.png"_s))
        || !check(pressAction(uR"(E:\Tools\OldTool.exe)"_s, u"appForget"_s) && !shows(missing), "missing hidden app could not be removed")
        || !check(pressAction(namedPath, u"appVisibility"_s) && !shows(alias) && shows(hidden), "restoring one program affected the wrong rows")
        || !check(pressAction(hiddenPath, u"appVisibility"_s) && !shows(hidden) && hiddenCount(0)
                && shows(QCoreApplication::translate("UserAppsSection", "没有已隐藏的应用")), "empty hidden list is incorrect")
        || !check(switchTo(0) && shows(alias) && shows(hidden), "restored programs or their aliases were lost"))
        return false;
    Settings persisted;
    persisted.load();
    return check(persisted.hiddenApps.isEmpty() && persisted.appNames.contains(AppName {namedPath, alias}),
        "visibility changes lost the persisted alias or left apps hidden");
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

// ---- --preview-settings --lazy-pages ------------------------------------------------------
// The settings window makes a page when first needed (SettingsWindow.loadPage,
// PageSlot): with the window only the page on show; a way in from elsewhere only
// its own; a word typed all of them (the search needs every row); the search box
// taking the keyboard the rest one at a time (fillInBackground, fillTimer).
// After the first frame the others one at a time too (refreshAfterOpen): a
// press in the list finds its page made.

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

bool previewLazyPages(QQuickWindow* window, const std::function<QQuickWindow*()>& make, QQmlEngine* engine,
    const QString& favoritePath, const QDir& out)
{
    Q_UNUSED(out);
    bool ok = true;
    const auto check = [&](bool condition, const QString& message) {
        say((condition ? u"ok: "_s : u"FAILED: "_s) + message);
        ok = condition && ok;
    };
    const auto all = [] {
        QList<int> pages;
        for (int i = 0; i < kSettingsPages; ++i)
            pages.append(i);
        return pages;
    }();
    const auto inputOf = [](QQuickWindow* w) -> QQuickItem* {
        QObject* box = named(w, "searchBox");
        for (QQuickItem* item : box ? box->findChildren<QQuickItem*>() : QList<QQuickItem*>()) {
            if (item->inherits("QQuickTextInput"))
                return item;
        }
        return nullptr;
    };
    const auto close = [](QQuickWindow* w) {
        w->hide();
        pump(50);
        delete w;
    };
    say(u"lazy pages: this engine's incubation controller: %1"_s.arg(engine->incubationController() ? u"set"_s : u"none (incubateObject makes it all at once)"_s));

    // Opened: the page on show, and no other.
    check(madePages(window) == QList<int> {0}, u"opened: page 0 only (made %1)"_s.arg(pagesText(madePages(window))));
    check(qobject_cast<QQuickItem*>(named(window, "flick"))->property("contentHeight").toDouble() > 300, u"opened: the first page is laid out"_s);

    // What few controls ever show is made the first time it is wanted, not with
    // every control (GitHub #500: ten pages were 46,000 objects, a third of them
    // parts nobody saw): a row's flash and highlight, its tip's "i", a button's
    // and a switch's focus ring, a switch's glow, the system font's part of an icon.
    {
        const int warned = g_warnings;
        QList<QQuickItem*> rows, buttons, switches, icons;
        const std::function<void(QQuickItem*)> collect = [&](QQuickItem* item) {
            if (!item->isVisible())
                return;
            const QByteArray type = item->metaObject()->className();
            if (type.startsWith("SettingRow_QMLTYPE_"))
                rows.append(item);
            else if (type.startsWith("FlatButton_QMLTYPE_"))
                buttons.append(item);
            else if (type.startsWith("ToggleSwitch_QMLTYPE_"))
                switches.append(item);
            else if (type.startsWith("Glyph_QMLTYPE_"))
                icons.append(item);
            for (QQuickItem* child : item->childItems())
                collect(child);
        };
        collect(window->contentItem());
        const auto part = [](const QQuickItem* of, const char* name) { return of->property(name).value<QQuickItem*>(); };
        const auto none = [&](const QList<QQuickItem*>& of, const char* name) {
            return std::ranges::none_of(of, [&](const QQuickItem* item) { return part(item, name) != nullptr; });
        };
        check(rows.size() > 3 && buttons.size() > 0 && switches.size() > 0 && icons.size() > 10,
            u"on demand: the page on show has %1 rows, %2 buttons, %3 switches, %4 icons"_s.arg(rows.size()).arg(buttons.size())
                .arg(switches.size()).arg(icons.size()));
        check(none(rows, "marks") && none(buttons, "focusRing") && none(switches, "focusRing") && none(switches, "glow"),
            u"on demand: no row has its marks, no button or switch its focus ring, no switch its glow"_s);
        const auto tipped = [](const QQuickItem* row) { return !row->property("tip").toString().isEmpty(); };
        check(std::ranges::all_of(rows, [&](const QQuickItem* row) { return (part(row, "tipBadge") != nullptr) == tipped(row); }),
            u"on demand: a tip's badge on the rows with a tip only (%1 of them)"_s.arg(std::ranges::count_if(rows, tipped)));
        if (!rows.isEmpty()) {
            QMetaObject::invokeMethod(rows.constFirst(), "flash");
            settle(window, 2);
            const QQuickItem* marks = part(rows.constFirst(), "marks");
            check(marks && marks->parentItem() == rows.constFirst() && none(rows.mid(1), "marks"), u"on demand: a row flashed has its marks, the others none"_s);
        }
        const auto focusShows = [&](QQuickItem* control) {
            control->forceActiveFocus(Qt::TabFocusReason);
            settle(window, 2);
            const QQuickItem* ring = part(control, "focusRing");
            const bool shown = control->hasActiveFocus() && ring && ring->isVisible() && ring->width() > 0;
            QMetaObject::invokeMethod(window, "clearFocus");
            settle(window, 2);
            return shown && !control->hasActiveFocus() && !ring->isVisible();
        };
        const auto tabbable = [](const QList<QQuickItem*>& of) {
            const auto found = std::ranges::find_if(of, [](const QQuickItem* item) { return item->isEnabled() && item->activeFocusOnTab(); });
            return found == of.cend() ? nullptr : *found;
        };
        if (QQuickItem* button = tabbable(buttons))
            check(focusShows(button), u"on demand: a button with the keyboard has its ring, and it goes with the focus"_s);
        else
            check(false, u"on demand: no button to give the keyboard to"_s);
        if (QQuickItem* toggle = tabbable(switches)) {
            check(focusShows(toggle), u"on demand: a switch with the keyboard has its ring, and it goes with the focus"_s);
            QMetaObject::invokeMethod(toggle, "pulse");
            settle(window, 2);
            check(part(toggle, "glow") != nullptr, u"on demand: a switch asked for what it is has its glow"_s);
        } else {
            check(false, u"on demand: no switch to give the keyboard to"_s);
        }
        // An icon is one item; only the system font's glyphs (the caption buttons) have a part beside it.
        const auto fontDrawn = [](const QQuickItem* icon) { return icon->property("fontDrawn").toBool(); };
        check(std::ranges::all_of(icons, [&](const QQuickItem* icon) {
                  return fontDrawn(icon) ? part(icon, "fontPart") != nullptr : icon->childItems().isEmpty() && icon->children().isEmpty();
              }) && std::ranges::any_of(icons, fontDrawn),
            u"on demand: an icon is one item, the %1 drawn by the system font with their part"_s.arg(std::ranges::count_if(icons, fontDrawn)));
        check(g_warnings == warned, u"on demand: no warnings"_s);
    }

    // The categories' list and the wheel: all of them fit the window as it
    // opens, so nothing there moves; in one too low for them the wheel scrolls
    // the list, and a press right after it is still the category's. A Flickable
    // scrolling takes that press instead, and the click did nothing.
    {
        const int warned = g_warnings;
        QQuickWindow* w = make();
        showOffScreen(w);
        w->resize(920, 720);
        settle(w);
        QQuickItem* list = qobject_cast<QQuickItem*>(named(w, "navFlick"));
        const auto height = [list](const char* what) { return list->property(what).toDouble(); };
        check(height("contentHeight") <= height("height"),
            u"categories: all fit the window as it opens (%1 of %2)"_s.arg(height("contentHeight")).arg(height("height")));
        w->resize(920, 560);
        settle(w);
        const QPointF over = list->mapToScene(QPointF(list->width() / 2, list->height() / 2));
        QWheelEvent wheel(over, w->mapToGlobal(over), {}, QPoint(0, -120), Qt::NoButton, {}, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(w, &wheel);
        pump(60); // still on its way
        check(height("contentY") > 0, u"categories: the wheel scrolls a list too long for the window"_s);
        QQuickItem* category = visualNamed(w->contentItem(), u"navItem_scope"_s);
        const QPointF at = category->mapToScene(QPointF(category->width() / 2, category->height() / 2));
        QMouseEvent press(QEvent::MouseButtonPress, at, w->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
        QCoreApplication::sendEvent(w, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, at, w->mapToGlobal(at), Qt::LeftButton, {}, {});
        QCoreApplication::sendEvent(w, &release);
        pump(300); // its page made on the second frame (navFrames)
        check(w->property("currentPage").toInt() == w->property("scopePage").toInt() && g_warnings == warned,
            u"categories: pressed while the list scrolls, chosen all the same (on page %1)"_s.arg(w->property("currentPage").toInt()));
        close(w);
    }

    // The ways in from elsewhere, each on a window made anew. Called as App
    // calls them (before the window is shown), they make only their own page.
    const int clipboardPage = window->property("clipboardPage").toInt();
    const int favoritesPage = window->property("favoritesPage").toInt();
    const int pluginsPage = window->property("pluginsPage").toInt();
    const int keysPage = window->property("keysPage").toInt();
    const int keysListTab = window->property("keysListTab").toInt();
    const int scopePage = window->property("scopePage").toInt();
    const int resultsPage = window->property("resultsPage").toInt();
    const QString rowTitle = QCoreApplication::translate("SettingsWindow", "每次打开时清空搜索"); // 结果列表 › 操作习惯
    struct Link {
        QString name;
        std::function<void(QQuickWindow*)> go;
        int page;
        int tab; // -1: either
        QList<int> made;
        bool afterShow = false;
    };
    const auto call = [](const char* method, QVariantList values = {}) {
        return [method, values](QQuickWindow* w) {
            if (values.size() == 3)
                QMetaObject::invokeMethod(w, method, Q_ARG(QVariant, values[0]), Q_ARG(QVariant, values[1]), Q_ARG(QVariant, values[2]));
            else if (values.size() == 1)
                QMetaObject::invokeMethod(w, method, Q_ARG(QVariant, values[0]));
            else
                QMetaObject::invokeMethod(w, method);
        };
    };
    const Link links[] = {
        {u"showClipboardPage"_s, call("showClipboardPage"), clipboardPage, 0, {clipboardPage}},
        {u"showShortcutsPage"_s, call("showShortcutsPage"), keysPage, keysListTab, {keysPage}},
        {u"showWebPage"_s, call("showWebPage"), pluginsPage, -1, {pluginsPage}},
        {u"showFileTypesPage"_s, call("showFileTypesPage"), resultsPage, 3, {resultsPage}},
        {u"showFavoritesPage"_s, call("showFavoritesPage", {favoritePath}), favoritesPage, 0, {favoritesPage}},
        {u"showPluginUpdates"_s, call("showPluginUpdates"), pluginsPage, 1, {pluginsPage}},
        {u"showPlace indexAccess"_s, call("showPlace", {u"indexAccess"_s}), scopePage, -1, {scopePage}},
        {u"showPlace results,2 (--settings-at)"_s, call("showPlace", {u"results,2"_s}), resultsPage, 2, {resultsPage}},
        {u"showSetting (open_settings)"_s, call("showSetting", {u"results"_s, 2, rowTitle}), resultsPage, 2, all},
        {u"showClipboardPage after show"_s, call("showClipboardPage"), clipboardPage, 0, {0, clipboardPage}, true},
    };
    for (const Link& link : links) {
        const int warned = g_warnings;
        QQuickWindow* w = make();
        if (!w) {
            check(false, link.name + u": no window"_s);
            continue;
        }
        if (link.afterShow) {
            showOffScreen(w);
            link.go(w);
        } else {
            link.go(w);
            showOffScreen(w);
        }
        settle(w);
        pump(300); // showSetting finds its row after a turn of the event loop (Qt.callLater)
        settle(w, 2);
        const QList<int> made = madePages(w);
        const int page = w->property("currentPage").toInt();
        const int tab = w->property("currentTab").toInt();
        const double height = named(w, "flick")->property("contentHeight").toDouble();
        check(page == link.page && (link.tab < 0 || tab == link.tab) && !w->property("searching").toBool()
                  && made == link.made && height > 150 && g_warnings == warned,
            u"%1: on %2/%3, made %4, content %5 high, %6 warning(s)"_s.arg(link.name).arg(page).arg(tab)
                .arg(pagesText(made)).arg(height).arg(g_warnings - warned));
        close(w);
    }

    // A word typed: nothing made at once; the page stays as it is (no 没有找到)
    // while the rest is made in the background as fast as it goes, then searched;
    // the results ordered as they stand, page by page, and as many as with all
    // made beforehand. Enter and ↓ pressed meanwhile: no harm, Enter done after.
    {
        const QString word = QCoreApplication::translate("SettingsWindow", "快捷键", "settings tab");
        const int warned = g_warnings;
        QQuickWindow* w = make();
        showOffScreen(w);
        settle(w);
        check(madePages(w) == QList<int> {0}, u"search: page 0 only before typing"_s);
        QQuickItem* input = inputOf(w);
        QObject* noResults = named(w, "noResults");
        const double heightBefore = named(w, "flick")->property("contentHeight").toDouble();
        input->setProperty("text", word);
        QQuickItem* focused = w->activeFocusItem();
        QMetaObject::invokeMethod(w, "moveCurrent", Q_ARG(QVariant, QVariant(1))); // ↓
        check(madePages(w) == QList<int> {0} && !w->property("searchReady").toBool() && !w->property("searching").toBool()
                  && !noResults->property("visible").toBool() && w->property("currentPage").toInt() == 0
                  && named(w, "flick")->property("contentHeight").toDouble() == heightBefore && w->activeFocusItem() == focused,
            u"search: typed, nothing made at once, the page as it was, no 没有找到, ↓ harmless"_s);
        bool nothingFoundMeanwhile = false;
        QElapsedTimer waited;
        waited.start();
        while (!w->property("searchReady").toBool() && waited.elapsed() < 5000) {
            pump(5);
            nothingFoundMeanwhile = nothingFoundMeanwhile || noResults->property("visible").toBool();
        }
        check(madePages(w) == all && w->property("searchReady").toBool() && !nothingFoundMeanwhile && g_warnings == warned,
            u"search: every page made after the letter, a page per turn (%1 ms, made %2), no 没有找到 meanwhile"_s
                .arg(waited.elapsed()).arg(pagesText(madePages(w))));
        settle(w, 3);
        QObject* search = named(w, "settingsSearch");
        const int total = search->property("total").toInt();
        const QVariantList counts = search->property("counts").toList();
        QVariant returned;
        QMetaObject::invokeMethod(w, "results", Q_RETURN_ARG(QVariant, returned));
        const QVariantList results = returned.metaType() == QMetaType::fromType<QJSValue>()
            ? returned.value<QJSValue>().toVariant().toList() : returned.toList();
        bool ordered = !results.isEmpty();
        double lastY = -1;
        int lastPage = -1;
        QSet<int> pagesFound;
        for (const QVariant& entry : results) {
            auto* row = qobject_cast<QQuickItem*>(entry.toMap().value(u"row"_s).value<QObject*>());
            QObject* section = row ? row->property("section").value<QObject*>() : nullptr;
            if (!row || !section) {
                ordered = false;
                break;
            }
            const double y = row->mapToItem(w->contentItem(), QPointF()).y();
            const int page = section->property("page").toInt();
            ordered = ordered && y >= lastY - 0.5 && page >= lastPage;
            lastY = y;
            lastPage = page;
            pagesFound.insert(page);
        }
        check(ordered && pagesFound.size() > 1, u"search '%1': %2 result(s) on %3 page(s), in the order they stand"_s
            .arg(word).arg(results.size()).arg(pagesFound.size()));
        // The same word on a window with every page made before it was typed.
        QMetaObject::invokeMethod(window, "loadAllPages");
        settle(window);
        QQuickItem* mainInput = inputOf(window);
        mainInput->setProperty("text", word);
        settle(window, 3);
        QObject* mainSearch = named(window, "settingsSearch");
        check(total > 0 && total == mainSearch->property("total").toInt() && counts == mainSearch->property("counts").toList(),
            u"search: %1 found, as with every page made beforehand (%2)"_s.arg(total).arg(mainSearch->property("total").toInt()));
        // Where Enter goes there: the best result's page and tab.
        const QString best = evaluateIn(window, u"settingsSearch.current ? settingsSearch.current.section.page + '/' + settingsSearch.current.section.tab : ''"_s).toString();
        mainInput->setProperty("text", QString());
        settle(window, 2);
        close(w);

        // Enter pressed before the search could look: done once it can.
        const int warnedEnter = g_warnings;
        QQuickWindow* e = make();
        showOffScreen(e);
        settle(e);
        inputOf(e)->setProperty("text", word);
        QMetaObject::invokeMethod(named(e, "searchBox"), "activated");
        const bool pending = e->property("activatePending").toBool() && !e->property("searching").toBool();
        QElapsedTimer waitedEnter;
        waitedEnter.start();
        while (!e->property("searchReady").toBool() && waitedEnter.elapsed() < 5000)
            pump(5);
        settle(e, 3);
        const QString landed = u"%1/%2"_s.arg(e->property("currentPage").toInt()).arg(e->property("currentTab").toInt());
        check(pending && !best.isEmpty() && landed == best && !e->property("searching").toBool()
                  && inputOf(e)->property("text").toString().isEmpty() // left the search for the row
                  && !e->property("activatePending").toBool() && g_warnings == warnedEnter,
            u"search: Enter before ready, gone to the best result once searched (%1, expected %2)"_s.arg(landed, best));
        close(e);
    }

    // Closed with some pages made, and while they were being made; opened again.
    {
        const int warned = g_warnings;
        QQuickWindow* w = make();
        showOffScreen(w);
        settle(w);
        QMetaObject::invokeMethod(w, "showPage", Q_ARG(QVariant, QVariant(u"scope"_s)), Q_ARG(QVariant, QVariant(0)));
        settle(w, 2);
        w->hide();
        pump(100);
        const QList<int> twoMade {0, scopePage}; // 常规 (on show) and 搜索范围
        check(madePages(w) == twoMade && w->property("currentPage").toInt() == 0 && g_warnings == warned,
            u"hidden with pages 0 and %1 made: reset without warnings, back on page 0"_s.arg(scopePage));
        showOffScreen(w);
        settle(w);
        check(madePages(w) == twoMade && g_warnings == warned, u"shown again: nothing more made"_s);
        QMetaObject::invokeMethod(w, "refreshAfterOpen");
        pump(150);
        check(madePages(w) == twoMade && !evaluateIn(w, u"fillTimer.running"_s).toBool() && g_warnings == warned,
            u"refreshAfterOpen: does not eagerly build unused pages"_s);
        QMetaObject::invokeMethod(w, "fillInBackground"); // explicit background filling (e.g. search focus)
        pump(120); // some pages in; at 250 ms a quick PC had made them all
        const QList<int> partly = madePages(w);
        w->hide();
        pump(600);
        check(madePages(w) == partly && partly.size() < kSettingsPages && g_warnings == warned,
            u"hidden while filling (made %1): filling stops"_s.arg(pagesText(partly)));
        showOffScreen(w);
        settle(w);
        QMetaObject::invokeMethod(w, "refreshAfterOpen");
        QMetaObject::invokeMethod(w, "fillInBackground");
        qint64 took = 0;
        const qint64 block = longestBlock(4000, [&] { return w->property("searchReady").toBool(); }, &took);
        check(madePages(w) == all && g_warnings == warned, u"shown again, filled: the rest made in the background (%1 ms, longest block %2 ms)"_s
            .arg(took).arg(block));
        close(w);
    }

    // The background filling from scratch: one page per tick, each tick's time,
    // the GUI thread's longest block meanwhile.
    {
        const int warned = g_warnings;
        QQuickWindow* w = make();
        showOffScreen(w);
        settle(w);
        QMetaObject::invokeMethod(w, "refreshAfterOpen");
        QMetaObject::invokeMethod(w, "fillInBackground");
        qint64 took = 0;
        const qint64 block = longestBlock(5000, [&] { return w->property("searchReady").toBool(); }, &took);
        QStringList times;
        double slowest = 0;
        for (int i = 0; i < kSettingsPages; ++i) {
            const double ms = named(w, kSlotIds[i])->property("loadMs").toDouble();
            times.append(u"%1: %2"_s.arg(i).arg(ms));
            if (i > 0)
                slowest = std::max(slowest, ms);
        }
        say(u"lazy pages: made in %1 ms; each page's making (ms) %2; slowest after the first %3 ms; GUI thread's longest block %4 ms"_s
            .arg(took).arg(times.join(u", "_s)).arg(slowest).arg(block));
        check(madePages(w) == all && took < 3000 && g_warnings == warned, u"filling: every page made within 3 s"_s);
        // Typed once filling has made everything (按键一览's sections too), and
        // typed on a window just opened (found once it is all made): as many
        // found as on the window with everything made beforehand.
        const auto found = [&](QQuickWindow* in, const QString& word) {
            inputOf(in)->setProperty("text", word);
            QElapsedTimer waited;
            waited.start();
            while (!in->property("searchReady").toBool() && waited.elapsed() < 5000)
                pump(5);
            settle(in, 3);
            const int total = named(in, "settingsSearch")->property("total").toInt();
            inputOf(in)->setProperty("text", QString());
            settle(in, 2);
            return total;
        };
        // "Ctrl": rows of 按键一览 among them
        for (const QString& word : {QCoreApplication::translate("SettingsWindow", "快捷键", "settings tab"), u"Ctrl"_s}) {
            const int afterFilling = found(w, word);
            QQuickWindow* fresh = make();
            showOffScreen(fresh);
            settle(fresh);
            const int typedAtOnce = found(fresh, word);
            close(fresh);
            const int everything = found(window, word);
            check(afterFilling > 0 && afterFilling == everything && typedAtOnce == everything && g_warnings == warned,
                u"search '%1': %2 found after filling, %3 typed at once, as with everything made (%4)"_s
                    .arg(word).arg(afterFilling).arg(typedAtOnce).arg(everything));
        }
        close(w);
    }
    return ok;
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
// Part of the whole --preview-settings run, and alone (no pictures) as
// --search-probes: tst_settingssearch, including the language selector in Russian.
bool checkSettingsSearch(QQuickWindow* window, QQuickItem* input, QObject* settingsSearch, const QStringList& args, int height,
    const QDir& out, bool pictures, bool& saved, int onlyPage = -1)
{
    struct Probe {
        QString word;
        int page;
        int tab;
    };
    const bool english = args.contains(u"--english"_s);
    const QVariantList pages = window->property("pages").toList();
    const QString quickPasteProbe = english
        ? QCoreApplication::translate("SettingsWindow", "不打开面板直接粘贴") : u"无需面板"_s;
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
        {quickPasteProbe, window->property("clipboardPage").toInt(), 1},
        // 快捷键 › 搜索语法 (GitHub #516): by its name, and by what one of its rows does
        {QCoreApplication::translate("SettingsWindow", "搜索语法"), syntaxPage, syntaxTab},
        {QCoreApplication::translate("SearchSyntax", "按正则表达式匹配名字"), syntaxPage, syntaxTab},
        {QCoreApplication::translate("SettingsWindow", "插件"), pluginsPage, 0},
        {QCoreApplication::translate("SettingsWindow", "插件库"), pluginsPage, 1},
        {QCoreApplication::translate("PluginDevSection", "消息记录"), pluginsPage, 2}, // the 开发者 tab
        {PluginSettings::tr("API 密钥"), pluginsPage, 0}, // a plugin's own setting
        {QCoreApplication::translate("PasteFileCard", "粘贴为文件"), pluginsPage, 0}, // a built-in card
        // Shown as 内置功能 cards too, the rows of their own page first (open_settings searches them by title).
        {QCoreApplication::translate("SettingsWindow", "在空白处弹出文件夹快捷菜单"), integrationPage, 2}, // 文件夹菜单
        {QCoreApplication::translate("SettingsWindow", "菜单里列出的内容"), integrationPage, 2},
        {QCoreApplication::translate("SettingsWindow", "收藏夹里显示的类型"), integrationPage, 2},
        {QCoreApplication::translate("SettingsWindow", "收藏夹显示方式"), integrationPage, 2},
        {QCoreApplication::translate("SettingsWindow", "文件夹的子列也列出文件"), integrationPage, 2}, // GitHub #384
        {QCoreApplication::translate("SettingsWindow", "对话框旁的搜索框"), integrationPage, 3}, // 对话框
        {QCoreApplication::translate("SettingsWindow", "在 Directory Opus 里直接打字搜索"), integrationPage, 1},
        {QCoreApplication::translate("SettingsWindow", "在 Arke 里直接打字搜索"), integrationPage, 1},
        {QCoreApplication::translate("SettingsWindow", "结果行按钮"), resultsPage, 1}, // its keys, with their icons
        // Apart from 自动检查更新 since 0.56.0; "自动更新" finds both.
        {QCoreApplication::translate("SettingsWindow", "自动更新插件"), window->property("generalPage").toInt(), 0},
        {u"AI"_s, aiPage, 0},
        {u"命令行"_s, aiPage, 0},
        {u"ws"_s, aiPage, 0},
        {u"command line"_s, aiPage, 0},
        // A setting titled with the word comes first: 在终端中打开 (GitHub #386), above the AI page's keyword.
        // In English typed in Chinese too: its keywords keep 终端, as the AI page's do.
        {u"终端"_s, resultsPage, 2},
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
        {QCoreApplication::translate("SettingsWindow", "每次打开时清空搜索"), resultsPage, 2},
        // "File types" also matches preferred types in English; its visible prefix is unambiguous.
        {english ? u":folder"_s : u"文件类型"_s, resultsPage, 3},
    };
    QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(u"general"_s)), Q_ARG(QVariant, QVariant(0)));
    window->setHeight(height);
    settle(window, 2);
    bool passed = true;
    int tried = 0;
    for (const Probe& probe : probes) {
        if (onlyPage >= 0 && probe.page != onlyPage)
            continue;
        ++tried;
        input->setProperty("text", probe.word);
        settle(window, 3);
        pump(300);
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
    say(u"settings search: %1 word(s) tried, %2"_s.arg(tried).arg(passed ? u"all landed"_s : u"FAILED"_s));
    return passed && tried > 0;
}

} // namespace

int runSettings(const QStringList& args)
{
    if (args.contains(u"--glass-controls"_s))
        SystemTheme::setBackdropAvailable(true); // before the QML CONSTANT is read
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
    settings.uiSize = valueAfter(args, u"--size", settings.uiSize);
    settings.uiFont = valueAfter(args, u"--font", settings.uiFont);
    uifont::apply(settings.uiFont);
    SystemTheme::setUiSize(settings.uiSize);
    settings.mcp = true;
    settings.mcpPlugins = true;
    if (args.contains(u"--russian"_s) || args.contains(u"--english"_s))
        settings.language = uiLanguage::code(QLocale().language());
    settings.taskbarSearchBox = true; // its style row
    settings.pasteFileEnabled = true; // its card's two ways in
    settings.dialogBar = true; // the rows they keep away when off, whatever the defaults
    settings.folderMenu = u"auto"_s;
    settings.favoriteTiles = true; // 收藏图标最多显示行数 shows only for the icons
    settings.homeAppsHidden = {uR"(C:\Windows\System32\cmd.exe)"_s, uR"(C:\Windows\regedit.exe)"_s}; // the row that restores them shows
    settings.pluginBuiltinsExpanded = args.contains(u"--builtins"_s); // 内置功能's cards on show
    const bool contentFolders = args.contains(u"--content-folders"_s);
    if (contentFolders) {
        settings.contentSearch = true;
        settings.contentFolders = {uR"(D:\工作\项目资料)"_s,
            uR"(E:\Archive\Department handover\Reference material\Specifications and project notes\2026\Meeting minutes)"_s};
    }
    const QString shareOnline = u"\\\\192.168.1.10\\资料"_s;
    const QString shareSignIn = u"\\\\nas\\photos"_s;
    const QString shareWsl = u"\\\\wsl.localhost\\Ubuntu-24.04\\home\\me\\项目"_s;
    settings.shares = {{shareOnline, u"公司资料"_s}, {shareSignIn, {}}, {shareWsl, {}}};
    if (args.contains(u"--share-excluded"_s)) { // a share in a folder of 排除目录: its card says so
        settings.shares.append({u"\\\\nas\\video"_s, {}});
        settings.excludedPaths.append(u"\\\\nas\\video"_s);
    }
    settings.hotkey = u"Alt+Space"_s;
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
    if (args.contains(u"--app-visibility"_s))
        settings.hiddenApps.append(goneSince); // hidden before the program went missing
    // The real view-model and its real neighbours, as App::showSettings makes
    // them; the renderer "running" is the one set, so that no restart is asked for.
    auto* editor = new SettingsEditor(settings, Settings::resolveRenderer(settings.renderer), &engine);
    QObject::connect(editor, &SettingsEditor::changed, editor, [editor] {
        SystemTheme::setRoundedCorners(editor->corners() == u"round");
        SystemTheme::setUiStyle(editor->uiStyle());
        SystemTheme::setGlassAppearance(editor->glassTransparency(), editor->glassClarity());
        SystemTheme::setBackdropOn(editor->transparency() == u"on");
        SystemTheme::setUiSize(editor->uiSize());
    });
    // --double-tap-note: the line under 双击修饰键呼出 as with no index service
    // (GitHub #695), which a PC with one never shows.
    if (args.contains(u"--double-tap-note"_s))
        editor->setDoubleTapNote(App::tr("任务管理器、注册表编辑器这类管理员窗口在前面时，Windows 不让普通程序听到按键：%1组合键在那些窗口里照常能用。")
                                     .arg(App::tr("还没装索引服务，装上就好。")));
    // --ocr-missing: 增强文字识别 and its models as on a computer without
    // them, whatever this one has (their 下载并安装, 从本地安装 and
    // 复制下载地址, GitHub #595): an empty components folder beside the
    // pictures, and the screenshot plugin there for 公式识别模型's row.
    if (args.contains(u"--ocr-missing"_s)) {
        const QString none = QDir(valueAfter(args, kSettingsFlag)).filePath(u"no-components"_s);
        ocr::setComponentsRoot(none);
        editor->useOcrPackage(new OcrPackage(editor, none));
        editor->setScreenshotPlugin(true, false, {});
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
        if (args.contains(u"--app-visibility"_s)) {
            QObject::connect(editor, &SettingsEditor::edited, previewApps, [previewApps, office, programs](const Settings& edited) {
                previewApps->setApps(std::make_shared<const AppList>(withUserApps({office}, programs, edited.userApps())));
                emit previewApps->changed();
            });
        }
    }
    editor->plugins()->setLocale(settings.language == u"system" ? u"zh"_s : settings.language);
    if (!args.contains(u"--plugin-gallery-settings"_s) && !args.contains(u"--plugin-offline-gallery"_s))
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
    { // 打开时显示's list, as Clipboard::openTabChoices gives it with two groups of the user's
        QVariantList tabs;
        for (const auto& [value, text] : std::initializer_list<std::pair<QString, QString>> {{u"all"_s, u"全部"_s},
                 {u"last"_s, u"上次看的"_s}, {u"text"_s, u"文本"_s}, {u"links"_s, u"链接"_s}, {u"images"_s, u"图片"_s},
                 {u"files"_s, u"文件"_s}, {u"pinned"_s, u"固定"_s}, {u"group:2"_s, u"常用回复"_s}, {u"group:3"_s, u"地址"_s}})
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
    // The pages are made when first needed (SettingsWindow.loadPage), the one on
    // show with the window. --lazy-pages looks at that; everything else below at
    // all of them, made now.
    if (args.contains(u"--app-visibility"_s))
        return finish(window, previewAppVisibility(window, out));
    if (args.contains(u"--lazy-pages"_s)) {
        const auto make = [&] {
            auto* made = qobject_cast<QQuickWindow*>(component.createWithInitialProperties({
                {u"editor"_s, QVariant::fromValue(editor)},
                {u"frame"_s, QVariant::fromValue(frame)},
                {u"updater"_s, QVariant::fromValue(updater)},
                {u"backup"_s, QVariant::fromValue(&backup)},
            }));
            if (made)
                editor->setWindow(made);
            return made;
        };
        const bool ok = previewLazyPages(window, make, &engine, favorites.items().constFirst().path, out);
        editor->setWindow(window);
        return finish(window, ok);
    }
    if (args.contains(u"--page-memory"_s))
        return finish(window, previewPageMemory(window, args, out));
    if (args.contains(u"--component-memory"_s))
        return finish(window, previewComponentMemory(&engine, window, args, out));
    QMetaObject::invokeMethod(window, "loadAllPages");
    settle(window);

    if (args.contains(u"--glass-controls"_s)) {
        bool passed = true;
        QJsonArray checks;
        const auto check = [&](bool ok, const QString& name) {
            checks.append(QJsonObject {{u"name"_s, name}, {u"passed"_s, ok}});
            passed = passed && ok;
            if (!ok) qWarning().noquote() << "glass controls:" << name;
        };
        editor->setUiStyle(u"liquid"_s);
        editor->setTransparency(u"on"_s);
        editor->resetGlassAppearance();
        QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, u"appearance"_s), Q_ARG(QVariant, 0));
        settle(window);
        auto* transparencyRow = visualNamed(window->contentItem(), u"glassTransparencyRow"_s);
        auto* clarityRow = visualNamed(window->contentItem(), u"glassClarityRow"_s);
        auto* transparencyControl = visualNamed(window->contentItem(), u"glassTransparencyControl"_s);
        auto* clarityControl = visualNamed(window->contentItem(), u"glassClarityControl"_s);
        check(transparencyRow && clarityRow && transparencyControl && clarityControl, u"two production controls exist"_s);
        if (transparencyRow && clarityRow && transparencyControl && clarityControl) {
            if (auto* slider = visualNamed(transparencyControl, u"settingSlider"_s)) {
                if (auto* pageView = qobject_cast<QQuickItem*>(named(window, "flick"))) {
                    const qreal y = transparencyControl->mapToItem(pageView, QPointF()).y();
                    pageView->setProperty("contentY", std::max(0.0, pageView->property("contentY").toDouble() + y - 220));
                }
                settle(window);
                auto* handle = slider->property("handle").value<QQuickItem*>();
                if (handle) {
                    const QPointF start = handle->mapToScene({handle->width() / 2, handle->height() / 2});
                    const QPointF end = slider->mapToScene({slider->width() - 20, slider->height() / 2});
                    const auto mouse = [&](QEvent::Type type, const QPointF& at, Qt::MouseButton button, Qt::MouseButtons buttons) {
                        QMouseEvent event(type, at, window->mapToGlobal(at), button, buttons, {});
                        QCoreApplication::sendEvent(window, &event);
                        settle(window);
                    };
                    mouse(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
                    mouse(QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
                    Settings duringDrag;
                    duringDrag.load();
                    check(slider->property("pressed").toBool() && SystemTheme::glassTransparency() > 50
                            && editor->glassTransparency() == 50 && duringDrag.glassTransparency == 50,
                        u"pointer drag previews without committing or writing intermediate values"_s);
                    mouse(QEvent::MouseButtonRelease, end, Qt::LeftButton, {});
                    Settings afterDrag;
                    afterDrag.load();
                    check(editor->glassTransparency() > 50 && afterDrag.glassTransparency == editor->glassTransparency()
                            && SystemTheme::glassTransparency() == editor->glassTransparency(),
                        u"pointer release persists the previewed setting"_s);
                } else check(false, u"slider handle exists for pointer input"_s);
                editor->resetGlassAppearance();
            }
            for (auto* control : {transparencyControl, clarityControl}) {
                auto* slider = visualNamed(control, u"settingSlider"_s);
                check(slider && slider->isEnabled(), u"slider is usable with materials available"_s);
                if (!slider) continue;
                auto* accessible = QAccessible::queryAccessibleInterface(slider);
                check(accessible && accessible->role() == QAccessible::Slider && !accessible->text(QAccessible::Name).isEmpty(),
                    u"slider exposes its name and native accessibility role"_s);
                if (auto* pageView = qobject_cast<QQuickItem*>(named(window, "flick"))) {
                    const qreal y = control->mapToItem(pageView, QPointF()).y();
                    pageView->setProperty("contentY", std::max(0.0, pageView->property("contentY").toDouble() + y - 220));
                }
                settle(window);
                slider->forceActiveFocus(Qt::TabFocusReason);
                const auto key = [&](int code) {
                    QKeyEvent press(QEvent::KeyPress, code, {}), release(QEvent::KeyRelease, code, {});
                    QCoreApplication::sendEvent(window, &press);
                    QCoreApplication::sendEvent(window, &release);
                    settle(window);
                };
                const bool background = control == transparencyControl;
                key(Qt::Key_End);
                check((background ? editor->glassTransparency() : editor->glassClarity()) == 100, u"End applies the maximum"_s);
                key(Qt::Key_Home);
                check((background ? editor->glassTransparency() : editor->glassClarity()) == 0, u"Home applies the minimum"_s);
                key(Qt::Key_Right);
                check((background ? editor->glassTransparency() : editor->glassClarity()) == 1, u"Right adjusts by one"_s);
            }
            Settings saved;
            saved.load();
            check(saved.glassTransparency == 1 && saved.glassClarity == 1, u"keyboard adjustments persist"_s);
            editor->previewGlassAppearance(72, 37);
            saved.load();
            check(saved.glassTransparency == 1 && saved.glassClarity == 1
                    && SystemTheme::glassTransparency() == 72 && SystemTheme::glassClarity() == 37,
                u"live preview updates surfaces without saving intermediate values"_s);
            editor->resetGlassAppearance();
            saved.load();
            check(saved.glassTransparency == 50 && saved.glassClarity == 50 && SystemTheme::glassTransparency() == 50
                    && SystemTheme::glassClarity() == 50, u"reset restores both persisted values and live appearance"_s);
            for (const int width : {760, 920}) {
                window->setWidth(width);
                settle(window);
                check(transparencyControl->width() > 0 && clarityControl->width() > 0
                        && transparencyControl->mapToItem(window->contentItem(), QPointF(transparencyControl->width(), 0)).x() <= width,
                    u"controls stay inside the window at width %1"_s.arg(width));
                check(saveGrab(window, out.filePath(u"glass-controls-%1.png"_s.arg(width))), u"render controls at width %1"_s.arg(width));
            }
            editor->setTransparency(u"off"_s);
            settle(window);
            check(!transparencyRow->property("shown").toBool() && !clarityRow->property("shown").toBool(), u"off hides both parameters"_s);
            editor->setTransparency(u"on"_s);
            editor->setUiStyle(u"fluent"_s);
            settle(window);
            check(!transparencyRow->property("shown").toBool(), u"Mica styles do not expose Acrylic tuning"_s);
            editor->setUiStyle(u"liquid"_s);
        }
        QFile report(out.filePath(u"glass-controls.json"_s));
        check(report.open(QIODevice::WriteOnly), u"write control report"_s);
        if (report.isOpen()) report.write(QJsonDocument(QJsonObject {{u"passed"_s, passed}, {u"checks"_s, checks}}).toJson());
        return finish(window, passed);
    }

    if (args.contains(u"--style-picker"_s)) {
        QJsonArray checks;
        bool ok = true;
        const auto check = [&](bool condition, const QString& message) {
            checks.append(QJsonObject {{u"name"_s, message}, {u"passed"_s, condition}});
            ok = condition && ok;
            if (!condition) qWarning().noquote() << "style picker:" << message;
        };
        QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, u"appearance"_s), Q_ARG(QVariant, 0));
        settle(window);
        auto* liquid = visualNamed(window->contentItem(), u"styleCard_liquid"_s);
        auto* tactile = visualNamed(window->contentItem(), u"styleCard_tactile"_s);
        auto* fluent = visualNamed(window->contentItem(), u"styleCard_fluent"_s);
        check(liquid && tactile && fluent, u"all style cards exist"_s);
        if (liquid && tactile && fluent) {
            auto* accessible = QAccessible::queryAccessibleInterface(liquid);
            check(accessible && accessible->role() == QAccessible::RadioButton
                    && !accessible->text(QAccessible::Name).isEmpty(), u"style card exposes a named radio option"_s);
            for (const int width : {window->minimumWidth(), 920, 1080}) {
                window->resize(width, baseHeight);
                settle(window);
                check(liquid->isVisible() && liquid->width() >= 136, u"fourth card is readable at width %1"_s.arg(width));
                if (width >= 920)
                    check(qFuzzyCompare(liquid->y(), fluent->y()), u"all four styles share one row at width %1"_s.arg(width));
                check(liquid->x() >= 0 && liquid->x() + liquid->width() <= liquid->parentItem()->width() + 0.01,
                    u"fourth card stays inside its row at width %1"_s.arg(width));
                auto* flick = qobject_cast<QQuickItem*>(named(window, "flick"));
                if (flick) {
                    flick->setProperty("contentY", 0);
                    settle(window, 2);
                }
                check(saveGrab(window, out.filePath(u"picker-%1.png"_s.arg(width))), u"picker screenshot %1"_s.arg(width));
            }
            editor->setUiStyle(u"fluent"_s);
            settle(window);
            const auto key = [&](int code) {
                QKeyEvent press(QEvent::KeyPress, code, {}), release(QEvent::KeyRelease, code, {});
                QCoreApplication::sendEvent(window, &press);
                QCoreApplication::sendEvent(window, &release);
                settle(window);
            };
            tactile->forceActiveFocus(Qt::TabFocusReason);
            key(Qt::Key_Right);
            check(liquid->hasActiveFocus(), u"Right reaches the fourth style"_s);
            key(Qt::Key_Space);
            check(editor->uiStyle() == u"liquid" && SystemTheme::uiStyle() == u"liquid"
                    && liquid->property("selected").toBool(), u"Space applies Liquid glass"_s);
            check(accessible && accessible->state().checked, u"assistive technology receives the selected state"_s);
            Settings reloaded;
            reloaded.load();
            check(reloaded.uiStyle == u"liquid", u"Liquid glass survives settings reload"_s);
            key(Qt::Key_Left);
            check(tactile->hasActiveFocus(), u"Left returns to the previous style"_s);
            fluent->forceActiveFocus(Qt::TabFocusReason);
            key(Qt::Key_Return);
            check(editor->uiStyle() == u"fluent", u"Enter restores the native style"_s);
            const QPointF at = liquid->mapToScene({liquid->width() / 2, liquid->height() / 2});
            QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
            QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
            QCoreApplication::sendEvent(window, &press);
            QCoreApplication::sendEvent(window, &release);
            settle(window);
            check(editor->uiStyle() == u"liquid", u"pointer click selects Liquid glass"_s);
        }
        QFile report(out.filePath(u"picker.json"_s));
        check(report.open(QIODevice::WriteOnly), u"picker report opens"_s);
        if (report.isOpen()) report.write(QJsonDocument(QJsonObject {{u"passed"_s, ok}, {u"checks"_s, checks}}).toJson());
        return finish(window, ok);
    }

    if (args.contains(u"--combo-popup"_s)) {
        bool ok = true;
        const auto check = [&](bool condition, const QString& message) {
            say((condition ? u"ok: "_s : u"FAILED: "_s) + message);
            ok = condition && ok;
        };
        const auto checkPicker = [&](const QString& name, const QString& page) { // the page's id
            QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, page), Q_ARG(QVariant, 0));
            settle(window, 3);
            auto* picker = visualNamed(window->contentItem(), name);
            check(picker && picker->isVisible(), name + u" is visible"_s);
            if (!picker)
                return;
            if (auto* pageView = qobject_cast<QQuickItem*>(named(window, "flick"))) {
                const qreal y = picker->mapToItem(pageView, QPointF()).y();
                pageView->setProperty("contentY", std::max(0.0, pageView->property("contentY").toDouble() + y - 130));
                settle(window, 2);
            }
            auto* fieldFrame = picker->property("background").value<QQuickItem*>();
            auto* field = fieldFrame ? fieldFrame->property("item").value<QQuickItem*>() : nullptr;
            auto* content = picker->property("contentItem").value<QQuickItem*>();
            const QVariant normalInk = content ? content->property("color") : QVariant{};
            auto* innerBackground = content ? content->property("background").value<QQuickItem*>() : nullptr;
            check(field && field->property("focused").isValid(), name + u" uses the theme input surface"_s);
            check(!innerBackground || !innerBackground->isVisible(), name + u" has no nested native text-field background"_s);
            check(content && std::abs(content->x() + content->property("leftPadding").toReal() - 12) <= 1 / window->devicePixelRatio(),
                name + u" preserves twelve-pixel text alignment"_s);
            picker->forceActiveFocus(Qt::TabFocusReason);
            settle(window, 2);
            check(field && field->property("focused").toBool(), name + u" shows keyboard focus on the whole field"_s);
            check(saveGrab(window, out.filePath(name + u"-focused.png"_s)), name + u" focused captured"_s);
            picker->setEnabled(false);
            settle(window, 2);
            check(picker->opacity() < 1 || (field && field->opacity() < 1)
                    || (content && normalInk.isValid() && content->property("color") != normalInk),
                name + u" uses the theme's disabled appearance"_s);
            check(saveGrab(window, out.filePath(name + u"-disabled.png"_s)), name + u" disabled captured"_s);
            picker->setEnabled(true);
            auto* popup = picker->property("popup").value<QObject*>();
            check(popup && QMetaObject::invokeMethod(popup, "open"), name + u" opens"_s);
            settle(window, 3);
            if (!popup)
                return;
            check(field && field->property("focused").toBool(), name + u" retains its field focus while the menu is open"_s);
            auto* list = popup->property("contentItem").value<QQuickItem*>();
            auto* background = popup->property("background").value<QQuickItem*>();
            auto* surface = background ? background->property("item").value<QQuickItem*>() : nullptr;
            check(surface && (surface->property("radius").toReal() > 0) == (settings.corners == u"round"),
                name + u" follows the corner setting"_s);
            if (list) {
                const qreal menuTop = list->mapToScene(QPointF()).y() - popup->property("topPadding").toReal();
                const qreal menuBottom = menuTop + popup->property("height").toReal();
                const qreal gap = std::max(menuTop - picker->mapToScene(QPointF(0, picker->height())).y(),
                    picker->mapToScene(QPointF()).y() - menuBottom);
                check(gap >= 4 - 1 / window->devicePixelRatio(), name + u" leaves a gap beside its control"_s);
                // The rows are one level down, beside a search row or their scroll bar.
                if (auto* inner = list->property("list").value<QQuickItem*>())
                    list = inner;
            }
            check(popup->property("padding").toReal() > 0 && list
                    && list->width() < popup->property("width").toReal(),
                name + u" keeps rows inside the menu frame"_s);
            if (list) {
                for (auto* child : list->childItems()) {
                    check(!child->inherits("QQuickRectangle") || child->width() < list->width()
                            || child->height() < list->height(),
                        name + u" has no rectangular overlay around the list"_s);
                }
                auto* row = list->property("currentItem").value<QQuickItem*>();
                check(row && row->width() <= list->width(), name + u" fits its highlighted row (%1 in %2, index %3)"_s
                    .arg(row ? row->width() : -1).arg(list->width()).arg(list->property("currentIndex").toInt()));
            }
            check(saveGrab(window, out.filePath(name + u".png")), name + u" captured"_s);
            QMetaObject::invokeMethod(popup, "close");
        };
        checkPicker(u"doubleTapActionPicker"_s, u"keys"_s);
        checkPicker(u"uiFontPicker"_s, u"appearance"_s);
        return finish(window, ok);
    }

    if (args.contains(u"--navigation-settings"_s))
        return finish(window, checkNavigationSettings(window, editor, out));
    if (args.contains(u"--plugin-review-settings"_s))
        return finish(window, checkPluginReviewSettings(window, editor, out));
    if (args.contains(u"--plugin-gallery-settings"_s))
        return finish(window, checkPluginGallerySettings(window, editor, out));
    if (args.contains(u"--plugin-offline-gallery"_s))
        return finish(window, checkPluginOfflineGallery(window, editor, out, valueAfter(args, u"--offline-library")));
    if (args.contains(u"--letter-jump-open-settings"_s))
        return finish(window, checkLetterJumpOnOpenSettings(window, editor, out));
    if (args.contains(u"--dialog-rule-settings"_s)) // + --fixture tests\fixtures\wpf-file-window.ps1
        return finish(window, checkDialogRuleSettings(window, editor, out, valueAfter(args, u"--fixture")));
    if (args.contains(u"--donate-place"_s)) // the 捐赠 button to the 拾穗计划 page and back (GitHub #402)
        return finish(window, checkDonatePlace(window, editor, out));
    if (args.contains(u"--gleaning-announce"_s)) // a work new on the 拾穗计划 page told of once (NewWorkDialog)
        return finish(window, checkGleaningAnnounce(window, editor, out));
    if (args.contains(u"--update-failed"_s)) // the update dialog after a failed install
        return finish(window, checkUpdateFailed(window, updater, out));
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
    if (args.contains(u"--search-probes"_s)) { // tst_settingssearch
        bool saved = true;
        const int page = args.contains(u"--language-only"_s) ? window->property("appearancePage").toInt() : -1;
        return finish(window, checkSettingsSearch(window, input, settingsSearch, args, baseHeight, out, false, saved, page));
    }

    // GitHub #111: an item that reads Screen.* has a Screen attached object of
    // its own, and on every move to another monitor each of them leaves the
    // old QScreen (a disconnect that walks all of that screen's connections)
    // and joins the new one: the hitch grows with the square of their number.
    // The settings window keeps them few (SettingsWindow.dpr).
    if (args.contains(u"--screen-objects"_s)) {
        constexpr int budget = 500; // 1,631 here before #111, 355 after
        int count = 0;
        const std::function<void(QQuickItem*)> walk = [&](QQuickItem* item) {
            for (const QObject* child : item->children())
                count += qstrcmp(child->metaObject()->className(), "QQuickScreenAttached") == 0;
            for (QQuickItem* child : item->childItems())
                walk(child);
        };
        walk(window->contentItem());
        say(u"Screen attached objects: %1 (at most %2)"_s.arg(count).arg(budget));
        return finish(window, count > 0 && count <= budget);
    }

    // #163: the page's name and tabs stay (pageHeader, above the scrolled
    // page); another tab starts at the top; a row gone to by the search, by
    // the page's scrolling to it or by Tab lands whole below the header.
    if (args.contains(u"--page-scroll"_s)) {
        bool ok = true;
        const auto check = [&](bool condition, const QString& message) {
            say((condition ? u"ok: "_s : u"FAILED: "_s) + message);
            ok = condition && ok;
        };
        auto* flick = qobject_cast<QQuickItem*>(named(window, "flick"));
        auto* header = qobject_cast<QQuickItem*>(named(window, "pageHeader"));
        auto* page = qobject_cast<QQuickItem*>(named(window, "page"));
        if (!flick || !header || !page)
            return finish(window, false);
        const auto top = [&](QQuickItem* item) { return item->mapToItem(window->contentItem(), QPointF()).y(); };
        const auto contentY = [&] { return flick->property("contentY").toDouble(); };
        const auto show = [&](int pageIndex, int tab) {
            QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, pageIndex), Q_ARG(QVariant, tab));
            settle(window);
            pump(150);
        };
        const std::function<QQuickItem*(QQuickItem*, const QString&)> rowTitled = [&](QQuickItem* item, const QString& title) -> QQuickItem* {
            if (item->isVisible() && item->property("title").toString() == title && item->property("stackControl").isValid())
                return item;
            for (QQuickItem* child : item->childItems()) {
                if (QQuickItem* found = rowTitled(child, title))
                    return found;
            }
            return nullptr;
        };
        // Whole in the view: under the header, over the window's bottom.
        const auto inView = [&](QQuickItem* item) {
            return top(item) >= top(header) + header->height() - 0.5 && top(item) + item->height() <= window->height() + 0.5;
        };
        const QString deepTitle = u"删除，Ctrl+Z 撤销"_s;

        const int keysPage = window->property("keysPage").toInt();
        const int keysListTab = window->property("keysListTab").toInt();
        show(keysPage, keysListTab); // 快捷键 › 按键一览: many rows
        const double headerTop = top(header);
        check(flick->property("contentHeight").toDouble() > window->height() + 400, u"the page is longer than the window"_s);
        flick->setProperty("contentY", 900.0);
        settle(window, 2);
        check(contentY() > 800 && qFuzzyCompare(top(header), headerTop) && header->isVisible(), u"scrolled, the page's name and tabs stay"_s);
        saveGrab(window, out.filePath(u"page-scrolled.png"_s));
        QMetaObject::invokeMethod(window, "showTab", Q_ARG(QVariant, 0)); // 快捷键 has two tabs: back to 打开 Win顺
        settle(window, 2);
        check(contentY() == 0 && window->property("currentTab").toInt() == 0, u"another tab starts at the top"_s);

        // The search: Enter goes to the row, in view whole below the header.
        QMetaObject::invokeMethod(window, "showSetting", Q_ARG(QVariant, keysPage), Q_ARG(QVariant, keysListTab), Q_ARG(QVariant, deepTitle));
        pump(500);
        settle(window, 2);
        QQuickItem* deep = rowTitled(page, deepTitle);
        check(deep && contentY() > 0 && inView(deep), u"the search lands on a deep row, whole below the header"_s);
        saveGrab(window, out.filePath(u"page-searched.png"_s));

        // The page scrolled to a row (the plugin card, the capture's hotkeys).
        flick->setProperty("contentY", 0.0);
        settle(window, 2);
        if (deep) {
            QMetaObject::invokeMethod(window, "revealRow", Q_ARG(QVariant, QVariant::fromValue<QObject*>(deep)));
            settle(window, 2);
            check(inView(deep), u"revealRow brings a deep row in whole below the header"_s);
            const double before = top(deep);
            flick->setProperty("contentY", contentY() - 40); // a little too low
            settle(window, 2);
            QMetaObject::invokeMethod(window, "revealRow", Q_ARG(QVariant, QVariant::fromValue<QObject*>(deep)));
            settle(window, 2);
            check(inView(deep) && top(deep) >= top(header) + header->height() - 0.5 && before > 0, u"revealRow keeps a row from under the header"_s);
        }

        // Tab to controls out of view, below and then above.
        show(window->property("clipboardPage").toInt(), 0); // 剪贴板 › 记录: switch after switch
        QList<QQuickItem*> tabbable;
        const std::function<void(QQuickItem*)> collect = [&](QQuickItem* item) {
            if (item->isVisible() && item->activeFocusOnTab() && item->isEnabled())
                tabbable.append(item);
            for (QQuickItem* child : item->childItems())
                collect(child);
        };
        collect(page);
        check(tabbable.size() > 3 && top(tabbable.last()) > window->height(), u"the page has controls to Tab to, some below the view (%1)"_s.arg(tabbable.size()));
        if (tabbable.size() > 3) {
            flick->setProperty("contentY", 0.0);
            settle(window, 2);
            tabbable.last()->forceActiveFocus(Qt::TabFocusReason);
            pump(150);
            settle(window, 2);
            check(contentY() > 0 && inView(tabbable.last()), u"Tab to a control below scrolls it whole into view"_s);
            tabbable.first()->forceActiveFocus(Qt::TabFocusReason);
            pump(150);
            settle(window, 2);
            check(inView(tabbable.first()), u"Tab to a control above scrolls it whole into view, below the header"_s);
        }

        // The mouse, as the user's: moves, presses and the wheel through the window.
        const auto mouse = [&](QEvent::Type type, QPointF at, Qt::MouseButtons buttons) {
            QMouseEvent event(type, at, window->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, buttons, {});
            QCoreApplication::sendEvent(window, &event);
        };
        const auto wheel = [&](QPointF at, int notches) {
            for (int i = 0; i < std::abs(notches); ++i) {
                QWheelEvent event(at, window->mapToGlobal(at), {}, QPoint(0, notches < 0 ? 120 : -120), Qt::NoButton, {}, Qt::NoScrollPhase, false);
                QCoreApplication::sendEvent(window, &event);
            }
            pump(400); // the glides (SystemTheme.animations)
            settle(window, 2);
        };
        const auto centre = [&](QQuickItem* item) { return item->mapToItem(window->contentItem(), QPointF(item->width() / 2, item->height() / 2)); };

        // GitHub #229: the page's scroll bar is one to use: it widens under
        // the mouse, its thumb drags the page, a click beside it pages.
        auto* bar = qobject_cast<QQuickItem*>(visualNamed(window->contentItem(), u"settingsScrollBar"_s));
        // Never over a control at the page's right: the bar's whole width (all
        // of it takes the mouse) right of every switch on 剪贴板 › 记录.
        double rightmost = 0;
        for (QQuickItem* item : std::as_const(tabbable))
            if (item->isVisible())
                rightmost = std::max(rightmost, item->mapToScene(QPointF(item->width(), 0)).x());
        const double barLeft = bar ? bar->mapToScene({}).x() : 0.0;
        check(bar && rightmost > 0 && rightmost <= barLeft + 0.5,
            u"the scroll bar keeps clear of the page's controls (the rightmost ends at %1, the bar starts at %2)"_s.arg(rightmost).arg(barLeft));
        // Nor in the window's resize edge: on a real screen a press there
        // sizes the window, and the bar never widens (the system takes the mouse).
        const double barRight = bar ? bar->mapToScene(QPointF(bar->width(), 0)).x() : 0.0;
        const double edgeAt = window->width() - (frame ? frame->resizeMargin(window->devicePixelRatio()) : 0.0);
        check(bar && frame && barRight <= edgeAt + 0.5,
            u"the scroll bar keeps clear of the window's resize edge (it ends at %1, the edge starts at %2)"_s.arg(barRight).arg(edgeAt));
        show(keysPage, keysListTab); // 快捷键 › 按键一览 again: long
        check(bar && bar->isVisible() && bar->width() >= 10, u"the page has a scroll bar to grab"_s);
        if (bar && bar->isVisible()) {
            flick->setProperty("contentY", 0.0);
            settle(window, 2);
            const QPointF thumbAt = bar->mapToItem(window->contentItem(), QPointF(bar->width() - 5, 4 + 12)); // the thumb's top, at rest
            mouse(QEvent::MouseMove, thumbAt, Qt::NoButton);
            settle(window, 2);
            check(bar->property("expanded").toBool(), u"the scroll bar widens under the mouse"_s);
            mouse(QEvent::MouseButtonPress, thumbAt, Qt::LeftButton);
            for (int step = 1; step <= 6; ++step)
                mouse(QEvent::MouseMove, thumbAt + QPointF(0, step * 30), Qt::LeftButton);
            mouse(QEvent::MouseButtonRelease, thumbAt + QPointF(0, 180), Qt::NoButton);
            settle(window, 2);
            const double dragged = contentY();
            check(dragged > 300, u"dragging the thumb scrolls the page (to %1)"_s.arg(dragged));
            const QPointF below = bar->mapToItem(window->contentItem(), QPointF(bar->width() - 5, bar->height() - 8));
            mouse(QEvent::MouseButtonPress, below, Qt::LeftButton);
            mouse(QEvent::MouseButtonRelease, below, Qt::NoButton);
            settle(window, 2);
            check(contentY() > dragged + flick->height() / 2, u"a click below the thumb goes a page down"_s);
            mouse(QEvent::MouseMove, centre(page), Qt::NoButton);
        }

        // GitHub #232: the wheel over the plugin message log scrolls the log,
        // never the page around it, at its ends too; over a log that fits,
        // the page as anywhere. A new message moves it only from the newest.
        auto* plugins = editor->plugins();
        if (!plugins->developerMode())
            plugins->setDeveloperMode(true);
        for (int i = 0; i < 40; ++i)
            plugins->log()->append({u"14:1%1:00.000"_s.arg(i % 10), u"lingcore.kill"_s, i % 2 ? u"←"_s : u"→"_s,
                u"result #%1"_s.arg(i), u"{\"jsonrpc\":\"2.0\",\"id\":%1}"_s.arg(i), 3});
        const int fullHeight = window->height();
        window->resize(window->width(), 560); // low enough that the page scrolls too
        settle(window, 2);
        show(window->property("pluginsPage").toInt(), 2); // 插件 › 开发者
        auto* logList = qobject_cast<QQuickItem*>(visualNamed(window->contentItem(), u"pluginLogList"_s));
        check(logList && logList->isVisible() && logList->property("interactive").toBool(), u"the plugin log is there, longer than its box"_s);
        if (logList && logList->isVisible()) {
            const auto logY = [&] { return logList->property("contentY").toDouble(); };
            QMetaObject::invokeMethod(window, "revealRow", Q_ARG(QVariant, QVariant::fromValue<QObject*>(logList)));
            settle(window, 2);
            check(logList->property("atYEnd").toBool(), u"the log opens at the newest message"_s);
            const double pageAt = contentY();
            say(u"page at %1 of %2, the log %3 of %4"_s.arg(pageAt).arg(flick->property("contentHeight").toDouble() - flick->height())
                    .arg(logY()).arg(logList->property("contentHeight").toDouble() - logList->height()));
            check(pageAt > 0, u"the page can scroll up from where the log is"_s);
            const QPointF over = centre(logList);
            wheel(over, -3); // up: the log moves, the page stays
            check(!logList->property("atYEnd").toBool() && qFuzzyCompare(contentY() + 1, pageAt + 1),
                u"the wheel up over the log scrolls the log only (page %1 → %2)"_s.arg(pageAt).arg(contentY()));
            wheel(over, -60); // far past its top
            check(logList->property("atYBeginning").toBool() && qFuzzyCompare(contentY() + 1, pageAt + 1),
                u"at the log's top more wheel leaves the page where it is (page %1 → %2)"_s.arg(pageAt).arg(contentY()));
            wheel(over, 60); // and past its bottom
            check(logList->property("atYEnd").toBool() && qFuzzyCompare(contentY() + 1, pageAt + 1),
                u"at the log's bottom more wheel leaves the page where it is (page %1 → %2)"_s.arg(pageAt).arg(contentY()));
            wheel(over, -3);
            const double reading = logY();
            plugins->log()->append({u"14:20:00.000"_s, u"lingcore.kill"_s, u"→"_s, u"query #new"_s, u"{}"_s, -1});
            settle(window, 2);
            check(qFuzzyCompare(logY() + 1, reading + 1), u"a new message leaves a log scrolled up to read where it is"_s);
            wheel(over, 60);
            plugins->log()->append({u"14:20:01.000"_s, u"lingcore.kill"_s, u"←"_s, u"result #new"_s, u"{}"_s, 2});
            settle(window, 2);
            check(logList->property("atYEnd").toBool(), u"a new message comes into view at the newest"_s);
            saveGrab(window, out.filePath(u"plugin-log.png"_s));
            // A log that fits: the wheel over it scrolls the page.
            plugins->clearLog();
            settle(window, 2);
            check(!logList->property("interactive").toBool(), u"an empty log has nothing to scroll"_s);
            QMetaObject::invokeMethod(window, "revealRow", Q_ARG(QVariant, QVariant::fromValue<QObject*>(logList)));
            settle(window, 2);
            const double before = contentY();
            check(before > 0, u"the page can scroll up from the empty log"_s);
            wheel(centre(logList), -2);
            check(contentY() < before, u"the wheel over a log that fits scrolls the page (%1 → %2)"_s.arg(before).arg(contentY()));
            // A message clicked open in a short log: the box grows to its
            // most, and the message stays where it was clicked, whole.
            for (int i = 0; i < 12; ++i)
                plugins->log()->append({u"14:3%1:00.000"_s.arg(i % 10), u"lingcore.kill"_s, u"→"_s, u"query #%1"_s.arg(i),
                    u"{\"jsonrpc\":\"2.0\",\"id\":%1,\"method\":\"query\",\"params\":{\"text\":\"%2\"}}"_s.arg(i).arg(QString(160, u'x')), -1});
            settle(window, 2);
            QMetaObject::invokeMethod(window, "revealRow", Q_ARG(QVariant, QVariant::fromValue<QObject*>(logList)));
            settle(window, 2);
            QQuickItem* first = nullptr;
            QMetaObject::invokeMethod(logList, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, first), Q_ARG(int, 0));
            check(first && !logList->property("interactive").toBool(), u"twelve messages fit the log"_s);
            if (first) {
                mouse(QEvent::MouseButtonPress, centre(first), Qt::LeftButton);
                mouse(QEvent::MouseButtonRelease, centre(first), Qt::NoButton);
                settle(window, 2);
                check(first->property("open").toBool() && logList->property("interactive").toBool() && logY() < 1
                        && first->height() <= logList->height(),
                    u"the first message opened stays in view, whole (log at %1, row %2 of %3)"_s.arg(logY()).arg(first->height()).arg(logList->height()));
            }
        }
        window->resize(window->width(), fullHeight);
        return finish(window, ok);
    }

    if (args.contains(u"--web-form"_s)) {
        if (args.contains(u"--compact"_s))
            window->resize(760, 420); // the supported minimum, also used on high-DPI screens
        return finish(window, previewWebForms(window, editor, out, tree));
    }

    // 快捷键 › 打开 Win顺's 截图的快捷键 row and the 按键一览 entry follow the capture plugin: not installed, off, on without
    // and with shortcuts (App::updateScreenshotPlugin hands them over).
    if (args.contains(u"--capture-hotkey"_s)) {
        bool ok = true;
        auto* row = window->findChild<QQuickItem*>(u"captureHotkeyRow"_s);
        auto* button = window->findChild<QQuickItem*>(u"captureHotkeyButton"_s);
        if (!row || !button)
            return finish(window, false);
        window->resize(args.contains(u"--compact"_s) ? QSize(760, 420) : QSize(920, 720));
        QMetaObject::invokeMethod(window, "goTo", Q_ARG(QVariant, QVariant::fromValue(row)));
        const auto overview = [&] { // the keys of the 截图 entry among the shortcuts
            for (const QVariant& section : window->property("shortcutSections").toList()) {
                for (const QVariant& entry : section.toMap().value(u"rows"_s).toList()) {
                    if (entry.toMap().value(u"text"_s).toString() == u"截图"_s)
                        return entry.toMap().value(u"keys"_s).toString();
                }
            }
            return u"(no entry)"_s;
        };
        struct Case {
            const char* name;
            bool installed, on;
            QStringList keys;
            QString description, button, keys0;
        };
        const Case cases[] = {
            {"not-installed", false, false, {}, u"可选插件"_s, u"去插件库"_s, {}},
            {"off", true, false, {}, u"插件还没打开"_s, u"去设置"_s, {}},
            {"no-key", true, true, {}, u"还没设"_s, u"去设置"_s, {}},
            {"key", true, true, {u"F1"_s, u"Ctrl+Alt+F2"_s}, u"现在是 F1 / Ctrl+Alt+F2"_s, u"去设置"_s, u"F1 / Ctrl+Alt+F2"_s},
        };
        for (const Case& c : cases) {
            editor->setScreenshotPlugin(c.installed, c.on, c.keys);
            settle(window, 3);
            const QString description = row->property("description").toString();
            const QString text = button->property("text").toString();
            const QString keys = overview();
            const bool good = description.contains(c.description) && text == c.button && keys == c.keys0
                && row->property("values").toStringList() == c.keys;
            say(u"capture-hotkey %1: \"%2\" / button \"%3\" / overview \"%4\"%5"_s.arg(QString::fromLatin1(c.name), description, text, keys,
                good ? QString() : u" -- WRONG"_s));
            ok = good && saveGrab(window, out.filePath(u"capture-hotkey-%1.png"_s.arg(QString::fromLatin1(c.name)))) && ok;
        }
        return finish(window, ok);
    }

    if (args.contains(u"--guide-page"_s)) {
        // 功能一览 with the screenshot plugin there and not; each 试一下 row
        // run, as a click runs it, and what it asks App to try checked.
        window->resize(QSize(920, 1180));
        QStringList asked;
        QObject::connect(editor, &SettingsEditor::featureRequested, window, [&](const QString& what) { asked.append(what); });
        const auto rows = [&] {
            QList<QQuickItem*> found;
            const auto look = [&](auto&& self, QQuickItem* item) -> void {
                if (QByteArray(item->metaObject()->className()).startsWith("SettingsLinkRow") && item->isVisible())
                    found.append(item);
                for (QQuickItem* child : item->childItems())
                    self(self, child);
            };
            look(look, window->contentItem());
            return found;
        };
        bool ok = true;
        const QString capture = u"winshun:plugin/winshun.capture/capture/"_s;
        for (const bool installed : {true, false}) {
            editor->setScreenshotPlugin(installed, installed, installed ? QStringList {u"F1"_s} : QStringList {});
            QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, window->property("guidePage")), Q_ARG(QVariant, QVariant(0)));
            settle(window, 5);
            ok = saveGrab(window, out.filePath(installed ? u"guide.png"_s : u"guide-no-capture.png"_s)) && ok;
            asked.clear();
            int shown = 0;
            for (QQuickItem* row : rows()) {
                ++shown;
                if (row->property("destination").toString() == u"试一下"_s)
                    QMetaObject::invokeMethod(row, "trigger");
            }
            settle(window, 2);
            QStringList expected {u"search"_s, u"content"_s, u"settings"_s, u"clipboard"_s};
            if (installed)
                expected << capture + u"start"_s << capture + u"long"_s << capture + u"record"_s << capture + u"ocr"_s << capture + u"last"_s;
            const bool good = asked == expected && shown == (installed ? 14 : 10);
            say(u"guide-page (screenshot plugin %1): %2 rows, asked %3%4"_s.arg(installed ? u"on"_s : u"missing"_s).arg(shown)
                    .arg(asked.join(u", "), good ? QString() : u" -- WRONG"_s));
            ok = good && ok;
        }
        {
            // The row for a command (a user searched 设置 and 插件 for 自定义命令 and found
            // none): it takes to 收藏夹和命令 with the 添加命令 form open, empty.
            QQuickItem* commandRow = nullptr;
            for (QQuickItem* row : rows()) {
                if (row->property("destination").toString() == QCoreApplication::translate("GuidePage", "添加命令"))
                    commandRow = row;
            }
            QObject* favorites = partOf(window, window->property("favoritesPage"), "favoritesSection");
            const bool before = favorites && favorites->property("addingCommand").toBool();
            if (commandRow)
                QMetaObject::invokeMethod(commandRow, "trigger");
            settle(window, 3);
            const bool opened = favorites && favorites->property("addingCommand").toBool()
                && window->property("currentPage").toInt() == window->property("favoritesPage").toInt();
            const bool good = commandRow && !before && opened;
            say(u"guide-page command row: %1, form open before %2, after %3%4"_s.arg(commandRow ? u"found"_s : u"MISSING"_s)
                    .arg(before ? u"yes"_s : u"no"_s, opened ? u"yes"_s : u"no"_s, good ? QString() : u" -- WRONG"_s));
            ok = good && ok;
        }
        return finish(window, ok);
    }

    if (args.contains(u"--clipboard-screenshots"_s)) {
        bool ok = true;
        const auto check = [&](bool condition, const char* message) {
            if (!condition) {
                qWarning("clipboard screenshots: %s", message);
                ok = false;
            }
        };
        window->resize(QSize(920, 720));
        QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, window->property("clipboardPage")), Q_ARG(QVariant, QVariant(0)));
        settle(window, 3);
        auto* row = visualNamed(window->contentItem(), u"clipboardScreenshotsRow"_s);
        auto* tabs = visualNamed(window->contentItem(), u"clipboardScreenshotsTabs"_s);
        check(row && tabs, "clipboardScreenshotsRow or clipboardScreenshotsTabs not found");
        if (!row || !tabs)
            return finish(window, false);

        // Hidden while the screenshot plugin is off.
        editor->setScreenshotPlugin(true, false, {});
        settle(window, 3);
        check(!row->isVisible(), "row should stay hidden when screenshot plugin is off");

        // Shown once the screenshot plugin is on; clicking each segment updates state and persists.
        editor->setScreenshotPlugin(true, true, {u"F1"_s});
        settle(window, 3);
        check(row->isVisible(), "row should be visible when screenshot plugin is on");
        check(editor->clipboardScreenshots() == u"all"_s, "initial mode should be all");
        check(tabs->property("current").toInt() == 0, "initial tab should be 0");
        ok = saveGrab(window, out.filePath(u"clipboard-screenshots-all.png"_s)) && ok;

        const auto clickTab = [&](int index) {
            const QPointF center = tabs->mapToScene(QPointF(tabs->width() * (index + 0.5) / 3.0, tabs->height() * 0.5));
            QMouseEvent press(QEvent::MouseButtonPress, center, center, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, center, center, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &press);
            QCoreApplication::sendEvent(window, &release);
            settle(window, 3);
        };

        clickTab(1);
        check(editor->clipboardScreenshots() == u"copied"_s, "clicking second tab should select copied");
        check(tabs->property("current").toInt() == 1, "tab index should be 1");
        {
            Settings persisted;
            persisted.load();
            check(persisted.clipboardScreenshots == u"copied"_s, "copied mode should persist to Settings");
        }
        ok = saveGrab(window, out.filePath(u"clipboard-screenshots-copied.png"_s)) && ok;

        clickTab(2);
        check(editor->clipboardScreenshots() == u"off"_s, "clicking third tab should select off");
        check(tabs->property("current").toInt() == 2, "tab index should be 2");
        {
            Settings persisted;
            persisted.load();
            check(persisted.clipboardScreenshots == u"off"_s, "off mode should persist to Settings");
        }
        ok = saveGrab(window, out.filePath(u"clipboard-screenshots-off.png"_s)) && ok;

        // Invalid setter value is ignored.
        editor->setClipboardScreenshots(u"invalid"_s);
        check(editor->clipboardScreenshots() == u"off"_s, "invalid mode should be ignored");

        return finish(window, ok);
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

    // --service-blocked: 搜索范围 › 磁盘 索引服务 row across install modes & states (#504).
    if (args.contains(u"--service-blocked"_s)) {
        bool passed = true;
        bool saved = true;
        const auto check = [&](bool condition, const QString& message) {
            passed = passed && condition;
            if (!condition)
                qWarning().noquote() << u"service-row:"_s << message;
        };
        const auto trRow = [](const char* text) { return QCoreApplication::translate("SettingsWindow", text); };
        window->resize(args.contains(u"--compact"_s) ? QSize(760, 560) : QSize(920, 720));
        QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(u"scope"_s)), Q_ARG(QVariant, QVariant(2))); // 搜索范围 › 磁盘
        settle(window, 3);
        const auto scrollBottom = [&] {
            flick->setProperty("contentY",
                std::max(0.0, flick->property("contentHeight").toDouble() - flick->property("height").toDouble()));
            settle(window, 3);
        };
        struct Expect {
            QString tone;
            QString statusLabel;
            QString primaryText; // empty = hidden
            bool uninstallVisible = false;
            bool buttonsEnabled = true;
            QString descriptionMustContain;
        };
        const auto verifyState = [&](const QString& tag, const SettingsEditor::IndexAccessState& state,
                                     const Expect& expect, const QString& screenshot = {}) {
            editor->setIndexAccessState(state);
            settle(window, 3);
            scrollBottom();
            auto* row = qobject_cast<QQuickItem*>(partOf(window, u"scope"_s, "indexServiceRow"));
            check(row != nullptr, tag + u": indexServiceRow missing"_s);
            if (!row)
                return;
            check(row->property("shown").toBool() && row->isVisible(), tag + u": row should be visible"_s);
            auto* status = visualNamed(row, u"indexServiceStatus"_s);
            auto* primary = visualNamed(row, u"indexServicePrimaryButton"_s);
            auto* uninstall = visualNamed(row, u"indexServiceUninstallButton"_s);
            check(status && status->isVisible(), tag + u": status indicator should be visible"_s);
            if (status) {
                check(status->property("tone").toString() == expect.tone,
                    u"%1: status tone expected %2, got %3"_s.arg(tag, expect.tone, status->property("tone").toString()));
                check(status->property("label").toString() == expect.statusLabel,
                    u"%1: status label expected '%2', got '%3'"_s.arg(
                        tag, expect.statusLabel, status->property("label").toString()));
            }
            const bool wantPrimary = !expect.primaryText.isEmpty();
            check(primary && primary->isVisible() == wantPrimary,
                u"%1: primary button visibility mismatch (want %2)"_s.arg(tag).arg(wantPrimary));
            if (primary && wantPrimary) {
                check(primary->property("text").toString() == expect.primaryText,
                    u"%1: primary button text expected '%2', got '%3'"_s.arg(
                        tag, expect.primaryText, primary->property("text").toString()));
                check(primary->isEnabled() == expect.buttonsEnabled,
                    u"%1: primary button enabled mismatch"_s.arg(tag));
            }
            check(uninstall && uninstall->isVisible() == expect.uninstallVisible,
                u"%1: uninstall button visibility mismatch (want %2)"_s.arg(tag).arg(expect.uninstallVisible));
            if (uninstall && expect.uninstallVisible)
                check(uninstall->isEnabled() == expect.buttonsEnabled,
                    u"%1: uninstall button enabled mismatch"_s.arg(tag));
            if (!expect.descriptionMustContain.isEmpty()) {
                const QString desc = row->property("description").toString();
                check(desc.contains(expect.descriptionMustContain),
                    u"%1: description '%2' did not contain '%3'"_s.arg(tag, desc, expect.descriptionMustContain));
            }
            // Geometry check: visible trailing items must stay within row bounds and not overlap.
            QList<QQuickItem*> trailing;
            for (QQuickItem* item : {status, primary, uninstall}) {
                if (item && item->isVisible())
                    trailing.push_back(item);
            }
            const QRectF rowBox(0, 0, row->width(), row->height());
            QList<QRectF> boxes;
            for (QQuickItem* item : trailing) {
                const QPointF topLeft = item->mapToItem(row, QPointF(0, 0));
                const QRectF box(topLeft, QSizeF(item->width(), item->height()));
                check(box.left() >= -1.0 && box.right() <= rowBox.right() + 1.0
                        && box.top() >= -1.0 && box.bottom() <= rowBox.bottom() + 1.0,
                    u"%1: %2 out of row bounds (%3,%4 %5x%6 vs %7x%8)"_s
                        .arg(tag, item->objectName())
                        .arg(box.left()).arg(box.top()).arg(box.width()).arg(box.height())
                        .arg(rowBox.width()).arg(rowBox.height()));
                for (const QRectF& prev : boxes)
                    check(!prev.intersects(box.adjusted(0.5, 0.5, -0.5, -0.5)),
                        u"%1: %2 overlaps another control"_s.arg(tag, item->objectName()));
                boxes.push_back(box);
            }
            if (!screenshot.isEmpty())
                saved = saveGrab(window, out.filePath(screenshot)) && saved;
        };

        auto baseState = [](bool portable, bool shipped, bool installed, const QString& svcState) {
            SettingsEditor::IndexAccessState s;
            s.administrator = s.serviceInstallable = true;
            s.portable = portable;
            s.serviceShipped = shipped;
            s.serviceInstalled = installed;
            s.serviceState = svcState;
            s.effective = installed && svcState == u"running"_s ? u"service"_s : u"walk"_s;
            s.status = installed && svcState == u"running"_s
                ? QCoreApplication::translate("ws::App", "现在：通过索引服务读取磁盘的主文件表和变更日志（服务版本 %1）").arg(u"0.59.0"_s)
                : QCoreApplication::translate("ws::App", "现在：按文件夹遍历，不读取主文件表");
            if (installed && svcState == u"running"_s)
                s.serviceVersion = u"0.59.0"_s;
            return s;
        };

        // 1. All-users installed copy, service installed and running (auto mode).
        verifyState(u"installed-running"_s, baseState(false, true, true, u"running"_s),
            {u"ok"_s, trRow("已安装 · 运行中"), {}, false, true, u"0.59.0"_s},
            u"service-installed-running.png"_s);

        // 2. All-users installed copy, service running while indexAccess is walk.
        {
            auto s = baseState(false, true, true, u"running"_s);
            s.effective = u"walk"_s;
            s.serviceVersion.clear();
            verifyState(u"installed-running-walk"_s, s,
                {u"ok"_s, trRow("已安装 · 运行中"), {}, false, true,
                    trRow("已随安装版装好并运行，无需手动安装；上方选“自动”或“索引服务”时生效")});
        }

        // 3. All-users installed copy, service missing (#504): one-click install.
        verifyState(u"installed-missing"_s, baseState(false, true, false, u"not_installed"_s),
            {u"idle"_s, trRow("未安装"), trRow("安装索引服务…"), false, true, {}},
            u"service-installed-missing.png"_s);

        // 4. All-users installed copy, service disabled: one-click enable & start.
        verifyState(u"installed-disabled"_s, baseState(false, true, true, u"disabled"_s),
            {u"warn"_s, trRow("已停用"), trRow("启用并启动"), false, true, {}},
            u"service-installed-disabled.png"_s);

        // 5. All-users installed copy, service stopped: one-click start.
        verifyState(u"installed-stopped"_s, baseState(false, true, true, u"stopped"_s),
            {u"warn"_s, trRow("未运行"), trRow("启动服务"), false, true, {}});

        // 6. All-users installed copy, service starting: calm progress status.
        verifyState(u"installed-starting"_s, baseState(false, true, true, u"starting"_s),
            {u"busy"_s, trRow("正在启动…"), {}, false, true, {}});

        // 7. All-users installed copy, service running but unreachable / version mismatch.
        {
            auto s = baseState(false, true, true, u"running"_s);
            s.effective = u"walk"_s;
            s.serviceUnreachable = true;
            verifyState(u"installed-unreachable"_s, s,
                {u"warn"_s, trRow("连接异常"), trRow("修复并重启"), false, true, {}});
        }

        // 8. Per-user installed copy (no WinShunService.exe): clear explanation, no button.
        verifyState(u"per-user"_s, baseState(false, false, false, u"not_installed"_s),
            {u"idle"_s, trRow("未安装"), {}, false, true,
                trRow("当前为“只为我安装”，不含索引服务。如需全盘高速索引，请先卸载此份 Win顺，再重装并选“为所有用户安装”")},
            u"service-per-user.png"_s);

        // 9. Portable copy, service installed and running: status + uninstall button.
        verifyState(u"portable-running"_s, baseState(true, true, true, u"running"_s),
            {u"ok"_s, trRow("已安装 · 运行中"), {}, true, true, {}},
            u"service-portable-running.png"_s);

        // 10. Portable copy, service stopped: both start and uninstall buttons.
        verifyState(u"portable-stopped"_s, baseState(true, true, true, u"stopped"_s),
            {u"warn"_s, trRow("未运行"), trRow("启动服务"), true, true, {}},
            u"service-portable-stopped.png"_s);

        // 11. Portable copy, unsafe location: repair button only (no uninstall).
        {
            auto s = baseState(true, true, true, u"running"_s);
            s.serviceUnsafeLocation = true;
            verifyState(u"portable-unsafe"_s, s,
                {u"warn"_s, trRow("位置不安全"), trRow("修复"), false, true, {}});
        }

        // 12. Standard (non-administrator) account, not installed: no buttons.
        {
            auto s = baseState(false, false, false, u"not_installed"_s);
            s.administrator = s.serviceInstallable = false;
            verifyState(u"non-admin"_s, s,
                {u"idle"_s, trRow("未安装"), {}, false, true, {}});
        }

        // 13. Busy state: status switches to Working and buttons disable.
        {
            auto s = baseState(true, true, true, u"stopped"_s);
            s.serviceBusy = true;
            s.serviceMessage = QCoreApplication::translate("ws::App", "正在启动索引服务…");
            verifyState(u"busy"_s, s,
                {u"busy"_s, trRow("处理中…"), trRow("启动服务"), true, false, {}});
        }

        // 14. Settings search finds indexServiceRow even on an installed running copy.
        editor->setIndexAccessState(baseState(false, true, true, u"running"_s));
        settle(window, 2);
        QMetaObject::invokeMethod(window, "showSetting", Q_ARG(QVariant, QVariant(u"scope"_s)),
            Q_ARG(QVariant, QVariant(2)), Q_ARG(QVariant, QVariant(trRow("索引服务"))));
        settle(window, 4);
        auto* rowAfterSearch = qobject_cast<QQuickItem*>(partOf(window, u"scope"_s, "indexServiceRow"));
        check(rowAfterSearch && rowAfterSearch->isVisible(), u"search for 索引服务 did not keep row visible"_s);

        say(u"index service row states verified: passed=%1"_s.arg(passed));
        return finish(window, saved && passed);
    }

    if (args.contains(u"--file-types"_s)) {
        bool passed = true;
        const auto check = [&](bool condition, const char* message) {
            passed = passed && condition;
            if (!condition)
                qWarning("file types: %s", message);
        };
        check(!editor->setFileTypeKeyword(0, u"folder"_s).isEmpty(), "folder prefix collision was accepted");
        check(!editor->setFileTypeKeyword(0, u"two words"_s).isEmpty(), "invalid prefix was accepted");
        check(editor->setFileTypeKeyword(0, u":DOC"_s).isEmpty(), "custom prefix was rejected");
        check(editor->fileTypes().value(0).toMap().value(u"keyword"_s).toString() == u"doc", "prefix was not normalized");
        check(!editor->setFileTypeKeyword(-1, u"doc"_s).isEmpty(), "type prefix collision was accepted");
        check(editor->setFileTypeKeyword(0, {}).isEmpty(), "disabling a prefix failed");
        check(editor->setFileTypeFolder(0, u"\"H:/工作 目录/\""_s).isEmpty(), "文件类型范围未接受完整路径");
        check(editor->fileTypes().value(0).toMap().value(u"folder"_s).toString() == u"H:\\工作 目录"_s,
            "文件类型范围未规范化或未暴露给界面");
        check(!editor->setFileTypeFolder(0, u"relative/path"_s).isEmpty(), "范围接受了相对路径");
        check(editor->fileTypes().value(0).toMap().value(u"folder"_s).toString() == u"H:\\工作 目录"_s,
            "无效范围覆盖了原来的路径");
        check(!editor->setFileTypeFolder(-1, {}).isEmpty(), "文件夹类型意外接受了文件类型范围");
        check(editor->setFileTypeFolder(0, {}).isEmpty(), "清空文件类型范围失败");
        check(editor->fileTypes().value(0).toMap().value(u"folder"_s).toString().isEmpty(), "范围未清空");
        editor->resetFileTypes();
        check(editor->addFileType(u"工作 CSV"_s, u"csv"_s).isEmpty(), "新增范围示例失败");
        const int csv = static_cast<int>(editor->fileTypes().size()) - 1;
        check(editor->setFileTypeKeyword(csv, u"cw"_s).isEmpty(), "设置范围示例前缀失败");
        check(editor->setFileTypeFolder(csv, u"H:\\__work__"_s).isEmpty(), "设置范围示例目录失败");
        QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(u"results"_s)), Q_ARG(QVariant, QVariant(3))); // 结果列表 › 类型与筛选
        window->resize(args.contains(u"--compact"_s) ? QSize(760, 420) : QSize(920, 720));
        settle(window, 3);
        auto* scopeButton = visualNamed(window->contentItem(), u"fileTypeScope_0"_s);
        check(scopeButton && scopeButton->isVisible(), "未显示范围按钮");
        if (scopeButton) {
            scopeButton->forceActiveFocus(Qt::TabFocusReason);
            settle(window, 3);
            const QPointF at = scopeButton->mapToScene({scopeButton->width() / 2, scopeButton->height() / 2});
            QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
            QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
            QCoreApplication::sendEvent(window, &press);
            QCoreApplication::sendEvent(window, &release);
            settle(window, 3);
            auto* input = visualNamed(window->contentItem(), u"fileTypeFolder_0"_s);
            check(input && input->isVisible(), "点击范围按钮未展开路径输入框");
        }
        // The rows in the strip's order, 文件夹 among the kinds (csv + 1 kinds and it).
        const std::function<void(QQuickItem*, QQuickItem*)> inside = [&](QQuickItem* row, QQuickItem* item) {
            for (auto* child : item->childItems()) {
                if (!child->isVisible())
                    continue;
                check(child->mapToItem(row, QPointF(child->width(), 0)).x() <= row->width() + 0.5, "类型或范围控件超出卡片宽度");
                inside(row, child);
            }
        };
        for (int i = 0; i <= csv + 1; ++i) {
            auto* row = visualNamed(window->contentItem(), u"fileTypeRow_%1"_s.arg(i));
            check(row != nullptr, "文件类型行不存在");
            if (row)
                inside(row, row);
        }
        bool saved = saveGrab(window, out.filePath(u"file-types-top.png"_s));
        // 文件夹 by its handle two rows down, past 文档 and 图片; then 上移 one back.
        check(editor->folderChipAt() == 0, "文件夹 is not first");
        if (auto* first = visualNamed(window->contentItem(), u"fileTypeRow_0"_s); first) {
            // Its bottom to the third row's (文档's is taller, with its range open).
            auto* third = visualNamed(window->contentItem(), u"fileTypeRow_2"_s);
            const qreal by = third ? third->y() + third->height() - first->y() - first->height() : 0;
            const QPointF grip = first->mapToScene(QPointF(12, 16));
            systemMouse(window, QEvent::MouseButtonPress, grip);
            for (int i = 1; i <= 20; ++i) {
                systemMouse(window, QEvent::MouseMove, grip + QPointF(0, by * i / 20));
                QCoreApplication::processEvents();
            }
            pump(200);
            settle(window, 2);
            saved = saveGrab(window, out.filePath(u"file-types-drag.png"_s)) && saved;
            systemMouse(window, QEvent::MouseButtonRelease, grip + QPointF(0, by));
            settle(window, 3);
            check(by > 0 && editor->folderChipAt() == 2, "文件夹's handle did not move it two rows down");
            check(editor->fileTypes().value(0).toMap().value(u"name"_s).toString() == u"文档", "dragging 文件夹 moved a kind");
        }
        editor->moveStripChip(2, 1); // its 上移
        check(editor->folderChipAt() == 1 && !editor->fileTypesDefault(), "上移 did not move 文件夹, or the order counts as the default");
        editor->moveStripChip(3, 0); // a kind to the top, 文件夹 after it as before
        check(editor->fileTypes().value(0).toMap().value(u"name"_s).toString() == u"视频" && editor->folderChipAt() == 2,
            "moving a kind to the top did not keep 文件夹 where it was");
        editor->removeFileType(0); // 视频 gone: 文件夹 stays after 文档
        check(editor->folderChipAt() == 1, "removing a kind before 文件夹 did not keep it after the same kind");
        editor->resetFileTypes();
        check(editor->folderChipAt() == 0, "恢复默认 did not put 文件夹 first");
        check(editor->addFileType(u"工作 CSV"_s, u"csv"_s).isEmpty() && editor->setFileTypeKeyword(csv, u"cw"_s).isEmpty()
                && editor->setFileTypeFolder(csv, u"H:\\__work__"_s).isEmpty(),
            "putting the range example back failed");
        settle(window, 3);
        // A kind of every file: "*.*" as a Chinese input method types it, and "jpg *", are "*" alone.
        check(editor->addFileType(u"所有文件"_s, u"＊。＊"_s).isEmpty(), "a kind of every file was rejected");
        const int every = static_cast<int>(editor->fileTypes().size()) - 1;
        const auto everyOf = [&] { return editor->fileTypes().value(every).toMap().value(u"extensions"_s).toStringList(); };
        check(everyOf() == QStringList {u"*"_s}, "a kind of every file is not \"*\" alone");
        check(editor->setFileTypeExtensions(every, u"jpg *"_s).isEmpty() && everyOf() == QStringList {u"*"_s},
            "\"jpg *\" is not every file");
        settle(window, 3);
        auto* everyRow = visualNamed(window->contentItem(), u"fileTypeRow_%1"_s.arg(every + 1)); // after 文件夹
        auto* content = flick->property("contentItem").value<QQuickItem*>();
        check(everyRow && everyRow->isVisible() && content, "the kind of every file has no row");
        if (everyRow && content) { // its row in view, the add row and the description under it
            const qreal most = std::max(0.0, flick->property("contentHeight").toDouble() - flick->property("height").toDouble());
            flick->setProperty("contentY", std::clamp(everyRow->mapToItem(content, QPointF()).y() - 240, 0.0, most));
            settle(window, 3);
        }
        saved = saveGrab(window, out.filePath(u"file-types-every-file.png"_s)) && saved;
        editor->removeFileType(every);
        settle(window, 3);
        // The quick filters, below the types on the same tab.
        check(editor->quickFilters().isEmpty(), "quick filters: some before any was added");
        check(!editor->addQuickFilter(u" "_s, u"ext:pdf"_s).isEmpty(), "quick filters: one with no name was accepted");
        check(!editor->addQuickFilter(u"坏的"_s, u"regex:("_s).isEmpty(), "quick filters: an unreadable query was accepted");
        check(!editor->addQuickFilter(u"空的"_s, u"  "_s).isEmpty(), "quick filters: an empty query was accepted");
        check(editor->addQuickFilter(u" 排除回收站 "_s, u" !$RECYCLE.BIN\\ "_s).isEmpty(), "quick filters: a good one was rejected");
        check(!editor->addQuickFilter(u"排除回收站"_s, u"ext:pdf"_s).isEmpty(), "quick filters: a name was accepted twice");
        check(editor->addQuickFilter(u"大 PDF"_s, u"ext:pdf size:>10mb"_s).isEmpty(), "quick filters: a second one was rejected");
        check(editor->quickFilters().value(0).toMap().value(u"query"_s).toString() == u"!$RECYCLE.BIN\\", "quick filters: the query was not trimmed");
        check(!editor->renameQuickFilter(1, u"排除回收站"_s).isEmpty(), "quick filters: renamed to a name taken");
        check(!editor->setQuickFilterQuery(1, u"regex:("_s).isEmpty(), "quick filters: an unreadable query replaced a good one");
        check(editor->quickFilters().value(1).toMap().value(u"query"_s).toString() == u"ext:pdf size:>10mb", "quick filters: a rejected query was kept");
        check(!editor->setQuickFilterKeyword(0, u"two words"_s).isEmpty(), "quick filters: an unusable prefix was accepted");
        check(!editor->setQuickFilterKeyword(0, u"cw"_s).isEmpty(), "quick filters: a kind's prefix was accepted");
        check(!editor->setQuickFilterKeyword(0, editor->folderKeyword()).isEmpty(), "quick filters: the folders' prefix was accepted");
        check(editor->setQuickFilterKeyword(0, u":NoBin"_s).isEmpty(), "quick filters: a good prefix was rejected");
        check(editor->quickFilters().value(0).toMap().value(u"keyword"_s).toString() == u"nobin", "quick filters: the prefix was not normalized");
        check(!editor->setQuickFilterKeyword(1, u"nobin"_s).isEmpty(), "quick filters: a prefix was accepted twice");
        check(!editor->setFileTypeKeyword(0, u"nobin"_s).isEmpty(), "quick filters: a kind took a filter's prefix");
        editor->moveQuickFilter(1, -1);
        check(editor->quickFilters().value(0).toMap().value(u"name"_s).toString() == u"大 PDF", "quick filters: moving one up did nothing");
        // A sort of its own (GitHub #392): kept by name, an unknown one not at all.
        editor->setQuickFilterSort(0, u"largest"_s);
        check(editor->quickFilters().value(0).toMap().value(u"sort"_s).toString() == u"largest", "quick filters: its sort was not kept");
        editor->setQuickFilterSort(1, u"sideways"_s);
        check(editor->quickFilters().value(1).toMap().value(u"sort"_s).toString().isEmpty(), "quick filters: an unknown sort was kept");
        QMetaObject::invokeMethod(window, "showQuickFiltersPage", Q_ARG(QVariant, QVariant(u"!node_modules\\"_s)));
        settle(window, 3);
        auto* draft = visualNamed(window->contentItem(), u"quickFilterNewQuery"_s);
        check(draft && draft->isVisible() && draft->property("text").toString() == u"!node_modules\\", "quick filters: the draft is not in the new row");
        auto* newName = visualNamed(window->contentItem(), u"quickFilterNewName"_s);
        check(newName && newName->property("inputFocused").toBool(), "quick filters: the name box did not take the keyboard");
        for (int i = 0; i < 2; ++i) {
            auto* row = visualNamed(window->contentItem(), u"quickFilterRow_%1"_s.arg(i));
            check(row && row->isVisible(), "quick filters: a row is missing");
            if (row && row->parentItem()) {
                check(row->x() + row->width() <= row->parentItem()->width() + 0.5, "quick filters: a row is wider than its card");
            }
        }
        if (auto* sort = visualNamed(window->contentItem(), u"quickFilterSort_0"_s))
            check(sort->isVisible() && sort->property("currentIndex").toInt() == 7, "quick filters: the sort box does not show 大的在前");
        else
            check(false, "quick filters: the sort box is missing");
        // The card whole, its rows and the drafted new one: the page scrolled to its end
        // (an inactive preview never scrolls to the focused box by itself).
        flick->setProperty("contentY", std::max(0.0, flick->property("contentHeight").toDouble() - flick->property("height").toDouble()));
        settle(window, 3);
        saved = saveGrab(window, out.filePath(u"quick-filters.png"_s)) && saved;
        editor->removeQuickFilter(0);
        editor->removeQuickFilter(0);
        check(editor->quickFilters().isEmpty(), "quick filters: removing them left some");
        flick->setProperty("contentY", std::max(0.0, flick->property("contentHeight").toDouble() - flick->property("height").toDouble()));
        settle(window, 3);
        saved = saveGrab(window, out.filePath(u"file-types-bottom.png"_s)) && saved;
        return finish(window, saved && passed);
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
        for (int i = 0; i < entries; ++i) {
            ClipCapture clip;
            clip.text = u"display rows entry %1"_s.arg(i);
            clip.source = u"Display probe"_s;
            store.add(clip, now - (entries - i) * 1000LL);
        }
        store.flush();
        ClipboardWatcher watcher({}, {});
        Clipboard clipboard(&store, &watcher);
        clipboard.setQuery(QString());
        check(clipboard.items()->count() == entries, u"%1 entries listed"_s.arg(clipboard.items()->count()));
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
        say(output);
        DWORD cloaked = 0;
        check(!display.handle() || (::DwmGetWindowAttribute(display.handle(), DWMWA_CLOAKED, &cloaked, sizeof cloaked) == S_OK && cloaked != 0),
            u"its window stayed out of sight"_s);
        display.hide();
        return finish(window, ok);
    }

    if (contentFolders) {
        window->resize(QSize(920, 720));
        QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, window->property("scopePage")), Q_ARG(QVariant, QVariant(4)));
        settle(window, 3);
        const auto named = [&](const QString& name) { return visualNamed(window->contentItem(), name); };
        auto* row = named(u"contentFoldersRow"_s);
        bool okay = row && row->isVisible() && row->property("bodyShown").toBool()
            && named(u"removeContentFolder-0"_s) && named(u"removeContentFolder-1"_s);
        okay = saveGrab(window, out.filePath(u"content-folders.png"_s)) && okay;
        for (int remaining = 1; remaining >= 0; --remaining) {
            if (auto* button = named(u"removeContentFolder-0"_s)) {
                okay = QMetaObject::invokeMethod(button, "clicked") && okay;
                settle(window, 3);
                okay = editor->contentFolders().size() == remaining && okay;
            } else {
                okay = false;
            }
        }
        okay = row && !row->property("bodyShown").toBool() && okay;
        okay = saveGrab(window, out.filePath(u"content-folders-empty.png"_s)) && okay;
        say(u"local content folders: %1"_s.arg(okay ? u"all checks passed"_s : u"FAILED"_s));
        return finish(window, okay);
    }

    if (args.contains(u"--favorite-system-locations"_s)) {
        window->resize(QSize(920, 720));
        QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(favoritesPage)), Q_ARG(QVariant, QVariant(0)));
        settle(window, 3);
        SystemCatalog places;
        const auto catalog = std::make_shared<const PlaceList>(loadPlaces({}));
        places.setPlaces(catalog);
        editor->favorites()->setCatalogs(nullptr, &places);
        const auto named = [&](const QString& name) { return visualNamed(window->contentItem(), name); };
        const auto click = [&](const QString& name) {
            auto* button = named(name);
            return button && button->isVisible() && button->isEnabled() && QMetaObject::invokeMethod(button, "clicked");
        };
        const auto check = [](bool okay, const char* why) {
            if (!okay)
                qWarning("favorite system locations: %s", why);
            return okay;
        };
        const QString toggle = u"addFavoriteSystemLocation"_s;
        const QString first = u"winshun/this-pc"_s;
        const QString second = u"winshun/recycle-bin"_s;
        const QString prefix = u"favoriteSystemLocation-"_s;
        const qsizetype before = favorites.items().size();
        bool okay = check(click(toggle), "could not open the chooser");
        settle(window, 3);
        const auto inView = [&](const QString& key) {
            auto* button = named(prefix + key);
            if (!button)
                return false;
            const QRectF rect = button->mapRectToScene(QRectF(QPointF(), button->size()));
            return rect.top() >= 0 && rect.bottom() <= window->height();
        };
        okay = check(inView(first) && inView(second), "the choices did not scroll fully into view") && okay;
        okay = saveGrab(window, out.filePath(u"favorite-system-locations.png"_s)) && okay;
        for (const QString& key : {first, second}) {
            okay = check(click(prefix + key), "could not choose a system location") && okay;
            settle(window, 3);
            const qsizetype at = favorites.indexOf(placePath(key));
            const auto* button = named(prefix + key);
            okay = check(at >= 0 && favorites.items()[at].kind == Favorite::Kind::Place && button && !button->isEnabled(),
                "the location was not saved as a system favorite or still allows duplicates") && okay;
        }

        editor->favorites()->addSystemLocation(first);
        editor->favorites()->addSystemLocation(u"winshun/startup-folder"_s);
        okay = check(favorites.items().size() == before + 2, "a duplicate or unsupported place was added") && okay;
        okay = saveGrab(window, out.filePath(u"favorite-system-locations-added.png"_s)) && okay;
        {
            Favorites reloaded(favoritesDir.filePath(u"favorites.json"_s));
            reloaded.load();
            FolderMenu menu(nullptr, &reloaded);
            menu.setCatalogs(nullptr, &places);
            menu.setGroups(true, false, false);
            menu.setInlineCounts(FolderMenu::kInlineAll, 0, 0);
            menu.previewMenu();
            for (const QString& key : {first, second}) {
                const qsizetype at = reloaded.indexOf(placePath(key));
                const auto place = std::ranges::find(*catalog, key, &PlaceInfo::key);
                okay = check(at >= 0 && place != catalog->end(), "the saved favorite or its system catalog target is missing") && okay;
                if (at < 0 || place == catalog->end())
                    continue;
                const QString name = reloaded.items()[at].name;
                const auto findRow = [&](const QVariantList& rows) {
                    return std::ranges::any_of(rows, [&](const QVariant& value) {
                        const auto row = value.toMap();
                        return row.value(u"text"_s).toString() == name && row.value(u"tooltip"_s).toString() == place->command;
                    });
                };
                okay = check(findRow(menu.entries()), "the folder menu did not list the saved favorite and its target") && okay;
                PIDLIST_ABSOLUTE parsed = nullptr;
                const HRESULT result = ::SHParseDisplayName(reinterpret_cast<LPCWSTR>(place->command.utf16()), nullptr, &parsed, 0, nullptr);
                okay = check(SUCCEEDED(result) && parsed, "Windows did not resolve the shell location") && okay;
                ::CoTaskMemFree(parsed);
                menu.setFavoriteKinds({true, true, true, false, true});
                menu.previewMenu();
                okay = check(!findRow(menu.entries()), "the folder menu ignored its system locations filter") && okay;
                menu.setFavoriteKinds({});
                menu.previewMenu();
            }
        }
        editor->favorites()->remove(static_cast<int>(favorites.indexOf(placePath(first))));
        settle(window, 3);
        auto* released = named(prefix + first);
        okay = check(released && released->isEnabled(), "a removed location did not become available again") && okay;
        okay = check(click(toggle), "could not close the chooser") && okay;
        say(u"favorite system locations: %1"_s.arg(okay ? u"all checks passed"_s : u"FAILED"_s));
        return finish(window, okay);
    }

    if (args.contains(u"--favorite-apps-picker"_s)) {
        window->resize(QSize(920, 720));
        QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, QVariant(favoritesPage)), Q_ARG(QVariant, QVariant(0)));
        settle(window, 3);
        const QString portableExe = QDir::toNativeSeparators(favoritesDir.filePath(u"WindTerm.exe"_s));
        const QString extraExe = QDir::toNativeSeparators(favoritesDir.filePath(u"QuickNote.exe"_s));
        const QString plainTxt = QDir::toNativeSeparators(favoritesDir.filePath(u"notes.txt"_s));
        for (const QString& p : {portableExe, extraExe, plainTxt}) {
            QFile f(p);
            if (!f.open(QIODevice::WriteOnly) || f.write("MZ") != 2) {
                qWarning("preview: could not seed program fixture %ls", qUtf16Printable(p));
                return finish(window, false);
            }
        }
        AppCatalog apps;
        auto list = std::make_shared<AppList>();
        AppInfo vscode;
        vscode.name = u"Visual Studio Code"_s;
        vscode.id = u"Microsoft.VSCode"_s;
        g_madeUpPrograms.append(u"app \"Microsoft.VSCode\""_s); // as the log names it: not every PC has it
        vscode.target = u"C:\\Program Files\\Microsoft VS Code\\Code.exe"_s;
        vscode.kind = AppKind::Desktop;
        vscode.elevatable = true;
        vscode.prepare();
        list->push_back(vscode);

        AppInfo calc;
        calc.name = u"计算器"_s;
        calc.id = u"Microsoft.WindowsCalculator_8wekyb3d8bbwe!App"_s;
        calc.kind = AppKind::Store;
        calc.prepare();
        list->push_back(calc);

        AppInfo portableApp = programApp(portableExe);
        portableApp.giveName(u"终端工具"_s);
        list->push_back(portableApp);

        AppInfo aux;
        aux.name = u"Uninstall Example"_s;
        aux.id = u"Example.Uninstall"_s;
        aux.auxiliary = true;
        aux.prepare();
        list->push_back(aux);
        apps.setApps(list);
        editor->favorites()->setCatalogs(&apps, nullptr);
        settle(window, 3);

        const auto named = [&](const QString& name) { return visualNamed(window->contentItem(), name); };
        const auto click = [&](const QString& name) {
            auto* button = named(name);
            return button && button->isVisible() && button->isEnabled() && QMetaObject::invokeMethod(button, "clicked");
        };
        bool okay = true;
        const auto check = [&](bool condition, const char* problem) {
            if (!condition)
                qWarning("preview: favorite apps picker: %s", problem);
            return condition;
        };
        const qsizetype before = favorites.items().size();
        const QString toggle = u"addFavoriteApps"_s;
        okay = check(editor->favorites()->availableAppCount() == 3, "auxiliary apps should be excluded from count") && okay;
        okay = check(click(toggle), "could not open the app picker") && okay;
        settle(window, 4);
        auto* picker = named(u"favoriteAppPicker"_s);
        okay = check(picker && picker->isVisible(), "app picker did not open") && okay;
        if (picker) {
            const QRectF rect = picker->mapRectToScene(QRectF(QPointF(), picker->size()));
            okay = check(rect.top() >= 0 && rect.bottom() <= window->height(), "app picker did not scroll into view") && okay;
        }
        okay = saveGrab(window, out.filePath(u"favorite-apps-picker.png"_s)) && okay;

        // Filter by pinyin ("jsq" -> 计算器) and add it.
        auto* filter = named(u"favoriteAppFilter"_s);
        okay = check(filter != nullptr, "filter box missing") && okay;
        if (filter) {
            filter->setProperty("text", u"jsq"_s);
            settle(window, 3);
            const QVariantList filtered = editor->favorites()->filterApps(u"jsq"_s);
            okay = check(filtered.size() == 1 && filtered.first().toMap().value(u"path"_s).toString() == calc.launchPath(),
                "pinyin filter did not narrow to Calculator") && okay;
            okay = check(click(u"favoriteAppToggle-0"_s), "could not add filtered app") && okay;
            settle(window, 3);
            const qsizetype at = favorites.indexOf(calc.launchPath());
            okay = check(at >= 0 && favorites.items()[at].kind == Favorite::Kind::App,
                "Store app was not added as Favorite::Kind::App") && okay;
            filter->setProperty("text", QString());
            settle(window, 3);
        }

        // Toggle portable app and verify it is kept as Kind::App with file path and repickable metadata.
        okay = check(editor->favorites()->toggleApp(portableApp.launchPath()), "could not add portable app") && okay;
        settle(window, 3);
        const qsizetype portAt = favorites.indexOf(portableApp.launchPath());
        okay = check(portAt >= 0 && favorites.items()[portAt].isPortableApp(),
            "portable app was not saved as portable Kind::App") && okay;
        okay = check(editor->favorites()->addAppProgram(extraExe), "could not add standalone exe as app") && okay;
        okay = check(!editor->favorites()->addAppProgram(plainTxt), "non-program file was accepted as app") && okay;
        settle(window, 3);
        okay = check(favorites.items().size() == before + 3, "unexpected favorites count after adding apps") && okay;
        okay = saveGrab(window, out.filePath(u"favorite-apps-picker-added.png"_s)) && okay;

        // Reload from disk and confirm FolderMenu lists installed and portable apps under its apps filter.
        {
            Favorites reloaded(favoritesDir.filePath(u"favorites.json"_s));
            reloaded.load();
            okay = check(reloaded.indexOf(calc.launchPath()) >= 0 && reloaded.indexOf(portableApp.launchPath()) >= 0
                    && reloaded.indexOf(extraExe) >= 0,
                "reloaded favorites lost added apps") && okay;
            FolderMenu menu(nullptr, &reloaded);
            menu.setCatalogs(&apps, nullptr);
            menu.setGroups(true, false, false);
            menu.setInlineCounts(FolderMenu::kInlineAll, 0, 0);
            menu.previewMenu();
            const auto hasText = [&](const QString& text) {
                return std::ranges::any_of(menu.entries(), [&](const QVariant& v) {
                    return v.toMap().value(u"text"_s).toString() == text;
                });
            };
            okay = check(hasText(u"计算器"_s) && hasText(u"终端工具"_s) && hasText(u"QuickNote"_s),
                "folder menu did not list added installed and portable apps") && okay;
            menu.setFavoriteKinds({true, true, false, true, true}); // apps off
            menu.previewMenu();
            okay = check(!hasText(u"计算器"_s) && !hasText(u"终端工具"_s) && !hasText(u"QuickNote"_s),
                "folder menu did not filter portable apps under apps kind") && okay;
        }

        // Toggle off removes cleanly.
        okay = check(!editor->favorites()->toggleApp(portableApp.launchPath()), "second toggle did not remove portable app") && okay;
        settle(window, 3);
        okay = check(favorites.indexOf(portableApp.launchPath()) < 0, "portable app still present after toggle off") && okay;
        okay = check(click(toggle), "could not close app picker") && okay;
        settle(window, 2);
        say(u"favorite apps picker: %1"_s.arg(okay ? u"all checks passed"_s : u"FAILED"_s));
        return finish(window, okay);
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
        // A favorite's own shortcut that works anywhere (--favorite-hotkey, GitHub
        // #619): recorded in its form as a hand presses it, in force at once
        // (no 保存), shown in the form and on its row; another favorite's same
        // keys refused and said so; why Windows will not have it shown in red;
        // Backspace takes it away.
        if (args.contains(u"--favorite-hotkey"_s)) {
            QObject* section = partOf(window, favoritesPage, "favoritesSection");
            if (!section || favorites.items().size() < 2) {
                qWarning("preview: favorites section missing, or fewer than two favorites");
                return finish(window, false);
            }
            const auto formOf = [&](int index) {
                section->setProperty("editing", -1);
                settle(window, 2);
                section->setProperty("editing", index);
                settle(window, 3);
                // The list is short: its end shows the form whole.
                flick->setProperty("contentY", std::max(0.0, flick->property("contentHeight").toDouble()
                    - flick->property("height").toDouble()));
                settle(window, 3);
                return visualNamed(qobject_cast<QQuickItem*>(section), u"favoriteForm"_s);
            };
            const auto press = [&](int code, Qt::KeyboardModifiers modifiers) {
                QKeyEvent down(QEvent::KeyPress, code, modifiers);
                QKeyEvent up(QEvent::KeyRelease, code, modifiers);
                QCoreApplication::sendEvent(window, &down);
                QCoreApplication::sendEvent(window, &up);
                settle(window, 2);
            };
            const auto record = [&](int index, int code, Qt::KeyboardModifiers modifiers) {
                QObject* form = formOf(index);
                auto* recorder = form ? form->findChild<QQuickItem*>(u"favoriteHotkeyRecorder"_s) : nullptr;
                if (!recorder || !recorder->isVisible())
                    return false;
                recorder->forceActiveFocus(Qt::MouseFocusReason); // clicked
                settle(window, 2);
                const bool recording = section->property("recordingKeys").toBool() && editor->recordingHotkey();
                press(code, modifiers);
                return recording && !section->property("recordingKeys").toBool();
            };
            bool ok = record(0, Qt::Key_D, Qt::ControlModifier | Qt::AltModifier);
            ok = ok && favorites.items()[0].hotkey == u"Ctrl+Alt+D"_s;
            QObject* form = visualNamed(qobject_cast<QQuickItem*>(section), u"favoriteForm"_s);
            auto* recorder = form ? form->findChild<QQuickItem*>(u"favoriteHotkeyRecorder"_s) : nullptr;
            ok = ok && recorder && recorder->property("hotkey").toString() == u"Ctrl+Alt+D"_s;
            saved = saveGrab(window, out.filePath(u"favorite-hotkey-form.png"_s)) && saved;
            // A bare letter is no shortcut: nothing recorded, the box says what to hold.
            if (recorder) {
                recorder->forceActiveFocus(Qt::MouseFocusReason);
                settle(window, 2);
                press(Qt::Key_D, Qt::NoModifier);
                ok = ok && favorites.items()[0].hotkey == u"Ctrl+Alt+D"_s && recorder->property("partialIsHint").toBool();
                press(Qt::Key_Escape, Qt::NoModifier);
            }
            // The same keys for another favorite: refused, and whose they are said.
            ok = record(1, Qt::Key_D, Qt::ControlModifier | Qt::AltModifier) && ok;
            form = visualNamed(qobject_cast<QQuickItem*>(section), u"favoriteForm"_s);
            const QString refused = form ? form->property("hotkeyError").toString() : QString();
            ok = ok && favorites.items()[1].hotkey.isEmpty() && refused.contains(favorites.items()[0].name);
            saved = saveGrab(window, out.filePath(u"favorite-hotkey-refused.png"_s)) && saved;
            // Windows will not have the first one's (the app says so): in red on its row and in its form.
            editor->favorites()->setHotkeyErrors({{favorites.items()[0].path.toCaseFolded(), u"“Ctrl+Alt+D” 已被其他程序或系统占用，请换一个。"_s}});
            section->setProperty("editing", -1);
            settle(window, 3);
            QQuickItem* cap = visualNamed(qobject_cast<QQuickItem*>(section), u"favoriteHotkeyCap"_s);
            ok = ok && cap && cap->isVisible();
            saved = saveGrab(window, out.filePath(u"favorite-hotkey-row.png"_s)) && saved;
            form = formOf(0);
            QObject* why = form ? form->findChild<QObject*>(u"favoriteHotkeyError"_s) : nullptr;
            ok = ok && why && why->property("visible").toBool() && why->property("text").toString().contains(u"占用"_s);
            saved = saveGrab(window, out.filePath(u"favorite-hotkey-error.png"_s)) && saved;
            // Backspace in the box: none again.
            recorder = form ? form->findChild<QQuickItem*>(u"favoriteHotkeyRecorder"_s) : nullptr;
            if (recorder) {
                recorder->forceActiveFocus(Qt::MouseFocusReason);
                settle(window, 2);
                press(Qt::Key_Backspace, Qt::NoModifier);
            }
            ok = ok && favorites.items()[0].hotkey.isEmpty();
            editor->favorites()->setHotkeyErrors({});
            section->setProperty("editing", -1);
            settle(window, 2);
            say(u"favorite hotkey: recorded, refused (\"%1\"), shown and cleared: %2"_s.arg(refused).arg(ok));
            if (!ok)
                qWarning("preview: a favorite's own shortcut was not recorded, refused, shown or cleared as it should be");
            return finish(window, saved && ok);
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
                saved = saveGrab(window, out.filePath(u"command-new.png"_s)) && saved;
                QObject* form = visualNamed(qobject_cast<QQuickItem*>(section), u"favoriteForm"_s);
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
    checkSettingsSearch(window, input, settingsSearch, args, baseHeight, out, true, saved, onePage ? wantedPage : -1);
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
