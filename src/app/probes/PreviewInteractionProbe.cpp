#include "PreviewInteractionProbe.h"
#include "AppCatalog.h"
#include "Clipboard.h"
#include "ContentPane.h"
#include "Elide.h"
#include "FilePreview.h"
#include "History.h"
#include "IndexService.h"
#include "Launcher.h"
#include "Placement.h"
#include "Preview.h"
#include "QuickLook.h"
#include "ResultModel.h"
#include "SearchEngine.h"
#include "SystemCatalog.h"
#include "SystemTheme.h"
#include "WindowFrame.h"
#include "platform/ClipboardWatcher.h"
#include "platform/Integrity.h"
#include "platform/PreviewHost.h"
#include "platform/Shell.h"

#include <QDateTime>
#include <QBuffer>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTimer>
#include <QWheelEvent>
#include <cmath>
#include <memory>
#include <windows.h>

using namespace Qt::StringLiterals;
namespace ws::preview {
namespace {
void wait(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}
QQuickItem* named(QQuickItem* root, QStringView name)
{
    if (root->objectName() == name) return root;
    for (auto* child : root->childItems())
        if (auto* found = named(child, name)) return found;
    return nullptr;
}
QQuickWindow* hoverWindow()
{
    for (auto* window : QGuiApplication::allWindows())
        if (window->objectName() == u"clipboardHoverPreview" && window->isVisible())
            return qobject_cast<QQuickWindow*>(window);
    return nullptr;
}
}

bool checkPreviewInteractions(QQmlEngine* engine, const QDir& output)
{
    // The fixture may place popups at screen edges; never run it on the
    // user's desktop or acquire the global clipboard/keyboard.
    if (QGuiApplication::platformName() != u"offscreen") {
        wchar_t desktop[256] {};
        DWORD bytes = 0;
        if (!::GetUserObjectInformationW(::GetThreadDesktop(::GetCurrentThreadId()), UOI_NAME, desktop, sizeof desktop, &bytes)
            || !QString::fromWCharArray(desktop).startsWith(u"WinShun-preview-")) return false;
    }
    bool passed = true;
    QJsonArray checks;
    const auto check = [&](bool okay, const QString& name) {
        passed &= okay;
        checks.append(QJsonObject {{u"check"_s, name}, {u"passed"_s, okay}});
        note((okay ? u"ok: "_s : u"FAILED: "_s) + name);
    };
    QTemporaryDir profile;
    ClipStore store(profile.filePath(u"clipboard"_s));
    check(store.open(QDateTime::currentMSecsSinceEpoch()), u"isolated clipboard database"_s);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QImage picture(600, 400, QImage::Format_RGB32);
    picture.fill(QColor(u"#2783b8"_s));
    QByteArray png;
    QBuffer encoded(&png);
    encoded.open(QIODevice::WriteOnly);
    picture.save(&encoded, "PNG");
    store.add(ClipCapture {.kind = ClipKind::Image, .imageData = png, .hash = QByteArrayLiteral("hover-fixture"),
        .width = picture.width(), .height = picture.height()}, now - 1);
    const qint64 longId = store.add(ClipCapture {.kind = ClipKind::Text,
        .text = QStringLiteral("一段完整的长文本 / Long clipboard content.\n").repeated(80)}, now);
    const qint64 shortId = store.add(ClipCapture {.kind = ClipKind::Text, .text = u"短文本 / Short note"_s}, now + 1);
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
    check(window, u"production clipboard QML loads: "_s + component.errorString());
    if (!window) return false;
    window->setPosition(100, 80);
    window->show();
    clipboard.handleShown();
    clipboard.handlePlaced();
    wait(250);
    window->grabWindow();
    auto* page = named(window->contentItem(), u"clipboardPage");
    auto* list = named(window->contentItem(), u"clipboardEntries");
    if (!page || !list) return false;
    const QRect original = window->geometry();
    const int selected = list->property("currentIndex").toInt();
    const auto hover = [&](int row, QPointF point) {
        check(QMetaObject::invokeMethod(page, "hoverRow", Q_ARG(int, row), Q_ARG(QPointF, point)), u"dispatch row hover"_s);
    };
    check(!hoverWindow(), u"opening clipboard starts without a preview"_s);
    hover(0, {130, 170});
    wait(80);
    check(!hoverWindow(), u"a quick pass does not open a preview"_s);
    hover(0, {132, 171});
    wait(380); // counted from entering the row: 400 ms (ClipboardPage.qml hoverTimer, GitHub #324)
    auto* popup = hoverWindow();
    check(popup, u"a dwell opens without requiring a click or a perfectly still hand"_s);
    if (!popup) return false;
    wait(50);
    popup->grabWindow();
    const int shortHeight = popup->height();
    check(window->geometry() == original && list->property("currentIndex").toInt() == selected,
        u"hover leaves the list geometry and keyboard selection unchanged"_s);
    check(popup->flags().testFlag(Qt::WindowDoesNotAcceptFocus), u"preview does not take keyboard focus"_s);
    check(popup->property("info").toMap().value(u"text"_s).toString() == u"短文本 / Short note", u"short entry content"_s);
    check(popup->grabWindow().save(output.filePath(u"clipboard-short.png"_s)), u"short preview screenshot"_s);
    hover(1, {132, 220});
    wait(460);
    popup = hoverWindow();
    check(popup && popup->height() > shortHeight && popup->height() <= 480, u"long content grows within the height limit"_s);
    if (!popup) return false;
    check(popup->property("info").toMap().value(u"text"_s).toString().startsWith(u"一段完整"), u"moving rows shows the correct full text"_s);
    check(popup->grabWindow().save(output.filePath(u"clipboard-long.png"_s)), u"long preview screenshot"_s);
    auto* content = named(popup->contentItem(), u"clipboardPreviewContent");
    check(content, u"preview scroll area exists"_s);
    if (content) {
        const QPointF at = content->mapToScene({content->width() / 2, content->height() / 2});
        QWheelEvent wheel(at, popup->mapToGlobal(at), {}, {0, -120}, {}, {}, Qt::ScrollUpdate, false);
        QCoreApplication::sendEvent(popup, &wheel);
        wait(220);
        check(content->property("contentY").toReal() > 0, u"wheel scroll reads long content in the transient preview"_s);
        check(window->geometry() == original, u"scrolling preview does not move or resize the clipboard list"_s);
    }
    hover(2, {132, 270});
    wait(460);
    popup = hoverWindow();
    check(popup && popup->property("info").toMap().value(u"kind"_s).toInt() == 4, u"hover follows a real image entry"_s);
    if (!popup) return false;
    const int imageHeight = popup->height();
    wait(100);
    check(imageHeight > shortHeight && imageHeight < 480 && popup->height() == imageHeight,
        u"image height fits its content without a sizing loop"_s);
    check(popup->grabWindow().save(output.filePath(u"clipboard-image.png"_s)), u"image preview screenshot"_s);
    // Work area with a top taskbar and negative monitor coordinates.
    const QRect area(-900, -100, 900, 1200);
    popup->setProperty("availableArea", area);
    popup->setProperty("anchorRect", QRect(-480, 1020, 480, 50));
    wait(50);
    check(area.adjusted(8, 8, -8, -8).contains(popup->geometry()), u"popup stays inside a negative-coordinate work area at its bottom edge"_s);
    QMetaObject::invokeMethod(page, "clearHover");
    wait(20);
    check(!hoverWindow(), u"leaving/scrolling clears the transient preview"_s);
    // Exercise the actual MouseArea route as well as timed row transitions.
    auto* row = list->property("currentItem").value<QQuickItem*>();
    if (row) {
        const QPointF at = row->mapToScene({row->width() / 2, row->height() / 2});
        QMouseEvent move(QEvent::MouseMove, at, window->mapToGlobal(at), Qt::NoButton, {}, {});
        QCoreApplication::sendEvent(window, &move);
        wait(460);
        check(hoverWindow(), u"production row MouseArea forwards a real Qt pointer event"_s);
        QMouseEvent leaveRow(QEvent::MouseMove, QPointF(20, 10), window->mapToGlobal(QPointF(20, 10)), Qt::NoButton, {}, {});
        QCoreApplication::sendEvent(window, &leaveRow);
        wait(180);
        check(!hoverWindow(), u"moving off a row dismisses its transient preview"_s);
    } else check(false, u"current clipboard row exists"_s);
    QMetaObject::invokeMethod(page, "togglePreview", Q_ARG(QVariant, 0));
    wait(70);
    check(page->property("previewOpen").toBool() && !hoverWindow(), u"manual preview remains available and dismisses the transient one"_s);
    // Menu aim (GitHub #713): on its way to the preview beside the rows the
    // pointer passes them; the preview stays with the row it came from.
    {
        wait(200);
        QRectF area;
        check(QMetaObject::invokeMethod(page, "previewArea", Q_RETURN_ARG(QRectF, area)) && !area.isEmpty(),
            u"the preview beside the rows has a place on the screen"_s);
        const auto shown = [&] { return page->property("previewIndex").toInt(); };
        QPointF at(area.left() - 300, area.top() + 40);
        hover(0, at);
        check(shown() == 0, u"the preview starts with the current row"_s);
        hover(1, at += {30, 6});
        for (int step = 0; step < 4; ++step) { // 240 ms over two rows, past the 120 ms dwell
            wait(60);
            hover(1 + step / 2, at += {40, 8});
        }
        check(shown() == 0, u"rows passed on the way to the preview do not take it"_s);
        wait(350);
        check(shown() == 2, u"stopped on one of them, it is taken after all"_s);
        hover(1, at += {0, 40});
        wait(200);
        check(shown() == 1, u"moving down the list follows as before"_s);
    }
    window->hide();
    clipboard.handleHidden();
    window->show();
    clipboard.handleShown();
    clipboard.handlePlaced();
    wait(70);
    check(!page->property("previewOpen").toBool() && !hoverWindow(), u"reopening does not restore either preview"_s);
    // 再次打开时恢复预览 on: the side preview left open comes back, the hover one does not.
    clipboard.setPreviewRestore(true);
    QMetaObject::invokeMethod(page, "togglePreview", Q_ARG(QVariant, 0));
    wait(70);
    window->hide();
    clipboard.handleHidden();
    check(!page->property("previewOpen").toBool() && clipboard.previewOpen(), u"closing keeps a preview to restore"_s);
    window->show();
    clipboard.handleShown();
    clipboard.handlePlaced();
    wait(70);
    check(page->property("previewOpen").toBool() && !hoverWindow(), u"reopening restores the side preview when asked to"_s);
    QMetaObject::invokeMethod(page, "togglePreview", Q_ARG(QVariant, 0)); // closed by hand: not back next time
    wait(70);
    window->hide();
    clipboard.handleHidden();
    window->show();
    clipboard.handleShown();
    clipboard.handlePlaced();
    wait(70);
    check(!page->property("previewOpen").toBool() && !clipboard.previewOpen(), u"a preview closed by hand stays closed"_s);
    clipboard.setPreviewRestore(false);
    // A pinned row's handle, dragged onto the next row, moves it there in its
    // group's own order. The row's buttons are lent (RowActionsPool): they
    // stay on it while the handle is held, though the mouse leaves the row.
    {
        const qint64 pinned[] {longId, shortId};
        store.setGroup(pinned, ClipStore::kPinned);
        clipboard.setPinnedFirst(true);
        wait(150);
        QQuickItem* first = named(window->contentItem(), u"clipboardRow-0");
        QQuickItem* second = named(window->contentItem(), u"clipboardRow-1");
        const int movedId = first ? first->property("clipId").toInt() : -1;
        const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons buttons) {
            QMouseEvent event(type, at, window->mapToGlobal(at), button, buttons, {});
            QCoreApplication::sendEvent(window, &event);
        };
        const auto handleOf = [](QQuickItem* row) {
            QList<QQuickItem*> pending {row};
            while (!pending.isEmpty()) {
                QQuickItem* item = pending.takeFirst();
                if (item->isVisible() && item->property("draggable").toBool()) return item;
                pending.append(item->childItems());
            }
            return static_cast<QQuickItem*>(nullptr);
        };
        if (first && second)
            send(QEvent::MouseMove, first->mapToScene({first->width() / 2, first->height() / 2}), Qt::NoButton, Qt::NoButton);
        wait(60);
        QQuickItem* handle = first ? handleOf(first) : nullptr;
        check(handle && first->property("movable").toBool(), u"a pinned row under the mouse shows its handle"_s);
        if (handle && second) {
            const QPointF from = handle->mapToScene({handle->width() / 2, handle->height() / 2});
            const qreal to = second->mapToScene({0, second->height() - 4}).y();
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            bool kept = true;
            for (int step = 1; step <= 8; ++step) {
                send(QEvent::MouseMove, {from.x(), from.y() + (to - from.y()) * step / 8}, Qt::NoButton, Qt::LeftButton);
                wait(30);
                kept = kept && handle->isVisible() && list->property("rowDragging").toBool();
            }
            QQuickItem* moved = named(window->contentItem(), u"clipboardRow-1");
            check(moved && moved->property("clipId").toInt() == movedId, u"dragging the handle moves the row to the next place"_s);
            check(kept, u"the dragged row keeps its buttons while the handle is held"_s);
            send(QEvent::MouseButtonRelease, {from.x(), to}, Qt::LeftButton, Qt::NoButton);
            wait(80);
            check(!list->property("rowDragging").toBool(), u"letting the handle go ends the drag"_s);
            check(window->grabWindow().save(output.filePath(u"clipboard-moved.png"_s)), u"moved row screenshot"_s);
        }
    }
    window->hide();

