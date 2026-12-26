#include "Favorites.h"
#include "FileIconProvider.h"
#include "ShellDisplayName.h"
#include "ShellPixels.h"
#include "SiteIconImage.h"
#include "ThumbnailHost.h"
#include "ThumbnailProvider.h"

#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QPainter>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <windows.h>
#include <psapi.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdlib>
#include <memory>
#include <utility>
#include <vector>

using namespace Qt::StringLiterals;
using namespace ws;
using Microsoft::WRL::ComPtr;

namespace {

QImage load(FileIconProvider& provider, const QString& url, int px = 32)
{
    return provider.image(url.sliced(QStringView(u"image://fileicon/").size()), QSize(px, px));
}

QString embedded(const QImage& image)
{
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return QString::fromLatin1("data:image/png;base64," + png.toBase64());
}

} // namespace

class TestCommandIcons : public QObject {
    Q_OBJECT

private slots:
    // The first icons after a start, asked for together as a new list asks
    // (the first test here: nothing in this process has asked Windows for an
    // icon yet). Windows answers one of them "not yet" (E_PENDING) while it
    // sets itself up for another thread: taken as "none", the program showed
    // as any program, or on Windows 10 with no icon at all, and stayed so
    // until Win顺 was started again, when the same search did it again
    // (a 0.69.0 report: 网易云音乐's row without its icon).
    // A folder's picture whose clear parts Windows' thumbnail cache turned
    // black (2026-12-14, seen in 空格预览 of a folder): told by its corners.
    void aFolderPictureBackedInBlackIsTold()
    {
        QImage clear(8, 8, QImage::Format_ARGB32_Premultiplied);
        clear.fill(Qt::transparent);
        QVERIFY(!blackCorners(clear));
        QImage black(8, 8, QImage::Format_ARGB32_Premultiplied);
        black.fill(qRgba(0, 0, 0, 255));
        for (int i = 2; i < 6; ++i)
            black.setPixel(i, i, qRgba(255, 200, 40, 255));
        QVERIFY(blackCorners(black));
        black.setPixel(0, 0, qRgba(0, 0, 0, 0)); // one clear corner: as made
        QVERIFY(!blackCorners(black));
        QVERIFY(!blackCorners(QImage()));
    }

    void theFirstIconsAskedTogetherAreTheirOwn()
    {
        const QString system = QDir::toNativeSeparators(qEnvironmentVariable("SystemRoot", u"C:\\Windows"_s)) + u"\\System32\\"_s;
        const QStringList programs {system + u"notepad.exe"_s, system + u"cleanmgr.exe"_s, system + u"charmap.exe"_s,
            system + u"cmd.exe"_s, system + u"taskmgr.exe"_s, system + u"mmc.exe"_s};
        for (const QString& program : programs)
            QVERIFY2(QFile::exists(program), qPrintable(program));
        QTest::failOnWarning(QRegularExpression(u"Icons: Windows has no picture.*"_s));
        FileIconProvider provider;
        std::vector<QImage> together(programs.size());
        std::vector<std::unique_ptr<QThread>> threads;
        std::atomic<bool> go {false};
        for (qsizetype i = 0; i < programs.size(); ++i) {
            threads.emplace_back(QThread::create([&, i] {
                while (!go.load())
                    QThread::yieldCurrentThread();
                together[i] = load(provider, FileIconProvider::iconUrl(programs[i], false));
            }));
            threads.back()->start();
        }
        go = true;
        for (const auto& thread : threads)
            QVERIFY(thread->wait(20000));
        for (qsizetype i = 0; i < programs.size(); ++i) {
            const QImage alone = FileIconProvider::fileIcon(programs[i], 32); // by now Windows has it
            QVERIFY2(!alone.isNull() && together[i] == alone, qPrintable(programs[i]));
        }
    }

