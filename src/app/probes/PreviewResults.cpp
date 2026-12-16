// --preview-results: the result rows, the home page, the content pane.
#include "Preview.h"
#include "PreviewParts.h"
#include "UiLanguage.h"
#include "miniz.h"
#include "WebFavorites.h"
#include "PreviewInteractionProbe.h"
#include "NavigationProbe.h"
#include "ForegroundMemoryProbe.h"
#include "MenuFirstFrameProbe.h"
#include "ForegroundUseProbe.h"
#include "IdleOpenProbe.h"
#include "platform/AllocationTrace.h"
#include "platform/IniStore.h"
#include "ClipScrollBench.h"
#include "ArchivePreviewProbe.h"
#include "ContentPaneProbe.h"
#include "BackupFiles.h"
#include "BackupSecrets.h"
#include "AiSettings.h"
#include "App.h"
#include "Clipboard.h"
#include "DiagnosticLog.h"
#include "AppCatalog.h"
#include "History.h"
#include "IndexService.h"
#include "Onboarding.h"
#include "Launcher.h"
#include "Placement.h"
#include "SystemCatalog.h"
#include "TrayPrograms.h"
#include "platform/WindowSearch.h"
#include "CommandLine.h"
#include "FileIconProvider.h"
#include "PluginSettings.h"
#include "ResultModel.h"
#include "ThumbnailProvider.h"
#include "ClipThumbnailProvider.h"
#include "Settings.h"
#include "SettingsSyncFiles.h"
#include "SystemTheme.h"
#include "Switches.h"
#include "WindowFrame.h"
#include "DropPie.h"
#include "FolderMenu.h"
#include "Query.h"
#include "Host.h"
#include "Secrets.h"
#include "platform/SiteIcons.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/Shell.h"
#include "platform/TaskbarSearch.h"
#include "platform/WindowEffects.h"
#include "platform/VolumeNotifier.h"
#include "platform/OcrFiles.h"
#include "platform/OcrPackage.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QClipboard>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlExpression>
#include <QEventLoop>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QtMath>
#include <QTimer>
#include <QTime>
#include <QTranslator>

#include <windows.h>
#include <dbt.h>
#include <winioctl.h>
#include <tlhelp32.h>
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
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <optional>

// Half the time this file takes to compile went into optimizing it, after every edit. On again at the
// end, where the templates it shares with the rest of the program are made.
#pragma optimize("", off)

using namespace Qt::StringLiterals;

namespace ws::preview {

bool checkContentKinds(QQmlEngine* qml, const QDir& output)
{
    QTemporaryDir temporary;
    IndexService index(temporary.filePath(u"index"_s), IndexService::Options{});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setContentOptions(true, {u"txt"_s, u"md"_s}, ContentSizeLimits{}, false, false);
    launcher.setFileTypes({FileType {u"文本"_s, {u"txt"_s}, u"text"_s}, FileType {u"笔记"_s, {u"md"_s}, u"notes"_s},
        FileType {u"图片"_s, {u"jpg"_s, u"png"_s}, u"pictures"_s}});
    ClipStore store(temporary.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) return false;
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qml, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { say(component.errorString()); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);
    bool ok = true;
    const auto check = [&](bool condition, const char* reason) {
        ok = condition && ok;
        if (!condition) qWarning("content kinds regression: %s", reason);
    };
    const auto files = index.index();
    // Indexed as a drive is, from "C:" down, so that the folder is one a chip can choose.
    EntryId root = kNoEntry;
    {
        const auto lock = files->writeLock();
        const QStringList parts = QDir::toNativeSeparators(temporary.path()).split(u'\\', Qt::SkipEmptyParts);
        for (const QString& part : parts) {
            const std::string name = part.toUtf8().toStdString();
            root = root == kNoEntry ? files->addRoot(name) : files->add(root, name, EntryFlag::Directory);
        }
    }
    const auto write = [&](const QString& name, const QByteArray& bytes) {
        {
            QFile file(temporary.filePath(name));
            if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) return false;
        }
        // Read back once: the antivirus's first look at a new file (up to
        // a second) taken here, not in the first search's time.
        QFile back(temporary.filePath(name));
        if (!back.open(QIODevice::ReadOnly) || back.readAll() != bytes) return false;
        const auto lock = files->writeLock();
        const EntryId id = files->add(root, name.toUtf8().toStdString(), 0);
        if (id != kNoEntry) // when it was written, for the rows' date
            files->setModified(id, static_cast<FileTime>(QDateTime::currentSecsSinceEpoch() - 3600));
        return id != kNoEntry;
    };
    check(write(u"牛蛙.txt"_s, "关于牛蛙的笔记\n") && write(u"牛蛙.md"_s, "# 牛蛙\n") && write(u"牛蛙.py"_s, "# 牛蛙\n"),
        "the files could not be written");
    int finishes = 0;
    QObject::connect(&search, &SearchEngine::contentProgress, &launcher,
        [&](quint64, int, int, bool finished) { if (finished) ++finishes; });
    // A change, then the content search it starts until it is over.
    const auto run = [&](const auto& change) {
        const int before = finishes;
        change();
        QElapsedTimer timer;
        timer.start();
        while (!(finishes > before && !launcher.searching()) && timer.elapsed() < 20000)
            pump(10);
        settle(window);
        return finishes > before;
    };
    const auto names = [&] {
        QStringList listed;
        for (int i = 0; i < launcher.results()->count(); ++i)
            listed.append(launcher.results()->at(i)->name);
        listed.sort();
        return listed;
    };
    const auto otherTypesOffered = [&] {
        return std::ranges::any_of(launcher.leftOutHints(), [](const QVariant& h) { return h.toMap().value(u"kind"_s) == u"types"_s; });
    };
    const auto firstChip = [&] { return launcher.folderChips().value(0).toMap(); };

    launcher.setScope(Launcher::Content);
    check(run([&] { launcher.setQuery(u"牛蛙"_s); }), "the content search did not run");
    check(names() == (QStringList {u"牛蛙.md"_s, u"牛蛙.txt"_s}), "内容 did not find the words in both kinds");
    check(otherTypesOffered(), "the .py file passed over was not offered");

    // Where the match is (第 1 行) on the current row too, whose buttons take
    // the right end (QQ group 2026-11-28: they hid it): left of the buttons,
    // the date left of it, the text short of both; on another row at the end.
    for (int i = 0; i < 2; ++i) {
        auto* row = visualNamed(window->contentItem(), u"resultRow-%1"_s.arg(i));
        auto* where = row ? visualNamed(row, u"resultTrailing"_s) : nullptr;
        auto* date = row ? visualNamed(row, u"modifiedLabel"_s) : nullptr;
        auto* text = row ? visualNamed(row, u"resultText"_s) : nullptr;
        check(row && where && date && text, "a content row's parts were not found");
        if (!row || !where || !date || !text)
            break;
        const bool current = row->property("current").toBool();
        check(current == (i == 0), "the first row is not the current one");
        const QRectF at = where->mapRectToItem(row, QRectF(0, 0, where->width(), where->height()));
        check(where->isVisible() && where->property("text").toString() == u"第 1 行" && at.width() > 0,
            "a content row does not say where the match is");
        auto* actions = row->property("actions").value<QQuickItem*>();
        const qreal end = current && actions
            ? row->width() - actions->property("actionsWidth").toReal() - row->property("actionsRightMargin").toReal()
            : row->width();
        check(!current || actions, "the current row shows no buttons");
        check(at.right() <= end - 4, "the place of the match runs into the buttons");
        const QRectF dateAt = date->mapRectToItem(row, QRectF(0, 0, date->width(), date->height()));
        check(date->isVisible() && dateAt.width() > 0, "a content row shows no date");
        check(dateAt.right() <= at.left() - 4, "the date runs into the place of the match");
        const qreal textEnd = text->mapToItem(row, QPointF(text->width(), 0)).x();
        check(textEnd <= dateAt.left(), "the text runs into the date");
        say(u"content row %1 (%2): text to %3, date %4-%5, place %6-%7, buttons from %8"_s.arg(i)
                .arg(current ? u"current"_s : u"other"_s).arg(textEnd).arg(dateAt.left()).arg(dateAt.right())
                .arg(at.left()).arg(at.right()).arg(end));
    }
    check(saveGrab(window, output.filePath(u"content-row-place.png"_s)), "the window did not render");

    // 文本 from the panel's 筛选 (as Panel.chooseType): still 内容, the .txt alone.
    check(run([&] { launcher.toggleFileType(0); }), "choosing a kind did not search again");
    check(launcher.scope() == Launcher::Content && launcher.contentFileTypes() == QList<int> {0},
        "choosing a kind in 内容 left 内容 (GitHub #447)");
    check(names() == QStringList {u"牛蛙.txt"_s}, "内容 was not narrowed to 文本");
    // (The strip's first chip says the kind; the box's placeholder is the same words everywhere since 0.78.)
    check(firstChip().value(u"kind"_s).toInt() == 0 && firstChip().value(u"type"_s).toString().startsWith(u"type:"),
        "the strip does not show the kind first");
    check(launcher.selectedFileTypes().isEmpty() && launcher.fileType() == -1, "文件's own kind was changed");

    // 图片: no file of it has the words, and the .py is not of it either.
    check(run([&] { launcher.chooseFileType(2); }), "another kind did not search again");
    check(launcher.contentFileTypes() == QList<int> {2} && names().isEmpty(), "图片 did not narrow 内容 to pictures");
    check(!otherTypesOffered(), "text of another kind was offered while narrowed to pictures");

    // Two kinds; then the strip's chip of one takes it off.
    check(run([&] { launcher.toggleFileType(1); }), "a second kind did not search again");
    check(launcher.contentFileTypes() == (QList<int> {2, 1}) && names() == QStringList {u"牛蛙.md"_s},
        "two kinds were not both looked in");
    auto* strip = visualNamed(window->contentItem(), u"searchTypeStrip"_s);
    auto* chip = visualNamed(window->contentItem(), u"searchTypeChiptype:pictures"_s);
    check(strip && strip->property("shown").toBool() && chip && chip->property("active").toBool()
            && chip->property("glyph").toString().size() > 0,
        "the strip does not show 图片 on, with its icon");
    check(saveGrab(window, output.filePath(u"content-kinds.png"_s)), "the window did not render");
    check(run([&] { launcher.chooseFolderChip(firstChip().value(u"type"_s).toString()); }), "the chip did not search again");
    check(launcher.contentFileTypes() == QList<int> {1} && names() == QStringList {u"牛蛙.md"_s}, "the chip did not take 图片 off");

    // Kept through 文件 and back; 不限 clears it; 文件夹 is 文件夹's scope.
    launcher.setScope(Launcher::Files);
    check(launcher.selectedFileTypes().isEmpty(), "文件 took 内容's kind");
    check(run([&] { launcher.setScope(Launcher::Content); }) && launcher.contentFileTypes() == QList<int> {1}
            && names() == QStringList {u"牛蛙.md"_s},
        "内容's kind was lost on the way through 文件");
    // The strip's 不限 (在所有文件里搜) is off while kinds are on; a click takes them off.
    const auto anyChip = [&] { return visualNamed(window->contentItem(), u"searchTypeChip"_s); }; // its key ""
    check(anyChip() && !anyChip()->property("active").toBool(), "the strip's 不限 shows on while 内容 is narrowed");
    check(run([&] { launcher.chooseFolderChip(QString()); }) && launcher.contentFileTypes().isEmpty()
            && names() == (QStringList {u"牛蛙.md"_s, u"牛蛙.txt"_s}) && anyChip() && anyChip()->property("active").toBool(),
        "the strip's 不限 did not give every kind back");
    // Ctrl+Tab goes round the folders only: the kinds stay.
    check(run([&] { launcher.toggleFileType(0); }) && launcher.contentFileTypes() == QList<int> {0}, "文本 again did not narrow");
    const QString folder = QDir::toNativeSeparators(temporary.path());
    const bool searchedThere = run([&] { launcher.chooseFolderChip(u"pin:"_s + folder); });
    check(searchedThere && launcher.folderChip() == u"pin:"_s + folder
            && launcher.contentFileTypes() == QList<int> {0} && names() == QStringList {u"牛蛙.txt"_s},
        "a folder with a kind did not search the kind there");
    check(run([&] { launcher.cycleFolderChip(1); }) && launcher.folderChip().isEmpty(), "Ctrl+Tab did not go to 不限");
    check(launcher.contentFileTypes() == QList<int> {0} && names() == QStringList {u"牛蛙.txt"_s},
        "Ctrl+Tab over the folders took the kind off");
    // And the panel's 不限.
    check(run([&] { launcher.chooseFileType(-1); }), "不限 did not search again");
    check(launcher.contentFileTypes().isEmpty() && names() == (QStringList {u"牛蛙.md"_s, u"牛蛙.txt"_s}),
        "不限 did not give every kind back");

    // The files typed among the words ("牛蛙 *.md", "ext:txt;py 牛蛙"): only
    // those are read, nor others counted as passed over; the strip shows
    // what was understood first, on, and a click on it takes the words out
    // of the box. In quotes it is text to find.
    check(run([&] { launcher.setQuery(u"牛蛙 *.md"_s); }) && names() == QStringList {u"牛蛙.md"_s}, "\"*.md\" typed did not narrow 内容");
    check(firstChip().value(u"type"_s).toString() == u"files" && firstChip().value(u"name"_s).toString() == u"*.md",
        "the strip does not show the files typed first");
    check(!otherTypesOffered(), "the .py file was offered while narrowed to *.md");
    auto* typedChip = visualNamed(window->contentItem(), u"searchTypeChipfiles"_s);
    check(typedChip && typedChip->property("active").toBool() && typedChip->property("glyph").toString().size() > 0,
        "the strip's chip of the files typed is not on, with its icon");
    check(launcher.folderHint() == u"或在词后加“文件夹名/”", "the hint still offers what was typed");
    check(anyChip() && !anyChip()->property("active").toBool(), "the strip's 不限 shows on while files are typed");
    check(saveGrab(window, output.filePath(u"content-files.png"_s)), "the window did not render");
    check(run([&] { launcher.setQuery(u"ext:txt;py 牛蛙"_s); }) && names() == QStringList {u"牛蛙.txt"_s} && otherTypesOffered(),
        "\"ext:txt;py\" typed did not narrow 内容 to those types");
    check(run([&] { launcher.setQuery(u"牛蛙 !*.txt"_s); }) && names() == QStringList {u"牛蛙.md"_s}, "\"!*.txt\" typed did not leave the .txt out");
    check(run([&] { launcher.chooseFolderChip(QString()); }) && launcher.query() == u"牛蛙" && anyChip() && anyChip()->property("active").toBool(),
        "the strip's 不限 did not take the files typed out of the box");
    check(run([&] { launcher.setQuery(u"牛蛙 !*.txt"_s); }), "the files typed again did not search");
    check(run([&] { launcher.chooseFolderChip(u"files"_s); }) && launcher.query() == u"牛蛙"
            && names() == (QStringList {u"牛蛙.md"_s, u"牛蛙.txt"_s}) && firstChip().value(u"type"_s).toString().isEmpty(),
        "the chip of the files typed did not take them out of the box");
    check(launcher.folderHint().contains(u"*.docx"_s), "the hint does not say a type can be typed");
    check(run([&] { launcher.setQuery(u"牛蛙 \"*.md\""_s); }) && names().isEmpty() && firstChip().value(u"type"_s).toString().isEmpty(),
        "a quoted \"*.md\" was taken for files, not text");
    check(run([&] { launcher.setQuery(u"牛蛙"_s); }), "the words alone did not search again");

    launcher.chooseFileType(Launcher::kFoldersChip);
    check(launcher.scope() == Launcher::Folders, "文件夹 in 内容 is not 文件夹's scope");
    window->hide();
    say(u"content kinds: 内容 narrowed by 文件's chips, real files and search workers"_s);
    return ok;
}

