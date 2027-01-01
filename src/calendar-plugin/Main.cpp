#include "Clock.h"
#include "DiagnosticLog.h"
#include "Planner.h"
#include "QuietTime.h"
#include "../capture-plugin/Protocol.h"
#include "PopupReveal.h"
#include "Phosphor.h"
#include "PluginWindow.h"
#include "QmlRuntime.h"
#include "UiLanguage.h"
#include "WindowFrame.h"
#include "platform/ClipboardTextMime.h"
#include "platform/IdleTrim.h"
#include "platform/WindowEffects.h"
#include "platform/WindowGraphics.h"

#include <QCursor>
#include <QJsonArray>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QScreen>
#include <QSet>
#include <QThreadPool>
#include <QTranslator>
#include <shellapi.h>

using namespace Qt::StringLiterals;
using namespace ws::calendar;
using ws::captureplugin::Protocol;

extern "C" __declspec(dllexport) int winshunCalendarMain(const wchar_t* host, int mode)
{
    // --preview-calendar --date YYYY-MM-DD --page 0|1|2 [--corners round|square]
    // [--picker] [--edit <index>] [--alert] renders the month, year/month picker,
    // reminder (new or existing), reminder alert card or clock settings in --output,
    // without attaching to Explorer.
    const bool preview = mode == 1;
    const auto dir = QString::fromWCharArray(host);
    const auto args = ws::pluginwindow::arguments();
    const auto option = [&](const QString& key) {
        int i = args.indexOf(key);
        return i < 0 ? QString() : args.value(i + 1);
    };
    const bool previewPicker = preview && args.contains(u"--picker"_s);
    const bool previewAlert = preview && args.contains(u"--alert"_s);
    const QString previewEdit = preview ? option(u"--edit"_s) : QString();
    qInstallMessageHandler(ws::pluginwindow::logToStderrAsUtf8);
    QByteArray pending;
    QJsonObject first;
    if (!preview) {
        first = Protocol::readFirst(&pending).value_or(QJsonObject {});
        if (first.value(u"method") != u"initialize"_s)
            return 2;
    }
    const auto params = first.value(u"params").toObject();
    auto look = params.value(u"appearance").toObject();
    if (preview)
        look = {{u"themeSetting"_s, option(u"--theme"_s)}, {u"uiStyle"_s, option(u"--style"_s)},
            {u"locale"_s, option(u"--locale"_s)}, {u"uiSize"_s, option(u"--size"_s)},
            {u"corners"_s, option(u"--corners"_s).isEmpty() ? u"round"_s : option(u"--corners"_s)},
            {u"transparency"_s, u"off"_s}};
    const bool software = look.value(u"renderer").toString() == u"software";
    qputenv("QT_QPA_PLATFORM", software ? "windows:fontengine=gdi" : "windows:fontengine=freetype");
    if (!software)
        qputenv("QT_D3D_NO_VBLANK_THREAD", "1");
    ws::qmlruntime::prepare();
    QCoreApplication::setLibraryPaths({dir});
    QCoreApplication::setApplicationName(u"WinShunCalendar"_s);
    int argc = 1;
    char name[] = "WinShunCalendar";
    char* argv[] = {name, nullptr};
    QGuiApplication app(argc, argv);
    ws::clipboardtext::install(); // pasted text in the wrong medium crashed Qt (GitHub #513)
    app.setQuitOnLastWindowClosed(false);
    QQuickWindow::setGraphicsApi(software ? QSGRendererInterface::Software : QSGRendererInterface::Direct3D11);
    QQuickWindow::setTextRenderType(QQuickWindow::NativeTextRendering);
    const bool wantBackdrop = !software && !preview && ws::win::backdropSupported();
    ws::SystemTheme::setBackdropAvailable(wantBackdrop);
    if (wantBackdrop) {
        QFont font = QGuiApplication::font();
        font.setStyleStrategy(QFont::StyleStrategy(font.styleStrategy() | QFont::NoSubpixelAntialias));
        QGuiApplication::setFont(font);
    }
    QTranslator translator;
    std::unique_ptr<QQmlApplicationEngine> engine;
    std::unique_ptr<QQuickWindow> panel;
    std::unique_ptr<QQuickWindow> alertWindow;
    const auto appearance = [&](const QJsonObject& a) {
        const auto locale = a.value(u"locale").toString(u"zh"_s);
        qputenv("WS_LOCALE", locale.toUtf8());
        ws::pluginwindow::applyLook(a);
        ws::SystemTheme::setBackdropOn(a.value(u"transparency"_s).toString(u"on"_s) == u"on");
        ws::uiLanguage::apply(translator, u"calendar"_s, locale);
        if (engine)
            engine->retranslate();
        const bool dark = app.styleHints()->colorScheme() == Qt::ColorScheme::Dark;
        if (panel) {
            ws::win::styleFramelessWindow(panel.get(), wantBackdrop);
            ws::win::setDarkFrame(panel.get(), dark);
        }
        if (alertWindow) {
            ws::win::styleFramelessWindow(alertWindow.get(), wantBackdrop);
            ws::win::setDarkFrame(alertWindow.get(), dark);
        }
    };
    appearance(look);
    const auto data
        = preview ? option(u"--data-dir"_s) : params.value(u"dataDir").toString(qEnvironmentVariable("WS_DATA_DIR"));
    if (!preview)
        ws::diagnostics::initialize(data);
    Planner planner(data);
    QObject::connect(&planner, &Planner::openSystemDateTimeRequested, &app, [] {
        ::ShellExecuteW(nullptr, L"open", L"ms-settings:dateandtime", nullptr, nullptr, SW_SHOWNORMAL);
    });
    Clock clock;
    ws::PopupReveal reveal;
    reveal.setReleaseDelay(std::chrono::seconds(20));
    ws::PopupReveal alertReveal;
    alertReveal.setReleaseDelay(std::chrono::seconds(20));
    QTimer dismiss;
    dismiss.setSingleShot(true);
    dismiss.setInterval(120);
    link::DismissGuard dismissGuard;
    ws::WindowFrame frame(true);
    frame.setFixedSize(true);
    frame.setCaptionGestures(false, false);
    ws::WindowFrame alertFrame(true);
    alertFrame.setFixedSize(true);
    alertFrame.setCaptionGestures(false, false);
    ws::IdleTrim trim([]() -> const char* { return nullptr; },
        [&] { return (panel && panel->isVisible()) || (alertWindow && alertWindow->isVisible()); });
    trim.setTrimAbove(std::size_t {4} << 20);
    QRect anchorArea;
    bool anchorTop = false;
    int revealSerial = 0;
    int alertRevealSerial = 0;
    std::function<void()> placeAlert;
    const auto ensureEngine = [&] {
        if (engine)
            return;
        ws::phosphor::loadFonts();
        ws::pluginwindow::useUiFont(ws::pluginwindow::uiFontFile(dir));
        if (wantBackdrop) {
            QFont font = QGuiApplication::font();
            font.setStyleStrategy(QFont::StyleStrategy(font.styleStrategy() | QFont::NoSubpixelAntialias));
            QGuiApplication::setFont(font);
        }
        engine = std::make_unique<QQmlApplicationEngine>();
        engine->addImportPath(dir + u"/qml"_s);
    };
    const auto show = [&](int page, bool prepare = false, const QString& focusDate = QString()) {
        if (prepare && panel && (panel->isVisible() || panel->isSceneGraphInitialized()))
            return true;
        trim.used();
        ensureEngine();
        if (!panel) {
            QQmlComponent component(engine.get(), QUrl(u"qrc:/qt/qml/WinShun/CalendarPanel.qml"_s));
            panel.reset(qobject_cast<QQuickWindow*>(
                component.createWithInitialProperties({{u"planner"_s, QVariant::fromValue(&planner)}})));
            if (!panel) {
                qWarning().noquote() << component.errorString();
                ws::diagnostics::record(u"calendar-panel"_s, {{u"stage"_s, u"qml"_s}});
                return false;
            }
            if (wantBackdrop)
                ws::win::keepAlpha(panel.get(), false);
            panel->create();
            if (!preview) {
                frame.setWindow(panel.get());
                reveal.setWindow(panel.get());
                ws::win::keepDarkFrameOnShow(panel.get());
                ws::win::disableTransitions(panel.get());
                // Keep bottom-anchored flyout flush above the taskbar when month
                // height changes between 4, 5 and 6 weeks.
                QObject::connect(panel.get(), &QWindow::heightChanged, &app, [&](int h) {
                    if (!panel || !panel->isVisible() || reveal.prewarming() || anchorTop || anchorArea.isEmpty())
                        return;
                    const int targetY = anchorArea.bottom() + 1 - h;
                    if (panel->y() != targetY)
                        panel->setY(targetY);
                });
                QObject::connect(
                    panel.get(), &QQuickWindow::sceneGraphInvalidated, &app,
                    [&] {
                        if (!engine || !panel || panel->isVisible())
                            return;
                        engine->collectGarbage();
                        trim.freed();
                    },
                    Qt::QueuedConnection);
                // The taskbar can take focus on press, before the clock sends
                // its toggle on release. Give that gesture time to complete,
                // but never leave an inactive month covering a shell flyout.
                QObject::connect(&dismiss, &QTimer::timeout, &app, [&] {
                    if (!panel || !panel->isVisible() || panel->isActive() || panel->property("page").toInt() != 0)
                        return;
                    if (clock.underPointer()
                        && ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000)) {
                        dismiss.start();
                        return;
                    }
                    if (clock.underPointer())
                        dismissGuard.noteFocusHide(GetTickCount64());
                    ws::diagnostics::record(u"calendar-clock"_s, {{u"stage"_s, u"lost-focus"_s}});
                    panel->hide();
                });
                QObject::connect(panel.get(), &QWindow::activeChanged, &app, [&] {
                    dismiss.stop();
                    if (!panel || reveal.prewarming() || panel->isActive() || panel->property("page").toInt() != 0)
                        return;
                    if (clock.underPointer())
                        dismiss.start();
                    else
                        panel->hide();
                });
                QObject::connect(panel.get(), &QWindow::visibleChanged, &app, [&](bool visible) {
                    if (panel && !visible) {
                        dismiss.stop();
                        // A closed editor has no live draft. Opening Settings again
                        // must start from the last committed clock preferences.
                        panel->setProperty("page", 0);
                        panel->setProperty("pickerOpen", false);
                        trim.poke();
                    }
                    if (alertWindow && alertWindow->isVisible() && placeAlert)
                        placeAlert();
                });
            }
            ws::win::styleFramelessWindow(panel.get(), wantBackdrop);
        }
        const bool wasVisible = panel->isVisible() && !reveal.prewarming();
        if (!prepare) {
            if (!focusDate.isEmpty())
                planner.select(focusDate);
            else if (!wasVisible)
                planner.select(preview ? option(u"--date"_s) : QString());
        }
        if (preview && !previewEdit.isEmpty()) {
            const auto rows = planner.agenda();
            const int editIdx = previewEdit.toInt();
            if (editIdx >= 0 && editIdx < rows.size())
                panel->setProperty("entry", rows.at(editIdx));
        }
        if (!wasVisible || panel->property("page").toInt() != page)
            panel->setProperty("page", page);
        if (previewPicker)
            panel->setProperty("pickerOpen", true);
        if (!preview)
            ws::win::setOnTop(panel.get(), page == 0);
        if (!wasVisible) {
            const QPoint cursor = QCursor::pos();
            QScreen* screen = QGuiApplication::screenAt(cursor);
            if (!screen)
                screen = app.primaryScreen();
            if (!preview && screen)
                ws::win::moveToMonitorOf(panel.get(), screen->geometry().center());
            const auto full = screen ? screen->geometry() : QRect(0, 0, 1920, 1080);
            const auto avail = screen ? screen->availableGeometry() : full;
            anchorArea = avail.adjusted(12, 12, -12, -12);
            panel->setProperty("available", preview ? 900 : anchorArea.height());
            anchorTop = avail.top() > full.top() || cursor.y() < anchorArea.top();
            const bool barLeft = avail.left() > full.left() || cursor.x() < anchorArea.left();
            panel->setProperty("fromTop", anchorTop);
            panel->setPosition(preview ? QPoint(-12000, -12000)
                                       : QPoint(barLeft ? anchorArea.left() : anchorArea.right() + 1 - panel->width(),
                                             anchorTop ? anchorArea.top() : anchorArea.bottom() + 1 - panel->height()));
        }
        ws::win::setDarkFrame(panel.get(), app.styleHints()->colorScheme() == Qt::ColorScheme::Dark);
        if (preview) {
            ws::win::setCloaked(panel.get(), true);
            panel->setFlag(Qt::WindowDoesNotAcceptFocus, true);
            panel->show();
        } else if (prepare) {
            reveal.prewarm();
        } else {
            if (wantBackdrop) {
                panel->setProperty("arriving", true);
                ws::win::expectActivation(panel.get());
            }
            if (!wasVisible)
                panel->setProperty("revealSerial", ++revealSerial);
            reveal.show();
            ws::win::bringToFront(panel.get());
        }
        return true;
    };

    placeAlert = [&] {
        if (!alertWindow)
            return;
        if (preview) {
            alertWindow->setProperty("available", 600);
            alertWindow->setPosition(QPoint(-12000, -12000));
            return;
        }
        const QPoint cursor = QCursor::pos();
        QScreen* screen = QGuiApplication::screenAt(cursor);
        if (!screen)
            screen = app.primaryScreen();
        if (screen)
            ws::win::moveToMonitorOf(alertWindow.get(), screen->geometry().center());
        const auto full = screen ? screen->geometry() : QRect(0, 0, 1920, 1080);
        const auto avail = screen ? screen->availableGeometry() : full;
        const QRect area = avail.adjusted(12, 12, -12, -12);
        alertWindow->setProperty("available", qMin(area.height(), 520));
        const int w = alertWindow->width();
        const int h = alertWindow->height();
        const bool barTop = avail.top() > full.top();
        const bool barLeft = avail.left() > full.left();
        int x = barLeft ? area.left() : area.right() + 1 - w;
        int y = barTop ? area.top() : area.bottom() + 1 - h;
        // Avoid overlapping the calendar flyout when both are open on the same screen.
        if (panel && panel->isVisible() && !reveal.prewarming() && panel->screen() == screen) {
            if (panel->x() - 12 - w >= area.left())
                x = panel->x() - 12 - w;
            else if (panel->x() + panel->width() + 12 + w <= area.right() + 1)
                x = panel->x() + panel->width() + 12;
            else
                y = barTop ? area.bottom() + 1 - h : area.top();
        }
        x = qBound(area.left(), x, qMax(area.left(), area.right() + 1 - w));
        y = qBound(area.top(), y, qMax(area.top(), area.bottom() + 1 - h));
        if (alertWindow->x() != x || alertWindow->y() != y)
            alertWindow->setPosition(x, y);
    };

    const auto ensureAlertWindow = [&]() -> bool {
        if (alertWindow)
            return true;
        trim.used();
        ensureEngine();
        QQmlComponent component(engine.get(), QUrl(u"qrc:/qt/qml/WinShun/ReminderAlert.qml"_s));
        alertWindow.reset(qobject_cast<QQuickWindow*>(
            component.createWithInitialProperties({{u"planner"_s, QVariant::fromValue(&planner)}})));
        if (!alertWindow) {
            qWarning().noquote() << component.errorString();
            ws::diagnostics::record(u"calendar-alert"_s, {{u"stage"_s, u"qml"_s}});
            return false;
        }
        if (wantBackdrop)
            ws::win::keepAlpha(alertWindow.get(), false);
        alertWindow->create();
        if (!preview) {
            alertFrame.setWindow(alertWindow.get());
            alertFrame.setNoActivate(true);
            alertReveal.setWindow(alertWindow.get());
            ws::win::keepDarkFrameOnShow(alertWindow.get());
            ws::win::disableTransitions(alertWindow.get());
            QObject::connect(alertWindow.get(), &QWindow::heightChanged, &app, [&](int) {
                if (alertWindow && alertWindow->isVisible())
                    placeAlert();
            });
            QObject::connect(alertWindow.get(), &QWindow::widthChanged, &app, [&](int) {
                if (alertWindow && alertWindow->isVisible())
                    placeAlert();
            });
            QObject::connect(
                alertWindow.get(), &QQuickWindow::sceneGraphInvalidated, &app,
                [&] {
                    if (!engine || (panel && panel->isVisible()) || (alertWindow && alertWindow->isVisible()))
                        return;
                    engine->collectGarbage();
                    trim.freed();
                },
                Qt::QueuedConnection);
            QObject::connect(alertWindow.get(), &QWindow::visibleChanged, &app, [&](bool visible) {
                if (!visible)
                    trim.poke();
            });
        }
        ws::win::styleFramelessWindow(alertWindow.get(), wantBackdrop);
        return true;
    };

    std::unique_ptr<Protocol> protocol;
    QTimer timer;
    QTimer snoozeTimer;
    snoozeTimer.setSingleShot(true);
    snoozeTimer.setTimerType(Qt::PreciseTimer);
    QTimer quietPoll;
    quietPoll.setInterval(5000);
    QSet<QString> surfacedIds;

    const auto armSnooze = [&] {
        const auto now = QDateTime::currentDateTime();
        const auto wake = planner.nextAlertWake(now);
        if (!wake.isValid()) {
            snoozeTimer.stop();
            return;
        }
        const qint64 delayMs = std::clamp<qint64>(now.msecsTo(wake), 200, 3600'000);
        snoozeTimer.start(int(delayMs));
    };

    const auto sendFallbackToast = [&](const QVariantList& due) {
        if (!protocol || due.isEmpty())
            return;
        QStringList lines;
        QString firstDate;
        for (const auto& item : due) {
            const auto row = item.toMap();
            if (firstDate.isEmpty())
                firstDate = row.value(u"targetDate"_s).toString();
            lines << row.value(u"whenLabel"_s).toString() + u" · "_s + row.value(u"title"_s).toString();
        }
        const QString query = firstDate.isEmpty() ? u"cal open"_s : u"cal open:"_s + firstDate;
        const QJsonArray click {QJsonObject {{u"type"_s, u"setQuery"_s}, {u"text"_s, query}}};
        protocol->notify(u"winshun/notify"_s,
            {{u"toast"_s, true}, {u"title"_s, Planner::tr("日历提醒 · %1").arg(due.size())},
                {u"text"_s, lines.join(u'\n')}, {u"click"_s, click}});
    };

    const auto syncAlertWindow = [&](bool chimeIfNew) {
        const auto due = planner.dueAlerts();
        armSnooze();
        QSet<QString> currentIds;
        for (const auto& item : due)
            currentIds.insert(item.toMap().value(u"id"_s).toString());
        surfacedIds.intersect(currentIds);
        if (due.isEmpty()) {
            quietPoll.stop();
            if (alertWindow && alertWindow->isVisible())
                alertWindow->hide();
            return;
        }
        if (!preview && quietTimeActive() && !(alertWindow && alertWindow->isVisible())) {
            if (!quietPoll.isActive())
                quietPoll.start();
            return;
        }
        quietPoll.stop();
        bool hasNew = false;
        for (const auto& id : currentIds) {
            if (!surfacedIds.contains(id))
                hasNew = true;
        }
        if (!ensureAlertWindow()) {
            if (hasNew)
                sendFallbackToast(due);
            surfacedIds = currentIds;
            return;
        }
        surfacedIds = currentIds;
        const bool wasVisible = alertWindow->isVisible() && !alertReveal.prewarming();
        placeAlert();
        ws::win::setDarkFrame(alertWindow.get(), app.styleHints()->colorScheme() == Qt::ColorScheme::Dark);
        if (preview) {
            ws::win::setCloaked(alertWindow.get(), true);
            alertWindow->setFlag(Qt::WindowDoesNotAcceptFocus, true);
            alertWindow->show();
        } else {
            if (!wasVisible)
                alertWindow->setProperty("revealSerial", ++alertRevealSerial);
            alertWindow->setProperty("_q_showWithoutActivating", true);
            alertReveal.show();
            alertWindow->setProperty("_q_showWithoutActivating", QVariant());
            ::SetWindowPos(reinterpret_cast<HWND>(alertWindow->winId()), HWND_TOPMOST, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            if (chimeIfNew && hasNew)
                ::MessageBeep(MB_ICONASTERISK);
        }
    };

    if (preview) {
        if (previewAlert) {
            const auto previewDate = QDate::fromString(option(u"--date"_s), Qt::ISODate);
            const QDate d = previewDate.isValid() ? previewDate : QDate::currentDate();
            if (planner.dueAlerts().isEmpty())
                planner.tick(QDateTime(d, QTime(12, 0)));
            if (!ensureAlertWindow())
                return 3;
            placeAlert();
            ws::win::setDarkFrame(alertWindow.get(), app.styleHints()->colorScheme() == Qt::ColorScheme::Dark);
            ws::win::setCloaked(alertWindow.get(), true);
            alertWindow->setFlag(Qt::WindowDoesNotAcceptFocus, true);
            alertWindow->show();
            QTimer::singleShot(600, &app, [&] {
                const auto out = option(u"--output"_s);
                const auto image = alertWindow->grabWindow();
                const bool ok = !out.isEmpty() && QDir().mkpath(out) && image.save(out + u"/calendar.png"_s);
                app.exit(ok ? 0 : 4);
            });
        } else {
            if (!show(option(u"--page"_s).toInt()))
                return 3;
            QTimer::singleShot(600, &app, [&] {
                const auto out = option(u"--output"_s);
                const auto image = panel->grabWindow();
                const bool ok = !out.isEmpty() && QDir().mkpath(out) && image.save(out + u"/calendar.png"_s);
                app.exit(ok ? 0 : 4);
            });
        }
    } else {
        const auto cleanup = [&] {
            clock.stop();
            quietPoll.stop();
            snoozeTimer.stop();
            if (alertWindow)
                alertWindow->hide();
            if (panel)
                panel->hide();
        };
        protocol = std::make_unique<Protocol>(pending);
        QObject::connect(protocol.get(), &Protocol::closed, &app, [&] {
            cleanup();
            app.quit();
        });
        QObject::connect(protocol.get(), &Protocol::notified, &app, [&](const QString& method, const QJsonObject& p) {
            if (method == u"appearance") {
                appearance(p);
                emit planner.changed();
                if (planner.hasPendingAlerts())
                    emit planner.alertsChanged();
                clock.apply(planner.clock());
            }
        });
        QObject::connect(&planner, &Planner::openCalendarRequested, &app, [&](const QString& targetDate) {
            dismissGuard.clear();
            show(0, false, targetDate);
        });
        QObject::connect(protocol.get(), &Protocol::requested, &app,
            [&](const QJsonValue& id, const QString& method, const QJsonObject& reqParams) {
                if (method == u"query") {
                    QJsonObject item {{u"id"_s, u"calendar"_s}, {u"title"_s, Planner::tr("打开日历")},
                        {u"subtitle"_s, planner.describe(QDate::currentDate().toString(Qt::ISODate))},
                        {u"icon"_s, u"ph:calendar-blank"_s},
                        {u"actions"_s,
                            QJsonArray {QJsonObject {{u"id"_s, u"open"_s}, {u"title"_s, Planner::tr("打开日历")}}}}};
                    protocol->respond(id, QJsonObject {{u"items"_s, QJsonArray {item}}, {u"cache"_s, 0}});
                } else if (method == u"action" || method == u"showSettings") {
                    dismissGuard.clear();
                    QString targetDate = method == u"action" ? reqParams.value(u"text"_s).toString().trimmed() : QString();
                    if (targetDate.startsWith(u"open:"_s))
                        targetDate = targetDate.mid(5);
                    if (!show(method == u"showSettings" ? 2 : 0, false, targetDate)) {
                        protocol->respondError(
                            id, -32002, Planner::tr("无法载入日历界面，请导出 WinShun-diagnostics.zip"));
                        return;
                    }
                    protocol->respond(
                        id, QJsonObject {{u"effects"_s, QJsonArray {QJsonObject {{u"type"_s, u"hide"_s}}}}});
                } else if (method == u"shutdown") {
                    cleanup();
                    protocol->respond(id, QJsonObject {});
                    app.quit();
                } else
                    protocol->respondError(id, -32601, u"Unknown method"_s);
            });
        QObject::connect(&clock, &Clock::approached, &app, [&] { show(0, true); });
        QObject::connect(&clock, &Clock::notificationCenterRequested, &app, [&] {
            dismissGuard.clear();
            if (panel && panel->isVisible())
                panel->hide();
        });
        QObject::connect(&clock, &Clock::pressed, &app, [&](bool settings) {
            const auto now = GetTickCount64();
            if (!settings && panel && panel->isVisible() && !reveal.prewarming()
                && panel->property("page").toInt() == 0) {
                dismissGuard.clear();
                panel->hide();
            } else if (!settings && dismissGuard.shouldSuppressOpen(now)) {
                dismissGuard.clear();
            } else {
                dismissGuard.clear();
                show(settings ? 2 : 0);
            }
        });
        QObject::connect(&clock, &Clock::systemTimeChanged, &app, [&] {
            const auto now = QDateTime::currentDateTime();
            planner.tick(now);
            timer.start(60000 - now.time().msecsSinceStartOfDay() % 60000);
            syncAlertWindow(true);
        });
        QObject::connect(&planner, &Planner::alertsChanged, &app, [&] { syncAlertWindow(true); });
        QObject::connect(&quietPoll, &QTimer::timeout, &app, [&] { syncAlertWindow(true); });
        QObject::connect(&snoozeTimer, &QTimer::timeout, &app, [&] {
            planner.tick(QDateTime::currentDateTime());
            syncAlertWindow(true);
        });
        const auto report = [&] {
            const auto text = planner.issue().isEmpty() ? planner.fallback : planner.issue();
            protocol->notify(
                u"winshun/status"_s, {{u"text"_s, text}, {u"tone"_s, text.isEmpty() ? u"ok"_s : u"error"_s}});
        };
        QObject::connect(&planner, &Planner::problem, &app, report);
        QObject::connect(&clock, &Clock::availability, &app, [&](const QString& why) {
            if (why != planner.fallback) {
                planner.fallback = why;
                emit planner.problem();
            }
        });
        QObject::connect(&planner, &Planner::clockChanged, &app, [&] { clock.apply(planner.clock()); });
        protocol->respond(
            first.value(u"id"), QJsonObject {{u"protocolVersion"_s, u"1"_s}, {u"name"_s, u"winshun.calendar"_s}});
        if (!planner.issue().isEmpty())
            report();
        clock.apply(planner.clock());
        const auto tick = [&] {
            const auto now = QDateTime::currentDateTime();
            planner.tick(now);
            timer.start(60000 - now.time().msecsSinceStartOfDay() % 60000);
        };
        timer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&timer, &QTimer::timeout, &app, tick);
        tick();
        syncAlertWindow(false);
    }
    int result = app.exec();
    QThreadPool::globalInstance()->waitForDone();
    alertWindow.reset();
    panel.reset();
    engine.reset();
    return result;
}
