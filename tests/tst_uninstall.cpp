// winshun.uninstall tests: include Catalog.cpp before Qt headers (C++/WinRT).
#include "Catalog.cpp"

#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#include <filesystem>
#include <fstream>
#include <string>

using namespace Qt::StringLiterals;
using namespace uninstall;

namespace {

bool writeRegSz(HKEY root, const std::wstring& key, const wchar_t* name, const std::wstring& data)
{
    UniqueKey entry;
    return ::RegCreateKeyExW(root, key.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, entry.out(), nullptr)
        == ERROR_SUCCESS
        && ::RegSetValueExW(entry.get(), name, 0, REG_SZ, reinterpret_cast<const BYTE*>(data.c_str()),
            static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t)))
        == ERROR_SUCCESS;
}

} // namespace

class UninstallPluginTest : public QObject {
    Q_OBJECT

private slots:
    void commandParsingAndClassifiers()
    {
        const auto unquoted = exeCommand(L"C:\\Install Space\\uninstall.exe /S");
        const auto quoted = exeCommand(L"\"C:\\Install Space\\uninstall.exe\" /S");
        QCOMPARE(unquoted, quoted);
        QCOMPARE(QString::fromStdWString(quoted.program), u"C:\\Install Space\\uninstall.exe"_s);
        QCOMPARE(QString::fromStdWString(quoted.arguments), u"/S"_s);
        QVERIFY(exeCommand(L"cmd.exe /c test").program.empty());
        QVERIFY(exeCommand(L"\"C:\\Install Space\\uninstall.exe\"/S").program.empty());
        QVERIFY(exeCommand(L"\\\\server\\share\\uninstall.exe /S").program.empty());

        QVERIFY(productCode(L"{12345678-1234-1234-1234-123456789ABC}"));
        QVERIFY(!productCode(L"{12345678-1234-1234-1234-123456789ABX}"));

        QVERIFY(isRuntimeOrSdk(L"Microsoft Visual C++ 2022 X64 Minimum Runtime - 14.44", L"Microsoft Corporation"));
        QVERIFY(isRuntimeOrSdk(L"Microsoft .NET Runtime - 8.0.10 (x64)", L"Microsoft Corporation"));
        QVERIFY(isRuntimeOrSdk(L"Windows Software Development Kit - Windows 10.0.26100", L"Microsoft Corporation"));
        QVERIFY(!isRuntimeOrSdk(L"Pandoc", L"John MacFarlane"));
        QVERIFY(!isRuntimeOrSdk(L"NVIDIA App 11.0.7.247", L"NVIDIA Corporation"));
        QVERIFY(!isRuntimeOrSdk(L"Visual Studio Community 2026", L"Microsoft Corporation"));

        QVERIFY(protectedPackageName(L"Microsoft.WindowsStore"));
        QVERIFY(protectedPackageName(L"Microsoft.SecHealthUI"));
        QVERIFY(protectedPackageName(L"Microsoft.DesktopAppInstaller"));
        QVERIFY(!protectedPackageName(L"Microsoft.MicrosoftSolitaireCollection"));

        QVERIFY(nameMatchesProduct(L"Roblox Studio", L"Roblox Studio for Alice  "));
        QVERIFY(nameMatchesProduct(L"OneDrive", L"Microsoft OneDrive"));
        QVERIFY(nameMatchesProduct(L"Python 3.12 (64-bit)", L"Python 3.12.10 (64-bit)"));
        QVERIFY(!nameMatchesProduct(L"App", L"Apple"));

        if (const auto wg = wingetCommand(L"winget uninstall --product-code JohnMacFarlane.Pandoc_Microsoft.Winget.Source_8wekyb3d8bbwe");
            !wg.program.empty()) {
            QVERIFY(wg.winget);
            QVERIFY(wg.quiet);
            QVERIFY(containsIgnoreCase(wg.arguments, L"--silent"));
            QVERIFY(containsIgnoreCase(wg.arguments, L"--disable-interactivity"));
        }
    }

    void desktopFixtureLifecycle()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const auto dir = std::filesystem::path(QDir::toNativeSeparators(tempDir.path()).toStdWString());
        const auto sandbox = L"Software\\WinShun-UninstallPluginTest-" + std::to_wstring(::GetCurrentProcessId());
        const auto target = (dir / L"WinShunFixture.exe").wstring();
        const auto uninstaller = (dir / L"fixture-uninstaller.exe").wstring();
        const auto selfExe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();