namespace {

// --type-strip-scroll: more kinds than the strip has room for, all chosen,
// in the 界面风格 --style names. A chip cut off at either end is hidden and
// takes no clicks through its MouseArea alone: the chip itself stays enabled,
// since a style's key may change with that (tactile's chosen key turns bold,
// wider), and `whole` reads the chip's width (a binding loop, 2026-11-24).
// --preview-results <dir> --type-strip-counts: 文件's chips with how many of
// what is typed each lists (Launcher.fileTypeCounts): a tag after each name,
// the chip as much wider; none for no numbers, and the chips as before.
bool checkTypeStripCounts(QQmlEngine* qml, const QDir& output)
{
    QTemporaryDir temporary;
    IndexService index(temporary.filePath(u"index"_s), IndexService::Options{});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    FileTypes types;
    for (const auto& [name, extension] : {std::pair {u"文档"_s, u"docx"_s}, {u"图片"_s, u"jpg"_s}, {u"视频"_s, u"mp4"_s},
             {u"音频"_s, u"mp3"_s}, {u"压缩包"_s, u"zip"_s}})
        types.append(FileType {name, {extension}});
    launcher.setFileTypes(types);
    ClipStore store(temporary.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) return false;
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qml, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { say(component.errorString()); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);
    bool ok = true;
    const auto check = [&](bool condition, const char* reason) {
        ok = condition && ok;
        if (!condition) qWarning("type strip counts regression: %s", reason);
    };
    launcher.setScope(Launcher::Files);
    launcher.toggleFileType(0); // 文档 chosen: the others' numbers stay
    settle(window);
    const auto chipOf = [&](int type) { return visualNamed(window->contentItem(), u"searchTypeChip%1"_s.arg(type)); };
    const auto tagOf = [&](int type) { QQuickItem* chip = chipOf(type); return chip ? visualNamed(chip, u"searchTypeChipCount"_s) : nullptr; };
    const QList<int> shown {-1, -2, 0, 1, 2, 3, 4};
    QList<qreal> plain;
    for (const int type : shown) {
        QQuickItem* chip = chipOf(type);
        QQuickItem* tag = tagOf(type);
        if (!chip || !tag) { check(false, "a chip or its tag is missing"); return false; }
        check(!tag->isVisible(), "a tag shows with no numbers");
        plain.append(chip->width());
        // Laid out by the icon's container: an even square, as far from the chip's left edge as from
        // its top and bottom, the name a fixed gap after it.
        QQuickItem* icon = visualNamed(chip, u"searchTypeChipIcon"_s);
        QQuickItem* name = visualNamed(chip, u"searchTypeChipName"_s);
        if (!icon || !name) { check(false, "a chip's icon or name is missing"); return false; }
        if (icon->isVisible()) {
            const qreal left = icon->x();
            const qreal top = icon->y();
            const qreal bottom = chip->height() - top - icon->height();
            const qreal gap = name->x() - (left + icon->width());
            if (icon->width() != icon->height() || std::fmod(icon->width(), 2) != 0 || std::abs(left - top) > 0.01 || std::abs(top - bottom) > 0.7
                || std::abs(gap - 4) > 0.01) {
                qWarning("type strip counts regression: chip %d: icon box %.1fx%.1f, %.2f from the left, %.2f from the top, "
                         "%.2f from the bottom, %.2f before the name", type, icon->width(), icon->height(), left, top, bottom, gap);
                ok = false;
            }
        }
    }
    check(saveGrab(window, output.filePath(u"type-strip-counts-none.png"_s)), "the window did not render");
    // all, folders, then the kinds: small, none, and too long to write out.
    launcher.setFileTypeCounts({QVariant(1'254'380), QVariant(3), QVariant(128), QVariant(0), QVariant(9'999), QVariant(10'000), QVariant(356'000)});
    settle(window);
    const qreal dpr = window->effectiveDevicePixelRatio();
    for (int i = 0; i < shown.size(); ++i) {
        QQuickItem* chip = chipOf(shown.at(i));
        QQuickItem* tag = tagOf(shown.at(i));
        check(tag->isVisible(), "a tag does not show with numbers");
        check(chip->width() > plain.at(i) + tag->width(), "a chip is not wider by its tag");
        // Inside its chip, clear of the edge, on whole device pixels.
        const QPointF at = tag->mapToItem(chip, QPointF(0, 0));
        check(at.x() + tag->width() <= chip->width() - 4 && at.x() > 0, "a tag is not inside its chip");
        const qreal left = tag->mapToScene(QPointF(0, 0)).x() * dpr;
        check(std::abs(left - std::round(left)) < 0.01, "a tag is not on a whole device pixel");
    }
    check(launcher.countLabel(128) == u"128" && launcher.countLabel(0) == u"0" && launcher.countLabel(9'999) == u"9999",
        "a small count is not written out");
    check(launcher.countLabel(10'000) == u"1万" && launcher.countLabel(356'000) == u"35万"
            && launcher.countLabel(1'254'380) == u"125万" && launcher.countLabel(19'999) == u"1.9万"
            && launcher.countLabel(230'000'000) == u"2.3亿",
        "a large count is not shortened");
    check(saveGrab(window, output.filePath(u"type-strip-counts.png"_s)), "the window did not render");
    // Switched off: the numbers go, the chips as wide as before.
    launcher.setTypeCounts(false);
    settle(window);
    for (int i = 0; i < shown.size(); ++i)
        check(!tagOf(shown.at(i))->isVisible() && chipOf(shown.at(i))->width() == plain.at(i), "switched off, a tag or its room stays");
    return ok;
}

bool checkTypeStripScroll(QQmlEngine* qml, const QDir& output)
{
    static QtMessageHandler counted = nullptr;
    static int loops = 0;
    loops = 0;
    counted = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& context, const QString& message) {
        if (message.contains(u"Binding loop detected"_s))
            ++loops;
        counted(type, context, message);
    });
    const auto restore = qScopeGuard([] { qInstallMessageHandler(counted); });
    QTemporaryDir temporary;
    IndexService index(temporary.filePath(u"index"_s), IndexService::Options{});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    FileTypes types;
    for (const auto& [name, extension] : {std::pair {u"图片"_s, u"jpg"_s}, {u"文档"_s, u"docx"_s}, {u"表格"_s, u"xlsx"_s},
             {u"演示"_s, u"pptx"_s}, {u"PDF"_s, u"pdf"_s}, {u"音乐"_s, u"mp3"_s}, {u"视频"_s, u"mp4"_s},
             {u"压缩包"_s, u"zip"_s}, {u"程序"_s, u"exe"_s}, {u"代码"_s, u"cpp"_s}, {u"文本"_s, u"txt"_s},
             {u"电子书"_s, u"epub"_s}, {u"设计稿"_s, u"psd"_s}, {u"字体"_s, u"ttf"_s}})
        types.append(FileType {name, {extension}});
    launcher.setFileTypes(types);
    ClipStore store(temporary.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) return false;
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qml, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { say(component.errorString()); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);
    bool ok = true;
    const auto check = [&](bool condition, const char* reason) {
        ok = condition && ok;
        if (!condition) qWarning("type strip scroll regression: %s", reason);
    };
    launcher.setScope(Launcher::Files);
    for (int i = 0; i < types.size(); ++i)
        launcher.toggleFileType(i);
    settle(window);
    auto* strip = visualNamed(window->contentItem(), u"searchTypeStrip"_s);
    check(strip && strip->property("shown").toBool() && strip->property("scrolls").toBool()
            && launcher.selectedFileTypes().size() == types.size(),
        "the strip does not scroll with every kind chosen");
    if (!strip) return false;
    const auto chipOf = [&](int type) { return visualNamed(window->contentItem(), u"searchTypeChip%1"_s.arg(type)); };
    const auto areaOf = [](QQuickItem* chip) { return visualNamed(chip, u"searchTypeChipArea"_s); };
    // Each kind's chip: shown whole and clickable, or cut off, hidden and
    // not; enabled either way, as wide wherever it is.
    QList<qreal> widths;
    const auto agree = [&](const char* where) {
        int shown = 0;
        int cut = 0;
        QList<qreal> now;
        for (int type = 0; type < types.size(); ++type) {
            QQuickItem* chip = chipOf(type);
            QQuickItem* area = chip ? areaOf(chip) : nullptr;
            if (!chip || !area) { check(false, "a kind's chip or its MouseArea is missing"); return; }
            const bool whole = chip->property("whole").toBool();
            (whole ? shown : cut) += 1;
            now.append(chip->width());
            // MouseArea.enabled is its own (mouse events only), not Item's isEnabled().
            const bool clickable = area->property("enabled").toBool();
            if (!chip->isEnabled() || clickable != whole || (chip->opacity() > 0.5) != whole) {
                qWarning("type strip scroll regression: %s: chip %d whole %d enabled %d clickable %d opacity %.2f", where, type,
                    whole, chip->isEnabled(), clickable, chip->opacity());
                ok = false;
            }
        }
        check(shown > 1 && cut > 0, "the strip does not show some chips whole and cut others off");
        check(widths.isEmpty() || widths == now, "a chip's width changed with where it is");
        widths = now;
    };
    agree("at the start");
    check(saveGrab(window, output.filePath(u"type-strip-start.png"_s)), "the window did not render");
    // Scrolled to the end, as Ctrl+Tab past the last chip shows it: the first ones cut off now.
    QQmlExpression toEnd(qmlContext(strip), strip, u"scrollTo(lastFirst(), false)"_s);
    toEnd.evaluate();
    check(!toEnd.hasError(), "the strip could not be scrolled");
    settle(window);
    check(strip->property("firstChip").toInt() > 0 && !chipOf(0)->property("whole").toBool()
            && chipOf(types.size() - 1)->property("whole").toBool(),
        "the strip did not scroll to its last chip");
    agree("at the end");
    check(saveGrab(window, output.filePath(u"type-strip-end.png"_s)), "the window did not render");
    // A whole chip still takes its click: that kind alone, whatever was
    // chosen (website feedback 342db54d, 51bd44d5); again, any kind; with
    // Ctrl, one more kind or one less.
    const int lastType = static_cast<int>(types.size()) - 1;
    const auto click = [&](int type, Qt::KeyboardModifiers modifiers) {
        QQuickItem* last = chipOf(type);
        check(last && last->property("whole").toBool(), "the chip is not there to be clicked");
        if (!last)
            return;
        const QPointF at = last->mapToScene(QPointF(last->width() / 2, last->height() / 2));
        for (const auto& [type, buttons] : {std::pair {QEvent::MouseButtonPress, Qt::MouseButtons(Qt::LeftButton)},
                 {QEvent::MouseButtonRelease, Qt::MouseButtons()}}) {
            QMouseEvent event(type, at, window->mapToGlobal(at), Qt::LeftButton, buttons, modifiers);
            QCoreApplication::sendEvent(window, &event);
        }
        settle(window);
    };
    click(lastType, {});
    check(launcher.selectedFileTypes() == QList<int> {lastType}, "a click on a chip did not leave its kind alone chosen");
    click(lastType, {});
    check(launcher.selectedFileTypes().isEmpty(), "a click on the only kind chosen did not go back to any kind");
    // Back at the start of the strip, its first kinds whole: the Ctrl+clicks are on those.
    click(0, Qt::ControlModifier);
    check(launcher.selectedFileTypes() == QList<int> {0}, "Ctrl+click did not choose the kind");
    click(1, Qt::ControlModifier);
    check(launcher.selectedFileTypes().size() == 2 && launcher.selectedFileTypes().contains(0) && launcher.selectedFileTypes().contains(1),
        "with Ctrl, a second kind did not join the first");
    click(0, Qt::ControlModifier);
    check(launcher.selectedFileTypes() == QList<int> {1}, "Ctrl+click on a kind chosen did not take it off");
    click(0, Qt::ControlModifier);
    click(0, {});
    check(launcher.selectedFileTypes() == QList<int> {0}, "a click on one of two kinds chosen did not leave it alone chosen");
    launcher.pickFileType(-1, false);
    check(launcher.selectedFileTypes().isEmpty(), "不限 did not clear the kinds");
    check(loops == 0, "a binding loop while the chips scroll");
    window->hide();
    say(u"type strip scroll: cut-off chips hidden and not clickable, enabled and as wide (%1)"_s.arg(SystemTheme::uiStyle()));
    return ok;
}

// --apps-grid (GitHub #296): 应用 as the settings bring it, with this PC's own
// apps: the tab last among the scopes and gone with the setting, the grid in
// place of the rows, the strip's three choices, words typed matched as 全部
// matches apps, the star, and the keys along the tiles.
bool checkAppsGrid(QQmlEngine* qmlEngine, const QDir& output)
{
    bool ok = true;
    const auto check = [&](bool condition, const QString& reason) {
        ok = condition && ok;
        if (!condition)
            qWarning().noquote() << u"apps grid: "_s + reason;
    };
    QTemporaryDir temporary;
    IndexService index(temporary.path(), IndexService::Options {});
    AppCatalog apps;
    SystemCatalog places;
    std::stop_source stop;
    apps.setApps(std::make_shared<const AppList>(loadInstalledApps(stop.get_token())));
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    Favorites favorites(temporary.filePath(u"favorites.json"_s));
    SearchEngine search(&index, &apps, &places);
    const QString stateFile = temporary.filePath(u"state.ini"_s);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setFavorites(&favorites);
    launcher.setSwitches(nullptr, stateFile);
    launcher.setContentOptions(true, {u"txt"_s}, ContentSizeLimits {}, false, false);
    Settings settings;
    settings.fileTypes = Settings::defaultFileTypes();
    launcher.setFileTypes(settings.namedFileTypes());
    ClipStore store(temporary.filePath(u"clipboard"_s));
    check(store.open(QDateTime::currentMSecsSinceEpoch()), u"could not open isolated history"_s);
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(stateFile, u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qmlEngine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << component.errorString(); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);
    settle(window);
    const auto key = [&](int code, Qt::KeyboardModifiers modifiers = {}) {
        QKeyEvent event(QEvent::KeyPress, code, modifiers);
        QCoreApplication::sendEvent(window, &event);
        settle(window, 2);
    };
    const auto count = [&] { return launcher.results()->count(); };
    const auto name = [&](int row) { return launcher.results()->data(launcher.results()->index(row), ResultModel::NameRole).toString(); };
    const auto favorite = [&](int row) { return launcher.results()->data(launcher.results()->index(row), ResultModel::FavoriteRole).toBool(); };
    auto* tabs = visualNamed(window->contentItem(), u"searchScopeTabs"_s);
    auto* grid = visualNamed(window->contentItem(), u"appsGrid"_s);
    auto* strip = visualNamed(window->contentItem(), u"searchTypeStrip"_s);
    auto* field = visualNamed(window->contentItem(), u"searchField"_s);
    check(tabs && grid && strip && field, u"the production tabs, grid, strip and field"_s);
    if (!tabs || !grid || !strip || !field)
        return false;
    field->forceActiveFocus();

    // Off, as it comes: no tab, Tab never reaches it, and it cannot be set.
    check(tabs->property("labels").toList().size() == 3, u"without the setting there are not three tabs"_s);
    launcher.setScope(Launcher::Apps);
    check(launcher.scope() == Launcher::All, u"应用 could be chosen without its tab"_s);
    for (int i = 0; i < 3; ++i)
        launcher.cycleScope(1);
    check(launcher.scope() == Launcher::All, u"Tab did not go 全部, 文件, 内容 and back without the tab"_s);

    launcher.setAppsTab(true);
    settle(window);
    check(tabs->property("labels").toList().size() == 4 && tabs->property("labels").toList().last().toString() == u"应用",
        u"应用 is not the fourth and last tab"_s);
    launcher.cycleScope(-1); // Shift+Tab from 全部
    settle(window, 6);
    check(launcher.scope() == Launcher::Apps && tabs->property("current").toInt() == 3, u"Shift+Tab from 全部 is not 应用, shown current"_s);
    check(grid->isVisible() && window->property("view").value<QObject*>() == grid, u"the grid is not the window's view"_s);
    check(strip->property("shown").toBool() && strip->property("apps").toBool() && strip->property("chips").toList().size() == 4,
        u"the strip does not show the apps' four choices"_s);
    const QList<int> counts = launcher.appCounts();
    say(u"apps: %1 frequent, %2 favorites, %3 in all; %4 columns"_s.arg(counts.value(0)).arg(counts.value(1)).arg(counts.value(2))
            .arg(grid->property("columns").toInt()));
    check(counts.value(2) > 10, u"this PC's apps were not read"_s);
    check(launcher.appsView() == Launcher::FrequentApps && count() == counts.value(0), u"常用 does not list the frequent apps"_s);
    check(saveGrab(window, output.filePath(u"apps-frequent.png"_s)), u"render 常用"_s);

    key(Qt::Key_Tab, Qt::ControlModifier);
    check(launcher.appsView() == Launcher::FavoriteApps && count() == 0, u"Ctrl+Tab did not go on to an empty 收藏"_s);
    check(saveGrab(window, output.filePath(u"apps-favorites-empty.png"_s)), u"render 收藏, empty"_s);
    key(Qt::Key_Tab, Qt::ControlModifier);
    check(launcher.appsView() == Launcher::AllApps && count() == counts.value(2), u"全部 does not list every app"_s);
    check(QSettings(stateFile, QSettings::IniFormat).value(u"Search/AppsView"_s).toString() == u"all", u"the strip's choice was not kept"_s);
    check(grid->property("count").toInt() == count() && grid->property("currentIndex").toInt() == 0, u"the grid's tiles are not the rows, the first current"_s);
    settle(window, 8);
    check(saveGrab(window, output.filePath(u"apps-all.png"_s)), u"render 全部"_s);

    // The keys along the tiles: nothing typed, so ← → move too.
    const int columns = grid->property("columns").toInt();
    key(Qt::Key_Right);
    check(grid->property("currentIndex").toInt() == 1, u"→ did not go to the second tile"_s);
    key(Qt::Key_Down);
    check(grid->property("currentIndex").toInt() == 1 + columns, u"↓ did not go one row of tiles down"_s);
    key(Qt::Key_Left);
    check(grid->property("currentIndex").toInt() == columns, u"← did not go one tile back"_s);
    key(Qt::Key_Up);
    check(grid->property("currentIndex").toInt() == 0, u"↑ did not go one row of tiles up"_s);
    key(Qt::Key_PageDown);
    const int paged = grid->property("currentIndex").toInt();
    check(paged > 0 && paged % columns == 0, u"Page Down did not go whole rows down (%1)"_s.arg(paged));
    check(grid->property("contentY").toReal() > 0, u"the grid did not scroll to the current tile"_s);
    check(saveGrab(window, output.filePath(u"apps-all-paged.png"_s)), u"render a page down"_s);

    // The star: the row's own favorite action.
    grid->setProperty("currentIndex", 0);
    const QString starred = name(0);
    launcher.trigger(0, Launcher::AddFavorite);
    settle(window, 4);
    check(favorite(0) && launcher.appCounts().value(1) == 1, u"the star did not make the first app a favorite"_s);
    launcher.setAppsView(Launcher::FavoriteApps);
    settle(window, 4);
    check(count() == 1 && name(0) == starred && favorite(0), u"收藏 does not list the starred app"_s);
    check(saveGrab(window, output.filePath(u"apps-favorites.png"_s)), u"render 收藏"_s);
    launcher.trigger(0, Launcher::RemoveFavorite);
    settle(window, 4);
    check(count() == 0 && launcher.appCounts().value(1) == 0, u"the star taken away, the app is still in 收藏"_s);

    // Words typed: as 全部 finds apps, among the ones chosen.
    launcher.setAppsView(Launcher::AllApps);
    launcher.setQuery(u"jsq"_s);
    settle(window, 4);
    say(u"jsq: %1 tile(s), first \"%2\""_s.arg(count()).arg(count() > 0 ? name(0) : QString()));
    check(count() > 0 && count() < counts.value(2), u"the pinyin initials jsq did not narrow the apps"_s);
    check(saveGrab(window, output.filePath(u"apps-typed.png"_s)), u"render the typed search"_s);
    // What Windows lists the software under, not what its shortcuts are called
    // (said, not checked: it is this PC's own software).
    for (const QString& typed : {u"microsoft office"_s, u"office ltsc"_s, u"visio"_s, u"blender foundation"_s}) {
        launcher.setQuery(typed);
        settle(window, 4);
        QStringList found;
        for (int i = 0; i < qMin(count(), 6); ++i)
            found.append(name(i));
        say(u"%1: %2 tile(s): %3"_s.arg(typed).arg(count()).arg(found.join(u", "_s)));
    }
    launcher.setQuery(u"zzzqqqxxx"_s);
    settle(window, 4);
    check(count() == 0 && !window->property("showEmptyState").toBool(), u"nothing found is not the grid's own line alone"_s);
    check(saveGrab(window, output.filePath(u"apps-none.png"_s)), u"render nothing found"_s);
    launcher.setQuery({});
    settle(window, 4);
    check(count() == counts.value(2), u"the words gone, the apps are not all back"_s);

    // 运行: the windows open now as tiles (this probe's own are not among
    // them), no star on them, narrowed by the words typed; kept as the choice.
    // The apps in the tray are this probe's own to say (none, to begin with):
    // what this PC runs in its tray is not something to test by.
    std::mutex trayLock; // the launcher asks from a thread of its own
    std::vector<std::size_t> inTray;
    const Launcher::TrayPrograms fromProbe = [&](const AppList&, const SearchResults&) {
        const std::scoped_lock hold(trayLock);
        std::vector<tray::TrayApp> apps;
        for (const std::size_t i : inTray)
            apps.push_back({i, {}});
        return apps;
    };
    launcher.setTrayPrograms(fromProbe);
    const auto setInTray = [&](std::vector<std::size_t> apps) {
        const std::scoped_lock hold(trayLock);
        inTray = std::move(apps);
    };
    const auto waitFor = [&](const std::function<bool()>& done, int limit = 5000) {
        QElapsedTimer waited;
        waited.start();
        while (!done() && waited.elapsed() < limit)
            pump(20);
        settle(window, 2);
        return done();
    };
    launcher.setAppsView(Launcher::RunningApps);
    settle(window, 6);
    const int running = launcher.appCounts().value(Launcher::RunningApps);
    say(u"运行: %1 window(s), first \"%2\""_s.arg(running).arg(count() > 0 ? name(0) : QString()));
    check(running > 0 && count() == running, u"运行 does not list the open windows"_s);
    check(count() == 0 || launcher.results()->data(launcher.results()->index(0), ResultModel::WindowResultRole).toBool(),
        u"运行's tiles are not windows"_s);
    check(QSettings(stateFile, QSettings::IniFormat).value(u"Search/AppsView"_s).toString() == u"running", u"运行 was not kept as the choice"_s);
    check(saveGrab(window, output.filePath(u"apps-running.png"_s)), u"render 运行"_s);
    grid->setProperty("currentIndex", qMin(1, count() - 1));
    pump(1700); // past a tick: the same windows are not laid out again
    check(grid->property("currentIndex").toInt() == qMin(1, count() - 1), u"运行's tick took the selection back to the first tile"_s);
    launcher.setQuery(u"zzzqqqxxx"_s);
    settle(window, 4);
    check(count() == 0, u"words no window has still list windows"_s);
    // Not running, not here: it says where such a program is (GitHub #738).
    auto* none = visualNamed(window->contentItem(), u"appsEmptyText"_s);
    check(none && none->isVisible()
            && none->property("text").toString()
                == QCoreApplication::translate("Main", "没有正在运行的程序叫这个名字。没打开的程序，到“全部”里找"),
        u"运行 with nothing of that name does not point at 全部"_s);
    check(saveGrab(window, output.filePath(u"apps-running-none.png"_s)), u"render 运行 with nothing found"_s);
    launcher.setQuery({});
    settle(window, 4);

    // An app running in the tray has no window to switch to (GitHub #738): it is a tile
    // after the windows, marked, named like any app, counted, and Enter would start it.
    const std::shared_ptr<const AppList> installed = apps.apps();
    std::size_t kept = 0;
    while (kept < installed->size() && (*installed)[kept].auxiliary)
        ++kept;
    check(kept < installed->size(), u"no app to keep in the tray"_s);
    if (kept < installed->size()) {
        const QString keptName = (*installed)[kept].name;
        const int windows = count();
        const auto trayRole = [&](int row) { return launcher.results()->data(launcher.results()->index(row), ResultModel::TrayResultRole).toBool(); };
        setInTray({kept});
        launcher.setTrayPrograms(fromProbe); // asked afresh, not by the answer kept
        launcher.setAppsView(Launcher::AllApps);
        launcher.setAppsView(Launcher::RunningApps);
        waitFor([&] { return count() == windows + 1; }); // the answer comes from its thread
        say(u"运行 with %1 in the tray: %2 tile(s) after %3 window(s)"_s.arg(keptName).arg(count()).arg(windows));
        check(count() == windows + 1 && name(windows) == keptName && trayRole(windows), u"运行 does not list the app in the tray after the windows"_s);
        check(windows == 0 || (!trayRole(0) && launcher.results()->data(launcher.results()->index(0), ResultModel::WindowResultRole).toBool()),
            u"a window's tile is marked as one in the tray"_s);
        check(launcher.appCounts().value(Launcher::RunningApps) == windows + 1, u"运行's count leaves out the app in the tray"_s);
        check(saveGrab(window, output.filePath(u"apps-running-tray.png"_s)), u"render 运行 with an app in the tray"_s);
        launcher.setQuery(keptName);
        settle(window, 4);
        bool found = false;
        for (int i = 0; i < count(); ++i)
            found = found || (trayRole(i) && name(i) == keptName);
        check(found, u"the app in the tray is not found by its name in 运行"_s);
        launcher.setQuery({});
        settle(window, 4);
        // The tick follows it: gone from the tray, gone from the grid; and not asked again for nothing.
        grid->setProperty("currentIndex", count() - 1);
        pump(1700);
        check(count() == windows + 1 && grid->property("currentIndex").toInt() == count() - 1,
            u"运行's tick laid the same apps out again"_s);
        setInTray({});
        check(waitFor([&] { return count() == windows; }), u"运行 still lists an app that left the tray"_s);
    }
    { // the real thing, on this PC (said, not checked: it is this PC's own tray)
        const SearchResults windows = windowsearch::snapshot(windowsearch::Own::Included);
        std::vector<tray::TrayApp> real = tray::running(*installed, windows); // the first reads the registry
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 20; ++i)
            real = tray::running(*installed, windows);
        QStringList names;
        for (const tray::TrayApp& inTray : real)
            names.append((*installed)[inTray.app].name);
        const tray::Registered known = tray::registered();
        say(u"tray::running on this PC: %1 app(s) (%2) of %3 remembered tray program(s), %4 ms a scan"_s.arg(real.size())
                .arg(names.join(u", "_s)).arg(known.programs.size()).arg(timer.nsecsElapsed() / 20.0 / 1000000.0, 0, 'f', 2));
        // And through the launcher with nothing of the probe's own in it: what the scan found is in the grid.
        launcher.setTrayPrograms({});
        launcher.setAppsView(Launcher::AllApps);
        launcher.setAppsView(Launcher::RunningApps);
        const auto tilesInTray = [&] {
            QStringList shown;
            for (int i = 0; i < count(); ++i) {
                if (launcher.results()->data(launcher.results()->index(i), ResultModel::TrayResultRole).toBool())
                    shown.append(name(i));
            }
            return shown;
        };
        waitFor([&] { return tilesInTray().size() == static_cast<qsizetype>(real.size()); });
        say(u"运行 through the real scan: %1 tile(s) in the tray (%2)"_s.arg(tilesInTray().size()).arg(tilesInTray().join(u", "_s)));
        check(tilesInTray().size() == static_cast<qsizetype>(real.size()), u"运行 does not show the apps the real scan found in the tray"_s);
    }
    key(Qt::Key_Tab, Qt::ControlModifier);
    check(launcher.appsView() == Launcher::FrequentApps, u"Ctrl+Tab from 运行 is not 常用"_s);
    launcher.setAppsView(Launcher::AllApps);
    settle(window, 4);

    // The panel has no grid: 应用 gives way to 全部 there, and is back with the box.
    launcher.setPanel(true);
    settle(window, 6);
    check(launcher.scope() == Launcher::All && !launcher.appsTab(), u"应用 stayed in the panel"_s);
    launcher.setPanel(false);
    settle(window, 6);
    check(launcher.scope() == Launcher::Apps, u"应用 did not come back with the box"_s);
    launcher.cycleScope(1);
    check(launcher.scope() == Launcher::All, u"Tab from 应用 is not 全部"_s);
    launcher.setScope(Launcher::Apps);
    launcher.setAppsTab(false);
    settle(window, 4);
    check(launcher.scope() == Launcher::All && tabs->property("labels").toList().size() == 3 && !grid->isVisible(),
        u"the setting off, 应用 is still there"_s);
    QElapsedTimer settling;
    settling.start();
    while (launcher.searching() && settling.elapsed() < 2000)
        pump(10);
    launcher.setSwitches(nullptr, {});
    return ok;
}

// --icon-stand-in: a row whose icon Windows keeps waiting (its lookup held
// here as a shell call that does not come back holds it) shows what it is, a
// program's glyph, where its icon will be, not a hole; the other rows have
// their icons meanwhile; the icon takes the glyph's place the moment it is
// there. Programs of Windows' own stand for the user's apps.
std::atomic<bool> g_iconHeld {false};
QString g_iconHeldOf; // the path whose icon is held, set before any lookup

bool checkIconStandIn(QQmlEngine* qmlEngine, const QDir& output)
{
    bool ok = true;
    const auto check = [&](bool condition, const QString& reason) {
        ok = condition && ok;
        if (!condition)
            qWarning().noquote() << u"icon stand-in: "_s + reason;
    };
    QTemporaryDir temporary;
    IndexService index(temporary.path(), IndexService::Options {});
    AppCatalog apps;
    SystemCatalog places;
    const QString windows = QDir::toNativeSeparators(qEnvironmentVariable("SystemRoot", u"C:\\Windows"_s));
    const auto program = [&](const QString& name, const QString& file) {
        AppInfo app;
        app.name = name;
        app.id = app.target = windows + u'\\' + file;
        app.portable = true; // opened by its path, its icon the file's
        app.prepare();
        return app;
    };
    const AppList list {program(u"记事本"_s, u"System32\\notepad.exe"_s), program(u"记事清理"_s, u"System32\\cleanmgr.exe"_s),
        program(u"记事计算"_s, u"System32\\charmap.exe"_s)};
    apps.setApps(std::make_shared<const AppList>(list));
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    Favorites favorites(temporary.filePath(u"favorites.json"_s));
    SearchEngine search(&index, &apps, &places);
    const QString stateFile = temporary.filePath(u"state.ini"_s);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setFavorites(&favorites);
    launcher.setSwitches(nullptr, stateFile);
    ClipStore store(temporary.filePath(u"clipboard"_s));
    check(store.open(QDateTime::currentMSecsSinceEpoch()), u"could not open isolated history"_s);
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(stateFile, u"Launcher"_s);
    WindowFrame frame(false);

    g_iconHeldOf = FileIconProvider::iconUrl(list[0].target, false).section(u'/', -1); // the address's last part
    g_iconHeld = true;
    FileIconProvider::setLoadHook([](const QString& id) {
        while (g_iconHeld.load() && id.endsWith(g_iconHeldOf))
            ::Sleep(5);
    });
    const auto letGo = qScopeGuard([] {
        g_iconHeld = false;
        FileIconProvider::setLoadHook(nullptr);
    });

    QQmlComponent component(qmlEngine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << component.errorString(); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);
    settle(window);

    // Every row's icon slot with its Image and, where one was made, its stand-in.
    struct Slot { QQuickItem* slot; QQuickItem* image; QQuickItem* standIn; };
    const auto iconSlots = [&] {
        std::vector<Slot> found;
        std::function<void(QQuickItem*)> walk = [&](QQuickItem* item) {
            if (item->objectName() == u"resultIcon" && item->isVisible()) {
                Slot slot {item, nullptr, nullptr};
                for (QQuickItem* child : item->childItems()) {
                    if (QString::fromLatin1(child->metaObject()->className()).startsWith(u"QQuickImage") && !slot.image)
                        slot.image = child;
                    if (QQuickItem* glyph = visualNamed(child, u"iconStandIn"_s))
                        slot.standIn = glyph;
                }
                found.push_back(slot);
                return;
            }
            for (QQuickItem* child : item->childItems())
                walk(child);
        };
        walk(window->contentItem());
        std::ranges::sort(found, {}, [](const Slot& s) { return s.slot->mapToScene(QPointF()).y(); });
        return found;
    };
    constexpr int kReady = 1, kLoading = 2; // Image.status

    launcher.setQuery(u"记事"_s);
    settle(window, 2);
    check(launcher.results()->count() == 3, u"%1 rows for the three programs"_s.arg(launcher.results()->count()));
    std::vector<Slot> rows = iconSlots();
    check(rows.size() == 3 && rows[0].image && rows[1].image && rows[2].image, u"the rows' icons were not found"_s);
    if (rows.size() != 3 || !rows[0].image)
        return false;
    check(rows[0].image->property("status").toInt() == kLoading, u"the first row's icon is not held"_s);
    pump(900); // later than any icon that is only slow to start
    settle(window, 1);
    rows = iconSlots();
    check(rows[0].standIn && rows[0].standIn->isVisible(), u"the row whose icon is held shows no stand-in"_s);
    if (rows[0].standIn) {
        const QPointF glyph = rows[0].standIn->mapToItem(rows[0].slot, QPointF(rows[0].standIn->width() / 2, rows[0].standIn->height() / 2));
        say(u"stand-in %1 px in a %2 px slot, its middle at %3, %4"_s.arg(rows[0].standIn->width()).arg(rows[0].slot->width())
                .arg(glyph.x()).arg(glyph.y()));
        check(rows[0].standIn->width() == 24 && qAbs(glyph.x() - 16) <= 0.5 && qAbs(glyph.y() - 16) <= 0.5,
            u"the stand-in is not 24 px in the middle of the slot"_s);
    }
    for (int row = 1; row < 3; ++row)
        check(rows[row].image->property("status").toInt() == kReady && !rows[row].standIn,
            u"row %1 does not simply have its icon"_s.arg(row + 1));
    check(saveGrab(window, output.filePath(u"icon-stand-in-held.png"_s)), u"render the held icon"_s);

    g_iconHeld = false;
    pump(300);
    settle(window, 1);
    rows = iconSlots();
    check(rows.size() == 3 && rows[0].image->property("status").toInt() == kReady && !rows[0].standIn,
        u"the icon did not take the stand-in's place when it came"_s);
    check(saveGrab(window, output.filePath(u"icon-stand-in-back.png"_s)), u"render the icon back"_s);
    return ok;
}

// --home-apps: the row of apps in the box opened from the taskbar, with
// programs of Windows' own standing for the user's apps. Those opened most;
// the row's menu by a right click, its ⋯ and the Menu key; one app taken out
// of it and the next moving up; the favorite apps instead, the line that says
// there is none yet, one unfavorited from the row; no row; the choices handed
// on for the settings to keep. No app is ever opened: nothing here clicks a
// tile with the left button or presses Enter on one.
bool checkHomeApps(QQmlEngine* qmlEngine, const QDir& output)
{
    bool ok = true;
    const auto check = [&](bool condition, const QString& reason) {
        ok = condition && ok;
        if (!condition)
            qWarning().noquote() << u"home apps: "_s + reason;
    };
    QTemporaryDir temporary;
    IndexService index(temporary.path(), IndexService::Options {});
    AppCatalog apps;
    SystemCatalog places;
    const QString windows = QDir::toNativeSeparators(qEnvironmentVariable("SystemRoot", u"C:\\Windows"_s));
    const auto program = [&](const QString& name, const QString& file) {
        AppInfo app;
        app.name = name;
        app.id = app.target = windows + u'\\' + file;
        app.portable = true; // opened by its path, its icon the file's
        app.prepare();
        return app;
    };
    const AppList list {program(u"记事本"_s, u"System32\\notepad.exe"_s),
        program(u"Windows PowerShell ISE"_s, u"System32\\WindowsPowerShell\\v1.0\\powershell_ise.exe"_s),
        program(u"画图"_s, u"System32\\mspaint.exe"_s), program(u"命令提示符"_s, u"System32\\cmd.exe"_s),
        program(u"注册表编辑器"_s, u"regedit.exe"_s), program(u"任务管理器"_s, u"System32\\Taskmgr.exe"_s),
        program(u"字符映射表"_s, u"System32\\charmap.exe"_s), program(u"磁盘清理"_s, u"System32\\cleanmgr.exe"_s)};
    apps.setApps(std::make_shared<const AppList>(list));
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (std::size_t i = 0; i < list.size(); ++i) { // the first opened most, and so on down
        for (std::size_t n = i; n < list.size(); ++n)
            history.record(list[i].launchPath(), now - 60'000 * static_cast<qint64>(n + 1));
    }
    Favorites favorites(temporary.filePath(u"favorites.json"_s));
    SearchEngine search(&index, &apps, &places);
    const QString stateFile = temporary.filePath(u"state.ini"_s);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setFavorites(&favorites);
    launcher.setSwitches(nullptr, stateFile);
    launcher.setRecordHistory(true);
    ClipStore store(temporary.filePath(u"clipboard"_s));
    check(store.open(now), u"could not open isolated history"_s);
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(stateFile, u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qmlEngine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << component.errorString(); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    // The row shows only in the box standing on the taskbar, which Placement
    // keeps there: on the screen, then, but unseen and taking no click.
    window->setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
    window->setProperty("_q_showWithoutActivating", true);
    window->setOpacity(0);
    std::optional<taskbar::Spot> spot = taskbar::locate(false);
    if (!spot) { // no taskbar here: one along the bottom of the main screen
        const QRect screen = QGuiApplication::primaryScreen()->geometry();
        const qreal ratio = QGuiApplication::primaryScreen()->devicePixelRatio();
        const QPoint corner = screen.topLeft();
        const LONG right = corner.x() + qRound(screen.width() * ratio);
        const LONG bottom = corner.y() + qRound(screen.height() * ratio);
        spot = taskbar::Spot {RECT {corner.x(), bottom - qRound(48 * ratio), right, bottom}, taskbar::Edge::Bottom,
            POINT {(corner.x() + right) / 2, bottom - qRound(24 * ratio)}};
    }
    placement.attachTaskbar(*spot);
    window->show();
    launcher.handleShown(true); // not this PC's apps read in place of the ones above, nor Windows' record of the ones started
    settle(window);

    const auto key = [&](int code, Qt::KeyboardModifiers modifiers = {}) {
        QKeyEvent event(QEvent::KeyPress, code, modifiers);
        QCoreApplication::sendEvent(window, &event);
        settle(window, 2);
    };
    const auto mouse = [&](QQuickItem* item, Qt::MouseButton button) {
        if (!item)
            return;
        const QPointF at = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
        QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), button, button, {});
        QCoreApplication::sendEvent(window, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), button, {}, {});
        QCoreApplication::sendEvent(window, &release);
        settle(window, 2);
    };
    const auto named = [&](const QString& name) { return visualNamed(window->contentItem(), name); };
    const auto shown = [&] {
        QStringList names;
        for (const QVariant& app : launcher.frequentApps())
            names.append(app.toMap().value(u"name"_s).toString());
        return names;
    };
    const auto names = [&](std::initializer_list<int> order) {
        QStringList out;
        for (const int i : order)
            out.append(list[static_cast<std::size_t>(i)].name);
        return out;
    };
    const auto home = [&] { return window->property("showHome").toBool(); };
    const auto homeIndex = [&] { return window->property("homeIndex").toInt(); };
    const auto heading = [&] {
        QQuickItem* text = named(u"homeAppsHeading"_s);
        return text && text->isVisible() ? text->property("text").toString() : QString();
    };
    // The row's menu: its entries' words (— for a line), and the entry of an action.
    const auto menu = [&]() -> QQuickWindow* { return qobject_cast<QQuickWindow*>(window->property("contextMenu").value<QObject*>()); };
    const auto menuOpen = [&] { return window->property("menuOpen").toBool(); };
    // An entry as its action's number, ✓ before the one that is on (the words are the language's).
    QStringList texts; // of the menu read last, to say
    const auto on = [](Launcher::HomeAction action) { return u"✓"_s + QString::number(action); };
    const auto entry = [](Launcher::HomeAction action) { return QString::number(action); };
    const auto entries = [&] {
        QStringList words;
        texts.clear();
        if (QQuickWindow* m = menu(); m && menuOpen()) {
            for (const QVariant& entry : m->property("entries").toList()) {
                const QVariantMap e = entry.toMap();
                words.append(e.value(u"separator"_s).toBool() ? u"—"_s
                        : (e.value(u"checked"_s).toBool() ? u"✓"_s : QString()) + QString::number(e.value(u"action"_s).toInt()));
                texts.append(e.value(u"text"_s).toString());
            }
        }
        return words;
    };
    const auto entryOf = [&](Launcher::HomeAction action) {
        const QVariantList all = menu() ? menu()->property("entries").toList() : QVariantList();
        for (qsizetype i = 0; i < all.size(); ++i) {
            const QVariantMap e = all[i].toMap();
            if (!e.value(u"separator"_s).toBool() && e.value(u"action"_s).toInt() == action)
                return static_cast<int>(i);
        }
        return -1;
    };
    const auto choose = [&](Launcher::HomeAction action) {
        const int at = entryOf(action);
        if (!menuOpen() || at < 0)
            return false;
        QMetaObject::invokeMethod(menu(), "activate", Q_ARG(QVariant, at));
        settle(window, 3);
        return true;
    };
    QStringList kept; // what the settings would be handed
    QObject::connect(&launcher, &Launcher::homeAppsChanged, window, [&] { kept.append(QString::number(launcher.homeApps())); });
    int settingsAsked = 0;
    QObject::connect(&launcher, &Launcher::homeAppsSettingsRequested, window, [&] { ++settingsAsked; });

    QQuickItem* field = named(u"searchField"_s);
    QQuickItem* more = named(u"homeAppsMore"_s);
    check(field && more, u"the production field and the row's ⋯"_s);
    if (!field || !more)
        return false;
    field->forceActiveFocus();
    QMetaObject::invokeMethod(window, "prewarmMenus"); // the menu's window made, unseen: to stay so when it opens
    settle(window, 2);
    if (QQuickWindow* m = menu())
        m->setOpacity(0);

    // As it comes: the six opened most, in that order, under 常用应用.
    say(u"window %1x%2 at the taskbar %3, opacity %4; row: %5"_s.arg(window->width()).arg(window->height())
            .arg(placement.atTaskbar()).arg(window->opacity()).arg(shown().join(u", "_s)));
    check(placement.atTaskbar() && home(), u"the box on the taskbar does not show the row"_s);
    const QString frequentHeading = heading(); // 常用应用
    check(launcher.homeApps() == Launcher::FrequentHome && !frequentHeading.isEmpty(), u"the row has no heading"_s);
    check(shown() == names({0, 1, 2, 3, 4, 5}), u"the row is not the six apps opened most: %1"_s.arg(shown().join(u", "_s)));
    QQuickItem* first = named(u"homeApp-0"_s);
    QQuickItem* last = named(u"homeApp-5"_s);
    check(first && last && !named(u"homeApp-6"_s), u"six tiles"_s);
    if (!first || !last)
        return false;
    {
        // The ⋯ on the heading's line, its right edge 12 off the window's, clear of the tiles.
        const QRectF button = more->mapRectToScene(QRectF(0, 0, more->width(), more->height()));
        const QRectF tile = last->mapRectToScene(QRectF(0, 0, last->width(), last->height()));
        const QQuickItem* line = more->parentItem();
        const QRectF lineBox = line->mapRectToScene(QRectF(0, 0, line->width(), line->height()));
        say(u"⋯ at %1,%2 %3x%4; heading line %5..%6; tiles from %7; window %8 wide"_s.arg(button.x()).arg(button.y()).arg(button.width())
                .arg(button.height()).arg(lineBox.top()).arg(lineBox.bottom()).arg(tile.top()).arg(window->width()));
        check(qAbs(button.right() - (window->width() - 12)) < 0.01 && qAbs(button.center().y() - lineBox.center().y()) <= 0.5
                && button.bottom() <= tile.top() + 0.01 && tile.right() <= window->width(),
            u"the ⋯ is not on the heading's line at the right, clear of the tiles"_s);
    }
    check(saveGrab(window, output.filePath(u"home-frequent.png"_s)), u"render the row"_s);

    // ↑ from the first row goes to the row, → along it; the Menu key there is the app's menu.
    key(Qt::Key_Up);
    key(Qt::Key_Right);
    check(homeIndex() == 1, u"↑ then → is not the second app (%1)"_s.arg(homeIndex()));
    key(Qt::Key_O, Qt::ControlModifier); // the menu's own key
    check(menuOpen() && entries().size() == 9, u"Ctrl+O on an app did not open its menu"_s);
    key(Qt::Key_Escape);
    check(!menuOpen() && homeIndex() == 1, u"Esc did not close the menu and leave the keyboard on the app"_s);
    emit launcher.contextMenuKeyPressed(false); // the Menu key, as App hands it on
    settle(window, 2);
    check(entries() == QStringList({entry(Launcher::HomeOpen), entry(Launcher::HomeHide), entry(Launcher::HomeHotkey), u"—"_s, on(Launcher::HomeShowFrequent),
                         entry(Launcher::HomeShowFavorites), entry(Launcher::HomeShowNone), u"—"_s, entry(Launcher::HomeSettings)}),
        u"the Menu key on an app did not open its menu: %1"_s.arg(entries().join(u' ')));
    say(u"menu of an app: %1"_s.arg(texts.join(u" | "_s)));
    if (QQuickWindow* m = menu(); m && menuOpen()) {
        say(u"menu window %1x%2, opacity %3"_s.arg(m->width()).arg(m->height()).arg(m->opacity()));
        check(saveGrab(m, output.filePath(u"home-menu-app.png"_s)), u"render the app's menu"_s);
    }
    check(saveGrab(window, output.filePath(u"home-keyboard.png"_s)), u"render the keyboard on the row"_s);
    // ↓ to 不在常用应用里显示, and Enter only if that is where it is: never on 打开.
    key(Qt::Key_Down);
    const int highlighted = menu() ? menu()->property("highlighted").toInt() : -1;
    check(highlighted == entryOf(Launcher::HomeHide) && highlighted > 0, u"↓ in the menu is not on 不在常用应用里显示 (%1)"_s.arg(highlighted));
    if (highlighted == entryOf(Launcher::HomeHide) && highlighted > 0)
        key(Qt::Key_Return);
    else
        key(Qt::Key_Escape);
    check(!menuOpen(), u"the menu stayed open"_s);
    check(launcher.homeAppsHidden() == QStringList {list[1].launchPath()}, u"the second app was not taken out of the row"_s);
    check(shown() == names({0, 2, 3, 4, 5, 6}), u"the next app did not move up: %1"_s.arg(shown().join(u", "_s)));
    check(launcher.statusText().contains(list[1].name) && homeIndex() == 1, u"taking it out is not said, or the keyboard left the row (%1, %2)"_s
            .arg(launcher.statusText()).arg(homeIndex()));
    say(u"said: %1"_s.arg(launcher.statusText()));
    check(saveGrab(window, output.filePath(u"home-hidden-one.png"_s)), u"render the row without it"_s);
    key(Qt::Key_Down);
    check(homeIndex() == -1, u"↓ did not leave the row"_s);

    // A right click on an app: the same menu, for that one; Esc closes it. On
    // the heading's line, and from the ⋯: the row's alone.
    first = named(u"homeApp-0"_s);
    mouse(first, Qt::RightButton);
    check(entries().value(0) == entry(Launcher::HomeOpen) && entries().size() == 9 && window->property("homeMenuIndex").toInt() == 0,
        u"a right click on an app is not its menu: %1"_s.arg(entries().join(u' ')));
    // 设置全局快捷键 there (GitHub #678): recorded under the app, kept with it.
    check(choose(Launcher::HomeHotkey), u"设置全局快捷键 could not be chosen"_s);
    QQuickItem* hotkeyBox = named(u"rowHotkeyBox"_s);
    check(hotkeyBox && hotkeyBox->isVisible() && launcher.recordingHotkey()
            && hotkeyBox->y() + hotkeyBox->height() <= window->height(),
        u"the box does not record under the app"_s);
    check(saveGrab(window, output.filePath(u"home-hotkey.png"_s)), u"render the box under the app"_s);
    const QString hotkeyFor = launcher.frequentApps().value(0).toMap().value(u"name"_s).toString();
    key(Qt::Key_F9, Qt::ControlModifier);
    const auto withKeys = std::ranges::find(favorites.items(), hotkeyFor, &Favorite::name);
    check(hotkeyBox && !hotkeyBox->isVisible() && withKeys != favorites.items().end() && withKeys->hotkey == u"Ctrl+F9",
        u"the app's keys are not kept (%1)"_s.arg(launcher.statusText()));
    if (withKeys != favorites.items().end())
        favorites.remove(withKeys->path); // the rest of the check counts the favorites
    settle(window);
    mouse(named(u"homeApp-0"_s), Qt::RightButton);
    key(Qt::Key_Escape);
    check(!menuOpen(), u"Esc did not close the menu"_s);
    mouse(more->parentItem(), Qt::RightButton);
    check(entries() == QStringList({on(Launcher::HomeShowFrequent), entry(Launcher::HomeShowFavorites), entry(Launcher::HomeShowNone), u"—"_s,
                         entry(Launcher::HomeSettings)}),
        u"a right click on the heading's line is not the row's menu: %1"_s.arg(entries().join(u' ')));
    key(Qt::Key_Escape);
    mouse(more, Qt::LeftButton);
    check(entries().size() == 5 && window->property("homeMenuIndex").toInt() == -1, u"the ⋯ did not open the row's menu"_s);
    if (QQuickWindow* m = menu(); m && menuOpen())
        check(saveGrab(m, output.filePath(u"home-menu-row.png"_s)), u"render the row's menu"_s);

    // 显示收藏的应用, and none yet: the row stays, with how one gets there; the keyboard has nowhere to go in it.
    check(choose(Launcher::HomeShowFavorites), u"显示收藏的应用 could not be chosen"_s);
    check(launcher.homeApps() == Launcher::FavoriteHome && shown().isEmpty() && home() && !heading().isEmpty() && heading() != frequentHeading,
        u"the favorite apps, none yet: the row is gone or not headed so (%1)"_s.arg(heading()));
    QQuickItem* empty = named(u"homeAppsEmpty"_s);
    check(empty && empty->isVisible() && !empty->property("truncated").toBool(), u"the line on how to get one is not there, or cut"_s);
    key(Qt::Key_Up);
    check(homeIndex() == -1, u"↑ went to a row with no app"_s);
    check(saveGrab(window, output.filePath(u"home-favorites-empty.png"_s)), u"render the favorite apps, none"_s);

    // Three favorites, in the favorites' order; the one taken out of the ones opened most is among them all the same.
    for (const int i : {6, 1, 3}) {
        Favorite favorite;
        favorite.kind = Favorite::Kind::App;
        favorite.path = list[static_cast<std::size_t>(i)].launchPath();
        favorite.name = list[static_cast<std::size_t>(i)].name;
        favorites.add(favorite);
    }
    settle(window, 3);
    check(shown() == names({6, 1, 3}) && empty && !empty->isVisible(),
        u"the row is not the favorite apps in their order: %1"_s.arg(shown().join(u", "_s)));
    check(saveGrab(window, output.filePath(u"home-favorites.png"_s)), u"render the favorite apps"_s);
    mouse(named(u"homeApp-1"_s), Qt::RightButton);
    check(entries().value(1) == entry(Launcher::HomeUnfavorite) && entries().value(5) == on(Launcher::HomeShowFavorites),
        u"a favorite app's menu: %1"_s.arg(entries().join(u' ')));
    check(choose(Launcher::HomeUnfavorite), u"从收藏夹移除 could not be chosen"_s);
    check(shown() == names({6, 3}) && favorites.items().size() == 2, u"the app unfavorited is still in the row: %1"_s.arg(shown().join(u", "_s)));
    launcher.setRecordHistory(false); // the user's own choice: kept without the history
    settle(window, 2);
    check(shown() == names({6, 3}), u"the favorite apps went with the history"_s);
    launcher.setRecordHistory(true);

    // Words typed: no row; gone again, it is back.
    launcher.setQuery(u"zz"_s);
    settle(window, 3);
    check(!home(), u"the row stayed over what was typed"_s);
    launcher.setQuery({});
    settle(window, 3);
    check(home(), u"the row did not come back"_s);

    // 设置… asks for the settings' row; 不显示这一行: gone, and said where it comes back.
    mouse(more, Qt::LeftButton);
    check(choose(Launcher::HomeSettings) && settingsAsked == 1, u"设置… did not ask for the settings"_s);
    mouse(more, Qt::LeftButton);
    const QString saidBefore = launcher.statusText();
    check(choose(Launcher::HomeShowNone), u"不显示这一行 could not be chosen"_s);
    check(launcher.homeApps() == Launcher::NoHome && !home() && shown().isEmpty() && launcher.statusText() != saidBefore
            && !launcher.statusText().isEmpty(),
        u"不显示这一行 left the row, or does not say where it comes back (%1)"_s.arg(launcher.statusText()));
    say(u"said: %1"_s.arg(launcher.statusText()));
    check(saveGrab(window, output.filePath(u"home-none.png"_s)), u"render no row"_s);

    // Back from the settings: the ones opened most, still without the one taken out; restored, all six as at first.
    launcher.setHomeApps(Launcher::FrequentHome);
    settle(window, 3);
    check(home() && shown() == names({0, 2, 3, 4, 5, 6}), u"back to the ones opened most: %1"_s.arg(shown().join(u", "_s)));
    launcher.setHomeAppsHidden({});
    settle(window, 3);
    check(shown() == names({0, 1, 2, 3, 4, 5}), u"restored, the app is not back: %1"_s.arg(shown().join(u", "_s)));
    check(kept == QStringList({u"1"_s, u"2"_s, u"0"_s}), u"the choices were not handed on for the settings: %1"_s.arg(kept.join(u' ')));
    say(u"window opacity at the end %1"_s.arg(window->opacity()));

    QElapsedTimer settling;
    settling.start();
    while (launcher.searching() && settling.elapsed() < 2000)
        pump(10);
    window->hide();
    launcher.setSwitches(nullptr, {});
    return ok;
}

// The tip of the footer's order chips (GitHub #576). A click on a chip takes
// it down, and it stays down while the pointer rests there; it does not ride
// with a footer that moves as the list above it comes or goes; and with no
// rows, the footer right under the search box, it is shown under the window,
// not over the box. Real Main.qml and Launcher over a made-up index.
bool checkFooterTip(QQmlEngine* qmlEngine, const QDir& output, int width)
{
    bool ok = true;
    const auto check = [&](bool condition, const QString& reason) {
        ok = condition && ok;
        if (!condition)
            qWarning().noquote() << "footer tip:" << reason;
    };
    QTemporaryDir temporary;
    IndexService index(temporary.path(), IndexService::Options {});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    {
        const auto files = index.index();
        const auto lock = files->writeLock();
        const auto root = files->addRoot(QDir::toNativeSeparators(temporary.path()).toStdString());
        for (int i = 1; i <= 12; ++i) {
            const QString name = u"编号_%1"_s.arg(i, 2, 10, QLatin1Char('0'));
            check(QDir(temporary.path()).mkdir(name), u"could not create isolated folder"_s);
            files->add(root, name.toStdString(), EntryFlag::Directory);
        }
    }
    ClipStore store(temporary.filePath(u"clipboard"_s));
    check(store.open(QDateTime::currentMSecsSinceEpoch()), u"could not open isolated history"_s);
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qmlEngine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << component.errorString(); return false; }
    window->create();
    window->resize(width, 620);
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);
    launcher.setScope(Launcher::All);
    const auto query = [&](const QString& text) {
        launcher.setQuery(text);
        QElapsedTimer timer;
        timer.start();
        while (launcher.searching() && timer.elapsed() < 3000)
            pump(10);
        check(!launcher.searching(), u"the search did not settle"_s);
    };
    query(u"编号"_s);
    settle(window);
    auto* footer = visualNamed(window->contentItem(), u"launcherFooter"_s);
    auto* order = footer ? visualNamed(footer, u"footerOrder"_s) : nullptr;
    auto* tip = footer ? footer->findChild<QObject*>(u"footerTip"_s) : nullptr;
    if (!footer || !order || !tip) {
        check(false, u"the footer, its chips or their tip is missing"_s);
        return false;
    }
    const auto shown = [&] { return tip->property("shown").toBool(); };
    const auto detached = [&] { return tip->property("detached").toBool(); };
    const auto footerTop = [&] { return footer->mapToScene({0, 0}).y(); };
    const qreal boxEnd = footer->property("tipTop").toReal();
    const auto moveTo = [&](QPointF at) {
        QMouseEvent move(QEvent::MouseMove, at, window->mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &move);
    };
    // Over the chip a `share` of the way along the chips.
    const auto chip = [&](qreal share) { return order->mapToScene({order->width() * share, order->height() / 2}); };
    const auto away = [&] {
        moveTo(QPointF(window->width() - 4, 4));
        pump(400); // past the tip's linger and fade
    };
    const auto click = [&](QPointF at) {
        QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
        QCoreApplication::sendEvent(window, &press);
        QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
        QCoreApplication::sendEvent(window, &release);
    };

