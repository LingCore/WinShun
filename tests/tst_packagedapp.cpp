#include "AppCatalog.h"
#include "FileIndex.h"
#include "IndexService.h"
#include "NameSearch.h"
#include "PackagedApp.h"
#include "Query.h"
#include "SearchEngine.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace ws;
using namespace Qt::StringLiterals;

class PackagedAppTest : public QObject {
    Q_OBJECT

private slots:
    void packagedPrograms() // GitHub #818
    {
        QTemporaryDir dir;
        const QString folder = QDir::toNativeSeparators(dir.path()) + uR"(\WindowsApps\Microsoft.WindowsTerminal_1.0.0.0_x64__8wekyb3d8bbwe)"_s;
        QVERIFY(QDir().mkpath(folder));
        QFile file(folder + u"\\AppxManifest.xml"_s);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"(<Package xmlns="http:\/\/schemas.microsoft.com/appx/manifest/foundation/windows10">
<Identity Name="Microsoft.WindowsTerminal" Version="1.0.0.0" Publisher="CN=Microsoft Corporation, O=Microsoft Corporation, L=Redmond, S=Washington, C=US"/>
<Applications><Application Id="App" Executable="WindowsTerminal.exe"/><Application Id="Tool" Executable="bin/Some.Tool.exe"/>
<Application Id="Page"/></Applications></Package>)");
        file.close();

        const PackageManifest manifest = readPackageManifest(folder);
        QCOMPARE(manifest.applications.size(), 3);
        const QString terminal = u"Microsoft.WindowsTerminal_8wekyb3d8bbwe!App"_s;
        QCOMPARE(packagedProgramName(manifest, terminal), u"WindowsTerminal"_s);
        QVERIFY(packagedProgramName(manifest, u"X!Tool"_s).isEmpty()); // a namespace's name
        QVERIFY(packagedProgramName(manifest, u"X!Page"_s).isEmpty());
        QVERIFY(packagedProgramName(manifest, u"X!Other"_s).isEmpty());

        // The app of the file, whatever version its folder is of.
        QCOMPARE(packagedAppIds(folder + u"\\windowsterminal.exe"_s), QStringList {terminal});
        QCOMPARE(packagedAppIds(folder + u"\\bin\\Some.Tool.exe"_s), QStringList {u"Microsoft.WindowsTerminal_8wekyb3d8bbwe!Tool"_s});
        QVERIFY(packagedAppIds(folder + u"\\OpenConsole.exe"_s).isEmpty()); // no app's program
        QVERIFY(packagedAppIds(folder + u"\\AppxManifest.xml"_s).isEmpty());
        QVERIFY(packagedAppIds(QDir::toNativeSeparators(dir.path()) + uR"(\WindowsApps\wt.exe)"_s).isEmpty());
        QVERIFY(packagedAppIds(uR"(C:\Windows\notepad.exe)"_s).isEmpty());

        // The app is found by its program's name, joined or in words, as a desktop app is.
        AppInfo app;
        app.name = u"Terminal"_s;
        app.id = terminal;
        app.target = folder;
        app.kind = AppKind::Store;
        app.packagedProgram = packagedProgramName(manifest, terminal);
        app.prepare();
        const AppList apps {app};
        for (const QString& text : {u"windowsterminal"_s, u"windows terminal"_s, u"terminal"_s, u"\u7EC8\u7AEF"_s}) {
            const ParsedQuery query = ws::parseQuery(text);
            QCOMPARE(searchApps(apps, query, NameMatcher(query), {}).size(), 1);
        }

        // Above the program's file, which is named just as typed.
        IndexService::Options options;
        options.content.enabled = false;
        IndexService service(dir.filePath(u"index"_s), options);
        {
            const auto index = service.index();
            const auto lock = index->writeLock();
            index->add(index->addRoot("T:"), "WindowsTerminal.exe", 0);
        }
        AppCatalog catalog;
        catalog.setApps(std::make_shared<const AppList>(apps));
        SearchEngine engine(&service, &catalog, nullptr);
        QSignalSpy spy(&engine, &SearchEngine::resultsReady);
        SearchEngine::Request request;
        request.text = u"windowsterminal"_s;
        request.limit = 10;
        engine.submit(std::move(request));
        QVERIFY(!spy.isEmpty() || spy.wait(5000));
        const SearchResults rows = spy.first().at(1).value<SearchResults>();
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows[0].path, app.launchPath());
        QCOMPARE(rows[1].name, u"WindowsTerminal.exe"_s);
    }
};

QTEST_GUILESS_MAIN(PackagedAppTest)
#include "tst_packagedapp.moc"