        struct RegistryGuard {
            std::wstring sandbox;
            ~RegistryGuard()
            {
                ::RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
                ::RegDeleteTreeW(HKEY_CURRENT_USER, sandbox.c_str());
            }
        } guard {sandbox};

        {
            std::ofstream fake(std::filesystem::path(target), std::ios::binary);
            fake << "synthetic application";
        }
        QVERIFY(::CopyFileW(selfExe.c_str(), uninstaller.c_str(), TRUE));

        UniqueKey root;
        DWORD disposition = 0;
        QCOMPARE(::RegCreateKeyExW(HKEY_CURRENT_USER, sandbox.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr,
                     root.out(), &disposition),
            ERROR_SUCCESS);
        QCOMPARE(::RegOverridePredefKey(HKEY_CURRENT_USER, root.get()), ERROR_SUCCESS);

        const auto entryKey = std::wstring(kUninstall) + L"\\WinShunFixture";
        const auto appPath = std::wstring(kAppPaths) + L"WinShunFixture.exe";
        const auto command
            = L"\"" + uninstaller + L"\" --fixture \"" + sandbox + L"\\" + entryKey + L"\" \"" + target + L"\" ";
        QVERIFY(writeRegSz(HKEY_CURRENT_USER, entryKey, L"DisplayName", L"WinShun Fixture"));
        QVERIFY(writeRegSz(HKEY_CURRENT_USER, entryKey, L"DisplayIcon", target));
        QVERIFY(writeRegSz(HKEY_CURRENT_USER, entryKey, L"InstallLocation", dir.wstring()));
        QVERIFY(writeRegSz(HKEY_CURRENT_USER, entryKey, L"QuietUninstallString", command + L"fail"));
        QVERIFY(writeRegSz(HKEY_CURRENT_USER, kRun, L"Fixture", L"\"" + target + L"\" --test"));
        QVERIFY(writeRegSz(HKEY_CURRENT_USER, appPath, nullptr, target));
        QVERIFY(writeRegSz(HKEY_CURRENT_USER, L"Software\\WinShun Fixture", L"ExePath", target));
        QVERIFY(writeRegSz(HKEY_CURRENT_USER, L"Software\\WinShun Fixture", L"Theme", L"dark"));

        const auto findFixture = [&]() -> std::optional<Entry> {
            const auto all = scanAll();
            for (const auto& e : all) {
                if (e.kind == Kind::Desktop && e.key == L"WinShunFixture")
                    return e;
            }
            return std::nullopt;
        };

        const auto first = findFixture();
        QVERIFY(first.has_value());
        const auto failed = run(*first);
        QCOMPARE(failed.outcome, Outcome::Failed);
        QCOMPARE(failed.error, 42ul);
        QVERIFY(!gone(target));

        QVERIFY(writeRegSz(HKEY_CURRENT_USER, entryKey, L"QuietUninstallString", command + L"ok"));
        // Stale command must be rejected with Outcome::Changed
        QCOMPARE(run(*first).outcome, Outcome::Changed);

        const auto updated = findFixture();
        QVERIFY(updated.has_value());
        const auto complete = run(*updated);
        QCOMPARE(complete.outcome, Outcome::Removed);
        QCOMPARE(complete.cleaned, 3);
        QVERIFY(gone(target));