    // Rows above the footer: the tip in the window, over the chips.
    check(boxEnd > 20 && footerTop() > boxEnd + 100, u"rows: the list is not between the box and the footer"_s);
    moveTo(chip(0.45));
    pump(600);
    settle(window, 1);
    {
        auto* bubble = tip->property("bubble").value<QQuickItem*>();
        const qreal top = tip->property("bubbleY").toReal();
        check(shown() && !detached() && bubble, u"rows: resting on the chips brings no tip in the window"_s);
        check(bubble && top >= boxEnd && top + bubble->height() <= footerTop() + order->y(),
            u"rows: the tip is not between the search box and the chips"_s);
        check(saveGrab(window, output.filePath(u"footer-tip-rows.png"_s)), u"rows: the window did not render"_s);
    }
    click(chip(0.45)); // 最新
    pump(40);
    check(launcher.sort() == Launcher::NewestFirst, u"rows: the click did not choose the second chip"_s);
    check(!shown(), u"rows: the tip stayed up after the click"_s);
    pump(800);
    check(!shown(), u"rows: the tip came back while the pointer rested on the chip clicked"_s);
    away();
    moveTo(chip(0.45));
    pump(600);
    check(shown(), u"rows: the tip did not come back when the pointer came to the chips anew"_s);
    away();
    check(!shown(), u"rows: the tip stayed after the pointer left"_s);
    launcher.setSort(Launcher::BestMatch);