    IndexService index(profile.filePath(u"index"_s), {});
    AppCatalog apps;
    apps.setApps(std::make_shared<const AppList>());
    SystemCatalog places;
    places.setPlaces(std::make_shared<const PlaceList>());
    SearchEngine search(&index, &apps, &places);
    History history(profile.filePath(u"history.txt"_s));
    Launcher launcher(&index, &apps, &places, &search, &history);
    FilePreview filePreview;
    filePreview.setBuiltInOnly(true);
    launcher.setPreview(&filePreview);
    launcher.setScope(Launcher::Files);
    filePreview.show({.path = u"winshun-plugin:fixture"_s, .name = u"Fixture"_s,
        .text = std::make_shared<const QString>(u"Preview content"_s)});
    check(filePreview.isOpen(), u"production file preview opens"_s);
    launcher.setScope(Launcher::All);
    check(!filePreview.isOpen(), u"switching Files to All closes the old floating preview"_s);
    wait(100);
    check(!filePreview.isOpen(), u"queued search updates do not reopen the old preview"_s);
    // GitHub #492: the box emptied with nothing listed, the window goes; with
    // words in it and no row to show, it stays and says so.
    launcher.setQuery(u"no-such-file-492"_s);
    filePreview.show({.path = u"winshun-plugin:fixture"_s, .name = u"Fixture"_s,
        .text = std::make_shared<const QString>(u"Preview content"_s)});
    launcher.setCurrentRow(1);
    launcher.setCurrentRow(0);
    check(filePreview.isOpen(), u"words typed that find nothing keep the preview window"_s);
    launcher.setQuery({});
    launcher.setCurrentRow(1);
    launcher.setCurrentRow(0);
    check(!filePreview.isOpen(), u"emptying the box closes a preview with nothing to show"_s);
    launcher.setPanel(true);
    launcher.setContentOptions(true, {}, {}, true, true);
    filePreview.show({.path = u"winshun-plugin:fixture"_s, .name = u"Fixture"_s,
        .text = std::make_shared<const QString>(u"Preview content"_s)});
    launcher.setScope(Launcher::Content);
    check(!filePreview.isOpen() && launcher.contentPane()->tab() == ContentPane::PreviewTab,
        u"entering content details still hands the floating preview to its embedded tab"_s);
    // GitHub #687: the few words by the pointer, whole, taking neither the
    // focus nor the mouse, and gone by themselves.
    {
        QQmlComponent noteComponent(engine, u"WinShun"_s, u"PointerNote"_s);
        std::unique_ptr<QObject> noteRoot(noteComponent.create());
        auto* note = qobject_cast<QQuickWindow*>(noteRoot.get());
        check(note, u"the pointer note loads: "_s + noteComponent.errorString());
        if (note) {
            const QString words = QCoreApplication::translate("ws::App", "先在文件夹里选中文件，再按快捷键");
            QMetaObject::invokeMethod(note, "present", Q_ARG(QString, words));
            note->show();
            wait(80);
            check(note->grabWindow().save(output.filePath(u"pointer-note.png"_s)), u"pointer note screenshot"_s);
            const auto* label = note->contentItem()->childItems().value(0);
            check(label && label->x() >= 8 && label->x() + label->width() <= note->width() - 8,
                u"the pointer note shows its words whole"_s);
            check(note->flags().testFlag(Qt::WindowDoesNotAcceptFocus) && note->flags().testFlag(Qt::WindowTransparentForInput),
                u"the pointer note takes neither focus nor mouse"_s);
            wait(2000);
            check(!note->isVisible(), u"the pointer note goes by itself"_s);
        }
    }
    // 空格预览's 打开, pressed in its window: the preview closes, and the file
    // it showed is what gets opened.
    {
        const QString file = QDir::toNativeSeparators(profile.filePath(u"打开 me.txt"_s));
        QFile made(file);
        check(made.open(QIODevice::WriteOnly) && made.write("text") == 4, u"a file to preview"_s);
        made.close();
        QuickLook quickLook(profile.filePath(u"quicklook-state.ini"_s));
        FilePreview* look = quickLook.preview();
        look->setBuiltInOnly(true);
        look->addImageProviders(engine);
        WindowFrame lookFrame(false);
        QQmlComponent lookComponent(engine, u"WinShun"_s, u"PreviewWindow"_s);
        std::unique_ptr<QObject> lookRoot(lookComponent.createWithInitialProperties({
            {u"preview"_s, QVariant::fromValue(look)}, {u"frame"_s, QVariant::fromValue(&lookFrame)},
            {u"quickLook"_s, QVariant::fromValue(&quickLook)}}));
        auto* lookWindow = qobject_cast<QQuickWindow*>(lookRoot.get());
        check(lookWindow, u"空格预览's window loads: "_s + lookComponent.errorString());
        if (!lookWindow) return false;
        look->setWindowFactory([lookWindow] { return lookWindow; });
        QStringList opened;
        QObject::connect(&quickLook, &QuickLook::openRequested, &quickLook,
            [&](const QString& path) { opened.append(path); });
        look->show({.path = file, .name = u"打开 me.txt"_s});
        for (int i = 0; i < 100 && (look->reading() || !lookWindow->isVisible()); ++i)
            wait(20);
        wait(50);
        lookWindow->grabWindow();
        auto* button = named(lookWindow->contentItem(), u"previewOpen");
        check(button && button->isVisible(), u"it has an 打开 button"_s);
        if (button) {
            const QPointF at = button->mapToScene({button->width() / 2, button->height() / 2});
            for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent click(type, at, lookWindow->mapToGlobal(at), Qt::LeftButton,
                    type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, {});
                QCoreApplication::sendEvent(lookWindow, &click);
            }
            wait(20);
        }
        check(opened == QStringList {file}, u"打开 asks for the file shown, got: "_s + opened.join(u'|'));
        check(!look->isOpen(), u"and closes the preview"_s);

