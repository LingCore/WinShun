// --preview-results' checks of the search panel: its filters, its gallery, the scope kept, the switches.
#include "Preview.h"
#include "PreviewParts.h"
#include "UiLanguage.h"
#include "NavigationProbe.h"
#include "ForegroundUseProbe.h"
#include "IdleOpenProbe.h"
#include "SavedWindowSize.h"
#include "platform/AllocationTrace.h"
#include "platform/IniStore.h"
#include "BackupFiles.h"
#include "BackupSecrets.h"
#include "AiSettings.h"
#include "App.h"
#include "Clipboard.h"
#include "DiagnosticLog.h"
#include "AppCatalog.h"
#include "History.h"
#include "IndexService.h"
#include "Launcher.h"
#include "PathText.h"
#include "Placement.h"
#include "SystemCatalog.h"
#include "TrayPrograms.h"
#include "platform/WindowSearch.h"
#include "CommandLine.h"
#include "FilePreview.h"
#include "PluginSettings.h"
#include "ResultModel.h"
#include "ThumbnailProvider.h"
#include "Settings.h"
#include "SettingsSyncFiles.h"
#include "Switches.h"
#include "WindowFrame.h"
#include "Query.h"
#include "Host.h"
#include "Secrets.h"
#include "platform/SiteIcons.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/DragOut.h"
#include "platform/Shell.h"
#include "platform/OcrFiles.h"
#include "platform/OcrPackage.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QClipboard>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QInputMethodEvent>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPainter>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QtMath>
#include <QTimer>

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
#include <atomic>
#include <functional>
#include <optional>

// Half the time this file takes to compile went into optimizing it, after every edit. On again at the
// end, where the templates it shares with the rest of the program are made.
#pragma optimize("", off)

using namespace Qt::StringLiterals;