    // Nothing typed and nothing opened yet: the footer right under the box.
    query({});
    settle(window);
    pump(300);
    check(footer->isVisible() && order->isVisible(), u"start: no footer or no chips with nothing typed"_s);
    const qreal gap = footerTop() - boxEnd;
    check(gap >= 0 && gap < 30, u"start: the footer is not right under the search box (%1 px)"_s.arg(gap));
    moveTo(chip(0.75)); // 最近修改
    pump(600);
    settle(window, 1);
    auto* popup = tip->findChild<QQuickWindow*>(u"hoverTipWindow"_s);
    check(shown() && detached() && popup && popup->isVisible(), u"start: the tip is not in a window of its own"_s);
    if (popup) {
        check(popup->y() >= window->y() + window->height(), u"start: the tip's window lies over the launcher (y %1, launcher ends at %2)"_s
            .arg(popup->y()).arg(window->y() + window->height()));
        check(popup->y() - (window->y() + window->height()) <= 8, u"start: the tip's window is far from the launcher"_s);
        check(popup->flags().testFlag(Qt::WindowDoesNotAcceptFocus) && popup->flags().testFlag(Qt::WindowTransparentForInput),
            u"start: the tip's window takes the focus or the mouse"_s);
        check(saveGrab(popup, output.filePath(u"footer-tip-start.png"_s)), u"start: the tip did not render"_s);
    }
    check(saveGrab(window, output.filePath(u"footer-tip-start-window.png"_s)), u"start: the window did not render"_s);
    click(chip(0.75));
    pump(40);
    check(launcher.startList() == Launcher::RecentlyModified, u"start: the click did not choose 最近修改"_s);
    check(!shown(), u"start: the tip stayed up after the click"_s);
    pump(800);
    check(!shown(), u"start: the tip came back while the pointer rested on the chip clicked"_s);
    check(!popup || !popup->isVisible(), u"start: the tip's window stayed after the click"_s);

    // The tip up, and rows come (typed, or a start list that has some): the
    // footer goes down from under the pointer, and the tip does not go with it.
    away();
    moveTo(chip(0.75));
    pump(600);
    check(shown(), u"moved: no tip to begin with"_s);
    const qreal before = footerTop();
    launcher.setQuery(u"编号"_s);
    bool rode = false;
    QElapsedTimer watching;
    watching.start();
    while (watching.elapsed() < 1500) {
        settle(window, 1);
        if (footerTop() > before + 40 && shown())
            rode = true;
        pump(16);
    }
    check(footerTop() > before + 100, u"moved: the rows did not push the footer down"_s);
    check(!rode && !shown(), u"moved: the tip went along with the footer, away from the pointer"_s);
    check(tip->property("target").value<QObject*>() == nullptr, u"moved: the chips still count as pointed at"_s);
    check(saveGrab(window, output.filePath(u"footer-tip-moved.png"_s)), u"moved: the window did not render"_s);
    say(u"footer tip: down at a click, not riding with the footer, under the window when the footer is right under the box"_s);
    return ok;
}

// The footer while a plugin that joins ordinary searches is slow to answer
// (图片文字搜索 does: a content provider): its wait shows on the divider; the
// footer's words and key hints stay as they were. A "正在等 图片文字搜索…"
// there pushed Ctrl+Enter's hint out and back with each key typed. Real
// Main.qml, Launcher and plugin host, with a resident PowerShell plugin that
// answers 1.5 s late; nothing of the user's is touched.
bool checkFooterStatus(QQmlEngine* qmlEngine, const QDir& output, int width)
{
    bool ok = true;
    QStringList failures;
    const auto check = [&](bool condition, const QString& reason) {
        ok = condition && ok;
        if (!condition) {
            failures.append(reason);
            qWarning().noquote() << "footer status:" << reason;
        }
    };
    QTemporaryDir temporary;
    const QString pluginFolder = temporary.filePath(u"plugins/test.slow"_s);
    QDir().mkpath(pluginFolder);
    {
        // Named as the one seen: the width of its name is what pushed the hints.
        QFile manifest(QDir(pluginFolder).filePath(u"plugin.json"_s));
        check(manifest.open(QIODevice::WriteOnly), u"could not write the fixture plugin"_s);
        manifest.write(R"({"manifest":1,"id":"test.slow","name":{"zh":"图片文字搜索","en":"Image text search"},"version":"1.0.0",
            "runtime":{"mode":"resident","program":"powershell","script":"main.ps1","timeoutMs":10000},
            "commands":[{"id":"find","keyword":"slowfind","title":"Slow","triggers":[{"regex":".+"}]}]})");
        QFile script(QDir(pluginFolder).filePath(u"main.ps1"_s));
        check(script.open(QIODevice::WriteOnly), u"could not write the fixture script"_s);
        script.write(R"([Console]::OutputEncoding = [Text.Encoding]::UTF8
[Console]::InputEncoding = [Text.Encoding]::UTF8
$in = [Console]::In
$out = [Console]::Out
function Send($m) { $m.jsonrpc = '2.0'; $out.WriteLine(($m | ConvertTo-Json -Compress -Depth 8)); $out.Flush() }
while ($null -ne ($line = $in.ReadLine())) {
    if ($line.Trim() -eq '') { continue }
    try { $m = $line | ConvertFrom-Json } catch { continue }
    switch ($m.method) {
        'initialize' { Send @{ id = $m.id; result = @{ protocolVersion = '1'; name = 'test.slow' } } }
        'query' { Start-Sleep -Milliseconds 1500; Send @{ id = $m.id; result = @{ items = @() } } }
        'shutdown' { Send @{ id = $m.id; result = @{} }; exit 0 }
        default { if ($null -ne $m.id) { Send @{ id = $m.id; result = @{} } } }
    }
}
)");
    }
    IndexService index(temporary.path(), IndexService::Options {});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    {
        const auto files = index.index();
        const auto lock = files->writeLock();
        const auto root = files->addRoot(QDir::toNativeSeparators(temporary.path()).toStdString());
        for (int i = 1; i <= 12; ++i) {
            const QString name = u"编号_%1"_s.arg(i, 2, 10, QLatin1Char('0'));
            check(QDir(temporary.path()).mkdir(name), u"could not create isolated folder"_s);
            files->add(root, name.toStdString(), EntryFlag::Directory);
        }
    }
    QStringList hostLog; // before the host: it logs as it stops
    plugin::Host host({.userPluginDir = temporary.filePath(u"plugins"_s),
        .runnerExe = QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + u"/WinShunPluginHost.exe"_s)});
    QObject::connect(&host, &plugin::Host::logged, &host, [&](const QString& line) { hostLog.append(line); });
    host.catalog().scan();
    host.setEnabled(u"test.slow"_s, true);
    launcher.setPluginHost(&host);
    const auto detach = qScopeGuard([&] { launcher.setPluginHost(nullptr); });
    ClipStore store(temporary.filePath(u"clipboard"_s));
    check(store.open(QDateTime::currentMSecsSinceEpoch()), u"could not open isolated history"_s);
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qmlEngine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << component.errorString(); return false; }
    window->create();
    window->resize(width, 620);
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);
    launcher.setScope(Launcher::All);
    auto* status = visualNamed(window->contentItem(), u"footerStatus"_s);
    auto* hints = visualNamed(window->contentItem(), u"footerKeyHints"_s);
    if (!status || !hints) {
        check(false, u"footer status or key hints missing"_s);
        return false;
    }

    // Typed as a person types, then left until the plugin has answered:
    // every 20 ms what the footer says, how many hints gave way, and whether
    // the divider shows the wait.
    QJsonArray rounds;
    QString grabbed;
    const auto type = [&](const QString& name, const QStringList& keys) {
        QSet<QString> said;
        int mostGiven = 0, givenChanges = 0, lastGiven = hints->property("given").toInt();
        bool busyWhileWaiting = false, waited = false;
        const auto sample = [&] {
            if (const QString text = status->property("text").toString(); !text.isEmpty())
                said.insert(text);
            const int given = hints->property("given").toInt();
            mostGiven = std::max(mostGiven, given);
            givenChanges += given != lastGiven;
            lastGiven = given;
        };
        for (const QString& text : keys) {
            launcher.setQuery(text);
            QElapsedTimer between;
            between.start();
            while (between.elapsed() < 180) {
                pump(20);
                sample();
            }
        }
        QElapsedTimer waiting;
        waiting.start();
        while (launcher.searching() && waiting.elapsed() < 8000) {
            pump(20);
            sample();
            if (waiting.elapsed() > 450) { // past the plugin's 150 ms and the divider's 400 ms
                waited = true;
                busyWhileWaiting = busyWhileWaiting || launcher.busy();
                if (grabbed.isEmpty()) {
                    settle(window, 2);
                    grabbed = u"footer-status-%1.png"_s.arg(name);
                    check(saveGrab(window, output.filePath(grabbed)), u"%1: the window did not render"_s.arg(name));
                }
            }
        }
        check(!launcher.searching(), u"%1: the plugin never answered"_s.arg(name));
        check(waited, u"%1: the plugin answered before it was slow (fixture too fast)"_s.arg(name));
        pump(60);
        sample();
        QStringList saidList(said.begin(), said.end());
        saidList.sort();
        rounds.append(QJsonObject {{u"round"_s, name}, {u"said"_s, QJsonArray::fromStringList(saidList)},
            {u"mostHintsGivenWay"_s, mostGiven}, {u"hintChanges"_s, givenChanges},
            {u"dividerBusyWhileWaiting"_s, busyWhileWaiting}, {u"busyAfter"_s, launcher.busy()}});
        return std::tuple {saidList, givenChanges, busyWhileWaiting};
    };

    // Once first, as in use: the index has listed something and the plugin's
    // process is up (no 正在加载索引… of an index that is not loaded).
    launcher.setQuery(u"编号"_s);
    {
        QElapsedTimer warming;
        warming.start();
        while ((launcher.searching() || launcher.results()->count() == 0) && warming.elapsed() < 15000)
            pump(20);
        check(!launcher.searching() && launcher.results()->count() > 0, u"warming up: the search or the plugin did not settle"_s);
    }
    // Ordinary search (the plugin pushes into 全部): the footer says nothing of the wait.
    {
        // The same kind of row all along: the hints have no reason to change
        // (in a narrow window Ctrl+Enter's may be out from the start).
        const auto [said, changes, busy] = type(u"typing"_s, {u"编号_"_s, u"编号_0"_s, u"编号_01"_s, u"编号_0"_s});
        check(said.isEmpty(), u"typing: the footer spoke of the wait: %1"_s.arg(said.join(u" | "_s)));
        check(changes == 0, u"typing: the key hints gave way and came back %1 time(s)"_s.arg(changes));
        check(busy, u"typing: the divider did not show the plugin being waited for"_s);
        check(!launcher.busy(), u"typing: the divider still showed work once the plugin answered"_s);
    }
    // The plugin's own list (its keyword): the list area says who is being
    // waited for while it is empty; the footer does not.
    {
        QString waitingWords;
        const auto watch = QObject::connect(&launcher, &Launcher::statusChanged, &launcher, [&] {
            if (const QString w = launcher.pluginWaiting(); !w.isEmpty())
                waitingWords = w;
        });
        // (Its rows have other key hints: what they change to is not looked at.)
        const auto [said, changes, busy] = type(u"keyword"_s, {u"slowfind 编号"_s});
        Q_UNUSED(changes);
        QObject::disconnect(watch);
        check(said.isEmpty(), u"keyword: the footer spoke of the wait: %1"_s.arg(said.join(u" | "_s)));
        check(busy, u"keyword: the divider did not show the plugin being waited for"_s);
        check(waitingWords.contains(u"图片文字搜索"_s) || waitingWords.contains(u"Slow"_s),
            u"keyword: the empty list no longer said who is being waited for"_s);
    }
    launcher.setQuery({});
    pump(50);
    window->hide();

    QFile report(output.filePath(u"footer-status.json"_s));
    if (report.open(QIODevice::WriteOnly))
        report.write(QJsonDocument(QJsonObject {{u"passed"_s, ok}, {u"width"_s, width}, {u"rounds"_s, rounds},
            {u"failures"_s, QJsonArray::fromStringList(failures)}, {u"grab"_s, grabbed},
            {u"hostLog"_s, QJsonArray::fromStringList(hostLog)}}).toJson());
    say(ok ? u"footer status: a slow plugin's wait shows on the divider; the footer's words and key hints stay put (width %1)"_s.arg(width)
           : u"footer status: FAILED (%1)"_s.arg(failures.join(u"; "_s)));
    return ok;
}

// #153: exercise the production launcher and search workers over real files,
// with no background indexing, hooks, clipboard capture or user data.
bool checkSearchWorkload(QQmlEngine* qml, const QDir& output)
{
    QTemporaryDir temporary;
    IndexService index(temporary.filePath(u"index"_s), IndexService::Options{});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setContentOptions(true, {u"txt"_s}, ContentSizeLimits{}, false, true);
    ClipStore store(temporary.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) return false;
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qml, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { say(component.errorString()); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);
    // A nested event loop sleeps between events. The static preview's pump()
    // intentionally spins, which would invalidate a CPU measurement here.
    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto waitFor = [&](const auto& ready) {
        QElapsedTimer timer;
        timer.start();
        while (!ready() && timer.elapsed() < 30000) wait(10);
        return ready();
    };
    QJsonObject report;
    bool passed = true;
    const auto check = [&](const QString& name, bool okay) {
        report.insert(name, okay);
        passed = passed && okay;
        if (!okay) say(u"search workload failed: "_s + name);
    };
    const auto files = index.index();
    const EntryId root = files->addRoot(QDir::toNativeSeparators(temporary.path()).toUtf8().toStdString());
    const auto write = [&](const QString& name, const QByteArray& bytes) {
        QFile file(temporary.filePath(name));
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) return kNoEntry;
        const auto lock = files->writeLock();
        return files->add(root, name.toUtf8().toStdString(), 0);
    };
    // Real OOXML parsing work, not a sleeping/fake extractor. None of these
    // documents matches: an automatic scan would have to parse every one.
    const QByteArray xml = "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:body>"
        + QByteArray("<w:p><w:r><w:t>unrelated document text</w:t></w:r></w:p>").repeated(25000)
        + "</w:body></w:document>";
    const auto document = [](const QByteArray& body) {
        mz_zip_archive zip {};
        if (!mz_zip_writer_init_heap(&zip, 0, 0)) return QByteArray();
        const QByteArray types = "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/></Types>";
        const QByteArray rels = "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/></Relationships>";
        bool zipped = mz_zip_writer_add_mem(&zip, "[Content_Types].xml", types.constData(), types.size(), MZ_DEFAULT_LEVEL)
            && mz_zip_writer_add_mem(&zip, "_rels/.rels", rels.constData(), rels.size(), MZ_DEFAULT_LEVEL)
            && mz_zip_writer_add_mem(&zip, "word/document.xml", body.constData(), body.size(), MZ_DEFAULT_LEVEL);
        void* buffer = nullptr;
        size_t length = 0;
        zipped = zipped && mz_zip_writer_finalize_heap_archive(&zip, &buffer, &length);
        const QByteArray result = zipped ? QByteArray(static_cast<const char*>(buffer), static_cast<qsizetype>(length)) : QByteArray();
        mz_free(buffer);
        mz_zip_writer_end(&zip);
        return result;
    };
    const QByteArray docx = document(xml);
    if (docx.isEmpty()) return false;
    for (int i = 0; i < 64; ++i)
        check(u"fixture_%1"_s.arg(i), write(u"document-%1.docx"_s.arg(i), docx) != kNoEntry);
    const QByteArray text("first line\nneedle in the document\n");
    const EntryId cachedText = write(u"indexed.txt"_s, text);
    const EntryId uncachedText = write(u"pending.txt"_s, text);
    const QByteArray matchingDoc = document("<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:body><w:p><w:r><w:t>first line</w:t></w:r></w:p><w:p><w:r><w:t>needle in the document</w:t></w:r></w:p></w:body></w:document>");
    const EntryId cachedDoc = write(u"cached.docx"_s, matchingDoc);
    const EntryId uncachedDoc = write(u"pending-match.docx"_s, matchingDoc);
    const EntryId dirtyDoc = write(u"changed.docx"_s, matchingDoc);
    const EntryId missingText = write(u"missing-cache.docx"_s, docx);
    // Written just now: plain text the indexer has not come to is read by the
    // automatic search all the same (SearchEngine's kFresh*), a document not.
    const EntryId freshText = write(u"fresh-note.txt"_s, text);
    const EntryId freshDoc = write(u"fresh-match.docx"_s, matchingDoc);
    {
        const auto lock = files->writeLock();
        const auto now = static_cast<FileTime>(QDateTime::currentSecsSinceEpoch());
        for (const auto& [id, bytes] : {std::pair {freshText, text.size()}, std::pair {freshDoc, matchingDoc.size()}}) {
            files->setModified(id, now);
            files->setCreated(id, now);
            files->setSize(id, packSize(static_cast<std::uint64_t>(bytes))); // closed: the journal's stat told it
        }
    }
    auto content = std::const_pointer_cast<ContentIndex>(index.contentIndex());
    const auto read = ContentIndexer::readFile(QDir::toNativeSeparators(temporary.filePath(u"indexed.txt"_s)).toStdWString(), 0, {}, nullptr);
    doctext::DocText cached;
    cached.text = text.toStdString();
    const QByteArray packed = ContentIndex::packText(cached);
    check(u"seed_text"_s, content->add(cachedText, read.keys, false, read.stamp, content->changeSequence()));
    check(u"seed_document"_s, content->add(cachedDoc, read.keys, false, read.stamp, content->changeSequence(), packed));
    check(u"seed_missing_cache"_s, content->add(missingText, read.keys, false, read.stamp, content->changeSequence()));
    check(u"seed_changed_document"_s, content->add(dirtyDoc, read.keys, false, read.stamp, content->changeSequence(), packed));
    const EntryId changed[] {dirtyDoc};
    content->markChanged(changed);
    int starts = 0;
    int finishes = 0;
    QObject::connect(&search, &SearchEngine::contentProgress, &launcher,
        [&](quint64, int, int, bool finished) { if (finished) ++finishes; });
    QObject::connect(&search, &SearchEngine::resultsReady, &launcher,
        [&](quint64, const SearchResults&, qint64, qint64) { ++starts; });
    const auto contains = [&](EntryId id) {
        return launcher.results()->indexOf(QString::fromStdWString(files->wpath(id))) >= 0;
    };
    const auto cpuMs = [](HANDLE process) {
        FILETIME created {}, exited {}, kernel {}, user {};
        if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) return 0.0;
        const auto ticks = [](FILETIME time) { return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime; };
        return static_cast<double>(ticks(kernel) + ticks(user)) / 10000.0;
    };
    std::map<DWORD, win32::UniqueHandle> extractors;
    const auto sample = [&] {
        const win32::UniqueHandle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
        PROCESSENTRY32W entry {sizeof(entry)};
        if (snapshot.valid() && Process32FirstW(snapshot.get(), &entry)) {
            do {
                if (entry.th32ParentProcessID == GetCurrentProcessId() && _wcsicmp(entry.szExeFile, L"WinShunExtract.exe") == 0
                    && !extractors.contains(entry.th32ProcessID)) {
                    win32::UniqueHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID));
                    if (process.valid()) extractors.emplace(entry.th32ProcessID, std::move(process));
                }
            } while (Process32NextW(snapshot.get(), &entry));
        }
    };
    QTimer sampler;
    sampler.setInterval(50);
    QObject::connect(&sampler, &QTimer::timeout, &launcher, sample);
    sampler.start();
    const double cpuBefore = cpuMs(GetCurrentProcess());
    QElapsedTimer elapsed;
    elapsed.start();
    launcher.setQuery(u"needle"_s);
    check(u"automatic_finished"_s, waitFor([&] { return finishes > 0; }));
    report.insert(u"automatic_ms"_s, elapsed.elapsed());
    sample();
    sampler.stop();
    report.insert(u"automatic_app_cpu_ms"_s, cpuMs(GetCurrentProcess()) - cpuBefore);
    double extractorCpu = 0;
    for (const auto& [pid, process] : extractors) extractorCpu += cpuMs(process.get());
    report.insert(u"automatic_extractor_cpu_ms"_s, extractorCpu);
    report.insert(u"automatic_extractors"_s, static_cast<int>(extractors.size()));
    check(u"automatic_starts_no_extractors"_s, extractors.empty());
    check(u"automatic_cached_text"_s, contains(cachedText));
    check(u"automatic_cached_document"_s, contains(cachedDoc));
    check(u"automatic_defers_uncached_text"_s, !contains(uncachedText));
    check(u"automatic_defers_uncached_document"_s, !contains(uncachedDoc));
    check(u"automatic_defers_changed_document"_s, !contains(dirtyDoc));
    check(u"automatic_reads_fresh_text"_s, contains(freshText));
    check(u"automatic_defers_fresh_document"_s, !contains(freshDoc));
    QVariantMap deferred;
    int deferredIndex = -1;
    const QVariantList hints = launcher.leftOutHints();
    for (qsizetype i = 0; i < hints.size(); ++i) {
        if (hints[i].toMap().value(u"kind"_s) == u"deferred"_s) {
            deferred = hints[i].toMap();
            deferredIndex = static_cast<int>(i);
        }
    }
    check(u"offers_content_search"_s, !deferred.isEmpty());
    check(u"counts_unindexed_changed_and_missing_cache"_s, deferred.value(u"text"_s).toString().contains(u"69"));
    const int settled = starts;
    const double idleBefore = cpuMs(GetCurrentProcess());
    wait(2000);
    report.insert(u"stationary_app_cpu_ms"_s, cpuMs(GetCurrentProcess()) - idleBefore);
    check(u"stationary_query_not_restarted"_s, starts == settled);
    settle(window);
    check(u"automatic_screenshot"_s, saveGrab(window, output.filePath(u"search-workload-all.png"_s)));
    const int before = finishes;
    check(u"qml_continuation_action"_s, QMetaObject::invokeMethod(window, "takeHint", Q_ARG(QVariant, QVariant(deferredIndex))));
    check(u"explicit_content_scope"_s, launcher.scope() == Launcher::Content);
    check(u"explicit_preserves_query"_s, launcher.query() == u"needle");
    check(u"explicit_finished"_s, !deferred.isEmpty() && waitFor([&] { return finishes > before; }));
    check(u"explicit_reads_uncached_text"_s, contains(uncachedText));
    check(u"explicit_reads_uncached_document"_s, contains(uncachedDoc));
    check(u"explicit_reads_changed_document"_s, contains(dirtyDoc));
    check(u"explicit_reads_fresh_document"_s, contains(freshDoc));
    check(u"explicit_keeps_cached_document"_s, contains(cachedDoc));
    settle(window);
    check(u"explicit_screenshot"_s, saveGrab(window, output.filePath(u"search-workload-content.png"_s)));
    const int beforePanel = finishes;
    launcher.setScope(Launcher::All);
    check(u"panel_automatic_finished"_s, waitFor([&] { return finishes > beforePanel && !launcher.searching(); }));
    launcher.setPanel(true);
    window->resize(760, 500);
    auto* contentAction = window->findChild<QQuickItem*>(u"panelContentSearch"_s);
    check(u"panel_continuation_visible"_s, waitFor([&] {
        return !launcher.searching() && !launcher.stale() && contentAction && contentAction->isVisible();
    }));
    // App normally owns panel sizing. These off-screen windows receive no
    // native expose/resize events: synchronize the viewport before the grab.
    window->resize(760, 500);
    settle(window);
    const auto actionPainted = [&] {
        if (!contentAction) return false;
        const QImage image = window->grabWindow();
        if (image.isNull()) return false;
        const qreal scale = image.width() / qreal(window->width());
        const QRectF bounds = contentAction->mapRectToItem(window->contentItem(), contentAction->boundingRect());
        const QRect pixels = QRectF(bounds.topLeft() * scale, bounds.size() * scale).toAlignedRect().intersected(image.rect());
        if (pixels.isEmpty()) return false;
        const QColor background = image.pixelColor(pixels.topLeft());
        int ink = 0;
        for (int y = pixels.top(); y <= pixels.bottom(); ++y) {
            for (int x = pixels.left(); x <= pixels.right(); ++x) {
                const QColor color = image.pixelColor(x, y);
                if (std::abs(color.red() - background.red()) + std::abs(color.green() - background.green())
                    + std::abs(color.blue() - background.blue()) > 128) ++ink;
            }
        }
        return ink > 20;
    };
    check(u"panel_continuation_painted"_s, actionPainted());
    check(u"panel_screenshot"_s, saveGrab(window, output.filePath(u"search-workload-panel.png"_s)));
    launcher.setGallery(true);
    settle(window);
    check(u"gallery_continuation_visible"_s, contentAction && contentAction->isVisible());
    check(u"gallery_continuation_painted"_s, actionPainted());
    check(u"gallery_screenshot"_s, saveGrab(window, output.filePath(u"search-workload-gallery.png"_s)));
    launcher.setGallery(false);
    const int beforeKey = finishes;
    if (contentAction) {
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QCoreApplication::sendEvent(contentAction, &enter);
    }
    check(u"panel_keyboard_content_scope"_s, launcher.scope() == Launcher::Content);
    check(u"panel_keyboard_content_finished"_s, waitFor([&] { return finishes > beforeKey && !launcher.searching(); }));
    check(u"panel_keyboard_finds_document"_s, contains(uncachedDoc));
    const int beforeShort = finishes;
    launcher.setScope(Launcher::All);
    launcher.setQuery(u"ne"_s); // no usable gram: do not scan every indexed file
    check(u"short_query_finished"_s, waitFor([&] { return finishes > beforeShort && !launcher.searching(); }));
    bool contentRow = false;
    for (int i = 0; i < launcher.results()->count(); ++i)
        contentRow = contentRow || launcher.results()->at(i)->line > 0;
    check(u"short_query_does_not_scan_contents"_s, !contentRow);
    check(u"short_query_offers_explicit_search"_s, !launcher.leftOutHints().isEmpty());
    const int beforeFiles = finishes;
    launcher.setScope(Launcher::Files);
    launcher.setQuery(u"indexed"_s);
    check(u"file_search_finished"_s, waitFor([&] { return !launcher.searching(); }));
    check(u"file_search_keeps_name_results"_s, contains(cachedText));
    check(u"file_search_does_not_start_content_scan"_s, finishes == beforeFiles);
    window->hide();
    report.insert(u"passed"_s, passed);
    QFile result(output.filePath(u"search-workload.json"_s));
    if (!result.open(QIODevice::WriteOnly) || result.write(QJsonDocument(report).toJson()) < 0) return false;
    return passed;
}

