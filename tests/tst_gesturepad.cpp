// The mouse gestures' settings window: its drawing pad (PadReader) takes a
// press only where the pad is what is pressed. Scrolled under the page's
// tabs it is still laid out there, but the scrolling list clips it, and the
// tabs are what is clicked (a user's report: the tabs did not answer while
// the pad was under them). An open panel over it takes the press too.
#include "PadReader.h"

#include <QMouseEvent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>

#include <memory>

namespace {

using ws::gestureseditor::PadReader;

// Sent straight to the window, as Windows delivers them; `pos` in the
// window's own logical pixels.
void send(QQuickWindow& window, QEvent::Type type, QPointF pos, Qt::MouseButton button, Qt::MouseButtons buttons)
{
    QMouseEvent event(type, pos, pos, window.mapToGlobal(pos), button, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(&window, &event);
}

void press(QQuickWindow& window, QPointF pos, Qt::MouseButton button = Qt::RightButton)
{
    send(window, QEvent::MouseButtonPress, pos, button, button);
}

void release(QQuickWindow& window, QPointF pos, Qt::MouseButton button = Qt::RightButton)
{
    send(window, QEvent::MouseButtonRelease, pos, button, Qt::NoButton);
}

// The settings window as GesturesWindow.qml lays it out: the tabs at the top
// (they take the left button), under them the cards in a list that clips,
// scrolled so that the pad's top 40 pixels are under the tabs.
struct Page {
    QQuickWindow window;
    std::unique_ptr<QQuickItem> tabs = std::make_unique<QQuickItem>(window.contentItem());
    std::unique_ptr<QQuickItem> list = std::make_unique<QQuickItem>(window.contentItem());
    std::unique_ptr<QQuickItem> content = std::make_unique<QQuickItem>(list.get());
    std::unique_ptr<QQuickItem> pad = std::make_unique<QQuickItem>(content.get());
    PadReader reader;

    Page()
    {
        window.setFlags(Qt::Tool | Qt::FramelessWindowHint);
        window.setGeometry(100, 100, 400, 300);
        window.contentItem()->setSize(QSizeF(400, 300));
        tabs->setSize(QSizeF(400, 60));
        tabs->setAcceptedMouseButtons(Qt::LeftButton);
        list->setPosition(QPointF(0, 60));
        list->setSize(QSizeF(400, 240));
        list->setClip(true);
        content->setPosition(QPointF(0, -80)); // scrolled down 80
        content->setSize(QSizeF(400, 600));
        pad->setPosition(QPointF(24, 60)); // in the window: 20 to 160, its top 40 under the tabs
        pad->setSize(QSizeF(352, 140));
        reader.setTarget(pad.get());
    }
};

} // namespace

class GesturePadTest : public QObject {
    Q_OBJECT

private slots:
    // Where the pad shows, a press draws on it, as before.
    void pressOnTheShownPadDraws()
    {
        Page page;
        QSignalSpy finished(&page.reader, &PadReader::finished);
        press(page.window, QPointF(200, 120));
        QVERIFY(page.reader.drawing());
        release(page.window, QPointF(200, 120));
        QVERIFY(!page.reader.drawing());
        QCOMPARE(finished.count(), 1);
    }

    // Under the tabs it is hidden: a click there is the tabs', with either button.
    void pressOnTheTabsOverThePadIsTheTabs()
    {
        Page page;
        QSignalSpy finished(&page.reader, &PadReader::finished);
        for (const Qt::MouseButton button : {Qt::LeftButton, Qt::RightButton, Qt::MiddleButton}) {
            press(page.window, QPointF(200, 40), button);
            QVERIFY2(!page.reader.drawing(), qPrintable(QString::number(button)));
            release(page.window, QPointF(200, 40), button);
        }
        QCOMPARE(finished.count(), 0);
    }

    // The list's own edge clips it even where nothing takes the press above it.
    void pressPastTheListsEdgeIsNotThePad()
    {
        Page page;
        page.tabs->setVisible(false);
        press(page.window, QPointF(200, 40));
        QVERIFY(!page.reader.drawing());
    }

    // An open panel laid over the window (PickerPanel, DropMenu) takes the press.
    void panelOverThePadTakesThePress()
    {
        Page page;
        QQuickItem panel(page.window.contentItem());
        panel.setSize(QSizeF(400, 300));
        panel.setZ(1000);
        panel.setAcceptedMouseButtons(Qt::AllButtons);
        press(page.window, QPointF(200, 120));
        QVERIFY(!page.reader.drawing());
        release(page.window, QPointF(200, 120));

        panel.setVisible(false); // closed: the pad again
        press(page.window, QPointF(200, 120));
        QVERIFY(page.reader.drawing());
        release(page.window, QPointF(200, 120));
    }

    // Items drawn inside the pad that take no buttons (its words, its trail) do not stop it.
    void wordsOnThePadDoNotStopIt()
    {
        Page page;
        QQuickItem words(page.content.get());
        words.setPosition(QPointF(24, 60));
        words.setSize(QSizeF(352, 140));
        words.setZ(1);
        press(page.window, QPointF(200, 120));
        QVERIFY(page.reader.drawing());
        release(page.window, QPointF(200, 120));
    }

    // Once it draws, the press's other buttons and the drag are its own wherever they go (a chord).
    void aStartedGestureKeepsTheMouse()
    {
        Page page;
        QSignalSpy finished(&page.reader, &PadReader::finished);
        press(page.window, QPointF(200, 120));
        send(page.window, QEvent::MouseMove, QPointF(200, 40), Qt::NoButton, Qt::RightButton); // up, over the tabs
        QVERIFY(page.reader.drawing());
        release(page.window, QPointF(200, 40));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished.constFirst().constFirst().toString(), QStringLiteral("U"));
    }
};

QTEST_MAIN(GesturePadTest)
#include "tst_gesturepad.moc"
