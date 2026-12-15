// The gestures' translation bubble with the dictionary under it (GitHub #731):
// the translation as before, then a hairline and what the dictionary says, a
// line each, a size smaller and quieter, cut after a few lines; a bubble that
// is not a translation (an error, a plugin to install) has no dictionary.
//
// The bubble is a real window, shown by the screen's own scale for the moment
// it takes to read back what it drew, so this skips itself while someone is
// using the mouse or the keyboard. WINSHUN_BUBBLE_PICTURES=<folder> also
// saves what each case drew, as PNG.

#ifndef NOMINMAX
#define NOMINMAX // before windows.h comes in with Cards.h
#endif

#include "Cards.h"
#include "Look.h"

#include <QDir>
#include <QImage>
#include <QTest>

#include <objidl.h>

#include <algorithm>
#include <vector>
using std::max;
using std::min;
#include <gdiplus.h>

using namespace gestures;
using namespace Qt::StringLiterals;

namespace {

constexpr DWORD kQuietMs = 8000;

DWORD quietFor()
{
    LASTINPUTINFO last {sizeof last};
    return ::GetLastInputInfo(&last) ? ::GetTickCount() - last.dwTime : 0;
}

Look lookFor(bool dark, bool chinese)
{
    Look look;
    look.chinese = chinese;
    look.dark = dark;
    if (dark) {
        look.background = 0xff2b2b2b;
        look.text = 0xfff3f3f3;
        look.subtext = 0xffa6a6a6;
        look.edge = 0x1affffff;
    }
    return look;
}

struct Picture {
    int width = 0;
    int height = 0;
    std::vector<std::uint32_t> pixels;

    QImage image() const
    {
        return QImage(reinterpret_cast<const uchar*>(pixels.data()), width, height, QImage::Format_ARGB32_Premultiplied).copy();
    }
};

std::wstring lines(int n, const std::wstring& word)
{
    std::wstring text;
    for (int i = 0; i < n; ++i)
        text += (i ? L"\n" : L"") + word + std::to_wstring(i);
    return text;
}

} // namespace

class BubbleTest : public QObject {
    Q_OBJECT

    bool m_someoneThere = false;
    ULONG_PTR m_gdiplus = 0; // what Cards draws with: the plugin's engine starts it
    Cards m_cards;
    int m_pictures = 0;

    // What a bubble by the middle of the screen draws once `update` has put its words in.
    Picture bubble(const Look& look, BubbleState state, const std::wstring& text, const std::wstring& note, const QString& name)
    {
        m_cards.setLook(look);
        const POINT at {::GetSystemMetrics(SM_CXSCREEN) / 2, ::GetSystemMetrics(SM_CYSCREEN) / 3};
        m_cards.bubble(at, [] {});
        QTest::qWait(30);
        m_cards.update(state, text, note);
        QTest::qWait(60);
        Picture picture;
        if (!m_cards.bubbleImage(&picture.width, &picture.height, &picture.pixels))
            return {};
        if (const QByteArray folder = qgetenv("WINSHUN_BUBBLE_PICTURES"); !folder.isEmpty()) {
            QDir dir(QString::fromLocal8Bit(folder));
            dir.mkpath(u"."_s);
            picture.image().save(dir.filePath(QStringLiteral("%1-%2.png").arg(++m_pictures, 2, 10, QLatin1Char('0')).arg(name)));
        }
        m_cards.closeBubble();
        return picture;
    }

private slots:
    void initTestCase()
    {
        m_someoneThere = quietFor() < kQuietMs;
        if (m_someoneThere)
            return;
        Gdiplus::GdiplusStartupInput input;
        QCOMPARE(Gdiplus::GdiplusStartup(&m_gdiplus, &input, nullptr), Gdiplus::Ok);
        QVERIFY(m_cards.create());
    }

    void cleanupTestCase()
    {
        m_cards.destroy();
        if (m_gdiplus)
            Gdiplus::GdiplusShutdown(m_gdiplus);
    }