// The folder `nativePath` in a test index, made with the folders above it.
EntryId ensureIndexedFolder(FileIndex& files, const QString& nativePath)
{
    const QStringList parts = QDir::toNativeSeparators(nativePath).split(u'\\', Qt::SkipEmptyParts);
    if (parts.isEmpty()) return kNoEntry;
    EntryId cur = kNoEntry;
    const std::string rootName = parts.first().toUtf8().toStdString();
    for (const EntryId r : files.roots()) {
        if (files.name(r) == rootName) {
            cur = r;
            break;
        }
    }
    if (cur == kNoEntry)
        cur = files.addRoot(rootName);
    for (qsizetype i = 1; i < parts.size(); ++i) {
        const std::string seg = parts[i].toUtf8().toStdString();
        EntryId child = files.findChild(cur, seg);
        if (child == kNoEntry)
            child = files.add(cur, seg, EntryFlag::Directory);
        cur = child;
    }
    return cur;
}

// --exclude-folder-menu: production Main.qml/Panel.qml/Launcher: 不再搜索此文件夹
// in a file's and a folder's menu, what it asks of the app, the rows that go
// at once, the note's 撤销 and 改成上一级, and where it is not offered.
bool checkExcludeFolderMenu(QQmlEngine* qml, const QDir& output)
{
    QTemporaryDir temporary;
    if (!temporary.isValid()) return false;
    const QString root = QDir::toNativeSeparators(temporary.filePath(u"indexed"_s));
    const QString noisy = root + u"\\noisy"_s;
    const QString build = noisy + u"\\build"_s;
    const QString keep = root + u"\\keep"_s;
    const QString alpha = build + u"\\alpha_report.txt"_s;
    const QString beta = build + u"\\beta_report.txt"_s;
    const QString gamma = noisy + u"\\gamma_report.txt"_s;
    const QString delta = keep + u"\\delta_report.txt"_s;
    for (const QString& path : {alpha, beta, gamma, delta}) {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write("fixture\n") < 0) return false;
    }

    IndexService::Options opts;
    opts.content.enabled = false;
    IndexService index(temporary.filePath(u"index"_s), opts);
    {
        const auto files = index.index();
        const auto lock = files->writeLock();
        for (const QString& path : {alpha, beta, gamma, delta})
            files->add(ensureIndexedFolder(*files, QFileInfo(path).absolutePath()), QFileInfo(path).fileName().toUtf8().toStdString(), 0);
    }

    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setContentOptions(false, {u"txt"_s}, ContentSizeLimits{}, false, false);
    launcher.setExcludedFolders({}, {}, false);

    QStringList asked; // "folder|replacing", as the app is asked
    QStringList restored;
    QObject::connect(&launcher, &Launcher::excludeFolderRequested, &launcher,
        [&](const QString& folder, const QString& replacing) { asked.append(folder + u'|' + replacing); });
    QObject::connect(&launcher, &Launcher::restoreFolderRequested, &launcher,
        [&](const QString& folder) { restored.append(folder); });

    ClipStore store(temporary.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) return false;
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qml, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { say(component.errorString()); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);

    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto waitFor = [&](const auto& ready) {
        QElapsedTimer timer;
        timer.start();
        while (!ready() && timer.elapsed() < 15000) wait(10);
        return ready();
    };
    QJsonObject report;
    bool passed = true;
    const auto check = [&](const QString& name, bool okay) {
        report.insert(name, okay);
        passed = passed && okay;
        if (!okay) say(u"exclude folder menu failed: "_s + name);
    };
    const auto findHint = [&](const QString& kind) -> QVariantMap {
        for (const QVariant& h : launcher.leftOutHints()) {
            const QVariantMap m = h.toMap();
            if (m.value(u"kind"_s).toString() == kind) return m;
        }
        return {};
    };
    const auto hasPath = [&](const QString& path) { return launcher.results()->indexOf(path) >= 0; };
    const auto settled = [&] { return !launcher.searching() && !launcher.busy(); };
    // The menu's entry for the row of `path`: empty when it has none.
    const auto entryFor = [&](const QString& path) -> QVariantMap {
        for (const QVariant& item : launcher.menuItems(launcher.results()->indexOf(path))) {
            const QVariantMap entry = item.toMap();
            if (entry.value(u"action"_s).toInt() == Launcher::ExcludeFolder) return entry;
        }
        return {};
    };
    // The four files listed anew (what was typed before is something else, so that it is searched again).
    const auto search4 = [&] {
        launcher.setScope(Launcher::All);
        launcher.setQuery(u"zzz_none"_s);
        waitFor(settled);
        launcher.setQuery(u"report"_s);
        return waitFor([&] { return settled() && launcher.results()->count() == 4; });
    };

    // 1. A file's row says "the folder it is in", a folder's own "this folder".
    check(u"four_rows"_s, search4());
    const QVariantMap fileEntry = entryFor(alpha);
    check(u"file_menu_entry"_s, fileEntry.value(u"text"_s) == Launcher::tr("不再搜索所在文件夹")
        && fileEntry.value(u"glyph"_s) == u"ph:folder-simple-minus"_s);
    launcher.setQuery(u"build"_s);
    check(u"folder_row"_s, waitFor([&] { return settled() && hasPath(build); }));
    check(u"folder_menu_entry"_s, entryFor(build).value(u"text"_s) == Launcher::tr("不再搜索此文件夹"));
    check(u"four_rows_again"_s, search4());
    launcher.results()->setSelection({alpha, beta});
    check(u"none_for_a_selection"_s, entryFor(alpha).isEmpty());
    launcher.results()->setSelection({});

    // The real menu, as it is drawn.
    QMetaObject::invokeMethod(window, "openContextMenu", Q_ARG(QVariant, launcher.results()->indexOf(alpha)), Q_ARG(QVariant, QVariant()));
    settle(window);
    if (auto* menu = qobject_cast<QQuickWindow*>(window->property("contextMenu").value<QObject*>())) {
        check(u"menu_opens"_s, menu->isVisible());
        settle(menu);
        check(u"menu_picture"_s, saveGrab(menu, output.filePath(u"exclude-menu.png"_s)));
        QMetaObject::invokeMethod(window, "closeContextMenu", Q_ARG(QVariant, false));
        settle(window);
    } else {
        check(u"menu_opens"_s, false);
    }

    // 2. One click: the folder goes from the list and the app is asked; the note offers the way back.
    launcher.trigger(launcher.results()->indexOf(alpha), Launcher::ExcludeFolder);
    check(u"app_asked"_s, asked == QStringList {build + u'|'});
    check(u"folder_rows_gone"_s, !hasPath(alpha) && !hasPath(beta) && hasPath(gamma) && hasPath(delta));
    const QVariantMap note = findHint(u"excluded-now"_s);
    check(u"note_undo"_s, note.value(u"action"_s) == Launcher::tr("撤销") && note.value(u"text"_s).toString().contains(u"build"_s));
    check(u"note_wider"_s, note.value(u"kind2"_s) == u"excluded-wider"_s && note.value(u"action2"_s) == Launcher::tr("改成上一级"));
    check(u"footer_says"_s, launcher.statusText().contains(u"build"_s));
    settle(window);
    check(u"note_picture"_s, saveGrab(window, output.filePath(u"exclude-note.png"_s)));

    // 3. A folder up in its place: the app is told which one it takes the place of.
    launcher.searchLeftOut(u"excluded-wider"_s);
    check(u"wider_asked"_s, asked.size() == 2 && asked.last() == noisy + u'|' + build);
    check(u"wider_rows_gone"_s, !hasPath(gamma) && hasPath(delta));
    check(u"wider_note"_s, findHint(u"excluded-now"_s).value(u"text"_s).toString().contains(u"noisy"_s));

    // 4. 撤销 takes that one out again and the note goes.
    launcher.searchLeftOut(u"excluded-now"_s);
    check(u"restored"_s, restored == QStringList {noisy});
    check(u"note_gone"_s, findHint(u"excluded-now"_s).isEmpty()
        && launcher.statusText() == Launcher::tr("已恢复搜索“%1”，几秒后就能搜到").arg(u"noisy"_s));

    // 5. Not offered for what is left out already (a row shown by 这次也显示) - only that folder's.
    launcher.setExcludedFolders({build}, {}, false);
    check(u"four_rows_with_rule"_s, search4());
    check(u"no_entry_inside_excluded"_s, entryFor(alpha).isEmpty() && !entryFor(gamma).isEmpty());
    launcher.setExcludedFolders({}, {}, false);

    // 6. In the panel, where the rows' notes are not listed: the bar at the foot of the list.
    launcher.setPanel(true);
    window->resize(760, 500);
    check(u"panel_rows"_s, search4());
    asked.clear();
    restored.clear();
    launcher.trigger(launcher.results()->indexOf(delta), Launcher::ExcludeFolder);
    check(u"panel_asked"_s, asked == QStringList {keep + u'|'});
    settle(window);
    auto* button = visualNamed(window->contentItem(), u"panelContentSearch"_s);
    check(u"panel_bar"_s, button && button->isVisible() && button->property("text").toString() == Launcher::tr("撤销"));
    check(u"panel_picture"_s, saveGrab(window, output.filePath(u"exclude-note-panel.png"_s)));
    if (button)
        QMetaObject::invokeMethod(button, "clicked");
    check(u"panel_undo"_s, restored == QStringList {keep});
    window->hide();

    QFile result(output.filePath(u"exclude-folder-menu.json"_s));
    if (!result.open(QIODevice::WriteOnly) || result.write(QJsonDocument(report).toJson()) < 0) return false;
    return passed;
}

// --excluded-recovery: production Main.qml/Panel.qml/Launcher/SearchEngine
// covering excluded-folder discovery & one-off walk, everythingCompat hidden
// matches, skipped file reveal / auto-unhide, and typed excluded paths.
bool checkExcludedRecovery(QQmlEngine* qml, const QDir& output)
{
    QTemporaryDir temporary;
    if (!temporary.isValid()) return false;
    const QString excludedRoot = QDir::toNativeSeparators(temporary.filePath(u"excluded_temp"_s));
    const QString otherExcluded = QDir::toNativeSeparators(temporary.filePath(u"excluded_other"_s));
    const QString targetFile = QDir::toNativeSeparators(
        temporary.filePath(u"excluded_temp/claude/f3848bdcdc85cc89/ac8bbb5d/scratchpad/members-agy.png"_s));
    const QString indexedBak = QDir::toNativeSeparators(temporary.filePath(u"indexed/report.bak"_s));
    const QString indexedDoc = QDir::toNativeSeparators(temporary.filePath(u"indexed/notes.txt"_s));
    QDir().mkpath(QFileInfo(targetFile).absolutePath());
    QDir().mkpath(otherExcluded);
    QDir().mkpath(QFileInfo(indexedBak).absolutePath());
    for (const QString& p : {targetFile, indexedBak, indexedDoc}) {
        QFile f(p);
        if (!f.open(QIODevice::WriteOnly) || f.write("fixture\n") < 0) return false;
    }

    const auto ensureFolder = &ensureIndexedFolder;

    IndexService::Options opts;
    opts.content.enabled = false;
    IndexService index(temporary.filePath(u"index"_s), opts);
    {
        const auto files = index.index();
        const auto lock = files->writeLock();
        const EntryId indexedDir = ensureFolder(*files, temporary.filePath(u"indexed"_s));
        files->add(indexedDir, "report.bak", 0);
        files->add(indexedDir, "notes.txt", 0);
    }

    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setContentOptions(false, {u"txt"_s}, ContentSizeLimits{}, false, false);
    launcher.setExcludedFolders({excludedRoot, otherExcluded}, {u"node_modules"_s}, false);
    launcher.setExcludedFiles({u"bak"_s}, {u"~$*"_s});

    int excludedSettingsCalls = 0;
    QObject::connect(&launcher, &Launcher::excludedSettingsRequested, &launcher, [&] { ++excludedSettingsCalls; });

    ClipStore store(temporary.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) return false;
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qml, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { say(component.errorString()); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);

    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto waitFor = [&](const auto& ready) {
        QElapsedTimer timer;
        timer.start();
        while (!ready() && timer.elapsed() < 15000) wait(10);
        return ready();
    };
    const auto findHint = [&](const QString& kind) -> QVariantMap {
        for (const QVariant& h : launcher.leftOutHints()) {
            const QVariantMap m = h.toMap();
            if (m.value(u"kind"_s).toString() == kind) return m;
        }
        return {};
    };
    const auto hasPath = [&](const QString& path) {
        return launcher.results()->indexOf(path) >= 0;
    };

    QJsonObject report;
    bool passed = true;
    const auto check = [&](const QString& name, bool okay) {
        report.insert(name, okay);
        passed = passed && okay;
        if (!okay) say(u"excluded recovery failed: "_s + name);
    };

    // 1. Default mode: searching members-agy.png gives 0 rows + excluded-folders hint #0.
    launcher.setScope(Launcher::All);
    launcher.setQuery(u"members-agy.png"_s);
    check(u"empty_search_settled"_s, waitFor([&] {
        return !launcher.searching() && window->property("showEmptyState").toBool() && !launcher.leftOutHints().isEmpty();
    }));
    const QVariantList emptyHints = launcher.leftOutHints();
    check(u"empty_zero_rows"_s, launcher.results()->count() == 0);
    check(u"excluded_hint_first"_s, !emptyHints.isEmpty() && emptyHints.first().toMap().value(u"kind"_s) == u"excluded-folders"_s);
    check(u"excluded_hint_has_settings"_s, !emptyHints.isEmpty() && emptyHints.first().toMap().value(u"kind2"_s) == u"excluded-settings"_s);
    wait(60);
    check(u"empty_screenshot"_s, saveGrab(window, output.filePath(u"excluded-empty.png"_s)));

    // Clicking settings link opens ExcludedPaths settings.
    launcher.searchLeftOut(u"excluded-settings"_s);
    check(u"settings_link_fires"_s, excludedSettingsCalls == 1);

    // Taking the excluded-folders hint walks disk and finds members-agy.png.
    launcher.searchLeftOut(u"excluded-folders"_s);
    check(u"walk_finds_target"_s, waitFor([&] {
        return !launcher.busy() && hasPath(targetFile);
    }));
    wait(60);
    check(u"found_screenshot"_s, saveGrab(window, output.filePath(u"excluded-found.png"_s)));

    // 2. Typing an excluded folder path directly offers walking that folder + settings.
    launcher.setQuery(excludedRoot + u"\\members-agy.png"_s);
    check(u"typed_excluded_settled"_s, waitFor([&] {
        return !launcher.searching() && !findHint(u"folder:"_s + excludedRoot).isEmpty();
    }));
    const QVariantMap folderHint = findHint(u"folder:"_s + excludedRoot);
    check(u"typed_excluded_hint_settings"_s, folderHint.value(u"kind2"_s) == u"excluded-settings"_s);
    launcher.searchLeftOut(u"folder:"_s + excludedRoot);
    check(u"typed_excluded_walk_finds"_s, waitFor([&] { return !launcher.busy() && hasPath(targetFile); }));

    // 3. Skipped extension: typing report.bak auto-unhides; typing report offers excluded-files reveal.
    launcher.setQuery(u"report.bak"_s);
    check(u"typed_skipped_ext_found"_s, waitFor([&] { return !launcher.searching() && hasPath(indexedBak); }));
    launcher.setQuery(u"report"_s);
    check(u"skipped_files_hint_offered"_s, waitFor([&] {
        return !launcher.searching() && !findHint(u"excluded-files"_s).isEmpty();
    }));
    check(u"skipped_files_hidden_initially"_s, !hasPath(indexedBak));
    launcher.searchLeftOut(u"excluded-files"_s);
    check(u"skipped_files_revealed"_s, waitFor([&] { return !launcher.busy() && hasPath(indexedBak); }));

    // 4. Panel empty state shows recovery hint cleanly.
    launcher.setPanel(true);
    window->resize(760, 500);
    launcher.setQuery(u"members-agy.png"_s);
    check(u"panel_empty_hint"_s, waitFor([&] {
        return !launcher.searching() && launcher.results()->count() == 0 && !findHint(u"excluded-folders"_s).isEmpty();
    }));
    wait(60);
    check(u"panel_screenshot"_s, saveGrab(window, output.filePath(u"excluded-panel-empty.png"_s)));
    // Panel folder filter inside an excluded subtree also offers walking that subtree directly.
    const QString excludedSub = QDir::toNativeSeparators(temporary.filePath(u"excluded_temp/claude"_s));
    launcher.setFolderFilter(excludedSub);
    check(u"panel_excluded_sub_hint"_s, waitFor([&] {
        return !launcher.searching() && !findHint(u"folder:"_s + excludedSub).isEmpty();
    }));
    launcher.searchLeftOut(u"folder:"_s + excludedSub);
    check(u"panel_excluded_sub_walk_finds"_s, waitFor([&] { return !launcher.busy() && hasPath(targetFile); }));
    launcher.setFolderFilter({});
    launcher.setPanel(false);

    // Win顺's own data folder (GitHub #673): never indexed, so asked for it is
    // walked, and the hints say whose folder it is. The plugins in it are
    // indexed: nothing is said under them.
    {
        const QString data = QDir::toNativeSeparators(temporary.filePath(u"own_data"_s));
        const QString ownTarget = data + u"\\clipboard\\shot-673.png"_s;
        QDir().mkpath(data + u"\\clipboard"_s);
        QDir().mkpath(data + u"\\plugins"_s);
        QFile f(ownTarget);
        if (!f.open(QIODevice::WriteOnly) || f.write("fixture\n") < 0) return false;
        f.close();
        const OwnFolders own {.data = Settings::excludedCompareKey(data), .index = {},
            .plugins = Settings::excludedCompareKey(data + u"\\plugins"_s)};
        const auto textOf = [&](const QString& kind) { return findHint(kind).value(u"text"_s).toString(); };
        const QString ownMissing = u"Win顺 自己的数据文件夹没搜"_s;

        // Nothing excluded by the user: the data folder alone, its switch a click away (GitHub #714).
        launcher.setExcludedFolders({}, {}, false, std::nullopt, own);
        launcher.setQuery(u"shot-673.png"_s);
        check(u"own_only_hint"_s, waitFor([&] {
            return !launcher.searching() && textOf(u"excluded-folders"_s) == ownMissing;
        }));
        check(u"own_only_settings"_s, findHint(u"excluded-folders"_s).value(u"kind2"_s).toString() == u"own-data-settings"_s
            && findHint(u"excluded-folders"_s).value(u"action2"_s).toString() == u"搜索范围…"_s);
        wait(60);
        check(u"own_screenshot"_s, saveGrab(window, output.filePath(u"own-folder-empty.png"_s)));
        launcher.searchLeftOut(u"excluded-folders"_s);
        check(u"own_only_walk_finds"_s, waitFor([&] { return !launcher.busy() && hasPath(ownTarget); }));

        // Its path typed.
        const QString ownHint = u"folder:"_s + data;
        launcher.setQuery(data + u"\\shot-673.png"_s);
        check(u"own_typed_hint"_s, waitFor([&] {
            return !launcher.searching() && textOf(ownHint) == u"这是 Win顺 自己的文件夹，未建索引"_s;
        }));
        // The switch that keeps it searched (GitHub #714): a link to it.
        const QString ownSettings = u"own-data-settings"_s;
        check(u"own_typed_settings"_s, findHint(ownHint).value(u"kind2"_s).toString() == ownSettings);
        wait(60);
        check(u"own_typed_screenshot"_s, saveGrab(window, output.filePath(u"own-folder-typed.png"_s)));
        launcher.searchLeftOut(ownHint);
        check(u"own_typed_walk_finds"_s, waitFor([&] { return !launcher.busy() && hasPath(ownTarget); }));
        int ownSettingsCalls = 0;
        const auto ownConnection = QObject::connect(&launcher, &Launcher::ownDataSettingsRequested, &launcher, [&] { ++ownSettingsCalls; });
        check(u"own_typed_settings_stays"_s, waitFor([&] { return !findHint(ownSettings).isEmpty(); }));
        launcher.searchLeftOut(ownSettings);
        check(u"own_settings_asked"_s, ownSettingsCalls == 1);
        QObject::disconnect(ownConnection);

        // Explorer's 用 Win顺 搜索此处 on it: walked at once, nothing to click.
        launcher.setQuery({});
        launcher.noteSearchHere(data);
        launcher.setQuery(data + u"\\ shot-673"_s);
        check(u"own_search_here_walks"_s, waitFor([&] { return !launcher.busy() && hasPath(ownTarget); }));

        // Its plugins are in the index: no walk offered under them.
        launcher.setQuery(data + u"\\plugins\\nothing-here"_s);
        check(u"own_plugins_not_offered"_s, waitFor([&] { return !launcher.searching(); })
            && findHint(u"folder:"_s + data + u"\\plugins"_s).isEmpty());

        // With the user's own exclusions it is one of them, the settings reachable.
        launcher.setQuery({});
        launcher.setExcludedFolders({excludedRoot}, {}, false, std::nullopt, own);
        launcher.setQuery(u"nothing-like-it.673"_s);
        check(u"own_with_others_counted"_s, waitFor([&] {
            return !launcher.searching() && textOf(u"excluded-folders"_s).contains(u" 等 2 个"_s);
        }));
        // Among others: 排除设置… lands on the switch, the list right below it.
        check(u"own_with_others_settings"_s,
            findHint(u"excluded-folders"_s).value(u"kind2"_s).toString() == u"own-data-settings"_s
                && findHint(u"excluded-folders"_s).value(u"action2"_s).toString() == u"排除设置…"_s);

        // Everything's way of showing exclusions: theirs are indexed, this one is not.
        launcher.setQuery({});
        launcher.setExcludedFolders({excludedRoot}, {}, true, std::nullopt, own);
        launcher.setQuery(u"nothing-like-it.673"_s);
        check(u"own_in_compat"_s, waitFor([&] {
            return !launcher.searching() && textOf(u"excluded-folders"_s) == ownMissing;
        }));
        launcher.setQuery({});
        launcher.setExcludedFolders({excludedRoot, otherExcluded}, {u"node_modules"_s}, false);
    }

    // 5. everythingCompat = true: in-memory HiddenFolders count + instant reveal + typed-path auto-unhide.
    const QString fullExcluded = QString::fromStdWString(Settings::excludedCompareKey(excludedRoot));
    {
        IndexService::Options compatOpts;
        compatOpts.content.enabled = false;
        compatOpts.hidden.excludedPaths = {Settings::excludedCompareKey(excludedRoot)};
        index.setOptions(compatOpts);
        const auto files = index.index();
        const auto lock = files->writeLock();
        const EntryId sp = ensureFolder(*files, fullExcluded + u"\\claude\\f3848bdcdc85cc89\\ac8bbb5d\\scratchpad"_s);
        files->add(sp, "members-agy.png", 0);
    }
    const QString fullTarget = QString::fromStdWString(Settings::excludedCompareKey(targetFile));
    launcher.setQuery({});
    launcher.setExcludedFolders({excludedRoot, otherExcluded}, {u"node_modules"_s}, true);
    launcher.setQuery(u"members-agy.png"_s);
    check(u"compat_hidden_hint_offered"_s, waitFor([&] {
        return !launcher.searching() && launcher.results()->count() == 0 && !findHint(u"hidden-folders"_s).isEmpty();
    }));
    launcher.searchLeftOut(u"hidden-folders"_s);
    check(u"compat_hidden_revealed"_s, waitFor([&] { return !launcher.busy() && hasPath(fullTarget); }));
    launcher.setQuery(fullExcluded + u"\\members-agy.png"_s);
    check(u"compat_typed_path_auto_unhides"_s, waitFor([&] { return !launcher.searching() && hasPath(fullTarget); }));

    window->hide();
    report.insert(u"passed"_s, passed);
    QFile result(output.filePath(u"excluded-recovery.json"_s));
    if (!result.open(QIODevice::WriteOnly) || result.write(QJsonDocument(report).toJson()) < 0) return false;
    return passed;
}