        // GitHub #691: put aside, it opens there again, in the next run too.
        {
            const auto openOn = [&](FilePreview* preview) {
                preview->show({.path = file, .name = u"打开 me.txt"_s});
                for (int i = 0; i < 100 && (preview->reading() || !lookWindow->isVisible()); ++i)
                    wait(20);
                wait(50);
            };
            const auto rect = [](const QRect& r) {
                return u"%1,%2 %3×%4"_s.arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
            };
            openOn(look);
            const QRect middle = lookWindow->geometry();
            lookWindow->setPosition(middle.topLeft() + QPoint(40, 30)); // as its user drags it
            wait(50);
            const QRect aside = lookWindow->geometry();
            check(aside != middle, u"#691: the window moved"_s);
            quickLook.close(); // Space again, nothing asked of the window in between
            openOn(look);
            check(lookWindow->geometry() == aside,
                u"#691: opens where it was put: %1, got %2"_s.arg(rect(aside), rect(lookWindow->geometry())));
            quickLook.close();

            QuickLook again(profile.filePath(u"quicklook-state.ini"_s));
            again.preview()->setBuiltInOnly(true);
            again.preview()->setWindowFactory([lookWindow] { return lookWindow; });
            openOn(again.preview());
            check(lookWindow->geometry() == aside,
                u"#691: the next run opens it there: %1, got %2"_s.arg(rect(aside), rect(lookWindow->geometry())));
            again.close();
        }