    // A type outside the built-in list gets its thumbnail when a program on
    // this PC makes thumbnails of it (CorelDRAW's .cdr: asked for, never
    // shown, the list not having it). Three made-up types under the user's
    // own classes, removed after: one with a thumbnail handler (Windows' own
    // for pictures, so that a real thumbnail can be asked for), one with it
    // but called a document, one with none.
    void thumbnailsOfTypesWithAHandler()
    {
        const wchar_t* const kHandler = L"{C7657C4A-9F68-40fa-A4DF-96BC08EB3551}"; // Windows' photo thumbnail provider
        const std::wstring classes = L"Software\\Classes\\";
        std::vector<std::wstring> made;
        const auto cleanup = qScopeGuard([&] {
            for (const std::wstring& key : made)
                ::RegDeleteTreeW(HKEY_CURRENT_USER, key.c_str());
        });
        const auto set = [](const std::wstring& key, const wchar_t* name, const wchar_t* value) {
            return ::RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value,
                       static_cast<DWORD>((std::wcslen(value) + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
        };
        const auto addType = [&](const wchar_t* extension, bool handler, const wchar_t* perceived) {
            const std::wstring key = classes + extension;
            HKEY there = nullptr;
            if (::RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_READ, &there) == ERROR_SUCCESS) {
                ::RegCloseKey(there);
                return false; // someone's real type: not touched
            }
            made.push_back(key);
            bool ok = set(key, nullptr, L"WinShun test type");
            if (handler)
                ok = ok && set(key + L"\\ShellEx\\{e357fccd-a995-4576-b01f-234630154e96}", nullptr, kHandler);
            if (perceived)
                ok = ok && set(key, L"PerceivedType", perceived);
            return ok;
        };
        QVERIFY(addType(L".wsthumbdraw", true, nullptr));
        QVERIFY(addType(L".wsthumbdoc", true, L"document"));
        QVERIFY(addType(L".wsthumbnone", false, nullptr));

        QVERIFY(ThumbnailProvider::hasThumbnailType(u"D:\\设计\\海报.wsthumbdraw"_s));
        QVERIFY(ThumbnailProvider::hasThumbnailType(u"D:\\设计\\海报.WSTHUMBDRAW"_s));
        QVERIFY(!ThumbnailProvider::hasThumbnailType(u"D:\\设计\\合同.wsthumbdoc"_s)); // a document keeps its icon
        QVERIFY(!ThumbnailProvider::hasThumbnailType(u"D:\\设计\\海报.wsthumbnone"_s));
        // As before: the built-in types wherever they are, no shortcut, no name without a type.
        QVERIFY(ThumbnailProvider::hasThumbnailType(u"D:\\a\\photo.JPG"_s));
        QVERIFY(ThumbnailProvider::hasThumbnailType(u"D:\\a\\clip.mkv"_s));
        QVERIFY(!ThumbnailProvider::hasThumbnailType(u"D:\\a\\readme.txt"_s));
        QVERIFY(!ThumbnailProvider::hasThumbnailType(u"D:\\a\\Photoshop.lnk"_s));
        QVERIFY(!ThumbnailProvider::hasThumbnailType(u"D:\\a\\notes v1.2 final"_s));
        QVERIFY(!ThumbnailProvider::hasThumbnailType(u"D:\\a.b\\noextension"_s));
        QVERIFY(!ThumbnailProvider::hasThumbnailType(u"D:\\a\\trailing."_s));
        QVERIFY(!ThumbnailProvider::url(u"D:\\设计\\海报.wsthumbdraw"_s, 7).isEmpty());
        QVERIFY(ThumbnailProvider::url(u"\\\\nas\\设计\\海报.wsthumbdraw"_s, 7).isEmpty()); // a share: not read for a thumbnail

        // The thumbnail itself, by the handler registered: a picture saved under the made-up type.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage picture(96, 64, QImage::Format_RGB32);
        picture.fill(QColor(220, 30, 30));
        const QString path = QDir::toNativeSeparators(dir.filePath(u"海报.wsthumbdraw"_s));
        QVERIFY(picture.save(path, "PNG"));
        const QImage thumbnail = FileIconProvider::thumbnail(path, 48, false);
        QVERIFY2(!thumbnail.isNull(), "the registered handler made no thumbnail");
        const QColor middle = thumbnail.pixelColor(thumbnail.width() / 2, thumbnail.height() / 2);
        QVERIFY2(middle.red() > 180 && middle.green() < 80 && middle.blue() < 80, qPrintable(middle.name()));
    }

    // A handler that crashes (GitHub #551: Siemens NX's, for .prt files) ends
    // the thumbnail host, not this process: its type is given up on for the
    // run, with where it crashed in the log, and the other types' thumbnails
    // go on in a new host. One that never comes back is given up on alike,
    // the host going on with its other threads. The made-up types' "handlers"
    // are the host's test hooks (Thumbnails.cpp).
    void aCrashingHandlerTakesOnlyItsHost()
    {
        using namespace std::chrono_literals;
        thumbnailhost::close(); // the next one starts with these
        qputenv("WINSHUN_TEST_THUMBNAIL_CRASH", "wsthumbcrash");
        qputenv("WINSHUN_TEST_THUMBNAIL_HANG", "wsthumbhang");
        const auto restore = qScopeGuard([] {
            qunsetenv("WINSHUN_TEST_THUMBNAIL_CRASH");
            qunsetenv("WINSHUN_TEST_THUMBNAIL_HANG");
            thumbnailhost::close();
        });
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage picture(96, 64, QImage::Format_RGB32);
        picture.fill(QColor(30, 200, 30));
        const QString png = QDir::toNativeSeparators(dir.filePath(u"图.png"_s));
        QVERIFY(picture.save(png, "PNG"));
        const QString crash = QDir::toNativeSeparators(dir.filePath(u"零件.wsthumbcrash"_s));
        const QString hang = QDir::toNativeSeparators(dir.filePath(u"零件.wsthumbhang"_s));
        QVERIFY(QFile::copy(png, crash) && QFile::copy(png, hang));
        const auto green = [](const QImage& image) {
            const QColor middle = image.pixelColor(image.width() / 2, image.height() / 2);
            return middle.green() > 150 && middle.red() < 80 && middle.blue() < 80;
        };

        thumbnailhost::Result made = thumbnailhost::make(png, 48);
        QCOMPARE(made.outcome, thumbnailhost::Outcome::Made);
        QVERIFY(std::max(made.image.width(), made.image.height()) <= 48 && green(made.image));

        QTest::ignoreMessage(QtWarningMsg,
            QRegularExpression(u"^Thumbnail handler for \\.wsthumbcrash files crashed \\(c0000005 at WinShunExtract\\.exe\\+[0-9a-f]+\\)"_s));
        QCOMPARE(thumbnailhost::make(crash, 48).outcome, thumbnailhost::Outcome::Refused);
        QElapsedTimer again;
        again.start();
        QCOMPARE(thumbnailhost::make(crash, 48).outcome, thumbnailhost::Outcome::Refused); // not asked again
        QVERIFY(again.elapsed() < 100);
        made = thumbnailhost::make(png, 32);
        QCOMPARE(made.outcome, thumbnailhost::Outcome::Made);
        QVERIFY(green(made.image));

        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"^Thumbnail handler for \\.wsthumbhang files did not come back"_s));
        QCOMPARE(thumbnailhost::make(hang, 48, {}, 1500ms).outcome, thumbnailhost::Outcome::Refused);
        made = thumbnailhost::make(png, 64);
        QCOMPARE(made.outcome, thumbnailhost::Outcome::Made);
        QVERIFY(green(made.image));
    }

    // Simulate the minute of inactivity between searches with close().
    // Normal exits must not exhaust the restart limit for broken handlers.
    void thumbnailsSurviveRepeatedIdleExits()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(u"photo.png"_s);
        QImage picture(64, 48, QImage::Format_RGB32);
        picture.fill(Qt::green);
        QVERIFY(picture.save(path));
        thumbnailhost::close();
        const auto closeHost = qScopeGuard([] { thumbnailhost::close(); });
        for (int run = 1; run <= 21; ++run) {
            const auto result = thumbnailhost::make(path, 32);
            QVERIFY2(result.outcome == thumbnailhost::Outcome::Made, qPrintable(u"run %1"_s.arg(run)));
            thumbnailhost::close();
        }
    }

    void smallIconsStayCached()
    {
        FileIconProvider provider;
        std::vector<std::pair<QString, qint64>> keys;
        for (int i = 0; i < 256; ++i) {
            const QString url
                = FileIconProvider::pluginIconUrl({}, u"color:#%1"_s.arg(i, 6, 16, QLatin1Char('0')), false);
            const QImage image = load(provider, url);
            QCOMPARE(image.size(), QSize(32, 32));
            keys.emplace_back(url, image.cacheKey());
        }
        // The ordinary launcher's working set fits: an icon counts for what it holds.
        for (const auto& [url, key] : keys)
            QCOMPARE(load(provider, url).cacheKey(), key);
    }

    // Counted by what the pictures hold, 4 KB each here: the idle trim of a
    // few MB leaves a launcher's icons alone, a smaller one the latest of them.
    void trimCacheKeepsTheLatestIcons()
    {
        FileIconProvider provider;
        std::vector<std::pair<QString, qint64>> keys;
        for (int i = 0; i < 256; ++i) {
            const QString url
                = FileIconProvider::pluginIconUrl({}, u"color:#%1"_s.arg(i, 6, 16, QLatin1Char('0')), false);
            const QImage image = load(provider, url);
            QCOMPARE(image.sizeInBytes(), 4096);
            keys.emplace_back(url, image.cacheKey());
        }
        const auto kept = [&](int i) { return load(provider, keys[std::size_t(i)].first).cacheKey() == keys[std::size_t(i)].second; };
        FileIconProvider::trimCache(4LL * 1024 * 1024);
        for (int i = 0; i < 256; ++i)
            QVERIFY(kept(i));
        FileIconProvider::trimCache(64 * 4096);
        for (int i = 255; i >= 192; --i)
            QVERIFY(kept(i));
        QVERIFY(!kept(0) && !kept(191));
    }
    void resolvesProgramsWithoutRunningThem()
    {
        const QString cmd = QStandardPaths::findExecutable(u"cmd.exe"_s);
        QVERIFY(!cmd.isEmpty());
        const QImage expected = FileIconProvider::fileIcon(cmd, 32);
        QVERIFY(!expected.isNull());
        FileIconProvider provider;
        for (const QString& command : {u'"' + cmd + u"\" /c echo test"_s,
                 u"\"%SystemRoot%\\System32\\cmd.exe\" /c echo test"_s, u"cmd /c echo test"_s}) {
            QCOMPARE(load(provider, FileIconProvider::commandIconUrl(command, {}, {}, false)), expected);
        }

        QTemporaryDir temporary(QDir::tempPath() + u"/命令图标 with spaces-XXXXXX"_s);
        QVERIFY(temporary.isValid());
        const QString executable = temporary.filePath(u"图标程序.exe"_s);
        QVERIFY(QFile::copy(cmd, executable));
        QCOMPARE(
            load(provider, FileIconProvider::commandIconUrl(u"图标程序.exe --argument"_s, temporary.path(), {}, false)),
            FileIconProvider::fileIcon(executable, 32));
        const QString oldPath = qEnvironmentVariable("PATH");
        const auto restore = qScopeGuard([oldPath] { ::_wputenv_s(L"PATH", oldPath.toStdWString().c_str()); });
        QCOMPARE(::_wputenv_s(L"PATH", temporary.path().toStdWString().c_str()), 0);
        QCOMPARE(load(provider, FileIconProvider::commandIconUrl(u"图标程序 --argument"_s, {}, {}, false)),
            FileIconProvider::fileIcon(executable, 32));

        QFile script(temporary.filePath(u"never-run.cmd"_s));
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("@echo off\r\necho executed > \"%~dp0executed.txt\"\r\n");
        script.close();
        QVERIFY(!load(provider, FileIconProvider::commandIconUrl(script.fileName(), {}, {}, false)).isNull());
        QVERIFY(!QFile::exists(temporary.filePath(u"executed.txt"_s)));
    }

    void customPictureAndTheme()
    {
        FileIconProvider provider;
        QImage picture(32, 32, QImage::Format_ARGB32_Premultiplied);
        picture.fill(Qt::transparent);
        {
            QPainter painter(&picture);
            painter.fillRect(QRect(6, 6, 20, 20), QColor(10, 10, 10));
        }
        const QString icon = embedded(picture);
        QVERIFY(!favoriteIconPng(icon).isEmpty());
        const QString light = FileIconProvider::commandIconUrl(u"nonexistent-program.exe"_s, {}, icon, false);
        const QString dark = FileIconProvider::commandIconUrl(u"nonexistent-program.exe"_s, {}, icon, true);
        QCOMPARE(load(provider, light), siteicon::drawn(picture, 32, false));
        QCOMPARE(load(provider, dark), siteicon::drawn(picture, 32, true));
        QVERIFY(load(provider, light) != load(provider, dark));
        picture.fill(QColor(210, 60, 80));
        const QString replaced = FileIconProvider::commandIconUrl(u"nonexistent-program.exe"_s, {}, embedded(picture), false);
        QVERIFY(replaced != light);
        QVERIFY(load(provider, replaced) != load(provider, light));
    }

    void missingAndOfflineProgramsKeepAnIcon()
    {
        FileIconProvider provider;
        const QImage fallback = load(provider, FileIconProvider::commandIconUrl({}, {}, {}, false));
        QVERIFY(!fallback.isNull());
        QCOMPARE(load(provider, FileIconProvider::commandIconUrl(u"winshun-nonexistent-92.exe"_s, {}, {}, false)), fallback);
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(load(provider, FileIconProvider::commandIconUrl(u"\"\\\\winshun-offline-92\\share\\app.exe\" --arg"_s,
                     {}, {}, false)), fallback);
        QVERIFY2(timer.elapsed() < 2000, "An offline icon must not wait for the server");
        const QString cmd = QStandardPaths::findExecutable(u"cmd.exe"_s);
        QCOMPARE(load(provider, FileIconProvider::commandIconUrl(u'"' + cmd + u'"', {}, u"broken"_s, false)),
            FileIconProvider::fileIcon(cmd, 32));
    }

    // A shortcut whose icon file is gone (a browser's web app whose profile
    // moved, a program's that was uninstalled by hand): Windows draws the
    // blank page of a file of no known type, in the Start menu too, and the
    // row said nothing of what it starts (GitHub #597: "GitHub" over
    // firefox.exe's path, taken for an open window). What it points to is
    // shown then; a shortcut with an icon of its own keeps it.
    void aShortcutWithoutItsIconShowsItsProgram()
    {
        const QString system = QDir::toNativeSeparators(qEnvironmentVariable("SystemRoot", u"C:\\Windows"_s)) + u"\\System32\\"_s;
        const QString program = system + u"cmd.exe"_s;
        const QString other = system + u"notepad.exe"_s;
        QTemporaryDir temporary(QDir::tempPath() + u"/快捷方式图标-XXXXXX"_s);
        QVERIFY(temporary.isValid());
        const auto link = [&](const QString& name, const QString& icon) {
            const QString file = QDir::toNativeSeparators(temporary.filePath(name));
            ComPtr<IShellLinkW> shortcut;
            ComPtr<IPersistFile> saved;
            const bool made = SUCCEEDED(::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shortcut)))
                && SUCCEEDED(shortcut->SetPath(reinterpret_cast<LPCWSTR>(program.utf16())))
                && SUCCEEDED(shortcut->SetArguments(L"/c echo https://github.com/"))
                && (icon.isEmpty() || SUCCEEDED(shortcut->SetIconLocation(reinterpret_cast<LPCWSTR>(icon.utf16()), 0)))
                && SUCCEEDED(shortcut.As(&saved)) && SUCCEEDED(saved->Save(reinterpret_cast<LPCOLESTR>(file.utf16()), TRUE));
            return made ? file : QString();
        };
        const bool com = SUCCEEDED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        const auto done = qScopeGuard([com] {
            if (com)
                ::CoUninitialize();
        });
        const QString lost = link(u"GitHub.lnk"_s, QDir::toNativeSeparators(temporary.filePath(u"not-there.ico"_s)));
        const QString own = link(u"自带图标.lnk"_s, other);
        const QString plain = link(u"没设图标.lnk"_s, {});
        QVERIFY(!lost.isEmpty() && !own.isEmpty() && !plain.isEmpty());

        FileIconProvider provider;
        const QImage programIcon = FileIconProvider::fileIcon(program, 32);
        const QImage otherIcon = FileIconProvider::fileIcon(other, 32);
        QVERIFY(!programIcon.isNull() && !otherIcon.isNull() && programIcon != otherIcon);
        QCOMPARE(load(provider, FileIconProvider::iconUrl(lost, false)), programIcon); // a file's row
        QCOMPARE(load(provider, FileIconProvider::appIconUrl(lost, false, false)), programIcon); // a portable program's (#505)
        QCOMPARE(load(provider, FileIconProvider::iconUrl(own, false)), otherIcon);
        QCOMPARE(load(provider, FileIconProvider::iconUrl(plain, false)), programIcon);
    }

    // One lookup that does not come back leaves the other threads free: it
    // was never looked at, and nothing said which icon a row was waiting for
    // (a diagnostics package of 0.69.0 with one row's icon missing and not a
    // word about it). Said once now, with what it is of, and once more when
    // it does come back.
    void aLookupThatDoesNotComeBackIsNamed()
    {
        static const QString stuckUrl = FileIconProvider::pluginIconUrl({}, u"color:#5a1e0d"_s, false);
        static std::atomic<bool> release {false};
        static std::atomic<int> waiting {0};
        release = false;
        FileIconProvider::setLoadHook([](const QString& id) {
            if (!stuckUrl.endsWith(id))
                return;
            ++waiting;
            while (!release.load())
                ::Sleep(5);
            --waiting;
        });
        const auto unhook = qScopeGuard([] {
            release = true;
            FileIconProvider::setLoadHook(nullptr);
        });
        QQmlEngine engine;
        engine.addImageProvider(u"fileicon"_s, new FileIconProvider);
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nImage { asynchronous: true; sourceSize: Qt.size(32, 32) }", QUrl());
        std::unique_ptr<QObject> image(component.createWithInitialProperties({{u"source"_s, QUrl(stuckUrl)}}));
        QVERIFY2(image, qPrintable(component.errorString()));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"Icons: not back after \\d+ ms: color #5a1e0d.*"_s));
        QTRY_COMPARE(waiting.load(), 1);
        QTest::qWait(3200); // looked at 1.5 s after it began, and again
        QCOMPARE(image->property("status").toInt(), 2); // Image.Loading
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"Icons: back after \\d+ ms: color #5a1e0d.*"_s));
        release = true;
        QTRY_COMPARE(image->property("status").toInt(), 1); // Image.Ready
    }

    // Three lookups that do not come back took the three icon threads: no
    // icon came after them, every list's rows blank until Win顺 was started
    // again (GitHub #552's comment on 0.64.0). Another thread takes over for
    // each one stuck, and is given back when it returns.
    void threeStuckLookupsDoNotStopTheRest()
    {
        static const QStringList stuckUrls {FileIconProvider::pluginIconUrl({}, u"color:#5a1e01"_s, false),
            FileIconProvider::pluginIconUrl({}, u"color:#5a1e02"_s, false), FileIconProvider::pluginIconUrl({}, u"color:#5a1e03"_s, false)};
        static std::atomic<bool> release {false};
        static std::atomic<int> waiting {0};
        release = false;
        FileIconProvider::setLoadHook([](const QString& id) {
            if (std::ranges::none_of(stuckUrls, [&](const QString& url) { return url.endsWith(id); }))
                return;
            ++waiting;
            while (!release.load())
                ::Sleep(5);
            --waiting;
        });
        const auto unhook = qScopeGuard([] {
            release = true;
            FileIconProvider::setLoadHook(nullptr);
        });
        QQmlEngine engine;
        engine.addImageProvider(u"fileicon"_s, new FileIconProvider);
        QQmlComponent component(&engine);
        component.setData(R"(import QtQuick
Item {
    property var stuck: []
    property url other
    readonly property bool otherShown: other.toString() !== "" && shown.status === Image.Ready
    Repeater { model: parent.stuck; Image { asynchronous: true; source: modelData; sourceSize: Qt.size(32, 32) } }
    Image { id: shown; asynchronous: true; source: parent.other; sourceSize: Qt.size(32, 32) }
})",
            QUrl());
        std::unique_ptr<QObject> root(component.createWithInitialProperties({{u"stuck"_s, stuckUrls}}));
        QVERIFY2(root, qPrintable(component.errorString()));
        QTRY_COMPARE(waiting.load(), 3); // every thread there was
        QElapsedTimer clock;
        clock.start();
        root->setProperty("other", QUrl(FileIconProvider::pluginIconUrl({}, u"color:#0c5a1f"_s, false)));
        QTRY_VERIFY_WITH_TIMEOUT(root->property("otherShown").toBool(), 8000);
        qInfo("an icon asked for behind three stuck lookups came after %lld ms", clock.elapsed());
        QCOMPARE(waiting.load(), 3); // they are stuck still
        release = true;
        QTRY_COMPARE(waiting.load(), 0);
    }

    // An icon whose lookup does not come back (2026-12-03: Windows' thumbnail
    // cache waiting for a hung Explorer window) holds up neither the other
    // pictures nor the engine going away. Before, every picture of the engine
    // waited behind it on Qt's one image thread, and quitting Win顺 waited
    // for that thread for ever.
    void aStuckLookupHoldsNothingUp()
    {
        static const QString stuckUrl = FileIconProvider::pluginIconUrl({}, u"color:#5a1e0c"_s, false);
        static std::atomic<bool> release {false};
        static std::atomic<int> waiting {0};
        release = false;
        FileIconProvider::setLoadHook([](const QString& id) {
            if (!stuckUrl.endsWith(id))
                return;
            ++waiting;
            while (!release.load())
                ::Sleep(5);
            --waiting;
        });
        const auto unhook = qScopeGuard([] {
            release = true;
            FileIconProvider::setLoadHook(nullptr);
        });
        QElapsedTimer closing;
        {
            QQmlEngine engine;
            engine.addImageProvider(u"fileicon"_s, new FileIconProvider);
            // A check that fails lets the lookup go before the engine is
            // destroyed: the test then fails instead of hanging.
            const auto letGoOnFailure = qScopeGuard([&] {
                if (!closing.isValid())
                    release = true;
            });
            QQmlComponent component(&engine);
            component.setData(R"(import QtQuick
Item {
    property url first
    property url second
    readonly property bool secondShown: second.toString() !== "" && b.status === Image.Ready
    Image { asynchronous: true; source: parent.first; sourceSize: Qt.size(32, 32) }
    Image { id: b; asynchronous: true; source: parent.second; sourceSize: Qt.size(32, 32) }
})",
                QUrl());
            const QString otherUrl = FileIconProvider::pluginIconUrl({}, u"color:#0c5a1e"_s, false);
            std::unique_ptr<QObject> root(
                component.createWithInitialProperties({{u"first"_s, stuckUrl}, {u"second"_s, otherUrl}}));
            QVERIFY2(root, qPrintable(component.errorString()));
            QTRY_COMPARE(waiting.load(), 1);
            QTRY_VERIFY_WITH_TIMEOUT(root->property("secondShown").toBool(), 3000);
            closing.start();
            root.reset();
        } // the engine goes with its lookup still stuck
        QVERIFY2(closing.elapsed() < 1000, qPrintable(u"closing took %1 ms"_s.arg(closing.elapsed())));
        QCOMPARE(waiting.load(), 1); // nothing waited for it
        release = true;
        QTRY_COMPARE(waiting.load(), 0); // it ends on its own, with no one to tell
    }

    // GitHub #780: desktop.ini IconResource extraction (system DLL positive index &
    // negative resource ID, custom .dll left unlocked for rebuild/delete, custom .ico,
    // and clean fallback to the default folder icon on missing/invalid specs).
    void desktopIniFolderIcons()
    {
        FileIconProvider provider;
        const QImage defaultFolder = load(provider, FileIconProvider::iconUrl({}, true), 32);
        QVERIFY(!defaultFolder.isNull());
        QCOMPARE(FileIconProvider::folderIconUrl({}), u"image://fileicon/folder"_s);

        const QString system32
            = QDir::toNativeSeparators(qEnvironmentVariable("SystemRoot", u"C:\\Windows"_s)) + u"\\System32\\"_s;
        const QString imageres = system32 + u"imageres.dll"_s;
        QVERIFY2(QFile::exists(imageres), qPrintable(imageres));

        // 1. System DLL positive 0-based index (issue #780 example: imageres.dll,187)
        const QImage byIndex = load(provider, FileIconProvider::folderIconUrl(imageres + u",187"_s), 32);
        QCOMPARE(byIndex.size(), QSize(32, 32));
        QVERIFY(byIndex != defaultFolder);

        // 2. System DLL negative resource ID (Downloads folder icon: imageres.dll,-184) at 48 px (150% DPI)
        const QImage byResId = load(provider, FileIconProvider::folderIconUrl(imageres + u",-184"_s), 48);
        QCOMPARE(byResId.size(), QSize(48, 48));
        QVERIFY(byResId != load(provider, FileIconProvider::iconUrl({}, true), 48));

        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString tempRoot = QDir::toNativeSeparators(temp.path());

        // 3. Custom PE DLL copy: icon extracted read-only and DLL stays completely unlocked.
        const QString notepad = system32 + u"notepad.exe"_s;
        QVERIFY(QFile::exists(notepad));
        const QString customDll = tempRoot + u"\\custom_res.dll"_s;
        QVERIFY(QFile::copy(notepad, customDll));
        const QImage fromDll = load(provider, FileIconProvider::folderIconUrl(customDll + u",0"_s), 32);
        QCOMPARE(fromDll.size(), QSize(32, 32));
        QVERIFY(fromDll != defaultFolder);
        // Opening with exclusive write access (dwShareMode = 0) proves no handle or mapping remains open.
        const HANDLE exclusive = ::CreateFileW(customDll.toStdWString().c_str(), GENERIC_WRITE, 0, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        QVERIFY2(exclusive != INVALID_HANDLE_VALUE, "custom DLL must not stay locked after icon extraction");
        ::CloseHandle(exclusive);
        QVERIFY(QFile::remove(customDll));

        // 4. Custom .ico file referenced via folder's desktop.ini (end-to-end shellname -> FileIconProvider).
        const QString folderPath = tempRoot + u"\\red_folder"_s;
        QVERIFY(QDir().mkpath(folderPath));
        const auto clearAttr = qScopeGuard(
            [&] { ::SetFileAttributesW(folderPath.toStdWString().c_str(), FILE_ATTRIBUTE_DIRECTORY); });
        const QString icoPath = folderPath + u"\\red.ico"_s;
        {
            QImage red(32, 32, QImage::Format_ARGB32);
            red.fill(QColor(220, 30, 30));
            QByteArray png;
            QBuffer buf(&png);
            QVERIFY(buf.open(QIODevice::WriteOnly) && red.save(&buf, "PNG"));
            QByteArray ico;
            const auto le16 = [&](quint16 v) {
                ico.append(static_cast<char>(v & 0xFF));
                ico.append(static_cast<char>((v >> 8) & 0xFF));
            };
            const auto le32 = [&](quint32 v) {
                ico.append(static_cast<char>(v & 0xFF));
                ico.append(static_cast<char>((v >> 8) & 0xFF));
                ico.append(static_cast<char>((v >> 16) & 0xFF));
                ico.append(static_cast<char>((v >> 24) & 0xFF));
            };
            // ICONDIR (6 bytes) + ICONDIRENTRY (16 bytes) + PNG payload
            le16(0);
            le16(1);
            le16(1);
            ico.append(static_cast<char>(32));
            ico.append(static_cast<char>(32));
            ico.append(static_cast<char>(0));
            ico.append(static_cast<char>(0));
            le16(1);
            le16(32);
            le32(static_cast<quint32>(png.size()));
            le32(22);
            ico.append(png);
            QFile f(icoPath);
            QVERIFY(f.open(QIODevice::WriteOnly) && f.write(ico) == ico.size());
        }
        {
            QFile ini(folderPath + u"\\desktop.ini"_s);
            QVERIFY(ini.open(QIODevice::WriteOnly));
            ini.write("[.ShellClassInfo]\r\nIconResource=.\\red.ico,0\r\n");
        }
        QVERIFY(::SetFileAttributesW(folderPath.toStdWString().c_str(), FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY));

        const QString resolvedSpec = shellname::folderIcon(folderPath);
        QCOMPARE(resolvedSpec.compare(icoPath + u",0"_s, Qt::CaseInsensitive), 0);
        const QImage fromIco = load(provider, FileIconProvider::folderIconUrl(resolvedSpec), 32);
        QCOMPARE(fromIco.size(), QSize(32, 32));
        const QColor center = fromIco.pixelColor(16, 16);
        QVERIFY2(center.red() > 180 && center.green() < 80 && center.blue() < 80, qPrintable(center.name()));
        QVERIFY(QFile::remove(icoPath)); // unlocked immediately after extraction

        // 5. Missing file, out-of-range DLL index, and UNC spec fall back to the default folder icon.
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"^Icons: Windows has no picture for folder.*"_s));
        QCOMPARE(load(provider, FileIconProvider::folderIconUrl(tempRoot + u"\\gone.ico,0"_s), 32), defaultFolder);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"^Icons: Windows has no picture for folder.*"_s));
        QCOMPARE(load(provider, FileIconProvider::folderIconUrl(imageres + u",99999"_s), 32), defaultFolder);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(u"^Icons: Windows has no picture for folder.*"_s));
        QCOMPARE(load(provider, FileIconProvider::folderIconUrl(u"\\\\nas\\share\\a.ico,0"_s), 32), defaultFolder);
    }

    // GitHub #862: QCoreApplication::applicationFilePath() and other Qt paths use
    // forward slashes, which Windows shell APIs reject (falling back to the generic
    // .exe icon in clipboard history and to Control Panel in Win顺's own places).
    void forwardSlashPathsUseTheirOwnIcons()
    {
        const QString system32
            = QDir::toNativeSeparators(qEnvironmentVariable("SystemRoot", u"C:\\Windows"_s)) + u"\\System32\\"_s;
        const QString nativeExe = system32 + u"notepad.exe"_s;
        const QString slashExe = QDir::fromNativeSeparators(nativeExe);
        QVERIFY2(QFile::exists(nativeExe), qPrintable(nativeExe));
        QVERIFY(slashExe.contains(u'/') && !slashExe.contains(u'\\'));

        QTest::failOnWarning(QRegularExpression(u"Icons: Windows has no picture.*"_s));
        FileIconProvider provider;
        const QImage expected = FileIconProvider::fileIcon(nativeExe, 32);
        const QImage genericExe = load(provider, FileIconProvider::pluginIconUrl({}, u"ext:exe"_s, false), 32);
        const QImage controlPanel
            = load(provider, FileIconProvider::placeIconUrl(u"shell:::{26EE0668-A00A-44D7-9371-BEB064C98683}"_s), 32);
        QVERIFY(!expected.isNull() && !genericExe.isNull() && !controlPanel.isNull());
        QVERIFY(expected != genericExe);
        QVERIFY(expected != controlPanel);

        // iconUrl normalizes separators (and recognizes forward-slash UNC paths as remote).
        QCOMPARE(FileIconProvider::iconUrl(slashExe, false), FileIconProvider::iconUrl(nativeExe, false));
        QCOMPARE(load(provider, FileIconProvider::iconUrl(slashExe, false), 32), expected);
        QVERIFY(FileIconProvider::iconUrl(u"//nas/share/tool.exe"_s, false).startsWith(u"image://fileicon/ext/"_s));

        // Even a raw "file/" URL encoded with forward slashes (e.g. an existing clipboard entry) resolves cleanly.
        const QString rawSlashId = u"file/"_s
            + QString::fromLatin1(slashExe.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
        QCOMPARE(provider.image(rawSlashId, QSize(32, 32)), expected);

        // placeIconUrl with a forward-slash executable or module path (Win顺's own places).
        QCOMPARE(load(provider, FileIconProvider::placeIconUrl(slashExe), 32), expected);
        const QString imageresNative = system32 + u"imageres.dll,-100"_s;
        const QString imageresSlash = QDir::fromNativeSeparators(imageresNative);
        QCOMPARE(load(provider, FileIconProvider::placeIconUrl(imageresSlash), 32),
            load(provider, FileIconProvider::placeIconUrl(imageresNative), 32));

        // largeImage and thumbnail with forward-slash paths.
        const QImage largeExpected = FileIconProvider::largeImage(nativeExe, 48, true);
        QVERIFY(!largeExpected.isNull());
        QCOMPARE(FileIconProvider::largeImage(slashExe, 48, true), largeExpected);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage picture(96, 64, QImage::Format_RGB32);
        picture.fill(QColor(30, 140, 220));
        const QString pngSlash = QDir::fromNativeSeparators(dir.filePath(u"shot.png"_s));
        QVERIFY(pngSlash.contains(u'/'));
        QVERIFY(picture.save(pngSlash, "PNG"));
        const QImage thumbDirect = FileIconProvider::thumbnail(pngSlash, 48, false);
        QVERIFY(!thumbDirect.isNull());
        const QImage thumbByUrl = load(provider, FileIconProvider::thumbnailUrl(pngSlash), 48);
        QVERIFY(!thumbByUrl.isNull());
    }
};

QTEST_MAIN(TestCommandIcons)
#include "tst_commandicons.moc"