// --unindexed-drives: production Main.qml/Launcher/SearchEngine. A file on
// one of the computer's own disks the index does not hold (unchecked in
// 搜索范围, or no chosen folder on it: GitHub #52) was 没有找到 with nothing
// said (feedback 2026-11-30: "身份证" on D:). The empty state now names the
// disk, walks it this once on request, and says how to keep it: 搜索范围…, or
// 加入索引 when only chosen folders are indexed. Not before the index has
// planned its volumes, not under rows found, not for a folder asked for, not
// for a disk excluded whole (its own hint). Nothing of the disk is read but
// the walk taken up, stopped at once.
bool checkUnindexedDrives(QQmlEngine* qml, const QDir& output)
{
    QTemporaryDir temporary;
    if (!temporary.isValid()) return false;
    wchar_t windows[MAX_PATH] {};
    if (GetSystemWindowsDirectoryW(windows, MAX_PATH) < 3) return false;
    const QString disk = QString::fromWCharArray(windows, 2).toUpper(); // "C:": a disk of this computer's own
    const QString driveKind = u"drive:"_s + disk;
    const QString missing = u"unindexed-drive-zq"_s; // in no name
    const QString found = u"unindexed-drive-found.txt"_s;

    IndexService::Options opts;
    opts.content.enabled = false;
    opts.volumeAccess = std::make_shared<ntfs::NoVolumeAccess>();
    opts.selectedDrives = std::vector<std::wstring> {}; // no local disk: none is read
    opts.rescanOnStartup = false;
    IndexService index(temporary.filePath(u"index"_s), opts);

    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setContentOptions(false, {u"txt"_s}, ContentSizeLimits {}, false, false);
    launcher.setExcludedFolders({}, {}, false, QStringList {}); // every disk unchecked
    int scopeSettings = 0;
    QStringList added;
    QObject::connect(&launcher, &Launcher::folderSettingsRequested, &launcher, [&] { ++scopeSettings; });
    QObject::connect(&launcher, &Launcher::folderAddRequested, &launcher, [&](const QString& path) { added.push_back(path); });

    ClipStore store(temporary.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) return false;
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qml, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { say(component.errorString()); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);

    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto waitFor = [&](const auto& ready, int ms = 15000) {
        QElapsedTimer timer;
        timer.start();
        while (!ready() && timer.elapsed() < ms) wait(10);
        return ready();
    };
    const auto findHint = [&](const QString& kind) -> QVariantMap {
        for (const QVariant& h : launcher.leftOutHints()) {
            const QVariantMap m = h.toMap();
            if (m.value(u"kind"_s).toString() == kind) return m;
        }
        return {};
    };
    // A new query each time (the hints taken are the query's), searched to its end.
    int queries = 0;
    const auto searchFor = [&](const QString& text) {
        launcher.setQuery(text);
        return waitFor([&] { return !launcher.searching() && !launcher.stale(); });
    };
    const auto nowhere = [&] { return missing + u'-' + QString::number(++queries); };
    const auto emptyShown = [&] {
        return window->property("showEmptyState").toBool() && launcher.results()->count() == 0;
    };

    QJsonObject report;
    bool passed = true;
    const auto check = [&](const QString& name, bool okay) {
        report.insert(name, okay);
        passed = passed && okay;
        if (!okay) say(u"unindexed drives failed: "_s + name);
    };
    launcher.setScope(Launcher::All);

    // Before the index has planned its volumes (loading, the first build) no
    // disk is in its list, and none is named.
    check(u"unplanned_searched"_s, searchFor(nowhere()) && waitFor(emptyShown));
    wait(800); // the drives' report comes after the names
    check(u"unplanned_no_disk_named"_s, findHint(driveKind).isEmpty());

    index.start();
    check(u"index_ready"_s, waitFor([&] { return index.state() == IndexService::State::Ready; }, 30000));
    {
        const auto files = index.index();
        const auto lock = files->writeLock();
        files->add(files->addRoot("Q:"), found.toStdString(), 0); // on a disk the index holds
    }
    wait(3100); // the drives as looked at a moment ago are kept 3 s

    // 1. Nothing found, every disk unchecked: the disk named, walked on
    // request, kept from 搜索范围.
    check(u"unchecked_searched"_s, searchFor(nowhere()) && waitFor(emptyShown));
    check(u"unchecked_disk_named"_s, waitFor([&] { return !findHint(driveKind).isEmpty(); }, 5000));
    const QVariantMap unchecked = findHint(driveKind);
    report.insert(u"unchecked_hint"_s, QJsonObject::fromVariantMap(unchecked));
    check(u"unchecked_text"_s, unchecked.value(u"text"_s).toString() == u"%1 盘没收录"_s.arg(disk.left(1)));
    check(u"unchecked_walks"_s, unchecked.value(u"action"_s).toString() == u"这次也搜它"_s);
    check(u"unchecked_to_settings"_s, unchecked.value(u"kind2"_s).toString() == u"scope-settings"_s
        && unchecked.value(u"action2"_s).toString() == u"搜索范围…"_s);
    check(u"unchecked_in_empty_state"_s, waitFor([&] {
        const QVariantList shown = window->property("emptyShownHints").toList();
        return std::ranges::any_of(shown, [&](const QVariant& h) { return h.toMap().value(u"kind"_s) == driveKind; });
    }, 3000));
    wait(60);
    check(u"unchecked_screenshot"_s, saveGrab(window, output.filePath(u"unindexed-drive-empty.png"_s)));
    launcher.searchLeftOut(u"scope-settings"_s);
    check(u"unchecked_settings_opened"_s, scopeSettings == 1);

    // 2. Rows found: the disks are not named under them.
    check(u"found_searched"_s, searchFor(u"unindexed-drive-found"_s) && waitFor([&] {
        return launcher.results()->count() > 0;
    }));
    wait(800);
    check(u"found_no_disk_named"_s, findHint(driveKind).isEmpty());

    // 3. A folder typed: only it was asked for (its own hint says it is not indexed).
    const QString typedFolder = QString::fromWCharArray(windows);
    check(u"typed_searched"_s, searchFor(typedFolder + u'\\' + nowhere()) && waitFor(emptyShown));
    check(u"typed_folder_hint"_s, waitFor([&] { return !findHint(u"folder:"_s + typedFolder).isEmpty(); }, 5000));
    check(u"typed_no_disk_named"_s, findHint(driveKind).isEmpty());

    // 4. Only the chosen folders indexed (GitHub #52), none on the disk, the
    // general note closed for good: the disk named all the same, 加入索引
    // takes it whole.
    launcher.setExcludedFolders({}, {}, false, std::nullopt);
    launcher.setChosenFolders(true, {u"Q:\\chosen"_s}, true);
    check(u"folders_searched"_s, searchFor(nowhere()) && waitFor(emptyShown));
    check(u"folders_disk_named"_s, waitFor([&] { return !findHint(driveKind).isEmpty(); }, 5000));
    const QVariantMap chosen = findHint(driveKind);
    report.insert(u"folders_hint"_s, QJsonObject::fromVariantMap(chosen));
    check(u"folders_to_index"_s, chosen.value(u"kind2"_s).toString() == u"addfolder:"_s + disk + u"\\"_s
        && chosen.value(u"action2"_s).toString() == u"加入索引"_s);
    launcher.searchLeftOut(u"addfolder:"_s + disk + u"\\"_s);
    check(u"folders_added_whole"_s, added == QStringList {disk + u"\\"_s});
    const QVariantMap afterAdd = findHint(driveKind);
    check(u"folders_walk_still_offered"_s, !afterAdd.isEmpty() && afterAdd.value(u"kind2"_s).toString().isEmpty());

    // 5. The disk excluded whole (GitHub #17): named, kept from 排除设置.
    launcher.setChosenFolders(false, {}, false);
    launcher.setExcludedFolders({disk + u"\\"_s}, {}, false, std::nullopt);
    check(u"excluded_searched"_s, searchFor(nowhere()) && waitFor(emptyShown));
    check(u"excluded_disk_named"_s, waitFor([&] { return !findHint(driveKind).isEmpty(); }, 5000));
    check(u"excluded_to_settings"_s, findHint(driveKind).value(u"kind2"_s).toString() == u"excluded-settings"_s
        && findHint(driveKind).value(u"action2"_s).toString() == u"排除设置…"_s);

    // 6. Taken up: the disk walked for the query, with how far it is, and stopped.
    launcher.setExcludedFolders({}, {}, false, QStringList {});
    check(u"walk_searched"_s, searchFor(nowhere()) && waitFor(emptyShown));
    check(u"walk_offered"_s, waitFor([&] { return !findHint(driveKind).isEmpty(); }, 5000));
    launcher.searchLeftOut(driveKind);
    const QVariantMap running = findHint(driveKind);
    check(u"walk_running"_s, launcher.busy() && running.value(u"running"_s).toBool()
        && running.value(u"action"_s).toString() == u"停止"_s);
    wait(400);
    check(u"walk_screenshot"_s, saveGrab(window, output.filePath(u"unindexed-drive-walking.png"_s)));
    launcher.stopLeftOut();
    check(u"walk_stopped"_s, waitFor([&] { return !launcher.busy(); }, 5000));

    // 7. Content scope empty search also surfaces unindexed local disks (e.g.
    // D: missing at boot), pointing to 搜索范围… without a name-only walk button.
    launcher.setContentOptions(true, {u"txt"_s}, ContentSizeLimits {}, false, false);
    launcher.setScope(Launcher::Content);
    launcher.setExcludedFolders({}, {}, false, QStringList {});
    check(u"content_searched"_s, searchFor(nowhere()) && waitFor(emptyShown));
    const QString expectedContentDisk = u"%1 盘没收录"_s.arg(disk.left(1));
    const auto findContentDiskHint = [&]() -> QVariantMap {
        for (const QVariant& h : launcher.leftOutHints()) {
            const QVariantMap m = h.toMap();
            if (m.value(u"text"_s).toString() == expectedContentDisk)
                return m;
        }
        return {};
    };
    check(u"content_disk_named"_s, waitFor([&] { return !findContentDiskHint().isEmpty(); }, 5000));
    const QVariantMap contentHint = findContentDiskHint();
    report.insert(u"content_disk_hint"_s, QJsonObject::fromVariantMap(contentHint));
    check(u"content_disk_to_settings"_s, contentHint.value(u"kind"_s).toString() == u"scope-settings"_s
        && contentHint.value(u"action"_s).toString() == u"搜索范围…"_s
        && contentHint.value(u"kind2"_s).toString().isEmpty());
    check(u"content_disk_in_empty_state"_s, waitFor([&] {
        const QVariantList shown = window->property("emptyShownHints").toList();
        return std::ranges::any_of(shown, [&](const QVariant& h) {
            return h.toMap().value(u"text"_s).toString() == expectedContentDisk;
        });
    }, 3000));

    // 8. VolumeNotifier catches silent drive arrivals via DBT_DEVNODES_CHANGED
    // when GetLogicalDrives() changes, and ignores unrelated PnP events.
    {
        DWORD fakeMask = 1u << 2; // C: only
        int changes = 0;
        VolumeNotifier::Callbacks cb;
        cb.volumesChanged = [&] { ++changes; };
        cb.driveMask = [&] { return fakeMask; };
        VolumeNotifier notifier(nullptr, std::move(cb));
        notifier.handle(DBT_DEVNODES_CHANGED, 0);
        check(u"devnodes_unchanged_ignored"_s, changes == 0);
        fakeMask |= (1u << 3); // D: mounts without DBT_DEVTYP_VOLUME
        notifier.handle(DBT_DEVNODES_CHANGED, 0);
        check(u"devnodes_arrival_detected"_s, changes == 1);
        notifier.handle(DBT_DEVNODES_CHANGED, 0);
        check(u"devnodes_repeat_ignored"_s, changes == 1);
    }

    window->hide();
    index.shutdown();
    report.insert(u"passed"_s, passed);
    QFile result(output.filePath(u"unindexed-drives.json"_s));
    if (!result.open(QIODevice::WriteOnly) || result.write(QJsonDocument(report).toJson()) < 0) return false;
    return passed;
}

// --web-favorite: production Main.qml/Launcher/SearchEngine, web pages kept in
// the favorites. An address typed is added from its menu and named by its
// page (a stand-in reader: no network for the titles), a site's row added by
// its name is listed once, its favorite; opening is said in the log only.
bool checkWebFavorite(QQmlEngine* qml, const QDir& output)
{
    qputenv("WINSHUN_WEB_DRYRUN", "1");
    webfavorites::setPageReader([](const QString& url) {
        linkpage::Page page;
        if (url.contains(u"github.com"))
            page.title = u"LingCore 的开源项目：Win顺"_s;
        return page;
    });
    const auto restoreReader = qScopeGuard([] { webfavorites::setPageReader({}); });
    QTemporaryDir temporary;
    if (!temporary.isValid()) return false;
    siteicons::setFolder(temporary.filePath(u"icons"_s)); // the sites' own, fetched as the app fetches them
    IndexService::Options opts;
    opts.content.enabled = false;
    opts.volumeAccess = std::make_shared<ntfs::NoVolumeAccess>();
    opts.selectedDrives = std::vector<std::wstring> {};
    opts.rescanOnStartup = false;
    IndexService index(temporary.filePath(u"index"_s), opts);
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setContentOptions(false, {u"txt"_s}, ContentSizeLimits {}, false, false);
    launcher.setWebShortcuts({{.keyword = u"zh"_s, .name = u"知乎"_s, .url = u"https://www.zhihu.com/"_s}});
    Favorites favorites(temporary.filePath(u"favorites.json"_s));
    favorites.load();
    launcher.setFavorites(&favorites);
    launcher.setStartOptions(5, true);
    launcher.setFavoriteTiles(true);
    ClipStore store(temporary.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) return false;
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qml, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { say(component.errorString()); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);

    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto waitFor = [&](const auto& ready, int ms = 15000) {
        QElapsedTimer timer;
        timer.start();
        while (!ready() && timer.elapsed() < ms) wait(10);
        return ready();
    };
    const auto settled = [&] { wait(30); return waitFor([&] { return !launcher.searching() && !launcher.stale(); }); };
    const auto type = [&](const QString& words) {
        launcher.setQuery(words);
        return settled();
    };
    const auto rows = [&](const auto& matches) {
        QList<int> found;
        for (int i = 0; i < launcher.results()->count(); ++i)
            if (const SearchResult* r = launcher.results()->at(i); r && matches(*r))
                found.append(i);
        return found;
    };
    const auto offers = [&](int row, int action) {
        for (const QVariant& item : launcher.menuItems(row))
            if (item.toMap().value(u"action"_s).toInt() == action && !item.toMap().value(u"text"_s).toString().isEmpty())
                return true;
        return false;
    };
    const auto address = [](const SearchResult& r) { return r.isWeb() && r.keyword.isEmpty(); };
    const auto kept = [](const SearchResult& r) { return r.isCommand(); };

    QJsonObject report;
    bool passed = true;
    const auto check = [&](const QString& name, bool okay) {
        report.insert(name, okay);
        passed = passed && okay;
        if (!okay) say(u"web favorite failed: "_s + name);
    };
    index.start();
    check(u"index_ready"_s, waitFor([&] { return index.state() == IndexService::State::Ready; }, 30000));
    launcher.setScope(Launcher::All);
    showOffScreen(window);
    launcher.handleShown();
    check(u"first_shown"_s, settled());

    // An address typed: its row's menu keeps it.
    check(u"typed"_s, type(u"github.com/LingCore"_s));
    const QList<int> typed = rows(address);
    check(u"address_row"_s, typed.size() == 1 && offers(typed.value(0), Launcher::AddFavorite));
    launcher.trigger(typed.value(0), Launcher::AddFavorite);
    check(u"added"_s, favorites.items().size() == 1 && favorites.items().value(0).opensAddress()
          && favorites.items().value(0).command == u"https://github.com/LingCore"_s);
    check(u"named_by_page"_s, waitFor([&] { return favorites.items().value(0).name == u"LingCore 的开源项目：Win顺"_s; }, 3000));
    check(u"retyped"_s, settled() && type(u""_s) && type(u"github.com/LingCore"_s));
    const QList<int> again = rows(address);
    check(u"row_says_kept"_s, again.size() == 1 && launcher.results()->at(again.value(0))->favorite
          && offers(again.value(0), Launcher::RemoveFavorite) && offers(again.value(0), Launcher::EditFavorite)
          && !offers(again.value(0), Launcher::AddFavorite));
    check(u"screenshot_typed"_s, saveGrab(window, output.filePath(u"web-favorite-typed.png"_s)));

    // Found by its name: its favorite, said to be a web address, opened as one.
    check(u"named"_s, type(u"开源项目"_s));
    const QList<int> mine = rows(kept);
    check(u"favorite_row"_s, mine.size() == 1);
    launcher.setCurrentRow(mine.value(0));
    check(u"enter_opens_site"_s, launcher.keyHints().value(u"enter"_s).toString() == Launcher::tr("打开网站"));
    check(u"menu"_s, offers(mine.value(0), Launcher::Open) && offers(mine.value(0), Launcher::CopyPath)
          && offers(mine.value(0), Launcher::EditFavorite));
    report.insert(u"subtitle"_s, launcher.results()->data(launcher.results()->index(mine.value(0)), ResultModel::FolderRole).toString());
    check(u"screenshot_named"_s, saveGrab(window, output.filePath(u"web-favorite-row.png"_s)));
    // Enter on it: the page asked for (WINSHUN_WEB_DRYRUN: said, not opened) and the box put away.
    int dismissed = 0;
    const auto counting = QObject::connect(&launcher, &Launcher::dismissRequested, [&] { ++dismissed; });
    launcher.trigger(mine.value(0), Launcher::Open);
    QObject::disconnect(counting);
    check(u"enter_dismisses"_s, dismissed == 1);

    // A site of 网页搜索, kept from its row: listed once, its favorite.
    check(u"site"_s, type(u"知乎"_s));
    const auto site = [](const SearchResult& r) { return r.isWeb() && r.keyword == u"zh"_s; };
    check(u"site_row"_s, rows(site).size() == 1 && offers(rows(site).value(0), Launcher::AddFavorite));
    launcher.trigger(rows(site).value(0), Launcher::AddFavorite);
    check(u"site_added"_s, favorites.items().size() == 2 && favorites.items().value(1).name == u"知乎"_s);
    check(u"site_retyped"_s, settled() && type(u""_s) && type(u"知乎"_s));
    check(u"listed_once"_s, rows(site).isEmpty() && rows(kept).size() == 1);
    check(u"keyword_still_the_site"_s, type(u"zh"_s) && rows(site).size() == 1);

    // Nothing typed: both as tiles, with their sites' icons once those arrive.
    check(u"blank"_s, type(u""_s) && waitFor([&] { return launcher.favoriteTiles()->count() == 2; }, 3000));
    wait(8000);
    check(u"screenshot_tiles"_s, saveGrab(window, output.filePath(u"web-favorite-tiles.png"_s)));

    // Taken out again from its own row.
    check(u"remove_query"_s, type(u"开源项目"_s));
    launcher.trigger(rows(kept).value(0), Launcher::RemoveFavorite);
    check(u"removed"_s, favorites.items().size() == 1);

    report.insert(u"passed"_s, passed);
    QFile result(output.filePath(u"web-favorite.json"_s));
    if (result.open(QIODevice::WriteOnly))
        result.write(QJsonDocument(report).toJson());
    return passed;
}