        // GitHub #691: a Markdown file laid out, its source a button away.
        {
            const QString notes = QDir::toNativeSeparators(profile.filePath(u"说明.md"_s));
            QFile written(notes);
            check(written.open(QIODevice::WriteOnly)
                    && written.write("# 发版清单\n\n周五前做完这几件事。安装**只要一行命令**，细节见[使用说明](https://example.com)，"
                                     "配置在 `WinShun.ini` 里。\n\n<img src=\"https://img.shields.io/badge/x-y-green\">\n\n"
                                     "## 安装步骤\n\n"
                                     "- 更新界面截图\n- 写发布说明\n\n"
                                     "| 安装包 | 适合 |\n| --- | --- |\n| 安装版 | 大多数人 |\n| 便携版 | 解压即用 |\n\n"
                                     "### 代码示例\n\n"
                                     "```cpp\n// 示例：语法高亮\nint main() {\n    return 0;\n}\n```\n\n"
                                     "```sh\nwinget install LingCore.WinShun\n```\n") > 0,
                u"a Markdown file to preview"_s);
            written.close();
            look->show({.path = notes, .name = u"说明.md"_s});
            for (int i = 0; i < 100 && (look->reading() || !lookWindow->isVisible()); ++i)
                wait(20);
            wait(150);
            // A window the whole page fits in (the steps above left it small).
            lookWindow->resize(680, 460);
            wait(150);
            auto* page = named(lookWindow->contentItem(), u"previewMarkdownText");
            auto* copyAll = named(lookWindow->contentItem(), u"previewCopyAll");
            auto* outline = named(lookWindow->contentItem(), u"previewMarkdownOutline");
            auto* outlineToggle = named(lookWindow->contentItem(), u"previewMarkdownOutlineToggle");
            check(look->markdownRendered() && page && page->isVisible(), u"#691: a .md is laid out"_s);
            check(outline && outline->isVisible() && outlineToggle && outlineToggle->isVisible(),
                u"#843: Markdown outline sidebar and toggle show on wide windows"_s);
            check(look->hasText() && copyAll && copyAll->isVisible(), u"#755: copy-all button is shown for Markdown"_s);
            check(look->allText().contains(u"# 发版清单") && look->allText().contains(u"winget install LingCore.WinShun"),
                u"#755: allText returns the full Markdown source"_s);
            check(!look->markdownText().contains(u"shields.io"), u"#691: no picture from the internet"_s);
            check(lookWindow->grabWindow().save(output.filePath(u"markdown.png"_s)), u"markdown screenshot"_s);
            // Jump to the 3rd heading ("代码示例") so syntax-highlighted code blocks are visible and verified (#843).
            if (auto* list = named(lookWindow->contentItem(), u"previewMarkdown")) {
                QMetaObject::invokeMethod(list, "positionViewAtIndex", Q_ARG(int, look->markdownBlockCount() - 1),
                    Q_ARG(int, 2)); // ListView.End
                wait(100);
                check(lookWindow->grabWindow().save(output.filePath(u"markdown-code.png"_s)), u"markdown code screenshot"_s);
                QMetaObject::invokeMethod(list, "positionViewAtBeginning");
                wait(60);
            }
            // Narrowest window auto-hides the outline rail so content stays readable (#843).
            lookWindow->resize(360, 280);
            wait(100);
            check(outline && !outline->isVisible(), u"#843: Markdown outline auto-hides at narrowest width"_s);
            check(lookWindow->grabWindow().save(output.filePath(u"markdown-narrow.png"_s)), u"markdown narrow screenshot"_s);
            lookWindow->resize(680, 460);
            wait(100);
            if (outlineToggle) {
                QMetaObject::invokeMethod(outlineToggle, "clicked");
                wait(80);
                check(outline && !outline->isVisible(), u"#843: outline toggle hides sidebar"_s);
                QMetaObject::invokeMethod(outlineToggle, "clicked");
                wait(80);
                check(outline && outline->isVisible(), u"#843: outline toggle restores sidebar"_s);
            }
            if (page) {
                check(look->selectAll(), u"#755: selectAll succeeds on rendered Markdown"_s);
                wait(50);
                const QString picked = look->selectedText();
                check(picked.contains(u"发版清单") && picked.contains(u"winget install LingCore.WinShun") && !picked.contains(u'#'),
                    u"#691/#755: selectAll picks all laid out words, got: "_s + picked.left(60));
            }
            auto* source = named(lookWindow->contentItem(), u"previewSource");
            check(source && source->isVisible(), u"#691: a button shows the source"_s);
            if (source)
                QMetaObject::invokeMethod(source, "clicked");
            wait(100);
            check(!look->markdownRendered() && look->lineCount() > 0 && !look->hasSelection(), u"#691: the source"_s);
            check(look->selectAll() && look->selectedText() == look->allText(),
                u"#755: selectAll in Markdown source selects every line"_s);
            check(lookWindow->grabWindow().save(output.filePath(u"markdown-source.png"_s)), u"markdown source screenshot"_s);
            look->toggleMarkdownSource();
            check(look->markdownRendered(), u"#691: laid out again"_s);
            quickLook.close();

            // GitHub #755: long plain-text file spanning multiple screens: selectAll covers off-screen rows too.
            const QString longTxt = QDir::toNativeSeparators(profile.filePath(u"长文档.txt"_s));
            QStringList expectedLines;
            for (int i = 1; i <= 120; ++i)
                expectedLines << u"第 %1 行示例文本内容"_s.arg(i);
            const QString expectedBody = expectedLines.join(u'\n');
            QFile txtFile(longTxt);
            check(txtFile.open(QIODevice::WriteOnly) && txtFile.write(expectedBody.toUtf8()) > 0, u"#755: write long txt"_s);
            txtFile.close();
            look->show({.path = longTxt, .name = u"长文档.txt"_s});
            for (int i = 0; i < 100 && (look->reading() || !lookWindow->isVisible()); ++i)
                wait(20);
            wait(120);
            check(look->hasText() && !look->markdownRendered() && copyAll && copyAll->isVisible(),
                u"#755: plain text preview shows copy-all button"_s);
            check(look->selectAll() && look->selectedText() == expectedBody && look->allText() == expectedBody,
                u"#755: selectAll and allText include off-screen lines of long txt"_s);
            // GitHub #795: scroll / page text preview without taking focus.
            auto* textView = named(lookWindow->contentItem(), u"previewTextLines");
            check(look->canScroll() && textView, u"#795: long txt preview is scrollable"_s);
            if (textView) {
                const qreal y0 = textView->property("contentY").toReal();
                check(look->scroll(FilePreview::PageDown), u"#795: PageDown on txt"_s);
                wait(40);
                const qreal y1 = textView->property("contentY").toReal();
                check(y1 > y0 + 40, u"#795: PageDown moved txt contentY"_s);
                check(look->scroll(FilePreview::Bottom), u"#795: Bottom on txt"_s);
                wait(40);
                const qreal yEnd = textView->property("contentY").toReal();
                check(yEnd >= y1, u"#795: Bottom reached end of txt"_s);
                check(look->scroll(FilePreview::Top), u"#795: Top on txt"_s);
                wait(40);
                check(std::abs(textView->property("contentY").toReal() - y0) < 2, u"#795: Top returned txt to start"_s);
            }
            quickLook.close();

            // GitHub #795: zoom and pan picture preview with Ctrl++ / Ctrl+- / Ctrl+0 and Ctrl+scroll.
            const QString picPath = QDir::toNativeSeparators(profile.filePath(u"图.png"_s));
            QImage sample(1200, 900, QImage::Format_RGB32);
            sample.fill(QColor(0x3a, 0x6b, 0x9c));
            check(sample.save(picPath), u"#795: write sample png"_s);
            look->show({.path = picPath, .name = u"图.png"_s});
            for (int i = 0; i < 100 && (look->reading() || !lookWindow->isVisible()); ++i)
                wait(20);
            wait(120);
            auto* picFlick = named(lookWindow->contentItem(), u"previewPictureFlick");
            check(look->canZoom() && look->canScroll() && picFlick, u"#795: picture preview supports zoom and scroll"_s);
            if (picFlick) {
                const qreal fit = picFlick->property("scale").toReal();
                quickLook.key(spacepreview::Act::Zoom, nullptr, nullptr, spacepreview::kVkOemPlus);
                quickLook.key(spacepreview::Act::Zoom, nullptr, nullptr, spacepreview::kVkOemPlus);
                wait(40);
                const qreal zoomedIn = picFlick->property("scale").toReal();
                check(zoomedIn > fit * 1.2, u"#795: Ctrl++ zoomed picture in"_s);
                quickLook.key(spacepreview::Act::Zoom, nullptr, nullptr, spacepreview::kVkOemMinus);
                wait(40);
                const qreal zoomedOut = picFlick->property("scale").toReal();
                check(zoomedOut < zoomedIn && zoomedOut > fit * 1.05, u"#795: Ctrl+- zoomed picture out"_s);
                quickLook.key(spacepreview::Act::Zoom, nullptr, nullptr, '0');
                wait(40);
                check(picFlick->property("zoom").toReal() == 0.0, u"#795: Ctrl+0 reset picture zoom to fitted"_s);
            }
            quickLook.close();

            // Long screenshot preview: opens readable at width fit (not a skinny strip) and scrolls immediately.
            const QString longPath = QDir::toNativeSeparators(profile.filePath(u"长截图.png"_s));
            QImage tall(800, 6000, QImage::Format_RGB32);
            tall.fill(QColor(0xF6, 0xF7, 0xF9));
            for (int y = 0; y < tall.height(); y += 80) {
                for (int x = 32; x < tall.width() - 32; ++x)
                    tall.setPixel(x, y, qRgb(0x2B, 0x5B, 0x84));
            }
            check(tall.save(longPath), u"long preview: write tall png"_s);
            look->show({.path = longPath, .name = u"长截图.png"_s});
            for (int i = 0; i < 100 && (look->reading() || !lookWindow->isVisible()); ++i)
                wait(20);
            wait(120);
            auto* longFlick = named(lookWindow->contentItem(), u"previewPictureFlick");
            check(longFlick && longFlick->property("longPicture").toBool(), u"long preview: recognized as long picture"_s);
            if (longFlick) {
                check(longFlick->property("scale").toReal() >= 0.5, u"long preview: opens readable at short-side fit"_s);
                check(longFlick->property("contentHeight").toReal() > longFlick->property("height").toReal(),
                    u"long preview: overflows vertically for immediate scrolling"_s);
                quickLook.key(spacepreview::Act::Scroll, nullptr, nullptr, VK_NEXT);
                wait(40);
                check(longFlick->property("contentY").toReal() > 0.0, u"long preview: Ctrl+PageDown scrolls without zooming first"_s);
                quickLook.key(spacepreview::Act::Scroll, nullptr, nullptr, VK_HOME);
                wait(40);
                check(longFlick->property("contentY").toReal() == 0.0, u"long preview: Ctrl+Home returns to top"_s);
                lookWindow->resize(lookWindow->minimumSize());
                wait(60);
                check(lookWindow->grabWindow().save(output.filePath(u"long-preview-narrow.png"_s)), u"long preview narrow screenshot"_s);
            }
            quickLook.close();
        }