namespace ws::preview {

void checkFileGallery(Launcher& launcher, IndexService& index, SystemCatalog& places, QQmlEngine* engine, const QDir& output)
{
    QTemporaryDir temporary;
    const auto check = [](bool okay, const char* reason) {
        if (!okay) qWarning("file gallery regression: %s", reason);
    };
    // Nothing of the setup is under way while the next is made: the search
    // the launcher was asked for as it was set up (its window, its options)
    // answered, then the files, the window drawn once, the preview; only
    // then is the list asked for the rows looked at here. Made while a
    // search is under way, they would keep its rows from the screen (the
    // GUI thread busy), and the launcher would rightly log them late
    // (Launcher::showRows).
    const auto answered = [&] {
        QElapsedTimer waited;
        waited.start();
        while (launcher.searching() && waited.elapsed() < 2000)
            pump(10);
    };
    answered();
    SearchResults pictures;
    for (int i = 0; i < 18; ++i) {
        const bool portrait = i % 3 == 0;
        QImage image(portrait ? QSize(400, 720) : QSize(960, 540), QImage::Format_RGB32);
        image.fill(QColor::fromHsl((i * 39) % 360, 110, 150));
        QPainter painter(&image);
        painter.setPen(QPen(Qt::white, 8));
        painter.drawRect(image.rect().adjusted(30, 30, -30, -30));
        painter.setFont(QFont(u"Segoe UI"_s, 72));
        painter.drawText(image.rect(), Qt::AlignCenter, QString::number(i + 1));
        painter.end();
        const QString path = temporary.filePath(u"测试照片_%1.png"_s.arg(i + 1, 2, 10, QLatin1Char('0')));
        check(image.save(path), "could not create isolated image");
        pictures.append(SearchResult{.name = QFileInfo(path).fileName(), .path = QDir::toNativeSeparators(path),
            .modified = static_cast<FileTime>(QDateTime::currentSecsSinceEpoch())});
    }
    {
        const auto files = index.index();
        const auto lock = files->writeLock();
        const auto root = files->addRoot(QDir::toNativeSeparators(temporary.path()).toStdString());
        for (const SearchResult& picture : pictures) {
            if (!picture.name.endsWith(u".png"))
                continue;
            const auto id = files->add(root, picture.name.toStdString(), 0);
            files->setModified(id, picture.modified);
            files->setSize(id, packSize(QFileInfo(picture.path).size()));
        }
    }
    ClipStore store(temporary.filePath(u"clipboard"_s));
    check(store.open(QDateTime::currentMSecsSinceEpoch()), "could not open isolated clipboard");
    ClipboardWatcher watcher({}, {});
    Clipboard clipboard(&store, &watcher);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"Main"_s);
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"launcher"_s, QVariant::fromValue(&launcher)}, {u"clipboard"_s, QVariant::fromValue(&clipboard)},
        {u"frame"_s, QVariant::fromValue(&frame)}, {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window) { qWarning().noquote() << "gallery main:" << component.errorString(); return; }
    window->create();
    window->resize(1200, 680);
    launcher.setWindow(window);
    frame.setWindow(window);
    placement.setWindow(window);
    showOffScreen(window);
    settle(window); // drawn once, and what showing it asked for answered
    answered();
    FilePreview filePreview;
    WindowFrame previewFrame(false);
    std::unique_ptr<QObject> previewObject;
    const QString previewState = temporary.filePath(u"preview-state.ini"_s); // SavedWindowSize: this run's only
    engine->addImageProvider(u"preview"_s, filePreview.imageProvider());
    auto& panelPreview = *launcher.contentPane()->filePreview();
    engine->addImageProvider(u"panepreview"_s, panelPreview.imageProvider());
    filePreview.setBuiltInOnly(true);
    filePreview.setLauncherWindow(window);
    filePreview.setWindowFactory([&]() -> QQuickWindow* {
        QQmlComponent previewComponent(engine, u"WinShun"_s, u"PreviewWindow"_s);
        previewObject.reset(previewComponent.createWithInitialProperties({
            {u"preview"_s, QVariant::fromValue(&filePreview)}, {u"frame"_s, QVariant::fromValue(&previewFrame)}}));
        auto* previewWindow = qobject_cast<QQuickWindow*>(previewObject.get());
        if (previewWindow) {
            // As App::createPreviewWindow: its edges size it, the size kept.
            previewWindow->create();
            previewFrame.setWindow(previewWindow);
            previewFrame.setResizable(true);
            auto* size = new SavedWindowSize(previewState, u"Preview"_s, previewWindow);
            size->setOwnerPlaced(true);
            size->setWindow(previewWindow);
            QObject::connect(size, &SavedWindowSize::chosenChanged, &filePreview, [&filePreview, size] { filePreview.setUserSize(size->chosen()); });
            filePreview.setUserSize(size->chosen());
        }
        return previewWindow;
    });
    launcher.setPreview(&filePreview);
    launcher.setPanel(true);
    launcher.chooseFileType(1);
    launcher.setQuery(u"测试照片"_s);
    QElapsedTimer timeout;
    timeout.start();
    while (launcher.searching() && timeout.elapsed() < 2000)
        pump(10);
    check(!launcher.searching() && launcher.results()->count() == 18,
        "real image search did not produce the gallery rows");
    if (auto* field = visualNamed(window->contentItem(), u"panelSearchField"_s))
        field->setProperty("text", u"测试照片"_s);
    checkPreviewPlacement(launcher, window, filePreview, &output);
    checkSearchMenuKeys(launcher, places, window, filePreview, output);
    checkFolderSteps(launcher, index, window, output);
    checkDialogSearchKeys(index, engine, output);
    // The panel's list shows the pictures' thumbnails too, as the search box's rows.
    {
        const auto shown = [&] {
            auto* item = visualNamed(window->contentItem(), u"panelThumbnail"_s);
            return item && item->isVisible() && item->property("ready").toBool();
        };
        QElapsedTimer wait;
        wait.start();
        while (!shown() && wait.elapsed() < 3000)
            pump(50);
        settle(window);
        check(shown(), "the panel's list shows no picture thumbnail");
        check(saveGrab(window, output.filePath(u"files-list-thumbnails.png"_s)), "could not render the panel's list");
    }
    launcher.setGallery(true);
    settle(window);
    pump(1200);
    settle(window);
    auto* grid = visualNamed(window->contentItem(), u"panelGallery"_s);
    check(grid && grid->property("count").toInt() == 18, "production model not displayed");
    if (auto* image = visualNamed(window->contentItem(), u"fileGalleryThumbnail"_s)) {
        const qreal longest = std::max(image->implicitWidth(), image->implicitHeight());
        check(longest >= 128, "large previews reused a small list thumbnail");
    } else check(false, "gallery thumbnail missing");
    check(saveGrab(window, output.filePath(u"files-large-icons.png"_s)), "could not render the gallery");
    // The big pictures have no column headers: the footer's chips order
    // the panel, and say what its order is (GitHub #483).
    {
        QQuickItem* order = visualNamed(window->contentItem(), u"footerOrder"_s);
        const auto current = [&] { return order ? order->property("current").toInt() : -1; };
        const auto lastLabel = [&] {
            QVariant labels = order ? order->property("labels") : QVariant();
            if (labels.canConvert<QJSValue>())
                labels = labels.value<QJSValue>().toVariant();
            return labels.toStringList().value(3);
        };
        check(order && order->isVisible() && current() == Launcher::BestMatch, "the big pictures have no order chips in the footer");
        if (order) {
            // The second chip, clicked: the newest first, as the 修改时间 header's first click.
            const QPointF at = order->mapToScene({order->width() * 0.45, order->height() / 2});
            QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, {});
            QCoreApplication::sendEvent(window, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at), Qt::LeftButton, {}, {});
            QCoreApplication::sendEvent(window, &release);
            pump(150);
        }
        check(launcher.panelSortKey() == int(SortKey::Modified) && launcher.panelSortDescending() && current() == Launcher::NewestFirst,
            "a click on the footer's second chip did not put the newest pictures first");
        settle(window);
        check(saveGrab(window, output.filePath(u"files-large-icons-order.png"_s)), "could not render the gallery's order chips");
        launcher.switchOrder(); // Ctrl+S: the chips follow
        check(launcher.panelSortChoice() == Launcher::OldestFirst && current() == Launcher::OldestFirst, "Ctrl+S did not move the gallery's chip");
        launcher.choosePanelSort(Launcher::LargestFirst);
        check(launcher.panelSortKey() == int(SortKey::Size) && launcher.panelSortDescending() && current() == 3 && lastLabel() == u"大在前",
            "the largest first, from the menu, is not named in the last chip");
        launcher.sortBy(int(SortKey::Name));
        launcher.sortBy(int(SortKey::Name)); // a header clicked twice in the list: z to a, which no chip has
        check(launcher.panelSortChoice() == -1 && current() == 3 && lastLabel() == u"名称倒序", "a header's order no chip has is not named in the last chip");
        launcher.setGallery(false);
        settle(window);
        check(order && !order->isVisible(), "the panel's list has the chips as well as its headers");
        launcher.choosePanelSort(Launcher::BestMatch);
        launcher.setGallery(true);
        settle(window);
        pump(300);
        check(current() == Launcher::BestMatch && launcher.results()->count() == 18, "the gallery did not come back as ranked");
        say(u"gallery order: the footer's chips set and show the panel's order"_s);
    }
    if (grid) {
        const auto key = [&](int code, Qt::KeyboardModifiers modifiers = {}, const QString& text = {}) {
            QKeyEvent event(QEvent::KeyPress, code, modifiers, text);
            QCoreApplication::sendEvent(window, &event);
        };
        auto* field = visualNamed(window->contentItem(), u"panelSearchField"_s);
        check(field != nullptr, "production search field missing");
        if (field) {
            field->forceActiveFocus();
            grid->setProperty("currentIndex", 0);
            const QString typed = launcher.query();
            launcher.setPreviewHotkey(u"Alt+P"_s);
            key(Qt::Key_P, Qt::AltModifier);
            check(launcher.panelPreviewOpen() && !filePreview.isOpen(), "default preview key did not open the preview inside the panel");
            key(Qt::Key_P, Qt::AltModifier);
            check(!launcher.panelPreviewOpen(), "default preview key did not close the preview");
            launcher.setPreviewHotkey(u"Space"_s);
            QInputMethodEvent composing(u"shi"_s, {});
            QCoreApplication::sendEvent(field, &composing);
            check(field->property("preeditText").toString() == u"shi", "IME preedit fixture did not reach the search field");
            key(Qt::Key_Space, {}, u" "_s);
            check(!launcher.panelPreviewOpen(), "preview stole Space during IME composition");
            QInputMethodEvent ended;
            QCoreApplication::sendEvent(field, &ended);
            launcher.setQuery(typed);
            timeout.restart();
            while (launcher.searching() && timeout.elapsed() < 2000)
                pump(10);
            key(Qt::Key_Space, {}, u" "_s);
            check(!launcher.panelPreviewOpen() && launcher.query() == typed + u' ', "Space right after typing did not type a space");
            launcher.setQuery(typed);
            timeout.restart();
            while (launcher.searching() && timeout.elapsed() < 2000)
                pump(10);
            key(Qt::Key_Up); // the selection was moved: Space is the preview key now
            key(Qt::Key_Space, {}, u" "_s);
            check(launcher.panelPreviewOpen() && launcher.query() == typed, "Space did not preview without changing the query");
            QKeyEvent repeat(QEvent::KeyPress, Qt::Key_Space, {}, u" "_s, true);
            QCoreApplication::sendEvent(window, &repeat);
            check(launcher.panelPreviewOpen(), "holding the preview key repeatedly toggled the window");
            settle(window, 1);
            QElapsedTimer loaded;
            loaded.start();
            while ((panelPreview.reading() || panelPreview.kind() == FilePreview::Loading) && loaded.elapsed() < 3000)
                pump(10);
            check(panelPreview.kind() == FilePreview::Picture, "preview did not decode the actual selected file");
            check(saveGrab(window, output.filePath(u"preview-space.png"_s)), "could not render the preview inside the panel");
            key(Qt::Key_Space, {}, u" "_s);
            check(!launcher.panelPreviewOpen(), "Space did not close the preview");
            key(Qt::Key_Space, Qt::ShiftModifier, u" "_s);
            check(!launcher.panelPreviewOpen() && launcher.query() == typed + u' ', "Shift+Space did not preserve multiword search input");
            launcher.setQuery(typed);
            timeout.restart();
            while (launcher.searching() && timeout.elapsed() < 2000)
                pump(10);
            launcher.setPreviewHotkey(u"Ctrl+Shift+P"_s);
            key(Qt::Key_P, Qt::AltModifier);
            check(!launcher.panelPreviewOpen(), "old preview key remained active after reassignment");
            key(Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier);
            check(!launcher.panelPreviewOpen(), "preview accepted additional modifiers");
            key(Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
            check(launcher.panelPreviewOpen(), "custom preview chord did not open the preview");
            key(Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
            launcher.setPreviewHotkey({});
            key(Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
            check(!launcher.panelPreviewOpen(), "clearing the shortcut did not disable it");
            launcher.setPreviewHotkey(u"Alt+P"_s);
            say(u"preview hotkeys: production Main.qml + in-panel FilePreview; default, Space, IME preedit, repeat, Shift+Space, reassignment, modifiers, disabled"_s);
            key(Qt::Key_Down);
            const int row = grid->property("currentIndex").toInt();
            check(row == grid->property("columns").toInt(), "Down did not navigate a grid row");
            key(Qt::Key_Right);
            check(grid->property("currentIndex").toInt() == row + 1, "Right did not navigate a grid column");
            key(Qt::Key_O, Qt::ControlModifier);
            check(window->property("menuOpen").toBool(), "Ctrl+O did not open the gallery row's menu");
            key(Qt::Key_Left);
            check(!window->property("menuOpen").toBool() && grid->property("currentIndex").toInt() == row + 1,
                "Left did not return from the menu to the same gallery row");
            key(Qt::Key_Right, Qt::ShiftModifier);
            check(launcher.results()->selectedCount() == 2, "Shift+Right did not select a range");
            key(Qt::Key_Z, {}, u"z"_s);
            check(launcher.query().endsWith(u'z') && field->hasActiveFocus(), "typing from the grid did not resume search");
            launcher.setQuery(u"测试照片"_s);
            timeout.restart();
            while (launcher.searching() && timeout.elapsed() < 2000)
                pump(10);
            // A middle click previews that tile and opens nothing; an open preview follows the mouse after a moment,
            // and the arrow keys bring it back to the current tile.
            const auto tile = [&](int i) {
                QQuickItem* item = nullptr;
                QMetaObject::invokeMethod(grid, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, item), Q_ARG(int, i));
                return item;
            };
            const auto mouse = [&](int i, QEvent::Type type, Qt::MouseButton button) {
                QQuickItem* item = tile(i);
                if (!item) { check(false, "gallery tile missing"); return; }
                const QPointF at = item->mapToScene(QPointF(item->width() / 2 + (type == QEvent::MouseMove ? 3 : 0), item->height() / 2));
                QMouseEvent event(type, at, window->mapToGlobal(at.toPoint()), button,
                                  type == QEvent::MouseButtonPress ? button : Qt::NoButton, {});
                QCoreApplication::sendEvent(window, &event);
            };
            const auto middleClick = [&](int i) {
                mouse(i, QEvent::MouseButtonPress, Qt::MiddleButton);
                mouse(i, QEvent::MouseButtonRelease, Qt::MiddleButton);
            };
            grid->setProperty("currentIndex", 0);
            const QString before = launcher.query();
            middleClick(2);
            settle(window, 1);
            check(launcher.panelPreviewOpen() && panelPreview.isShowing(launcher.results()->pathAt(2))
                    && grid->property("currentIndex").toInt() == 2 && launcher.query() == before,
                "middle click did not preview its tile");
            mouse(3, QEvent::MouseMove, Qt::NoButton);
            pump(60);
            check(panelPreview.isShowing(launcher.results()->pathAt(2)), "the preview followed the mouse before its moment passed");
            pump(250);
            check(panelPreview.isShowing(launcher.results()->pathAt(3)) && grid->property("currentIndex").toInt() == 2,
                "hovering a tile did not show it in the open preview");
            key(Qt::Key_Left);
            check(grid->property("currentIndex").toInt() == 1 && panelPreview.isShowing(launcher.results()->pathAt(1)),
                "an arrow key did not bring the preview back to the current tile");
            middleClick(1);
            check(!launcher.panelPreviewOpen(), "middle click on the shown tile did not close the preview");
            mouse(3, QEvent::MouseMove, Qt::NoButton);
            pump(250);
            check(!launcher.panelPreviewOpen(), "hovering opened a closed preview");
            say(u"preview mouse: middle click toggles, hover follows after 100 ms, arrows return to the current tile"_s);
            // Text: dragging picks across lines instead of flicking, wheel still scrolls.
            {
                QFile text(temporary.filePath(u"lines.txt"_s));
                check(text.open(QIODevice::WriteOnly), "could not create the text fixture");
                for (int i = 1; i <= 600; ++i)
                    text.write(QStringLiteral("line %1 alpha beta gamma\n").arg(i).toUtf8());
                text.close();
                filePreview.show({.path = QDir::toNativeSeparators(text.fileName()), .name = u"lines.txt"_s});
                timeout.restart();
                while ((filePreview.reading() || filePreview.kind() != FilePreview::Text) && timeout.elapsed() < 3000)
                    pump(10);
                pump(200);
                auto* previewWindow = qobject_cast<QQuickWindow*>(filePreview.window());
                auto* lines = previewWindow ? visualNamed(previewWindow->contentItem(), u"previewTextLines"_s) : nullptr;
                auto* picker = previewWindow ? visualNamed(previewWindow->contentItem(), u"previewTextPicker"_s) : nullptr;
                check(filePreview.kind() == FilePreview::Text && lines && picker, "text preview did not show the file");
                if (lines && picker) {
                    const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButtons buttons) {
                        QMouseEvent event(type, at, previewWindow->mapToGlobal(at.toPoint()), Qt::LeftButton, buttons, {});
                        QCoreApplication::sendEvent(previewWindow, &event);
                    };
                    const QPointF origin = picker->mapToScene(QPointF(0, 0));
                    const qreal top = lines->property("contentY").toReal();
                    send(QEvent::MouseButtonPress, origin + QPointF(150, 12), Qt::LeftButton);
                    send(QEvent::MouseMove, origin + QPointF(150, 60), Qt::LeftButton);
                    send(QEvent::MouseMove, origin + QPointF(200, 100), Qt::LeftButton);
                    send(QEvent::MouseButtonRelease, origin + QPointF(200, 100), Qt::NoButton);
                    pump(50);
                    const QString picked = filePreview.selectedText();
                    check(picked.startsWith(u"line 1") || picked.contains(u"alpha"), "dragging in the text did not pick any");
                    check(picked.count(u'\n') >= 2 && picked.contains(u"line 2 "), "the pick did not run across lines");
                    check(lines->property("contentY").toReal() == top, "dragging in the text moved it");
                    const QPointF over = origin + QPointF(150, 60);
                    QWheelEvent wheel(over, previewWindow->mapToGlobal(over.toPoint()), {}, QPoint(0, -240), Qt::NoButton, {}, Qt::NoScrollPhase, false);
                    QCoreApplication::sendEvent(previewWindow, &wheel);
                    pump(50);
                    check(lines->property("contentY").toReal() > top, "the wheel did not scroll the text");
                    filePreview.close();
                    check(filePreview.selectedText().isEmpty(), "the pick stayed after the preview closed");
                }
            }
            // Drawings and layered pictures (GitHub #297): an Illustrator
            // file by its PDF part, a Photoshop one by its flattened picture,
            // drawn in the document reader's process and shown as pictures
            // (fitted, the wheel zooms). A small drawing on a large artboard
            // comes without the empty paper. --preview-file <path>: that
            // file too, for a look at a real one.
            {
                QTemporaryDir drawings; // of their own: the folder listed keeps its rows
                check(drawings.isValid(), "could not create a folder for the drawings");
                const auto showDrawn = [&](const QString& path, const char* grab) -> QSize {
                    // The launcher's selected row may take the preview back
                    // once (the preview follows it, and a row under the
                    // pointer after 100 ms): shown again then, until it stays.
                    const QString native = QDir::toNativeSeparators(path);
                    timeout.restart();
                    for (;;) {
                        if (!filePreview.isShowing(native))
                            filePreview.show({.path = native, .name = QFileInfo(path).fileName()});
                        pump(10);
                        if (timeout.elapsed() >= 15000)
                            break;
                        if (filePreview.isShowing(native) && !filePreview.reading()) {
                            pump(300);
                            if (filePreview.isShowing(native))
                                break;
                        }
                    }
                    if (filePreview.window())
                        check(saveGrab(filePreview.window(), output.filePath(QString::fromLatin1(grab))), "could not render a drawn preview");
                    return filePreview.kind() == FilePreview::Picture ? filePreview.imageSize() : QSize();
                };
                const auto big = [](QByteArray& to, quint64 value, int size) {
                    for (int i = size - 1; i >= 0; --i)
                        to.append(static_cast<char>(value >> (8 * i)));
                };
                // 320 x 200, RGB, raw: red grows to the right, green down.
                QByteArray psd("8BPS");
                big(psd, 1, 2);
                psd.append(6, '\0');
                big(psd, 3, 2);
                big(psd, 200, 4);
                big(psd, 320, 4);
                big(psd, 8, 2);
                big(psd, 3, 2);
                big(psd, 0, 4);
                big(psd, 0, 4);
                big(psd, 0, 4);
                big(psd, 0, 2);
                for (int plane = 0; plane < 3; ++plane) {
                    for (int y = 0; y < 200; ++y) {
                        for (int x = 0; x < 320; ++x)
                            psd.append(static_cast<char>(plane == 0 ? x * 255 / 319 : plane == 1 ? y * 255 / 199 : 64));
                    }
                }
                QFile psdFile(drawings.filePath(u"layers.psd"_s));
                check(psdFile.open(QIODevice::WriteOnly) && psdFile.write(psd) == psd.size(), "could not create the .psd fixture");
                psdFile.close();
                const QSize psdSize = showDrawn(psdFile.fileName(), "preview-psd.png");
                check(psdSize == QSize(320, 200), "a .psd was not shown as its picture");
                check(filePreview.summary().contains(u"320 × 200"), "a .psd's summary lacks its size");
                // A bag 60 x 150 points in the middle of a sheet 2400 x 1700.
                const std::string content = "0.29 0.33 0.19 rg 1170 775 60 150 re f";
                const std::vector<std::string> objects {"<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
                    "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 2400 1700] /Contents 4 0 R >>",
                    "<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + content + "\nendstream"};
                std::string pdf = "%PDF-1.4\n";
                std::vector<std::size_t> offsets;
                for (std::size_t i = 0; i < objects.size(); ++i) {
                    offsets.push_back(pdf.size());
                    pdf += std::to_string(i + 1) + " 0 obj\n" + objects[i] + "\nendobj\n";
                }
                const std::size_t xref = pdf.size();
                pdf += "xref\n0 5\n0000000000 65535 f \n";
                for (const std::size_t o : offsets) {
                    char line[24];
                    std::snprintf(line, sizeof line, "%010zu 00000 n \n", o);
                    pdf += line;
                }
                pdf += "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n" + std::to_string(xref) + "\n%%EOF\n";
                QFile aiFile(drawings.filePath(u"bag.ai"_s));
                check(aiFile.open(QIODevice::WriteOnly) && aiFile.write(pdf.data(), static_cast<qint64>(pdf.size())) > 0,
                    "could not create the .ai fixture");
                aiFile.close();
                const QSize aiSize = showDrawn(aiFile.fileName(), "preview-ai.png");
                // The bag and a little paper: tall, not the sheet's wide shape, and large.
                check(!aiSize.isEmpty() && aiSize.height() > aiSize.width() && aiSize.height() >= 1000,
                    "an .ai was not shown as its drawing without the empty artboard");
                // One that is no PDF (Illustrator 8 and before) is not a picture: it goes on as before.
                QFile oldFile(drawings.filePath(u"old.ai"_s));
                check(oldFile.open(QIODevice::WriteOnly) && oldFile.write("%!PS-Adobe-3.0\n%%Creator: Adobe Illustrator(R) 8.0\n") > 0,
                    "could not create the old .ai fixture");
                oldFile.close();
                check(showDrawn(oldFile.fileName(), "preview-ai-old.png").isEmpty() && filePreview.kind() != FilePreview::Loading,
                    "an .ai without a PDF part did not fall back");
                say(u"drawn previews: .psd %1x%2, .ai %3x%4 (sheet 2400x1700), old .ai falls back"_s.arg(psdSize.width())
                        .arg(psdSize.height()).arg(aiSize.width()).arg(aiSize.height()));
                if (const QString real = valueAfter(QCoreApplication::arguments(), u"--preview-file"); !real.isEmpty()) {
                    const QSize size = showDrawn(real, "preview-file.png");
                    say(u"--preview-file %1: kind %2, picture %3x%4, %5"_s.arg(real).arg(int(filePreview.kind())).arg(size.width())
                            .arg(size.height()).arg(filePreview.summary()));
                }
                filePreview.close();
            }
            // Colours (GitHub #291): code, data and Markdown by the kind of
            // file, the words searched for marked, the first of them in sight.
            {
                const auto showText = [&](const QString& name, const QByteArray& content, const QStringList& words) -> QQuickWindow* {
                    QFile file(temporary.filePath(name));
                    check(file.open(QIODevice::WriteOnly), "could not create a fixture for the colours");
                    file.write(content);
                    file.close();
                    const QString native = QDir::toNativeSeparators(file.fileName());
                    const QString before = filePreview.path();
                    const bool textBefore = !filePreview.reading() && filePreview.kind() == FilePreview::Text && before != native;
                    filePreview.show({.path = native, .name = name, .words = words});
                    // GitHub #186: the text on the screen stays there, under its
                    // own name, until this file's is read: no empty window between.
                    if (textBefore)
                        check(filePreview.reading() && filePreview.kind() == FilePreview::Text && filePreview.path() == before
                                && filePreview.isShowing(native),
                            "the text before it did not stay on the screen while the next file was read");
                    timeout.restart();
                    while ((filePreview.reading() || filePreview.kind() != FilePreview::Text || !filePreview.isShowing(native))
                        && timeout.elapsed() < 3000)
                        pump(10);
                    check(filePreview.path() == native, "the file read is not the one in the preview's header");
                    pump(300);
                    return qobject_cast<QQuickWindow*>(filePreview.window());
                };
                const auto kindsOf = [&](int row) {
                    QList<int> kinds;
                    const QList<int> spans = filePreview.spansAt(row);
                    for (qsizetype i = 2; i < spans.size(); i += 3)
                        kinds.append(spans[i]);
                    return kinds;
                };
                QByteArray code = "// A sample: comments, keywords, strings, numbers.\n#include <vector>\n\n"
                                  "/* A block comment\n   over two lines. */\nnamespace demo {\n\n"
                                  "constexpr int kLimit = 0x40; // how many\n\n"
                                  "bool contains(const std::vector<int>& values, int wanted)\n{\n"
                                  "    for (const int value : values) {\n        if (value == wanted)\n            return true;\n    }\n"
                                  "    return false;\n}\n\nconst char* name() { return \"Win\\\"shun\"; }\n\n";
                for (int i = 0; i < 60; ++i)
                    code += "int filler" + QByteArray::number(i) + "() { return " + QByteArray::number(i) + "; }\n";
                code += "\n// The needle is down here, far below the first screen.\nint needle() { return 42; }\n} // namespace demo\n";
                QQuickWindow* shown = showText(u"sample.cpp"_s, code, {u"needle"_s});
                auto* lines = shown ? visualNamed(shown->contentItem(), u"previewTextLines"_s) : nullptr;
                check(filePreview.kind() == FilePreview::Text && lines, "the code did not show as text");
                check(kindsOf(0) == QList<int> {0} && kindsOf(7).contains(3) && kindsOf(7).contains(4) && kindsOf(7).contains(2),
                    "the code's first lines have no colours (comment; keyword, type, number)");
                check(kindsOf(4) == QList<int> {0}, "the second line of a block comment is not a comment");
                check(filePreview.firstMarkRow() > 60 && filePreview.marksAt(filePreview.firstMarkRow()).size() == 2,
                    "the word searched for was not found in the text");
                check(lines && lines->property("contentY").toReal() > lines->property("originY").toReal(),
                    "the first line with the word searched for was not brought into sight");
                if (shown)
                    check(saveGrab(shown, output.filePath(u"preview-code.png"_s)), "could not save the code's picture");
                // The words searched for have a marker's fill under them, and
                // the first one's line a band across the card (GitHub #482).
                const auto filled = [&](QQuickWindow* in) {
                    const QImage grab = in ? in->grabWindow() : QImage();
                    const QRgb fill = lines ? lines->property("markFill").value<QColor>().rgb() : 0;
                    int count = 0;
                    for (int y = 0; y < grab.height(); ++y) {
                        for (int x = 0; x < grab.width(); ++x)
                            count += (grab.pixel(x, y) & 0xFFFFFF) == (fill & 0xFFFFFF);
                    }
                    return count;
                };
                const auto band = [&](int row) {
                    QQuickItem* item = nullptr;
                    if (lines)
                        QMetaObject::invokeMethod(lines, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, item), Q_ARG(int, row));
                    const QQuickItem* first = item ? item->childItems().value(0) : nullptr;
                    return first && first->isVisible();
                };
                const int codeFill = filled(shown);
                check(codeFill > 200, "the word searched for has no marker's fill in the code");
                check(band(filePreview.firstMarkRow()) && !band(filePreview.firstMarkRow() - 1), "the first match's line has no band, or its neighbour has one");
                const QByteArray markdown = QString::fromUtf8(
                    "# 使用说明\n\n这是一段**很重要**的话，也有 *轻一点* 的，还有 `inline code` 和 [链接](https://example.com)。\n\n"
                    "## 第二章 安装\n\n- 第一步：下载\n- [x] 第二步：安装\n1. 有序的一项\n\n> 引用的一句话\n\n"
                    "```powershell\n# 这不是标题\nGet-ChildItem -Recurse\n```\n\n### 更深的标题\n\n普通的一行，带 chapter 这个词。\n").toUtf8();
                shown = showText(u"sample.md"_s, markdown, {u"chapter"_s});
                check(kindsOf(0).contains(7) && kindsOf(4).contains(8) && kindsOf(13) == QList<int> {12},
                    "Markdown's headings and fenced code are not told");
                // After a long file scrolled down, the rows are this file's (rows kept for reuse told the last one's).
                lines = shown ? visualNamed(shown->contentItem(), u"previewTextLines"_s) : nullptr;
                QQuickItem* firstRow = nullptr;
                if (lines)
                    QMetaObject::invokeMethod(lines, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, firstRow), Q_ARG(int, 0));
                check(firstRow && firstRow->property("content").toString() == QString::fromUtf8("# 使用说明"),
                    "the rows show the last file's text");
                if (shown)
                    check(saveGrab(shown, output.filePath(u"preview-markdown.png"_s)), "could not save Markdown's picture");
                const QByteArray json = "{\n  \"name\": \"Win顺\",\n  \"version\": 24,\n  \"plugins\": [\"ocr\", \"rename\"],\n  \"enabled\": true,\n  \"note\": null\n}\n";
                shown = showText(u"sample.json"_s, QString::fromUtf8(json).toUtf8(), {});
                check(kindsOf(1).contains(5) && kindsOf(2).contains(2) && kindsOf(4).contains(4), "JSON's keys, numbers and constants are not told");
                check(filePreview.firstMarkRow() < 0, "words marked with none searched for");
                check(filled(shown) == 0, "a marker's fill with no word searched for");
                if (shown)
                    check(saveGrab(shown, output.filePath(u"preview-json.png"_s)), "could not save JSON's picture");
                // The word inside a string of its own colour (GitHub #482).
                const QByteArray settingsJson = "[\n  {\n    \"SchemaVersion\": 5,\n    \"Name\": \"openai-compatible\",\n"
                                                "    \"UserConfigurationId\": \"magpie\",\n    \"IsApiKeyAvailable\": true,\n"
                                                "    \"Models\": [\n      { \"Id\": \"magpie-flash\", \"MaxInputTokens\": 1024000 }\n    ]\n  }\n]\n";
                shown = showText(u"models.json"_s, settingsJson, {u"magpie"_s});
                lines = shown ? visualNamed(shown->contentItem(), u"previewTextLines"_s) : nullptr;
                const int jsonFill = filled(shown);
                check(filePreview.firstMarkRow() == 4 && jsonFill > 200 && band(4) && !band(7),
                    "the word in a JSON string is not marked, or the band is not on the first match's line alone");
                if (shown)
                    check(saveGrab(shown, output.filePath(u"preview-json-match.png"_s)), "could not save the marked JSON's picture");
                say(u"preview marks: %1 px of fill in the code, %2 in the JSON"_s.arg(codeFill).arg(jsonFill));
                // A plain text file: no colours of its own, the words still marked.
                shown = showText(u"plain.txt"_s, "int x = 1; // not code\nthe chapter here\n", {u"chapter"_s});
                check(kindsOf(0).isEmpty() && filePreview.firstMarkRow() == 1, "a plain text file got colours, or lost its marks");
                filePreview.close();
                say(u"preview colours: code, Markdown, JSON by the file's kind; searched words marked and scrolled to"_s);
            }
            // A file whose place does not answer (GitHub #307: the preview
            // stayed at 正在读取… for good, for every file after it too). The
            // reading thread is left to that file and the next one is read
            // on another; the window says the place may not be answering.
            {
                const auto fixture = [&](const QString& name) {
                    QFile file(temporary.filePath(name));
                    check(file.open(QIODevice::WriteOnly) && file.write("# A chapter\n\nSome text.\n") > 0, "could not create a fixture for the stalled reading");
                    file.close();
                    return QDir::toNativeSeparators(file.fileName());
                };
                const QString stuck = fixture(u"stuck.md"_s);
                const QString fine = fixture(u"fine.md"_s);
                std::atomic<bool> answer {false};
                std::atomic<int> held {0};
                const int warned = g_warnings; // the log's two lines of it, wanted here
                FilePreview::setReadProbe([&](const QString& path) {
                    if (path.compare(stuck, Qt::CaseInsensitive) != 0)
                        return;
                    ++held;
                    while (!answer.load())
                        ::Sleep(10);
                    --held;
                });
                // Shown until `done` or `ms` passed (the launcher's row may take the preview back once).
                const auto showUntil = [&](const QString& path, int ms, const std::function<bool()>& done) {
                    timeout.restart();
                    do {
                        if (!filePreview.isShowing(path))
                            filePreview.show({.path = path, .name = QFileInfo(path).fileName()});
                        pump(10);
                    } while (!(filePreview.isShowing(path) && done()) && timeout.elapsed() < ms);
                    return filePreview.isShowing(path) && done();
                };
                check(!showUntil(stuck, 2300, [&] { return !filePreview.reading(); }) && filePreview.slow() && filePreview.kind() == FilePreview::Loading,
                    "a file that does not read is not shown as being read");
                check(!filePreview.stalled(), "a file is said not to answer within its first seconds");
                check(showUntil(fine, 2000, [&] { return !filePreview.reading() && filePreview.kind() == FilePreview::Text; }),
                    "after a file that does not read, the next one is not shown");
                check(held.load() == 1, "the file that does not read was asked for again behind itself");
                // Back on it: seconds later the window says so (and the log where it stands).
                check(showUntil(stuck, 6500, [&] { return filePreview.stalled(); }) && filePreview.kind() == FilePreview::Loading,
                    "a file that does not read for seconds is not said to be one");
                if (filePreview.window())
                    check(saveGrab(filePreview.window(), output.filePath(u"preview-stalled.png"_s)), "could not save the stalled preview's picture");
                // It answers at last: shown, and nothing said of waiting any more.
                answer = true;
                check(showUntil(stuck, 2000, [&] { return !filePreview.reading() && filePreview.kind() == FilePreview::Text; }) && !filePreview.slow() && !filePreview.stalled(),
                    "a file that answered at last is not shown");
                timeout.restart();
                while (held.load() > 0 && timeout.elapsed() < 2000)
                    pump(10);
                FilePreview::setReadProbe({});
                // Where the reading stood is in the log, for a report: the
                // thread left to the file, and the wait of seconds (twice
                // the first where the launcher's row took the preview back).
                check(g_warnings - warned >= 2, "the log does not tell of the file that did not read");
                g_warnings = warned;
                check(showUntil(fine, 2000, [&] { return !filePreview.reading() && filePreview.kind() == FilePreview::Text; }), "the threads freed do not read the next file");
                filePreview.close();
                say(u"preview of a file that does not read: the next file shown on another thread, the wait said after seconds"_s);
            }
        }
        const auto click = [&](QQuickItem* item) {
            if (!item) { check(false, "click target missing"); return; }
            const QPointF at = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
            QMouseEvent press(QEvent::MouseButtonPress, at, window->mapToGlobal(at.toPoint()), Qt::LeftButton, Qt::LeftButton, {});
            QMouseEvent release(QEvent::MouseButtonRelease, at, window->mapToGlobal(at.toPoint()), Qt::LeftButton, {}, {});
            QCoreApplication::sendEvent(window, &press);
            QCoreApplication::sendEvent(window, &release);
        };
        const auto pressKey = [&](int code) {
            if (code == Qt::Key_F2) { // taken by the search field in use
                auto* panelField = visualNamed(window->contentItem(), u"panelSearchField"_s);
                auto* field = panelField && panelField->isVisible() ? panelField : visualNamed(window->contentItem(), u"searchField"_s);
                if (field)
                    field->forceActiveFocus();
            }
            QKeyEvent down(QEvent::KeyPress, code, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &down);
            QKeyEvent up(QEvent::KeyRelease, code, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &up);
            pump(60);
        };
        // GitHub #335: the rename box beside the current row's name, never
        // over it (a delegate without nameTop/nameBottom is one line), and
        // inside the list.
        const auto renameBesideName = [&](QObject* list) {
            auto* box = visualNamed(window->contentItem(), u"renameBox"_s);
            auto* listItem = qobject_cast<QQuickItem*>(list);
            auto* item = list ? list->property("currentItem").value<QQuickItem*>() : nullptr;
            if (!box || !box->isVisible() || !item || !listItem)
                return false;
            const QVariant top = item->property("nameTop");
            const QVariant bottom = item->property("nameBottom");
            const qreal nameTop = item->mapToScene(QPointF(0, top.isValid() ? top.toReal() : 0)).y();
            const qreal nameBottom = item->mapToScene(QPointF(0, bottom.isValid() ? bottom.toReal() : item->height())).y();
            const qreal boxTop = box->mapToScene(QPointF(0, 0)).y();
            const qreal boxBottom = boxTop + box->height();
            const qreal listTop = listItem->mapToScene(QPointF(0, 0)).y();
            const qreal listBottom = listTop + listItem->height();
            // Where the row says where its name starts, the box's text starts there too.
            const QVariant left = item->property("nameLeft");
            const bool aligned = !left.isValid()
                || std::abs(item->mapToScene(QPointF(left.toReal(), 0)).x()
                       - box->mapToScene(QPointF(box->property("textInset").toReal(), 0)).x()) <= 1;
            // Within its row or tile across, not over the next tile.
            const qreal boxLeft = box->mapToScene(QPointF(0, 0)).x();
            const bool across = boxLeft >= item->mapToScene(QPointF(0, 0)).x() - 1
                && boxLeft + box->width() <= item->mapToScene(QPointF(item->width(), 0)).x() + 1;
            return aligned && across && (boxTop >= nameBottom - 1 || boxBottom <= nameTop + 1) && boxTop >= listTop - 1
                && boxBottom <= listBottom + 1;
        };
        grid->setProperty("currentIndex", 5);
        const QString chosen = launcher.results()->pathAt(5);
        click(visualNamed(window->contentItem(), u"fileViewList"_s));
        settle(window);
        auto* view = window->property("view").value<QObject*>();
        check(!launcher.gallery() && view && launcher.results()->pathAt(view->property("currentIndex").toInt()) == chosen,
            "switching to list lost the current file");
        // Renaming in place (GitHub #285): F2 opens a box over the row with
        // the name up to its extension picked; a name Windows does not take
        // keeps the box; Enter renames the file on the disk and the row; Esc
        // leaves both alone. Put back afterwards (the checks below go by path).
        if (view) {
            const int row = view->property("currentIndex").toInt();
            const QString was = launcher.results()->pathAt(row);
            const QFileInfo file(was);
            // The search field in use: the panel's own while the panel is open.
            auto* panelField = visualNamed(window->contentItem(), u"panelSearchField"_s);
            auto* field = panelField && panelField->isVisible() ? panelField : visualNamed(window->contentItem(), u"searchField"_s);
            const auto press = [&](int code) {
                QKeyEvent down(QEvent::KeyPress, code, Qt::NoModifier);
                QCoreApplication::sendEvent(window, &down);
                QKeyEvent up(QEvent::KeyRelease, code, Qt::NoModifier);
                QCoreApplication::sendEvent(window, &up);
                pump(60);
            };
            const auto waitFor = [&](const QString& path) {
                QElapsedTimer waited;
                waited.start();
                while (!QFileInfo::exists(path) && waited.elapsed() < 5000)
                    pump(20);
                pump(150); // the row follows on the GUI thread
                return QFileInfo::exists(path);
            };
            if (field)
                field->forceActiveFocus();
            press(Qt::Key_F2);
            auto* box = visualNamed(window->contentItem(), u"renameBox"_s);
            check(file.exists() && box && box->isVisible() && box->property("text").toString() == file.fileName()
                    && box->property("inputFocused").toBool(),
                "F2 did not open the rename box with the file's name");
            check(renameBesideName(view), "the rename box covers the name in the panel's list");
            if (box && box->isVisible())
                check(saveGrab(window, output.filePath(u"rename-box.png"_s)), "could not save the rename box's picture");
            if (box && box->isVisible()) {
                const QString renamed = file.absolutePath() + u"/renamed-"_s + file.fileName();
                box->setProperty("text", u"bad:name"_s + u'.' + file.suffix());
                press(Qt::Key_Return);
                check(box->isVisible() && file.exists() && launcher.results()->pathAt(row) == was, "a name with a colon was taken");
                box->setProperty("text", u"renamed-"_s + file.fileName());
                press(Qt::Key_Return);
                check(waitFor(renamed) && !QFileInfo::exists(was), "Enter did not rename the file on the disk");
                check(!box->isVisible() && field && window->activeFocusItem() == field,
                    "the search box did not get the keyboard back after renaming");
                check(QDir::cleanPath(launcher.results()->pathAt(row)) == QDir::cleanPath(renamed)
                        && view->property("currentIndex").toInt() == row,
                    "the row did not take the new name where it was");
                press(Qt::Key_F2);
                check(box->isVisible() && box->property("text").toString() == u"renamed-"_s + file.fileName(), "F2 on the renamed row shows its new name");
                press(Qt::Key_Escape);
                check(!box->isVisible() && QFileInfo::exists(renamed) && window->isVisible(), "Esc in the box did more than close it");
                press(Qt::Key_F2);
                box->setProperty("text", file.fileName());
                press(Qt::Key_Return);
                check(waitFor(was) && QDir::cleanPath(launcher.results()->pathAt(row)) == QDir::cleanPath(was), "renaming back did not work");
                if (box->isVisible())
                    press(Qt::Key_Escape);
                say(u"rename in place: F2, a refused name, Enter (disk and row), Esc, and back"_s);
            }
        }
        click(visualNamed(window->contentItem(), u"fileViewGallery"_s));
        settle(window);
        check(launcher.gallery() && launcher.results()->pathAt(grid->property("currentIndex").toInt()) == chosen,
            "switching back to gallery lost the current file");
        pressKey(Qt::Key_F2);
        check(renameBesideName(grid), "the rename box covers the name on a gallery tile");
        check(saveGrab(window, output.filePath(u"rename-box-gallery.png"_s)), "could not save the gallery's rename box");
        pressKey(Qt::Key_Escape);
        launcher.setResultOptions(KindOrder::FilesFirst, true, false, false, u"ctrl"_s);
        check(launcher.results()->data(launcher.results()->index(0), ResultModel::ThumbnailRole).toString().isEmpty()
            && !launcher.results()->data(launcher.results()->index(0), ResultModel::GalleryThumbnailRole).toString().isEmpty(),
            "gallery previews depended on the compact list's thumbnail preference");
        grid->setProperty("currentIndex", 10);
        grid->setProperty("contentY", 300);
        launcher.setThumbnailSize(224);
        pump(100);
        check(grid->property("currentIndex").toInt() == 10 && grid->property("contentY").toReal() > 0,
            "zoom lost the selection or jumped to the beginning");
        const QPointF at = grid->mapToScene(QPointF(100, 100));
        QWheelEvent wheel(at, window->mapToGlobal(at.toPoint()), {}, QPoint(0, 120),
            Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(window, &wheel);
        check(launcher.thumbnailSize() == 240, "Alt+wheel did not resize thumbnails");
        launcher.setThumbnailSize(320);
        window->resize(640, 480);
        settle(window);
        check(saveGrab(window, output.filePath(u"files-large-icons-compact.png"_s)), "could not render minimum width");

        // The box's own list, two lines a row: under the name, over its
        // folder; on the last row, above the name.
        launcher.setGallery(false);
        launcher.setPanel(false);
        window->resize(900, 600);
        settle(window);
        auto* list = window->property("view").value<QObject*>();
        if (list) {
            for (const int row : {0, list->property("count").toInt() - 1}) {
                list->setProperty("currentIndex", row);
                settle(window);
                pressKey(Qt::Key_F2);
                check(renameBesideName(list), row == 0 ? "the rename box covers the name in the box's list"
                                                       : "the rename box covers the name on the box's last row");
                check(saveGrab(window, output.filePath(row == 0 ? u"rename-box-list.png"_s : u"rename-box-list-last.png"_s)),
                    "could not save the box list's rename box");
                pressKey(Qt::Key_Escape);
            }
        } else {
            check(false, "no list in the box");
        }
        launcher.setPanel(true);
        settle(window);
        say(u"rename box beside the name: panel list, gallery tile, the box's first and last row"_s);
    }
    launcher.setGallery(false);
    settle(window);
    launcher.results()->clear();
    launcher.setGallery(true);
    settle(window);
    check(saveGrab(window, output.filePath(u"files-large-icons-empty.png"_s)), "could not render empty gallery");
    launcher.setGallery(false);
    say(u"large icons: production QML/model, real temporary PNGs, Alt+wheel, viewport retention, minimum width"_s);
}