// --plugin-favorite-reopen: production Main.qml/Launcher/SearchEngine. A
// plugin's function kept in the favorites (局域网传输, the command's own row)
// came once more each time the window was closed and opened again
// (feedback 2026-11-30): reopened, the same words are searched again in
// place, and the plugins' rows on screen were put back among the new ones,
// though the favorites' come with them. Nothing typed (the tiles) and typed
// (the favorite promoted), each reopened twice: the favorite there once.
bool checkPluginFavoriteReopen(QQmlEngine* qml, const QDir& output)
{
    QTemporaryDir temporary;
    if (!temporary.isValid()) return false;
    IndexService::Options opts;
    opts.content.enabled = false;
    opts.volumeAccess = std::make_shared<ntfs::NoVolumeAccess>();
    opts.selectedDrives = std::vector<std::wstring> {}; // no local disk: none is read
    opts.rescanOnStartup = false;
    IndexService index(temporary.filePath(u"index"_s), opts);

    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    launcher.setContentOptions(false, {u"txt"_s}, ContentSizeLimits {}, false, false);

    const QString file = QDir::toNativeSeparators(temporary.filePath(u"收藏的文件.txt"_s));
    {
        QFile f(file);
        if (!f.open(QIODevice::WriteOnly) || f.write("kept\n") != 5) return false;
    }
    const QString pluginPath = u"winshun-plugin:winshun.localsend/send/#hint"_s;
    Favorites favorites(temporary.filePath(u"favorites.json"_s));
    favorites.load();
    Favorite kept = favoriteForPath(file, false);
    Favorite plugin {Favorite::Kind::Plugin, pluginPath, u"局域网传输"_s, {}};
    plugin.pluginItem = QJsonObject {{u"id"_s, u"#hint"_s}, {u"title"_s, u"局域网传输"_s}};
    if (!favorites.add(kept) || !favorites.add(plugin)) return false;
    launcher.setFavorites(&favorites);
    launcher.setStartOptions(5, true);
    launcher.setFavoriteTiles(true);

    ClipStore store(temporary.filePath(u"clipboard"_s));
    if (!store.open(QDateTime::currentMSecsSinceEpoch())) return false;
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(qml, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { say(component.errorString()); return false; }
    window->create();
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);

    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto waitFor = [&](const auto& ready, int ms = 15000) {
        QElapsedTimer timer;
        timer.start();
        while (!ready() && timer.elapsed() < ms) wait(10);
        return ready();
    };
    const auto settled = [&] { return waitFor([&] { return !launcher.searching() && !launcher.stale(); }); };
    const auto times = [&](const ResultModel& model, const QString& path) {
        int n = 0;
        for (int i = 0; i < model.count(); ++i) n += model.at(i) && model.at(i)->path == path;
        return n;
    };
    // Closed and opened again, as the app does it (App::hideLauncher, showLauncher).
    const auto reopen = [&] {
        launcher.handleHidden();
        window->hide();
        showOffScreen(window);
        launcher.handleShown();
        wait(100);
        return settled();
    };

    QJsonObject report;
    bool passed = true;
    const auto check = [&](const QString& name, bool okay) {
        report.insert(name, okay);
        passed = passed && okay;
        if (!okay) say(u"plugin favorite reopen failed: "_s + name);
    };
    index.start();
    check(u"index_ready"_s, waitFor([&] { return index.state() == IndexService::State::Ready; }, 30000));
    launcher.setScope(Launcher::All);
    showOffScreen(window);
    launcher.handleShown();
    check(u"first_shown"_s, settled() && waitFor([&] { return launcher.tileRows() == 2; }));

    // Nothing typed: the two favorites as tiles, the plugin's once, each time.
    for (int i = 1; i <= 2; ++i) {
        const QString at = u"blank_reopen_%1_"_s.arg(i);
        check(at + u"settled"_s, reopen());
        report.insert(at + u"tile_rows"_s, launcher.tileRows());
        report.insert(at + u"plugin_rows"_s, times(*launcher.results(), pluginPath));
        check(at + u"tiles"_s, launcher.tileRows() == 2 && launcher.favoriteTiles()->count() == 2);
        check(at + u"plugin_once_in_tiles"_s, times(*launcher.favoriteTiles(), pluginPath) == 1);
        check(at + u"plugin_once_in_rows"_s, times(*launcher.results(), pluginPath) == 1);
        check(at + u"file_once"_s, times(*launcher.results(), file) == 1);
    }
    check(u"blank_screenshot"_s, saveGrab(window, output.filePath(u"plugin-favorite-reopen.png"_s)));

    // Typed: the favorite found by its name, on top, once, reopened or not.
    launcher.setQuery(u"局域网"_s);
    check(u"typed_settled"_s, settled());
    check(u"typed_listed"_s, times(*launcher.results(), pluginPath) == 1);
    for (int i = 1; i <= 2; ++i) {
        const QString at = u"typed_reopen_%1_"_s.arg(i);
        check(at + u"settled"_s, reopen());
        report.insert(at + u"plugin_rows"_s, times(*launcher.results(), pluginPath));
        check(at + u"plugin_once"_s, times(*launcher.results(), pluginPath) == 1);
    }

    // Taken out of the favorites with nothing typed: its tile goes at once
    // (the rows refreshed in place keep no plugin favorite of before).
    launcher.setQuery(QString());
    check(u"cleared_settled"_s, settled() && waitFor([&] { return launcher.tileRows() == 2; }));
    check(u"removed"_s, favorites.remove(pluginPath));
    check(u"removed_settled"_s, settled() && waitFor([&] { return launcher.tileRows() == 1; }, 3000));
    report.insert(u"removed_plugin_rows"_s, times(*launcher.results(), pluginPath));
    check(u"removed_gone"_s, times(*launcher.results(), pluginPath) == 0 && times(*launcher.favoriteTiles(), pluginPath) == 0);

    // GitHub #537: a command kept in the favorites, its plugin there (one of
    // no code, standing for 局域网传输 and its keyword 传). Nothing typed, Tab
    // on another row is that row's or the scopes', never the keyword; on the
    // command itself, and with its keyword typed, Tab completes it.
    {
        const QString pluginDir = temporary.filePath(u"plugins/test.send"_s);
        QDir().mkpath(pluginDir);
        QFile manifest(QDir(pluginDir).filePath(u"plugin.json"_s));
        check(u"tab_plugin_written"_s, manifest.open(QIODevice::WriteOnly)
            && manifest.write(R"({"manifest":1,"id":"test.send","name":"局域网传输","version":"1.0.0","commands":[
                {"id":"send","keyword":"传","title":"局域网传输","run":{"items":[{"id":"r","title":"要发送的文件"}]}}]})") > 0);
        manifest.close();
        plugin::Host host({.userPluginDir = temporary.filePath(u"plugins"_s)});
        host.catalog().scan();
        host.setEnabled(u"test.send"_s, true);
        launcher.setPluginHost(&host);
        const QString sendPath = u"winshun-plugin:test.send/send/#hint"_s;
        Favorite send {Favorite::Kind::Plugin, sendPath, u"局域网传输"_s, {}};
        send.pluginItem = QJsonObject {{u"id"_s, u"#hint"_s}, {u"title"_s, u"局域网传输"_s}};
        check(u"tab_favorite_added"_s, favorites.add(send));
        check(u"tab_blank_settled"_s, settled() && waitFor([&] { return launcher.tileRows() == 2; }, 3000));
        const int fileRow = launcher.results()->indexOf(file);
        const int sendRow = launcher.results()->indexOf(sendPath);
        const SearchResult* sendResult = launcher.results()->at(sendRow);
        check(u"tab_command_is_hint_row"_s, sendResult && sendResult->isPlugin() && sendResult->plugin->autocomplete == u"传 "_s);
        launcher.setCurrentRow(fileRow);
        report.insert(u"tab_blank_hint"_s, launcher.keyHints().value(u"tab"_s).toString());
        check(u"tab_blank_not_completion"_s, fileRow >= 0 && launcher.keyHints().value(u"tab"_s).toString() != u"补全"_s);
        check(u"tab_blank_screenshot"_s, saveGrab(window, output.filePath(u"plugin-favorite-tab-blank.png"_s)));
        // The key itself, as Main.qml takes it: the scopes, the box left as it was.
        if (QObject* list = window->property("view").value<QObject*>())
            list->setProperty("currentIndex", fileRow);
        QKeyEvent tabPress(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &tabPress);
        QKeyEvent tabRelease(QEvent::KeyRelease, Qt::Key_Tab, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &tabRelease);
        report.insert(u"tab_blank_query"_s, launcher.query());
        check(u"tab_blank_key_keeps_box"_s, launcher.query().isEmpty() && launcher.scope() != Launcher::All);
        launcher.setScope(Launcher::All);
        check(u"tab_blank_back_in_all"_s, settled() && waitFor([&] { return launcher.tileRows() == 2; }, 3000));
        // On the command's own tile, Tab is its keyword.
        launcher.setCurrentRow(launcher.results()->indexOf(sendPath));
        check(u"tab_on_command_completes"_s, launcher.keyHints().value(u"tab"_s).toString() == u"补全"_s);
        // Its keyword typed: completed, as ever.
        launcher.setQuery(u"传"_s);
        check(u"tab_typed_settled"_s, settled());
        report.insert(u"tab_typed_hint"_s, launcher.keyHints().value(u"tab"_s).toString());
        check(u"tab_typed_completes"_s, launcher.keyHints().value(u"tab"_s).toString() == u"补全"_s
            && launcher.autocomplete(launcher.currentRow()) && launcher.query() == u"传 "_s);
        launcher.setQuery(QString());
        check(u"tab_favorite_removed"_s, favorites.remove(sendPath));
        launcher.setPluginHost(nullptr);
        check(u"tab_cleanup_settled"_s, settled() && waitFor([&] { return launcher.tileRows() == 1; }, 3000));
    }

    // #527: the volume favorite keeps its live controls below the ordinary tiles.
    PlaceInfo volume;
    volume.key = u"winshun/switch-volume"_s;
    volume.name = u"音量"_s;
    volume.command = u"ms-settings:sound"_s;
    volume.kind = AppKind::Setting;
    volume.switchId = u"volume"_s;
    volume.prepare();
    places.setPlaces(std::make_shared<const PlaceList>(PlaceList {volume}));
    SwitchState sound;
    sound.availability = SwitchState::Availability::Ready;
    sound.on = SwitchState::Value::On;
    sound.level = 40;
    Switches::Remote remote;
    remote.ids = {volume.switchId};
    remote.read = [&](const QString&, auto done) { done(sound); };
    remote.write = [&](const QString&, SwitchIntent intent, auto done) {
        sound.level = static_cast<qint8>(intent.value);
        done(SwitchWrite {true, true, {}, sound});
    };
    Switches switches(std::move(remote));
    launcher.setSwitches(&switches, temporary.filePath(u"state.ini"_s));
    const auto volumeRow = [&] { return launcher.results()->indexOf(volume.path()); };
    const auto menuHas = [&](Launcher::Action action) {
        const QVariantList menu = launcher.menuItems(volumeRow());
        return std::ranges::any_of(menu, [action](const QVariant& item) {
            return item.toMap().value(u"action"_s).toInt() == action;
        });
    };
    launcher.setQuery(volume.name);
    check(u"volume_has_add_action"_s, settled() && volumeRow() >= 0 && menuHas(Launcher::AddFavorite));
    launcher.trigger(volumeRow(), Launcher::AddFavorite);
    check(u"volume_favorited"_s, favorites.contains(volume.path()));
    launcher.setQuery({});
    check(u"volume_kept_after_reopen"_s, reopen() && volumeRow() >= 0 && times(*launcher.results(), volume.path()) == 1);
    settle(window);
    auto* controlRow = visualNamed(window->contentItem(), u"resultRow-%1"_s.arg(volumeRow()));
    check(u"volume_controls_below_tiles"_s, launcher.tileRows() == 1 && volumeRow() >= launcher.tileRows() && controlRow
        && controlRow->isVisible() && controlRow->property("levelShown").toBool() && sound.level == 40);
    QObject* view = window->property("view").value<QObject*>();
    if (view && volumeRow() >= 0) {
        view->setProperty("currentIndex", volumeRow());
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Right, Qt::AltModifier);
        QCoreApplication::sendEvent(window, &press);
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Right, Qt::AltModifier);
        QCoreApplication::sendEvent(window, &release);
    }
    check(u"volume_adjusts_from_favorite"_s, waitFor([&] { return sound.level == 45; }, 1500));
    check(u"volume_favorite_screenshot"_s, saveGrab(window, output.filePath(u"volume-favorite.png"_s)));
    check(u"volume_has_remove_action"_s, menuHas(Launcher::RemoveFavorite));
    launcher.trigger(volumeRow(), Launcher::RemoveFavorite);
    check(u"volume_removed_from_favorites"_s, !favorites.contains(volume.path()));
    check(u"volume_removed_from_start"_s, waitFor([&] { return volumeRow() < 0 && !launcher.searching(); }, 3000));
    launcher.setSwitches(nullptr, {});

    launcher.handleHidden();
    window->hide();
    index.shutdown();
    report.insert(u"passed"_s, passed);
    QFile result(output.filePath(u"plugin-favorite-reopen.json"_s));
    if (!result.open(QIODevice::WriteOnly) || result.write(QJsonDocument(report).toJson()) < 0) return false;
    return passed;
}

// --style-buttons: production controls, process-local input and temporary data.
// Keeps icon choices distinct from text tabs and an open action marked after hover.
bool checkStyleButtons(QQmlEngine* engine, const QDir& output)
{
    QTemporaryDir temporary;
    IndexService index(temporary.path(), IndexService::Options{});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine search(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &search, &history);
    QQmlComponent component(engine);
    component.setData(R"(
        import QtQuick
        import WinShun
        Window {
            id: fixture
            required property Launcher launcher
            width: 560; height: 280; color: Theme.page
            property alias views: views
            property alias preview: preview
            property alias tabs: tabs
            property alias primary: primary
            property alias checkedFace: checkedFace
            property alias disabledButton: disabledButton
            property color accent: Theme.accent
            property color whiteInk: Theme.accentText
            Text { x: 24; y: 14; text: "图标切换 / 文字分页"; color: Theme.text; font.pixelSize: 16 }
            FileViewSwitch {
                id: views; x: 24; y: 48
                launcher: fixture.launcher
                onModeRequested: gallery => fixture.launcher.gallery = gallery
            }
            PageTabs { id: tabs; x: 272; y: 42; labels: ["常规", "高级"]; onActivated: i => current = i }
            Text { x: 24; y: 108; text: "普通操作 / 预览已打开 / 主操作 / 已开启 / 禁用"; color: Theme.subtext; font.pixelSize: 14 }
            RowAction { x: 24; y: 144; glyph: "\uE8A7" }
            RowAction { id: preview; x: 104; y: 144; glyph: "\uE8A7"; checked: true }
            FlatButton { id: primary; x: 184; y: 142; text: "确认"; highlighted: true }
            Item {
                x: 304; y: 144; width: 32; height: 32
                Hook { id: checkedFace; anchors.fill: parent; part: Theme.keySurface; checked: true; flat: true; role: "toolbar"; dpr: Screen.devicePixelRatio }
                Glyph { anchors.centerIn: parent; anchors.verticalCenterOffset: checkedFace.out("contentOffsetY", 0); glyph: "\uE71C"; size: 16; color: checkedFace.out("foreground", Theme.text) }
            }
            FlatButton { id: disabledButton; x: 400; y: 142; glyph: "\uE713"; enabled: false }
            Text { x: 24; y: 216; text: "当前项靠图标颜色与底面区分；鼠标移开仍保留状态。"; color: Theme.subtext; font.pixelSize: 14 }
        }
    )", QUrl(u"qrc:/qt/qml/WinShun/StyleButtons.qml"_s));
    std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"launcher"_s, QVariant::fromValue(&launcher)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) {
        qWarning().noquote() << "style buttons:" << component.errorString();
        return false;
    }
    showOffScreen(window);
    settle(window);
    QJsonArray checks;
    bool passed = true;
    const auto check = [&](bool okay, const QString& name) {
        checks.append(QJsonObject {{u"name"_s, name}, {u"passed"_s, okay}});
        passed = passed && okay;
        if (!okay) qWarning("style buttons: %s", qUtf8Printable(name));
    };
    const auto evaluate = [&](QObject* target, const QString& expression) {
        QQmlExpression run(qmlContext(target), target, expression);
        const QVariant result = run.evaluate();
        check(!run.hasError(), expression);
        if (run.hasError()) say(run.error().toString());
        return result;
    };
    auto* views = window->property("views").value<QObject*>();
    auto* preview = window->property("preview").value<QObject*>();
    auto* tabs = window->property("tabs").value<QObject*>();
    // A component's private ids are not in its caller's QQmlContext. Inspect
    // the actual visual Hook instead of evaluating "track" from that context.
    std::function<QObject*(QQuickItem*)> findHook = [&](QQuickItem* item) -> QObject* {
        if (item->property("part").isValid() && item->property("hoveredIndex").isValid()) return item; // a Hook
        for (QQuickItem* child : item->childItems())
            if (QObject* found = findHook(child)) return found;
        return nullptr;
    };
    auto* viewHook = findHook(qobject_cast<QQuickItem*>(views));
    auto* tabHook = findHook(qobject_cast<QQuickItem*>(tabs));
    check(viewHook && tabHook, u"production segmented parts exist"_s);
    if (!viewHook || !tabHook) return false;
    const auto colour = [&](QObject* target, const QString& expression) {
        return evaluate(target, expression).value<QColor>();
    };
    const QColor accent = window->property("accent").value<QColor>();
    check(colour(viewHook, u"call('labelColor', [0], 'transparent')"_s) == accent, u"selected list icon uses accent ink"_s);
    check(colour(preview, u"foreground"_s) == accent, u"open preview stays marked without hover"_s);
    check(colour(window->property("primary").value<QObject*>(), u"foreground"_s) == window->property("whiteInk").value<QColor>(),
        u"primary action keeps white ink"_s);
    if (SystemTheme::uiStyle() == u"liquid")
        check(window->property("disabledButton").value<QObject*>()->property("opacity").toReal() < 1,
            u"disabled action dims its surface and content together"_s);
    if (SystemTheme::uiStyle() == u"fluent") {
        check(colour(window->property("checkedFace").value<QObject*>(), u"out('foreground', 'transparent')"_s)
                == window->property("whiteInk").value<QColor>(), u"filled checked key keeps white ink"_s);
        check(!evaluate(viewHook, u"item.children.some(c => c.visible && c.height <= 4 && c.width === 16)"_s).toBool(),
            u"icon choices have no underline"_s);
        check(evaluate(tabHook, u"item.children.some(c => c.visible && c.height <= 4 && c.width === 16)"_s).toBool(),
            u"text tabs retain their selection indicator"_s);
    }
    check(saveGrab(window, output.filePath(u"buttons-list.png"_s)), u"list state screenshot"_s);
    auto* gallery = visualNamed(window->contentItem(), u"fileViewGallery"_s);
    check(gallery, u"production gallery button exists"_s);
    if (gallery) {
        const QPointF at = gallery->mapToScene({gallery->width() / 2, gallery->height() / 2});
        const auto mouse = [&](QEvent::Type type, QPointF point, Qt::MouseButtons buttons) {
            QMouseEvent event(type, point, window->mapToGlobal(point), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, buttons, {});
            QCoreApplication::sendEvent(window, &event);
            settle(window, 2);
        };
        mouse(QEvent::MouseMove, at, {});
        check(saveGrab(window, output.filePath(u"buttons-hover.png"_s)), u"hover screenshot"_s);
        mouse(QEvent::MouseButtonPress, at, Qt::LeftButton);
        check(viewHook->property("pressedIndex").toInt() == 1, u"pointer press reaches the segmented part"_s);
        check(saveGrab(window, output.filePath(u"buttons-pressed.png"_s)), u"pressed screenshot"_s);
        mouse(QEvent::MouseButtonRelease, at, {});
        mouse(QEvent::MouseMove, {-20, -20}, {});
        check(launcher.gallery(), u"click changes the real launcher's view mode"_s);
        check(colour(viewHook, u"call('labelColor', [1], 'transparent')"_s) == accent, u"selected gallery icon stays coloured after pointer leaves"_s);
        check(colour(viewHook, u"call('labelColor', [0], 'transparent')"_s) != accent, u"previous choice loses its accent"_s);
        check(saveGrab(window, output.filePath(u"buttons-gallery.png"_s)), u"gallery state screenshot"_s);
    }
    preview->setProperty("checked", false);
    settle(window, 2);
    check(colour(preview, u"foreground"_s) != accent, u"closing preview clears its mark"_s);
    auto* primary = qobject_cast<QQuickItem*>(window->property("primary").value<QObject*>());
    primary->forceActiveFocus(Qt::TabFocusReason);
    check(primary->hasActiveFocus(), u"keyboard focus remains available"_s);
    check(saveGrab(window, output.filePath(u"buttons-focus.png"_s)), u"focus screenshot"_s);
    window->hide();
    QFile report(output.filePath(u"buttons.json"_s));
    if (!report.open(QIODevice::WriteOnly)) return false;
    report.write(QJsonDocument(QJsonObject {{u"passed"_s, passed}, {u"checks"_s, checks}}).toJson());
    return passed;
}

} // namespace

bool checkStyleWindows(QQmlEngine* engine, const QDir& output)
{
    bool passed = true;
    const auto check = [&](bool condition, const QString& what) {
        if (!condition)
            say(u"style windows: %1 FAILED"_s.arg(what));
        passed = passed && condition;
    };
    const auto shoot = [&](QQuickWindow* window, const QString& name, const QRectF& crop = {}) {
        settle(window);
        pump(300);
        settle(window, 2);
        check(saveGrab(window, output.filePath(name + u".png"_s), crop), name);
    };
    const auto evaluate = [](QObject* object, const QString& expression) {
        QQmlExpression run(qmlContext(object), object, expression);
        const QVariant value = run.evaluate();
        if (run.hasError())
            say(u"style windows: %1"_s.arg(run.error().toString()));
        return value;
    };
    QTemporaryDir temporary;

    { // DropMenu and InputBox's caret
        QQmlComponent component(engine);
        component.setData(R"(
            import QtQuick
            import WinShun
            Window {
                id: fixture
                property alias box: box
                width: 420; height: 260; color: Theme.page
                WindowEdge { fill: Theme.page }
                FlatButton { id: add; x: 220; y: 20; width: 180; text: "添加插件" }
                DropMenu {
                    id: menu
                    anchor: add
                    menuWidth: 180
                    entries: [{ text: "从文件安装…", glyph: "\uE8E5" }, { text: "打开插件文件夹", glyph: "\uE838" },
                              { text: "删除", glyph: "\uE74D", danger: true }]
                }
                InputBox { id: box; x: 20; y: 200; width: 240; text: "可以编辑的文字" }
            }
        )", QUrl(u"qrc:/qt/qml/WinShun/StyleControls.qml"_s));
        std::unique_ptr<QObject> object(component.create());
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        check(window, u"controls: "_s + component.errorString());
        if (window) {
            showOffScreen(window);
            auto* box = window->property("box").value<QObject*>();
            pump(100); // its content item sized: DropMenu.place() reads it
            // Dropped once the window has its size (DropMenu.place()), the pointer on its second entry.
            evaluate(window, u"menu.open = true; menu.hovered = 1"_s);
            // The caret shown without making the window active (the user's focus stays where it is).
            evaluate(box, u"takeFocus(); for (const c of children) if (c.cursorVisible !== undefined) { c.cursorPosition = 4; c.cursorVisible = true }"_s);
            shoot(window, u"style-controls"_s);
            window->hide();
        }
    }

    { // ScreenshotConfirm
        WindowFrame frame(false);
        QQmlComponent component(engine, u"WinShun"_s, u"ScreenshotConfirm"_s);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"frame"_s, QVariant::fromValue(&frame)},
            {u"client"_s, u"Claude Code"_s}, {u"monitor"_s, u"显示器 1（2560 × 1600，主显示器）"_s}}));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        check(window, u"confirm: "_s + component.errorString());
        if (window) {
            frame.setWindow(window);
            showOffScreen(window);
            shoot(window, u"style-confirm"_s);
            window->hide();
        }
    }

    { // OnboardingWindow
        Onboarding setup(Settings::defaults());
        WindowFrame frame(false);
        QQmlComponent component(engine, u"WinShun"_s, u"OnboardingWindow"_s);
        std::unique_ptr<QObject> object(component.createWithInitialProperties(
            {{u"setup"_s, QVariant::fromValue(&setup)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        check(window, u"onboarding: "_s + component.errorString());
        if (window) {
            frame.setWindow(window);
            showOffScreen(window);
            shoot(window, u"style-onboarding"_s);
            window->hide();
        }
    }

    { // NameTip
        QObject host;
        QQmlComponent component(engine, u"WinShun"_s, u"NameTip"_s);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"host"_s, QVariant::fromValue(&host)},
            {u"name"_s, u"2026 年度工程设计与交付文档（最终确认版本）.docx"_s},
            {u"folder"_s, u"F:\\项目资料\\2026\\客户项目\\工程设计与交付文档"_s},
            {u"size"_s, u"1.2 MB"_s}, {u"modified"_s, u"2026-10-15 14:32"_s}}));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        check(window, u"name tip: "_s + component.errorString());
        if (window) {
            showOffScreen(window);
            pump(100);
            window->resize(qCeil(evaluate(window, u"lines.width + 2 * padX"_s).toReal()),
                qCeil(evaluate(window, u"lines.height + 2 * padY"_s).toReal()));
            shoot(window, u"style-nametip"_s);
            window->hide();
        }
    }

    { // FolderMenuWindow
        Favorites favorites(temporary.filePath(u"favorites.json"_s));
        FolderMenu menu(nullptr, &favorites);
        menu.setRecordHistory(false);
        QQmlComponent component(engine, u"WinShun"_s, u"FolderMenuWindow"_s);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"folderMenu"_s, QVariant::fromValue(&menu)}}));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        check(window, u"folder menu: "_s + component.errorString());
        if (window) {
            menu.setWindow(window);
            const auto entry = [](const QString& text, const QString& glyph, const QString& detail = {}) {
                return QVariantMap {{u"text"_s, text}, {u"detail"_s, detail}, {u"glyph"_s, glyph}, {u"action"_s, 0}};
            };
            const QVariantList folders {entry(u"项目资料"_s, u"\uE8B7"_s), entry(u"年度报告"_s, u"\uE8B7"_s)};
            menu.previewEntries({
                QVariantMap {{u"text"_s, u"收藏夹"_s}, {u"glyph"_s, u"\uE734"_s}, {u"children"_s, folders}, {u"detail"_s, u"2"_s}},
                QVariantMap {{u"text"_s, u"最近的文件夹"_s}, {u"glyph"_s, u"\uE81C"_s}, {u"children"_s, QVariantList()},
                    {u"detail"_s, u"0"_s}, {u"disabled"_s, true}},
                QVariantMap {{u"separator"_s, true}},
                entry(u"在“项目资料”里搜索"_s, u"\uE721"_s), entry(u"在此打开命令提示符"_s, u"\uE756"_s),
                entry(u"收藏这个文件夹"_s, u"\uE734"_s),
                QVariantMap {{u"separator"_s, true}},
                entry(u"菜单设置…"_s, u"\uE713"_s)});
            showOffScreen(window);
            pump(100);
            window->setProperty("highlighted", 3);
            shoot(window, u"style-foldermenu"_s);
            // 收藏夹 opened by the keys: its column beside the menu (#348),
            // the two as they stand side by side.
            QMetaObject::invokeMethod(window, "activate", Q_ARG(QVariant, 0), Q_ARG(QVariant, 0), Q_ARG(QVariant, false));
            auto* column = window->findChild<QQuickWindow*>(u"folderMenuColumn1"_s);
            check(column && column->isVisible(), u"folder menu column"_s);
            if (column) {
                settle(window);
                settle(column);
                pump(300);
                const qreal dpr = window->devicePixelRatio();
                const QRect bounds = window->geometry() | column->geometry();
                QImage image(bounds.size() * dpr, QImage::Format_ARGB32_Premultiplied);
                image.fill(Qt::transparent);
                QPainter painter(&image);
                for (QQuickWindow* shown : {window, column}) {
                    QImage grab = shown->grabWindow();
                    grab.setDevicePixelRatio(1);
                    painter.drawImage(QPointF((shown->x() - bounds.x()) * dpr, (shown->y() - bounds.y()) * dpr), grab);
                }
                painter.end();
                check(image.save(output.filePath(u"style-foldermenu-cascade.png"_s)), u"style-foldermenu-cascade"_s);
            }
            menu.dismiss();
            window->hide();
        }
    }

    { // FolderMenuWindow with its groups at the first level (收藏夹 and 最近的文件夹 全部,
      // the favorite apps' section unfolded, 已打开的文件夹 a submenu): the rows as
      // FolderMenu groups them (favoriteGroupEntries, groupEntries, assembleGroups).
        Favorites favorites(temporary.filePath(u"favorites-inline.json"_s));
        FolderMenu menu(nullptr, &favorites);
        menu.setRecordHistory(false);
        QQmlComponent component(engine, u"WinShun"_s, u"FolderMenuWindow"_s);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"folderMenu"_s, QVariant::fromValue(&menu)}}));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        check(window, u"folder menu inline: "_s + component.errorString());
        if (window) {
            menu.setWindow(window);
            const auto row = [](const QString& text, const QString& glyph, const QString& icon, const QString& detail = {}) {
                return QVariantMap {{u"text"_s, text}, {u"detail"_s, detail}, {u"glyph"_s, glyph}, {u"icon"_s, icon},
                    {u"action"_s, 0}};
            };
            const QString folderIcon = FileIconProvider::iconUrl({}, true);
            const QVariantList primary {row(u"项目资料"_s, u""_s, folderIcon, u"xm"_s),
                row(u"年度报告"_s, u""_s, folderIcon, u"nb"_s),
                row(u"合同扫描件.pdf"_s, u""_s, FileIconProvider::iconUrl(u"合同扫描件.pdf"_s, false))};
            const QVariantList apps {
                row(u"微信"_s, u""_s,
                    FileIconProvider::appIconUrl(u"{6D809377-6AF0-444B-8957-A3773F02200E}\\Tencent\\Weixin\\Weixin.exe"_s, false, false)),
                row(u"Visual Studio Code"_s, u""_s, FileIconProvider::appIconUrl(u"Microsoft.VisualStudioCode"_s, false, false)),
                row(u"终端"_s, u""_s, FileIconProvider::appIconUrl(u"Microsoft.WindowsTerminal_8wekyb3d8bbwe!App"_s, true, false))};
            const QVariantList recent {row(u"2026 第三季度"_s, u""_s, folderIcon), row(u"客户资料"_s, u""_s, folderIcon),
                row(u"下载"_s, u""_s, folderIcon)};
            const QVariantList windows {row(u"发票"_s, u""_s, folderIcon), row(u"照片"_s, u""_s, folderIcon)};
            QVariantList entries = FolderMenu::assembleGroups({
                FolderMenu::favoriteGroupEntries(u"收藏夹"_s, u""_s, primary, apps, true, FolderMenu::kInlineAll),
                FolderMenu::groupEntries(u"最近的文件夹"_s, u""_s, recent, FolderMenu::kInlineAll),
                FolderMenu::groupEntries(u"已打开的文件夹"_s, u""_s, windows, 0)});
            entries.append(QVariantMap {{u"separator"_s, true}});
            entries.append(row(u"在“项目资料”里搜索"_s, u""_s, {}));
            entries.append(row(u"在此打开命令提示符"_s, u""_s, {}));
            entries.append(QVariantMap {{u"separator"_s, true}});
            entries.append(row(u"菜单设置…"_s, u""_s, {}));
            int highlight = -1; // Visual Studio Code's row
            for (int i = 0; i < entries.size(); ++i) {
                if (entries.at(i).toMap().value(u"text"_s).toString() == u"Visual Studio Code"_s)
                    highlight = i;
            }
            check(highlight >= 0, u"folder menu inline: the apps' rows unfolded"_s);
            menu.previewEntries(entries);
            showOffScreen(window);
            pump(400); // the icons, read on the provider's threads
            window->setProperty("highlighted", highlight);
            shoot(window, u"style-foldermenu-inline"_s);
            menu.dismiss();
            window->hide();
        }
    }

    { // DropPieWindow
        Favorites favorites(temporary.filePath(u"pie-favorites.json"_s));
        for (const QString& name : {u"项目资料"_s, u"年度报告"_s, u"设计素材"_s, u"客户合同"_s, u"归档备份"_s}) {
            const QString folder = temporary.filePath(name);
            QDir().mkpath(folder);
            favorites.add({Favorite::Kind::Folder, QDir::toNativeSeparators(folder), name});
        }
        piedrop::FileOperations operations;
        DropPie pie(&favorites, nullptr, &operations, {});
        QQmlComponent component(engine, u"WinShun"_s, u"DropPieWindow"_s);
        std::unique_ptr<QObject> object(component.createWithInitialProperties({{u"dropPie"_s, QVariant::fromValue(&pie)}}));
        auto* window = qobject_cast<QQuickWindow*>(object.get());
        check(window, u"drop pie: "_s + component.errorString());
        if (window) {
            pie.setWindow(window);
            QElapsedTimer waiting;
            waiting.start();
            while (pie.sectors().size() < 5 && waiting.elapsed() < 5000)
                pump(20);
            check(pie.sectors().size() >= 5, u"drop pie: its folders"_s);
            QScreen* primary = QGuiApplication::primaryScreen();
            const QPoint centre = primary->geometry().center();
            const qreal scale = primary->devicePixelRatio();
            pie.preview(POINT {LONG(std::lround(centre.x() * scale)), LONG(std::lround(centre.y() * scale))}, 1);
            const QSize size = window->size();
            showOffScreen(window);
            window->resize(size);
            pump(400); // its reveal
            shoot(window, u"style-droppie"_s, pie.drawnRect());
            window->hide();
        }
    }
    say(u"style windows: %1"_s.arg(passed ? u"passed"_s : u"FAILED"_s));
    return passed;
}