        // A background Arke window, without launching Arke or taking the focus.
        WNDCLASSW arke {};
        arke.hInstance = ::GetModuleHandleW(nullptr);
        arke.lpfnWndProc = ::DefWindowProcW;
        arke.lpszClassName = L"ArkeWindow";
        const ATOM atom = ::RegisterClassW(&arke);
        // Message-only so no other instance can mistake the fixture for an installed Arke.
        HWND owner = atom ? ::CreateWindowExW(0, arke.lpszClassName,
            L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, arke.hInstance, nullptr) : nullptr;
        check(owner, u"test Arke owner"_s);
        if (owner) {
            unsigned held = 0;
            const auto keys = QObject::connect(&quickLook, &QuickLook::heldKeysChanged, &quickLook,
                [&](unsigned value) { held = value; });
            quickLook.previewFile(owner, file);
            for (int i = 0; i < 100 && !look->isOpen(); ++i)
                wait(5);
            auto* pin = named(lookWindow->contentItem(), u"previewPin");
            check(pin && pin->isVisible() && quickLook.canPin(), u"Arke offers the pane"_s);
            if (pin)
                QMetaObject::invokeMethod(pin, "clicked");
            check(quickLook.pinned() && !held, u"Arke pins without holding another app's keys"_s);
            quickLook.heldKey(VK_ESCAPE);
            wait(350);
            check(quickLook.pinned() && look->isOpen(), u"background Arke survives a late Escape"_s);
            if (look->isOpen()) {
                lookWindow->resize(lookWindow->minimumSize());
                wait(60);
                check(lookWindow->grabWindow().save(output.filePath(u"arke-pane.png"_s)), u"Arke pane screenshot"_s);
                quickLook.previewFile(owner, file);
                check(!quickLook.isShowing() && !quickLook.pinned(), u"Space again in Arke dismisses the pane"_s);
                quickLook.previewFile(owner, file);
                for (int i = 0; i < 100 && !look->isOpen(); ++i)
                    wait(5);
                quickLook.togglePin();
                check(quickLook.pinned(), u"Arke pins again"_s);
            }
            ::DestroyWindow(owner);
            wait(350);
            check(!quickLook.isShowing() && !quickLook.pinned(), u"closing Arke closes its pane"_s);
            quickLook.close();
            QObject::disconnect(keys);
        }
        if (atom)
            ::UnregisterClassW(arke.lpszClassName, arke.hInstance);