        UniqueKey settings;
        QCOMPARE(::RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\WinShun Fixture", 0, KEY_QUERY_VALUE, settings.out()),
            ERROR_SUCCESS);
        QCOMPARE(QString::fromStdWString(regString(settings.get(), L"Theme")), u"dark"_s);
        QVERIFY(regString(settings.get(), L"ExePath").empty());
    }

    void portableRecycleSafety()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const auto rootDir = std::filesystem::path(QDir::toNativeSeparators(tempDir.path()).toStdWString());
        const auto touch = [](const std::filesystem::path& p) {
            std::filesystem::create_directories(p.parent_path());
            std::ofstream(p, std::ios::binary) << "stub";
        };

        // 1. Exclusive app folder -> wholeFolder = true
        const auto dedicatedDir = rootDir / L"pkg" / L"sample-app";
        const auto dedicatedExe = dedicatedDir / L"sample-app.exe";
        touch(dedicatedExe);
        const auto dedicatedPlan = planPortableRecycle(dedicatedExe.wstring(), L"SamplePortable", {}, {}, {});
        QVERIFY(dedicatedPlan.has_value());
        QVERIFY(dedicatedPlan->wholeFolder);
        QCOMPARE(QString::fromStdWString(dedicatedPlan->primaryPath),
            QString::fromStdWString(absolutePath(dedicatedDir.wstring())));

        // 2. Generic bucket folder -> wholeFolder = false
        const auto bucketExe = rootDir / L"Tools" / L"MyTool.exe";
        touch(bucketExe);
        const auto bucketPlan = planPortableRecycle(bucketExe.wstring(), L"MyTool", {}, {}, {});
        QVERIFY(bucketPlan.has_value());
        QVERIFY(!bucketPlan->wholeFolder);

        // 3. Steam folder with local game data -> never wholeFolder
        const auto steamDir = rootDir / L"pkg" / L"Steam";
        const auto steamExe = steamDir / L"steam.exe";
        touch(steamExe);
        touch(steamDir / L"steamapps" / L"appmanifest_730.acf");
        const auto steamPlan = planPortableRecycle(steamExe.wstring(), L"Steam", {}, {}, {});
        QVERIFY(steamPlan.has_value());
        QVERIFY(!steamPlan->wholeFolder);

        // 4. Protected Windows binaries refused
        wchar_t sysDir[MAX_PATH] {};
        QVERIFY(::GetSystemDirectoryW(sysDir, MAX_PATH) > 0);
        QVERIFY(!planPortableRecycle(std::wstring(sysDir) + L"\\cmd.exe", L"cmd", {}, {}, {}).has_value());
    }

    void liveScanAndSearch()
    {
        const auto entries = scanAll();
        QVERIFY(!entries.empty());

        // Empty query with showRuntimes = false must hide runtime components
        const auto browsed = search(entries, L"", false, 200);
        QVERIFY(!browsed.empty());
        for (const auto& m : browsed)
            QVERIFY2(!m.entry->runtime, qPrintable(QString::fromStdWString(m.entry->name)));

        // Protected apps and WinShun itself must never appear in the uninstall catalog
        for (const auto& e : entries) {
            QVERIFY(!equalsIgnoreCase(e.name, L"Microsoft Store"));
            QVERIFY(!equalsIgnoreCase(e.name, L"Microsoft Edge"));
            QVERIFY(!equalsIgnoreCase(e.name, L"Win顺"));
            QVERIFY(!equalsIgnoreCase(e.name, L"WinShun"));
            QVERIFY(!equalsIgnoreCase(e.key, L"Microsoft.WindowsStore"));
            QVERIFY(!equalsIgnoreCase(e.key, L"Microsoft.SecHealthUI"));
        }

        // Verify forward-enumerated coverage across all 3 categories (WinGet CLI, Store, Portable, Suites, Pinyin)
        const auto hasMatch = [&](const std::wstring& q, const std::wstring& expectSubstr) {
            const auto hits = search(entries, q, false, 20);
            for (const auto& m : hits) {
                if (containsIgnoreCase(m.entry->name, expectSubstr))
                    return true;
            }
            return false;
        };

        bool sawDesktop = false, sawPackage = false, sawPortable = false;
        for (const auto& e : entries) {
            if (e.kind == Kind::Desktop) sawDesktop = true;
            if (e.kind == Kind::Package) sawPackage = true;
            if (e.kind == Kind::Portable) sawPortable = true;
        }
        QVERIFY(sawDesktop);
        QVERIFY(sawPackage);
        qInfo("Catalog totals: total=%zu (desktop=%d package=%d portable=%d)",
            entries.size(), sawDesktop, sawPackage, sawPortable);

        // Check Pandoc (WinGet CLI) if installed on this machine
        if (std::ranges::any_of(entries, [](const Entry& e) { return containsIgnoreCase(e.name, L"Pandoc"); })) {
            QVERIFY(hasMatch(L"pandoc", L"Pandoc"));
            const auto hits = search(entries, L"pandoc", false, 5);
            QVERIFY(!hits.empty());
            QVERIFY(hits.front().entry->command.winget);
            QVERIFY(hits.front().entry->command.quiet);
        }
        // Check Solitaire (Store) if installed
        if (std::ranges::any_of(entries, [](const Entry& e) { return containsIgnoreCase(e.name, L"Solitaire"); }))
            QVERIFY(hasMatch(L"solitaire", L"Solitaire"));
        // Check Office alias via "word" if installed
        if (std::ranges::any_of(entries, [](const Entry& e) { return containsIgnoreCase(e.name, L"Microsoft Office"); }))
            QVERIFY(hasMatch(L"word", L"Office"));
        // Check Pinyin search on Chinese app names (e.g. 计算器 -> jsq / jisuanqi)
        if (std::ranges::any_of(entries, [](const Entry& e) { return containsIgnoreCase(e.name, L"计算器"); }))
            QVERIFY(hasMatch(L"jsq", L"计算器"));
        // Runtime components remain searchable when typed explicitly
        if (std::ranges::any_of(entries, [](const Entry& e) { return e.runtime && containsIgnoreCase(e.name, L"Visual C++"); }))
            QVERIFY(hasMatch(L"visual c++", L"Visual C++"));
    }

    void pluginJsonRpcRoundTrip()
    {
        const QString exe = QStringLiteral(WINSHUN_UNINSTALL_EXE);
        QVERIFY2(QFile::exists(exe), qPrintable(exe));

        QProcess proc;
        proc.start(exe);
        QVERIFY(proc.waitForStarted(5000));

        const auto sendRpc = [&](const QJsonObject& msg) -> QJsonObject {
            QJsonObject full = msg;
            full.insert(u"jsonrpc"_s, u"2.0"_s);
            proc.write(QJsonDocument(full).toJson(QJsonDocument::Compact) + "\n");
            proc.waitForBytesWritten(3000);
            while (proc.waitForReadyRead(10000)) {
                while (proc.canReadLine()) {
                    const QByteArray line = proc.readLine().trimmed();
                    if (line.isEmpty())
                        continue;
                    const QJsonDocument doc = QJsonDocument::fromJson(line);
                    if (doc.isObject() && doc.object().contains(u"id"_s))
                        return doc.object();
                }
            }
            return {};
        };

        const QJsonObject initResp = sendRpc({
            {u"id"_s, 1},
            {u"method"_s, u"initialize"_s},
            {u"params"_s, QJsonObject {{u"locale"_s, u"zh"_s}, {u"theme"_s, u"light"_s},
                              {u"settings"_s, QJsonObject {{u"showRuntimes"_s, false}, {u"maxRows"_s, 20}}}}},
        });
        QCOMPARE(initResp.value(u"result"_s).toObject().value(u"name"_s).toString(), u"winshun.uninstall"_s);

        const QJsonObject queryResp = sendRpc({
            {u"id"_s, 2},
            {u"method"_s, u"query"_s},
            {u"params"_s, QJsonObject {{u"queryId"_s, 1}, {u"command"_s, u"uninstall"_s}, {u"trigger"_s, u"keyword"_s},
                              {u"keyword"_s, u"un"_s}, {u"text"_s, u""_s}}},
        });
        const QJsonArray items = queryResp.value(u"result"_s).toObject().value(u"items"_s).toArray();
        QVERIFY(!items.isEmpty());
        QVERIFY(items.first().toObject().value(u"valid"_s).toBool(true));

        const QJsonObject shutResp = sendRpc({{u"id"_s, 3}, {u"method"_s, u"shutdown"_s}, {u"params"_s, QJsonObject {}}});
        QVERIFY(shutResp.contains(u"result"_s));
        QVERIFY(proc.waitForFinished(5000));
        QCOMPARE(proc.exitCode(), 0);
    }
};

int main(int argc, char** argv)
{
    int wargc = 0;
    if (LPWSTR* wargv = ::CommandLineToArgvW(::GetCommandLineW(), &wargc)) {
        struct ArgvScope {
            LPWSTR* p;
            ~ArgvScope() { ::LocalFree(p); }
        } scope {wargv};
        if (wargc == 5 && std::wstring_view(wargv[1]) == L"--fixture") {
            if (std::wstring_view(wargv[4]) == L"fail")
                return 42;
            if (!::DeleteFileW(wargv[3]))
                return 43;
            return ::RegDeleteKeyW(HKEY_CURRENT_USER, wargv[2]) == ERROR_SUCCESS ? 0 : 44;
        }
    }
    QCoreApplication app(argc, argv);
    UninstallPluginTest tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "tst_uninstall.moc"
