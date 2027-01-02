// --preview-capture-tools <dir> --pin-history [--english|--russian|--traditional] [--dark] [--style ...]:
// the 历史贴图 window (#868) off the screen across its states and narrowest size.
#include "CapturePreview.h"

#include "CapturePinHistory.h"
#include "WindowFrame.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTranslator>

#include <algorithm>
#include <vector>

namespace ws::captureplugin::preview {

using namespace Qt::StringLiterals;

namespace {

QString valueAfter(const QStringList& args, QStringView flag, const QString& fallback = {})
{
    const qsizetype at = args.indexOf(flag);
    return at >= 0 && at + 1 < args.size() ? args[at + 1] : fallback;
}

QImage samplePicture(QSize size, QColor paper, QColor accent, QColor ink, const QString& heading, const QStringList& lines)
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(paper);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(QRect(0, 0, size.width(), 12), accent);
    QFont f(QGuiApplication::font().family());
    f.setPixelSize(26);
    f.setBold(true);
    p.setFont(f);
    p.setPen(ink);
    p.drawText(QRect(24, 24, size.width() - 48, 38), Qt::AlignLeft | Qt::AlignVCenter, heading);
    f.setPixelSize(18);
    f.setBold(false);
    p.setFont(f);
    for (qsizetype i = 0; i < lines.size(); ++i)
        p.drawText(QRect(24, 72 + int(i) * 32, size.width() - 48, 28), Qt::AlignLeft | Qt::AlignVCenter, lines[i]);
    return image;
}

} // namespace