    void init()
    {
        if (m_someoneThere)
            QSKIP("someone is using the mouse or the keyboard");
    }

    void dictionaryUnderTheTranslation()
    {
        const std::wstring translation = L"你好";
        const std::wstring dictionary = L"hello  /həˈləʊ/\n【int.】 喂；你好\n【n.】 招呼\n【v.】 打招呼";
        for (const bool dark : {false, true}) {
            for (const bool chinese : {true, false}) {
                const Look look = lookFor(dark, chinese);
                const QString name = QStringLiteral("%1-%2").arg(dark ? u"dark"_s : u"light"_s, chinese ? u"zh"_s : u"en"_s);
                const Picture plain = bubble(look, BubbleState::Result, translation, {}, name + u"-plain"_s);
                const Picture with = bubble(look, BubbleState::Result, translation, dictionary, name + u"-dictionary"_s);
                QVERIFY2(plain.height > 0 && with.height > 0, qPrintable(name));
                // Four more lines (and the hairline): clearly taller; as wide as the words need, not narrower.
                QVERIFY2(with.height >= plain.height + 4 * 13, qPrintable(QStringLiteral("%1: %2 -> %3").arg(name).arg(plain.height).arg(with.height)));
                QVERIFY2(with.width >= plain.width, qPrintable(name));
                // Something is drawn under the translation: text in a colour that is not the card's.
                const QImage picture = with.image();
                const QRgb card = picture.pixel(2, with.height - 3);
                int ink = 0;
                for (int y = plain.height - 8; y < with.height - 8; ++y) {
                    for (int x = 0; x < with.width; ++x)
                        ink += picture.pixel(x, y) != card ? 1 : 0;
                }
                QVERIFY2(ink > 200, qPrintable(QStringLiteral("%1: %2 pixels").arg(name).arg(ink)));
            }
        }
    }

    // A long entry is cut after a few lines: the bubble is not a dictionary page.
    void longDictionaryIsCut()
    {
        const Look look = lookFor(false, true);
        const Picture eight = bubble(look, BubbleState::Result, L"你好", lines(8, L"meaning "), u"cut-8"_s);
        const Picture many = bubble(look, BubbleState::Result, L"你好", lines(40, L"meaning "), u"cut-40"_s);
        QVERIFY(eight.height > 0 && many.height > 0);
        QCOMPARE(many.height, eight.height);
    }

    // A meaning longer than the bubble is wide wraps under its own words, and the bubble stays on the screen.
    void longLinesWrap()
    {
        const Look look = lookFor(false, false);
        const std::wstring meaning = L"to move quickly and lightly on foot, taking steps so that the feet are never both on the ground at once";
        const Picture one = bubble(look, BubbleState::Result, L"run", L"run  /rʌn/\nv. " + meaning, u"wrap-long"_s);
        const Picture two = bubble(look, BubbleState::Result, L"run", L"run  /rʌn/\nv. short", u"wrap-short"_s);
        QVERIFY(one.height > two.height); // wrapped onto more lines
        QVERIFY(one.width <= ::GetSystemMetrics(SM_CXSCREEN));
        QVERIFY(one.width > two.width); // and wider, up to the most a bubble takes
    }

    // Only a translation has the dictionary: no note under an error or a message.
    void onlyATranslationHasIt()
    {
        const Look look = lookFor(false, true);
        for (const BubbleState state : {BubbleState::Failed, BubbleState::NoService, BubbleState::NoPlugin}) {
            const Picture plain = bubble(look, state, L"没翻译成：超时", {}, u"message"_s);
            const Picture with = bubble(look, state, L"没翻译成：超时", L"hello\nline two", u"message-note"_s);
            QVERIFY(plain.height > 0);
            QCOMPARE(with.height, plain.height);
        }
    }
};

QTEST_MAIN(BubbleTest)
#include "tst_gesturebubble.moc"
