// Tests for winshun.deskbox (src/deskbox-plugin):
//   - Manifest validation through Win顺's real Manifest::parse
//   - Layout persistence (including Chinese folder paths), backup/restore, tab merge
//   - Work-area clamping, grid & sibling snapping
//   - Natural sort, Pinyin/substring filtering, size & time formatting
//   - Dry-run auto-organize, collision numbering, hidden/junction safety, execute & Undo
//   - Theme look resolution (4 styles, light/dark, round/square) & Direct2D software render + hit-testing
//   - hostUi Manager & Quick Note JSON contract
//   - Real WinShunDeskBox.exe JSON-RPC lifecycle (initialize, trayMenu, query, action, shutdown)
//   - Offscreen visual preview (--preview <dir>) PNG generation

#include "BoxRenderer.h"
#include "ConflictCheck.h"
#include "DesktopLayer.h"
#include "Look.h"
#include "ManagerUi.h"
#include "Matcher.h"
#include "Model.h"
#include "Organizer.h"
#include "PhosphorIcons.h"
#include "PopupMenu.h"
#include "SmartBox.h"
#include "TestJunction.h"
#include "WallpaperBlur.h"
#include "Manifest.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>

#include <psapi.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <fstream>

using namespace Qt::StringLiterals;
using namespace deskbox;

namespace {

bool writeBytes(const std::filesystem::path& path, const std::string& content)
{
    std::error_code ec;
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    return static_cast<bool>(out);
}

std::string readLineBlocking(QProcess& proc, int timeoutMs = 5000)
{
    QElapsedTimer timer;
    timer.start();
    while (!proc.canReadLine() && timer.elapsed() < timeoutMs) {
        if (!proc.waitForReadyRead(100)) {
            if (proc.state() == QProcess::NotRunning)
                break;
        }
    }
    return proc.readLine().trimmed().toStdString();
}

QJsonObject rpcCall(QProcess& proc, int id, const QString& method, const QJsonObject& params, QJsonObject* uiUpdate = nullptr)
{
    const QJsonObject req {{u"jsonrpc"_s, u"2.0"_s}, {u"id"_s, id}, {u"method"_s, method}, {u"params"_s, params}};
    const QByteArray wire = QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n';
    proc.write(wire);
    proc.waitForBytesWritten(3000);

    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 5000) {
        const std::string line = readLineBlocking(proc, 1000);
        if (line.empty())
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(line));
        if (!doc.isObject())
            continue;
        const QJsonObject obj = doc.object();
        // JSON-RPC 2.0 responses never carry "method"; skip incoming plugin->host tool requests
        // whose auto-incrementing id can legitimately equal our caller's request id.
        if (!obj.contains(u"method"_s) && obj.contains(u"id"_s) && obj.value(u"id"_s).toInt(-1) == id)
            return obj;
        // If plugin called winshun/tool (e.g. register_hotkeys / recent_files), answer it cleanly.
        if (obj.value(u"method"_s).toString() == u"winshun/tool"_s && obj.contains(u"id"_s)) {
            const QString toolName = obj.value(u"params"_s).toObject().value(u"name"_s).toString();
            if (uiUpdate && toolName == u"ui_update"_s)
                *uiUpdate = obj.value(u"params"_s).toObject().value(u"arguments"_s).toObject();
            QJsonObject result;
            if (toolName == u"register_hotkeys"_s)
                result = QJsonObject {{u"errors"_s, QJsonObject {}}};
            else
                result = QJsonObject {{u"items"_s, QJsonArray {}}};
            const QJsonObject reply {{u"jsonrpc"_s, u"2.0"_s}, {u"id"_s, obj.value(u"id"_s)}, {u"result"_s, result}};
            proc.write(QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n');
            proc.waitForBytesWritten(2000);
        }
    }
    return {};
}

} // namespace

class DeskBoxTest : public QObject {
    Q_OBJECT

private slots:
    void manifestValid()
    {
        QFile f(QString::fromUtf8(WINSHUN_DESKBOX_MANIFEST));
        QVERIFY2(f.open(QIODevice::ReadOnly), "failed to open src/deskbox-plugin/package/plugin.json");
        QString err;
        const auto parsed = ws::plugin::Manifest::parse(f.readAll(), &err);
        QVERIFY2(parsed.has_value(), qPrintable(err));

        const ws::plugin::Manifest& m = *parsed;
        QCOMPARE(m.id, u"winshun.deskbox"_s);
        QCOMPARE(m.name.pick(u"zh"_s), u"桌面盒子"_s);
        QCOMPARE(m.name.pick(u"zh_TW"_s), u"桌面盒子"_s);
        QCOMPARE(m.name.pick(u"en"_s), u"Desktop Boxes"_s);
        QVERIFY(m.settingsWindow);
        QVERIFY(!m.trayMenu.isEmpty());
        QVERIFY(m.aiExpose);
        QVERIFY(!m.commands.isEmpty());
        QCOMPARE(m.commands[0].id, u"desk"_s);
        QVERIFY(m.commands[0].keywords.contains(u"盒子"_s));
        QVERIFY(m.commands[0].keywords.contains(u"desk"_s));
        QVERIFY(m.settings.size() >= 7);
        const auto dblIt = std::ranges::find_if(m.settings, [](const auto& s) { return s.key == u"doubleClickHide"_s; });
        QVERIFY(dblIt != m.settings.end());
        QCOMPARE(dblIt->defaultValue.toBool(), true);
        const auto opIt = std::ranges::find_if(m.settings, [](const auto& s) { return s.key == u"boxOpacity"_s; });
        QVERIFY(opIt != m.settings.end());
        QCOMPARE(opIt->min.value_or(-1.0), 0.0);
        QCOMPARE(opIt->max.value_or(-1.0), 100.0);
        const auto blurIt = std::ranges::find_if(m.settings, [](const auto& s) { return s.key == u"boxBlur"_s; });
        QVERIFY(blurIt != m.settings.end());
        QCOMPARE(blurIt->min.value_or(-1.0), 0.0);
        QCOMPARE(blurIt->max.value_or(-1.0), 100.0);
        const auto expIt = std::ranges::find_if(m.settings, [](const auto& s) { return s.key == u"edgeExpandDelayMs"_s; });
        QVERIFY(expIt != m.settings.end());
        QCOMPARE(expIt->defaultValue.toInt(-1), 0);
        QCOMPARE(expIt->min.value_or(-1.0), 0.0);
        QCOMPARE(expIt->max.value_or(-1.0), 2000.0);
        const auto colIt = std::ranges::find_if(m.settings, [](const auto& s) { return s.key == u"edgeCollapseDelayMs"_s; });
        QVERIFY(colIt != m.settings.end());
        QCOMPARE(colIt->defaultValue.toInt(-1), 350);
        QCOMPARE(colIt->min.value_or(-1.0), 0.0);
        QCOMPARE(colIt->max.value_or(-1.0), 3000.0);
    }

    void smartBoxDayRangeSurvivesReload()
    {
        Tab tab {.id = "reports", .kind = BoxKind::Smart, .smartScope = "files", .smartDays = 0};
        QCOMPARE(tabFromJson(toJson(tab)).smartDays, 0);
        // Old versions omitted smartDays only for unlimited smart tabs.
        QCOMPARE(tabFromJson(winshun::Json::Object {{"kind", "smart"}, {"smartScope", "files"}}).smartDays, 0);
        tab.smartDays = 14;
        QCOMPARE(tabFromJson(toJson(tab)).smartDays, 14);
    }

    void smartBoxSearchWindow()
    {
        using winshun::Json;
        Tab tab {.kind = BoxKind::Smart, .smartQuery = "ext:pdf;docx", .smartScope = "files"};
        constexpr qint64 now = 1'800'000'000;
        const Json answer = Json::Object {{"items", Json::Array {
            Json::Object {{"path", "C:/new.pdf"}, {"modified", now - 7 * 86400}},
            Json::Object {{"path", "C:/old.docx"}, {"modified", now - 7 * 86400 - 1}},
            Json::Object {{"path", "C:/unknown.pdf"}, {"modified", nullptr}},
        }}};
        const auto entries = smartEntries(tab, answer, now);
        QCOMPARE(entries.size(), 1u);
        QCOMPARE(entries.front().name, std::wstring(L"new.pdf"));
        const auto request = smartRequest(tab);
        QCOMPARE(request.arguments["query"].toString(), tab.smartQuery);
        QCOMPARE(request.arguments["sort"].toString(), std::string("modified"));
        tab.smartDays = 0;
        QCOMPARE(smartEntries(tab, answer, now).size(), 3u);
        tab.smartScope = "recent";
        QCOMPARE(smartRequest(tab).arguments["kind"].toString(), std::string("files"));
        tab.smartQuery.clear();
        QCOMPARE(smartRequest(tab).name, "recent_files");
        tab.smartDays = 7;
        QCOMPARE(smartRequest(tab).arguments["days"].toInt(), 7);
    }

    void smartBoxFolderAndTimeZone()
    {
        using winshun::Json;
        const Tab tab {.kind = BoxKind::Smart, .smartQuery = "project", .smartScope = "folders", .smartDays = 0};
        const Json answer = Json::Object {{"items", Json::Array {
            Json::Object {{"path", "C:/project.v2"}, {"type", "folder"}, {"modified", "2026-01-01T08:00:00+08:00"}},
            Json::Object {{"path", "C:/project.v1"}, {"type", "folder"}, {"modified", "2025-12-31T19:00:00-05:00"}},
        }}};
        const auto entries = smartEntries(tab, answer, 1'767'225'600);
        QCOMPARE(entries.size(), 2u);
        QVERIFY(entries[0].isFolder);
        QVERIFY(entries[0].ext.empty());
        QCOMPARE(entries[0].modifiedSec, 1767225600);
        QCOMPARE(entries[1].modifiedSec, entries[0].modifiedSec);
    }

    void layoutPersistenceAndChinesePath()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const std::filesystem::path dataDir = std::filesystem::path(temp.path().toStdWString()) / L"中文配置目录";
        const std::filesystem::path layoutFile = dataDir / L"layout.json";

        LayoutState state = defaultLayout(RectI {0, 0, 1920, 1040}, true);
        QCOMPARE(state.boxes.size(), 4u);
        QVERIFY(!state.hideDesktopIcons);
        QVERIFY(state.boxes.front().tabs.front().folderPath != "%DESKTOP%");
        QVERIFY(!state.onboardingShown);
        state.onboardingShown = true;
        QCOMPARE(state.boxes[0].tabs.size(), 1u); // Apps
        QCOMPARE(state.boxes[1].tabs.size(), 3u); // Docs / Images / Others
        state.privacyMode = true;
        state.boxes[0].accentHex = "#A8402C";
        state.boxes[0].edgeDock = true;
        state.boxes[0].dockEdge = "right";
        state.boxes[1].collapsed = true;

        std::string err;
        QVERIFY2(saveLayoutFile(layoutFile, state, &err), err.c_str());
        const auto loaded = loadLayoutFile(layoutFile, &err);
        QVERIFY2(loaded.has_value(), err.c_str());
        QCOMPARE(*loaded, state);
        auto mixed = toJson(state);
        mixed.set("hideDesktopIcons", true);
        QVERIFY(!layoutFromJson(mixed)->hideDesktopIcons);

        // Legacy layout.json without onboardingShown defaults to true so existing users aren't re-prompted.
        const std::filesystem::path legacyFile = dataDir / L"legacy.json";
        QVERIFY(writeBytes(legacyFile, R"({"version":1,"boxes":[]})"));
        const auto legacy = loadLayoutFile(legacyFile, &err);
        QVERIFY2(legacy.has_value(), err.c_str());
        QVERIFY(legacy->onboardingShown);

        // Verify no mojibake sibling folder was created next to 中文配置目录.
        QCOMPARE(QDir(temp.path()).entryList(QDir::Dirs | QDir::NoDotAndDotDot), QStringList {u"中文配置目录"_s});

        // Layout backup & list.
        const auto backupPath = createLayoutBackup(dataDir, state, &err);
        QVERIFY2(backupPath.has_value(), err.c_str());
        const auto backups = listLayoutBackups(dataDir);
        QCOMPARE(backups.size(), 1u);
        QCOMPARE(backups[0].boxCount, 4);

        // Merge tab from box 0 (single tab) into box 1 -> box 0 is removed cleanly.
        const std::string tabId = state.boxes[0].tabs[0].id;
        QVERIFY(mergeTabIntoBox(state, state.boxes[0].id, tabId, state.boxes[1].id));
        QCOMPARE(state.boxes.size(), 3u);
        QCOMPARE(state.boxes[0].tabs.size(), 4u);

        // Split that tab back out into its own independent box.
        const auto splitId = splitTabToNewBox(state, state.boxes[0].id, tabId, 120, 140);
        QVERIFY(splitId.has_value());
        QCOMPARE(state.boxes.size(), 4u);
        QCOMPARE(state.boxes[0].tabs.size(), 3u);
        QCOMPARE(state.boxes.back().id, *splitId);
        QCOMPARE(state.boxes.back().tabs.size(), 1u);
        QCOMPARE(state.boxes.back().tabs[0].id, tabId);
        // Single-tab box refuses to split further.
        QVERIFY(!splitTabToNewBox(state, *splitId, tabId, 200, 200).has_value());

        // Whole-box merge: multi-tab box into single-tab box preserves all tabs & active tab.
        QVERIFY(!mergeBoxIntoBox(state, *splitId, *splitId));
        QVERIFY(!mergeBoxIntoBox(state, "missing", *splitId));
        const std::string multiId = state.boxes[0].id;
        state.boxes[0].activeTab = 1; // Images
        const std::string expectedActiveId = state.boxes[0].tabs[1].id;
        const std::size_t expectedTabs = state.boxes[0].tabs.size() + state.boxes.back().tabs.size();
        QVERIFY(mergeBoxIntoBox(state, multiId, *splitId));
        QCOMPARE(state.boxes.size(), 3u);
        const auto mergedIt = std::ranges::find(state.boxes, *splitId, &Box::id);
        QVERIFY(mergedIt != state.boxes.end());
        QCOMPARE(mergedIt->tabs.size(), expectedTabs);
        QVERIFY(mergedIt->currentTab() != nullptr);
        QCOMPARE(mergedIt->currentTab()->id, expectedActiveId);
    }