bool checkScopeMemory(QQuickWindow* window, const QDir& output)
{
    QTemporaryDir temporary;
    IndexService index(temporary.path(), IndexService::Options {});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine engine(&index, &apps, &places);
    const QString stateFile = temporary.filePath(u"state.ini"_s);
    Settings settings;
    settings.fileTypes = Settings::defaultFileTypes();
    bool passed = true;
    QStringList failures;
    QString typedChoiceKept; // Search/FileType while a prefix was typed: reported, see there
    const auto check = [&](bool condition, const QString& message) {
        if (condition)
            return;
        passed = false;
        failures.append(message);
        qWarning().noquote() << u"scope memory: "_s + message;
    };
    const auto kept = [&] {
        ws::ini::flush(stateFile, std::chrono::seconds(2));
        return QSettings(stateFile, QSettings::IniFormat).value(u"Search/Scope"_s).toString();
    };
    struct Options {
        bool content = true;
        bool merged = false;
    };
    // One run of the program: `body` is what the user does in it.
    const auto start = [&](const Options& options, const std::function<void(Launcher&)>& body) {
        Launcher launcher(&index, &apps, &places, &engine, &history);
        launcher.setWindow(window);
        launcher.setSwitches(nullptr, stateFile);
        launcher.setMergeFileScope(options.merged);
        launcher.setContentOptions(options.content, {u"txt"_s}, ContentSizeLimits {}, false, false);
        launcher.setFileTypes(settings.namedFileTypes());
        // The strip's choice is App's to keep (Search/FileType): as App does.
        launcher.setFileChoice(QSettings(stateFile, QSettings::IniFormat).value(u"Search/FileType"_s).toString());
        QObject::connect(&launcher, &Launcher::fileChoiceChanged, &launcher, [&launcher, &stateFile] {
            QSettings(stateFile, QSettings::IniFormat).setValue(u"Search/FileType"_s, launcher.fileChoice());
        });
        launcher.restoreScope();
        body(launcher);
        QElapsedTimer settling; // a search under way ends before its launcher goes
        settling.start();
        while (launcher.searching() && settling.elapsed() < 2000)
            pump(10);
        check(!launcher.searching(), u"a search did not settle before the run ended"_s);
        launcher.setSwitches(nullptr, {});
    };

    start({}, [&](Launcher& launcher) {
        check(launcher.scope() == Launcher::All && kept().isEmpty(), u"a first start is not in 全部 with nothing kept"_s);
        launcher.chooseScope(Launcher::Files);
        check(kept() == u"files", u"文件 chosen by its tab was not kept"_s);
    });
    start({}, [&](Launcher& launcher) {
        check(launcher.scope() == Launcher::Files, u"文件 did not come back"_s);
        launcher.chooseScope(Launcher::Content);
        check(kept() == u"content", u"内容 chosen by its tab was not kept"_s);
    });
    start({}, [&](Launcher& launcher) {
        check(launcher.scope() == Launcher::Content, u"内容 did not come back"_s);
        launcher.chooseScope(Launcher::All);
        check(kept() == u"all", u"全部 chosen by its tab was not kept"_s);
        // What only passes: set from inside, and a prefix typed and taken away.
        launcher.setScope(Launcher::Content);
        check(launcher.scope() == Launcher::Content, u"a scope set from inside did not take"_s);
        check(kept() == u"all", u"after a scope set from inside, what is kept is \"%1\", not the user's 全部"_s.arg(kept()));
        launcher.setScope(Launcher::All);
        launcher.setQuery(u":pictures"_s);
        check(launcher.scope() == Launcher::Files, u"the prefix typed did not take the scope to 文件"_s);
        check(kept() == u"all", u"while a prefix is typed, what is kept is \"%1\", not the user's 全部"_s.arg(kept()));
        // The strip shows the prefix's kind while it is typed; what is kept
        // of the strip stays the user's own (不限 here), or a quit with the
        // prefix still typed leaves the strip on that kind at the next start.
        typedChoiceKept = QSettings(stateFile, QSettings::IniFormat).value(u"Search/FileType"_s).toString();
        check(launcher.selectedFileTypes().size() == 1, u"the prefix typed did not show its kind on the strip"_s);
        check(typedChoiceKept.isEmpty(),
            u"while a prefix is typed, the strip's choice kept is \"%1\", not the user's 不限"_s.arg(typedChoiceKept));
        launcher.setQuery({});
        check(launcher.scope() == Launcher::All, u"the prefix gone, the scope is not 全部 again"_s);
        check(kept() == u"all", u"the prefix gone, what is kept is \"%1\", not the user's 全部"_s.arg(kept()));
        check(QSettings(stateFile, QSettings::IniFormat).value(u"Search/FileType"_s).toString().isEmpty(),
            u"the prefix gone, the strip's choice kept is not 不限 again"_s);
    });
    start({}, [&](Launcher& launcher) {
        check(launcher.scope() == Launcher::All, u"全部 did not come back after scopes that only passed"_s);
        // As a tab writes it: the property, through its WRITE (QML's launcher.scope = …).
        check(launcher.setProperty("scope", QVariant::fromValue(Launcher::Files)), u"the scope property could not be written"_s);
        check(launcher.scope() == Launcher::Files && kept() == u"files",
            u"the scope written as a tab writes it was not kept (what is kept is \"%1\")"_s.arg(kept()));
        launcher.chooseScope(Launcher::All);
        // A chip of 内容's strip clicked while the strip is on its way out
        // (TypeStrip keeps the departing chips a moment), the one without a
        // folder: into 内容 by it, the user's own.
        launcher.chooseFolderChip({});
        check(launcher.scope() == Launcher::Content && kept() == u"content",
            u"into 内容 by a chip of its strip was not kept (what is kept is \"%1\")"_s.arg(kept()));
        launcher.chooseScope(Launcher::All);
        // Tab goes 全部 → 文件 → 内容, each the user's.
        launcher.cycleScope(1);
        check(launcher.scope() == Launcher::Files && kept() == u"files", u"Tab into 文件 was not kept"_s);
        launcher.cycleScope(1);
        check(launcher.scope() == Launcher::Content && kept() == u"content", u"Tab into 内容 was not kept"_s);
        // A chip of the strip takes it to 文件夹, kept under 文件's tab.
        launcher.chooseFileType(Launcher::kFoldersChip);
        check(launcher.scope() == Launcher::Folders && kept() == u"files", u"the 文件夹 chip was not kept under 文件"_s);
    });
    start({}, [&](Launcher& launcher) {
        check(launcher.scope() == Launcher::Folders, u"文件夹 did not come back (the strip's choice with the scope)"_s);
        launcher.chooseFileType(-1); // 不限: 文件
        launcher.toggleFileType(1);
        check(launcher.scope() == Launcher::Files && launcher.selectedFileTypes() == (QList<int> {1}) && kept() == u"files",
            u"a kind's chip was not kept as 文件"_s);
    });
    start({}, [&](Launcher& launcher) {
        check(launcher.scope() == Launcher::Files && launcher.selectedFileTypes() == (QList<int> {1}),
            u"文件 with its kind did not come back"_s);
    });
    // Where the tabs have no 文件 (全部 and 内容 only): 文件 with a kind stays, without one it is 全部.
    start({.merged = true}, [&](Launcher& launcher) {
        check(launcher.scope() == Launcher::Files, u"merged tabs: 文件 with a kind chosen did not come back"_s);
        launcher.chooseFileType(-1);
        check(launcher.scope() == Launcher::All, u"merged tabs: 不限 did not go to 全部"_s);
    });
    QSettings(stateFile, QSettings::IniFormat).setValue(u"Search/Scope"_s, u"files"_s); // as left by a run with the three tabs
    start({.merged = true}, [&](Launcher& launcher) {
        check(launcher.scope() == Launcher::All, u"merged tabs: 文件 without a kind came back, where there is no such tab"_s);
    });
    // 内容 kept, then content search turned off in the settings: 全部.
    QSettings(stateFile, QSettings::IniFormat).setValue(u"Search/Scope"_s, u"content"_s);
    start({.content = false}, [&](Launcher& launcher) {
        check(launcher.scope() == Launcher::All && kept() == u"content", u"内容 came back with content search off (or what is kept changed)"_s);
    });
    start({}, [&](Launcher& launcher) {
        check(launcher.scope() == Launcher::Content, u"内容 did not come back once content search is on again"_s);
    });
    // A prefix typed, then a choice made: the prefix's kind is the user's own
    // from there on, kept as the strip shows it.
    QFile::remove(stateFile);
    QList<int> prefixKind;
    start({}, [&](Launcher& launcher) {
        launcher.setQuery(u":pictures"_s);
        prefixKind = launcher.selectedFileTypes();
        check(prefixKind.size() == 1, u"the prefix typed did not show one kind"_s);
        launcher.chooseFileType(prefixKind.value(0)); // the chip the prefix shows, clicked
        const QString keptChoice = QSettings(stateFile, QSettings::IniFormat).value(u"Search/FileType"_s).toString();
        check(launcher.query().isEmpty() && !keptChoice.isEmpty() && keptChoice == launcher.fileChoice() && kept() == u"files",
            u"the prefix's chip clicked: kept \"%1\" in \"%2\", the strip shows \"%3\""_s.arg(keptChoice, kept(), launcher.fileChoice()));
    });
    start({}, [&](Launcher& launcher) {
        check(launcher.scope() == Launcher::Files && launcher.selectedFileTypes() == prefixKind,
            u"the kind chosen while its prefix was typed did not come back"_s);
        launcher.chooseFileType(-1);
        launcher.chooseScope(Launcher::All);
        launcher.setQuery(u":pictures"_s);
        launcher.chooseScope(Launcher::All); // a tab clicked: the prefix goes, its kind stays on the strip
        const QString keptChoice = QSettings(stateFile, QSettings::IniFormat).value(u"Search/FileType"_s).toString();
        check(keptChoice == launcher.fileChoice(),
            u"a tab clicked while a prefix is typed: kept \"%1\", the strip shows \"%2\""_s.arg(keptChoice, launcher.fileChoice()));
    });
    // The strip's choice read at a start is not a choice of scope: nothing kept by it.
    QFile::remove(stateFile);
    QSettings(stateFile, QSettings::IniFormat).setValue(u"Search/FileType"_s, u"pictures"_s);
    start({}, [&](Launcher& launcher) {
        check(launcher.scope() == Launcher::All && kept().isEmpty(), u"reading the strip's choice at a start kept a scope"_s);
    });

    QFile report(output.filePath(u"scope-memory.json"_s));
    if (report.open(QIODevice::WriteOnly))
        report.write(QJsonDocument(QJsonObject {{u"passed"_s, passed}, {u"failures"_s, QJsonArray::fromStringList(failures)},
            {u"file_type_kept_while_prefix_typed"_s, typedChoiceKept}}).toJson());
    say(passed ? u"scope memory: the scope chosen by tab, Tab or chip comes back at the next start; what only passes is not kept"_s
               : u"scope memory: FAILED (%1)"_s.arg(failures.join(u"; "_s)));
    return passed;
}