int runResults(const QStringList& args)
{
    QTranslator translator;
    applyPreviewLanguage(translator, args);
    const QDir out(valueAfter(args, kResultsFlag));
    QDir().mkpath(out.path());
    const QString baseline = valueAfter(args, u"--rows-source");
    SystemTheme::setUiSize(valueAfter(args, u"--size", u"standard"_s));
    const QString corners = valueAfter(args, u"--corners", Settings::defaults().corners);
    if (corners == u"round" || corners == u"square")
        SystemTheme::setRoundedCorners(corners == u"round");
    if (args.contains(u"--drop-pie-hit"_s)) // its own renderer, set before any window is made
        return checkDropPieHit(out, args);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    QQuickWindow::setTextRenderType(QQuickWindow::NativeTextRendering);
    QFont font = QGuiApplication::font();
    if (const QString family = valueAfter(args, u"--font"); !family.isEmpty())
        font.setFamily(family); // 界面字体, as chosen in the settings
    font.setStyleStrategy(QFont::NoSubpixelAntialias);
    QGuiApplication::setFont(font);
    if (args.contains(u"--clipboard-scroll"_s)) // its own engine
        return runClipScrollBench(out, args);
    QQmlApplicationEngine engine;
    engine.addImageProvider(u"fileicon"_s, new FileIconProvider);
    engine.addImageProvider(u"clipthumb"_s, new ClipThumbnailProvider); // the clipboard rows' pictures
    if (args.contains(u"--search-favorites-menu"_s))
        return checkSearchHeader(&engine, out, SearchHeaderProbe::Favorites) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--menu-first-frame"_s))
        return checkMenuFirstFrame(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--foreground-memory"_s))
        return checkForegroundMemory(&engine, out, args.contains(u"--require-lazy-panel"_s), args.contains(u"--preload-panel"_s))
            ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--preview-interactions"_s))
        return checkPreviewInteractions(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--archive-preview"_s))
        return checkArchivePreview(&engine, out, valueAfter(args, u"--fixtures"), args.contains(u"--narrow"_s),
                   valueAfter(args, u"--width").toInt()) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--style-buttons"_s))
        return checkStyleButtons(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--drop-pie-favorite"_s))
        return checkDropPieFavorite(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--drop-pie-sources"_s))
        return checkDropPieSources(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--clipboard-sizing"_s))
        return checkClipboardInteractions(&engine, out, ClipboardCheck::Sizing) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--clipboard-file"_s))
        return checkClipboardFilePreview(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--clipboard-hold-pick"_s))
        return checkClipboardHoldPick(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--clipboard-pinned-esc"_s))
        return checkClipboardPinnedEsc(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--clipboard-clear"_s))
        return checkClipboardClear(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--list-row-names"_s))
        return checkListRowNames(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--clipboard-picture-view"_s))
        return checkClipboardPictureView(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--content-kinds"_s))
        return checkContentKinds(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--type-strip-scroll"_s))
        return checkTypeStripScroll(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--type-strip-counts"_s)) // by its own checks: the empty index's first searches may warn of being slow on a busy PC
        return checkTypeStripCounts(&engine, out) ? 0 : 4;
    if (args.contains(u"--navigation-workflows"_s))
        return checkNavigationWorkflows(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--letter-jump-open"_s))
        return checkLetterJumpOnOpen(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--row-states"_s))
        return checkRowStatesPoster(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--pointer-row-keys"_s))
        return checkPointerRowKeys(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--search-experience"_s))
        return checkSearchExperience(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--pure-search"_s))
        return checkPureSearch(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--approximate-note"_s))
        return checkApproximateNote(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--apps-grid"_s))
        return checkAppsGrid(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--icon-stand-in"_s))
        return checkIconStandIn(&engine, out) ? 0 : 4; // the held lookup is named in the log, as it should be
    if (args.contains(u"--home-apps"_s))
        return checkHomeApps(&engine, out) ? std::min(g_warnings, 100) : 4;
    if (args.contains(u"--content-pane"_s)) {
        engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
        return checkContentPane(&engine, out) ? std::min(g_warnings, 100) : 4;
    }
    if (args.contains(u"--search-workload"_s)) {
        engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
        return checkSearchWorkload(&engine, out) ? std::min(g_warnings, 100) : 4;
    }
    if (args.contains(u"--exclude-folder-menu"_s)) {
        engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
        return checkExcludeFolderMenu(&engine, out) ? std::min(g_warnings, 100) : 4;
    }
    if (args.contains(u"--excluded-recovery"_s)) {
        engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
        return checkExcludedRecovery(&engine, out) ? std::min(g_warnings, 100) : 4;
    }
    if (args.contains(u"--live-refresh-stress"_s)) {
        engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
        return checkLiveRefreshStress(&engine, out) ? std::min(g_warnings, 100) : 4;
    }
    if (args.contains(u"--live-refresh"_s)) {
        engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
        return checkLiveRefresh(&engine, out) ? std::min(g_warnings, 100) : 4;
    }
    if (args.contains(u"--unindexed-drives"_s)) {
        engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
        return checkUnindexedDrives(&engine, out) ? std::min(g_warnings, 100) : 4;
    }
    if (args.contains(u"--web-favorite"_s)) {
        engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
        return checkWebFavorite(&engine, out) ? std::min(g_warnings, 100) : 4;
    }
    if (args.contains(u"--plugin-favorite-reopen"_s)) {
        engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
        return checkPluginFavoriteReopen(&engine, out) ? std::min(g_warnings, 100) : 4;
    }
    ResultModel results;
    results.setThumbnails(false); // synthetic paths: no thumbnail handler or real file access
    engine.addImageProvider(u"thumbnail"_s, new ThumbnailProvider);
    SearchResults rows;
    for (const QString& name : {u"设计"_s, u"图纸"_s, u"照片"_s, u"合同"_s, u"资料"_s, u"归档"_s, u"参考"_s, u"备份"_s}) {
        SearchResult row;
        row.name = name;
        row.path = u"F:\\项目资料\\2026\\客户项目\\工程设计与交付文档\\机械设备\\最终确认版本\\"_s + name;
        row.isDir = true;
        row.recent = true;
        row.modified = static_cast<std::uint32_t>(QDateTime::currentSecsSinceEpoch() - 86400);
        rows.push_back(row);
    }
    results.assign(std::move(rows), {u"项目资料"_s});
    engine.rootContext()->setContextProperty(u"previewResults"_s, &results);
    QString qml = uR"(
        import QtQuick
        import WinShun
        %1
        Window {
            id: window
            width: 800; height: 60 + 8 * Theme.rowHeight
            color: Theme.background
            property alias hints: hints
            property alias field: field
            property alias resultList: resultList
            property bool sizeOrder: false
            property bool showFileSize: false
            property bool showDate: true
            Binding { target: previewResults; property: "highlightColor"; value: Theme.matchColor }
            Binding { target: previewResults; property: "highlightWeight"; value: Theme.matchWeight }
            NumberHints { id: hints; key: Qt.Key_Control; listening: true }
            TextInput {
                id: field
                x: 20; y: 16; width: parent.width - 40
                text: "%4"; color: Theme.text; font.pixelSize: Theme.uiTitle
                focus: true; cursorVisible: false
                Keys.onPressed: event => hints.press(event)
                Keys.onReleased: event => hints.release(event)
            }
            ListView {
                id: resultList
                y: 60; width: parent.width; height: 8 * Theme.rowHeight
                model: previewResults; currentIndex: -1
                delegate: %2ResultRow {
                    objectName: "metadataRow-" + index
                    width: resultList.width
                    height: heading ? structuredHeight : structured && !dense ? Math.max(Theme.rowHeight, structuredHeight) : Theme.rowHeight
                    hint: index + 1; hintTaken: index < 3
                    %3
                }
            }
        }
    )"_s.arg(baseline.isEmpty() ? QString() : u"import \"%1\" as Baseline"_s.arg(QUrl::fromLocalFile(baseline).toString()),
             baseline.isEmpty() ? QString() : u"Baseline."_s,
             baseline.isEmpty() ? u"hintOpacity: hints.hintOpacity; reserveHintSpace: hints.key >= 0 && hints.mode !== 'off'; showSize: window.showFileSize || window.sizeOrder; showModified: window.showDate"_s : QString(),
             u"文件夹 · 可读性预览"_s);
    QQmlComponent component(&engine);
    component.setData(qml.toUtf8(), QUrl(u"qrc:/results-preview.qml"_s));
    auto* window = qobject_cast<QQuickWindow*>(component.create());
    if (!window) {
        say(component.errorString());
        return 3;
    }
    QTimer watchdog;
    // GitHub #116's readouts wait about 30 s for a server that never answers,
    // and the file gallery's checks have grown past a minute and a half
    // (cut short at 90 s, the clipboard's and the last rows' never ran).
    armWatchdog(watchdog, 240);
    showOffScreen(window);
    settle(window);
    pump(500);
    auto* hints = window->property("hints").value<QObject*>();
    auto* field = window->property("field").value<QObject*>();
    bool saved = true;
    const auto grab = [&](const QString& name) {
        saved = saveGrab(window, out.filePath(name + u".png"_s)) && saved;
    };
    const auto key = [&](QEvent::Type type) {
        QKeyEvent event(type, Qt::Key_Control, Qt::ControlModifier);
        QCoreApplication::sendEvent(field, &event);
    };
    hints->setProperty("mode", u"always"_s);
    const bool picked = args.contains(u"--picked"_s);
    if (picked) { // rows 2 and 5 picked (Ctrl+click): the style's highlight on rows that are not current
        const QString folder = u"F:\\项目资料\\2026\\客户项目\\工程设计与交付文档\\机械设备\\最终确认版本\\"_s;
        results.setSelection({folder + u"图纸"_s, folder + u"资料"_s});
        pump(600); // past any fade
    }
    pump(150);
    grab(u"always"_s);
    if (!baseline.isEmpty() || picked)
        return finish(window, saved);
    hints->setProperty("mode", u"held"_s);
    pump(100);
    grab(u"held-idle"_s);
    key(QEvent::KeyPress);
    pump(100);
    grab(u"held-100ms"_s);
    pump(200);
    grab(u"held-300ms"_s);
    if (!hints->property("shown").toBool())
        qWarning("preview: held Ctrl did not show hints");
    key(QEvent::KeyRelease);
    // Off-screen windows do not get every display frame: finish the fade
    // with explicit frames before recording its settled state.
    QElapsedTimer fade;
    fade.start();
    do {
        pump(20);
        (void)window->grabWindow();
    } while (hints->property("hintOpacity").toReal() > 0 && fade.elapsed() < 500);
    settle(window, 2); // the GPU grab can still hold the preceding frame
    grab(u"held-released"_s);
    for (int tap = 0; tap < 2; ++tap) {
        key(QEvent::KeyPress);
        pump(40);
        key(QEvent::KeyRelease);
        pump(40);
        if (hints->property("hintOpacity").toReal() != 0)
            qWarning("preview: quick Ctrl tap flashed hints");
    }
    grab(u"quick-taps"_s);
    hints->setProperty("mode", u"off"_s);
    key(QEvent::KeyPress);
    pump(300);
    grab(u"off"_s);
    key(QEvent::KeyRelease);
    if (args.contains(u"--switch-provider-probe"_s))
        return finish(window, checkSwitchProvider(window, out) && saved);
    if (args.contains(u"--scope-memory"_s))
        return finish(window, checkScopeMemory(window, out) && saved);
    if (args.contains(u"--footer-tip"_s))
        return finish(window, checkFooterTip(&engine, out, valueAfter(args, u"--width", u"760"_s).toInt()) && saved);
    if (args.contains(u"--footer-status"_s))
        return finish(window, checkFooterStatus(&engine, out, valueAfter(args, u"--width", u"760"_s).toInt()) && saved);
    if (args.contains(u"--shortcut-panel"_s))
        return finish(window, checkShortcutPanels(&engine, out) && saved);
    if (args.contains(u"--search-logo"_s)) {
        return finish(window, checkSearchHeader(&engine, out) && saved);
    }
    if (args.contains(u"--search-caret"_s))
        return finish(window, checkSearchCaret(&engine, out) && saved);
    if (args.contains(u"--app-alias"_s))
        return finish(window, checkAppAlias(&engine, out) && saved);
    if (args.contains(u"--row-hotkey"_s))
        return finish(window, checkRowHotkey(&engine, out) && saved);
    if (args.contains(u"--keyword-scope"_s))
        return finish(window, checkKeywordScope(&engine, out) && saved);
    if (args.contains(u"--style-windows"_s))
        return finish(window, checkStyleWindows(&engine, out) && saved);
    if (args.contains(u"--search-navigation"_s)) {
        checkLauncherFilters(window, &engine, out, true, true);
        return finish(window, saved);
    }
    if (args.contains(u"--drop-pie-check"_s)) checkDropPieHelper(out);
    if (args.contains(u"--file-type-folder"_s)) {
        bool passed = true;
        checkLauncherFilters(window, &engine, out, false, false, &passed);
        say(passed ? u"文件类型范围：cw:、范围更新、直接选择和多选验证通过"_s : u"文件类型范围验证失败"_s);
        return finish(window, passed && saved);
    }
    if (args.contains(u"--file-metadata"_s)) {
        checkLauncherFilters(window, &engine, out, false);
        saved = checkClipboardInteractions(&engine, out) && saved;
        SearchResults files;
        const QDateTime when(QDate(2024, 3, 5), QTime(14, 32));
        const QDateTime now(QDate(2026, 10, 25), QTime(15, 0));
        const auto stamp = static_cast<std::uint32_t>(when.toSecsSinceEpoch());
        const QString withTime = ResultModel::modifiedText(stamp, now, true);
        const QString withoutTime = ResultModel::modifiedText(stamp, now, false);
        if (withTime == withoutTime || !withTime.contains(QLocale().toString(when.time(), QLocale::ShortFormat)))
            qWarning("preview: older dates lost their modification time");
        for (int i = 0; i < 8; ++i) {
            SearchResult file;
            file.name = u"项目交付与验收报告-%1.pdf"_s.arg(i + 1);
            file.path = u"F:\\项目资料\\2026\\"_s + file.name;
            file.modified = stamp;
            file.size = (8 - i) * 1234567;
            files.append(file);
        }
        results.assign(std::move(files), {});
        results.setShowModifiedTime(true);
        field->setProperty("text", u"文件修改时间"_s);
        settle(window);
        grab(u"date-time"_s);
        window->setProperty("showFileSize", true);
        field->setProperty("text", u"文件大小与修改时间"_s);
        settle(window);
        grab(u"size-and-date"_s);
        window->setProperty("showDate", false);
        field->setProperty("text", u"只显示文件大小"_s);
        settle(window);
        grab(u"size-only"_s);
        window->setProperty("showFileSize", false);
        window->setProperty("sizeOrder", true);
        field->setProperty("text", u"按大小排序"_s);
        settle(window);
        grab(u"size-order"_s);

        // Real delegates/model over edge fixtures: unknown is blank, zero is
        // not, and folders/apps never pretend to have an aggregate size.
        SearchResults edges;
        for (int i = 0; i < 8; ++i)
            edges.append(*results.at(i));
        edges[1].size = 0;
        edges[2].size = -1;
        edges[3].isDir = true;
        edges[4].app = AppKind::Desktop;
        edges[5].modified = 0;
        edges[6].line = 12;
        edges[6].snippet = u"在文档中找到的内容"_s;
        edges[7].name = u"名称很长的项目交付与验收报告-最终确认版本-v3.pdf"_s;
        results.assign(std::move(edges), {});
        auto* list = window->property("resultList").value<QObject*>();
        struct MetadataMode { bool size; bool date; bool sort; };
        const MetadataMode modes[]{{false, true, false}, {true, true, false}, {true, false, false},
            {false, false, false}, {false, false, true}, {false, true, true}};
        for (const int width : {640, 760}) {
            window->setWidth(width);
            for (const auto mode : modes) {
                window->setProperty("showFileSize", mode.size);
                window->setProperty("showDate", mode.date);
                window->setProperty("sizeOrder", mode.sort);
                for (const int current : {-1, 0}) {
                    list->setProperty("currentIndex", current);
                    settle(window, 2);
                    for (int i = 0; i < results.count(); ++i) {
                        QQuickItem* row = visualNamed(window->contentItem(), u"metadataRow-%1"_s.arg(i));
                        QQuickItem* size = row ? visualNamed(row, u"fileSizeLabel"_s) : nullptr;
                        QQuickItem* date = row ? visualNamed(row, u"modifiedLabel"_s) : nullptr;
                        QQuickItem* meta = row ? visualNamed(row, u"resultMetadata"_s) : nullptr;
                        QQuickItem* text = row ? visualNamed(row, u"resultText"_s) : nullptr;
                        if (!size || !date || !meta || !text) {
                            qWarning("preview: missing metadata delegate %d", i);
                            continue;
                        }
                        const QString sizeText = results.data(results.index(i), ResultModel::SizeRole).toString();
                        const QString dateText = results.data(results.index(i), ResultModel::ModifiedRole).toString();
                        const bool sizeVisible = (mode.size || mode.sort) && !sizeText.isEmpty();
                        const bool dateVisible = mode.date && !dateText.isEmpty();
                        if (size->isVisible() != sizeVisible || date->isVisible() != dateVisible
                            || size->property("text").toString() != sizeText || date->property("text").toString() != dateText)
                            qWarning("preview: wrong metadata for row %d", i);
                        if (meta->isVisible() && (text->width() < 0 || text->x() + text->width() + 15 > meta->x()
                            || meta->x() + meta->width() > row->width()))
                            qWarning("preview: metadata overlaps text or leaves row %d", i);
                        // Two lines set on the name's and the folder's baselines (ResultRow):
                        // their boxes may touch, their letters must not. A line's letters
                        // stand on its baseline, no taller than its font.
                        const auto baseline = [](QQuickItem* label) { return label->y() + label->property("baselineOffset").toReal(); };
                        // 密集 (GitHub #352): side by side on one baseline, 12 apart.
                        const bool sideBySide = SystemTheme::uiSize() == u"dense";
                        if (sizeVisible && dateVisible
                            && (sideBySide ? size->x() + size->width() + 12 > date->x() + 0.5
                                           : baseline(date) - baseline(size) < date->property("font").value<QFont>().pixelSize()))
                            qWarning("preview: size and date overlap in row %d", i);
                    }
                }
            }
            grab(u"metadata-edges-%1"_s.arg(width));
        }
        say(u"file metadata: real delegates/model, six display combinations at 640/760px, selected/idle, zero/unknown/folder/app/content checked"_s);
    }
    say(u"renderer D3D11, DPR %1; Qt events only, not a global double-Ctrl gesture"_s.arg(window->devicePixelRatio()));
    return finish(window, saved);
}

} // namespace ws::preview

#pragma optimize("", on)