int runPinHistory(const QStringList& args)
{
    const QDir out(valueAfter(args, u"--preview-capture-tools"));
    QDir().mkpath(out.path());
    QTranslator translator;
    if ((args.contains(u"--english"_s) && translator.load(u":/i18n/capture_en.qm"_s))
        || (args.contains(u"--russian"_s) && translator.load(u":/i18n/capture_ru.qm"_s))
        || (args.contains(u"--traditional"_s) && translator.load(u":/i18n/capture_zh_TW.qm"_s)))
        QCoreApplication::installTranslator(&translator);

    CapturePinHistory model;
    WindowFrame frame(true);
    QQmlApplicationEngine engine;
    engine.addImportPath(QDir(valueAfter(args, u"--app-dir")).filePath(u"qml"_s));
    QQmlComponent component(&engine, u"WinShun"_s, u"PinHistoryPanel"_s);
    auto* window = qobject_cast<QQuickWindow*>(component.createWithInitialProperties(
        {{u"history"_s, QVariant::fromValue(&model)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    if (!window) {
        note(component.errorString());
        return 3;
    }
    frame.setWindow(window);
    showOffScreen(window);
    settle(window);

    bool ok = true;
    const auto check = [&](bool condition, const QString& what) {
        note((condition ? u"ok: "_s : u"FAIL: "_s) + what);
        ok = ok && condition;
    };
    const auto part = [&](const QString& name) { return visualItem(window->contentItem(), name); };

    const auto layoutFits = [&](const QString& name) {
        qreal rightEdge = 0;
        for (const char* btn : {"pinHistoryScreenshots", "pinHistoryRecordings", "pinHistorySaveFolder"}) {
            if (const QQuickItem* item = part(QString::fromLatin1(btn))) {
                const QRectF r = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
                rightEdge = std::max(rightEdge, r.right());
            }
        }
        bool clearFits = true;
        qreal headerLeftRight = 0;
        for (const char* badge : {"pinHistorySummary", "pinHistoryOrderBadge", "pinHistoryScopeBadge"}) {
            if (const QQuickItem* item = part(QString::fromLatin1(badge)); item && item->isVisible()) {
                const QRectF r = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
                headerLeftRight = std::max(headerLeftRight, r.right());
            }
        }
        if (const QQuickItem* clearBtn = part(u"pinHistoryClear"_s); clearBtn && clearBtn->isVisible()) {
            const QRectF cr = clearBtn->mapRectToScene(QRectF(0, 0, clearBtn->width(), clearBtn->height()));
            clearFits = cr.right() <= window->width() && cr.left() >= headerLeftRight + 4;
        } else {
            clearFits = headerLeftRight <= window->width();
        }
        bool filterFits = true;
        if (const QQuickItem* tabs = part(u"pinHistoryFilterTabs"_s); tabs && tabs->isVisible()) {
            const QRectF tr = tabs->mapRectToScene(QRectF(0, 0, tabs->width(), tabs->height()));
            if (const QQuickItem* search = part(u"pinHistorySearch"_s); search && search->isVisible()) {
                const QRectF sr = search->mapRectToScene(QRectF(0, 0, search->width(), search->height()));
                filterFits = sr.left() >= tr.right() + 4 && sr.right() <= window->width() && sr.width() >= 140;
            }
        }
        bool gridFits = true;
        int cols = 0;
        if (const QQuickItem* grid = part(u"pinHistoryGrid"_s); grid && grid->isVisible()) {
            cols = grid->property("columns").toInt();
            const qreal cellW = grid->property("cellWidth").toReal();
            gridFits = cols >= 2 && cols * cellW <= grid->width() + 0.5;
        }
        check(rightEdge <= window->width() && clearFits && filterFits && gridFits,
            u"%1: %2 x %3 logical, cols=%4, headerLeftRight=%5, footer buttons right=%6, clearFits=%7, filterFits=%8"_s
                .arg(name).arg(window->width()).arg(window->height()).arg(cols).arg(headerLeftRight).arg(rightEdge)
                .arg(clearFits).arg(filterFits));
    };

    const auto shot = [&](const QString& name) {
        settle(window, 2);
        layoutFits(name);
        ok = saveGrab(window, out.filePath(u"pin-history-%1.png"_s.arg(name))) && ok;
    };

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QString recentClosed = QCoreApplication::translate("ws::captureplugin::CapturePinHistory", "最近关闭优先");

    // 1. Populated state (mix of on-screen pin, closed pin, text card, unpinned capture, disk-only).
    std::vector<CapturePinHistory::PreviewEntry> entries;
    entries.push_back({u"mem:1"_s,
        CapturePinHistory::makeThumbnail(samplePicture({640, 380}, QColor(248, 250, 252), QColor(37, 99, 235), QColor(24, 34, 48),
            u"Q3 Sprint Board"_s, {u"API migration: done"_s, u"UI polish & i18n review"_s, u"Release checklist ready"_s})),
        {1920, 1080}, now - 25 * 1000, {}, true, true, false, true, 0, u"Q3 Sprint Board API migration done"_s, true, false});
    entries.push_back({u"mem:2"_s,
        CapturePinHistory::makeThumbnail(samplePicture({560, 340}, QColor(255, 251, 235), QColor(217, 119, 6), QColor(68, 45, 20),
            u"Invoice #2026-12"_s, {u"Subtotal: 1,280.00"_s, u"Tax: 102.40"_s, u"Total: 1,382.40"_s})),
        {1280, 720}, now - 4 * 60 * 1000, {}, false, true, false, true, 1, u"Invoice #2026-12 Total 1,382.40"_s, true, false});
    entries.push_back({u"mem:3"_s,
        CapturePinHistory::makeThumbnail(samplePicture({480, 260}, QColor(243, 244, 246), QColor(16, 185, 129), QColor(31, 41, 55),
            u"curl -s https://api.example.com"_s, {u"Authorization: Bearer ****"_s, u"200 OK · 42 ms"_s})),
        {480, 260}, now - 18 * 60 * 1000, u"curl -s https://api.example.com/v2/status"_s, false, false, false, true, 2, {}, false, false});
    entries.push_back({u"mem:4"_s,
        CapturePinHistory::makeThumbnail(samplePicture({600, 360}, QColor(239, 246, 255), QColor(99, 102, 241), QColor(30, 41, 59),
            u"Architecture Notes"_s, {u"1. Zero idle memory"_s, u"2. Async thumbnail decode"_s, u"3. Direct folder shortcuts"_s})),
        {1440, 900}, now - 75 * 60 * 1000, {}, false, false, false, false, 3, u"Architecture Notes Zero idle memory"_s, true, false});
    entries.push_back({u"disk:1700000000000"_s,
        CapturePinHistory::makeThumbnail(samplePicture({640, 380}, QColor(245, 243, 255), QColor(139, 92, 246), QColor(46, 16, 101),
            u"Previous Session"_s, {u"Saved in capture-history"_s, u"Restorable after restart"_s})),
        {2560, 1440}, now - 5 * 3600 * 1000, {}, false, false, true, false, 4, u"Previous Session capture-history"_s, true, false});
    entries.push_back({u"clip:901"_s,
        CapturePinHistory::makeThumbnail(samplePicture({500, 320}, QColor(254, 242, 242), QColor(239, 68, 68), QColor(69, 10, 10),
            u"Error Stack"_s, {u"Line 42: null handle"_s, u"Fixed in commit #921"_s})),
        {1024, 640}, now - 9 * 3600 * 1000, {}, false, false, false, false, 0, u"Error Stack Line 42 null handle"_s, true, true});

    std::vector<CapturePinHistory::PreviewEntry> pinsOnlyEntries;
    pinsOnlyEntries.push_back(entries[0]);
    pinsOnlyEntries.push_back(entries[1]);
    pinsOnlyEntries.push_back(entries[2]);

    model.setPreviewState(true, false, recentClosed,
        QCoreApplication::translate("ws::captureplugin::CapturePinHistory", "%1 项 · %2").arg(6).arg(u"3.8 MB"_s),
        u"F3"_s, std::move(entries));
    shot(u"list"_s);

    // 2. Narrowest window size (checks zero truncation / overlap in all 4 languages).
    window->resize(window->minimumWidth(), window->minimumHeight());
    settle(window);
    shot(u"narrowest"_s);
    auto* grid = part(u"pinHistoryGrid"_s);
    check(checkWheelScroll(grid), u"wheel moves pin history down and back up"_s);
    int restored = 0;
    QObject::connect(&model, &CapturePinHistory::restoreRequested, window, [&] { ++restored; });
    pressThumbnail(grid);
    check(restored == 1, u"one click restores one pin after scrolling"_s);

    // 2b. Filter tabs and OCR search (#921).
    model.setFilterMode(u"screenshots"_s);
    settle(window);
    check(model.count() == 5, u"#921: screenshots filter hides text-only pin (count=%1)"_s.arg(model.count()));
    model.setSearchText(u"Invoice"_s);
    settle(window);
    check(model.count() == 1, u"#921: OCR search narrows to matching screenshot (count=%1)"_s.arg(model.count()));
    shot(u"search"_s);
    model.setSearchText(u"PendingOcrTerm"_s);
    model.setRecognizing(true);
    settle(window);
    check(model.count() == 0 && model.recognizing(), u"#940: recognizing hint displays while searching unread entries"_s);
    shot(u"recognizing"_s);
    model.setRecognizing(false);
    model.setSearchText({});
    model.setFilterMode(u"all"_s);

    // 3. Pins-only mode.
    window->resize(760, 560);
    model.setPreviewState(true, true, recentClosed,
        QCoreApplication::translate("ws::captureplugin::CapturePinHistory", "%1 项 · %2").arg(3).arg(u"1.6 MB"_s),
        u"F3"_s, std::move(pinsOnlyEntries));
    shot(u"pins-only"_s);

    // 4. Notice toast + wide size.
    model.say(QCoreApplication::translate("ws::captureplugin::CapturePinHistory", "已贴回屏幕"));
    shot(u"notice"_s);
    model.say({});

    // 5. Empty (enabled).
    model.setPreviewState(true, false, recentClosed, {}, u"F3"_s, {});
    shot(u"empty"_s);

    // 6. Disabled in settings.
    model.setPreviewState(false, false, recentClosed, {}, u"F3"_s, {});
    shot(u"disabled"_s);

    note(u"pin-history: %1"_s.arg(ok ? u"passed"_s : u"failed"_s));
    return finish(window, ok);
}

} // namespace ws::captureplugin::preview
