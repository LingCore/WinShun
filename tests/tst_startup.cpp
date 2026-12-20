// What a start reads from the disk and how (platform/ReadAhead.h, FontFile.h).
#include "FontFile.h"
#include "UiFont.h"
#include "platform/ReadAhead.h"

#include <QDir>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QImage>
#include <QLoggingCategory>
#include <QPainter>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>

using namespace ws;
using namespace Qt::StringLiterals;

namespace {

// Qt has gone through every installed font for an alias: it says so.
std::atomic<int> g_listings {0};
QtMessageHandler g_next = nullptr;

void countListings(QtMsgType type, const QMessageLogContext& context, const QString& text)
{
    if (context.category && qstrcmp(context.category, "qt.text.font.match") == 0) {
        if (text.contains("aliases populated"_L1))
            ++g_listings;
        return;
    }
    g_next(type, context, text);
}

QImage drawn(QFont::Weight weight)
{
    QFont font = QGuiApplication::font();
    font.setPixelSize(32);
    font.setWeight(weight);
    QImage image(400, 60, QImage::Format_Grayscale8);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.setFont(font);
    painter.drawText(8, 44, u"搜索结果 Aa Жж"_s);
    return image;
}

qint64 ink(const QImage& image)
{
    qint64 sum = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x)
            sum += 255 - image.constScanLine(y)[x];
    }
    return sum;
}

} // namespace

class StartupTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        g_next = qInstallMessageHandler(countListings); // over QTest's own
        QLoggingCategory::setFilterRules(u"qt.text.font.match=true"_s);
    }
    void cleanupTestCase() { qInstallMessageHandler(g_next); }

    // The first bold word made Qt open the file of every installed font, on the GUI thread.
    void everyWeightWithoutGoingThroughTheFonts()
    {
        uifont::initialize();
        QCOMPARE(QGuiApplication::font().family(), u"Alibaba PuHuiTi 3.0"_s);
        const qint64 regular = ink(drawn(QFont::Normal));
        QVERIFY(regular > 0);
        QCOMPARE(ink(drawn(QFont::Medium)), regular); // one file: thickened from bold on
        QCOMPARE(ink(drawn(QFont::DemiBold)), regular);
        QVERIFY2(ink(drawn(QFont::Bold)) > regular * 11 / 10, "bold is drawn thicker");
        QCOMPARE(g_listings.load(), 0);

        // What no weight listed helps with (an italic) is got over with ahead, once.
        uifont::listEveryFont();
        QCOMPARE(g_listings.load(), 1);
        QFont italic = QGuiApplication::font();
        italic.setItalic(true);
        QVERIFY(QFontMetrics(italic).height() > 0);
        QCOMPARE(g_listings.load(), 1);
    }

    void noFontIsNotMarked()
    {
        QByteArray text(64, 'x');
        QVERIFY(!markFontWeight({reinterpret_cast<uchar*>(text.data()), std::size_t(text.size())}, 8));
        QVERIFY(!markFontWeight({}, 8));
        // Cut short within its tables: nothing past the end is touched.
        QFile file(QCoreApplication::applicationDirPath() + u"/fonts/AlibabaPuHuiTi-3-55-Regular.ttf"_s);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QByteArray start = file.read(200);
        QVERIFY(!markFontWeight({reinterpret_cast<uchar*>(start.data()), std::size_t(start.size())}, 8));
    }

    void filesOfAStart()
    {
        QTemporaryDir folder;
        const QDir root(folder.path());
        for (const char* name : {"Qt6Core.dll", "WinShun.exe", "pdfium.dll", "platforms/qwindows.dll", "qml/QtQuick/Shapes/qmlshapesplugin.dll",
                 "qml/QtQuick/qmldir", "plugins/other/plugin.dll", "fonts/a.ttf"}) {
            const QString path = root.filePath(QString::fromLatin1(name));
            QVERIFY(root.mkpath(QFileInfo(path).path()));
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly) && file.write("x") == 1);
        }
        const readahead::Files files = readahead::filesOf(QDir::toNativeSeparators(folder.path()).toStdWString());
        QStringList names;
        for (const std::wstring& path : files.images)
            names.append(root.relativeFilePath(QString::fromStdWString(path)));
        names.sort();
        QCOMPARE(names, QStringList({u"Qt6Core.dll"_s, u"platforms/qwindows.dll"_s, u"qml/QtQuick/Shapes/qmlshapesplugin.dll"_s}));
        QCOMPARE(files.data.size(), std::size_t {1});
        QVERIFY(readahead::filesOf(L"C:\\no such folder").images.empty());

        // A folder that may not be listed: passed over. Thrown on the reading thread, it ended the program as it started.
        const auto everyoneListing = [&root](const QString& how, const QString& whom) {
            return QProcess::execute(u"icacls.exe"_s, {QDir::toNativeSeparators(root.filePath(u"qml/QtQuick"_s)), how, whom, u"/q"_s});
        };
        QCOMPARE(everyoneListing(u"/deny"_s, u"*S-1-1-0:(RD)"_s), 0);
        const auto again = qScopeGuard([&] { everyoneListing(u"/remove:d"_s, u"*S-1-1-0"_s); });
        QCOMPARE(readahead::filesOf(QDir::toNativeSeparators(folder.path()).toStdWString()).images.size(), std::size_t {2});
    }

    void readsWholeFiles()
    {
        QTemporaryDir folder;
        const QString path = folder.filePath(u"data.bin"_s);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(QByteArray(300'000, 'd')) == 300'000);
        file.close();
        const std::wstring data = QDir::toNativeSeparators(path).toStdWString();
        QCOMPARE(readahead::read(data, readahead::As::Data), std::size_t {300'000});
        QCOMPARE(readahead::read(data, readahead::As::Image), std::size_t {0}); // no program
        QVERIFY(readahead::read(QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString(), readahead::As::Image) > 100'000);
        QCOMPARE(readahead::read(data + L".none", readahead::As::Data), std::size_t {0});
        QVERIFY(QFile::remove(path)); // not held open
    }
};

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "windows:fontengine=freetype"); // as main.cpp has it
    QGuiApplication app(argc, argv);
    StartupTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_startup.moc"