    void backupRetentionOnlyTouchesSnapshots()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto root = std::filesystem::path(temp.path().toStdWString());
        const auto dir = root / L"backups";
        QVERIFY(writeBytes(dir / L"0-other.json", "{}"));
        QVERIFY(writeBytes(dir / L"layout-20000101-010101.json", R"({"other":true})"));
        for (int i = 0; i < 21; ++i)
            QVERIFY(createLayoutBackup(root, LayoutState {}));
        QVERIFY(std::filesystem::exists(dir / L"0-other.json"));
        QVERIFY(std::filesystem::exists(dir / L"layout-20000101-010101.json"));
        const auto backups = listLayoutBackups(root);
        QCOMPARE(backups.size(), 20u);
        const auto spec = buildManagerWindow({}, ManagerState {.activeTab = "backups"}, {}, backups, Lang::En);
        QVERIFY(spec.dump().find("delete_backup") != std::string::npos);
        const auto old = dir / L"layout-20000101-100000.json";
        QVERIFY(saveLayoutFile(old, LayoutState {}));
        std::filesystem::last_write_time(old, backups.front().modified + std::chrono::seconds(2));
        // Copying back a snapshot must not make it appear newer than today's.
        const auto restored = listLayoutBackups(root);
        QCOMPARE(restored.back().path.wstring(), old.wstring());
        const ManagerState confirm {.activeTab = "backups", .panel = "delete_backup", .pendingDeletion = restored.back()};
        const auto card = buildManagerWindow({}, confirm, {}, restored, Lang::En).dump();
        QVERIFY(card.find("recycle_backup") != std::string::npos);
        QVERIFY(card.find("2000-01-01  10:00:00") != std::string::npos);
        QVERIFY(card.find("backups_list") == std::string::npos);
    }

    void nativeDesktopMigrationAndRecovery()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto root = std::filesystem::path(temp.path().toStdWString());
        const auto desk = root / L"sample";
        const auto data = root / L"state";
        const auto file = desk / L"notes.txt";
        const auto loose = desk / L"outside.png";
        const auto storage = desk / L"WinShun Boxes" / L"docs";
        QVERIFY(writeBytes(file, "original"));
        QVERIFY(writeBytes(loose, "outside"));
        QVERIFY(writeBytes(desk / L"folder" / L"nested.txt", "unrelated"));
        auto layout = categorizedDesktopLayout({0, 0, 1920, 1080}, true);
        layout.hideDesktopIcons = true;
        layout.desktopIcons[loose.wstring()] = {-42, 135};
        layout.boxes[1].tabs[0].manualOrders[L""] = {file.wstring()};
        const auto old = layout;
        useNativeDesktop(layout);
        QVERIFY(layout.nativeDesktop && !layout.hideDesktopIcons);
        QCOMPARE(layout.desktopIcons, old.desktopIcons);
        QCOMPARE(layout.boxes[1].tabs[0].manualOrders, old.boxes[1].tabs[0].manualOrders);
        QCOMPARE(layout.boxes[2].tabs.back(), old.boxes[2].tabs.back());
        QCOMPARE(layout.boxes.back(), old.boxes.back());
        QCOMPARE(layout.boxes[1].tabs.front().folderPath, std::string("%DESKTOP%\\WinShun Boxes\\docs"));
        const auto roundTrip = layoutFromJson(toJson(layout));
        QVERIFY(roundTrip && *roundTrip == layout);
        QVERIFY(!layoutFromJson(toJson(old))->nativeDesktop);
        auto plan = planNativeDesktop(layout, desk);
        QCOMPARE(plan.moves.size(), 1u);
        QCOMPARE(plan.moves.front().to, storage / file.filename());
        // Previewing a default category must not leave an empty folder on the desktop.
        QVERIFY(!std::filesystem::exists(storage.parent_path()));
        const auto damaged = root / L"damaged";
        QVERIFY(writeBytes(damaged / L"undo.json", "{"));
        QCOMPARE(executeOrganizePlan(plan, damaged).moved, 0);
        QVERIFY(std::filesystem::exists(file));
        QVERIFY(writeBytes(plan.moves.front().to, "arrived later"));
        QCOMPARE(executeOrganizePlan(plan, data).moved, 0);
        QVERIFY(std::filesystem::exists(file));
        plan = planNativeDesktop(layout, desk);
        QVERIFY(plan.moves.front().renamedForCollision);
        const auto dest = plan.moves.front().to;
        std::filesystem::rename(file, desk / L"old.tmp");
        QVERIFY(writeBytes(file, "different source"));
        QCOMPARE(executeOrganizePlan(plan, data).moved, 0);
        std::filesystem::rename(file, desk / L"new.tmp");
        std::filesystem::rename(desk / L"old.tmp", file);
        QCOMPARE(executeOrganizePlan(plan, data).moved, 1);
        QVERIFY(!std::filesystem::exists(file));
        QVERIFY(std::filesystem::exists(loose));
        std::filesystem::rename(dest, storage / L"kept.txt");
        QVERIFY(writeBytes(dest, "unrelated"));
        QCOMPARE(undoLastOrganize(data).restored, 0);
        QVERIFY(!loadUndoHistory(data).empty());
        std::filesystem::rename(dest, storage / L"unrelated.txt");
        std::filesystem::rename(storage / L"kept.txt", dest);
        QCOMPARE(undoLastOrganize(data).restored, 1);
        QVERIFY(std::filesystem::exists(file));
        QVERIFY(std::filesystem::exists(storage / L"unrelated.txt"));
        QVERIFY(loadUndoHistory(data).empty());
    }

    void categoryStoragePreviewMoveAndUndo_data()
    {
        QTest::addColumn<bool>("besideTest");
        QTest::newRow("system-temp") << false;
        QTest::newRow("build-drive") << true;
    }

    void categoryStoragePreviewMoveAndUndo()
    {
        QFETCH(bool, besideTest);
        QTemporaryDir temp;
        QTemporaryDir target((besideTest ? QCoreApplication::applicationDirPath() : QDir::tempPath()) + u"/storage-XXXXXX"_s);
        QVERIFY(temp.isValid() && target.isValid());
        const auto root = std::filesystem::path(temp.path().toStdWString());
        const auto desk = root / L"Desktop";
        const auto data = root / L"data";
        const auto source = desk / L"notes.txt";
        const auto parent = std::filesystem::path(target.path().toStdWString());
        const auto folder = parent / L"WinShun Boxes" / L"docs";
        const auto dest = folder / source.filename();
        const auto previous = desk / L"WinShun Boxes" / L"docs" / L"old.txt";
        QVERIFY(writeBytes(source, "payload"));
        QVERIFY(writeBytes(previous, "earlier"));
        auto json = toJson(defaultLayout({0, 0, 1280, 720}, true));
        json.set("storageParent", winshun::utf8(parent.wstring()));
        const auto layout = layoutFromJson(json);
        QVERIFY(layout);
        const auto plan = planNativeDesktop(*layout, desk);
        QCOMPARE(plan.moves.size(), 1u);
        QCOMPARE(plan.moves.front().to, dest);
        QVERIFY(!std::filesystem::exists(folder.parent_path()));
        QVERIFY(writeBytes(dest, "occupied"));
        QCOMPARE(executeOrganizePlan(plan, data).moved, 0);
        const auto updated = planNativeDesktop(*layout, desk);
        QCOMPARE(updated.moves.size(), 1u);
        const auto moved = updated.moves.front().to;
        QVERIFY(moved != dest);
        QCOMPARE(executeOrganizePlan(updated, data).moved, 1);
        QVERIFY(std::filesystem::exists(moved) && !std::filesystem::exists(source));
        QVERIFY(writeBytes(source, "occupied"));
        QCOMPARE(undoLastOrganize(data).failed, 1);
        QVERIFY(std::filesystem::exists(moved));
        std::filesystem::rename(source, desk / L"other.txt");
        QCOMPARE(undoLastOrganize(data).restored, 1);
        QVERIFY(std::filesystem::exists(previous) && std::filesystem::exists(dest));
        QVERIFY(!std::filesystem::exists(moved));
        QFile check(QString::fromStdWString(source.wstring()));
        QVERIFY(check.open(QIODevice::ReadOnly));
        QCOMPARE(check.readAll(), QByteArray("payload"));
        check.close();
        // An empty file also has a file ID. A replacement must not be undone.
        const auto empty = desk / L"empty.txt";
        QVERIFY(writeBytes(empty, ""));
        auto again = planNativeDesktop(*layout, desk);
        std::erase_if(again.moves, [&](const PlannedMove& m) { return m.from != empty; });
        QCOMPARE(again.moves.size(), 1u);
        QCOMPARE(executeOrganizePlan(again, data).moved, 1);
        const auto saved = again.moves.front().to;
        std::filesystem::rename(saved, folder / L"parked.txt");
        QVERIFY(writeBytes(saved, "replacement"));
        QCOMPARE(undoLastOrganize(data).failed, 1);
        QVERIFY(!std::filesystem::exists(empty));
        QVERIFY(std::filesystem::exists(saved));
    }

    void storageDoesNotRedirectMappingsOrFollowLinks()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        MadeLinks links;
        const auto root = std::filesystem::path(temp.path().toStdWString());
        const auto desktop = root / L"desktop";
        const auto parent = root / L"files";
        const auto original = desktop / L"book.pdf";
        const auto outside = root / L"outside";
        QVERIFY(writeBytes(original, "pdf"));
        QVERIFY(std::filesystem::create_directory(parent));
        QVERIFY(std::filesystem::create_directory(outside));
        auto layout = defaultLayout({0, 0, 1280, 720}, true);
        const auto chosen = chosenStorageParent(winshun::utf8(parent.wstring()));
        QVERIFY(chosen && !chosen->empty());
        layout.storageParent = *chosen;
        const auto& docs = layout.boxes[1].tabs.front();
        const auto storage = parent / L"WinShun Boxes";
        QCOMPARE(winshun::fsPath(resolveTabPath(docs, *chosen)), storage / L"docs");
        const Tab mapping {.folderPath = winshun::utf8(outside.wstring())};
        QCOMPARE(resolveTabPath(mapping, *chosen), mapping.folderPath);
        QCOMPARE(chosenStorageParent(winshun::utf8(storage.wstring())), chosen);
        const auto plan = planNativeDesktop(layout, desktop);
        QCOMPARE(plan.moves.size(), 1u);
        std::filesystem::rename(parent, root / L"old");
        QVERIFY(planNativeDesktop(layout, desktop).storageUnavailable);
        QVERIFY(!std::filesystem::exists(desktop / L"WinShun Boxes"));
        QVERIFY(makeJunction(links << QString::fromStdWString(parent.wstring()), QString::fromStdWString(outside.wstring())));
        QVERIFY(!chosenStorageParent(*chosen));
        QCOMPARE(executeOrganizePlan(plan, root / L"data").moved, 0);
        QVERIFY(std::filesystem::is_empty(outside));
        QVERIFY(std::filesystem::exists(original));
    }

    void desktopIconLayout()
    {
        using winshun::Json;
        const std::string path = "C:/Users/Public/Desktop/测试.lnk";
        Json saved = toJson(defaultLayout({0, 0, 1200, 800}, true));
        saved.set("desktopIcons", Json::Array {
            Json::Object {{"path", path}, {"x", -300}, {"y", 410}},
            Json::Object {{"path", path}, {"x", -240}, {"y", 420}},
            Json::Object {{"path", ""}},
        });
        auto restored = layoutFromJson(saved);
        QVERIFY(restored);
        const auto icons = toJson(*restored)["desktopIcons"].toArray();
        QCOMPARE(icons.size(), 1u);
        QCOMPARE(icons.front()["path"].toString(), path);
        QCOMPARE(icons.front()["x"].toInt(), -240);
        QCOMPARE(icons.front()["y"].toInt(), 420);
    }

    void desktopIconPlacement()
    {
        const RectI work {-1920, 0, 0, 1040};
        const DesktopView desktop {48, 115, 148, 144};
        const auto metrics = desktopIconMetrics(desktop, 144);
        QCOMPARE(metrics.iconPx, 72);
        QCOMPARE(metrics.width, 115);
        QVERIFY(metrics.height >= 148);
        const auto atEdge = desktopIconRect({-1, 1039}, work, metrics, {});
        QVERIFY(atEdge);
        QCOMPARE(atEdge->right, 0);
        QCOMPARE(atEdge->bottom, 1040);
        QCOMPARE(atEdge->width(), metrics.width);
        const auto near = desktopIconRect({-12, 1010}, work, metrics, {*atEdge});
        QVERIFY(near);
        QVERIFY(near->right <= atEdge->left || near->bottom <= atEdge->top);
        QVERIFY(!desktopIconRect({-40, 200}, work, metrics, {work}));

        const auto group = desktopGroupPositions({-250, 300}, work, metrics, {}, 3);
        QCOMPARE(group.size(), 3u);
        QVERIFY(group[0] != group[1] && group[0] != group[2] && group[1] != group[2]);
        // Removing the first icon does not pull a sibling back into its place.
        const auto second = desktopIconRect(group[1], work, metrics, {});
        QVERIFY(second);
        QCOMPARE(second, desktopIconRect(group[1], work, metrics, {*desktopIconRect(group[0], work, metrics, {})}));
        const RectI oneSlot {0, 0, metrics.width, metrics.height};
        QCOMPARE(desktopGroupPositions({50, 20}, oneSlot, metrics, {}, 200).size(), 1u);
    }

    void desktopIconScaleAndAnchor()
    {
        const RectI work {0, 0, 2560, 1440};
        for (UINT dpi : {96u, 120u, 144u, 168u}) {
            for (int size : {32, 48, 96, 128}) {
                const auto m = desktopIconMetrics({size, 0, 0, 96}, dpi);
                QCOMPARE(m.iconPx, ::MulDiv(size, dpi, 96));
                QVERIFY(m.width >= m.iconPx + 2 * m.padding);
                QVERIFY(m.height >= m.iconPx + 2 * m.linePx + 4 * m.padding);
                const auto r = desktopIconRect({1202, 347}, work, m, {});
                QVERIFY(r);
                QCOMPARE(r->left + r->width() / 2, 1202);
                QCOMPARE(r->top + m.anchorY(), 347);
            }
        }
    }

    void workspaceShrinkKeepsSeparateBoxesAccessible()
    {
        // A 1024x768 guest at 100% switched to 1600x900 at 150%.
        const RectI original {0, 0, 1024, 728};
        const auto layout = defaultLayout(original, true);
        const auto boxes = layout.boxes;
        for (const auto work : {RectI {0, 0, 1067, 560}, RectI {0, 0, 800, 560}, original}) {
            const auto rects = fitBoxRects(boxes, std::vector<RectI>(boxes.size(), work));
            QCOMPARE(rects.size(), 4u);
            for (size_t i = 0; i < rects.size(); ++i) {
                const auto& r = rects[i];
                QVERIFY(r.left >= 0 && r.top >= 0 && r.right <= work.right && r.bottom <= work.bottom);
                QVERIFY(r.width() >= kMinBoxWidth && r.height() >= kMinBoxHeight);
                for (size_t j = 0; j < i; ++j) {
                    const auto& other = rects[j];
                    QVERIFY(r.right <= other.left || r.left >= other.right || r.top >= other.bottom || r.bottom <= other.top);
                }
                if (work == original)
                    QCOMPARE(r, (RectI {boxes[i].x, boxes[i].y, boxes[i].x + boxes[i].width, boxes[i].y + boxes[i].height}));
            }
        }
        auto custom = boxes;
        custom[0].collapsed = true;
        custom[1].x = -500;
        const RectI secondary {-1280, 0, 0, 680};
        const RectI smaller {0, 0, 900, 540};
        const auto fitted = fitBoxRects(custom, {smaller, secondary, smaller, smaller});
        QCOMPARE(fitted[0].height(), kCollapsedHeight);
        QCOMPARE(fitted[1].left, -500);
        QCOMPARE(fitted[1].width(), custom[1].width);
        QCOMPARE(layout.boxes, boxes);
    }

    void rollUpAtBottom()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto work = primaryWorkAreaLogical();
        LayoutState layout {.nativeDesktop = true, .onboardingShown = true};
        auto& box = layout.boxes.emplace_back();
        box.id = "bottom";
        box.x = work.left + 32;
        box.y = work.bottom - kCollapsedHeight;
        box.collapsed = true;
        box.tabs.push_back(Tab {.id = "folder", .title = "Test", .folderPath = temp.path().toStdString()});
        QVERIFY(saveLayoutFile(std::filesystem::path(temp.path().toStdWString()) / L"layout.json", layout));

        QProcess proc;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(u"WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE"_s, u"1"_s);
        proc.setProcessEnvironment(env);
        proc.start(QString::fromUtf8(WINSHUN_DESKBOX_EXE), {});
        QVERIFY(proc.waitForStarted());
        const auto stop = qScopeGuard([&] {
            rpcCall(proc, 2, u"shutdown"_s, {});
            proc.waitForFinished(5000);
        });
        QVERIFY(rpcCall(proc, 1, u"initialize"_s, {
            {u"dataDir"_s, temp.path()}, {u"pluginDir"_s, temp.path()},
        }).contains(u"result"_s));
        const auto findBox = [&]() -> HWND {
            HWND h = nullptr;
            while ((h = ::FindWindowExW(nullptr, h, L"WinShunDeskBoxWindow", nullptr))) {
                DWORD pid = 0;
                ::GetWindowThreadProcessId(h, &pid);
                if (pid == static_cast<DWORD>(proc.processId()) && ::IsWindowVisible(h))
                    return h;
            }
            return nullptr;
        };
        QTRY_VERIFY(findBox());
        HWND hwnd = findBox();
        RECT bar {}, expanded {}, restored {};
        QVERIFY(::GetWindowRect(hwnd, &bar));
        const UINT dpi = dpiForWindow(hwnd);
        const LPARAM arrow = MAKELPARAM(bar.right - bar.left - ::MulDiv(49, dpi, 96), (bar.bottom - bar.top) / 2);
        ::SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, arrow);
        QVERIFY(::GetWindowRect(hwnd, &expanded));
        QCOMPARE(expanded.bottom, bar.bottom);
        QCOMPARE(expanded.bottom - expanded.top, ::MulDiv(box.height, dpi, 96));
        ::SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, arrow);
        QVERIFY(::GetWindowRect(hwnd, &restored));
        QVERIFY(::EqualRect(&bar, &restored));
        ::SendMessageW(hwnd, WM_CHAR, 'a', 0);
        QVERIFY(::GetWindowRect(hwnd, &restored));
        QVERIFY(::EqualRect(&expanded, &restored));
        const LPARAM header = MAKELPARAM(20, (bar.bottom - bar.top) / 2);
        ::SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, header);
        ::SendMessageW(hwnd, WM_LBUTTONUP, 0, header);
        ::SendMessageW(hwnd, WM_LBUTTONDBLCLK, MK_LBUTTON, header);
        QVERIFY(::GetWindowRect(hwnd, &restored));
        QVERIFY(::EqualRect(&bar, &restored));
    }

    void dragTabsAndSnapBoxes()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto dir = std::filesystem::path(temp.path().toStdWString());
        const auto file = dir / L"layout.json";
        const auto work = primaryWorkAreaLogical();
        LayoutState layout {.nativeDesktop = true, .onboardingShown = true};
        for (int i : {0, 1}) {
            auto& box = layout.boxes.emplace_back();
            box.id = std::to_string(i);
            box.x = work.left + 32;
            box.y = work.top + 24 + i * 240;
            box.width = i ? kMinBoxWidth : 420;
            box.height = 180;
            for (const auto* name : {"A", "B", "C", "D", "E"})
                box.tabs.push_back(Tab {.id = box.id + name, .title = name, .kind = BoxKind::Note});
        }
        QVERIFY(saveLayoutFile(file, layout));
        QProcess proc;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(u"WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE"_s, u"1"_s);
        proc.setProcessEnvironment(env);
        proc.start(QString::fromUtf8(WINSHUN_DESKBOX_EXE), {});
        QVERIFY(proc.waitForStarted());
        const auto stop = qScopeGuard([&] {
            rpcCall(proc, 2, u"shutdown"_s, {});
            proc.waitForFinished(5000);
        });
        QVERIFY(rpcCall(proc, 1, u"initialize"_s, {
            {u"dataDir"_s, temp.path()}, {u"pluginDir"_s, temp.path()},
            {u"settings"_s, QJsonObject {{u"boxBlur"_s, 0}}},
        }).contains(u"result"_s));
        const auto windows = [&](const wchar_t* cls) {
            std::vector<HWND> result;
            HWND h = nullptr;
            while ((h = ::FindWindowExW(nullptr, h, cls, nullptr))) {
                DWORD pid = 0;
                ::GetWindowThreadProcessId(h, &pid);
                if (pid == static_cast<DWORD>(proc.processId()) && ::IsWindowVisible(h))
                    result.push_back(h);
            }
            return result;
        };
        const auto rect = [](HWND h) { RECT r {}; ::GetWindowRect(h, &r); return r; };
        constexpr auto cls = L"WinShunDeskBoxWindow";
        QTRY_COMPARE(windows(cls).size(), 2u);
        auto boxes = windows(cls);
        if (rect(boxes[0]).top > rect(boxes[1]).top)
            std::swap(boxes[0], boxes[1]);
        const auto h = boxes.front();
        const auto dpi = dpiForWindow(h);
        const auto pt = [dpi](int x, int y) { return MAKELPARAM(::MulDiv(x, dpi, 96), ::MulDiv(y, dpi, 96)); };
        const auto drag = [&](LPARAM start, LPARAM end, WPARAM keys = 0) {
            ::SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON | keys, start);
            ::SendMessageW(h, WM_MOUSEMOVE, MK_LBUTTON | keys, end);
            ::SendMessageW(h, WM_LBUTTONUP, keys, end);
        };
        drag(pt(24, 19), pt(136, 19)); // A after C, still selected
        const auto order = [&]() -> std::string {
            auto saved = loadLayoutFile(file);
            if (!saved || saved->boxes.size() != 2 || saved->boxes.front().tabs.size() != 5)
                return {};
            const auto& box = saved->boxes.front();
            return box.tabs[0].title + box.tabs[1].title + box.tabs[2].title + box.currentTab()->title;
        };
        QTRY_COMPARE_WITH_TIMEOUT(order(), std::string("BCAA"), 1500);
        drag(pt(123, 19), pt(16, 19));
        QTRY_COMPARE_WITH_TIMEOUT(order(), std::string("ABCA"), 1500);
        ::SendMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, pt(24, 19));
        ::SendMessageW(h, WM_MOUSEMOVE, MK_LBUTTON, pt(136, 19));
        ::SendMessageW(h, WM_KEYDOWN, VK_ESCAPE, 0);
        ::SendMessageW(h, WM_LBUTTONUP, 0, pt(136, 19));
        // Move A beyond the visible pair in a narrow strip.
        const auto narrow = boxes.back();
        ::SendMessageW(narrow, WM_LBUTTONDOWN, MK_LBUTTON, pt(24, 19));
        ::SendMessageW(narrow, WM_MOUSEMOVE, MK_LBUTTON, pt(110, 19));
        QTest::qWait(1450); // three 400 ms edge-scroll ticks
        ::SendMessageW(narrow, WM_LBUTTONUP, 0, pt(110, 19));
        const auto movedToEnd = [&]() {
            const auto saved = loadLayoutFile(file);
            if (!saved || saved->boxes.size() != 2)
                return false;
            const auto& last = saved->boxes.back();
            return last.activeTab == 4 && last.tabs.size() == 5 && last.tabs.back().title == "A";
        };
        QTRY_VERIFY_WITH_TIMEOUT(movedToEnd(), 1500);
        QCOMPARE(order(), std::string("ABCA"));
        const auto lower = rect(boxes.back());
        drag(pt(110, 178), pt(110, 235), MK_SHIFT);
        QCOMPARE(rect(h).bottom, lower.top);
        drag(pt(110, 238), pt(110, 231));
        QCOMPARE(rect(h).bottom, ::MulDiv(layout.boxes[1].y - kSnapGap, dpi, 96));
        drag(pt(64, 3), pt(64, 8), MK_SHIFT);
        QCOMPARE(rect(h).bottom, lower.top);
    }

    void dragRolledHeaderAtFractionalDpi()
    {
        // At 125%, a 48 px header can span 39 logical pixels after rounding both edges.
        const RectI work {0, 0, 1536, 824};
        const RectI dragged {31, ::MulDiv(979, 96, 120), 379, ::MulDiv(1027, 96, 120)};
        QCOMPARE(dragged.height(), 39);
        const auto snapped = snapBoxRect(dragged, work, {}, {.grid = true, .collapsed = true});
        QCOMPARE(snapped.height(), kCollapsedHeight);
        QCOMPARE(snapped.bottom, work.bottom);
    }

    void snappedEdgesStayPutOnRelease()
    {
        // Live drag and release must use the same right and bottom edges.
        const RectI work {0, 0, 1536, 824};
        const RectI guide {0, 0, 254, 158};
        const auto aligned = snapBoxRect({34, 18, 255, 159}, work, {guide});
        QCOMPARE(aligned.right, guide.right);
        QCOMPARE(aligned.bottom, guide.bottom);
        for (UINT dpi : {96u, 120u, 144u, 168u}) {
            const auto px = boxPixelRect(aligned, dpi);
            QCOMPARE(px.right, ::MulDiv(guide.right, dpi, 96));
            QCOMPARE(px.bottom, ::MulDiv(guide.bottom, dpi, 96));
        }
    }

    void geometrySnapAndClamp()
    {
        const RectI work {0, 0, 1920, 1040};
        // Off-screen negative coordinates clamp cleanly into work area, and tiny sizes clamp to min.
        const RectI clamped = clampBoxRect(RectI {-100, -50, -20, -10}, work, false);
        QCOMPARE(clamped.left, 0);
        QCOMPARE(clamped.top, 0);
        QCOMPARE(clamped.width(), kMinBoxWidth);
        QCOMPARE(clamped.height(), kMinBoxHeight);

        // Collapsed height enforced.
        const RectI collapsed = clampBoxRect(RectI {2000, 1200, 2340, 1500}, work, true);
        QCOMPARE(collapsed.height(), kCollapsedHeight);
        QCOMPARE(collapsed.right, 1920);
        QCOMPARE(collapsed.bottom, 1040);

        // Snapping near screen edge (within kSnapEdge) snaps to outer kScreenMargin.
        const RectI nearRight = snapBoxRect(RectI {1920 - 340 - 16, 18, 1920 - 16, 318}, work, {}, {.grid = true});
        QCOMPARE(nearRight.right, 1920 - kScreenMargin);
        QCOMPARE(nearRight.top, kScreenMargin);

        // Snapping near sibling box docks cleanly with compact kSnapGap (6px) and aligned left edge.
        const RectI sibling {1400, 12, 1744, 320};
        bool didSnap = false;
        const RectI below = snapBoxRect(RectI {1404, 330, 1748, 630}, work, {sibling}, {.grid = true}, &didSnap);
        QVERIFY(didSnap);
        QCOMPARE(below.left, 1400);
        QCOMPARE(below.top, 320 + kSnapGap);
        const auto flush = snapBoxRect({1058, 20, 1402, 320}, work, {sibling}, {.gap = 0});
        QCOMPARE(flush.right, sibling.left);
        QCOMPARE(snapResizeRect({1060, 20, 1396, 320}, 2, work, {sibling}, 0).right, sibling.left);
        QCOMPARE(snapResizeRect({1404, 20, 1744, 320}, 1, work, {flush}, 0).left, flush.right);

        // Live resize snapping aligns right edge to sibling right edge, and bottom to sibling top - kSnapGap.
        bool didResizeSnap = false;
        const RectI resized = snapResizeRect(RectI {1400, 326, 1738, 626}, 2, work, {sibling}, kSnapGap, &didResizeSnap);
        QVERIFY(didResizeSnap);
        QCOMPARE(resized.right, 1744);

        const RectI lowerSibling {1400, 640, 1744, 920};
        bool didBottomSnap = false;
        const RectI resizedBottom = snapResizeRect(RectI {1400, 326, 1744, 630}, 4, work, {lowerSibling}, kSnapGap, &didBottomSnap);
        QVERIFY(didBottomSnap);
        QCOMPARE(resizedBottom.bottom, 640 - kSnapGap);

        // Categorized desktop layout & category filter checks.
        const LayoutState cat = categorizedDesktopLayout(work, true);
        QCOMPARE(cat.boxes.size(), 4u);
        QVERIFY(matchesCategoryFilter("apps", false, L"lnk"));
        QVERIFY(!matchesCategoryFilter("apps", false, L"pdf"));
        QVERIFY(matchesCategoryFilter("docs", false, L"pdf"));
        QVERIFY(matchesCategoryFilter("images", false, L"png"));
        QVERIFY(matchesCategoryFilter("folders", true, L""));
        QVERIFY(!matchesCategoryFilter("folders", false, L"txt"));
        QVERIFY(matchesCategoryFilter("others", false, L"zip"));
        QVERIFY(!matchesCategoryFilter("others", false, L"lnk"));

        // Edge auto-dock nearest edge & capsule geometry.
        QCOMPARE(nearestDockEdge(RectI {1580, 300, 1920, 560}, work), std::string("right"));
        QCOMPARE(nearestDockEdge(RectI {10, 300, 350, 560}, work), std::string("left"));
        QCOMPARE(nearestDockEdge(RectI {700, 12, 1040, 272}, work), std::string("top"));

        const RectI rightCap = edgeCapsuleRect(RectI {1580, 300, 1920, 560}, work, "right");
        QCOMPARE(rightCap.right, work.right);
        QVERIFY(rightCap.width() >= 20 && rightCap.width() <= 40);
        QVERIFY(rightCap.height() >= 100);

        const RectI topCap = edgeCapsuleRect(RectI {700, 0, 1040, 260}, work, "top");
        QCOMPARE(topCap.top, work.top);
        QVERIFY(topCap.height() >= 20 && topCap.height() <= 40);
        QVERIFY(topCap.width() >= 100);

        // Multi-monitor layout preservation: secondary monitor box stays on Monitor 2!
        const std::vector<MonitorInfo> dualMonitors = {
            MonitorInfo {.handle = nullptr, .workArea = RectI {0, 0, 2560, 1520}, .fullArea = RectI {0, 0, 2560, 1600}, .dpi = 144, .primary = true},
            MonitorInfo {.handle = nullptr, .workArea = RectI {2560, 0, 4480, 1040}, .fullArea = RectI {2560, 0, 4480, 1080}, .dpi = 96, .primary = false},
        };
        UINT monDpi = 0;
        const RectI mon2Work = workAreaLogicalForBox(dualMonitors, 2700, 120, 340, 280, &monDpi);
        QCOMPARE(monDpi, 96u);
        QCOMPARE(mon2Work.left, 2560);
        QCOMPARE(mon2Work.right, 4480);

        const RectI mon1Work = workAreaLogicalForBox(dualMonitors, 980, 16, 340, 280, &monDpi);
        QCOMPARE(monDpi, 144u);
        QCOMPARE(mon1Work.left, 0);
        QCOMPARE(mon1Work.right, 1707);
    }

    void matcherPinyinAndNaturalSort()
    {
        QVERIFY(compareNatural(L"file2.txt", L"file10.txt") < 0);
        QVERIFY(compareNatural(L"item02", L"item10") < 0);
        QVERIFY(compareNatural(L"Alpha", L"alpha") == 0);

        QVERIFY(matchesQuery(L"2026年度计划报告.pdf", L"bg"));
        QVERIFY(matchesQuery(L"2026年度计划报告.pdf", L"baogao"));
        QVERIFY(matchesQuery(L"2026年度计划报告.pdf", L"jh pdf"));
        QVERIFY(matchesQuery(L"2026年度计划报告.pdf", L"b"));
        QVERIFY(!matchesQuery(L"2026年度计划报告.pdf", L"xyz"));

        const std::vector<FileEntry> raw = {
            {L"note10.txt", L"C:\\note10.txt", L"txt", L"", false, 100, 10},
            {L"项目文件夹", L"C:\\项目文件夹", L"", L"", true, 0, 5},
            {L"note2.txt", L"C:\\note2.txt", L"txt", L"", false, 500, 20},
            {L"季度报告.pdf", L"C:\\季度报告.pdf", L"pdf", L"", false, 2000, 30},
        };
        const auto byName = filterAndSort(raw, L"", SortBy::Name, false);
        QCOMPARE(byName.size(), 4u);
        QCOMPARE(byName[0].name, std::wstring(L"项目文件夹")); // folders first
        QCOMPARE(byName[1].name, std::wstring(L"note2.txt"));
        QCOMPARE(byName[2].name, std::wstring(L"note10.txt"));

        const auto filtered = filterAndSort(raw, L"jdbg", SortBy::Name, false);
        QCOMPARE(filtered.size(), 1u);
        QCOMPARE(filtered[0].name, std::wstring(L"季度报告.pdf"));
        const std::set<std::wstring> placed {raw[0].fullPath};
        const EntryScope scope {"docs", &placed};
        QCOMPARE(countMatches(raw, L"", scope), std::size_t(2));
        QCOMPARE(countMatches(raw, L"note", scope), std::size_t(1));
        QCOMPARE(countMatches(raw, L"jdbg", scope), filtered.size());
        const auto visible = filterAndSort(raw, L"note", SortBy::Name, false, scope);
        QCOMPARE(visible.size(), std::size_t(1));
        QCOMPARE(visible.front(), raw[2]);

        QCOMPARE(formatFileSize(512), std::wstring(L"512 B"));
        QCOMPARE(formatFileSize(1536), std::wstring(L"1.5 KB"));
        QCOMPARE(formatFileSize(2 * 1024 * 1024), std::wstring(L"2.0 MB"));
    }

    void organizerPreviewExecuteAndUndo()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        MadeLinks links; // declared AFTER temp so junctions are removed BEFORE QTemporaryDir cleans up!

        const std::filesystem::path root = std::filesystem::path(temp.path().toStdWString());
        const std::filesystem::path srcDir = root / L"模拟桌面";
        const std::filesystem::path dataDir = root / L"插件数据";
        const std::filesystem::path externalDir = root / L"外部目标";
        std::filesystem::create_directories(srcDir);
        std::filesystem::create_directories(dataDir);
        std::filesystem::create_directories(externalDir);

        QVERIFY(writeBytes(srcDir / L"合同.pdf", "pdf-body"));
        QVERIFY(writeBytes(srcDir / L"设计稿.png", "png-body"));
        QVERIFY(writeBytes(srcDir / L"发票_2026.txt", "invoice"));
        QVERIFY(writeBytes(srcDir / L"notes.unknown", "keep-here"));
        // Pre-existing collision in target folder!
        QVERIFY(writeBytes(srcDir / L"文档" / L"合同.pdf", "existing-pdf"));
        // Hidden file must be skipped.
        const std::filesystem::path hiddenFile = srcDir / L"secret.pdf";
        QVERIFY(writeBytes(hiddenFile, "hidden"));
        ::SetFileAttributesW(hiddenFile.c_str(), FILE_ATTRIBUTE_HIDDEN);
        // Target directory as a junction must be refused!
        const QString junctionTarget = QString::fromStdWString((srcDir / L"链接目录").wstring());
        QVERIFY(makeJunction(links << junctionTarget, QString::fromStdWString(externalDir.wstring())));
        QVERIFY(writeBytes(srcDir / L"archive.zip", "zip-body"));

        QVERIFY(wildcardMatch(L"发票_2026.txt", L"*发票*"));
        QVERIFY(!wildcardMatch(L"notes.txt", L"*发票*"));

        const std::string srcUtf8 = winshun::utf8(srcDir.wstring());
        const std::vector<OrganizeRule> rules = {
            {.id = "r1", .name = "文档", .enabled = true, .sourceFolder = srcUtf8, .targetFolder = "文档", .extensions = {"pdf"}},
            {.id = "r2", .name = "图片", .enabled = true, .sourceFolder = srcUtf8, .targetFolder = "图片", .extensions = {"png"}},
            {.id = "r3", .name = "发票", .enabled = true, .sourceFolder = srcUtf8, .targetFolder = "发票归档", .namePattern = "*发票*"},
            {.id = "r4", .name = "链接拒绝", .enabled = true, .sourceFolder = srcUtf8, .targetFolder = "链接目录", .extensions = {"zip"}},
        };

        const OrganizePlan plan = planOrganize(rules);
        QCOMPARE(plan.moves.size(), 3u); // 合同.pdf, 设计稿.png, 发票_2026.txt (hidden & junction skipped!)
        QVERIFY(plan.skippedSystem >= 1);
        QVERIFY(plan.skippedReparse >= 1);

        // Verify collision auto-numbering for 合同.pdf -> 合同 (2).pdf.
        const auto pdfMove = std::ranges::find_if(plan.moves, [](const PlannedMove& m) { return m.from.filename() == L"合同.pdf"; });
        QVERIFY(pdfMove != plan.moves.end());
        QVERIFY(pdfMove->renamedForCollision);
        QCOMPARE(pdfMove->to.filename().wstring(), std::wstring(L"合同 (2).pdf"));

        // Execute plan (MoveFileExW path in unit test).
        const OrganizeResult execRes = executeOrganizePlan(plan, dataDir, false);
        QCOMPARE(execRes.moved, 3);
        QCOMPARE(execRes.failed, 0);
        QVERIFY(!execRes.batchId.empty());
        QVERIFY(std::filesystem::exists(srcDir / L"文档" / L"合同.pdf")); // original untouched!
        QVERIFY(std::filesystem::exists(srcDir / L"文档" / L"合同 (2).pdf"));
        QVERIFY(std::filesystem::exists(srcDir / L"图片" / L"设计稿.png"));
        QVERIFY(std::filesystem::exists(srcDir / L"发票归档" / L"发票_2026.txt"));
        QVERIFY(std::filesystem::exists(srcDir / L"notes.unknown"));
        QVERIFY(std::filesystem::exists(srcDir / L"archive.zip")); // untouched because target was junction!

        // Undo last batch: every file returns to original path, newly created empty folders removed.
        const UndoResult undoRes = undoLastOrganize(dataDir);
        QCOMPARE(undoRes.restored, 3);
        QCOMPARE(undoRes.failed, 0);
        QCOMPARE(undoRes.removedEmptyDirs, 2); // 图片 & 发票归档 removed; 文档 kept because 合同.pdf was already there!
        QVERIFY(std::filesystem::exists(srcDir / L"合同.pdf"));
        QVERIFY(std::filesystem::exists(srcDir / L"设计稿.png"));
        QVERIFY(std::filesystem::exists(srcDir / L"发票_2026.txt"));
        QVERIFY(std::filesystem::exists(srcDir / L"文档" / L"合同.pdf"));
        QVERIFY(!std::filesystem::exists(srcDir / L"图片"));
        QVERIFY(!std::filesystem::exists(srcDir / L"发票归档"));
        QVERIFY(loadUndoHistory(dataDir).empty());
    }

    void fileSelectionAndManualOrder()
    {
        std::vector<FileEntry> items {
            {L"A", L"C:\\A"}, {L"B", L"C:\\B"}, {L"C", L"C:\\C"}, {L"D", L"C:\\D"}, {L"E", L"C:\\E"},
        };
        FileSelection selection;
        selection.select(items, 1);
        selection.select(items, 3, true);
        QCOMPARE(selection.ordered(items), (FilePaths {L"C:\\B", L"C:\\D"}));
        selection.select(items, 3, true);
        QCOMPARE(selection.ordered(items), (FilePaths {L"C:\\B"}));
        selection.select(items, 1);
        selection.select(items, 3, false, true);
        QCOMPARE(selection.ordered(items), (FilePaths {L"C:\\B", L"C:\\C", L"C:\\D"}));
        selection.select(items, 2, true);
        const auto group = selection.ordered(items);
        QCOMPARE(group, (FilePaths {L"C:\\B", L"C:\\D"}));
        QVERIFY(reorderedPaths(items, group, 5) == (FilePaths {L"C:\\A", L"C:\\C", L"C:\\E", L"C:\\B", L"C:\\D"}));
        QVERIFY(reorderedPaths(items, group, 0) == (FilePaths {L"C:\\B", L"C:\\D", L"C:\\A", L"C:\\C", L"C:\\E"}));
        QVERIFY(reorderedPaths(items, {L"C:\\B"}, 2).empty());
        QVERIFY(reorderedPaths(items, {L"missing"}, 0).empty());
        Tab tab;
        tab.id = "files";
        tab.manualOrders[L""] = reorderedPaths(items, group, 0);
        tab.manualOrders[L"子目录"] = {L"C:\\子目录\\资料.txt"};
        const auto restored = tabFromJson(toJson(tab));
        QCOMPARE(restored.manualOrders, tab.manualOrders);
        items.erase(items.begin() + 1);
        items.push_back(FileEntry {L"0", L"C:\\0"});
        applyManualOrder(items, restored.manualOrders.at(L""));
        selection.reconcile(items);
        QCOMPARE(items.front().name, L"D");
        QCOMPARE(items.back().name, L"0");
        QCOMPARE(selection.ordered(items), (FilePaths {L"C:\\D"}));
        selection.selectAll(items);
        QCOMPARE(selection.ordered(items).size(), items.size());
        selection.reconcile({});
        QVERIFY(selection.paths.empty());
    }

    void reorderInsertion()
    {
        const std::vector<HitZone> grid {
            {HitKind::Item, {5, 40, 85, 120}, 3}, {HitKind::Item, {89, 40, 169, 120}, 4},
            {HitKind::Item, {5, 126, 85, 206}, 5},
        };
        QCOMPARE(BoxRenderer::insertionSlot(grid, {20, 60}, false).slot, 3);
        QCOMPARE(BoxRenderer::insertionSlot(grid, {87, 75}, false).slot, 4);
        QCOMPARE(BoxRenderer::insertionSlot(grid, {175, 145}, false).slot, 6);
        QCOMPARE(BoxRenderer::insertionSlot(grid, {10, 123}, false).slot, 5);
        QVERIFY(BoxRenderer::insertionSlot(grid, {153, 72}, false).rowEnd);
        QVERIFY(!BoxRenderer::insertionSlot(grid, {12, 145}, false).rowEnd);
        auto full = grid;
        full.push_back({HitKind::Item, {89, 126, 169, 206}, 6});
        QCOMPARE(BoxRenderer::insertionSlot(full, {10, 222}, false).slot, 7);
        QCOMPARE(BoxRenderer::insertionSlot(grid, {30, 12}, false).slot, -1);
        QCOMPARE(BoxRenderer::insertionSlot(grid, {10, 185}, true).slot, 6);
        QCOMPARE(BoxRenderer::insertionSlot({}, {10, 185}, true).slot, -1);
    }

    void returnKeepsDropTargets()
    {
        BoxRenderer renderer;
        QVERIFY(renderer.init());
        Surface surface;
        QVERIFY(surface.ensure(330, 345));
        const auto look = lookOf(winshun::Json::Object {}, "dark", "zh", 88);
        for (const auto mode : {ViewMode::Grid, ViewMode::List}) {
            RenderState st;
            st.box.tabs.push_back(Tab {.id = "docs", .title = "文档", .kind = BoxKind::Folder, .viewMode = mode});
            for (int i = 0; i < 20; ++i) {
                auto name = std::to_wstring(i) + L".txt";
                st.visibleItems.push_back({name, name, L"txt"});
            }
            std::vector<HitZone> hits;
            QVERIFY(renderer.render(surface, look, 144, st, hits));
            const auto scroll = st.maxScrollY;
            QVERIFY(scroll > 0);
            st.scrollY = 37;
            QVERIFY(renderer.render(surface, look, 144, st, hits));
            const auto before = hits;
            st.dropActive = st.dropRestore = true;
            for (const int slot : {-1, 1}) {
                st.insertion.slot = slot;
                QVERIFY(renderer.render(surface, look, 144, st, hits));
                QCOMPARE(st.maxScrollY, scroll);
                for (const auto& z : before) {
                    if (z.kind != HitKind::Item)
                        continue;
                    const auto hit = BoxRenderer::hitTest(hits, (z.rect.left + z.rect.right) / 2, (z.rect.top + z.rect.bottom) / 2);
                    QCOMPARE(hit.kind, HitKind::Item);
                    QCOMPARE(hit.index, z.index);
                    QVERIFY(::EqualRect(&hit.rect, &z.rect));
                }
            }
            st.globalPrivacy = true;
            QVERIFY(renderer.render(surface, look, 144, st, hits));
            QVERIFY(std::ranges::none_of(hits, [](const auto& z) { return z.kind == HitKind::Item; }));
        }
    }

    void shellTransferRejectsIncompleteBatch()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto root = std::filesystem::path(QDir::toNativeSeparators(temp.path()).toStdWString());
        const auto box = root / L"box";
        const auto file = root / L"sample.txt";
        QVERIFY(std::filesystem::create_directory(box));
        QVERIFY(writeBytes(file, "fixture"));
        QVERIFY(SUCCEEDED(::OleInitialize(nullptr)));
        const auto cleanup = qScopeGuard([] { ::OleUninitialize(); });
        // A shortcut disappeared after the drag began. Do not move the rest
        // and claim the entire drop succeeded. Clipboard paste uses this too.
        const FilePaths batch {file.wstring(), (root / L"gone.lnk").wstring()};
        QVERIFY(!shellTransferFiles(batch, box.wstring(), false));
        QVERIFY(!shellTransferFiles(batch, box.wstring(), true));
        QVERIFY(!shellTrashFiles(batch));
        QVERIFY(std::filesystem::exists(file));
        QVERIFY(std::filesystem::is_empty(box));
        QVERIFY(shellTransferFiles({file.wstring()}, box.wstring(), true));
        QVERIFY(std::filesystem::exists(box / file.filename()));
        QVERIFY(std::filesystem::exists(file));
    }

    void shellSingleDragImage()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto path = std::filesystem::path(temp.path().toStdWString()) / L"icon.txt";
        QVERIFY(writeBytes(path, "fixture"));
        QVERIFY(SUCCEEDED(::OleInitialize(nullptr)));
        const auto cleanup = qScopeGuard([] { ::OleUninitialize(); });
        Microsoft::WRL::ComPtr<IDataObject> data;
        BoxRenderer renderer;
        QVERIFY(renderer.init());
        RenderState st;
        st.desktopIcon = true;
        st.desktopMetrics = desktopIconMetrics({48, 115, 148, 144}, 144);
        st.visibleItems.push_back({L"icon.txt", path.wstring(), L"txt"});
        st.selection.select(st.visibleItems, 0);
        auto icon = std::make_shared<IconBitmap>();
        icon->width = icon->height = 72;
        icon->pixels.resize(72 * 72 * 4);
        for (int i = 18 * 72; i < 36 * 72; ++i) {
            icon->pixels[i * 4 + 2] = 96;
            icon->pixels[i * 4 + 3] = 128;
        }
        st.iconProvider = [icon](const FileEntry&, int) { return icon; };
        const auto look = lookOf(winshun::Json::Object {}, "dark", "zh", 88);
        Surface item, preview;
        QVERIFY(item.ensure(st.desktopMetrics.width, st.desktopMetrics.height));
        std::vector<HitZone> hits;
        QVERIFY(renderer.render(item, look, 144, st, hits));
        QVERIFY(!hits.empty());
        const auto& hit = hits.front();
        const POINT press {hit.icon.left + 7, hit.icon.top + 22};
        const auto drag = renderer.dragImage(preview, look, st, hit, press);
        QCOMPARE(drag.side, 72);
        QCOMPARE(drag.hotspot.x, 7);
        QCOMPARE(drag.hotspot.y, 22);
        QCOMPARE(drag.pixels.front(), 0u); // transparent corner, no selection rectangle
        QCOMPARE(drag.pixels[22 * 72 + 7], 0x80600000u);
        QVERIFY(SUCCEEDED(createFileDragData({path.wstring()}, data.GetAddressOf(), drag)));
        FORMATETC image {static_cast<CLIPFORMAT>(::RegisterClipboardFormatW(L"DragImageBits")),
            nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        QVERIFY2(data->QueryGetData(&image) == S_OK, "Shell will substitute its large generic file picture");
        FORMATETC drop {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        QCOMPARE(data->QueryGetData(&drop), S_OK);
        const auto caption = renderer.dragImage(preview, look, st, hit, {45, hit.icon.bottom + 3});
        QCOMPARE(caption.hotspot.x, 36);
        QCOMPARE(caption.hotspot.y, 36);
        st.globalPrivacy = true;
        QVERIFY(renderer.dragImage(preview, look, st, hit, press).pixels.empty());

        st.globalPrivacy = st.desktopIcon = false;
        st.box.tabs.push_back(Tab {.id = "test", .title = "Files"});
        QVERIFY(item.ensure(330, 345));
        for (const auto mode : {ViewMode::Grid, ViewMode::List}) {
            st.box.tabs.front().viewMode = mode;
            QVERIFY(renderer.render(item, look, 144, st, hits));
            const auto file = std::ranges::find(hits, HitKind::Item, &HitZone::kind);
            QVERIFY(file != hits.end());
            const auto picture = renderer.dragImage(preview, look, st, *file, {file->icon.left + 5, file->icon.top + 3});
            QCOMPARE(picture.side, mode == ViewMode::Grid ? 51 : 27);
            QCOMPARE(picture.hotspot.x, 5);
            QCOMPARE(picture.hotspot.y, 3);
        }
    }

    void shellMultiFileDrag()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        auto root = std::filesystem::path(temp.path().toStdWString());
        root.make_preferred();
        const FilePaths paths {(root / L"甲" / L"same.txt").wstring(), (root / L"乙" / L"same.txt").wstring()};
        for (const auto& path : paths)
            QVERIFY(writeBytes(path, "only test files"));
        QVERIFY(SUCCEEDED(::OleInitialize(nullptr)));
        const auto cleanup = qScopeGuard([] { ::OleUninitialize(); });
        Microsoft::WRL::ComPtr<IDataObject> data;
        QVERIFY(SUCCEEDED(createFileDragData(paths, data.GetAddressOf())));
        FilePaths received;
        BoxDropTarget target({.onDropFiles = [&](const auto& files, bool, POINT) {
            received = files;
            return true;
        }});
        DWORD effect = DROPEFFECT_COPY;
        target.DragEnter(data.Get(), 0, {}, &effect);
        QCOMPARE(effect, DWORD(DROPEFFECT_COPY));
        target.Drop(data.Get(), 0, {}, &effect);
        QCOMPARE(received, paths);
        data.Reset();
        QVERIFY(FAILED(createFileDragData({paths.front(), (root / L"missing.txt").wstring()}, data.GetAddressOf())));
        QVERIFY(!data);
    }

    void shellDropNegotiation()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto path = std::filesystem::path(temp.path().toStdWString()).make_preferred() / L"测试.txt";
        QVERIFY(writeBytes(path, "test"));
        QVERIFY(SUCCEEDED(::OleInitialize(nullptr)));
        const auto cleanup = qScopeGuard([] { ::OleUninitialize(); });
        Microsoft::WRL::ComPtr<IShellItem> item;
        QVERIFY(SUCCEEDED(::SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))));
        Microsoft::WRL::ComPtr<IDataObject> data;
        QVERIFY(SUCCEEDED(item->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data))));

        bool writable = true;
        bool copy = false;
        std::vector<std::wstring> received;
        BoxDropTarget target({
            .canAccept = [&] { return writable; },
            .onDropFiles = [&](const auto& files, bool copyMode, POINT) {
                received = files;
                copy = copyMode;
                return true;
            },
        });
        // A copy-only source must never be moved, even if Shift is down.
        DWORD effect = DROPEFFECT_COPY;
        target.DragEnter(data.Get(), MK_SHIFT, {}, &effect);
        QCOMPARE(effect, DWORD(DROPEFFECT_COPY));
        target.Drop(data.Get(), MK_SHIFT, {}, &effect);
        QCOMPARE(received.size(), 1u);
        QCOMPARE(received.front(), path.wstring());
        QVERIFY(copy);
        QCOMPARE(effect, DWORD(DROPEFFECT_COPY));

        // Hovering another tab can change the destination before release.
        received.clear();
        effect = DROPEFFECT_MOVE;
        target.DragEnter(data.Get(), 0, {}, &effect);
        writable = false;
        target.DragOver(0, {}, &effect);
        QCOMPARE(effect, DWORD(DROPEFFECT_NONE));
        effect = DROPEFFECT_MOVE;
        target.Drop(data.Get(), 0, {}, &effect);
        QCOMPARE(effect, DWORD(DROPEFFECT_NONE));
        QVERIFY(received.empty());

        effect = DROPEFFECT_MOVE;
        target.DragEnter(data.Get(), 0, {}, &effect);
        QCOMPARE(effect, DWORD(DROPEFFECT_NONE));
        writable = true;
        effect = DROPEFFECT_MOVE;
        target.DragOver(0, {}, &effect);
        QCOMPARE(effect, DWORD(DROPEFFECT_MOVE));
        target.Drop(data.Get(), 0, {}, &effect);
        QCOMPARE(received.size(), 1u);
        QVERIFY(!copy);
        QCOMPARE(effect, DWORD(DROPEFFECT_NONE)); // the receiver owns the move
    }

    void desktopLayerTracksRaisedOwner()
    {
        // Win+D can raise Progman above the bottom of the Z order. Use only
        // hidden test windows, never the actual Explorer desktop.
        const auto popup = [](HWND owner) {
            return ::CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP,
                0, 0, 1, 1, owner, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        };
        HWND desktop = popup(nullptr);
        HWND box = popup(desktop);
        HWND other = popup(desktop);
        HWND worker = popup(nullptr);
        HWND application = popup(nullptr);
        const auto cleanup = qScopeGuard([&] {
            ::DestroyWindow(application);
            ::DestroyWindow(other);
            ::DestroyWindow(box);
            ::DestroyWindow(worker);
            ::DestroyWindow(desktop);
        });
        QVERIFY(desktop && box && other && worker && application);
        constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
        QVERIFY(::SetWindowPos(application, box, 0, 0, 0, 0, flags));
        QVERIFY(::SetWindowPos(desktop, application, 0, 0, 0, 0, flags));
        QCOMPARE(::GetWindow(desktop, GW_HWNDPREV), application);
        positionAboveDesktop(box, desktop);
        positionAboveDesktop(box, desktop);
        QCOMPARE(::GetWindow(desktop, GW_HWNDPREV), box);
        QCOMPARE(::GetWindow(box, GW_HWNDPREV), application);

        // A hidden Peek window can still carry WS_EX_TOPMOST when shown
        // again. Reattaching it must not raise its siblings over the app.
        ::SetWindowLongPtrW(other, GWLP_HWNDPARENT, 0);
        QVERIFY(::SetWindowPos(other, HWND_TOPMOST, 0, 0, 0, 0, flags));
        positionAboveDesktop(other, desktop);
        QVERIFY(!(::GetWindowLongPtrW(other, GWL_EXSTYLE) & WS_EX_TOPMOST));
        QCOMPARE(::GetWindow(desktop, GW_HWNDPREV), other);
        QCOMPARE(::GetWindow(other, GW_HWNDPREV), box);
        QCOMPARE(::GetWindow(box, GW_HWNDPREV), application);
        QVERIFY(!(::GetWindowLongPtrW(box, GWL_EXSTYLE) & WS_EX_TOPMOST));

        // Win10 moves SHELLDLL_DefView to WorkerW on Win+D and back on restore.
        for (HWND host : {worker, desktop}) {
            QVERIFY(::SetWindowPos(host, application, 0, 0, 0, 0, flags));
            positionAboveDesktop(box, host);
            positionAboveDesktop(other, host);
            QCOMPARE(::GetWindow(box, GW_OWNER), host);
            QCOMPARE(::GetWindow(other, GW_OWNER), host);
            QCOMPARE(::GetWindow(host, GW_HWNDPREV), other);
            QCOMPARE(::GetWindow(other, GW_HWNDPREV), box);
            QCOMPARE(::GetWindow(box, GW_HWNDPREV), application);
        }
    }

    void desktopClickAndBoxClickKeepAppsAboveBoxes()
    {
        // Reproduces #894 with offscreen test windows (never touching Explorer):
        // Clicking the desktop activates its host (which keeps itself at bottom)
        // while Win32 tries to raise all owned boxes above open apps. Clicking
        // one box afterward used to drop only that box below the app, sandwiching
        // the app between sibling boxes.
        constexpr UINT kRestoreMsg = WM_APP + 10;
        struct Harness {
            HWND desktop = nullptr;
            bool inWinD = false;
            bool reconciling = false;
            std::vector<HWND> boxes;
            std::vector<HWND> pending;

            void reconcile()
            {
                if (reconciling)
                    return;
                reconciling = true;
                keepBoxesAboveDesktop(boxes, pending, desktop);
                reconciling = false;
            }
        } harness;

        auto deskProc = [](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
            auto* h = reinterpret_cast<Harness*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (msg == WM_NCCREATE) {
                ::SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                    reinterpret_cast<LONG_PTR>(reinterpret_cast<const CREATESTRUCTW*>(lp)->lpCreateParams));
                return TRUE;
            }
            if (h && msg == WM_WINDOWPOSCHANGING) {
                auto& pos = *reinterpret_cast<WINDOWPOS*>(lp);
                // Outside Win+D, Explorer's Progman keeps itself at HWND_BOTTOM on click.
                if (!h->inWinD && !(pos.flags & SWP_NOACTIVATE))
                    pos.hwndInsertAfter = HWND_BOTTOM;
                return 0;
            }
            return ::DefWindowProcW(hwnd, msg, wp, lp);
        };
        auto boxProc = [](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
            auto* h = reinterpret_cast<Harness*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (msg == WM_NCCREATE) {
                ::SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                    reinterpret_cast<LONG_PTR>(reinterpret_cast<const CREATESTRUCTW*>(lp)->lpCreateParams));
                return TRUE;
            }
            if (!h)
                return ::DefWindowProcW(hwnd, msg, wp, lp);
            if (msg == kRestoreMsg) {
                std::erase(h->pending, hwnd);
                if (!h->reconciling) {
                    h->reconciling = true;
                    positionAboveDesktop(hwnd, h->desktop);
                    keepBoxesAboveDesktop(h->boxes, h->pending, h->desktop);
                    h->reconciling = false;
                }
                return 0;
            }
            if (msg == WM_WINDOWPOSCHANGING) {
                auto& pos = *reinterpret_cast<WINDOWPOS*>(lp);
                if (handleBoxWindowPosChanging(hwnd, pos, false, kRestoreMsg))
                    h->pending.push_back(hwnd);
                return 0;
            }
            if (msg == WM_WINDOWPOSCHANGED) {
                const auto& pos = *reinterpret_cast<const WINDOWPOS*>(lp);
                if (!h->reconciling) {
                    h->reconciling = true;
                    handleBoxWindowPosChanged(hwnd, pos, false, h->boxes, h->pending, h->desktop);
                    h->reconciling = false;
                }
            }
            return ::DefWindowProcW(hwnd, msg, wp, lp);
        };

        const HINSTANCE inst = ::GetModuleHandleW(nullptr);
        WNDCLASSW deskWc {};
        deskWc.lpfnWndProc = deskProc;
        deskWc.hInstance = inst;
        deskWc.lpszClassName = L"WinShunTestDesk894";
        ::RegisterClassW(&deskWc);
        WNDCLASSW boxWc {};
        boxWc.lpfnWndProc = boxProc;
        boxWc.hInstance = inst;
        boxWc.lpszClassName = L"WinShunTestBox894";
        ::RegisterClassW(&boxWc);

        auto makeOffscreen = [&](LPCWSTR cls) {
            return ::CreateWindowExW(WS_EX_TOOLWINDOW, cls, L"", WS_POPUP,
                -30000, -30000, 40, 40, nullptr, nullptr, inst, &harness);
        };
        HWND desktop = makeOffscreen(deskWc.lpszClassName);
        HWND boxA = makeOffscreen(boxWc.lpszClassName);
        HWND boxB = makeOffscreen(boxWc.lpszClassName);
        HWND boxC = makeOffscreen(boxWc.lpszClassName);
        HWND app = ::CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP,
            -30000, -30000, 40, 40, nullptr, nullptr, inst, nullptr);
        harness.desktop = desktop;
        harness.boxes = {boxA, boxB, boxC};
        const auto cleanup = qScopeGuard([&] {
            ::DestroyWindow(app);
            ::DestroyWindow(boxC);
            ::DestroyWindow(boxB);
            ::DestroyWindow(boxA);
            ::DestroyWindow(desktop);
            ::UnregisterClassW(boxWc.lpszClassName, inst);
            ::UnregisterClassW(deskWc.lpszClassName, inst);
        });
        QVERIFY(desktop && boxA && boxB && boxC && app);

        auto pump = [] {
            MSG msg {};
            while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                ::TranslateMessage(&msg);
                ::DispatchMessageW(&msg);
            }
        };
        auto zOrderAbove = [](HWND upper, HWND lower) {
            for (HWND cur = ::GetWindow(upper, GW_HWNDNEXT); cur; cur = ::GetWindow(cur, GW_HWNDNEXT)) {
                if (cur == lower)
                    return true;
            }
            return false;
        };

        ::ShowWindow(desktop, SW_SHOWNOACTIVATE);
        ::ShowWindow(app, SW_SHOWNOACTIVATE);
        constexpr UINT placeFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
        QVERIFY(::SetWindowPos(desktop, app, 0, 0, 0, 0, placeFlags));
        harness.reconciling = true;
        for (HWND box : harness.boxes) {
            positionAboveDesktop(box, desktop);
            ::SetWindowPos(box, nullptr, 0, 0, 0, 0,
                SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER);
        }
        harness.reconciling = false;
        ::SetActiveWindow(app);
        pump();

        // Popup/dialog ownership must detach from desktop-owned boxes, but keep detached Peek boxes.
        QCOMPARE(detachedPopupOwner(boxA), HWND(nullptr));
        QCOMPARE(detachedPopupOwner(app), app);

        // 1. Clicking the desktop must NOT lift any box above the application.
        ::SetActiveWindow(desktop);
        pump();
        for (HWND box : harness.boxes) {
            QVERIFY2(zOrderAbove(app, box), "box jumped above app after clicking desktop");
            QVERIFY2(zOrderAbove(box, desktop), "box fell behind desktop");
            QCOMPARE(::GetWindow(box, GW_OWNER), desktop);
        }
        // Relative order of sibling boxes is preserved.
        QVERIFY(zOrderAbove(boxA, boxB));
        QVERIFY(zOrderAbove(boxB, boxC));

        // 2. Clicking one box ("随手记") right after clicking desktop must keep ALL boxes below app.
        ::SetActiveWindow(boxC);
        pump();
        for (HWND box : harness.boxes) {
            QVERIFY2(zOrderAbove(app, box), "box jumped above app after clicking box");
            QVERIFY2(zOrderAbove(box, desktop), "box fell behind desktop after clicking box");
            QCOMPARE(::GetWindow(box, GW_OWNER), desktop);
        }

        // 3. Win+D raises desktop and all boxes above the app together.
        harness.inWinD = true;
        QVERIFY(::SetWindowPos(desktop, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE));
        harness.inWinD = false;
        pump();
        QVERIFY(zOrderAbove(desktop, app));
        for (HWND box : harness.boxes)
            QVERIFY2(zOrderAbove(box, desktop), "box fell behind desktop on Win+D");

        // 4. Clicking a box during Win+D keeps it above the raised desktop without becoming its last active popup.
        ::SetActiveWindow(boxC);
        pump();
        QCOMPARE(::GetLastActivePopup(desktop), desktop);
        for (HWND box : harness.boxes) {
            QVERIFY(zOrderAbove(box, desktop));
            QCOMPARE(::GetWindow(box, GW_OWNER), desktop);
        }

        // 5. Lowering desktop back (even with SWP_NOOWNERZORDER) + foreground reconciliation returns all boxes below app.
        QVERIFY(::SetWindowPos(desktop, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER));
        pump();
        harness.reconcile();
        for (HWND box : harness.boxes) {
            QVERIFY2(zOrderAbove(app, box), "box stayed above app after desktop lowered");
            QVERIFY(zOrderAbove(box, desktop));
        }
    }

    void systemMenuOpenLeavesThePluginJob()
    {
        // Never invoke a real file association in a regression test. An
        // extension can expose just the ANSI spelling of the canonical verb.
        struct Menu final : Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IContextMenu> {
            bool invoked = false;
            HRESULT STDMETHODCALLTYPE QueryContextMenu(HMENU, UINT, UINT, UINT, UINT) override { return E_NOTIMPL; }
            HRESULT STDMETHODCALLTYPE InvokeCommand(CMINVOKECOMMANDINFO*) override
            {
                invoked = true;
                return S_OK;
            }
            HRESULT STDMETHODCALLTYPE GetCommandString(UINT_PTR offset, UINT type, UINT*, LPSTR out, UINT size) override
            {
                if (type == GCS_VERBW && offset == 7) {
                    ::lstrcpynW(reinterpret_cast<wchar_t*>(out), L"Open", size);
                    return S_OK;
                }
                if (type != GCS_VERBA)
                    return E_NOTIMPL;
                ::lstrcpynA(out, offset == 8 ? "open" : offset == 9 ? "openas" : "rename", size);
                return S_OK;
            }
        };
        auto menu = Microsoft::WRL::Make<Menu>();
        DesktopMenu request;
        for (UINT offset : {7u, 8u}) {
            const auto result = request.invoke(menu.Get(), offset, 0);
            QVERIFY(!menu->invoked);
            QCOMPARE(result, DesktopMenu::State::Open);
        }
        QCOMPARE(request.invoke(menu.Get(), 10, 0), DesktopMenu::State::Rename);
        QVERIFY(!menu->invoked);
        QCOMPARE(request.invoke(menu.Get(), 9, 0), DesktopMenu::State::Invoked);
        QVERIFY(menu->invoked);
    }

    void folderMenuDistinguishesExternalOpenFromEnter()
    {
        RenderState state;
        state.box.tabs.push_back(Tab {.kind = BoxKind::Folder});
        const FileEntry folder {.isFolder = true};
        const auto entries = ItemMenu::entries(Lang::Zh, state, folder);
        QCOMPARE(entries.front().id, int(ItemMenu::kOpen));
        QVERIFY(entries.front().shortcut.empty());
        QCOMPARE(entries.front().text, std::wstring(L"在文件管理器中打开"));
        const auto hasEnter = [&](const FileEntry& entry) {
            return ItemMenu::entries(Lang::En, state, entry).front().shortcut == L"Enter";
        };
        QVERIFY(hasEnter(FileEntry {}));
        state.externalFolders = true;
        QVERIFY(hasEnter(folder));
        QCOMPARE(ItemMenu::entries(Lang::Zh, state, folder).front().text, std::wstring(L"在文件管理器中打开"));
        state.externalFolders = false;
        state.desktopIcon = true;
        QVERIFY(hasEnter(folder));
        state.desktopIcon = false;
        state.box.tabs.front().kind = BoxKind::Smart;
        QVERIFY(hasEnter(folder));
    }

    void desktopMenuDismissal()
    {
        DesktopMenu menu;
        QVERIFY(menu.startTracking());
        QVERIFY(!menu.failWhileLoading()); // a slow choice is not a failed load
        menu.cancel();
        QCOMPARE(menu.state.load(), DesktopMenu::State::Canceled);

        DesktopMenu abandoned;
        abandoned.cancel();
        QVERIFY(!abandoned.startTracking());
        QVERIFY(!abandoned.failWhileLoading());
        DesktopMenu timeout;
        QVERIFY(timeout.failWhileLoading());
        QVERIFY(!timeout.startTracking()); // late extensions cannot cover the fallback
        timeout.cancel();
        QCOMPARE(timeout.state.load(), DesktopMenu::State::Unavailable);

        // Real shell failure: a file disappeared between the click and menu construction.
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        HWND owner = ::CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 1, 1,
            nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(owner);
        const auto cleanup = qScopeGuard([&] { ::DestroyWindow(owner); });
        auto missing = openDesktopMenu(owner, {}, QDir::toNativeSeparators(temp.filePath(u"missing.txt"_s)).toStdWString(), false, WM_NULL);
        QTRY_COMPARE_WITH_TIMEOUT(missing->state.load(), DesktopMenu::State::Unavailable, 3000);
    }

    void shellFileCreationAndRename()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const std::filesystem::path dir = std::filesystem::path(temp.path().toStdWString()) / L"测试目录";
        std::filesystem::create_directories(dir);

        // Create unique subfolders (auto-numbered on second call).
        const auto f1 = createUniqueSubfolder(dir.wstring(), true);
        const auto f2 = createUniqueSubfolder(dir.wstring(), true);
        QVERIFY(f1.has_value() && f2.has_value());
        QVERIFY(*f1 != *f2);
        QVERIFY(std::filesystem::is_directory(std::filesystem::path(*f1)));
        QVERIFY(std::filesystem::is_directory(std::filesystem::path(*f2)));

        // Create unique text & Markdown files.
        const auto t1 = createUniqueTextFile(dir.wstring(), false);
        const auto t2 = createUniqueTextFile(dir.wstring(), false);
        QVERIFY(t1.has_value() && t2.has_value());
        QVERIFY(*t1 != *t2);
        QVERIFY(std::filesystem::is_regular_file(std::filesystem::path(*t1)));

        const auto m1 = createUniqueMarkdownFile(dir.wstring(), true);
        const auto m2 = createUniqueMarkdownFile(dir.wstring(), true);
        QVERIFY(m1.has_value() && m2.has_value());
        QVERIFY(*m1 != *m2);
        QVERIFY(std::filesystem::path(*m1).extension() == L".md");
        QVERIFY(std::filesystem::is_regular_file(std::filesystem::path(*m1)));

        // Valid rename works.
        std::wstring err;
        QVERIFY2(renameFileOrFolder(*t1, L"工作笔记.txt", &err), qPrintable(QString::fromStdWString(err)));
        QVERIFY(std::filesystem::exists(dir / L"工作笔记.txt"));
        QVERIFY(!std::filesystem::exists(std::filesystem::path(*t1)));

        // Invalid characters & collision are safely refused without clobbering existing files.
        QVERIFY(!renameFileOrFolder(*t2, L"bad:name?.txt", &err));
        QVERIFY(!err.empty());
        QVERIFY(!renameFileOrFolder(*t2, L"工作笔记.txt", &err));
        QVERIFY(std::filesystem::exists(std::filesystem::path(*t2)));
    }

    void desktopIconHitAndPrivacy()
    {
        BoxRenderer renderer;
        QVERIFY(renderer.init());
        Surface surface;
        RenderState state;
        state.desktopIcon = true;
        state.desktopMetrics = desktopIconMetrics({48, 115, 148, 144}, 144);
        QVERIFY(surface.ensure(state.desktopMetrics.width, state.desktopMetrics.height));
        state.visibleItems.push_back(FileEntry {L"项目报告.pdf", L"C:\\test.pdf", L"pdf"});
        std::vector<HitZone> hits;
        const auto look = lookOf(winshun::Json::Object {}, "dark", "zh", 88);
        int requestedPixels = 0;
        state.iconProvider = [&](const FileEntry&, int size) {
            requestedPixels = size;
            return std::shared_ptr<const IconBitmap> {};
        };
        QVERIFY(renderer.render(surface, look, 144, state, hits));
        QCOMPARE(requestedPixels, 72); // Explorer's 48 at 150%, independent of the compact grid
        QCOMPARE(hits.size(), 1u);
        QCOMPARE(BoxRenderer::hitTest(hits, surface.width / 2, 35).kind, HitKind::Item);
        QCOMPARE(BoxRenderer::hitTest(hits, surface.width / 2, 80).kind, HitKind::Item);
        const auto* pixels = static_cast<const std::uint32_t*>(surface.bits);
        QVERIFY(hits.front().rect.bottom < surface.height);
        QCOMPARE(BoxRenderer::hitTest(hits, surface.width / 2, surface.height - 1).kind, HitKind::None);
        QCOMPARE(pixels[surface.width * surface.height - 1], 0u);
        state.selection.select(state.visibleItems, 0);
        QVERIFY(renderer.render(surface, look, 144, state, hits));
        QVERIFY((pixels[10 * surface.width + 10] >> 24) > 1);
        QVERIFY((pixels[0] >> 24) > 0); // no click-through gaps between the icon and label
        state.visibleItems.front().name = L"Quarterly-Report-2026.pdf";
        QVERIFY(renderer.render(surface, look, 144, state, hits));
        QVERIFY(hits.front().rect.bottom >= state.desktopMetrics.iconPx + 2 * state.desktopMetrics.linePx);
        state.globalPrivacy = true;
        QVERIFY(renderer.render(surface, look, 144, state, hits));
        QVERIFY(hits.empty());
        QVERIFY(std::all_of(pixels, pixels + surface.width * surface.height, [](auto pixel) { return pixel == 0; }));
    }

    void lookAndRendererHitTest()
    {
        const winshun::Json appearance = winshun::Json::Object {
            {"uiStyle", "brand"},
            {"corners", "square"},
            {"nativeLook", winshun::Json::Object {
                {"dark", true},
                {"rounded", false},
                {"background", "#ff1d1d20"},
                {"accent", "#ffe86f51"},
                {"windowEdge", "#ff3c3c42"},
                {"text", "#fff2f2f5"},
            }},
        };
        const Look look = lookOf(appearance, "dark", "zh", 90);
        QVERIFY(look.dark);
        QVERIFY(!look.rounded);
        QCOMPARE(look.cardRadius, 0.f);
        QCOMPARE(look.background, 0xFF1D1D20u);
        QCOMPARE(look.accent, 0xFFE86F51u);

        BoxRenderer renderer;
        QVERIFY(renderer.init());
        QVERIFY2(renderer.phosphorReady(), "PhosphorDeskBox.ttf subset font failed to load");
        Surface surface;
        QVERIFY(surface.ensure(540, 420)); // 360x280 at 150% DPI

        RenderState st;
        st.box.id = "b1";
        st.box.width = 360;
        st.box.height = 280;
        st.box.tabs.push_back(Tab {.id = "t1", .title = "桌面文件", .kind = BoxKind::Folder});
        st.box.tabs.push_back(Tab {.id = "t2", .title = "最近文件", .kind = BoxKind::Smart});
        st.visibleItems = {
            {L"项目文档", L"C:\\项目文档", L"", L"", true, 0, 1798250000},
            {L"报告.pdf", L"C:\\报告.pdf", L"pdf", L"", false, 12345, 1798250100},
        };
        st.nowSec = 1798250400;

        std::vector<HitZone> hits;
        QVERIFY(renderer.render(surface, look, 144, st, hits));
        QVERIFY(!hits.empty());
        QVERIFY(std::ranges::any_of(hits, [](const HitZone& z) { return z.kind == HitKind::Tab && z.index == 0; }));
        QVERIFY(std::ranges::any_of(hits, [](const HitZone& z) { return z.kind == HitKind::Tab && z.index == 1; }));
        QVERIFY(std::ranges::any_of(hits, [](const HitZone& z) { return z.kind == HitKind::CollapseButton; }));
        QVERIFY(std::ranges::any_of(hits, [](const HitZone& z) { return z.kind == HitKind::PrivacyButton; }));
        QVERIFY(std::ranges::any_of(hits, [](const HitZone& z) { return z.kind == HitKind::SearchButton; }));
        QVERIFY(std::ranges::any_of(hits, [](const HitZone& z) { return z.kind == HitKind::Item && z.index == 0; }));
        QVERIFY(std::ranges::any_of(hits, [](const HitZone& z) { return z.kind == HitKind::ResizeBottomRight; }));

        // Regression: all single-click header controls must dispatch on rapid clicks (WM_LBUTTONDBLCLK).
        QVERIFY(BoxRenderer::isSingleClickControl(HitKind::SearchButton));
        QVERIFY(BoxRenderer::isSingleClickControl(HitKind::ViewButton));
        QVERIFY(BoxRenderer::isSingleClickControl(HitKind::PrivacyButton));
        QVERIFY(BoxRenderer::isSingleClickControl(HitKind::CollapseButton));
        QVERIFY(BoxRenderer::isSingleClickControl(HitKind::BackButton));
        QVERIFY(BoxRenderer::isSingleClickControl(HitKind::MenuButton));
        QVERIFY(BoxRenderer::isSingleClickControl(HitKind::FilterClear));
        QVERIFY(BoxRenderer::isSingleClickControl(HitKind::Tab));
        QVERIFY(!BoxRenderer::isSingleClickControl(HitKind::HeaderDrag));
        QVERIFY(!BoxRenderer::isSingleClickControl(HitKind::Item));

        // Verify themed popup menu renders cascading arrows & color swatches cleanly.
        Surface menuSurf;
        const std::vector<MenuEntry> entries = {
            {.id = 1, .text = L"新建", .children = {
                {.id = 11, .text = L"新建文件夹"},
            }},
            MenuEntry::sep(),
            {.id = 2, .text = L"暖红", .checked = true, .swatchArgb = 0xFFC84B31u},
        };
        QVERIFY(renderThemedMenuPreview(menuSurf, look, 144, entries, 0));
        QVERIFY(menuSurf.width >= 180 && menuSurf.height >= 90);
        const auto* mpx = static_cast<const std::uint8_t*>(menuSurf.bits);
        QCOMPARE(mpx[(40 * menuSurf.width + 40) * 4 + 3], std::uint8_t {255}); // solid themed menu surface

        // Regression: button-anchored dropdown menu must NEVER cover the entry button.
        const RECT work {0, 0, 1920, 1040};
        const RECT btnTopRight {1100, 40, 1136, 76};
        const RECT placedBelow = placePopupMenuRect(POINT {1136, 76}, &btnTopRight, 260, 340, work, 144);
        QCOMPARE(placedBelow.right, btnTopRight.right);
        QVERIFY(placedBelow.top > btnTopRight.bottom); // strictly below entry button
        RECT overlap {};
        QVERIFY(!::IntersectRect(&overlap, &placedBelow, &btnTopRight));

        // Near bottom of screen: flips cleanly above the entry button without covering it.
        const RECT btnNearBottom {1100, 920, 1136, 956};
        const RECT placedAbove = placePopupMenuRect(POINT {1136, 956}, &btnNearBottom, 260, 340, work, 144);
        QVERIFY(placedAbove.bottom < btnNearBottom.top);
        QVERIFY(!::IntersectRect(&overlap, &placedAbove, &btnNearBottom));

        // Regression: releasing the opening press on the '...' button (outside the dropdown menu)
        // must NOT immediately dismiss the menu; dragging out after pressing inside DOES dismiss.
        QVERIFY(!shouldDismissOnMouseUpOutside(false));
        QVERIFY(shouldDismissOnMouseUpOutside(true));

        // Wheel scroll target: Grid snaps cleanly to full rows (123px @ 150% DPI), List advances
        // by SPI_GETWHEELSCROLLLINES (3 rows), and direction reversal discards leftover momentum.
        QCOMPARE(computeWheelScrollTarget(0.0, 0.0, 0, false, -120, 123, false, 3, 500), 123.0);
        QCOMPARE(computeWheelScrollTarget(30.0, 123.0, 1, true, -120, 123, false, 3, 500), 246.0);
        // Immediate reversal while animating downward from 30 -> 246 starts from 30, not 246!
        QCOMPARE(computeWheelScrollTarget(30.0, 246.0, 1, true, +120, 123, false, 3, 500), 0.0);
        // List view: 1 notch = 3 rows (3 * 48 = 144).
        QCOMPARE(computeWheelScrollTarget(0.0, 0.0, 0, false, -120, 48, true, 3, 600), 144.0);
        // Precision touchpad small delta moves proportionally without truncation to 0.
        QVERIFY(computeWheelScrollTarget(0.0, 0.0, 0, false, -20, 48, true, 3, 600) > 20.0);

        // Multi-tab search hint pill renders and produces a SwitchMatchTab hit zone.
        RenderState emptySearch = st;
        emptySearch.visibleItems.clear();
        emptySearch.searchActive = true;
        emptySearch.searchCaretVisible = true;
        emptySearch.filterQuery = L"pdf";
        emptySearch.otherTabMatchIndex = 1;
        emptySearch.otherTabMatchCount = 3;
        emptySearch.otherTabMatchTitle = L"最近文件";
        hits.clear();
        QVERIFY(renderer.render(surface, look, 144, emptySearch, hits));
        QVERIFY(std::ranges::any_of(hits, [](const HitZone& z) { return z.kind == HitKind::SwitchMatchTab && z.index == 1; }));
        QVERIFY(emptySearch.searchInputRect.right > emptySearch.searchInputRect.left);

        // Multi-DPI theme-matched Phosphor `.ico` generation + Windows LoadImageW verification.
        QTemporaryDir iconDir;
        QVERIFY(iconDir.isValid());
        const auto darkIcons = ensureDesktopMenuIcons(winshun::fsPath(iconDir.path().toStdString()), true);
        const auto lightIcons = ensureDesktopMenuIcons(winshun::fsPath(iconDir.path().toStdString()), false);
        for (std::size_t i = 0; i < 5; ++i) {
            QVERIFY2(!darkIcons[i].empty(), "dark menu icon path empty");
            QVERIFY2(!lightIcons[i].empty(), "light menu icon path empty");
            QVERIFY(std::filesystem::is_regular_file(darkIcons[i]));
            QVERIFY(std::filesystem::is_regular_file(lightIcons[i]));
            HICON h16 = static_cast<HICON>(::LoadImageW(nullptr, darkIcons[i].c_str(), IMAGE_ICON, 16, 16, LR_LOADFROMFILE));
            HICON h24 = static_cast<HICON>(::LoadImageW(nullptr, darkIcons[i].c_str(), IMAGE_ICON, 24, 24, LR_LOADFROMFILE));
            QVERIFY2(h16 != nullptr, "Windows LoadImageW failed to decode 16px Phosphor ICO");
            QVERIFY2(h24 != nullptr, "Windows LoadImageW failed to decode 24px Phosphor ICO");
            ::DestroyIcon(h16);
            ::DestroyIcon(h24);
        }

        // HKCU desktop context menu registration (with per-verb Phosphor icons) & zero-residue cleanup.
        constexpr wchar_t kTestRegKey[] = L"Software\\WinShunDeskBoxTest_MenuVerify";
        QVERIFY(applyDesktopContextMenu(true, L"C:\\Test\\WinShunDeskBox.exe", L"C:\\Test\\WinShun.exe,0", true, darkIcons, kTestRegKey));
        HKEY hCheck = nullptr;
        QCOMPARE(::RegOpenKeyExW(HKEY_CURRENT_USER, (std::wstring(kTestRegKey) + L"\\shell\\001\\command").c_str(), 0, KEY_READ, &hCheck), ERROR_SUCCESS);
        if (hCheck) ::RegCloseKey(hCheck);
        wchar_t regIconBuf[512] {};
        DWORD regIconBytes = sizeof(regIconBuf);
        QCOMPARE(::RegGetValueW(HKEY_CURRENT_USER, (std::wstring(kTestRegKey) + L"\\shell\\001").c_str(),
                     L"Icon", RRF_RT_REG_SZ, nullptr, regIconBuf, &regIconBytes), ERROR_SUCCESS);
        QCOMPARE(std::wstring(regIconBuf), darkIcons[0]);
        QVERIFY(applyDesktopContextMenu(false, {}, {}, true, {}, kTestRegKey));
        QCOMPARE(::RegOpenKeyExW(HKEY_CURRENT_USER, kTestRegKey, 0, KEY_READ, &hCheck), ERROR_FILE_NOT_FOUND);

        // Bundled Win顺 UI font (Alibaba PuHuiTi 3.0) loads into DirectWrite & normalizes Qt's family name.
        Microsoft::WRL::ComPtr<IDWriteFactory> dw;
        QVERIFY(SUCCEEDED(::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dw.GetAddressOf()))));
        UiFontCollection& uiFonts = sharedUiFonts(dw.Get());
        QVERIFY2(uiFonts.collection() != nullptr, "AlibabaPuHuiTi-3-55-Regular.ttf failed to load into DirectWrite");
        QCOMPARE(uiFonts.resolveFamily(L"Alibaba PuHuiTi 3.0 55 Regular"), uiFonts.bundledFamily());
        QCOMPARE(uiFonts.resolveFamily(L"阿里巴巴普惠体 3.0"), uiFonts.bundledFamily());

        // Verify pixels were actually painted (non-zero alpha in card body).
        const auto* px = static_cast<const std::uint8_t*>(surface.bits);
        QVERIFY(px[(200 * surface.width + 200) * 4 + 3] > 150);

        // Verify edge capsule & tabDropTarget render cleanly without crash.
        st.capsuleMode = true;
        st.box.edgeDock = true;
        st.box.dockEdge = "right";
        Surface capSurf;
        QVERIFY(capSurf.ensure(42, 240));
        hits.clear();
        QVERIFY(renderer.render(capSurf, look, 144, st, hits));
        const auto* cpx = static_cast<const std::uint8_t*>(capSurf.bits);
        QVERIFY(cpx[(120 * capSurf.width + 21) * 4 + 3] > 150);

        st.capsuleMode = false;
        st.tabDropTarget = true;
        QVERIFY(renderer.render(surface, look, 144, st, hits));

        // Crowded narrow box (220dp) with 5 merged tabs: active last tab stays visible + TabOverflow button appears without overlap.
        {
            RenderState crowded = st;
            crowded.tabDropTarget = false;
            crowded.box.width = kMinBoxWidth;
            crowded.box.height = 200;
            crowded.box.activeTab = 4;
            crowded.box.tabs = {
                {.id = "ct1", .title = "常用软件", .kind = BoxKind::Folder},
                {.id = "ct2", .title = "文档资料", .kind = BoxKind::Folder},
                {.id = "ct3", .title = "图片素材", .kind = BoxKind::Folder},
                {.id = "ct4", .title = "下载", .kind = BoxKind::Folder},
                {.id = "ct5", .title = "项目目录", .kind = BoxKind::Folder},
            };
            Surface narrowSurf;
            QVERIFY(narrowSurf.ensure(static_cast<int>(kMinBoxWidth * 1.5), static_cast<int>(200 * 1.5)));
            std::vector<HitZone> narrowHits;
            QVERIFY(renderer.render(narrowSurf, look, 144, crowded, narrowHits));
            const auto activeTabHit = std::ranges::find_if(narrowHits, [](const HitZone& z) { return z.kind == HitKind::Tab && z.index == 4; });
            const auto overflowHit = std::ranges::find_if(narrowHits, [](const HitZone& z) { return z.kind == HitKind::TabOverflow; });
            const auto privHit = std::ranges::find_if(narrowHits, [](const HitZone& z) { return z.kind == HitKind::PrivacyButton; });
            QVERIFY2(activeTabHit != narrowHits.end(), "active tab must stay visible when tabs overflow");
            QVERIFY2(overflowHit != narrowHits.end(), "TabOverflow button must appear on crowded narrow header");
            QVERIFY(privHit != narrowHits.end());
            QVERIFY(activeTabHit->rect.right <= overflowHit->rect.left);
            QVERIFY(overflowHit->rect.right <= privHit->rect.left);
            QVERIFY(BoxRenderer::isSingleClickControl(HitKind::TabOverflow));
            crowded.box.tabs.back().title = "Quarterly planning and project review documents";
            QVERIFY(renderer.render(narrowSurf, look, 144, crowded, narrowHits));
            const auto clipped = std::ranges::find_if(narrowHits, [](const HitZone& z) {
                return z.kind == HitKind::Tab && z.index == 4 && z.truncated;
            });
            QVERIFY(clipped != narrowHits.end());
            const auto first = std::ranges::find(narrowHits, HitKind::Tab, &HitZone::kind);
            QVERIFY(!first->truncated);
            const auto left = BoxRenderer::tabDrop(narrowHits, {first->rect.left, first->rect.top}, 5);
            QCOMPARE(left.slot, first->index);
            QCOMPARE(left.scroll, -1);
            QCOMPARE(BoxRenderer::tabDrop(narrowHits, {first->rect.left, 120}, 5).slot, -1);
            crowded.dragFirstTab = 0;
            QVERIFY(renderer.render(narrowSurf, look, 144, crowded, narrowHits));
            const auto more = std::ranges::find(narrowHits, HitKind::TabOverflow, &HitZone::kind);
            QVERIFY(more != narrowHits.end());
            const auto right = BoxRenderer::tabDrop(narrowHits, {more->rect.left, more->rect.top}, 5);
            QCOMPARE(right.scroll, 1);
            QCOMPARE(right.slot, 2);
            crowded.dragFirstTab = -1;

            // Merge source pill + collapsed tab drop target render cleanly without crash.
            crowded.mergeTargetTitle = L"文档资料";
            QVERIFY(renderer.render(narrowSurf, look, 144, crowded, narrowHits));
            crowded.mergeTargetTitle.clear();
            crowded.box.collapsed = true;
            crowded.tabDropTarget = true;
            Surface colSurf;
            QVERIFY(colSurf.ensure(static_cast<int>(kMinBoxWidth * 1.5), static_cast<int>(kCollapsedHeight * 1.5)));
            QVERIFY(renderer.render(colSurf, look, 144, crowded, narrowHits));
        }

        // Verify WallpaperBlur 3-pass box blur & coordinate mapping & frosted rendering at 0% opacity.
        auto backdrop = std::make_shared<BlurredBackdrop>();
        backdrop->id = 42;
        backdrop->monitorRect = RECT {0, 0, 1920, 1080};
        backdrop->width = 64;
        backdrop->height = 36;
        backdrop->blurStrength = 60;
        backdrop->pixels.assign(64u * 36u * 4u, 0u);
        for (int y = 0; y < 36; ++y) {
            for (int x = 0; x < 64; ++x) {
                const std::size_t idx = (static_cast<std::size_t>(y) * 64 + x) * 4u;
                const std::uint8_t v = x < 32 ? 20u : 240u;
                backdrop->pixels[idx + 0] = v;
                backdrop->pixels[idx + 1] = v;
                backdrop->pixels[idx + 2] = v;
                backdrop->pixels[idx + 3] = 255u;
            }
        }
        blurBgra32(backdrop->pixels.data(), 64, 36, 4);
        // Sharp step at x=32 must now be smoothly transitioned & stay opaque (alpha=255).
        const std::uint8_t midVal = backdrop->pixels[(18u * 64u + 32u) * 4u];
        QVERIFY(midVal > 80 && midVal < 190);
        QCOMPARE(backdrop->pixels[(18u * 64u + 32u) * 4u + 3], std::uint8_t {255});

        float sl = 0, stY = 0, sr = 0, sb = 0;
        mapScreenRectToBackdrop(*backdrop, RECT {960, 270, 1440, 540}, sl, stY, sr, sb);
        QVERIFY(std::abs(sl - 32.f) < 0.5f && std::abs(stY - 9.f) < 0.5f);
        QVERIFY(std::abs(sr - 48.f) < 0.5f && std::abs(sb - 18.f) < 0.5f);

        Look pureGlass = look;
        pureGlass.boxOpacityPct = 0;
        pureGlass.boxBlurPct = 60;
        st.tabDropTarget = false;
        st.backdrop = backdrop;
        st.windowScreenRect = RECT {960, 270, 1440, 540};
        QVERIFY(renderer.render(surface, pureGlass, 144, st, hits));
        const auto* gpx = static_cast<const std::uint8_t*>(surface.bits);
        QCOMPARE(gpx[(200 * surface.width + 200) * 4 + 3], std::uint8_t {255});
    }

    void managerUiJsonContract()
    {
        const LayoutState layout = defaultLayout(RectI {0, 0, 1920, 1040}, true);
        ManagerState ui;
        const auto win = buildManagerWindow(layout, ui, {}, {}, Lang::Zh);
        QCOMPARE(win["id"].toString(), std::string("main"));
        // Manager window stays scrollable from open so small screens and inline
        // forms (like Add Organize Rule) always scroll even on older WinShun hosts.
        QCOMPARE(win["scrollable"].toBool(), true);
        QVERIFY(win["body"].isArray());
        QVERIFY(!win["body"].toArray().empty());

        // Regression: tabs MUST set fill=true and every tab's body MUST be an array
        // containing a fill=true node so PluginUiWindow's fixedContent never vertically
        // centers tabs (which caused the tab bar to jump up/down on tab switch).
        const auto& tabsNode = win["body"].toArray()[0];
        QCOMPARE(tabsNode["type"].toString(), std::string("tabs"));
        QCOMPARE(tabsNode["fill"].toBool(), true);
        QCOMPARE(tabsNode["tabs"].toArray().size(), 3u);
        for (const auto& tabObj : tabsNode["tabs"].toArray()) {
            QVERIFY(tabObj["body"].isArray());
            const auto& nodes = tabObj["body"].toArray();
            QVERIFY(!nodes.empty());
            const bool hasFill = std::ranges::any_of(nodes, [](const winshun::Json& n) { return n["fill"].toBool(); });
            QVERIFY2(hasFill, "Every tab body must contain a fill=true child to pin PageTabs to the top");
        }

        // Empty layout & empty backups still keep a fill=true spacer in every tab.
        LayoutState emptyLayout;
        const auto emptyWin = buildManagerWindow(emptyLayout, ui, {}, {}, Lang::Zh);
        for (const auto& tabObj : emptyWin["body"].toArray()[0]["tabs"].toArray()) {
            const auto& nodes = tabObj["body"].toArray();
            QVERIFY(std::ranges::any_of(nodes, [](const winshun::Json& n) { return n["fill"].toBool(); }));
        }

        // Manager includes live opacity & frosted blur sliders in the Display & Backups tab.
        QCOMPARE(win["values"]["box_opacity"].toInt(-1), 72);
        QCOMPARE(win["values"]["box_blur"].toInt(-1), 60);
        QCOMPARE(win["values"]["edge_expand_delay"].toInt(-1), 0);
        QCOMPARE(win["values"]["edge_collapse_delay"].toInt(-1), 350);
        QVERIFY(win["values"]["external_folders"].isBool());
        QVERIFY(!win["values"]["external_folders"].toBool());

        // Form panels keep scrollable=true and preserve drafts on validation errors.
        ui.panel = "add_smart";
        const auto formWin = buildManagerWindow(layout, ui, {}, {}, Lang::Zh);
        QCOMPARE(formWin["scrollable"].toBool(), true);

        ui.activeTab = "organize";
        ui.panel = "add_rule";
        ui.ruleDraft = RuleDraft {.name = "发票", .source = "D:\\Desktop", .target = "发票归档", .exts = "pdf", .pattern = "*发票*"};
        const auto ruleWin = buildManagerWindow(layout, ui, {}, {}, Lang::Zh);
        QCOMPARE(ruleWin["scrollable"].toBool(), true);
        QCOMPARE(ruleWin["values"]["rule_name"].toString(), std::string("发票"));
        QCOMPARE(ruleWin["values"]["rule_source"].toString(), std::string("D:\\Desktop"));
        QCOMPARE(ruleWin["values"]["rule_target"].toString(), std::string("发票归档"));
        QCOMPARE(ruleWin["values"]["rule_exts"].toString(), std::string("pdf"));
        QCOMPARE(ruleWin["values"]["rule_pattern"].toString(), std::string("*发票*"));
        ui.ruleDraft.reset();
        ui.panel = "none";

        ui.activeTab = "backups";
        const auto backupsWin = buildManagerWindow(layout, ui, {}, {}, Lang::En);
        QVERIFY(backupsWin["scrollable"].toBool());
        QVERIFY(backupsWin.dump().find("use_native_desktop") == std::string::npos);
        const auto migration = buildManagerWindow(categorizedDesktopLayout({0, 0, 1920, 1080}, false), ui, {}, {}, Lang::En);
        QVERIFY(migration["scrollable"].toBool());
        QVERIFY(migration.dump().find("use_native_desktop") != std::string::npos);

        ui.editingNoteTitle = "随手记";
        ui.editingNoteText = "# Hello";
        const auto noteWin = buildNoteEditorWindow(ui, Lang::En);
        QCOMPARE(noteWin["id"].toString(), std::string("note"));
        QCOMPARE(noteWin["values"]["note_content"].toString(), std::string("# Hello"));

        ui.renameKind = "file";
        ui.renameInitial = "report.pdf";
        const auto renWin = buildRenameWindow(ui, Lang::Zh);
        QCOMPARE(renWin["id"].toString(), std::string("rename"));
        QCOMPARE(renWin["values"]["rename_value"].toString(), std::string("report.pdf"));
        QVERIFY(std::ranges::any_of(renWin["body"].toArray(), [](const winshun::Json& n) { return n["fill"].toBool(); }));
    }

    void conflictDetectionAndWelcomeUi()
    {
        // Known third-party desktop organizers match case-insensitively; unrelated apps do not.
        QVERIFY(!matchOrganizerProcessName(L"Coodesker.exe", true).empty());
        QVERIFY(!matchOrganizerProcessName(L"coodesker64.exe", false).empty());
        QVERIFY(!matchOrganizerProcessName(L"Fences.exe", true).empty());
        QVERIFY(!matchOrganizerProcessName(L"DesktopMgr64.exe", true).empty());
        QVERIFY(!matchOrganizerProcessName(L"PecoFence.exe", false).empty());
        QVERIFY(!matchOrganizerProcessName(L"DeskBox.exe", true).empty());
        QVERIFY(matchOrganizerProcessName(L"explorer.exe", true).empty());
        QVERIFY(matchOrganizerProcessName(L"WinShun.exe", true).empty());
        QVERIFY(matchOrganizerProcessName(L"wallpaper64.exe", true).empty());

        // WinShun.ini FolderMenu double-click conflict parser.
        QVERIFY(!parseWinShunFolderMenuConflict("[General]\nFolderMenu=off\nFolderMenuDesktop=true\nFolderMenuDouble=true\n"));
        QVERIFY(!parseWinShunFolderMenuConflict("[General]\nFolderMenu=on\nFolderMenuDesktop=true\nFolderMenuDouble=false\n"));
        QVERIFY(!parseWinShunFolderMenuConflict("[General]\nFolderMenu=on\nFolderMenuDesktop=false\nFolderMenuDouble=true\n"));
        QVERIFY(parseWinShunFolderMenuConflict("[General]\nFolderMenu=on\nFolderMenuDesktop=true\nFolderMenuDouble=true\n"));
        QVERIFY(parseWinShunFolderMenuConflict("[General]\nFolderMenu=desktop\nFolderMenuDesktop=true\nFolderMenuDouble=true\n"));

        // Welcome window JSON: clean state vs third-party conflict vs gesture conflict.
        const ConflictReport clean;
        const auto cleanWin = buildWelcomeWindow(clean, true, Lang::Zh);
        QCOMPARE(cleanWin["id"].toString(), std::string("welcome"));
        QCOMPARE(cleanWin["body"].toArray()[0]["tone"].toString(), std::string("ok"));

        ConflictReport thirdParty;
        thirdParty.thirdPartyApps = {"酷呆桌面 (Coodesker)"};
        const auto warnWin = buildWelcomeWindow(thirdParty, true, Lang::Zh);
        QCOMPARE(warnWin["body"].toArray()[0]["tone"].toString(), std::string("warn"));
        QCOMPARE(warnWin["body"].toArray()[0]["action"]["id"].toString(), std::string("welcome_takeover"));

        // Manager window also surfaces the conflict banner at the top when present.
        const LayoutState layout = defaultLayout(RectI {0, 0, 1920, 1040}, true);
        ManagerState ui;
        const auto mgrWithConflict = buildManagerWindow(layout, ui, {}, {}, Lang::Zh, thirdParty);
        QCOMPARE(mgrWithConflict["body"].toArray()[0]["type"].toString(), std::string("banner"));
        QCOMPARE(mgrWithConflict["body"].toArray()[0]["tone"].toString(), std::string("warn"));
        QCOMPARE(mgrWithConflict["body"].toArray()[0]["action"]["id"].toString(), std::string("recheck_conflicts"));
        ui.noticeText = "Storage changed. Existing files stayed in place.";
        QVERIFY(buildManagerWindow(layout, ui, {}, {}, Lang::En, thirdParty)["scrollable"].toBool());
    }

    void processPipeLifecycleAndPreview()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString dataDir = temp.path() + u"/数据目录"_s;
        const QString previewDir = temp.path() + u"/previews"_s;

        // 1. Test --preview offscreen PNG generation across all themes/DPIs/narrow/privacy states.
        {
            QProcess previewProc;
            previewProc.start(QString::fromUtf8(WINSHUN_DESKBOX_EXE), {u"--preview"_s, previewDir});
            QVERIFY2(previewProc.waitForFinished(15000), "WinShunDeskBox --preview timed out");
            QCOMPARE(previewProc.exitCode(), 0);

            const QStringList expected = {
                u"fluent-light-zh-grid.png"_s,
                u"fluent-dark-zh-list-150.png"_s,
                u"brand-dark-en-grid.png"_s,
                u"tactile-light-narrow-150.png"_s,
                u"liquid-dark-privacy.png"_s,
                u"collapsed-header.png"_s,
                u"note-light-zh.png"_s,
                u"menu-brand-dark-150.png"_s,
                u"menu-submenu-150.png"_s,
                u"menu-fluent-light-150.png"_s,
                u"edge-capsule-right-150.png"_s,
                u"edge-capsule-top-150.png"_s,
                u"tab-drop-target-150.png"_s,
                u"tooltip-brand-dark-150.png"_s,
                u"frosted-dark-blur-150.png"_s,
                u"frosted-light-blur-150.png"_s,
            };
            for (const QString& name : expected) {
                const QString full = previewDir + u'/' + name;
                QVERIFY2(QFileInfo::exists(full), qPrintable(u"missing preview: "_s + name));
                QImage img(full);
                const bool smallWidget = name.startsWith(u"edge-capsule-"_s) || name.startsWith(u"tooltip-"_s);
                QVERIFY2(!img.isNull() && (smallWidget ? (img.width() >= 36 && img.height() >= 36) : (img.width() >= 220 && img.height() >= 38)),
                    qPrintable(u"bad PNG: "_s + name));
            }
        }

        // 2. Test full JSON-RPC resident lifecycle over stdio pipes.
        QProcess proc;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(u"WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE"_s, u"1"_s);
        proc.setProcessEnvironment(env);
        proc.start(QString::fromUtf8(WINSHUN_DESKBOX_EXE), {});
        QVERIFY2(proc.waitForStarted(5000), "WinShunDeskBox failed to start");

        const QJsonObject initParams {
            {u"protocolVersion"_s, u"1"_s},
            {u"winshun"_s, u"0.99.27"_s},
            {u"pluginDir"_s, temp.path()},
            {u"dataDir"_s, dataDir},
            {u"locale"_s, u"zh"_s},
            {u"theme"_s, u"dark"_s},
            {u"appearance"_s, QJsonObject {{u"uiStyle"_s, u"fluent"_s}, {u"corners"_s, u"round"_s}}},
            {u"capabilities"_s, QJsonObject {{u"hostHotkeys"_s, true}, {u"hostUi"_s, true}}},
            {u"settings"_s, QJsonObject {
                {u"peekHotkey"_s, u""_s},
                {u"privacyHotkey"_s, u""_s},
                {u"toggleHotkey"_s, u""_s},
                {u"boxOpacity"_s, 88},
                {u"snapToGrid"_s, true},
                {u"smartRefreshSec"_s, 60},
            }},
        };
        const QJsonObject initResp = rpcCall(proc, 1, u"initialize"_s, initParams);
        QCOMPARE(initResp.value(u"result"_s).toObject().value(u"name"_s).toString(), u"winshun.deskbox"_s);

        // Query tray submenu.
        const QJsonObject trayResp = rpcCall(proc, 2, u"trayMenu"_s, {});
        QVERIFY(trayResp.value(u"result"_s).toObject().value(u"items"_s).toArray().size() >= 6);

        // Query launcher rows (empty + Pinyin filter).
        const QJsonObject qResp = rpcCall(proc, 3, u"query"_s, QJsonObject {
            {u"queryId"_s, 1}, {u"command"_s, u"desk"_s}, {u"trigger"_s, u"keyword"_s}, {u"text"_s, u""_s},
        });
        const QJsonArray items = qResp.value(u"result"_s).toObject().value(u"items"_s).toArray();
        QVERIFY(items.size() >= 5);

        const QJsonObject qPinyin = rpcCall(proc, 4, u"query"_s, QJsonObject {
            {u"queryId"_s, 2}, {u"command"_s, u"desk"_s}, {u"trigger"_s, u"keyword"_s}, {u"text"_s, u"ys"_s}, // 隐私
        });
        const QJsonArray pinyinItems = qPinyin.value(u"result"_s).toObject().value(u"items"_s).toArray();
        QVERIFY(!pinyinItems.isEmpty());
        QCOMPARE(pinyinItems[0].toObject().value(u"id"_s).toString(), u"privacy"_s);

        // Toggle privacy via action and verify persistence.
        const QJsonObject actResp = rpcCall(proc, 5, u"action"_s, QJsonObject {
            {u"command"_s, u"desk"_s}, {u"action"_s, u"default"_s}, {u"item"_s, QJsonObject {{u"id"_s, u"privacy"_s}}},
        });
        QVERIFY(!actResp.value(u"result"_s).toObject().value(u"effects"_s).toArray().isEmpty());

        // Check memory footprint stays lightweight while running.
        HANDLE hProc = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(proc.processId()));
        if (hProc) {
            PROCESS_MEMORY_COUNTERS_EX2 pmc {};
            pmc.cb = sizeof(pmc);
            if (::GetProcessMemoryInfo(hProc, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
                const SIZE_T memBytes = pmc.PrivateWorkingSetSize ? pmc.PrivateWorkingSetSize : pmc.WorkingSetSize;
                qInfo("WinShunDeskBox live working set: %.2f MB", static_cast<double>(memBytes) / (1024.0 * 1024.0));
                QVERIFY2(memBytes < 48ull * 1024 * 1024, "DeskBox resident memory exceeded 48 MB budget");
            }
            ::CloseHandle(hProc);
        }

        // Clean shutdown.
        const QJsonObject stopResp = rpcCall(proc, 6, u"shutdown"_s, {});
        QVERIFY(stopResp.contains(u"result"_s));
        QVERIFY2(proc.waitForFinished(5000), "WinShunDeskBox did not exit after shutdown");
        QCOMPARE(proc.exitCode(), 0);
    }

    void changeCategoryStorageWithoutMovingFiles()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto dir = std::filesystem::path(temp.path().toStdWString());
        const auto folder = dir / L"资料";
        const auto root = folder / L"WinShun Boxes";
        QVERIFY(writeBytes(folder / L"untouched.txt", "original"));
        auto original = defaultLayout({0, 0, 1280, 720}, true);
        original.hidden = true;
        original.onboardingShown = true;
        const auto file = dir / L"layout.json";
        QVERIFY(saveLayoutFile(file, original));
        QProcess proc;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(u"WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE"_s, u"1"_s);
        proc.setProcessEnvironment(env);
        proc.start(QString::fromUtf8(WINSHUN_DESKBOX_EXE), {});
        QVERIFY(proc.waitForStarted());
        int seq = 1;
        const auto stop = qScopeGuard([&] {
            rpcCall(proc, ++seq, u"shutdown"_s, {});
            proc.waitForFinished(5000);
        });
        QVERIFY(rpcCall(proc, seq, u"initialize"_s, {
            {u"dataDir"_s, temp.path()}, {u"pluginDir"_s, temp.path()},
            {u"capabilities"_s, QJsonObject {{u"hostUi"_s, true}}},
        }).contains(u"result"_s));
        const auto click = [&](QString id, QString path = {}) {
            const QJsonObject event {{u"windowId"_s, u"main"_s}, {u"type"_s, u"click"_s}, {u"id"_s, id},
                {u"values"_s, QJsonObject {{u"storage_parent"_s, path}}}};
            proc.write(QJsonDocument(QJsonObject {{u"jsonrpc"_s, u"2.0"_s}, {u"method"_s, u"ui/event"_s},
                {u"params"_s, event}}).toJson(QJsonDocument::Compact) + '\n');
            QJsonObject update;
            rpcCall(proc, ++seq, u"trayMenu"_s, {}, &update);
            return QJsonDocument(update).toJson(QJsonDocument::Compact);
        };
        QVERIFY(click(u"open_storage"_s).contains("storage_parent"));
        QVERIFY(click(u"save_storage"_s, u"..\\bad"_s).contains(R"("tone":"warn")"));
        QVERIFY(listLayoutBackups(dir).empty());
        const auto parent = QDir::toNativeSeparators(QString::fromStdWString(folder.wstring()));
        QVERIFY(click(u"save_storage"_s, parent).contains(R"("tone":"ok")"));
        const auto saved = loadLayoutFile(file);
        QVERIFY(saved);
        QCOMPARE(toJson(*saved)["storageParent"].toString(), parent.toStdString());
        QCOMPARE(listLayoutBackups(dir).size(), 1u);
        QVERIFY(!std::filesystem::exists(root));
        const auto backup = listLayoutBackups(dir).front();
        const QJsonObject restore {{u"windowId"_s, u"main"_s}, {u"type"_s, u"itemAction"_s},
            {u"id"_s, u"backups_list"_s}, {u"action"_s, u"restore_backup"_s},
            {u"item"_s, QJsonObject {{u"id"_s, QString::fromStdString(backup.name)}}}};
        proc.write(QJsonDocument(QJsonObject {{u"jsonrpc"_s, u"2.0"_s}, {u"method"_s, u"ui/event"_s},
            {u"params"_s, restore}}).toJson(QJsonDocument::Compact) + '\n');
        rpcCall(proc, ++seq, u"trayMenu"_s, {});
        QCOMPARE(loadLayoutFile(file)->storageParent, parent.toStdString());
        click(u"reset_layout"_s);
        QCOMPARE(toJson(*loadLayoutFile(file))["storageParent"].toString(), parent.toStdString());
        click(u"open_storage"_s);
        QVERIFY(click(u"default_storage"_s).contains(R"("tone":"ok")"));
        QVERIFY(toJson(*loadLayoutFile(file))["storageParent"].toString().empty());
        QVERIFY(std::filesystem::exists(folder / L"untouched.txt"));
        QVERIFY(!std::filesystem::exists(root));
    }

    void legacyOrganizeRequiresNativeDesktopConsent()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto dir = std::filesystem::path(temp.path().toStdWString());
        const auto file = dir / L"layout.json";
        auto original = categorizedDesktopLayout({0, 0, 1280, 720}, true);
        original.hidden = true;
        original.onboardingShown = true;
        original.boxes.front().x = 91;
        original.desktopIcons[(dir / L"loose.txt").wstring()] = {81, 205};
        QVERIFY(saveLayoutFile(file, original));

        QProcess proc;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(u"WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE"_s, u"1"_s);
        proc.setProcessEnvironment(env);
        proc.start(QString::fromUtf8(WINSHUN_DESKBOX_EXE), {});
        QVERIFY(proc.waitForStarted());
        QVERIFY(rpcCall(proc, 1, u"initialize"_s, {
            {u"dataDir"_s, temp.path()}, {u"pluginDir"_s, temp.path()},
            {u"capabilities"_s, QJsonObject {{u"hostUi"_s, true}}},
        }).contains(u"result"_s));

        auto click = [&](int seq, const QString& id) {
            QJsonObject event {{u"windowId"_s, u"main"_s}, {u"type"_s, u"click"_s}, {u"id"_s, id}};
            proc.write(QJsonDocument(QJsonObject {{u"jsonrpc"_s, u"2.0"_s}, {u"method"_s, u"ui/event"_s},
                {u"params"_s, event}}).toJson(QJsonDocument::Compact) + '\n');
            QJsonObject update;
            rpcCall(proc, seq, u"trayMenu"_s, {}, &update);
            return QJsonDocument(update).toJson(QJsonDocument::Compact);
        };
        const auto offer = click(2, u"auto_categorize"_s);
        const auto pending = loadLayoutFile(file);
        QVERIFY(pending && !pending->nativeDesktop && !pending->hideDesktopIcons);
        QCOMPARE(pending->boxes, original.boxes);
        QVERIFY(offer.contains(R"("current":"backups")"));
        // The running host prefers the previous tab value over the node default.
        QVERIFY(offer.contains(R"("main_tabs":"backups")"));
        QVERIFY(offer.contains("use_native_desktop"));
        QVERIFY(listLayoutBackups(dir).empty());

        QVERIFY(writeBytes(dir / L"backups", "blocked"));
        QVERIFY(click(3, u"use_native_desktop"_s).contains(R"("tone":"error")"));
        QVERIFY(!loadLayoutFile(file)->nativeDesktop);
        QVERIFY(std::filesystem::remove(dir / L"backups"));
        const auto changed = click(4, u"use_native_desktop"_s);
        QVERIFY(changed.contains(R"("current":"boxes")"));
        QVERIFY(changed.contains(R"("main_tabs":"boxes")"));
        QVERIFY(!changed.contains("use_native_desktop"));
        QVERIFY(rpcCall(proc, 5, u"shutdown"_s, {}).contains(u"result"_s));
        QVERIFY(proc.waitForFinished(5000));
        const auto saved = loadLayoutFile(file);
        QVERIFY(saved && saved->nativeDesktop && !saved->hideDesktopIcons);
        QCOMPARE(saved->boxes.front().x, 91);
        QCOMPARE(saved->desktopIcons, original.desktopIcons);
        const auto backups = listLayoutBackups(dir);
        QCOMPARE(backups.size(), 1u);
        const auto old = loadLayoutFile(backups.front().path);
        QVERIFY(old && !old->nativeDesktop && old->boxes == original.boxes);
        QVERIFY(loadUndoHistory(dir).empty());
    }

    void existingLayoutDoesNotRepeatWelcome()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto dir = std::filesystem::path(temp.path().toStdWString());
        LayoutState saved = categorizedDesktopLayout({0, 0, 1280, 720}, true);
        saved.hidden = true;
        saved.onboardingShown = false; // Older versions wrote the pre-welcome snapshot back on drag.
        QVERIFY(saveLayoutFile(dir / L"layout.json", saved));
        QProcess proc;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(u"WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE"_s, u"1"_s);
        proc.setProcessEnvironment(env);
        proc.start(QString::fromUtf8(WINSHUN_DESKBOX_EXE), {});
        QVERIFY(proc.waitForStarted());
        QVERIFY(rpcCall(proc, 1, u"initialize"_s, {
            {u"dataDir"_s, temp.path()}, {u"pluginDir"_s, temp.path()},
        }).contains(u"result"_s));
        QVERIFY(rpcCall(proc, 2, u"action"_s, {
            {u"command"_s, u"desk"_s}, {u"action"_s, u"default"_s},
            {u"item"_s, QJsonObject {{u"id"_s, u"privacy"_s}}},
        }).contains(u"result"_s));
        QVERIFY(rpcCall(proc, 3, u"shutdown"_s, {}).contains(u"result"_s));
        QVERIFY(proc.waitForFinished(5000));
        const auto updated = loadLayoutFile(dir / L"layout.json");
        QVERIFY(updated && updated->privacyMode);
        QVERIFY(updated->onboardingShown);
    }

    void undoAfterStorageSwitch()
    {
        QTemporaryDir temp;
        QTemporaryDir target(QCoreApplication::applicationDirPath() + u"/storage-XXXXXX"_s);
        QVERIFY(temp.isValid() && target.isValid());
        const auto data = std::filesystem::path(temp.path().toStdWString());
        const auto desk = data / L"test-desktop";
        const auto original = desk / L"book.pdf";
        const std::string content(8 * 1024 * 1024, 'a');
        QVERIFY(writeBytes(original, content));
        auto layout = defaultLayout({0, 0, 1280, 720}, false);
        layout.storageParent = target.path().toStdString();
        const auto plan = planNativeDesktop(layout, desk);
        QCOMPARE(plan.moves.size(), 1u);
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(executeOrganizePlan(plan, data).moved, 1);
        const auto moveMs = timer.elapsed();
        layout.hidden = layout.onboardingShown = true;
        layout.storageParent.clear();
        QVERIFY(saveLayoutFile(data / L"layout.json", layout));

        QProcess proc;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(u"WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE"_s, u"1"_s);
        proc.setProcessEnvironment(env);
        proc.start(QString::fromUtf8(WINSHUN_DESKBOX_EXE), {});
        QVERIFY(proc.waitForStarted());
        QVERIFY(rpcCall(proc, 1, u"initialize"_s, {
            {u"dataDir"_s, temp.path()}, {u"pluginDir"_s, temp.path()},
            {u"capabilities"_s, QJsonObject {{u"hostUi"_s, true}}},
        }).contains(u"result"_s));
        timer.restart();
        proc.write(R"({"jsonrpc":"2.0","method":"ui/event","params":{"windowId":"main","type":"click","id":"undo_organize"}})" "\n");
        QVERIFY(rpcCall(proc, 2, u"trayMenu"_s, {}).contains(u"result"_s));
        const auto responseMs = timer.elapsed();
        QTRY_VERIFY(!std::filesystem::exists(plan.moves.front().to) && std::filesystem::exists(original));
        qInfo() << "8 MiB move (ms)" << moveMs << "menu during undo (ms)" << responseMs << "undo observed (ms)" << timer.elapsed();
        QVERIFY(rpcCall(proc, 3, u"shutdown"_s, {}).contains(u"result"_s));
        QVERIFY(proc.waitForFinished(5000));
        QVERIFY(loadUndoHistory(data).empty());
        QFile file(QString::fromStdWString(original.wstring()));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.readAll().toStdString() == content);
    }

    void undoConflictShowsWarningAndCanRetry()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto dir = std::filesystem::path(temp.path().toStdWString());
        const auto desk = dir / L"test-desktop";
        const auto original = desk / L"sample.txt";
        auto layout = defaultLayout({0, 0, 1280, 720}, false);
        layout.hidden = true;
        QVERIFY(saveLayoutFile(dir / L"layout.json", layout));
        QVERIFY(writeBytes(original, "sample"));
        QCOMPARE(executeOrganizePlan(planNativeDesktop(layout, desk), dir).moved, 1);
        QVERIFY(writeBytes(original, "new occupant"));

        QProcess proc;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(u"WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE"_s, u"1"_s);
        proc.setProcessEnvironment(env);
        proc.start(QString::fromUtf8(WINSHUN_DESKBOX_EXE), {});
        QVERIFY(proc.waitForStarted());
        QVERIFY(rpcCall(proc, 1, u"initialize"_s, {
            {u"dataDir"_s, temp.path()}, {u"pluginDir"_s, temp.path()},
            {u"capabilities"_s, QJsonObject {{u"hostUi"_s, true}}},
        }).contains(u"result"_s));
        auto undoTone = [&](int id) {
            proc.write(R"({"jsonrpc":"2.0","method":"ui/event","params":{"windowId":"main","type":"click","id":"undo_organize"}})" "\n");
            QJsonObject update;
            rpcCall(proc, id, u"trayMenu"_s, {}, &update);
            // A running desktop organizer adds a separate warning with a conflict action above the result.
            for (const auto& node : update.value(u"body"_s).toArray()) {
                const auto banner = node.toObject();
                if (banner.value(u"type"_s).toString() == u"banner" && !banner.contains(u"action"_s))
                    return banner.value(u"tone"_s).toString();
            }
            return QString {};
        };
        QCOMPARE(undoTone(2), u"warn"_s);
        QVERIFY(!loadUndoHistory(dir).empty());
        std::filesystem::rename(original, desk / L"keep.txt");
        QCOMPARE(undoTone(3), u"ok"_s);
        QVERIFY(loadUndoHistory(dir).empty());
        QVERIFY(std::filesystem::exists(original));
        QVERIFY(rpcCall(proc, 4, u"shutdown"_s, {}).contains(u"result"_s));
        QVERIFY(proc.waitForFinished(5000));
    }

    void openAndPreviewFromBox_data()
    {
        QTest::addColumn<bool>("category");
        QTest::addColumn<QString>("extension");
        QTest::newRow("mapped") << false << u"lnk"_s;
        QTest::newRow("subfolder") << false << u"folder"_s;
        QTest::newRow("custom-storage") << true << u"lnk"_s;
        for (const auto* ext : {"docx", "xlsx", "exe", "url"})
            QTest::newRow(ext) << true << QString::fromLatin1(ext);
    }

    void openAndPreviewFromBox()
    {
        QFETCH(bool, category);
        QFETCH(QString, extension);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto root = std::filesystem::path(temp.path().toStdWString());
        const auto files = category ? root / L"WinShun Boxes" / L"apps" : root / L"files";
        QVERIFY(std::filesystem::create_directories(files));
        const auto path = files / (L"Sample App." + extension.toStdWString());
        Microsoft::WRL::ComPtr<IShellLinkW> link;
        Microsoft::WRL::ComPtr<IPersistFile> persist;
        if (extension == u"folder") {
            QVERIFY(writeBytes(path / L"inside.txt", {}));
        } else if (extension == u"lnk") {
            QVERIFY(SUCCEEDED(::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))));
            QVERIFY(SUCCEEDED(link->SetPath(QString::fromUtf8(WINSHUN_DESKBOX_EXE).toStdWString().c_str())));
            QVERIFY(SUCCEEDED(link->SetArguments((L"--preview \"" + (root / L"images").wstring() + L"\"").c_str())));
            QVERIFY(SUCCEEDED(link.As(&persist)));
            QVERIFY(SUCCEEDED(persist->Save(path.c_str(), TRUE)));
        } else {
            QVERIFY(writeBytes(path, {}));
        }
        LayoutState layout {.nativeDesktop = true, .onboardingShown = true};
        auto& box = layout.boxes.emplace_back();
        box.id = "test";
        if (category)
            layout.storageParent = winshun::utf8(root.wstring());
        box.tabs.push_back({.id = "files", .title = "Files",
            .folderPath = category ? "%DESKTOP%\\WinShun Boxes\\apps" : winshun::utf8(files.wstring())});
        QVERIFY(saveLayoutFile(root / L"layout.json", layout));

        QProcess proc;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(u"WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE"_s, u"1"_s);
        proc.setProcessEnvironment(env);
        proc.start(QString::fromUtf8(WINSHUN_DESKBOX_EXE), {});
        QVERIFY(proc.waitForStarted());
        const auto stop = qScopeGuard([&] {
            rpcCall(proc, 2, u"shutdown"_s, {});
            proc.waitForFinished(5000);
        });
        QVERIFY(rpcCall(proc, 1, u"initialize"_s, {
            {u"dataDir"_s, temp.path()}, {u"pluginDir"_s, temp.path()},
            {u"settings"_s, QJsonObject {{u"boxBlur"_s, 0}}},
        }).contains(u"result"_s));
        const auto findWindow = [&](const wchar_t* cls = L"WinShunDeskBoxWindow") -> HWND {
            HWND h = nullptr;
            while ((h = ::FindWindowExW(nullptr, h, cls, nullptr))) {
                DWORD pid = 0;
                ::GetWindowThreadProcessId(h, &pid);
                if (pid == static_cast<DWORD>(proc.processId()) && ::IsWindowVisible(h))
                    return h;
            }
            return nullptr;
        };
        QTRY_VERIFY(findWindow());
        HWND hwnd = findWindow();
        const auto expected = QDir::toNativeSeparators(QString::fromStdWString(path.wstring()));
        const auto expectOpen = [&](const QString& target) {
            QJsonObject open;
            QElapsedTimer timer;
            timer.start();
            do {
                open = QJsonDocument::fromJson(QByteArray::fromStdString(readLineBlocking(proc, 2500))).object();
            } while (!open.isEmpty() && !open.contains(u"id"_s) && timer.elapsed() < 2500);
            QCOMPARE(open[u"method"_s].toString(), u"winshun/tool"_s);
            const auto params = open[u"params"_s].toObject();
            QCOMPARE(params[u"name"_s].toString(), u"open_item"_s);
            QCOMPARE(params[u"arguments"_s].toObject()[u"path"_s].toString(), target);
            const QJsonObject reply {{u"jsonrpc"_s, u"2.0"_s}, {u"id"_s, open[u"id"_s]},
                {u"result"_s, QJsonObject {{u"opened"_s, true}}}};
            proc.write(QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n');
            proc.waitForBytesWritten();
        };
        const auto doubleClick = [&] {
            const int dpi = ::GetDpiForWindow(hwnd);
            ::SendMessageW(hwnd, WM_LBUTTONDBLCLK, MK_LBUTTON,
                MAKELPARAM(::MulDiv(40, dpi, 96), ::MulDiv(70, dpi, 96)));
        };
        if (extension == u"folder") {
            // The menu opens this folder externally and leaves the box at its root.
            const int dpi = ::GetDpiForWindow(hwnd);
            QVERIFY(::PostMessageW(hwnd, WM_RBUTTONUP, 0, MAKELPARAM(::MulDiv(40, dpi, 96), ::MulDiv(70, dpi, 96))));
            HWND menu = nullptr;
            QTRY_VERIFY((menu = findWindow(L"WinShunDeskBoxMenu")) != nullptr);
            const int menuDpi = ::GetDpiForWindow(menu);
            QVERIFY(::PostMessageW(menu, WM_LBUTTONUP, 0, MAKELPARAM(::MulDiv(55, menuDpi, 96), ::MulDiv(28, menuDpi, 96))));
            expectOpen(expected);
            // #908: opt in through the manager. Both activation paths leave
            // the box at its root, and switching back restores browsing.
            const auto setExternal = [&](bool enabled, int seq) {
                const QJsonObject event {{u"windowId"_s, u"main"_s}, {u"type"_s, u"change"_s},
                    {u"id"_s, u"external_folders"_s}, {u"value"_s, enabled}};
                proc.write(QJsonDocument(QJsonObject {{u"jsonrpc"_s, u"2.0"_s}, {u"method"_s, u"ui/event"_s},
                    {u"params"_s, event}}).toJson(QJsonDocument::Compact) + '\n');
                QVERIFY(rpcCall(proc, seq, u"trayMenu"_s, {}).contains(u"result"_s));
                const auto saved = loadLayoutFile(root / L"layout.json");
                QVERIFY(saved);
                const auto spec = buildManagerWindow(*saved, ManagerState {.activeTab = "backups"}, {}, {}, Lang::En);
                QCOMPARE(spec["values"]["external_folders"].toBool(!enabled), enabled);
            };
            setExternal(true, 3);
            if (QTest::currentTestFailed())
                return;
            doubleClick();
            expectOpen(expected);
            ::SendMessageW(hwnd, WM_KEYDOWN, VK_DOWN, 0);
            ::SendMessageW(hwnd, WM_KEYDOWN, VK_RETURN, 0);
            expectOpen(expected);
            setExternal(false, 4);
            // Double-click still browses in place. Enter now opens the file inside.
            doubleClick();
            ::SendMessageW(hwnd, WM_KEYDOWN, VK_DOWN, 0);
            ::SendMessageW(hwnd, WM_KEYDOWN, VK_RETURN, 0);
            expectOpen(expected + u"\\inside.txt"_s);
            return;
        }
        ::SendMessageW(hwnd, WM_KEYDOWN, VK_DOWN, 0);
        ::SendMessageW(hwnd, WM_KEYDOWN, VK_RETURN, 0);
        expectOpen(expected);
        if (!link) {
            doubleClick();
            expectOpen(expected);
            return;
        }
        QVERIFY(!std::filesystem::exists(root / L"images"));
        // Receive the same message as WinShunSearch --preview on the test desktop.
        constexpr auto cls = L"WinShun.SearchHere";
        if (::FindWindowExW(HWND_MESSAGE, nullptr, cls, nullptr))
            QSKIP("The preview receiver must run on an isolated desktop");
        WNDCLASSW wc {};
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpszClassName = cls;
        wc.lpfnWndProc = [](HWND window, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
            if (msg == WM_COPYDATA) {
                const auto& data = *reinterpret_cast<const COPYDATASTRUCT*>(lp);
                auto* requests = reinterpret_cast<QStringList*>(::GetWindowLongPtrW(window, GWLP_USERDATA));
                if (data.dwData == 0x57535056 && requests && data.cbData >= sizeof(wchar_t)) {
                    requests->append(QString::fromWCharArray(static_cast<const wchar_t*>(data.lpData), data.cbData / sizeof(wchar_t) - 1));
                    return TRUE;
                }
                return FALSE;
            }
            return ::DefWindowProcW(window, msg, wp, lp);
        };
        QVERIFY(::RegisterClassW(&wc));
        QStringList requests;
        HWND receiver = ::CreateWindowExW(0, cls, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
        const auto cleanup = qScopeGuard([&] {
            ::DestroyWindow(receiver);
            ::UnregisterClassW(cls, wc.hInstance);
        });
        QVERIFY(receiver);
        ::SetWindowLongPtrW(receiver, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&requests));
        const auto space = [&] { ::PostMessageW(hwnd, WM_KEYDOWN, VK_SPACE, 1); };
        space();
        QTRY_COMPARE_WITH_TIMEOUT(requests.size(), 1, 2000);
        QCOMPARE(requests.front(), QString::number(reinterpret_cast<quintptr>(hwnd)) + u'\n' + expected);
        ::PostMessageW(hwnd, WM_CHAR, ' ', 1 | (1L << 30)); // holding Space
        ::PostMessageW(hwnd, WM_CHAR, 'S', 1);
        ::PostMessageW(hwnd, WM_CHAR, ' ', 1); // a space within the search
        ::PostMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 1);
        ::PostMessageW(hwnd, WM_KEYDOWN, VK_DOWN, 1);
        space();
        QTRY_COMPARE_WITH_TIMEOUT(requests.size(), 2, 2000);
        QCOMPARE(requests.front(), requests.back());

        // A folder shortcut should go through the host's folder manager.
        // Double-click the same cell after replacing the link, without resolving
        // the link during enumeration or changing the actual box directory.
        const auto folder = root / L"Other folder";
        QVERIFY(std::filesystem::create_directory(folder));
        QVERIFY(SUCCEEDED(link->SetPath(folder.c_str())));
        QVERIFY(SUCCEEDED(link->SetArguments(L"")));
        QVERIFY(SUCCEEDED(persist->Save(path.c_str(), TRUE)));
        doubleClick();
        expectOpen(QDir::toNativeSeparators(QString::fromStdWString(folder.wstring())));
    }

    void inlineRenameWhileHostWindowIsPending()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto root = std::filesystem::path(temp.path().toStdWString());
        const auto folder = root / L"files";
        QVERIFY(writeBytes(folder / L"before.txt", "rename fixture"));
        QVERIFY(writeBytes(folder / L"taken.txt", "keep"));
        QVERIFY(std::filesystem::create_directory(folder / L"project.v1"));
        LayoutState layout;
        layout.hidden = true;
        Box box;
        box.id = "test";
        box.tabs.push_back(Tab {.id = "folder", .title = "Files", .folderPath = winshun::utf8(folder.wstring())});
        layout.boxes.push_back(box);
        QVERIFY(saveLayoutFile(root / L"layout.json", layout));

        QProcess proc;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(u"WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE"_s, u"1"_s);
        proc.setProcessEnvironment(env);
        proc.start(QString::fromUtf8(WINSHUN_DESKBOX_EXE), {});
        QVERIFY(proc.waitForStarted());
        const auto init = rpcCall(proc, 1, u"initialize"_s, {
            {u"dataDir"_s, temp.path()}, {u"pluginDir"_s, temp.path()},
            {u"capabilities"_s, QJsonObject {{u"hostUi"_s, true}}},
        });
        QVERIFY(init.contains(u"result"_s));
        const auto findWindow = [&](const wchar_t* cls) -> HWND {
            HWND handle = nullptr;
            while ((handle = ::FindWindowExW(nullptr, handle, cls, nullptr))) {
                DWORD pid = 0;
                ::GetWindowThreadProcessId(handle, &pid);
                if (pid == static_cast<DWORD>(proc.processId()))
                    return handle;
            }
            return nullptr;
        };
        QTRY_VERIFY_WITH_TIMEOUT(findWindow(L"WinShunDeskBoxWindow"), 3000);
        const HWND hwnd = findWindow(L"WinShunDeskBoxWindow");
        const HWND host = findWindow(L"WinShunDeskBoxHost");
        QVERIFY(host);
        char command[] = "manage";
        COPYDATASTRUCT data {kCopyDataDeskBoxCmd, sizeof(command), command};
        DWORD_PTR result = 0;
        QVERIFY(::SendMessageTimeoutW(host, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_BLOCK, 3000, &result));
        const auto open = QJsonDocument::fromJson(QByteArray::fromStdString(readLineBlocking(proc))).object();
        QCOMPARE(open[u"params"_s].toObject()[u"name"_s].toString(), u"ui_open"_s);
        // Leave the manager request unanswered. The real plugin must still handle F2 locally.
        QVERIFY(::SendMessageTimeoutW(hwnd, WM_KEYDOWN, VK_DOWN, 0, SMTO_BLOCK, 300, &result));
        const auto editor = [&]() -> HWND {
            const HWND frame = findWindow(L"WinShunDeskBoxRename");
            return frame ? ::FindWindowExW(frame, nullptr, L"Edit", nullptr) : nullptr;
        };
        QVERIFY(::PostMessageW(hwnd, WM_KEYDOWN, VK_F2, 0));
        QTRY_VERIFY_WITH_TIMEOUT(editor(), 1000);
        HWND edit = editor();
        // A period in a folder name does not denote a file extension.
        QCOMPARE(HIWORD(::SendMessageW(edit, EM_GETSEL, 0, 0)), 10);
        QVERIFY(::PostMessageW(edit, WM_KEYDOWN, VK_ESCAPE, 0));
        QTRY_VERIFY_WITH_TIMEOUT(!editor(), 1000);
        QVERIFY(::PostMessageW(hwnd, WM_KEYDOWN, VK_DOWN, 0));
        QVERIFY(::PostMessageW(hwnd, WM_KEYDOWN, VK_F2, 0));
        QTRY_VERIFY_WITH_TIMEOUT(editor(), 1000);
        edit = editor();
        const auto selection = ::SendMessageW(edit, EM_GETSEL, 0, 0);
        QCOMPARE(LOWORD(selection), 0);
        QCOMPARE(HIWORD(selection), 6); // leave .txt unselected
        QVERIFY(::PostMessageW(edit, WM_CHAR, 'X', 0));
        QVERIFY(::PostMessageW(edit, WM_KEYDOWN, VK_ESCAPE, 0));
        QTRY_VERIFY_WITH_TIMEOUT(!editor(), 1000);
        QVERIFY(std::filesystem::exists(folder / L"before.txt"));

        QVERIFY(::PostMessageW(hwnd, WM_KEYDOWN, VK_F2, 0));
        QTRY_VERIFY_WITH_TIMEOUT(editor(), 1000);
        edit = editor();
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 48; ++i) {
            ::SendMessageW(edit, WM_CHAR, 'a', 0);
            ::SendMessageW(edit, WM_KEYDOWN, VK_LEFT, 0);
            ::SendMessageW(edit, WM_KEYDOWN, VK_RIGHT, 0);
            ::SendMessageW(edit, WM_CHAR, VK_BACK, 0);
        }
        qInfo("Native edit 192 synchronous input messages: %lld us", timer.nsecsElapsed() / 1000);
        // A collision must leave both files and the editor intact for correction.
        ::SendMessageW(edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"taken.txt"));
        const auto editorHeight = [&] {
            RECT bounds {};
            ::GetWindowRect(::GetParent(edit), &bounds);
            return bounds.bottom - bounds.top;
        };
        const int normalHeight = editorHeight();
        QVERIFY(::PostMessageW(edit, WM_KEYDOWN, VK_RETURN, 0));
        QTRY_VERIFY_WITH_TIMEOUT(editor() && editorHeight() > normalHeight, 2000);
        QVERIFY(std::filesystem::exists(folder / L"before.txt"));
        QVERIFY(std::filesystem::file_size(folder / L"taken.txt") == 4);
        ::SendMessageW(edit, EM_SETSEL, 0, 5);
        ::SendMessageW(edit, WM_CHAR, L'新', 0);
        ::SendMessageW(edit, WM_CHAR, L'名', 0);
        QVERIFY(::PostMessageW(edit, WM_KEYDOWN, VK_RETURN, 0));
        QTRY_VERIFY_WITH_TIMEOUT(std::filesystem::exists(folder / L"新名.txt"), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(!editor(), 1000);
        QVERIFY(!std::filesystem::exists(folder / L"before.txt"));
        // Even shutdown with an unanswered request must complete.
        QVERIFY(rpcCall(proc, 2, u"shutdown"_s, {}).contains(u"result"_s));
        QVERIFY(proc.waitForFinished(5000));
    }

    void wheelMotionHidesOnlyHover()
    {
        BoxRenderer renderer;
        QVERIFY(renderer.init());
        Surface surface;
        QVERIFY(surface.ensure(520, 450));
        const auto look = lookOf({}, "dark", "zh", 88);
        RenderState st;
        st.box.tabs.push_back(Tab {.id = "recent", .title = "最近文件", .kind = BoxKind::Smart});
        for (int i = 0; i < 40; ++i) {
            const auto name = L"item" + std::to_wstring(i);
            st.visibleItems.push_back(FileEntry {name, name});
        }
        std::vector<HitZone> hits;
        const auto frame = [&] {
            if (!renderer.render(surface, look, 144, st, hits))
                return QByteArray {};
            return QByteArray(static_cast<const char*>(surface.bits), surface.width * surface.height * 4);
        };
        for (auto view : {ViewMode::List, ViewMode::Grid}) {
            st.box.tabs.front().viewMode = view;
            st.scrollY = 17;
            st.selection = {};
            st.hoverIndex = -1;
            const auto plain = frame();
            QVERIFY(!plain.isEmpty());
            st.selection.select(st.visibleItems, 1);
            const auto selected = frame();
            QVERIFY(selected != plain);
            st.hoverIndex = 2;
            const auto hovered = frame();
            QVERIFY(hovered != selected);
            for (auto motion : {WheelMotion::Glide, WheelMotion::Direct}) {
                st.wheelMotion = motion;
                QVERIFY(frame() == selected);
                const auto it = std::ranges::find(hits, 2, &HitZone::index);
                QVERIFY(it != hits.end());
                const RECT& r = it->rect;
                const auto target = BoxRenderer::hitTest(hits, (r.left + r.right) / 2, (r.top + r.bottom) / 2);
                QCOMPARE(target.kind, HitKind::Item);
                QCOMPARE(target.index, 2);
            }
            st.wheelMotion = WheelMotion::Idle;
            QVERIFY(frame() == hovered);
        }
    }

    void performanceBudget()
    {
        // 1. Direct2D software renderer throughput at 150% DPI with 24 items & cached IconBitmaps.
        BoxRenderer renderer;
        QVERIFY(renderer.init());
        QVERIFY2(renderer.phosphorReady(), "PhosphorDeskBox.ttf subset font failed to load");
        Surface surface;
        QVERIFY(surface.ensure(540, 450)); // 360x300 at 150% DPI

        const winshun::Json appearance = winshun::Json::Object {{"uiStyle", "brand"}, {"corners", "round"}};
        const Look look = lookOf(appearance, "dark", "zh", 88);

        std::vector<std::shared_ptr<IconBitmap>> icons;
        RenderState st;
        st.box.id = "perf";
        st.box.width = 360;
        st.box.height = 300;
        st.box.tabs.push_back(Tab {.id = "t1", .title = "常用软件", .kind = BoxKind::Folder});
        st.box.tabs.push_back(Tab {.id = "t2", .title = "文档资料", .kind = BoxKind::Folder});
        st.nowSec = 1798250400;
        for (int i = 0; i < 24; ++i) {
            st.visibleItems.push_back(FileEntry {
                L"2026年度项目报告_" + std::to_wstring(i) + L".pdf",
                L"C:\\Perf\\report_" + std::to_wstring(i) + L".pdf",
                L"pdf", L"", false, 102400, st.nowSec - i * 60,
            });
            auto bmp = std::make_shared<IconBitmap>();
            bmp->id = static_cast<std::uint64_t>(1000 + i);
            bmp->width = 48;
            bmp->height = 48;
            bmp->pixels.assign(48u * 48u * 4u, 0x80u);
            icons.push_back(std::move(bmp));
        }
        st.iconProvider = [&](const FileEntry& e, int) -> std::shared_ptr<const IconBitmap> {
            const std::size_t idx = std::hash<std::wstring> {}(e.fullPath) % icons.size();
            return icons[idx];
        };

        std::vector<HitZone> hits;
        // Warm up text format & D2D bitmap caches.
        QVERIFY(renderer.render(surface, look, 144, st, hits));

        QElapsedTimer renderTimer;
        renderTimer.start();
        constexpr int kFrames = 100;
        for (int f = 0; f < kFrames; ++f) {
            st.hoverIndex = f % 12;
            st.scrollY = (f * 3) % 120;
            QVERIFY(renderer.render(surface, look, 144, st, hits));
        }
        const double avgFrameMs = static_cast<double>(renderTimer.nsecsElapsed()) / 1e6 / kFrames;
        qInfo("BoxRenderer 150%% DPI (24 items, cached D2D bitmaps + reusable brush): %.3f ms/frame", avgFrameMs);
        QVERIFY2(avgFrameMs < 5.0, "Software render exceeded 5.0 ms/frame budget");

        st.selection.select(st.visibleItems, 1);
        st.selection.select(st.visibleItems, 7, false, true);
        st.scrollY = 0;
        renderTimer.restart();
        for (int f = 0; f < kFrames; ++f) {
            st.insertion.slot = f % 12;
            QVERIFY(renderer.render(surface, look, 144, st, hits));
        }
        qInfo("Multi-selection and insertion line 150%% DPI: %.3f ms/frame",
            static_cast<double>(renderTimer.nsecsElapsed()) / 1e6 / kFrames);

        st.selection = {};
        st.dropActive = st.dropRestore = true;
        renderTimer.restart();
        for (int f = 0; f < kFrames; ++f) {
            st.insertion.slot = f % 12;
            QVERIFY(renderer.render(surface, look, 144, st, hits));
        }
        qInfo("Desktop icon return 150%% DPI: %.3f ms/frame",
            static_cast<double>(renderTimer.nsecsElapsed()) / 1e6 / kFrames);
        st.dropActive = st.dropRestore = false;
        st.insertion = {};
        st.desktopIcon = true;
        st.visibleItems.resize(1);
        st.desktopMetrics = desktopIconMetrics({48, 115, 148, 144}, 144);
        QVERIFY(surface.ensure(st.desktopMetrics.width, st.desktopMetrics.height));
        QVERIFY(renderer.render(surface, look, 144, st, hits));
        renderTimer.restart();
        for (int f = 0; f < kFrames; ++f) {
            st.hoverIndex = f % 2 - 1;
            QVERIFY(renderer.render(surface, look, 144, st, hits));
        }
        qInfo("Desktop icon 150%% DPI: %.3f ms/frame, %d bytes per BGRA surface",
            static_cast<double>(renderTimer.nsecsElapsed()) / 1e6 / kFrames, surface.width * surface.height * 4);

        // 2. Pinyin filtering & zero-alloc natural sorting across 500 entries.
        std::vector<FileEntry> many;
        many.reserve(500);
        for (int i = 0; i < 500; ++i) {
            many.push_back(FileEntry {
                (i % 5 == 0 ? L"季度计划报告_" : L"项目素材文件_") + std::to_wstring(500 - i) + L".pdf",
                L"C:\\Many\\f" + std::to_wstring(i) + L".pdf",
                L"pdf", L"", (i % 20 == 0), static_cast<std::uint64_t>(i * 512), st.nowSec - i,
            });
        }
        QElapsedTimer matchTimer;
        matchTimer.start();
        constexpr int kRounds = 20;
        std::size_t matched = 0;
        for (int r = 0; r < kRounds; ++r)
            matched = filterAndSort(many, L"bg", SortBy::Name, false).size();
        const double avgMatchMs = static_cast<double>(matchTimer.nsecsElapsed()) / 1e6 / kRounds;
        qInfo("Matcher filterAndSort (500 items, Pinyin 'bg', %zu hits): %.3f ms", matched, avgMatchMs);
        QCOMPARE(matched, 100u);
        QVERIFY2(avgMatchMs < 10.0, "Pinyin filterAndSort exceeded 10 ms budget");
    }

    void visibleIconsSurviveIdleAndOtherBoxes()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        BoxRenderer renderer;
        QVERIFY(renderer.init());
        Surface surface;
        QVERIFY(surface.ensure(1200, 1200));
        const Look look = lookOf({}, "dark", "zh", 88);
        std::vector<HitZone> hits;
        std::atomic<int> ready = 0;
        IconCache cache([&] { ++ready; });
        int missing = 0;
        std::size_t bytes = 0;
        std::weak_ptr<const IconBitmap> first;
        const std::filesystem::path root(QDir::toNativeSeparators(temp.path()).toStdWString());
        RenderState boxes[2];
        for (auto& box : boxes) {
            box.box.tabs.push_back(Tab {.id = "files", .kind = BoxKind::Folder});
            box.iconProvider = [&](const FileEntry& entry, int size) {
                auto icon = cache.getOrRequest(entry, size);
                if (!icon) {
                    ++missing;
                } else {
                    bytes += icon->pixels.size();
                    if (entry.name == L"0.txt")
                        first = icon;
                }
                return icon;
            };
            const int base = ready.load();
            for (int i = base; i < base + 80; ++i) {
                const auto name = std::to_wstring(i) + L".txt";
                const auto path = root / name;
                QVERIFY(writeBytes(path, {}));
                box.visibleItems.push_back(FileEntry {name, path.wstring(), L"txt"});
            }
            QVERIFY(renderer.render(surface, look, 144, box, hits));
            QCOMPARE(missing, 80);
            QTRY_COMPARE_WITH_TIMEOUT(ready.load(), base + 80, 5000);
            missing = 0;
            bytes = 0;
            QVERIFY(renderer.render(surface, look, 144, box, hits));
            QCOMPARE(missing, 0);
            qInfo("80 visible icons at 150%%: %zu bitmap bytes", bytes);

            // The host discards all D2D resources and trims the shared Shell cache
            // after 15 seconds. The first repaint must not show generic icons.
            renderer.trimIdle();
            cache.trimIdle();
            for (auto& visible : boxes) {
                if (visible.visibleItems.empty())
                    continue;
                missing = 0;
                QVERIFY(renderer.render(surface, look, 144, visible, hits));
                QCOMPARE(missing, 0);
            }
        }
        // A single edit must not reload neighboring icons.
        auto& changed = boxes[1].visibleItems.front();
        QVERIFY(writeBytes(changed.fullPath, "new"));
        changed.sizeBytes = 3;
        QVERIFY(renderer.render(surface, look, 144, boxes[1], hits));
        QCOMPARE(missing, 1);
        QTRY_COMPARE_WITH_TIMEOUT(ready.load(), 161, 5000);
        boxes[0].box.collapsed = true;
        QVERIFY(renderer.render(surface, look, 144, boxes[0], hits));
        cache.trimIdle(0);
        QVERIFY(first.expired());

        QImage picture(512, 400, QImage::Format_RGB32);
        picture.fill(Qt::blue);
        const auto png = root / L"thumbnail.png";
        QVERIFY(picture.save(QString::fromStdWString(png.wstring())));
        const FileEntry image {L"thumbnail.png", png.wstring(), L"png"};
        QVERIFY(!cache.getOrRequest(image, 52));
        QTRY_COMPARE_WITH_TIMEOUT(ready.load(), 162, 5000);
        const auto thumbnail = cache.getOrRequest(image, 52);
        QVERIFY(thumbnail && thumbnail->width <= 52 && thumbnail->height <= 52);
    }

    void idleMemoryReclamationAndWatcher()
    {
        // 1. Verify BoxRenderer::trimIdle() + Surface::reset() release DIB & D2D buffers
        //    and recover cleanly on the very next render().
        BoxRenderer renderer;
        QVERIFY(renderer.init());
        const Look look = lookOf(winshun::Json::Object {{"uiStyle", "brand"}, {"corners", "round"}}, "dark", "zh", 88);

        RenderState st;
        st.box.id = "idle";
        st.box.width = 360;
        st.box.height = 300;
        st.box.tabs.push_back(Tab {.id = "t1", .title = "桌面", .kind = BoxKind::Folder});
        st.visibleItems.push_back(FileEntry {L"demo.pdf", L"C:\\demo.pdf", L"pdf", L"", false, 1024, 1798250000});

        Surface surfaces[4];
        std::vector<HitZone> hits;
        for (Surface& s : surfaces) {
            QVERIFY(s.ensure(540, 450));
            QVERIFY(renderer.render(s, look, 144, st, hits));
        }

        auto privateWsMb = []() -> double {
            PROCESS_MEMORY_COUNTERS_EX2 pmc {};
            pmc.cb = sizeof(pmc);
            if (::GetProcessMemoryInfo(::GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
                const SIZE_T bytes = pmc.PrivateWorkingSetSize ? pmc.PrivateWorkingSetSize : pmc.WorkingSetSize;
                return static_cast<double>(bytes) / (1024.0 * 1024.0);
            }
            return 0.0;
        };

        const double beforeMb = privateWsMb();
        for (Surface& s : surfaces) {
            s.reset();
            QCOMPARE(s.bits, nullptr);
        }
        renderer.trimIdle();
        ::HeapCompact(::GetProcessHeap(), 0);
        ::SetProcessWorkingSetSizeEx(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
        const double afterMb = privateWsMb();
        qInfo("Idle trim working set: %.2f MB -> %.2f MB", beforeMb, afterMb);
        QVERIFY2(afterMb < beforeMb, "Idle trim did not reduce process working set");

        // Next paint lazily recreates target & DIB cleanly.
        QVERIFY(surfaces[0].ensure(540, 450));
        QVERIFY(renderer.render(surfaces[0], look, 144, st, hits));
        const auto* px = static_cast<const std::uint8_t*>(surfaces[0].bits);
        QVERIFY(px[(200 * surfaces[0].width + 200) * 4 + 3] > 150);

        // 2. Verify single-thread MultiFolderWatcher reports ONLY the changed folder.
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const std::filesystem::path dirA = std::filesystem::path(temp.path().toStdWString()) / L"A";
        const std::filesystem::path dirB = std::filesystem::path(temp.path().toStdWString()) / L"B";
        std::filesystem::create_directories(dirA);
        std::filesystem::create_directories(dirB);

        std::mutex cbMu;
        std::condition_variable cbCv;
        std::set<std::wstring> received;
        {
            MultiFolderWatcher watcher([&](std::set<std::wstring> dirs) {
                const std::lock_guard lock(cbMu);
                received.insert(dirs.begin(), dirs.end());
                cbCv.notify_all();
            });
            watcher.setFolders({dirA.wstring(), dirB.wstring()});
            QTest::qWait(80);
            QVERIFY(writeBytes(dirB / L"hello.txt", "hi"));

            std::unique_lock lock(cbMu);
            QVERIFY2(cbCv.wait_for(lock, std::chrono::seconds(3), [&] { return !received.empty(); }),
                "MultiFolderWatcher did not fire for dirB");
            QVERIFY(received.contains(dirB.wstring()));
            QVERIFY(!received.contains(dirA.wstring()));
            watcher.setFolders({});
        }
    }

    void edgeDockRespectsRenameAndTucksAfterSearch()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto root = std::filesystem::path(temp.path().toStdWString());
        const auto folder = root / L"files";
        QVERIFY(writeBytes(folder / L"alpha.txt", "edge dock fixture"));

        const RectI work = primaryWorkAreaLogical();
        POINT cursor {};
        ::GetCursorPos(&cursor);
        const UINT dpi = dpiForRect(work);
        const int cursorLogicalX = ::MulDiv(cursor.x, 96, dpi);
        const bool dockLeft = cursorLogicalX >= (work.left + work.right) / 2;

        LayoutState layout;
        layout.nativeDesktop = true;
        layout.onboardingShown = true;
        Box box;
        box.id = "edge";
        box.width = 300;
        box.height = 240;
        box.x = dockLeft ? work.left : work.right - box.width;
        box.y = work.top + 80;
        box.edgeDock = true;
        box.dockEdge = dockLeft ? "left" : "right";
        box.tabs.push_back(Tab {.id = "folder", .title = "Files", .folderPath = winshun::utf8(folder.wstring())});
        layout.boxes.push_back(box);
        QVERIFY(saveLayoutFile(root / L"layout.json", layout));

        QProcess proc;
        const auto stopProc = qScopeGuard([&] {
            if (proc.state() != QProcess::NotRunning) {
                proc.kill();
                proc.waitForFinished(2000);
            }
        });
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(u"WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE"_s, u"1"_s);
        proc.setProcessEnvironment(env);
        proc.start(QString::fromUtf8(WINSHUN_DESKBOX_EXE), {});
        QVERIFY(proc.waitForStarted());
        const auto init = rpcCall(proc, 1, u"initialize"_s, {
            {u"dataDir"_s, temp.path()}, {u"pluginDir"_s, temp.path()},
            {u"capabilities"_s, QJsonObject {{u"hostUi"_s, true}}},
        });
        QVERIFY(init.contains(u"result"_s));

        const auto findWindow = [&](const wchar_t* cls) -> HWND {
            HWND handle = nullptr;
            while ((handle = ::FindWindowExW(nullptr, handle, cls, nullptr))) {
                DWORD pid = 0;
                ::GetWindowThreadProcessId(handle, &pid);
                if (pid == static_cast<DWORD>(proc.processId()))
                    return handle;
            }
            return nullptr;
        };
        QTRY_VERIFY_WITH_TIMEOUT(findWindow(L"WinShunDeskBoxWindow"), 3000);
        const HWND hwnd = findWindow(L"WinShunDeskBoxWindow");
        const auto widthOf = [&] {
            RECT r {};
            ::GetWindowRect(hwnd, &r);
            return static_cast<int>(r.right - r.left);
        };
        const int maxCapsulePx = ::MulDiv(40, dpiForWindow(hwnd), 96);
        const int minExpandedPx = ::MulDiv(200, dpiForWindow(hwnd), 96);
        QTRY_VERIFY_WITH_TIMEOUT(widthOf() <= maxCapsulePx, 2000);

        // 1. Expanding then starting inline rename must keep the box open even if
        //    WM_MOUSELEAVE arrives, and closing rename must tuck it back.
        ::PostMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(4, 4));
        QTRY_VERIFY_WITH_TIMEOUT(widthOf() >= minExpandedPx, 1500);

        DWORD_PTR result = 0;
        QVERIFY(::SendMessageTimeoutW(hwnd, WM_KEYDOWN, VK_DOWN, 0, SMTO_BLOCK, 500, &result));
        const auto editor = [&]() -> HWND {
            const HWND frame = findWindow(L"WinShunDeskBoxRename");
            return frame ? ::FindWindowExW(frame, nullptr, L"Edit", nullptr) : nullptr;
        };
        QVERIFY(::PostMessageW(hwnd, WM_KEYDOWN, VK_F2, 0));
        QTRY_VERIFY_WITH_TIMEOUT(editor(), 1500);

        ::PostMessageW(hwnd, WM_MOUSELEAVE, 0, 0);
        QTest::qWait(500);
        QVERIFY2(widthOf() >= minExpandedPx, "Edge-docked box collapsed while inline rename was open");

        QVERIFY(::PostMessageW(editor(), WM_KEYDOWN, VK_ESCAPE, 0));
        QTRY_VERIFY_WITH_TIMEOUT(!editor(), 1500);
        QTRY_VERIFY_WITH_TIMEOUT(widthOf() <= maxCapsulePx, 1500);

        // 2. Closing inline search with Esc while the pointer is outside must tuck the box back.
        ::PostMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(4, 4));
        QTRY_VERIFY_WITH_TIMEOUT(widthOf() >= minExpandedPx, 1500);
        ::PostMessageW(hwnd, WM_CHAR, 'a', 1);
        ::PostMessageW(hwnd, WM_MOUSELEAVE, 0, 0);
        QTest::qWait(500);
        QVERIFY2(widthOf() >= minExpandedPx, "Edge-docked box collapsed while inline search was active");

        ::PostMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 1);
        QTRY_VERIFY_WITH_TIMEOUT(widthOf() <= maxCapsulePx, 1500);

        // 3. Losing focus with an empty search bar must also tuck the box back.
        ::PostMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(4, 4));
        QTRY_VERIFY_WITH_TIMEOUT(widthOf() >= minExpandedPx, 1500);
        ::PostMessageW(hwnd, WM_CHAR, 'a', 1);
        ::PostMessageW(hwnd, WM_KEYDOWN, VK_BACK, 1);
        ::PostMessageW(hwnd, WM_MOUSELEAVE, 0, 0);
        QTest::qWait(500);
        QVERIFY2(widthOf() >= minExpandedPx, "Edge-docked box collapsed while empty search bar was active");

        ::PostMessageW(hwnd, WM_KILLFOCUS, 0, 0);
        QTRY_VERIFY_WITH_TIMEOUT(widthOf() <= maxCapsulePx, 1500);

        QVERIFY(rpcCall(proc, 2, u"shutdown"_s, {}).contains(u"result"_s));
        QVERIFY(proc.waitForFinished(5000));
    }

    void edgeDockConfigurableDelays()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto root = std::filesystem::path(temp.path().toStdWString());
        const auto folder = root / L"files";
        QVERIFY(writeBytes(folder / L"alpha.txt", "edge delay fixture"));

        const RectI work = primaryWorkAreaLogical();
        POINT cursor {};
        ::GetCursorPos(&cursor);
        const UINT dpi = dpiForRect(work);
        const int cursorLogicalX = ::MulDiv(cursor.x, 96, dpi);
        const bool dockLeft = cursorLogicalX >= (work.left + work.right) / 2;

        LayoutState layout;
        layout.nativeDesktop = true;
        layout.onboardingShown = true;
        Box box;
        box.id = "edge";
        box.width = 300;
        box.height = 240;
        box.x = dockLeft ? work.left : work.right - box.width;
        box.y = work.top + 80;
        box.edgeDock = true;
        box.dockEdge = dockLeft ? "left" : "right";
        box.tabs.push_back(Tab {.id = "folder", .title = "Files", .folderPath = winshun::utf8(folder.wstring())});
        layout.boxes.push_back(box);
        QVERIFY(saveLayoutFile(root / L"layout.json", layout));

        QProcess proc;
        const auto stopProc = qScopeGuard([&] {
            if (proc.state() != QProcess::NotRunning) {
                proc.kill();
                proc.waitForFinished(2000);
            }
        });
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(u"WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE"_s, u"1"_s);
        proc.setProcessEnvironment(env);
        proc.start(QString::fromUtf8(WINSHUN_DESKBOX_EXE), {});
        QVERIFY(proc.waitForStarted());
        int seq = 0;
        const auto init = rpcCall(proc, ++seq, u"initialize"_s, {
            {u"dataDir"_s, temp.path()},
            {u"pluginDir"_s, temp.path()},
            {u"capabilities"_s, QJsonObject {{u"hostUi"_s, true}}},
            {u"settings"_s, QJsonObject {{u"edgeExpandDelayMs"_s, 450}, {u"edgeCollapseDelayMs"_s, 650}}},
        });
        QVERIFY(init.contains(u"result"_s));

        const auto findWindow = [&](const wchar_t* cls) -> HWND {
            HWND handle = nullptr;
            while ((handle = ::FindWindowExW(nullptr, handle, cls, nullptr))) {
                DWORD pid = 0;
                ::GetWindowThreadProcessId(handle, &pid);
                if (pid == static_cast<DWORD>(proc.processId()))
                    return handle;
            }
            return nullptr;
        };
        QTRY_VERIFY_WITH_TIMEOUT(findWindow(L"WinShunDeskBoxWindow"), 3000);
        const HWND hwnd = findWindow(L"WinShunDeskBoxWindow");
        const auto widthOf = [&] {
            RECT r {};
            ::GetWindowRect(hwnd, &r);
            return static_cast<int>(r.right - r.left);
        };
        const int maxCapsulePx = ::MulDiv(40, dpiForWindow(hwnd), 96);
        const int minExpandedPx = ::MulDiv(200, dpiForWindow(hwnd), 96);
        QTRY_VERIFY_WITH_TIMEOUT(widthOf() <= maxCapsulePx, 2000);

        // 1. With hover-open delay > 0, a brief WM_MOUSEMOVE does not expand immediately.
        ::PostMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(4, 4));
        QTest::qWait(120);
        QVERIFY2(widthOf() <= maxCapsulePx, "Edge capsule expanded immediately despite non-zero hover delay");

        // 2. Clicking the tucked capsule always expands immediately without waiting.
        ::PostMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(4, 4));
        ::PostMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(4, 4));
        QTRY_VERIFY_WITH_TIMEOUT(widthOf() >= minExpandedPx, 1500);

        // 3. Leave-close respects the configured 650ms delay (still open at 250ms, tucked by 1500ms).
        ::PostMessageW(hwnd, WM_MOUSELEAVE, 0, 0);
        QTest::qWait(250);
        QVERIFY2(widthOf() >= minExpandedPx, "Edge box tucked before configured collapse delay elapsed");
        QTRY_VERIFY_WITH_TIMEOUT(widthOf() <= maxCapsulePx, 1500);

        // 4. Updating settings live: 0ms hover-open expands immediately, then 0ms leave-close tucks immediately.
        const auto pushSettings = [&](int expandMs, int collapseMs) {
            const QJsonObject notify {
                {u"jsonrpc"_s, u"2.0"_s},
                {u"method"_s, u"settingsChanged"_s},
                {u"params"_s, QJsonObject {{u"settings"_s, QJsonObject {
                    {u"edgeExpandDelayMs"_s, expandMs}, {u"edgeCollapseDelayMs"_s, collapseMs},
                }}}},
            };
            proc.write(QJsonDocument(notify).toJson(QJsonDocument::Compact) + '\n');
            QVERIFY(proc.waitForBytesWritten(2000));
            QVERIFY(rpcCall(proc, ++seq, u"trayMenu"_s, {}).contains(u"result"_s));
        };
        pushSettings(0, 500);
        ::PostMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(4, 4));
        QTRY_VERIFY_WITH_TIMEOUT(widthOf() >= minExpandedPx, 1000);

        pushSettings(0, 0);
        ::PostMessageW(hwnd, WM_MOUSELEAVE, 0, 0);
        QTRY_VERIFY_WITH_TIMEOUT(widthOf() <= maxCapsulePx, 250);

        // 5. Manager UI slider changes update settings and persist via settings_update.
        const QJsonObject uiEv {
            {u"jsonrpc"_s, u"2.0"_s},
            {u"method"_s, u"ui/event"_s},
            {u"params"_s, QJsonObject {
                {u"windowId"_s, u"main"_s}, {u"id"_s, u"edge_expand_delay"_s},
                {u"type"_s, u"change"_s}, {u"value"_s, 250},
            }},
        };
        proc.write(QJsonDocument(uiEv).toJson(QJsonDocument::Compact) + '\n');
        QVERIFY(proc.waitForBytesWritten(2000));
        QVERIFY(rpcCall(proc, ++seq, u"trayMenu"_s, {}).contains(u"result"_s));
        ::PostMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(4, 4));
        QTest::qWait(100);
        QVERIFY2(widthOf() <= maxCapsulePx, "Manager UI hover-open delay change did not take effect");

        QVERIFY(rpcCall(proc, ++seq, u"shutdown"_s, {}).contains(u"result"_s));
        QVERIFY(proc.waitForFinished(5000));
    }
};

QTEST_MAIN(DeskBoxTest)
#include "tst_deskbox.moc"