        // A network drive's letter Win顺 does not have (run as administrator,
        // where the letters of the user's sign-in are not there; GitHub #702):
        // read from the share behind it, shown and opened by the letter.
        wchar_t letter = L'Z';
        for (; letter > L'A'; --letter) {
            const wchar_t root[] {letter, L':', L'\\', L'\0'};
            if (::GetDriveTypeW(root) == DRIVE_NO_ROOT_DIR)
                break;
        }
        const QString share = QDir::toNativeSeparators(profile.path());
        const QString onDrive = QString(QChar(letter)) + u":\\打开 me.txt"_s;
        unc::DiskProbe drives = unc::DiskProbe::windows();
        drives.mappedDrive = [letter, share = share.toStdWString()](std::wstring_view path) {
            return !path.empty() && path.front() == letter ? share + std::wstring(path.substr(2)) : std::wstring();
        };
        look->setDrives(drives);
        const auto read = [&](const FilePreview::Item& item) {
            look->show(item);
            for (int i = 0; i < 100 && look->reading(); ++i)
                wait(20);
        };
        read({.path = onDrive, .name = u"打开 me.txt"_s});
        check(look->kind() == FilePreview::Text && look->lineAt(0) == u"text"_s,
            u"a file on a drive letter not seen here is read from its share, got: "_s + look->message());
        check(look->path() == onDrive, u"and keeps its drive letter, got: "_s + look->path());
        check(look->source() == share + u"\\打开 me.txt"_s, u"what is read is the share's file, got: "_s + look->source());
        // The window at its narrowest (PreviewWindow.qml's minimum), for a look.
        const auto picture = [&](const QString& name) {
            lookWindow->resize(360, 280);
            wait(80);
            lookWindow->grabWindow().save(output.filePath(name));
        };
        picture(u"mapped-drive-read.png"_s);
        opened.clear();
        look->openFile();
        check(opened == QStringList {onDrive}, u"打开 too, got: "_s + opened.join(u'|'));
        QDir(profile.path()).mkpath(u"in there/folder"_s);
        QFile nestedFile(profile.filePath(u"in there/folder/notes.txt"_s));
        if (nestedFile.open(QIODevice::WriteOnly)) {
            nestedFile.write("sample");
            nestedFile.close();
        }
        read({.path = QString(QChar(letter)) + u":\\in there"_s, .name = u"in there"_s});
        check(look->kind() == FilePreview::Archive && look->archiveRows()->rowCount() > 0,
            u"a folder there shows its directory tree, got: "_s + look->message());
        lookWindow->resize(640, 380);
        wait(100);
        lookWindow->grabWindow().save(output.filePath(u"folder-tree.png"_s));
        picture(u"folder-tree-narrow.png"_s);