bool checkSwitchProvider(QQuickWindow* window, const QDir& output)
{
    // Real Launcher, SearchEngine and ResultModel with asynchronous state;
    // no App, clipboard listener or native system writes are started.
    QTemporaryDir temporary;
    IndexService index(temporary.path(), IndexService::Options {});
    AppCatalog apps;
    apps.setApps(std::make_shared<const AppList>());
    SystemCatalog places;
    PlaceInfo awake;
    awake.name = u"保持唤醒"_s;
    awake.key = u"winshun/switch-keep-awake"_s;
    awake.command = u"ms-settings:powersleep"_s;
    awake.kind = AppKind::Setting;
    awake.switchId = u"keep-awake"_s;
    awake.prepare();
    places.setPlaces(std::make_shared<const PlaceList>(PlaceList {awake}));
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine engine(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &engine, &history);
    launcher.setWindow(window);
    SwitchState state;
    state.availability = SwitchState::Availability::Ready;
    state.on = SwitchState::Value::Off;
    Switches::Remote remote;
    remote.ids = {u"keep-awake"_s};
    remote.read = [&](const QString&, std::function<void(SwitchState)> done) {
        QTimer::singleShot(0, &launcher, [done = std::move(done), state] { done(state); });
    };
    remote.write = [](const QString&, SwitchIntent, std::function<void(SwitchWrite)>) {};
    Switches cache(std::move(remote));
    launcher.setSwitches(&cache, temporary.filePath(u"state.ini"_s));
    const auto detach = qScopeGuard([&] { launcher.setSwitches(nullptr, {}); });
    const auto waitFor = [&](const auto& ready) {
        QElapsedTimer waiting;
        waiting.start();
        while (!ready() && waiting.elapsed() < 5000)
            pump(10);
        return ready();
    };
    const auto hasStatus = [&] {
        for (int row = 0; row < launcher.results()->count(); ++row)
            if (launcher.results()->at(row)->statusRow)
                return true;
        return false;
    };
    QJsonObject report;
    launcher.setQuery(awake.name);
    bool passed = waitFor([&] { return launcher.results()->count() == 1 && !launcher.busy(); });
    passed = passed && launcher.results()->data(launcher.results()->index(0), ResultModel::SwitchReadyRole).toBool();
    launcher.setSwitches(nullptr, temporary.filePath(u"state.ini"_s));
    const bool detached = !launcher.results()->data(launcher.results()->index(0), ResultModel::SwitchReadyRole).toBool();
    report.insert(u"detached_row_updated"_s, detached);
    passed = detached && passed;
    launcher.setSwitches(&cache, temporary.filePath(u"state.ini"_s));
    launcher.setQuery({});
    passed = waitFor([&] { return !launcher.busy() && !hasStatus(); }) && passed;
    state.on = SwitchState::Value::On;
    cache.refresh(u"keep-awake");
    const bool appeared = waitFor(hasStatus);
    report.insert(u"async_status_appeared"_s, appeared);
    passed = appeared && passed;
    Favorites favorites(temporary.filePath(u"favorites.json"_s));
    launcher.setFavorites(&favorites);
    launcher.setStartOptions(5, true);
    favorites.add({Favorite::Kind::Place, awake.path(), u"我的唤醒开关"_s, {}});
    const bool oneAwake = waitFor([&] {
        const auto* row = launcher.results()->at(0);
        return !launcher.busy() && launcher.results()->count() == 1 && row && row->favorite && row->statusRow
            && row->name == u"我的唤醒开关";
    });
    report.insert(u"awake_status_and_favorite_share_one_row"_s, oneAwake);
    passed = oneAwake && passed;
    state.on = SwitchState::Value::Unknown;
    state.availability = SwitchState::Availability::Blocked;
    cache.refresh(u"keep-awake");
    const bool removed = waitFor([&] { return !hasStatus() && !launcher.busy(); });
    report.insert(u"crash_status_removed"_s, removed);
    passed = removed && passed;
    state.on = SwitchState::Value::On;
    state.availability = SwitchState::Availability::Ready;
    cache.refresh(u"keep-awake");
    passed = waitFor(hasStatus) && passed;
    launcher.setSwitches(nullptr, temporary.filePath(u"state.ini"_s));
    const bool disabled = waitFor([&] { return !hasStatus() && !launcher.busy(); });
    report.insert(u"disabled_status_removed"_s, disabled);
    passed = disabled && passed;
    report.insert(u"passed"_s, passed);
    QFile file(output.filePath(u"switch-provider.json"_s));
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(report).toJson()) < 0)
        passed = false;
    if (!passed)
        qWarning("switch provider UI regression failed");
    return passed;
}