        // A letter Windows keeps no share for: said what can be said.
        drives.mappedDrive = [](std::wstring_view) { return std::wstring(); };
        look->setDrives(drives);
        // Its warning is what the log gets: kept here, not counted against the run.
        static QString logged;
        static QtMessageHandler counted = nullptr;
        counted = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& context, const QString& message) {
            if (message.startsWith(u"WinShun: the preview cannot read a file"_s))
                logged = message; // the reading thread's; looked at once its answer is here
            else if (counted)
                counted(type, context, message);
        });
        read({.path = onDrive, .name = u"打开 me.txt"_s});
        qInstallMessageHandler(counted);
        check(look->kind() == FilePreview::Message
                && look->message() == FilePreview::unreadable(ERROR_PATH_NOT_FOUND, DRIVE_NO_ROOT_DIR, integrity::processElevated(), onDrive),
            u"a letter with no share: "_s + look->message());
        check(logged.contains(u"error 3, drive type 1"_s) && !logged.contains(u"me.txt"_s),
            u"the log says why, never which file: "_s + logged);
        const QString gone = FilePreview::unreadable(ERROR_PATH_NOT_FOUND, DRIVE_FIXED, true, onDrive);
        const QString unseen = FilePreview::unreadable(ERROR_PATH_NOT_FOUND, DRIVE_NO_ROOT_DIR, true, onDrive);
        const QString refused = FilePreview::unreadable(ERROR_ACCESS_DENIED, DRIVE_REMOTE, false, onDrive);
        check(FilePreview::unreadable(ERROR_PATH_NOT_FOUND, DRIVE_NO_ROOT_DIR, false, onDrive) == gone
                && unseen != gone && unseen.contains(QString(QChar(letter))) && refused != gone && refused.contains(u'5'),
            u"each reason has its words: "_s + unseen + u" / "_s + refused);
        read({.path = onDrive, .name = u"打开 me.txt"_s, .message = unseen});
        picture(u"mapped-drive-unseen.png"_s);
        read({.path = onDrive, .name = u"打开 me.txt"_s, .message = refused});
        picture(u"mapped-drive-refused.png"_s);

        // Narrow (dragged, or a small picture's size): the header's 打开 is its
        // icon alone, and the file's name keeps its room.
        read({.path = file, .name = u"打开 me.txt"_s});
        auto* openKey = named(lookWindow->contentItem(), u"previewOpen");
        auto* title = named(lookWindow->contentItem(), u"previewName");
        picture(u"narrow-header.png"_s);
        check(openKey && openKey->property("text").toString().isEmpty() && openKey->width() <= 32,
            u"narrow, 打开 is its icon alone"_s);
        check(title && !title->property("truncated").toBool(), u"and the name is whole"_s);
        lookWindow->resize(640, 480);
        wait(80);
        check(openKey && !openKey->property("text").toString().isEmpty() && openKey->width() > 32,
            u"with room, 打开 has its word"_s);
        lookWindow->grabWindow().save(output.filePath(u"wide-header.png"_s));
        // The first few previews' line about 空格预览, at the narrowest: all of
        // it, its keys within the window.
        auto* bar = named(lookWindow->contentItem(), u"previewHint");
        check(bar, u"the window has its hint"_s);
        if (bar) {
            bar->setProperty("visible", true);
            picture(u"narrow-hint.png"_s);
            auto* words = named(bar, u"previewHintText");
            auto* off = named(bar, u"previewHintOff");
            check(words && !words->property("truncated").toBool() && words->property("contentWidth").toReal() <= words->width() + 1,
                u"narrow, the hint is whole"_s);
            check(off && off->mapToScene({0, 0}).x() >= 0, u"and its keys are within the window"_s);
            lookWindow->resize(820, 480);
            wait(80);
            lookWindow->grabWindow().save(output.filePath(u"wide-hint.png"_s));
            check(off && bar->height() == off->height() + 12, u"with room, the hint is beside its keys"_s);
            bar->setProperty("visible", false);
        }
        // GitHub #764: a failed document preview explains what failed and offers
        // both 导出诊断 and 重试 without crowding or clipping at narrow or wide sizes.
        {
            int exported = 0;
            FilePreview::setDiagnosticsExporter([&exported](std::function<void(const QString&)> done) {
                ++exported;
                if (done)
                    done({});
            });
            PreviewHost::Failure fail;
            fail.step = PreviewHost::Failure::Drawing;
            fail.error = E_FAIL;
            PreviewHost::HandlerInfo info;
            info.extension = u".docx"_s;
            info.name = u"Microsoft Word previewer"_s;
            info.server = u"prevhost.exe"_s;
            look->setPlainForCheck(FilePreview::HandlerFailed, PreviewHost::failureMessage(fail, info));
            auto* whyBar = named(lookWindow->contentItem(), u"previewWhyPlain");
            auto* whyText = named(lookWindow->contentItem(), u"previewWhyReason");
            auto* diagBtn = named(lookWindow->contentItem(), u"previewExportDiagnostics");
            auto* retryBtn = named(lookWindow->contentItem(), u"previewShowFormatted");
            picture(u"handler-failed-narrow.png"_s);
            check(whyBar && whyBar->isVisible(), u"failed preview shows its reason bar"_s);
            check(whyText && !whyText->property("truncated").toBool()
                    && whyText->property("contentWidth").toReal() <= whyText->width() + 1,
                u"narrow, the failure reason is whole"_s);
            check(diagBtn && diagBtn->isVisible() && diagBtn->mapToScene({0, 0}).x() >= 0
                    && retryBtn && retryBtn->isVisible()
                    && retryBtn->mapToScene({retryBtn->width(), 0}).x() <= lookWindow->width(),
                u"narrow, both 导出诊断 and 重试 stay within the window"_s);
            check(whyText && diagBtn
                    && whyText->mapToScene({0, whyText->height()}).y() <= diagBtn->mapToScene({0, 0}).y() + 1,
                u"narrow, stacked failure text stays above the buttons"_s);
            lookWindow->resize(820, 480);
            wait(80);
            lookWindow->grabWindow().save(output.filePath(u"handler-failed-wide.png"_s));
            check(whyText && diagBtn
                    && whyText->mapToScene({whyText->width(), 0}).x() <= diagBtn->mapToScene({0, 0}).x() + 1,
                u"wide, failure text sits beside the buttons without overlap"_s);
            PreviewHost::Failure notReg;
            notReg.step = PreviewHost::Failure::Starting;
            notReg.error = REGDB_E_CLASSNOTREG;
            PreviewHost::HandlerInfo wpsInfo;
            wpsInfo.extension = u".docx"_s;
            wpsInfo.progId = u"KWPS.Document.12"_s;
            look->setPlainForCheck(FilePreview::HandlerFailed, PreviewHost::failureMessage(notReg, wpsInfo));
            wait(40);
            lookWindow->grabWindow().save(output.filePath(u"handler-failed-wps.png"_s));
            check(whyText && !whyText->property("truncated").toBool()
                    && whyText->mapToScene({whyText->width(), 0}).x() <= diagBtn->mapToScene({0, 0}).x() + 1,
                u"wide, WPS repair hint fits beside buttons without clipping or overlap"_s);
            PreviewHost::HandlerInfo pptWpsInfo;
            pptWpsInfo.extension = u".pptx"_s;
            pptWpsInfo.progId = u"WPP.PPTX.6"_s;
            look->setPlainForCheck(FilePreview::HandlerFailed, PreviewHost::failureMessage(notReg, pptWpsInfo));
            wait(40);
            lookWindow->grabWindow().save(output.filePath(u"handler-failed-ppt-wps.png"_s));
            check(whyText && !whyText->property("truncated").toBool()
                    && whyText->property("text").toString().contains(u"暂不支持内置幻灯片排版预览"_s)
                    && whyText->mapToScene({whyText->width(), 0}).x() <= diagBtn->mapToScene({0, 0}).x() + 1,
                u"wide, PPT WPS repair hint explains no built-in slide renderer without clipping"_s);
            look->setPlainForCheck(FilePreview::NoHandler, PreviewHost::noHandlerMessage(pptWpsInfo));
            wait(40);
            lookWindow->grabWindow().save(output.filePath(u"no-handler-ppt-wps.png"_s));
            check(whyBar && whyBar->isVisible() && whyText && !whyText->property("truncated").toBool()
                    && whyText->property("text").toString().contains(u"暂不支持内置幻灯片排版预览"_s)
                    && whyText->property("text").toString().contains(u"系统预览窗格设置"_s),
                u"NoHandler shows custom PPT WPS plainNote without clipping"_s);
            look->setPlainForCheck(FilePreview::HandlerFailed, PreviewHost::failureMessage(notReg, pptWpsInfo));
            wait(40);
            look->exportDiagnostics();
            wait(40);
            check(exported == 1 && whyText && whyText->property("text").toString().contains(u"WinShun-diagnostics.zip"_s),
                u"导出诊断 runs the exporter and confirms what to send"_s);
            look->setPlainForCheck(FilePreview::Formatted, {});
            FilePreview::setDiagnosticsExporter({});
        }
        // GitHub #896: .asm (and other PerceivedType=text files) use WinShun's
        // built-in text preview instead of the white Windows TXT Previewer, and
        // mouse-wheel scrolling settles cleanly without runaway flick inertia.
        {
            QTemporaryDir asmDir;
            const QString asmFile = asmDir.filePath(u"startup_stm32f407.asm"_s);
            QFile out(asmFile);
            if (out.open(QIODevice::WriteOnly)) {
                QByteArray body;
                body.append("; STM32F407 startup assembly\n");
                for (int i = 1; i <= 240; ++i)
                    body.append(QStringLiteral("    LDR R0, =0x%1 ; line %2\n").arg(0x20000000 + i * 4, 8, 16, u'0').arg(i).toUtf8());
                out.write(body);
                out.close();
            }
            lookWindow->resize(720, 460);
            look->show({.path = asmFile, .name = u"startup_stm32f407.asm"_s});
            for (int i = 0; i < 120 && (look->reading() || look->kind() == FilePreview::Loading); ++i)
                wait(15);
            wait(80);
            check(look->kind() == FilePreview::Text && look->plain() == FilePreview::Formatted,
                u".asm opens with built-in Text preview, not COM handler (kind=%1, plain=%2)"_s
                    .arg(int(look->kind())).arg(int(look->plain())));
            auto* textList = named(lookWindow->contentItem(), u"previewTextLines"_s);
            check(textList && textList->isVisible(), u"previewTextLines is visible for .asm"_s);
            if (textList && textList->isVisible()) {
                const QPointF at = textList->mapToScene({textList->width() / 2, textList->height() / 2});
                QElapsedTimer wheelClock;
                wheelClock.start();
                for (int i = 0; i < 8; ++i) {
                    QWheelEvent turn(at, lookWindow->mapToGlobal(at), {}, QPoint(0, -120), Qt::NoButton,
                        Qt::NoModifier, Qt::NoScrollPhase, false);
                    turn.setTimestamp(static_cast<quint64>(wheelClock.elapsed()));
                    QCoreApplication::sendEvent(lookWindow, &turn);
                    wait(18);
                }
                wait(260);
                const qreal ySettled = textList->property("contentY").toReal();
                const bool flicking = textList->property("flicking").toBool();
                wait(320);
                const qreal yLater = textList->property("contentY").toReal();
                check(ySettled > 120, u".asm wheel scroll moved down (y=%1)"_s.arg(ySettled));
                check(!flicking && std::abs(yLater - ySettled) < 1.0,
                    u".asm wheel scroll settles without runaway inertia (y=%1 -> %2, flicking=%3)"_s
                        .arg(ySettled).arg(yLater).arg(flicking));
            }
            lookWindow->grabWindow().save(output.filePath(u"asm-preview.png"_s));
        }
        look->setWindowFactory({});
    }
    // ResultModel precision role diffing, timestamp parity, Elide cache bit-exactness, and elevatable suffix check.
    {
        ResultModel model;
        SearchResults rows;
        const std::uint32_t stamps[] {1'704'067'200u, 1'720'000'000u, 1'750'500'123u, 0u};
        for (int i = 0; i < 6; ++i) {
            SearchResult r;
            r.name = i == 0 ? u"年度财务报告_2026.docx"_s : u"report_item_%1.txt"_s.arg(i);
            r.path = u"D:\\工作目录\\项目报告\\"_s + r.name;
            r.modified = stamps[i % 4];
            r.created = stamps[(i + 1) % 4];
            rows.append(r);
        }
        model.assign(rows, {u"rep"_s});
        struct Change {
            int top = 0;
            int bottom = 0;
            QList<int> roles;
        };
        QList<Change> changes;
        const auto conn = QObject::connect(&model, &QAbstractItemModel::dataChanged, &model,
            [&](const QModelIndex& tl, const QModelIndex& br, const QList<int>& roles) {
                changes.append({tl.row(), br.row(), roles});
            });
        SearchResults updated = rows;
        updated[4].name = u"report_changed_4.pdf"_s;
        updated[4].path = u"D:\\工作目录\\report_changed_4.pdf"_s;
        updated[5].name = u"report_changed_5.pdf"_s;
        updated[5].path = u"D:\\工作目录\\report_changed_5.pdf"_s;
        model.assign(std::move(updated), {u"report"_s});
        QObject::disconnect(conn);

        const bool sawFullChanged = std::ranges::any_of(changes, [](const Change& c) {
            return c.top == 4 && c.bottom == 5 && c.roles.isEmpty();
        });
        const bool sawTargetedUnchanged = std::ranges::any_of(changes, [](const Change& c) {
            return c.top == 0 && c.bottom == 3 && !c.roles.isEmpty()
                && c.roles.contains(ResultModel::NameHtmlRole) && c.roles.contains(ResultModel::NameMatchesRole)
                && c.roles.contains(ResultModel::FolderMatchesRole) && !c.roles.contains(ResultModel::IconRole);
        });
        check(sawFullChanged && sawTargetedUnchanged,
            u"ResultModel::assign separates changed rows from highlight-only unchanged rows"_s);

        // Local yyyy-MM-dd HH:mm formatter parity with QDateTime::toLocalTime().
        bool dateParity = true;
        for (int i = 0; i < 4; ++i) {
            const std::uint32_t ts = stamps[i];
            const QString expected = knownTime(ts) == 0 ? QString()
                : QDateTime::fromSecsSinceEpoch(ts).toLocalTime().toString(u"yyyy-MM-dd HH:mm"_s);
            const QString got = model.data(model.index(i), ResultModel::ModifiedDateRole).toString();
            if (got != expected)
                dateParity = false;
        }
        check(dateParity, u"ResultModel ModifiedDateRole matches QDateTime local formatting"_s);

        // Compiled highlight cache matches both NameHtmlRole / NameMatchesRole / FolderMatchesRole.
        const QVariantList nameM = model.data(model.index(1), ResultModel::NameMatchesRole).toList();
        const QString nameH = model.data(model.index(1), ResultModel::NameHtmlRole).toString();
        check(nameM.size() == 2 && nameM[0].toInt() == 0 && nameM[1].toInt() == 6 && nameH.contains(u"<b>report</b>"_s),
            u"ResultModel compiled highlights match expected spans"_s);

        // Elide cache parity across ASCII, CJK, emoji surrogate pairs, HTML escaping, bold/non-bold, and narrow widths.
        QFont f;
        f.setPixelSize(14);
        QFont boldFont = f;
        boldFont.setBold(true);
        const QColor col(u"#005FB8"_s);
        const QString samples[] {
            u"F:\\项目资料\\2026\\年度财务报告_<final>&\"v3\"_🔥_release.pdf"_s,
            u"very_long_ascii_filename_for_elide_cache_verification_2026.tar.gz"_s,
            u"short.txt"_s,
        };
        bool elideParity = true;
        for (const QString& s : samples) {
            const elide::Ranges r {{4, 6}, {16, 4}};
            for (const qreal w : {-10.0, 0.0, 90.0, 180.0, 800.0}) {
                for (const bool b : {true, false}) {
                    elide::clearMetricsCache();
                    const QString cold = elide::shortenedHtml(s, r, w, b ? f : boldFont, col, b);
                    const QString warm = elide::shortenedHtml(s, r, w, b ? f : boldFont, col, b);
                    if (cold != warm)
                        elideParity = false;
                }
            }
        }
        check(elideParity, u"elide::shortenedHtml cached and uncached outputs are bit-identical"_s);

        // Zero-allocation canRunAsAdministrator suffix parity.
        const bool elevOk = shell::canRunAsAdministrator(u"C:\\Tools\\app.exe"_s)
            && shell::canRunAsAdministrator(u"C:\\Tools\\run.CMD"_s)
            && shell::canRunAsAdministrator(u"C:\\Tools\\script.ps1"_s)
            && !shell::canRunAsAdministrator(u"C:\\Tools\\.exe"_s)
            && !shell::canRunAsAdministrator(u"C:\\dir.exe\\readme.txt"_s)
            && !shell::canRunAsAdministrator(u"C:\\Tools\\app.exex"_s);
        check(elevOk, u"shell::canRunAsAdministrator matches executable suffixes without false positives"_s);
    }
    QFile report(output.filePath(u"preview-interactions.json"_s));
    if (!report.open(QIODevice::WriteOnly)) return false;
    report.write(QJsonDocument(QJsonObject {{u"passed"_s, passed}, {u"platform"_s, QGuiApplication::platformName()},
        {u"checks"_s, checks}}).toJson());
    return passed;
}
}