void checkLauncherFilters(QQuickWindow* window, QQmlEngine* qmlEngine, const QDir& output, bool gallery,
    bool previewOnly, bool* folderScopePassed)
{
    QTemporaryDir temporary;
    IndexService index(temporary.path(), IndexService::Options{});
    AppCatalog apps;
    SystemCatalog places;
    apps.setApps(std::make_shared<const AppList>());
    places.setPlaces(std::make_shared<const PlaceList>());
    History history(temporary.filePath(u"history.tsv"_s));
    SearchEngine engine(&index, &apps, &places);
    Launcher launcher(&index, &apps, &places, &engine, &history);
    launcher.setWindow(window);
    Settings settings;
    settings.fileTypes = Settings::defaultFileTypes();
    launcher.setFileTypes(settings.namedFileTypes());
    launcher.setContentOptions(false, {u"txt"_s}, ContentSizeLimits{}, false, false);
    if (previewOnly) {
        checkFileGallery(launcher, index, places, qmlEngine, output);
        return;
    }
    {
        const auto files = index.index();
        const auto lock = files->writeLock();
        const auto root = files->addRoot("T:");
        files->add(root, "报告资料", EntryFlag::Directory);
        const auto report = files->add(root, "报告图片.png", 0);
        files->setSize(report, packSize(1234567));
        const auto empty = files->add(root, "照片.png", 0);
        files->setSize(empty, packSize(0));
        files->add(root, "假日视频.mp4", 0);
        files->add(root, "报告.txt", 0);
        const auto work = files->add(root, "__work__", EntryFlag::Directory);
        files->setSize(files->add(work, "direct.csv", 0), packSize(3'500'000));
        files->add(files->add(work, "sub", EntryFlag::Directory), "nested.CSV", 0);
        files->add(root, "outside.csv", 0);
    }
    const auto check = [folderScopePassed](bool condition, const char* reason) {
        if (!condition) {
            if (folderScopePassed)
                *folderScopePassed = false;
            qWarning("launcher regression: %s", reason);
        }
    };
    // #80: applying a preference updates the existing controller immediately,
    // independently of dates and without resetting the result model.
    check(!launcher.showFileSize(), "file size should be off by default");
    int optionChanges = 0;
    QObject::connect(&launcher, &Launcher::resultOptionsChanged, &launcher, [&] { ++optionChanges; });
    for (const bool enabled : {true, false}) {
        launcher.setResultOptions(KindOrder::FilesFirst, true, enabled, true, u"ctrl"_s);
        check(launcher.showFileSize() == enabled && launcher.showModified(), "file size preference did not apply independently");
        const int before = optionChanges;
        launcher.setResultOptions(KindOrder::FilesFirst, true, enabled, true, u"ctrl"_s);
        check(optionChanges == before, "unchanged preferences signalled again");
    }
    check(optionChanges == 2, "file size changes did not notify existing delegates");
    const auto query = [&](const QString& text) {
        launcher.setQuery(text);
        QElapsedTimer timeout;
        timeout.start();
        while (launcher.searching() && timeout.elapsed() < 2000)
            pump(10);
        check(!launcher.searching(), "search did not settle");
    };
    query(u":folder 报告"_s);
    check(launcher.scope() == Launcher::Folders && launcher.results()->count() == 1
        && launcher.results()->at(0)->isDir, "folder prefix did not reach the search engine");
    query(u":pictures 报告"_s);
    check(launcher.scope() == Launcher::Files && launcher.fileType() == 1 && launcher.results()->count() == 1
        && launcher.results()->at(0)->name.endsWith(u".png"), "type prefix did not filter extensions");
    check(launcher.results()->at(0) && launcher.results()->at(0)->size == 1234567
        && !launcher.results()->data(launcher.results()->index(0), ResultModel::SizeRole).toString().isEmpty(),
        "ordinary search lost the indexed file size");
    check(launcher.query() == u":pictures 报告", "typed prefix disappeared from the field");
    query(u":pictures"_s);
    check(launcher.results()->count() == 2, "prefix alone showed history instead of browsing the type");
    const int emptyRow = launcher.results()->indexOf(u"T:\\照片.png"_s);
    check(emptyRow >= 0 && launcher.results()->at(emptyRow)->size == 0
        && !launcher.results()->data(launcher.results()->index(emptyRow), ResultModel::SizeRole).toString().isEmpty(),
        "zero bytes were treated as unknown");
    query({});
    check(launcher.scope() == Launcher::All, "removing a prefix did not restore the original scope");
    launcher.chooseFileType(1);
    launcher.toggleFileType(2);
    query({});
    check(launcher.selectedFileTypes() == (QList<int>{1, 2}) && launcher.results()->count() == 3,
        "multiple categories did not union their extensions");
    const QString savedTypes = launcher.fileChoice();
    launcher.chooseFileType(-1);
    launcher.setFileChoice(savedTypes);
    check(launcher.selectedFileTypes() == (QList<int>{1, 2}), "multiple categories did not round trip through saved state");
    query(u":pictures,videos"_s);
    check(launcher.selectedFileTypes() == (QList<int>{1, 2}) && launcher.results()->count() == 3,
        "multiple type prefix did not reach the real engine");
    query({});
    check(launcher.selectedFileTypes() == (QList<int>{1, 2}), "removing the prefix lost the previous multiple selection");
    launcher.chooseFileType(-1);
    settings.fileTypes.append({u"工作 CSV"_s, {u"csv"_s}, {}, u"cw"_s, u"T:\\__work__"_s});
    launcher.setFileTypes(settings.namedFileTypes());
    query(u"cw:"_s);
    check(launcher.scope() == Launcher::Files && launcher.results()->count() == 2,
        "cw: 没有直接列出指定目录及子目录的 CSV");
    query(u"cw: nested"_s);
    check(launcher.results()->count() == 1, "范围前缀没有保留搜索文字");
    query(u"cw:"_s);
    settings.fileTypes.last().folder = u"T:\\missing"_s;
    launcher.setFileTypes(settings.namedFileTypes());
    query(u":cw"_s);
    check(launcher.results()->count() == 0, "修改范围后仍显示旧目录的结果");
    settings.fileTypes.last().folder = u"T:\\__work__"_s;
    launcher.setFileTypes(settings.namedFileTypes());
    query(u"cw:"_s);
    check(launcher.results()->count() == 2, "改回范围没有更新结果");
    query({});
    launcher.chooseFileType(static_cast<int>(settings.fileTypes.size()) - 1);
    query({});
    check(launcher.results()->count() == 2, "点击类型没有使用绑定范围");
    launcher.toggleFileType(1); // 同时选中不限范围的图片类型
    query({});
    check(launcher.results()->count() == 5, "不限范围的类型没有解除合并范围约束");
    launcher.chooseFileType(-1);
    settings.fileTypes = Settings::defaultFileTypes();
    launcher.setFileTypes(settings.namedFileTypes());
    // GitHub #392: a quick filter named alone (":pngq") is put in the order
    // chosen; one with an order of its own is in it while it is on, the one
    // chosen given back after and never taken for it (chosenSort).
    {
        const auto settle = [&] {
            QElapsedTimer timeout;
            timeout.start();
            while (launcher.searching() && timeout.elapsed() < 2000)
                pump(10);
        };
        const auto first = [&] {
            const SearchResult* row = launcher.results()->at(0);
            return row ? row->path : QString();
        };
        const QString big = u"T:\\报告图片.png"_s; // 1234567 bytes
        const QString tiny = u"T:\\照片.png"_s; // none
        launcher.setScope(Launcher::All);
        query({});
        launcher.setSort(Launcher::BestMatch);
        launcher.setQuickFilters({{u"大图"_s, u"ext:png"_s, u"bigq"_s, u"largest"_s}, {u"图片"_s, u"ext:png"_s, u"pngq"_s, {}}});
        query(u":pngq"_s);
        check(launcher.results()->count() == 2 && launcher.sort() == Launcher::BestMatch, "a quick filter named alone did not list its own");
        launcher.setSort(Launcher::LargestFirst);
        settle();
        check(first() == big, "#392: a sort chosen did not order a quick filter named alone (largest)");
        launcher.setSort(Launcher::SmallestFirst);
        settle();
        check(first() == tiny, "#392: a sort chosen did not order a quick filter named alone (smallest)");
        launcher.setSort(Launcher::BestMatch);
        query(u":bigq"_s);
        check(launcher.sort() == Launcher::LargestFirst && launcher.chosenSort() == Launcher::BestMatch && first() == big,
            "#392: a quick filter's own order was not in force");
        query(u":bigq 照片"_s); // typed on: still its order
        check(launcher.sort() == Launcher::LargestFirst, "#392: a quick filter's own order went with a word typed");
        // Sorted by size, a folder's row says what it holds (GitHub #701).
        query(u"work"_s);
        launcher.setSort(Launcher::LargestFirst);
        settle();
        const auto* model = launcher.results();
        check(first() == u"T:\\__work__"_s
                && model->data(model->index(0), ResultModel::SizeRole).toString() == u"≈ "_s + sizeText(3'500'000),
            "#701: a folder sorted by size does not show its size");
        launcher.setSort(Launcher::BestMatch);
        query({});
        check(launcher.sort() == Launcher::BestMatch, "#392: the order chosen was not given back after the quick filter");
        query(u":bigq"_s);
        launcher.setSort(Launcher::SmallestFirst); // chosen over it: kept, and remembered as chosen
        settle();
        check(launcher.chosenSort() == Launcher::SmallestFirst && first() == tiny, "#392: a sort chosen did not set the filter's aside");
        query(u":bigq 图"_s);
        check(launcher.sort() == Launcher::SmallestFirst, "#392: a filter's order set aside came back while it stayed on");
        query({});
        check(launcher.sort() == Launcher::SmallestFirst, "#392: the sort chosen over a filter's own was not kept");
        launcher.setSort(Launcher::BestMatch);
        launcher.setQuickFilters({});
    }
    if (folderScopePassed)
        return; // 独立范围探针到此结束，不跑后面的网络、剪贴板等验证。
    query(u"regex:["_s);
    check(!launcher.queryError().isEmpty() && launcher.results()->count() == 0,
        "invalid regex was not reported or retained stale results");
    query(u"regex:^.*\\.mp4$ | ^照片"_s);
    check(launcher.queryError().isEmpty() && launcher.results()->count() == 2,
        "OR and regex did not reach the real engine");
    launcher.setScope(Launcher::All);
    query({});
    query(u":folder 报告"_s);
    launcher.chooseFileType(0);
    check(launcher.query() == u"报告" && launcher.fileType() == 0 && launcher.scope() == Launcher::Files,
        "a manual type choice did not replace the prefix");
    struct SortCase { Launcher::Sort sort; SortKey key; bool descending; };
    const SortCase sorts[]{{Launcher::BestMatch, SortKey::Rank, false}, {Launcher::NewestFirst, SortKey::Modified, true},
        {Launcher::OldestFirst, SortKey::Modified, false}, {Launcher::ByName, SortKey::Name, false},
        {Launcher::ByFolder, SortKey::Path, false}, {Launcher::ByType, SortKey::Type, false},
        {Launcher::LargestFirst, SortKey::Size, true}, {Launcher::SmallestFirst, SortKey::Size, false},
        {Launcher::MostOpened, SortKey::Rank, false}};
    for (const auto& test : sorts) {
        launcher.setPanel(false);
        launcher.setSort(test.sort);
        launcher.setPanel(true);
        check(launcher.panelSortKey() == int(test.key) && launcher.panelSortDescending() == test.descending,
            "expanding the panel lost the compact list's sort");
    }
    // #81: the actual controller, hint, completion and menu paths, without
    // touching the running user's launcher or opening anything in the shell.
    launcher.setPanel(false);
    QDir(temporary.path()).mkpath(u"favorite"_s);
    QDir(temporary.path()).mkpath(u"ordinary"_s);
    const QString favoritePath = QDir::toNativeSeparators(temporary.filePath(u"favorite"_s));
    const QString ordinaryPath = QDir::toNativeSeparators(temporary.filePath(u"ordinary"_s));
    SearchResult folder {.name = u"Favorite"_s, .path = favoritePath, .isDir = true, .favorite = true};
    const auto showRow = [&](const SearchResult& row) {
        launcher.setScope(Launcher::All);
        query({});
        launcher.results()->assign({row}, {});
        launcher.setCurrentRow(-1);
        launcher.setCurrentRow(0);
    };
    // A picture file's row: 贴到屏幕 and 编辑 by the screenshot plugin, only
    // while one does them; 编辑 hands the file over, the launcher going first.
    {
        const QString picturePath = QDir::toNativeSeparators(temporary.filePath(u"图表.png"_s));
        QImage picture(32, 24, QImage::Format_RGB32);
        picture.fill(Qt::darkCyan);
        check(picture.save(picturePath), "the picture file could not be written");
        const auto offers = [&](int action) {
            return std::ranges::any_of(launcher.menuItems(0), [action](const QVariant& entry) {
                const QVariantMap item = entry.toMap();
                return item.contains(u"action"_s) && item.value(u"action"_s).toInt() == action;
            });
        };
        const SearchResult pictureRow {.name = u"图表.png"_s, .path = picturePath};
        showRow(pictureRow);
        check(!offers(Launcher::PinPicture) && !offers(Launcher::EditPicture),
            "a picture file's row offered the screenshot plugin's verbs without the plugin");
        launcher.setPictureVerbs(true, true);
        showRow(pictureRow);
        check(offers(Launcher::PinPicture) && offers(Launcher::EditPicture), "a picture file's row lacks 贴到屏幕 or 编辑");
        QString edited;
        int dismissedFirst = 0;
        const auto editing = QObject::connect(&launcher, &Launcher::editPictureRequested, &launcher,
            [&](const QString& path) { edited = path; });
        const auto dismissing = QObject::connect(&launcher, &Launcher::dismissRequested, &launcher,
            [&] { dismissedFirst += edited.isEmpty(); });
        launcher.trigger(0, Launcher::EditPicture);
        QObject::disconnect(editing);
        QObject::disconnect(dismissing);
        check(edited == picturePath && dismissedFirst == 1, "编辑 did not hand the picture file over after the launcher went");
        showRow(SearchResult {.name = u"说明.txt"_s, .path = QDir::toNativeSeparators(temporary.filePath(u"说明.txt"_s))});
        check(!offers(Launcher::PinPicture) && !offers(Launcher::EditPicture), "a text file's row offered the picture verbs");
        launcher.setPictureVerbs(false, false);

        // GitHub #448: a plugin's row that stands for a file (图片文字搜索's in
        // 内容) is copied as that file, Ctrl+Shift+C its path, its text from the
        // menu's 复制文字; dragged out and shown in its folder as the file's
        // row. A plugin's row of text (a sum) still copies its text. The
        // clipboard, and the user's history in it, left alone.
        QStringList filesCopied;
        QStringList textsCopied;
        launcher.setFileCopier([&](const QStringList& files) { filesCopied.append(files); });
        launcher.setTextCopier([&](const QString& text) { textsCopied.append(text); });
        const auto pluginRow = [](const QString& name, const QString& copy, const QString& file) {
            auto row = std::make_shared<PluginRow>();
            row->pluginId = u"test.ocr"_s;
            row->commandId = u"q"_s;
            row->itemId = name;
            row->source = u"图片文字搜索"_s;
            row->copy = copy;
            if (!file.isEmpty()) {
                row->openKind = PluginRow::OpenKind::Path;
                row->openTarget = file;
            }
            SearchResult result {.name = name, .path = u"winshun-plugin:test.ocr/q/"_s + name};
            result.app = AppKind::Plugin;
            result.plugin.row = std::move(row);
            return result;
        };
        const SearchResult ocrRow = pluginRow(u"图表.png"_s, u"牛蛙 识别出的文字"_s, picturePath);
        showRow(ocrRow);
        const QModelIndex at = launcher.results()->index(0, 0);
        const auto role = [&](int r) { return launcher.results()->data(at, r).toBool(); };
        check(role(ResultModel::PluginFileRole) && role(ResultModel::CopyableRole) && role(ResultModel::RevealableRole),
            "#448: a plugin's row of a file is not marked as one (drag, copy button, 打开所在位置)");
        check(offers(Launcher::CopyItem) && offers(Launcher::CopyPath) && offers(Launcher::CopyText) && offers(Launcher::Reveal),
            "#448: the menu of a plugin's row of a file lacks 复制, 复制完整路径, 复制文字 or 打开所在位置");
        launcher.trigger(0, Launcher::CopyItem);
        const bool fileCopied = filesCopied == QStringList {picturePath} && textsCopied.isEmpty()
            && launcher.statusText() == QCoreApplication::translate("ws::Launcher", "已复制，可在资源管理器中粘贴");
        launcher.trigger(0, Launcher::CopyPath);
        launcher.trigger(0, Launcher::CopyText);
        const bool pathAndText = textsCopied == QStringList {picturePath, u"牛蛙 识别出的文字"_s};
        check(fileCopied && pathAndText, "#448: Ctrl+C on a plugin's row of a file did not copy the file, or Ctrl+Shift+C / 复制文字 the path / text");
        say(u"#448 plugin's row of a file: Ctrl+C copied %1, then %2 text(s) copied: %3"_s
                .arg(filesCopied.join(u", "_s))
                .arg(textsCopied.size())
                .arg(textsCopied.join(u" | "_s)));

        // Its own text (a sum): no file to copy, path or folder; Ctrl+C its text.
        filesCopied.clear();
        textsCopied.clear();
        showRow(pluginRow(u"6 × 7 = 42"_s, u"42"_s, {}));
        check(!role(ResultModel::PluginFileRole) && !role(ResultModel::CopyableRole) && !offers(Launcher::CopyText)
                && !offers(Launcher::CopyPath) && !offers(Launcher::Reveal),
            "#448: a plugin's row of text was taken for a file's");
        launcher.trigger(0, Launcher::CopyItem);
        check(filesCopied.isEmpty() && textsCopied == QStringList {u"42"_s}, "#448: Ctrl+C on a plugin's row of text did not copy its text");

        // Selected with a file's own row: Ctrl+C copies both files, Ctrl+Shift+C both paths.
        filesCopied.clear();
        textsCopied.clear();
        const QString notePath = QDir::toNativeSeparators(temporary.filePath(u"说明.txt"_s));
        QFile note(notePath);
        check(note.open(QIODevice::WriteOnly) && note.write("note") == 4, "the text file could not be written");
        note.close();
        launcher.results()->assign({ocrRow, SearchResult {.name = u"说明.txt"_s, .path = notePath}}, {});
        launcher.setCurrentRow(0);
        launcher.selectRange(0, 1, false);
        launcher.triggerSelection(Launcher::CopyItem);
        launcher.triggerSelection(Launcher::CopyPath);
        check(filesCopied == QStringList {picturePath, notePath} && textsCopied == QStringList {picturePath + u'\n' + notePath},
            "#448: a selection with a plugin's row of a file did not copy both files or both paths");
        launcher.clearSelection();

        // 剪切 (website feedback ff46a6f0) and a folder's 粘贴 (21191b3a): a
        // file's row offers 剪切 and no 粘贴, a folder's both; Ctrl+X cuts the
        // row's file, or the files among the rows picked (a plugin's row is
        // not one to move away); every row picked at once (Ctrl+A). The
        // clipboard left alone: what would be cut is taken here.
        QStringList filesCut;
        launcher.setFileCutter([&](const QStringList& files) { filesCut.append(files); });
        launcher.results()->assign({SearchResult {.name = u"说明.txt"_s, .path = notePath}}, {});
        launcher.setCurrentRow(0);
        check(offers(Launcher::CutItem) && !offers(Launcher::PasteInto) && launcher.canCutRow(0), "a file's row lacks 剪切, or offers 粘贴");
        launcher.trigger(0, Launcher::CutItem);
        check(filesCut == QStringList {notePath}
                && launcher.statusText() == QCoreApplication::translate("ws::Launcher", "已剪切，在目标文件夹里粘贴就移过去"),
            "Ctrl+X did not cut the row's file, or did not say so");
        const QString folderPath = QDir::toNativeSeparators(temporary.filePath(u"归档"_s));
        check(QDir().mkpath(folderPath), "the folder could not be made");
        SearchResult folderRow {.name = u"归档"_s, .path = folderPath};
        folderRow.isDir = true;
        launcher.results()->assign({folderRow}, {});
        launcher.setCurrentRow(0);
        check(offers(Launcher::CutItem) && offers(Launcher::PasteInto), "a folder's row lacks 剪切 or 粘贴");
        filesCut.clear();
        launcher.results()->assign({ocrRow, SearchResult {.name = u"说明.txt"_s, .path = notePath}, folderRow}, {});
        launcher.setCurrentRow(0);
        check(!launcher.canCutRow(0) && launcher.canCutRow(1) && launcher.canCutRow(2), "a plugin's row is taken for a file to cut, or a file's is not");
        launcher.selectAllRows();
        check(launcher.results()->selectedCount() == 3, "Ctrl+A did not pick every row");
        launcher.triggerSelection(Launcher::CutItem);
        check(filesCut == QStringList {notePath, folderPath}, "the rows picked were not cut as the file and the folder among them");
        launcher.clearSelection();
        launcher.setFileCutter({});
        launcher.setFileCopier({});
        launcher.setTextCopier({});
    }
    const auto tabHint = [&] { return launcher.keyHints().value(u"tab"_s).toString(); };
    const QString folderHint = QCoreApplication::translate("ws::Launcher", "进入文件夹");
    const auto hasBrowseAction = [&] {
        const QVariantList menu = launcher.menuItems(0);
        return std::ranges::any_of(menu, [](const QVariant& entry) {
            const QVariantMap item = entry.toMap();
            return item.contains(u"action"_s) && item.value(u"action"_s).toInt() == Launcher::BrowseFolder;
        });
    };
    showRow(folder);
    check(tabHint().isEmpty() && !launcher.autocomplete(0) && launcher.query().isEmpty(),
        "favorite folder stole Tab with the default setting");
    launcher.cycleScope(1);
    check(launcher.scope() == Launcher::Files, "Tab did not advance the scope on a favorite folder");
    launcher.cycleScope(-1);
    check(launcher.scope() == Launcher::All, "Shift+Tab did not reverse the scope");
    showRow(folder);
    launcher.setTabEntersFavoriteFolder(true);
    check(tabHint() == folderHint, "changing the Tab setting did not update the footer immediately");
    check(launcher.autocomplete(0) && launcher.query() == favoritePath + u'\\',
        "opted-in Tab did not browse the favorite folder");
    folder.favorite = false;
    folder.path = ordinaryPath;
    showRow(folder);
    check(tabHint().isEmpty() && !launcher.autocomplete(0) && hasBrowseAction(),
        "an ordinary folder stole Tab or lost its independent browse action");
    launcher.setScope(Launcher::Folders);
    query({});
    launcher.results()->assign({folder}, {});
    launcher.trigger(0, Launcher::BrowseFolder);
    check(launcher.scope() == Launcher::All && launcher.query() == ordinaryPath + u'\\',
        "the folder menu did not browse inside WinShun or retained a folders-only filter");
    folder.favorite = true;
    folder.offline = true;
    showRow(folder);
    check(!launcher.autocomplete(0) && !hasBrowseAction(), "an offline folder can be browsed");
    folder.offline = false;
    folder.missing = true;
    showRow(folder);
    check(!launcher.autocomplete(0) && !hasBrowseAction(), "a missing folder can be browsed");
    folder.missing = false;
    showRow(folder);
    launcher.setTabEntersFavoriteFolder(false);
    check(tabHint().isEmpty() && !launcher.autocomplete(0), "turning the Tab setting off left stale behavior or hints");
    {
        // GitHub #361, the controller's side (Main.qml's keys: checkFolderSteps):
        // Tab steps into a folder chosen (chooseRow) or completing the path
        // typed, never into one the list put under the keyboard by itself
        // (#81); stepOut goes back the way Tab came, the folder chosen again,
        // and on a path typed a level up.
        QDir(temporary.path()).mkpath(u"ordinary/内层"_s);
        const QString base = QDir::toNativeSeparators(temporary.path());
        const QString inner = ordinaryPath + u"\\内层"_s;
        const QString backHint = QCoreApplication::translate("ws::Launcher", "返回上一级");
        const auto settled = [&] {
            QElapsedTimer timeout;
            timeout.start();
            while (launcher.searching() && timeout.elapsed() < 2000)
                pump(10);
        };
        const auto rowOf = [&](const QString& path) { return launcher.results()->indexOf(path); };
        const auto startRow = [&] { // as Main.qml's selectFirst puts the keyboard
            const int row = launcher.results()->defaultRow();
            launcher.setCurrentRow(row);
            return launcher.results()->pathAt(row);
        };
        const auto tabKeys = [&] { return launcher.keyHints().value(u"tabKeys"_s).toString(); };
        launcher.setScope(Launcher::All);
        query(base + u'\\');
        check(startRow() == base && tabHint() == backHint && tabKeys() == u"Ctrl+Backspace",
            "#361 a folder's listing did not start on the folder itself, offering the way up");
        int row = rowOf(ordinaryPath);
        launcher.setCurrentRow(row);
        check(row > 0 && tabHint() != folderHint && !launcher.autocomplete(row) && launcher.query() == base + u'\\',
            "#361 Tab stepped into a folder nobody chose");
        launcher.chooseRow(row);
        check(tabHint() == folderHint && launcher.autocomplete(row) && launcher.query() == ordinaryPath + u'\\',
            "#361 Tab did not step into the folder chosen");
        settled();
        row = rowOf(inner);
        launcher.setCurrentRow(row);
        launcher.chooseRow(row);
        check(row > 0 && launcher.autocomplete(row) && launcher.query() == inner + u'\\', "#361 Tab did not step on down");
        settled();
        check(launcher.stepOut() && launcher.query() == ordinaryPath + u'\\', "#361 stepOut did not come back a level");
        settled();
        check(startRow() == inner && tabHint() == folderHint, "#361 back out, the folder left was not chosen again");
        check(launcher.stepOut() && launcher.query() == base + u'\\', "#361 stepOut did not come back to the first folder");
        settled();
        check(startRow() == ordinaryPath && tabHint() == folderHint, "#361 back out twice, its folder was not chosen again");
        // A part of a name typed: the folder it completes takes Tab by itself.
        query(base + u"\\ordin"_s);
        check(startRow() == ordinaryPath && tabHint() == folderHint && launcher.autocomplete(0)
                && launcher.query() == ordinaryPath + u'\\',
            "#361 Tab did not complete the folder typed in part");
        settled();
        check(launcher.stepOut() && launcher.query() == base + u"\\ordin"_s, "#361 stepOut did not bring back the path as typed");
        settled();
        check(launcher.stepOut() && launcher.query() == base + u'\\', "#361 stepOut did not take the name typed away first");
        // Typed, not stepped into: a level up, the folder left chosen there.
        query(inner + u'\\');
        check(launcher.stepOut() && launcher.query() == ordinaryPath + u'\\', "#361 stepOut on a path typed did not go up");
        settled();
        check(startRow() == inner && tabHint() == folderHint, "#361 up from a path typed, its folder was not chosen");
        // From the words of a search, in 文件夹: back to them, and to 文件夹.
        launcher.setScope(Launcher::Folders);
        query(u"报告"_s);
        row = rowOf(u"T:\\报告资料"_s);
        launcher.setCurrentRow(row);
        check(row >= 0 && !launcher.autocomplete(row) && launcher.query() == u"报告", "#361 Tab took a folder found but not chosen");
        launcher.chooseRow(row);
        check(launcher.autocomplete(row) && launcher.scope() == Launcher::All && launcher.query() == u"T:\\报告资料\\",
            "#361 Tab did not step into a folder found by the words");
        settled();
        check(launcher.stepOut() && launcher.scope() == Launcher::Folders && launcher.query() == u"报告",
            "#361 stepOut did not bring back the words and their scope");
        settled();
        check(startRow() == u"T:\\报告资料" && tabHint() == folderHint, "#361 back at the words, the folder was not chosen again");
        check(!launcher.stepOut() && launcher.query() == u"报告", "#361 stepOut did something to words that are no path");
        // A prefix's scope comes back with the prefix.
        launcher.setScope(Launcher::All);
        query(u":folder 报告"_s);
        row = rowOf(u"T:\\报告资料"_s);
        launcher.setCurrentRow(row);
        launcher.chooseRow(row);
        check(launcher.autocomplete(row) && launcher.scope() == Launcher::All && launcher.query() == u"T:\\报告资料\\",
            "#361 Tab did not step out of a :folder search");
        settled();
        check(launcher.stepOut() && launcher.query() == u":folder 报告" && launcher.scope() == Launcher::Folders,
            "#361 stepOut lost the :folder prefix");
        settled();
        query({});
        check(launcher.scope() == Launcher::All, "#361 the prefix went, its scope did not");
        // Regex mode: the words are patterns, no names to step into.
        launcher.setRegexMode(true);
        query(u"报告"_s);
        row = rowOf(u"T:\\报告资料"_s);
        launcher.setCurrentRow(row);
        launcher.chooseRow(row);
        check(row >= 0 && !launcher.autocomplete(row) && launcher.query() == u"报告", "#361 Tab stepped into a folder in regex mode");
        launcher.setRegexMode(false);
        query({});
        // GitHub #454, typed in a folder's window: the words are a path from
        // that folder. A part of a name is completed by its folder there, the
        // box going on as the path in full; stepOut brings the window's folder
        // back with the words, searched as it was. A folder found elsewhere,
        // chosen by nobody, keeps Tab for the scopes.
        const QString prefix = base + u"\\ "_s;
        const auto typeIn = [&](const QString& words) {
            launcher.setTypingFolder(prefix);
            query(prefix + words);
            settled();
        };
        typeIn(u"ordin"_s);
        check(startRow() == ordinaryPath && tabHint() == folderHint && launcher.autocomplete(0)
                && launcher.query() == ordinaryPath + u'\\' && launcher.typingFolder().isEmpty(),
            "#454 Tab did not complete the folder typed in part in a folder's window");
        settled();
        check(launcher.stepOut() && launcher.query() == prefix + u"ordin"_s && !launcher.typingFolder().isEmpty(),
            "#454 stepOut did not come back to the folder's window and its words");
        settled();
        check(startRow() == ordinaryPath && tabHint() == folderHint, "#454 back out, the folder left was not chosen again");
        typeIn(u"ordinary\\内"_s);
        row = rowOf(inner);
        launcher.setCurrentRow(row);
        check(row >= 0 && launcher.autocomplete(row) && launcher.query() == inner + u'\\',
            "#454 Tab did not complete a path typed from the window's folder");
        settled();
        check(launcher.stepOut() && launcher.query() == prefix + u"ordinary\\内"_s, "#454 stepOut lost the path typed from the window's folder");
        typeIn(u"报告"_s);
        row = rowOf(u"T:\\报告资料"_s);
        launcher.setCurrentRow(row);
        check(row >= 0 && !launcher.autocomplete(row) && launcher.query() == prefix + u"报告"_s,
            "#454 Tab took a folder found elsewhere that nobody chose");
        launcher.chooseRow(row);
        check(launcher.autocomplete(row) && launcher.query() == u"T:\\报告资料\\", "#454 Tab did not step into the folder chosen");
        settled();
        check(launcher.stepOut() && launcher.query() == prefix + u"报告"_s && !launcher.typingFolder().isEmpty(),
            "#454 stepOut from a folder chosen did not come back to the folder's window");
        {
            // GitHub #430: a terminal opened while typing in a folder's window
            // opens in that folder, whichever row found it: its program as a
            // file (pwsh.exe: the row Enter was on for the reporter, whose
            // terminal came up in its own folder with 0.51.0, which only
            // looked at the app's row), or the app. Said in the footer before
            // Enter. Never for an app that runs something else in a terminal.
            QDir(temporary.path()).mkpath(u"tools"_s);
            const QString program = QDir::toNativeSeparators(temporary.filePath(u"tools/pwsh.exe"_s));
            {
                QFile file(program);
                check(file.open(QIODevice::WriteOnly), "#430 the terminal's program could not be written");
            }
            std::optional<Launcher::TerminalRequest> asked;
            launcher.setTerminalOpener([&](const Launcher::TerminalRequest& request) {
                asked = request;
                return true;
            });
            const auto found = [&](const SearchResult& row, const QString& typed) {
                query(typed);
                settled();
                launcher.results()->assign({row}, {});
                launcher.setCurrentRow(-1);
                launcher.setCurrentRow(0);
                asked.reset();
            };
            const auto enterHint = [&] { return launcher.keyHints().value(u"enter"_s).toString(); };
            const QString hereHint = QCoreApplication::translate("ws::Launcher", "在此文件夹打开");
            const QString openHint = QCoreApplication::translate("ws::Launcher", "打开");
            const auto askedFor = [&](const QString& terminal, const QString& itsProgram, bool admin) {
                return asked && asked->terminal == terminal && asked->program == itsProgram
                    && pathtext::sameFolder(asked->folder, base) && asked->asAdministrator == admin;
            };
            const SearchResult file {.name = u"pwsh.exe"_s, .path = program};
            launcher.setTypingFolder(prefix);
            found(file, prefix + u"pwsh"_s);
            check(enterHint() == hereHint, "#430 the footer did not say a terminal's program opens in the folder typed in");
            launcher.trigger(0, Launcher::Open);
            check(askedFor(u"pwsh"_s, program, false), "#430 a terminal's program found as a file did not open in the folder typed in");
            const SearchResult app {.name = u"PowerShell 7 (x64)"_s, .path = u"shell:AppsFolder\\WinShun.Test.Pwsh"_s,
                .app = AppKind::Desktop, .elevatable = true, .target = program};
            found(app, prefix + u"pwsh"_s);
            check(enterHint() == hereHint, "#430 the footer did not say a terminal app opens in the folder typed in");
            launcher.trigger(0, Launcher::Open);
            check(askedFor(u"pwsh"_s, program, false), "#430 a terminal app did not open in the folder typed in");
            // What a row does is asked of terminalTypedIn alone, which the
            // footer shows: nothing is started for the rows that keep 打开.
            SearchResult prompt = app; // x64 Native Tools Command Prompt: cmd /k vcvars64.bat
            prompt.hosted = true;
            found(prompt, prefix + u"pwsh"_s);
            check(enterHint() == openHint, "#430 an app that runs something else in a terminal was taken for the terminal");
            found({.name = u"报告.txt"_s, .path = QDir::toNativeSeparators(temporary.filePath(u"报告.txt"_s))}, prefix + u"报告"_s);
            check(enterHint() == openHint, "#430 a file that is no terminal lost its 打开");
            found({.name = u"pwsh.exe"_s, .path = QDir::toNativeSeparators(temporary.filePath(u"tools"_s)), .isDir = true},
                prefix + u"pwsh"_s);
            check(enterHint() != hereHint, "#430 a folder named as a terminal was taken for one");
            launcher.setTypingFolder({});
            found(file, u"pwsh"_s);
            check(enterHint() == openHint, "#430 not typed in a folder, a terminal's program lost its 打开");
            found(app, u"pwsh"_s);
            check(enterHint() == openHint, "#430 not typed in a folder, a terminal app lost its 打开");
            // Last: as administrator may be remembered for the row (GitHub #313).
            launcher.setTypingFolder(prefix);
            found(file, prefix + u"pwsh"_s);
            launcher.trigger(0, Launcher::RunAsAdmin);
            check(askedFor(u"pwsh"_s, program, true), "#430 as administrator, a terminal's program did not open in the folder typed in");
            launcher.setTerminalOpener({});
        }
        launcher.setTypingFolder({});
        query({});
    }
    SearchResult suggestion {.name = u"Search suggestion"_s, .app = AppKind::Web,
        .keyword = u"example"_s, .words = u"report"_s, .suggestion = true};
    showRow(suggestion);
    check(launcher.autocomplete(0) && launcher.query() == u"example report", "web suggestion completion changed");
    {
        // GitHub #303: a site's own row (found by a part of its keyword, or
        // by its name) takes Tab too: its keyword and a space, to type the
        // words after. A page that searches nothing keeps Tab for the scopes.
        launcher.setWebShortcuts({{.keyword = u"example"_s, .name = u"Example"_s, .url = u"https://example.com/?q=%s"_s},
            {.keyword = u"page"_s, .name = u"Page"_s, .url = u"https://example.com/page"_s}});
        const QString completeHint = QCoreApplication::translate("ws::Launcher", "补全");
        const SearchResult site {.name = u"Example"_s, .app = AppKind::Web, .keyword = u"example"_s};
        showRow(site);
        check(tabHint() == completeHint && launcher.autocomplete(0) && launcher.query() == u"example ",
            "Tab on a site's row did not put its keyword in the box");
        launcher.results()->assign({site}, {});
        launcher.setCurrentRow(-1);
        launcher.setCurrentRow(0);
        check(!launcher.autocomplete(0) && launcher.query() == u"example ", "Tab completed a site's keyword already in the box");
        showRow(SearchResult {.name = u"Page"_s, .app = AppKind::Web, .keyword = u"page"_s});
        check(tabHint().isEmpty() && !launcher.autocomplete(0), "Tab completed the keyword of a page that takes no words");
        launcher.setWebShortcuts({});
    }
    {
        // GitHub #116: Enter on a file whose server does not answer
        // (TEST-NET-1, nothing there) says "正在连接 …" at once, the window
        // never waiting for the network; "连不上 …" once the probe and
        // Windows gave up, off the UI thread.
        const SearchResult remote {.name = u"报告.txt"_s, .path = u"\\\\192.0.2.1\\share\\报告.txt"_s};
        showRow(remote);
        QElapsedTimer enter;
        enter.start();
        quint64 checks = launcher.serverChecksStarted();
        launcher.trigger(0, Launcher::Open);
        const qint64 returned = enter.elapsed();
        const QString connecting = QCoreApplication::translate("ws::Launcher", "正在连接 %1…").arg(u"192.0.2.1"_s);
        check(returned < 100 && launcher.statusText() == connecting, "Enter on an unreachable share held the window up or said nothing");
        const QString cannot = QCoreApplication::translate("ws::Launcher", "连不上 %1（离线或不在同一网络）").arg(u"192.0.2.1"_s);
        while (launcher.statusText() != cannot && enter.elapsed() < 30000)
            pump(50);
        check(launcher.statusText() == cannot, "no 连不上 for an unreachable share");
        say(u"#116 Enter on \\\\192.0.2.1\\share\\报告.txt: 正在连接 shown as Enter returned, %1 ms; 连不上 after %2 ms; checks started %3"_s
                .arg(returned)
                .arg(enter.elapsed())
                .arg(launcher.serverChecksStarted() - checks));

        // Its menu opened while it waits (Main.qml's openContextMenu): the
        // wait is dropped, and nothing is opened or said for it later.
        showRow(remote);
        launcher.trigger(0, Launcher::Open);
        const bool waited = launcher.statusText() == connecting;
        launcher.dropServerWait();
        const bool cleared = launcher.statusText() != connecting;
        QElapsedTimer menu;
        menu.start();
        bool saidLater = false;
        while (!saidLater && menu.elapsed() < 10000) { // the check ends after 8 s
            pump(50);
            saidLater = launcher.statusText() == cannot;
        }
        check(waited && cleared && !saidLater, "a menu opened while waiting for a server left the wait on");
        say(u"#116 right-click while waiting: 正在连接 %1, gone at once %2, 连不上 in the next 10 s %3"_s
                .arg(waited ? u"shown"_s : u"NOT shown"_s, cleared ? u"yes"_s : u"NO"_s, saidLater ? u"YES"_s : u"no"_s));

        // Enter held (repeating at 30 a second): one check for the row,
        // answered once, for the newest press.
        showRow(remote);
        checks = launcher.serverChecksStarted();
        QElapsedTimer held;
        held.start();
        qint64 slowest = 0;
        for (int i = 0; i < 30; ++i) {
            QElapsedTimer press;
            press.start();
            launcher.trigger(0, Launcher::Open);
            slowest = std::max(slowest, press.elapsed());
            pump(33);
        }
        const qint64 pressedFor = held.elapsed();
        const quint64 started = launcher.serverChecksStarted() - checks;
        const bool stillWaiting = launcher.statusText() == connecting;
        while (launcher.statusText() != cannot && held.elapsed() < 30000)
            pump(50);
        check(started == 1 && stillWaiting && slowest < 100 && launcher.statusText() == cannot,
            "Enter held on an unreachable share started a check per press, or held the window up");
        say(u"#116 Enter held, 30 presses over %1 ms: checks started %2, slowest press %3 ms, 正在连接 after the last %4, 连不上 %5 ms after the first"_s
                .arg(pressedFor)
                .arg(started)
                .arg(slowest)
                .arg(stillWaiting ? u"yes"_s : u"NO"_s)
                .arg(held.elapsed()));

        // Ctrl+C on two selected rows there: copied at once, no server asked
        // (Explorer finds out on pasting), as for one row; nothing lost. The
        // clipboard (and the user's history in it) left alone.
        const SearchResult second {.name = u"附件.txt"_s, .path = u"\\\\192.0.2.1\\share\\附件.txt"_s};
        launcher.setScope(Launcher::All);
        query({});
        launcher.results()->assign({remote, second}, {});
        launcher.setCurrentRow(0);
        launcher.selectRange(0, 1, false);
        QStringList copied;
        launcher.setFileCopier([&copied](const QStringList& files) { copied = files; });
        checks = launcher.serverChecksStarted();
        QElapsedTimer copy;
        copy.start();
        launcher.triggerSelection(Launcher::CopyItem); // Main.qml's act() with rows selected
        const qint64 copyTook = copy.elapsed();
        const QString copiedText = QCoreApplication::translate("ws::Launcher", "已复制 %Ln 项，可在资源管理器中粘贴", nullptr, 2);
        check(copied.size() == 2 && copyTook < 100 && launcher.statusText() == copiedText
                && launcher.serverChecksStarted() == checks,
            "Ctrl+C on a selection on an unreachable share was lost or waited for the server");
        say(u"#116 Ctrl+C on 2 selected rows there: %1 file(s) handed to the clipboard in %2 ms, checks started %3, footer \"%4\""_s
                .arg(copied.size())
                .arg(copyTook)
                .arg(launcher.serverChecksStarted() - checks)
                .arg(launcher.statusText()));
        launcher.setFileCopier({});
        launcher.clearSelection();
    }
    query({}); // let the last search settle before its controller and engine go away
    say(u"launcher prefix, panel-sort and favorite Tab regressions: real controllers/engine over isolated fixtures"_s);

    // GitHub #344: a program command's words looked for as paths, listed
    // above its own row; the first one current, Enter named by the command.
    {
        const QString suggestFolder = temporary.filePath(u"plugins/test.suggest"_s);
        QDir().mkpath(suggestFolder);
        QFile suggest(QDir(suggestFolder).filePath(u"plugin.json"_s));
        check(suggest.open(QIODevice::WriteOnly), "could not create the isolated suggest plugin");
        suggest.write(R"({"manifest":1,"id":"test.suggest","name":"Suggest fixture","version":"1.0.0","commands":[
            {"id":"open","keyword":"edit","title":"用编辑器打开","run":{"program":"C:\\none\\editor.exe","args":"%s","suggest":"paths"}},
            {"id":"dir","keyword":"indir","title":"在终端打开","run":{"program":"C:\\none\\term.exe","args":"-d %s","suggest":"folders"}},
            {"id":"txt","keyword":"note","title":"用记事本打开","run":{"program":"C:\\none\\note.exe","args":"%s","suggest":"files"}}]})");
        suggest.close();
        plugin::Host host({.userPluginDir = temporary.filePath(u"plugins"_s)});
        host.catalog().scan();
        host.setEnabled(u"test.suggest"_s, true);
        launcher.setPluginHost(&host);
        launcher.setPanel(false);
        const auto rows = [&] {
            QStringList names;
            for (int i = 0; i < launcher.results()->count(); ++i) {
                const SearchResult* r = launcher.results()->at(i);
                names.append(r->isPlugin() ? u"[" + r->name + u"]" : r->name);
            }
            return names;
        };
        const auto settled = [&](const QString& text) {
            query(text);
            pump(100);
            query(text); // the plugin's row and the names', both in
        };
        settled(u"edit 报告"_s);
        const QStringList paths = rows();
        check(paths.size() == 4 && paths.last() == u"[用编辑器打开]" && !paths.first().startsWith(u'['),
            "#344: paths were not listed above the command's row");
        check(paths.contains(u"报告资料"_s) && paths.contains(u"报告.txt"_s), "#344: a file or a folder was missing");
        check(launcher.currentRow() == 0 && launcher.keyHints().value(u"enter"_s).toString() == u"用编辑器打开",
            "#344: the first path was not current, or Enter did not say what it does");
        say(u"#344 edit 报告: %1; Enter: %2"_s.arg(paths.join(u", "_s), launcher.keyHints().value(u"enter"_s).toString()));
        settled(u"indir 报告"_s);
        check(rows() == QStringList({u"报告资料"_s, u"[在终端打开]"_s}), "#344: folders only listed something else");
        say(u"#344 indir 报告: %1"_s.arg(rows().join(u", "_s)));
        settled(u"note 报告"_s);
        check(!rows().contains(u"报告资料"_s) && rows().contains(u"报告.txt"_s) && rows().last() == u"[用记事本打开]",
            "#344: files only listed a folder");
        say(u"#344 note 报告: %1"_s.arg(rows().join(u", "_s)));
        settled(u"edit "_s);
        check(rows() == QStringList({u"[用编辑器打开]"_s}), "#344: the keyword alone listed paths");
        query({});
        launcher.setPluginHost(nullptr);
    }
    // ... and Enter on one: the program started with that path as %s.
    {
        const QString picked = QDir::toNativeSeparators(temporary.filePath(u"picked.txt"_s));
        const QString folder = temporary.filePath(u"plugins/test.pick"_s);
        QDir().mkpath(folder);
        QFile manifest(QDir(folder).filePath(u"plugin.json"_s));
        check(manifest.open(QIODevice::WriteOnly), "could not create the isolated pick plugin");
        const QJsonObject run {{u"program"_s, u"%SystemRoot%\\System32\\cmd.exe"_s},
            {u"args"_s, u"/d /c echo %s>\""_s + picked + u'"'}, {u"suggest"_s, u"paths"_s}};
        manifest.write(QJsonDocument(QJsonObject {{u"manifest"_s, 1}, {u"id"_s, u"test.pick"_s}, {u"name"_s, u"Pick fixture"_s},
            {u"version"_s, u"1.0.0"_s}, {u"permissions"_s, QJsonArray {u"processes"_s}},
            {u"commands"_s, QJsonArray {QJsonObject {{u"id"_s, u"pick"_s}, {u"keyword"_s, u"pick"_s}, {u"title"_s, u"交给 cmd"_s}, {u"run"_s, run}}}}})
                .toJson());
        manifest.close();
        plugin::Host host({.userPluginDir = temporary.filePath(u"plugins"_s)});
        host.catalog().scan();
        host.setEnabled(u"test.pick"_s, true);
        launcher.setPluginHost(&host);
        query(u"pick outside"_s);
        pump(100);
        query(u"pick outside"_s);
        const SearchResult* first = launcher.results()->at(0);
        check(first && !first->isPlugin() && first->name == u"outside.csv", "#344: the path was not the first row");
        launcher.trigger(0, Launcher::Open);
        QElapsedTimer wait;
        wait.start();
        QByteArray got;
        while (wait.elapsed() < 5000 && got.trimmed().isEmpty()) {
            pump(50);
            QFile out(picked);
            if (out.open(QIODevice::ReadOnly))
                got = out.readAll();
        }
        // An ASCII path: the same in whatever code page cmd writes.
        check(QString::fromLatin1(got.trimmed()) == QDir::toNativeSeparators(first ? first->path : QString()),
            "#344: Enter did not hand the path over");
        say(u"#344 Enter on %1: the program got \"%2\""_s.arg(first ? first->path : QString(), QString::fromLatin1(got.trimmed())));
        query({});
        launcher.setPluginHost(nullptr);
    }
    // GitHub #395: what is typed after a plugin's keyword goes into the
    // search history too, unless its command keeps it out ("history": false).
    {
        const QString folder = temporary.filePath(u"plugins/test.history"_s);
        QDir().mkpath(folder);
        QFile manifest(QDir(folder).filePath(u"plugin.json"_s));
        check(manifest.open(QIODevice::WriteOnly), "could not create the isolated history plugin");
        manifest.write(R"({"manifest":1,"id":"test.history","name":"History fixture","version":"1.0.0","commands":[
            {"id":"sum","keyword":"sum","title":"Sum","run":{"items":[{"id":"r","title":"21"}]}},
            {"id":"hide","keyword":"hide","title":"Hidden","history":false,"run":{"items":[{"id":"r","title":"x"}]}},
            {"id":"calc","keyword":"calc","mode":"instant","title":"Calc","run":{"items":[{"id":"r","title":"42"}]}}]})");
        manifest.close();
        plugin::Host host({.userPluginDir = temporary.filePath(u"plugins"_s)});
        host.catalog().scan();
        host.setEnabled(u"test.history"_s, true);
        launcher.setPluginHost(&host);
        query(u"sum 3*7"_s);
        launcher.rememberQuery();
        check(launcher.pluginKeyword() == u"sum" && launcher.queryHistory().value(0) == u"sum 3*7",
            "#395: a plugin keyword's search did not go into the search history");
        query(u"hide p@ss"_s);
        launcher.rememberQuery();
        check(launcher.pluginKeyword() == u"hide" && launcher.queryHistory().value(0) == u"sum 3*7"
                && !launcher.queryHistory().contains(u"hide p@ss"_s),
            "#395: a command with \"history\": false was kept in the search history");
        say(u"#395 search history after \"sum 3*7\" and \"hide p@ss\": %1"_s.arg(launcher.queryHistory().join(u" | "_s)));
        // GitHub #411: the keyword and its words looked for as names instead (Shift+Tab).
        query(u"sum 3*7"_s);
        check(launcher.keyHints().value(u"tabKeys"_s).toString() == u"Shift+Tab", "#411: keyword mode did not offer Shift+Tab");
        check(launcher.searchKeywordAsWords(), "#411: Shift+Tab was refused in keyword mode");
        query(launcher.query());
        check(launcher.query() == u"\"sum\" 3*7" && launcher.pluginKeyword().isEmpty() && launcher.queryError().isEmpty(),
            "#411: Shift+Tab did not turn the keyword into a quoted word of the name search");
        check(!launcher.searchKeywordAsWords(), "#411: Shift+Tab claimed a keyword with none there");
        say(u"#411 Shift+Tab on \"sum 3*7\": the box reads %1, keyword \"%2\""_s.arg(launcher.query(), launcher.pluginKeyword()));
        // GitHub #479: a keyword typed alone, nothing after it, is no keyword
        // mode, though its row leads the list (a list command's hint row, an
        // instant one's answer): Shift+Tab went back a scope, to 内容. It
        // quotes the word as in keyword mode, and the footer says so where Tab
        // has nothing of its own to say.
        for (const QString& alone : {u"sum"_s, u"calc"_s}) {
            query(alone);
            pump(100);
            query(alone); // the plugin's answer in
            const SearchResult* first = launcher.results()->at(0);
            check(launcher.pluginKeyword().isEmpty() && first && first->isPlugin(),
                "#479: the keyword typed alone did not lead the list, or took it");
            const QString tabHint = launcher.keyHints().value(u"tabKeys"_s).toString() + u' '
                + launcher.keyHints().value(u"tab"_s).toString();
            check(launcher.searchKeywordAsWords(), "#479: Shift+Tab did not quote a keyword typed alone");
            query(launcher.query());
            bool pluginRow = false;
            for (int i = 0; i < launcher.results()->count(); ++i)
                pluginRow = pluginRow || launcher.results()->at(i)->isPlugin();
            check(launcher.query() == u'"' + alone + u"\" " && launcher.scope() == Launcher::All && !pluginRow,
                "#479: the quoted keyword still opened its plugin, or the scope changed");
            say(u"#479 Shift+Tab on \"%1\" alone (footer: %2): the box reads %3"_s.arg(alone, tabHint, launcher.query()));
        }
        query(u"calc"_s);
        pump(100);
        query(u"calc"_s);
        check(launcher.keyHints().value(u"tabKeys"_s).toString() == u"Shift+Tab",
            "#479: an instant command's keyword alone did not offer Shift+Tab");
        query(u"su"_s); // keywords only begin with it: the list is the search's, Shift+Tab the scopes'
        check(!launcher.searchKeywordAsWords(), "#479: Shift+Tab claimed a word a keyword only begins with");
        query({});
        launcher.setPluginHost(nullptr);
    }

    const QString pluginFolder = temporary.filePath(u"plugins/test.columns"_s);
    QDir().mkpath(pluginFolder);
    QFile manifest(QDir(pluginFolder).filePath(u"plugin.json"_s));
    check(manifest.open(QIODevice::WriteOnly), "could not create the isolated metadata plugin");
    manifest.write(R"({"manifest":1,"id":"test.columns","name":"Metadata fixture","version":"1.0.0",
        "commands":[{"id":"rows","keyword":"metadata","title":"Metadata","run":{"items":[
            {"id":"old","title":"Old.pdf","modified":"2024-01-01T00:00:00Z","size":10},
            {"id":"new","title":"New.pdf","modified":"2026-10-01T00:00:00Z","size":2097152},
            {"id":"zero","title":"Zero.pdf","modified":1790812800,"size":0},
            {"id":"legacy","title":"Legacy.pdf"}]}}]})");
    manifest.close();
    plugin::Host host({.userPluginDir = temporary.filePath(u"plugins"_s)});
    host.catalog().scan();
    host.setEnabled(u"test.columns"_s, true);
    launcher.setPluginHost(&host);
    launcher.setPanel(true);
    launcher.chooseFileType(-1);
    query(u"metadata "_s);
    check(launcher.results()->count() == 4, "metadata plugin did not supply its full list");
    launcher.setDateRange(u"2026-01-01"_s, u"2026-12-31"_s);
    pump(50);
    check(launcher.results()->count() == 3, "plugin date filtering or legacy compatibility failed");
    // The boxes take a unit as well as a bare number of MB, and mark what they cannot read (GitHub #394).
    check(launcher.readsAsSize(u"40 kb"_s) && launcher.readsAsSize(u"1.5"_s) && launcher.readsAsSize(u" "_s)
            && !launcher.readsAsSize(u"40 kilo"_s) && launcher.readsAsDate(u"2026"_s) && launcher.readsAsDate(u"2026/3/5"_s)
            && !launcher.readsAsDate(u"2026-13"_s),
        "the panel's size or date boxes misread what was typed");
    launcher.setSizeRange({}, u"1 KB"_s);
    pump(50);
    bool bigKept = false;
    for (int i = 0; i < launcher.results()->count(); ++i)
        bigKept = bigKept || (launcher.results()->at(i) && launcher.results()->at(i)->name == u"New.pdf");
    check(!bigKept, "a size typed with its unit (1 KB) was not taken as the bound");
    launcher.setSizeRange(u"1"_s, {});
    pump(50);
    check(launcher.results()->count() == 2, "plugin size filtering or unknown sizes failed");
    launcher.sortBy(int(SortKey::Size));
    check(launcher.results()->at(0) && launcher.results()->at(0)->name == u"New.pdf", "plugin size sorting failed");
    launcher.chooseFileType(0);
    pump(50);
    check(launcher.pluginKeyword() == u"metadata" && launcher.results()->count() == 2,
        "choosing a file type left the active plugin command");
    launcher.clearFilters();
    query({});
    launcher.setPluginHost(nullptr);
    say(u"plugin date/size/type filters and local sorting: real host, merge and launcher with isolated zero-code plugin"_s);

    // The actual search panel: local mouse events over its headers exercise
    // resizing, moving and sorting. Its column preferences use only this
    // temporary profile, never the running user's INI file.
    launcher.panelColumns()->load(temporary.filePath(u"panel.ini"_s));
    launcher.panelColumns()->reset();
    launcher.setPanel(true);
    launcher.chooseFileType(-1);
    launcher.setScope(Launcher::All);
    query(u"报告"_s);
    WindowFrame frame(false);
    Placement placement(temporary.filePath(u"state.ini"_s), u"Launcher"_s);
    QQmlComponent component(qmlEngine);
    component.setData(R"(
        import QtQuick
        import WinShun
        Window {
            id: panelFixture
            required property Launcher controller
            required property WindowFrame frame
            required property Placement placement
            width: 1200; height: 650; color: Theme.background
            // The style's match colour and weight, as Main.qml gives the real one.
            Binding { target: panelFixture.controller.results; property: "highlightColor"; value: Theme.matchColor }
            Binding { target: panelFixture.controller.results; property: "highlightWeight"; value: Theme.matchWeight }
            Panel { anchors.fill: parent; launcher: panelFixture.controller; frame: panelFixture.frame; placement: panelFixture.placement }
        }
    )", QUrl(u"qrc:/qt/qml/WinShun/PanelRegression.qml"_s));
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {u"controller"_s, QVariant::fromValue(&launcher)}, {u"frame"_s, QVariant::fromValue(&frame)},
        {u"placement"_s, QVariant::fromValue(&placement)}}));
    auto* panelWindow = qobject_cast<QQuickWindow*>(object.get());
    if (!panelWindow) { qWarning().noquote() << "panel regression:" << component.errorString(); return; }
    panelWindow->create();
    launcher.setWindow(panelWindow);
    frame.setWindow(panelWindow);
    frame.setResizable(true);
    placement.setWindow(panelWindow);
    showOffScreen(panelWindow);
    pump(250);
    settle(panelWindow);
    check(saveGrab(panelWindow, output.filePath(u"panel-default.png"_s)), "could not render default panel");
    // The 自定义 size boxes (GitHub #394): "40 kb" taken, what cannot be read marked.
    launcher.setSizeRange(u"40 kb"_s, u"abc"_s);
    settle(panelWindow);
    check(saveGrab(panelWindow, output.filePath(u"panel-size-bounds.png"_s)), "could not render the size boxes");
    launcher.setSizeRange({}, {});
    launcher.setSizeChoice(0);
    settle(panelWindow);
    bool sawFolderSize = false;
    for (int row = 0; row < launcher.results()->count(); ++row) {
        if (!launcher.results()->at(row)->isDir) continue;
        sawFolderSize = true;
        const QModelIndex item = launcher.results()->index(row);
        QElapsedTimer wait;
        wait.start();
        while (!launcher.results()->data(item, ResultModel::SizeRole).toString().startsWith(u"≈") && wait.elapsed() < 2000)
            pump(10);
        check(launcher.results()->data(item, ResultModel::SizeRole).toString().startsWith(u"≈"),
            "folder size did not reach the production result model asynchronously");
        check(launcher.results()->data(item, ResultModel::SizeRole).toString() == u"≈ %1"_s.arg(sizeText(0)),
            "empty folder estimate used a different size format from file rows");
    }
    check(sawFolderSize, "folder size regression did not include a folder result");
    {
        SearchResults original;
        for (int row = 0; row < launcher.results()->count(); ++row) original.push_back(*launcher.results()->at(row));
        SearchResults extra;
        if (!original.isEmpty()) {
            for (int i = 0; i < 60; ++i) extra.push_back(original.first());
            launcher.results()->append(extra);
            settle(panelWindow, 2);
            auto* scroll = visualNamed(panelWindow->contentItem(), u"panelResultScrollBar"_s);
            check(scroll && scroll->isVisible(), "scrollbar regression did not exercise an overflowing list");
            if (scroll && scroll->isVisible()) {
                const HWND handle = reinterpret_cast<HWND>(panelWindow->winId());
                POINT origin {};
                ::ClientToScreen(handle, &origin);
                RECT client {};
                ::GetClientRect(handle, &client);
                const qreal dpr = panelWindow->devicePixelRatio();
                const QPointF centre = scroll->mapToScene(QPointF(scroll->width() / 2, scroll->height() / 2));
                const int y = origin.y + qRound(centre.y() * dpr);
                check(::SendMessageW(handle, WM_NCHITTEST, 0, MAKELPARAM(origin.x + client.right - 1, y)) == HTRIGHT,
                    "visible scrollbar stole the native right resize edge");
                check(::SendMessageW(handle, WM_NCHITTEST, 0, MAKELPARAM(origin.x + qRound(centre.x() * dpr), y)) == HTCLIENT,
                    "scrollbar's thumb was consumed by window resizing");
                check(saveGrab(panelWindow, output.filePath(u"panel-scroll-resize.png"_s)), "could not render scrollbar resize boundary");
            }
            launcher.results()->assign(std::move(original), {u"报告"_s});
            settle(panelWindow, 2);
        }
    }
    // The columns' own scroll bar: there only while they are wider than the
    // list, and no room is kept for it under the rows otherwise (GitHub #310:
    // it lay across the whole list whatever the widths).
    {
        auto* list = visualNamed(panelWindow->contentItem(), u"panelResultList"_s);
        auto* bar = visualNamed(panelWindow->contentItem(), u"panelColumnsScrollBar"_s);
        check(list && bar, "panel list or its columns scroll bar missing");
        if (list && bar) {
            const auto widths = [&] {
                int total = 0;
                for (const QVariant& column : launcher.panelColumns()->visibleColumns())
                    total += column.toMap().value(u"width"_s).toInt();
                return total;
            };
            const int name = launcher.panelColumns()->visibleColumns()[0].toMap().value(u"width"_s).toInt();
            launcher.panelColumns()->resize(u"name"_s, 120);
            settle(panelWindow, 2);
            check(widths() < list->width(), "columns scroll bar regression needs columns narrower than the list");
            check(!bar->isVisible(), "columns scroll bar shown although every column fits");
            check(list->property("bottomMargin").toReal() == 4, "room kept under the rows for a scroll bar that is not there");
            check(saveGrab(panelWindow, output.filePath(u"panel-columns-fit.png"_s)), "could not render fitting columns");
            launcher.panelColumns()->resize(u"name"_s, 2000);
            settle(panelWindow, 2);
            check(widths() > list->width() && bar->isVisible() && bar->property("size").toReal() < 1,
                "columns scroll bar missing although the columns are wider than the list");
            check(list->property("bottomMargin").toReal() == 14, "rows not kept clear of the columns scroll bar");
            check(saveGrab(panelWindow, output.filePath(u"panel-columns-wide.png"_s)), "could not render overflowing columns");
            launcher.panelColumns()->resize(u"name"_s, name);
            settle(panelWindow, 2);
            check(launcher.panelColumns()->visibleColumns()[0].toMap().value(u"width"_s).toInt() == name,
                "columns scroll bar regression did not put the name column back");
        }
    }
    const auto mouse = [&](QEvent::Type type, const QPointF& at, Qt::MouseButton button, Qt::MouseButtons held) {
        QMouseEvent event(type, at, panelWindow->mapToGlobal(at.toPoint()), button, held, {});
        QCoreApplication::sendEvent(panelWindow, &event);
    };
    const auto drag = [&](const QString& name, QPointF delta) {
        auto* item = visualNamed(panelWindow->contentItem(), name);
        if (!item) { check(false, "panel header or divider missing"); return; }
        const QPointF at = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
        mouse(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, at + delta, Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, at + delta, Qt::LeftButton, {});
        settle(panelWindow, 2);
    };
    drag(u"columnResize-name"_s, QPointF(80, 0));
    check(launcher.panelColumns()->visibleColumns()[0].toMap().value(u"width"_s).toInt() == 360,
        "dragging the separator did not resize the column");
    drag(u"columnHeader-path"_s, QPointF(-400, 0));
    check(launcher.panelColumns()->visibleColumns()[0].toMap().value(u"id"_s).toString() == u"path",
        "dragging the header did not move the column");
    launcher.panelColumns()->toggle(u"created"_s);
    launcher.panelColumns()->toggle(u"type"_s);
    launcher.panelColumns()->toggle(u"source"_s);
    launcher.panelColumns()->toggle(u"folder"_s);
    launcher.panelColumns()->toggle(u"path"_s);
    launcher.panelColumns()->resize(u"name"_s, 230);
    launcher.panelColumns()->resize(u"modified"_s, 170);
    launcher.panelColumns()->move(3, 1); // put Created next to Name
    const auto columns = launcher.panelColumns()->visibleColumns();
    PanelColumns reloaded;
    reloaded.load(temporary.filePath(u"panel.ini"_s));
    check(reloaded.visibleColumns() == columns, "panel column preferences did not persist");
    SearchResult plugin {.name = u"2026 年项目发票.pdf"_s, .path = u"plugin:fixture:invoice"_s,
        .modified = 1792857600, .created = 1782864000, .size = 245760, .app = AppKind::Plugin};
    plugin.plugin.row = std::make_shared<PluginRow>(PluginRow {.source = u"发票库"_s, .icon = u"glyph:U+EA86"_s,
        .openKind = PluginRow::OpenKind::Path, .openTarget = u"C:\\发票\\2026 年项目发票.pdf"_s});
    SearchResult legacy {.name = u"未提供文件信息的插件条目"_s, .path = u"plugin:fixture:legacy"_s, .app = AppKind::Plugin};
    legacy.plugin.row = std::make_shared<PluginRow>(PluginRow {.source = u"旧版插件"_s, .icon = u"glyph:U+EA86"_s});
    {
        // GitHub #448: 大图 of a plugin's row that opens a picture (图片文字搜索's)
        // is that picture, as the file's own row's; with no file, the icon.
        SearchResult picture {.name = u"牛蛙.jpg"_s, .path = u"plugin:fixture:ocr"_s, .modified = 1792857600, .app = AppKind::Plugin};
        picture.plugin.row = std::make_shared<PluginRow>(PluginRow {.source = u"图片文字搜索"_s, .icon = u"glyph:U+EB9F"_s,
            .openKind = PluginRow::OpenKind::Path, .openTarget = u"C:/图片/牛蛙.jpg"_s});
        SearchResult mail = legacy;
        mail.path = u"plugin:fixture:mail"_s;
        mail.plugin.row = std::make_shared<PluginRow>(PluginRow {.source = u"邮件"_s, .openKind = PluginRow::OpenKind::Path,
            .openTarget = u"C:\\邮件\\牛蛙.jpg"_s, .item = QJsonObject {{u"details"_s, true}}});
        launcher.results()->assign({picture, legacy, mail}, {});
        const auto bigPicture = [&](int row) {
            return launcher.results()->data(launcher.results()->index(row), ResultModel::GalleryThumbnailRole).toString();
        };
        check(bigPicture(0) == ThumbnailProvider::url(u"C:\\图片\\牛蛙.jpg"_s, 1792857600),
            "大图 of a plugin's picture row is not that picture (GitHub #448)");
        check(bigPicture(1).isEmpty() && bigPicture(2).isEmpty(), "大图 of a plugin's row with no file of its own is not its icon");
    }
    launcher.results()->assign({plugin, legacy}, {});
    settle(panelWindow);
    check(saveGrab(panelWindow, output.filePath(u"panel-plugin-metadata.png"_s)), "could not render plugin metadata columns");
    if (auto* header = visualNamed(panelWindow->contentItem(), u"columnHeader-created"_s)) {
        const QPointF at = header->mapToScene(QPointF(header->width() / 2, header->height() / 2));
        mouse(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, at, Qt::LeftButton, {});
        check(launcher.panelSortKey() == int(SortKey::Created), "created column did not sort on click");
        mouse(QEvent::MouseButtonPress, at, Qt::RightButton, Qt::RightButton);
        mouse(QEvent::MouseButtonRelease, at, Qt::RightButton, {});
        pump(200);
        if (auto* menu = panelWindow->findChild<QObject*>(u"panelColumnsMenu"_s)) {
            check(menu->property("visible").toBool(), "column context menu did not open on right click");
            QMetaObject::invokeMethod(menu, "close");
        } else check(false, "column context menu missing");
    } else check(false, "created column header missing");
    if (gallery) {
        launcher.clearFilters();
        launcher.chooseFileType(-1);
        launcher.setScope(Launcher::All);
        query({});
        const QStringList names {u"年度报告 2026.pdf"_s, u"季度销售报告.xlsx"_s,
            u"项目验收报告.docx"_s, u"财务分析报告.pptx"_s, u"年度报告 封面.png"_s};
        {
            const auto files = index.index();
            const auto lock = files->writeLock();
            const auto root = files->addRoot("F:");
            const auto demo = files->add(root, "Win顺演示", EntryFlag::Directory);
            const auto reports = files->add(demo, "报告", EntryFlag::Directory);
            for (qsizetype i = 0; i < names.size(); ++i) {
                const auto id = files->add(reports, names[i].toStdString(), 0);
                files->setModified(id, static_cast<FileTime>(1792857600 - i * 86400));
                files->setCreated(id, static_cast<FileTime>(1782864000 + i * 86400));
                files->setSize(id, packSize((i + 1) * 245760));
            }
        }
        query(u"报告"_s);
        // The application normally writes programmatic queries into its
        // current SearchBar. This fixture embeds Panel directly, without App.
        if (auto* field = visualNamed(panelWindow->contentItem(), u"panelSearchField"_s))
            field->setProperty("text", u"报告"_s);
        launcher.panelColumns()->reset();
        launcher.panelColumns()->toggle(u"path"_s);
        launcher.panelColumns()->toggle(u"type"_s);
        launcher.panelColumns()->toggle(u"created"_s);
        settle(panelWindow);
        check(saveGrab(panelWindow, output.filePath(u"panel-gallery.png"_s)), "could not render the panel gallery");
        // The columns menu is a top-level window of its own (ContextMenu): open it
        // the production way (right click -> Panel.openColumns), grab both
        // windows and lay the menu over the panel at its real position.
        // A header away from the right edge: the menu opens at the click and
        // would run past the panel's image (on screen it may, it is a window).
        if (auto* header = visualNamed(panelWindow->contentItem(), u"columnHeader-type"_s)) {
            const QPointF at = header->mapToScene(QPointF(header->width() / 2, header->height() / 2));
            mouse(QEvent::MouseButtonPress, at, Qt::RightButton, Qt::RightButton);
            mouse(QEvent::MouseButtonRelease, at, Qt::RightButton, {});
            settle(panelWindow);
            auto* menu = panelWindow->findChild<QQuickWindow*>(u"panelColumnsMenu"_s);
            bool composed = false;
            if (menu && menu->isVisible()) {
                menu->contentItem()->polish();
                pump(150);
                const QImage base = panelWindow->grabWindow();
                QImage popup = menu->grabWindow();
                const qreal dpr = panelWindow->devicePixelRatio();
                if (!base.isNull() && !popup.isNull()) {
                    // Grabs carry the window's DPR; paint in device pixels.
                    QImage image = base.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                    image.setDevicePixelRatio(1);
                    popup.setDevicePixelRatio(1);
                    const QPoint menuAt((menu->position() - panelWindow->position()) * dpr);
                    QPainter painter(&image);
                    painter.drawImage(menuAt, popup);
                    painter.end();
                    composed = QRect(QPoint(), image.size()).contains(QRect(menuAt, popup.size()))
                        && image.save(output.filePath(u"panel-gallery-menu.png"_s), "PNG");
                    say(u"%1 panel-gallery-menu.png (menu %2x%3 at %4,%5 of %6x%7)"_s
                            .arg(composed ? u"saved"_s : u"NOT saved"_s).arg(popup.width()).arg(popup.height())
                            .arg(menuAt.x()).arg(menuAt.y()).arg(image.width()).arg(image.height()));
                }
            }
            check(composed, "could not render the columns menu inside the panel image");
            if (menu)
                QMetaObject::invokeMethod(menu, "close");
        }
    }
    launcher.setWindow(window);
    query({});
    if (gallery) {
        launcher.setWindow(panelWindow);
        checkFileGallery(launcher, index, places, qmlEngine, output);
        launcher.setWindow(window);
        query({});
    }
    say(u"panel column drag/resize/persistence and plugin metadata: production QML with isolated fixtures"_s);
}

} // namespace ws::preview

#pragma optimize("", on)
