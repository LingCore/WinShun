#include "Settings.h"
#include "platform/IniStore.h"
#include "DoubleTapAction.h"
#include "FileHold.h"
#include "TrayAction.h"
#include "WebSearchConfig.h"
#include "PreviewShortcut.h"
#include "Query.h"
#include "SettingsCommand.h"
#include "StartupAccess.h"
#include "UiSize.h"
#include "Win32Util.h"

#include "ServiceVolumeAccess.h"
#include "PictureFile.h"
#include "platform/InputMode.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <windows.h>
#include <shellapi.h>

using namespace Qt::StringLiterals;

namespace {

const QString kSizeKeys[] {u"Content/MaxFileSizeMB"_s, u"Content/MaxCodeFileSizeMB"_s,
    u"Content/MaxDataFileSizeMB"_s, u"Content/MaxDocumentFileSizeMB"_s};

} // namespace

// The file as written: Settings::save() writes it on ini::write()'s thread.
QString settled(const QString& file)
{
    ws::ini::flush(std::chrono::seconds(10));
    return file;
}

class SettingsTest : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_profile; // the function's own, unless it takes another

private slots:
    // Every function on a profile of its own, run alone too (test.ps1 runs them
    // so): without one it would be the settings of who runs the tests.
    void init()
    {
        m_profile = std::make_unique<QTemporaryDir>();
        QVERIFY(m_profile->isValid());
        ws::Settings::useProfile(m_profile->path());
    }

    void russianLanguagePreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        settings.language = u"ru"_s;
        QVERIFY(settings.saveChecked());
        ws::Settings restored;
        restored.load();
        QCOMPARE(restored.language, u"ru"_s);
        QCOMPARE(ws::Settings::resolveLanguage(restored.language), u"ru"_s);
        QCOMPARE(ws::Settings::resolveLanguage(u"unknown"_s), ws::Settings::resolveLanguage(u"system"_s));
    }

    void traditionalChineseLanguagePreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        settings.language = u"zh_TW"_s;
        QVERIFY(settings.saveChecked());
        ws::Settings restored;
        restored.load();
        QCOMPARE(restored.language, u"zh_TW"_s);
        QCOMPARE(ws::Settings::resolveLanguage(restored.language), u"zh_TW"_s);
        QCOMPARE(ws::Settings::resolveLanguage(u"zh-Hant"_s), u"zh_TW"_s);
        QCOMPARE(ws::Settings::resolveLanguage(u"zh-tw"_s), u"zh_TW"_s);
    }

    // Held by another program as it is read: not a new install, and what is
    // saved later does not put the defaults over it.
    void heldFileIsNotANewInstall()
    {
        QTemporaryDir profile;
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        settings.onboardingComplete = true;
        settings.language = u"ru"_s;
        settings.hotkey = u"Ctrl+Alt+Space"_s;
        QVERIFY(settings.saveChecked());
        QFile file(ws::Settings::filePath());
        QVERIFY(file.open(QIODevice::Append) && file.write("\r\n[Other]\r\nkey=1\r\n") > 0); // Qt has not read this one yet, as at a start
        file.close();
        FileHold hold(ws::Settings::filePath());
        QVERIFY(hold.held());
        ws::Settings unread;
        unread.load();
        QVERIFY(unread.onboardingComplete); // no welcome window
        hold.let();
        unread.theme = u"dark"_s;
        unread.save();
        settled(ws::Settings::filePath());
        ws::Settings after;
        after.load();
        QCOMPARE(after.language, u"ru"_s);
        QCOMPARE(after.hotkey, u"Ctrl+Alt+Space"_s);
    }

    void localContentFoldersPreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(settings.contentFolders.isEmpty());
        const QStringList folders {u"D:\\项目甲,2026"_s, u"E:\\工作笔记"_s};
        settings.contentFolders = folders;
        QVERIFY(settings.saveChecked());
        ws::Settings restored;
        restored.load();
        QCOMPARE(restored.contentFolders, folders);
        restored.contentFolders.clear();
        QVERIFY(restored.saveChecked());
        settings.load();
        QVERIFY(settings.contentFolders.isEmpty());
    }

    // 优先显示的文件夹 (GitHub #784): none as it comes, kept as written, and
    // emptied for good.
    void preferredFoldersPreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(settings.preferredFolders.isEmpty());
        const QStringList folders {u"D:\\项目甲,2026"_s, u"%USERPROFILE%\\Documents"_s};
        settings.preferredFolders = folders;
        QVERIFY(settings.newestFolders.isEmpty()); // 最近修改's (官网 a9c98ca9), kept the same way
        settings.newestFolders = folders;
        QVERIFY(settings.saveChecked());
        ws::Settings restored;
        restored.load();
        QCOMPARE(restored.preferredFolders, folders);
        QCOMPARE(restored.newestFolders, folders);
        restored.preferredFolders.clear();
        restored.newestFolders.clear();
        QVERIFY(restored.saveChecked());
        settings.load();
        QVERIFY(settings.preferredFolders.isEmpty() && settings.newestFolders.isEmpty());
    }

    void pureSearchPreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(!settings.pureSearch);
        QVERIFY(settings.panelListsAll); // as Everything, until its user says otherwise (GitHub #321)
        settings.pureSearch = true;
        settings.panelListsAll = false;
        QVERIFY(settings.saveChecked());
        ws::Settings restored;
        restored.load();
        QVERIFY(restored.pureSearch);
        QVERIFY(!restored.panelListsAll);
        restored.pureSearch = false;
        QVERIFY(restored.saveChecked());
        settings.load();
        QVERIFY(!settings.pureSearch);
    }
    void chineseNamePreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(!settings.matchChineseVariants);
        for (const bool enabled : {true, false}) {
            settings.matchChineseVariants = enabled;
            QVERIFY(settings.saveChecked());
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.matchChineseVariants, enabled);
        }
    }
    void fuzzyModePreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.fuzzyMode, u"fallback"_s);
        for (const QString& mode : {u"off"_s, u"on"_s, u"fallback"_s}) {
            settings.fuzzyMode = mode;
            QVERIFY(settings.saveChecked());
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.fuzzyMode, mode);
        }
        settings.fuzzyMode = u"invalid"_s;
        QVERIFY(settings.saveChecked());
        settings.load();
        QCOMPARE(settings.fuzzyMode, u"fallback"_s);
    }
    void doubleTapActionPreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.doubleTapAction, u"launcher"_s);
        for (const QString& action : {u"clipboard"_s, ws::doubletap::encode(u"winshun.capture"_s, u"Win+Shift+S"_s)}) {
            settings.doubleTapAction = action;
            QVERIFY(settings.saveChecked());
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.doubleTapAction, action);
            QCOMPARE(restored.doubleTapKey, u"ctrl"_s);
        }
        const auto decoded = ws::doubletap::decode(settings.doubleTapAction);
        QCOMPARE(decoded.plugin, u"winshun.capture"_s);
        QCOMPARE(decoded.key, u"Win+Shift+S"_s);
        for (const QString& invalid : {u"bad"_s, u"plugin:/Ctrl+A"_s, u"plugin:x/"_s, u"plugin:../Ctrl+A"_s}) {
            settings.doubleTapAction = invalid;
            QVERIFY(settings.saveChecked());
            settings.load();
            QCOMPARE(settings.doubleTapAction, u"launcher"_s);
        }
    }
    void searchHistoryAndScopePreferences()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(!settings.mergeFileScope);
        QVERIFY(!settings.appsTab);
        settings.appsTab = true;
        QCOMPARE(settings.rowActions, ws::rowactions::defaults()); // GitHub #316: delete among them unless taken out
        QVERIFY(!settings.scopeButton); // GitHub #185: the tabs side by side unless chosen
        QVERIFY(settings.liveRefresh); // the list on screen follows the disk unless told not to
        settings.liveRefresh = false;
        settings.scopeButton = true;
        settings.rowActions = {u"preview"_s, u"reveal"_s, u"copyName"_s};
        QCOMPARE(settings.queryHistoryKeys, u"ctrl"_s);
        settings.mergeFileScope = true;
        settings.queryHistoryKeys = u"alt"_s;
        QVERIFY(settings.saveChecked());
        ws::Settings restored;
        restored.load();
        QVERIFY(restored.mergeFileScope);
        QVERIFY(restored.appsTab);
        QCOMPARE(restored.rowActions, (QStringList {u"preview"_s, u"reveal"_s, u"copyName"_s}));
        QVERIFY(restored.scopeButton);
        QVERIFY(!restored.liveRefresh);
        QCOMPARE(restored.queryHistoryKeys, u"alt"_s);
        restored.queryHistoryKeys = u"off"_s;
        QVERIFY(restored.saveChecked());
        settings.load();
        QCOMPARE(settings.queryHistoryKeys, u"off"_s);
        restored.queryHistoryKeys = u"unknown"_s;
        QVERIFY(restored.saveChecked());
        settings.load();
        QCOMPARE(settings.queryHistoryKeys, u"ctrl"_s);
    }

    // The row's buttons (Results/RowActions): the old delete switch read once,
    // names written by hand put right, none at all kept as a choice.
    void rowActionsPreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        const auto put = [](const QString& key, const QVariant& value) {
            QSettings(settled(ws::Settings::filePath()), QSettings::IniFormat).setValue(key, value);
        };
        const auto has = [](const QString& key) { return QSettings(settled(ws::Settings::filePath()), QSettings::IniFormat).contains(key); };
        put(u"Results/DeleteButton"_s, false); // as a build before the choice left it
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.rowActions, (QStringList {u"admin"_s, u"reveal"_s, u"terminal"_s, u"copy"_s, u"copyPath"_s}));
        QVERIFY(settings.saveChecked());
        QVERIFY(!has(u"Results/DeleteButton"_s));
        settings.load();
        QCOMPARE(settings.rowActions, (QStringList {u"admin"_s, u"reveal"_s, u"terminal"_s, u"copy"_s, u"copyPath"_s}));

        settings.rowActions = ws::rowactions::defaults();
        QVERIFY(settings.saveChecked());
        QVERIFY(!has(u"Results/RowActions"_s)); // as it comes: not written, so it follows a later default

        settings.rowActions.clear();
        QVERIFY(settings.saveChecked());
        settings.rowActions = ws::rowactions::defaults();
        settings.load();
        QVERIFY(settings.rowActions.isEmpty());

        put(u"Results/RowActions"_s, QStringList {u"Delete"_s, u"nonsense"_s, u" preview "_s, u"Rename"_s, u" properties "_s, u"delete"_s});
        settings.load();
        QCOMPARE(settings.rowActions, (QStringList {u"delete"_s, u"preview"_s, u"rename"_s, u"properties"_s}));
    }

    // #600: 文件和文件夹的顺序 has a third choice, kept as a word. A file an
    // older version wrote has FoldersFirst alone; it is still written, for one
    // going back.
    void kindOrderPreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        const auto ini = [] { return QSettings(settled(ws::Settings::filePath()), QSettings::IniFormat); };
        ws::Settings settings;
        QCOMPARE(settings.kindOrder, u"files"_s);
        QCOMPARE(settings.resultKindOrder(), ws::KindOrder::FilesFirst);
        settings.kindOrder = u"mixed"_s;
        settings.save();
        QCOMPARE(ini().value(u"Results/KindOrder"_s).toString(), u"mixed"_s);
        QCOMPARE(ini().value(u"Results/FoldersFirst"_s).toBool(), false);
        ws::Settings loaded;
        loaded.load();
        QCOMPARE(loaded.resultKindOrder(), ws::KindOrder::Mixed);

        // Written by a version before it.
        {
            QSettings old = ini();
            old.remove(u"Results/KindOrder"_s);
            old.setValue(u"Results/FoldersFirst"_s, true);
        }
        loaded.load();
        QCOMPARE(loaded.kindOrder, u"folders"_s);
        QCOMPARE(loaded.resultKindOrder(), ws::KindOrder::FoldersFirst);
        loaded.save();
        QCOMPARE(ini().value(u"Results/KindOrder"_s).toString(), u"folders"_s);
        QCOMPARE(ini().value(u"Results/FoldersFirst"_s).toBool(), true);

        // A word not known, any case.
        ini().setValue(u"Results/KindOrder"_s, u"sideways"_s);
        loaded.load();
        QCOMPARE(loaded.kindOrder, u"files"_s);
        ini().setValue(u"Results/KindOrder"_s, u" Mixed "_s);
        loaded.load();
        QCOMPARE(loaded.kindOrder, u"mixed"_s);
    }

    void logoRightClickPreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.logoRightClick, u"menu"_s);
        for (const QString& action : {u"top"_s, u"center"_s, u"restore"_s, u"menu"_s}) {
            settings.logoRightClick = action;
            QVERIFY(settings.saveChecked());
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.logoRightClick, action);
        }
        settings.logoRightClick = u"unknown"_s;
        QVERIFY(settings.saveChecked());
        settings.load();
        QCOMPARE(settings.logoRightClick, u"menu"_s);
    }

    // GitHub #433: the search box's Logo can be switched off; on by default.
    void searchLogoPreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(settings.searchLogo);
        settings.searchLogo = false;
        QVERIFY(settings.saveChecked());
        ws::Settings restored;
        restored.load();
        QVERIFY(!restored.searchLogo);
    }

    // GitHub #442: the library's plugins put away as 不感兴趣 are kept, each once.
    void pluginGalleryHiddenRoundTrip()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(settings.pluginGalleryHidden.isEmpty());
        settings.pluginGalleryHidden = {u"a.one"_s, u"b.two"_s, u"a.one"_s};
        QVERIFY(settings.saveChecked());
        ws::Settings restored;
        restored.load();
        QCOMPARE(restored.pluginGalleryHidden, QStringList({u"a.one"_s, u"b.two"_s}));
        restored.pluginGalleryHidden.clear();
        QVERIFY(restored.saveChecked());
        ws::Settings emptied;
        emptied.load();
        QVERIFY(emptied.pluginGalleryHidden.isEmpty());
    }

    // The library's 排序: the most installed first unless the user chose
    // another; a value from elsewhere that is no order goes back to that.
    void pluginGalleryOrderRoundTrip()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.pluginGalleryOrder, u"installs"_s);
        settings.pluginGalleryOrder = u"newest"_s;
        QVERIFY(settings.saveChecked());
        ws::Settings restored;
        restored.load();
        QCOMPARE(restored.pluginGalleryOrder, u"newest"_s);
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Plugins/GalleryOrder"_s, u" Updated "_s);
        }
        ws::Settings typed;
        typed.load();
        QCOMPARE(typed.pluginGalleryOrder, u"updated"_s);
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Plugins/GalleryOrder"_s, u"name"_s);
        }
        ws::Settings unknown;
        unknown.load();
        QCOMPARE(unknown.pluginGalleryOrder, u"installs"_s);
    }

    void startupArgumentsRoundTrip()
    {
        const QStringList original {u"--profile"_s, u"F:\\中文 profile\\"_s, u"--background"_s,
            u"--query"_s, u"say \"hello\" \\"_s, u"--settings-at"_s, QString()};
        for (const auto& arguments : {original, ws::startupaccess::fallbackArguments(original)}) {
            const QString line = u"WinShun.exe "_s + ws::startupaccess::commandLine(arguments);
            int count = 0;
            wchar_t** parsed = ::CommandLineToArgvW(line.toStdWString().c_str(), &count);
            QVERIFY(parsed);
            QStringList actual;
            for (int i = 1; i < count; ++i)
                actual.append(QString::fromWCharArray(parsed[i]));
            ::LocalFree(parsed);
            QCOMPARE(actual, arguments);
        }
    }

    void pluginBuiltinsPreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(!settings.pluginBuiltinsExpanded);
        settings.pluginBuiltinsExpanded = true;
        QVERIFY(settings.saveChecked());
        ws::Settings restored;
        restored.load();
        QVERIFY(restored.pluginBuiltinsExpanded);
        restored.pluginBuiltinsExpanded = false;
        QVERIFY(restored.saveChecked());
        settings.load();
        QVERIFY(!settings.pluginBuiltinsExpanded);
    }

    void startupIndexAccess()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        auto selected = ws::Settings::defaults();
        selected.indexAccess = u"direct"_s;
        QVERIFY(selected.saveChecked());
        ws::Settings restarted;
        restarted.load();
        QCOMPARE(ws::startupaccess::storedMode(ws::Settings::filePath()), restarted.indexAccess);
        using ws::startupaccess::needsElevation;
        QVERIFY(needsElevation(restarted.indexAccess, true, false, false));
        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.setValue(u"Index/Access"_s, u"  DiReCt  "_s);
        }
        QCOMPARE(ws::startupaccess::storedMode(ws::Settings::filePath()), u"direct"_s);
        QVERIFY(!needsElevation(restarted.indexAccess, true, true, false));
        QVERIFY(!needsElevation(restarted.indexAccess, false, false, false));
        QVERIFY(!needsElevation(restarted.indexAccess, true, false, true));
        for (const auto mode : {u"auto", u"service", u"walk"})
            QVERIFY(!needsElevation(mode, true, false, false));
        const QStringList arguments {u"--background"_s, u"--profile"_s, u"F:\\用户资料\\Win顺"_s,
            u"--query"_s, u"report \"draft\""_s, u"--settings"_s, u"--settings-at"_s, u"indexAccess"_s};
        const auto fallback = ws::startupaccess::fallbackArguments(arguments);
        QCOMPARE(fallback.sliced(0, arguments.size()), arguments);
        QCOMPARE(fallback.last(), ws::startupaccess::unelevatedOnce);
        QCOMPARE(fallback.size(), arguments.size() + 1);
        restarted.load();
        QCOMPARE(restarted.indexAccess, u"direct"_s); // declining once does not change the next launch
        QVERIFY(needsElevation(restarted.indexAccess, true, false, false));
    }

    void panelHotkeyPreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(settings.panelHotkey.isEmpty());
        settings.hotkey = u"Alt+Space"_s;
        settings.panelHotkey = u"Ctrl+Alt+F"_s;
        QVERIFY(settings.saveChecked());
        ws::Settings restored;
        restored.load();
        QCOMPARE(restored.panelHotkey, u"Ctrl+Alt+F"_s);
        QCOMPARE(restored.hotkey, u"Alt+Space"_s);
        restored.panelHotkey.clear();
        QVERIFY(restored.saveChecked());
        settings.load();
        QVERIFY(settings.panelHotkey.isEmpty());
        QCOMPARE(settings.hotkey, u"Alt+Space"_s);
    }

    void settingsHotkeyPreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(settings.settingsHotkey.isEmpty());
        settings.hotkey = u"Alt+Space"_s;
        settings.panelHotkey = u"Ctrl+Alt+F"_s;
        settings.settingsHotkey = u"Alt+X"_s;
        QVERIFY(settings.globalHotkeys().contains(u"Alt+X"_s));
        QVERIFY(settings.saveChecked());
        ws::Settings restored;
        restored.load();
        QCOMPARE(restored.settingsHotkey, u"Alt+X"_s);
        QCOMPARE(restored.panelHotkey, u"Ctrl+Alt+F"_s);
        QCOMPARE(restored.hotkey, u"Alt+Space"_s);
        restored.settingsHotkey.clear();
        QVERIFY(restored.saveChecked());
        settings.load();
        QVERIFY(settings.settingsHotkey.isEmpty());
        QCOMPARE(settings.panelHotkey, u"Ctrl+Alt+F"_s);
        QCOMPARE(settings.hotkey, u"Alt+Space"_s);
    }

    void openModePreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.openMode, u"box"_s);
        QCOMPARE(settings.autoPanelForContent, false);
        settings.openMode = u"fullscreen"_s;
        settings.autoPanelForContent = true;
        QVERIFY(settings.saveChecked());
        ws::Settings restored;
        restored.load();
        QCOMPARE(restored.openMode, u"fullscreen"_s);
        QCOMPARE(restored.autoPanelForContent, true);
        {
            QSettings raw(ws::Settings::filePath(), QSettings::IniFormat);
            raw.setValue(u"Launcher/OpenMode"_s, u"bogus"_s);
            raw.sync();
        }
        restored.load();
        QCOMPARE(restored.openMode, u"box"_s);
    }

    // A plugin command's own shortcut (GitHub #466): kept with the plugin's
    // section as Hotkey.<command>, only while set; those of the plugins
    // that are on are the ones to register.
    void commandHotkeyPreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(settings.commandHotkeys().isEmpty());
        ws::PluginConfig& on = settings.pluginConfig(u"winshun.bookmarks"_s);
        on.enabled = true;
        on.hotkeys = {{u"bookmarks"_s, u"Ctrl+Alt+B"_s}, {u"history"_s, u"Alt+H"_s}};
        ws::PluginConfig& off = settings.pluginConfig(u"winshun.translate"_s);
        off.hotkeys = {{u"tr"_s, u"Ctrl+Alt+T"_s}};
        QVERIFY(settings.saveChecked());
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            QCOMPARE(ini.value(u"Plugin.winshun.bookmarks/Hotkey.bookmarks"_s).toString(), u"Ctrl+Alt+B"_s);
        }

        ws::Settings restored;
        restored.load();
        QCOMPARE(restored.plugin(u"winshun.bookmarks")->hotkeys, on.hotkeys);
        QCOMPARE(restored.plugin(u"winshun.translate")->hotkeys, off.hotkeys); // kept while the plugin is off
        const QList<ws::Settings::CommandHotkey> wanted {
            {u"winshun.bookmarks"_s, u"bookmarks"_s, u"Ctrl+Alt+B"_s}, {u"winshun.bookmarks"_s, u"history"_s, u"Alt+H"_s}};
        QCOMPARE(restored.commandHotkeys(), wanted);

        // Cleared: gone from the file, not kept as an empty value; one typed
        // into the file with spaces around it is read without them.
        restored.pluginConfig(u"winshun.bookmarks"_s).hotkeys.removeFirst();
        QVERIFY(restored.saveChecked());
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            QVERIFY(!ini.contains(u"Plugin.winshun.bookmarks/Hotkey.bookmarks"_s));
            ini.setValue(u"Plugin.winshun.bookmarks/Hotkey.history"_s, u" Alt+J "_s);
            ini.setValue(u"Plugin.winshun.bookmarks/Hotkey.bookmarks"_s, QString());
        }
        settings.load();
        const QList<std::pair<QString, QString>> kept {{u"history"_s, u"Alt+J"_s}};
        QCOMPARE(settings.plugin(u"winshun.bookmarks")->hotkeys, kept);
    }

    void trayClickActionPreferences()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.trayLeftAction, u"launcher"_s);
        QCOMPARE(settings.trayMiddleAction, u"settings"_s);
        for (const QString& action : {u"launcher"_s, u"panel"_s, u"clipboard"_s, u"settings"_s,
                 u"screenshots"_s, u"pause_clipboard"_s, u"none"_s,
                 ws::doubletap::encode(u"winshun.capture"_s, u"F1"_s)}) {
            QVERIFY(ws::trayaction::valid(action));
            settings.trayLeftAction = action;
            settings.trayMiddleAction = action;
            QVERIFY(settings.saveChecked());
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.trayLeftAction, action);
            QCOMPARE(restored.trayMiddleAction, action);
        }
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Taskbar/TrayLeftAction"_s, u"bogus"_s);
            ini.setValue(u"Taskbar/TrayMiddleAction"_s, u"plugin:../bad/F1"_s);
            ini.sync();
        }
        settings.load();
        QCOMPARE(settings.trayLeftAction, u"launcher"_s);
        QCOMPARE(settings.trayMiddleAction, u"settings"_s);
    }

    void folderMenuInlineCounts()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.folderMenuFavoritesInline, 0);
        QCOMPARE(settings.folderMenuRecentInline, 0);
        QCOMPARE(settings.folderMenuWindowsInline, 0);
        settings.folderMenuFavoritesInline = ws::Settings::kFolderMenuInlineAll;
        settings.folderMenuRecentInline = 3;
        settings.folderMenuWindowsInline = 20;
        QVERIFY(settings.saveChecked());
        ws::Settings restored;
        restored.load();
        QCOMPARE(restored.folderMenuFavoritesInline, ws::Settings::kFolderMenuInlineAll);
        QCOMPARE(restored.folderMenuRecentInline, 3);
        QCOMPARE(restored.folderMenuWindowsInline, 20);
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Launcher/FolderMenuFavoritesInline"_s, 99);
            ini.setValue(u"Launcher/FolderMenuRecentInline"_s, -2);
            ini.setValue(u"Launcher/FolderMenuWindowsInline"_s, u"all"_s);
        }
        restored.load();
        QCOMPARE(restored.folderMenuFavoritesInline, 20);
        QCOMPARE(restored.folderMenuRecentInline, 0);
        QCOMPARE(restored.folderMenuWindowsInline, ws::Settings::kFolderMenuInlineAll);
    }

    void garbledBackupFolder() // GitHub #346
    {
        if (::GetACP() != 936)
            QSKIP("the garbling is that of the GBK code page");
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        const QString real = QDir::toNativeSeparators(profile.filePath(u"tourbox预设/Winshun设置备份"_s));
        QVERIFY(QDir().mkpath(real));
        const QByteArray utf8 = real.toUtf8(); // as a program that read it in GBK had it
        QString garbled(::MultiByteToWideChar(936, 0, utf8.constData(), int(utf8.size()), nullptr, 0), Qt::Uninitialized);
        ::MultiByteToWideChar(936, 0, utf8.constData(), int(utf8.size()), reinterpret_cast<LPWSTR>(garbled.data()),
            int(garbled.size()));
        QVERIFY(garbled != real);
        QSettings(settled(ws::Settings::filePath()), QSettings::IniFormat).setValue(u"Backup/Folder"_s, garbled);
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.backupFolder, real);
    }

    // 自动更新插件 apart from 自动检查更新 (0.56.0): unset, it is what the one
    // switch for both was, so that someone who turned that off stays off.
    void pluginAutoUpdateFollowsTheOldSwitchOnce()
    {
        for (const bool before : {true, false}) {
            QTemporaryDir profile;
            QVERIFY(profile.isValid());
            ws::Settings::useProfile(profile.path());
            QSettings(settled(ws::Settings::filePath()), QSettings::IniFormat).setValue(u"Update/Automatic"_s, before);
            ws::Settings settings;
            settings.load();
            QCOMPARE(settings.autoUpdate, before);
            QCOMPARE(settings.pluginAutoUpdate, before);
            settings.autoUpdate = !before; // apart from now on
            QVERIFY(settings.saveChecked());
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.autoUpdate, !before);
            QCOMPARE(restored.pluginAutoUpdate, before);
        }
        QTemporaryDir fresh;
        QVERIFY(fresh.isValid());
        ws::Settings::useProfile(fresh.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(settings.autoUpdate && settings.pluginAutoUpdate);
    }

    // GitHub #722: the notification of a new version is asked for, not given.
    void updateNotificationIsOptIn()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(!settings.updateNotify);
        settings.updateNotify = true;
        QVERIFY(settings.saveChecked());
        ws::Settings restored;
        restored.load();
        QVERIFY(restored.updateNotify);
    }

    void uiFontPreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(settings.uiFont.isEmpty());
        for (const QString& family : {u"Microsoft YaHei UI"_s, u"未安装的字体"_s, QString()}) {
            settings.uiFont = family;
            QVERIFY(settings.saveChecked());
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.uiFont, family); // portable profiles keep the user's choice on another PC
        }
    }

    void keyboardHints()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(settings.shortcutHelp);
        QVERIFY(settings.footerHints);
        for (const bool help : {false, true}) {
            for (const bool footer : {false, true}) {
                settings.shortcutHelp = help;
                settings.footerHints = footer;
                settings.save();
                ws::Settings restored;
                restored.load();
                QCOMPARE(restored.shortcutHelp, help);
                QCOMPARE(restored.footerHints, footer);
            }
        }
    }

    void retiredExteriorLogoSetting_data()
    {
        QTest::addColumn<bool>("oldValue");
        QTest::newRow("previously-shown") << true;
        QTest::newRow("previously-hidden") << false;
    }

    void retiredExteriorLogoSetting()
    {
        QFETCH(bool, oldValue);
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        {
            QSettings old(settled(ws::Settings::filePath()), QSettings::IniFormat);
            old.setValue(u"Appearance/SearchLogo"_s, oldValue);
            old.setValue(u"Appearance/TaskbarIcon"_s, u"mono"_s);
        }
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.taskbarIcon, u"mono"_s);
        QVERIFY(settings.saveChecked());
        QSettings saved(settled(ws::Settings::filePath()), QSettings::IniFormat);
        QVERIFY(!saved.contains(u"Appearance/SearchLogo"_s));
        QCOMPARE(saved.value(u"Appearance/TaskbarIcon"_s).toString(), u"mono"_s);
    }

    void webPluginMigration()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        {
            QSettings old(settled(ws::Settings::filePath()), QSettings::IniFormat);
            old.setValue(u"WebSearch/Defaults"_s, ws::kWebDefaultsVersion);
            old.setValue(u"WebSearch/Suggestions"_s, false);
            old.beginWriteArray(u"WebSearch"_s, 1);
            old.setArrayIndex(0);
            old.setValue(u"Keyword"_s, u"my"_s);
            old.setValue(u"Name"_s, u"我的网站"_s);
            old.setValue(u"Url"_s, u"https://example.test/?q=%s"_s);
            old.setValue(u"Home"_s, u"https://example.test/home"_s);
            old.setValue(u"Icon"_s, u"0123456789abcdef.png"_s);
            old.setValue(u"Suggest"_s, QString());
            old.endArray();
            old.setValue(u"Plugin.winshun.web/Enabled"_s, true);
            old.setValue(u"Plugin.winshun.web/Keyword.gh"_s, u"code"_s);
            old.setValue(u"Plugin.winshun.web/Keyword.yt"_s, QString());
            old.setValue(u"Plugin.winshun.web/Keyword.bd"_s, u"MY"_s); // The built-in retains this word.
            old.sync();
        }
        ws::Settings migrated;
        migrated.load();
        QVERIFY(migrated.plugin(ws::webplugin::kId)->enabled);
        QCOMPARE(migrated.webShortcuts.first().keyword, u"my"_s);
        QCOMPARE(migrated.webShortcuts.first().icon, u"0123456789abcdef.png"_s);
        QCOMPARE(migrated.webShortcuts.first().home, u"https://example.test/home"_s);
        QVERIFY(migrated.webShortcuts.first().suggest.isEmpty());
        QVERIFY(!migrated.webSuggestions);
        QVERIFY(ws::typedKeyword(migrated.webShortcuts, u"code WinShun").has_value());
        QVERIFY(!ws::typedKeyword(migrated.webShortcuts, u"gh WinShun").has_value());
        QVERIFY(!ws::typedKeyword(migrated.webShortcuts, u"yt WinShun").has_value());
        QCOMPARE(std::count_if(migrated.webShortcuts.cbegin(), migrated.webShortcuts.cend(), [](const auto& s) {
            return s.keyword.compare(u"my", Qt::CaseInsensitive) == 0;
        }), 1);
        QVERIFY(migrated.saveChecked());
        ws::Settings again;
        again.load();
        QCOMPARE(again.webShortcuts, migrated.webShortcuts);
        QVERIFY(!again.webSuggestions);
        QVERIFY(again.webBrowser.isEmpty()); // Windows' default browser
        again.webBrowser = u"C:/Program Files/Mozilla Firefox/firefox.exe"_s;
        QVERIFY(again.saveChecked());
        ws::Settings browser;
        browser.load();
        QCOMPARE(browser.webBrowser, QDir::toNativeSeparators(again.webBrowser)); // as Windows writes it
        QCOMPARE(browser.webShortcuts, migrated.webShortcuts);
        // Disabling and deleting every website are both intentional, persistent choices.
        again.pluginConfig(ws::webplugin::kId.toString()).enabled = false;
        again.webShortcuts.clear();
        QVERIFY(again.saveChecked());
        ws::Settings disabled;
        disabled.load();
        QVERIFY(!disabled.plugin(ws::webplugin::kId)->enabled);
        QVERIFY(disabled.webShortcuts.isEmpty());
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        QVERIFY(ini.contains(u"WebSearch/size"_s)); // Rollback source was not destroyed or re-imported.
        QVERIFY(ini.value(u"Plugins/WebSearchMigrated"_s).toBool());
    }

    void webPluginFreshProfile()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings fresh;
        fresh.load();
        QVERIFY(!fresh.plugin(ws::webplugin::kId)->enabled);
        QVERIFY(fresh.webShortcutsInUse().isEmpty());
        QVERIFY(!fresh.webShortcuts.isEmpty()); // Ready when installed/enabled.
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        QVERIFY(!ini.contains(u"WebSearch/size"_s));
        ws::Settings reopened;
        reopened.load();
        QVERIFY(!reopened.plugin(ws::webplugin::kId)->enabled);
        reopened.pluginConfig(ws::webplugin::kId.toString()).enabled = true;
        QCOMPARE(reopened.webShortcutsInUse(), reopened.webShortcuts);
        reopened.pluginConfig(ws::webplugin::kId.toString()).enabled = false;
        QVERIFY(reopened.webShortcutsInUse().isEmpty());
    }

    void webPluginCustomManifestMigration()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        const QString folder = profile.filePath(u"plugins/winshun.web"_s);
        QVERIFY(QDir().mkpath(folder));
        QFile manifest(folder + u"/plugin.json"_s);
        QVERIFY(manifest.open(QIODevice::WriteOnly));
        const auto command = QJsonObject {{u"id"_s, u"gh"_s}, {u"keyword"_s, u"old"_s}, {u"title"_s, u"自定义站点"_s},
            {u"run"_s, QJsonObject {{u"url"_s, u"https://private.test/search?q=%s"_s}, {u"home"_s, u"https://private.test/start"_s}}}};
        const QByteArray original = QJsonDocument(QJsonObject {{u"id"_s, u"winshun.web"_s}, {u"commands"_s, QJsonArray {command}}}).toJson();
        manifest.write(original);
        manifest.close();
        QSettings old(settled(ws::Settings::filePath()), QSettings::IniFormat);
        old.setValue(u"Plugin.winshun.web/Enabled"_s, true);
        old.setValue(u"Plugin.winshun.web/Keyword.gh"_s, u"custom"_s);
        old.sync();
        ws::Settings migrated;
        migrated.load();
        const auto match = ws::typedKeyword(migrated.webShortcuts, u"custom 汉字");
        QVERIFY(match);
        const auto& shortcut = migrated.webShortcuts[match->index];
        QCOMPARE(shortcut.url, u"https://private.test/search?q=%s"_s);
        QCOMPARE(shortcut.home, u"https://private.test/start"_s);
        QCOMPARE(shortcut.name, u"自定义站点"_s);
        QVERIFY(!ws::typedKeyword(migrated.webShortcuts, u"gh 汉字"));
        QVERIFY(manifest.open(QIODevice::ReadOnly));
        QCOMPARE(manifest.readAll(), original);
    }

    void onboardingLifecycle()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings fresh;
        fresh.load();
        QVERIFY(!fresh.onboardingComplete);
        // load() writes defaults, but an interrupted welcome is still pending.
        ws::Settings interrupted;
        interrupted.load();
        QVERIFY(!interrupted.onboardingComplete);
        interrupted.onboardingComplete = true;
        interrupted.onboardingCapturePending = true;
        QVERIFY(interrupted.saveChecked());
        ws::Settings completed;
        completed.load();
        QVERIFY(completed.onboardingComplete);
        QVERIFY(completed.onboardingCapturePending);
        completed.onboardingCapturePending = false;
        QVERIFY(completed.saveChecked());
        ws::Settings ready;
        ready.load();
        QVERIFY(!ready.onboardingCapturePending);
    }

    void onboardingExistingProfile()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        {
            QSettings legacy(settled(ws::Settings::filePath()), QSettings::IniFormat);
            legacy.setValue(u"Clipboard/Enabled"_s, true);
            legacy.setValue(u"Launcher/Hotkey"_s, u"Ctrl+Alt+F9"_s);
            legacy.setValue(u"Content/Index"_s, true);
            legacy.sync();
        }
        ws::Settings upgraded;
        upgraded.load();
        QVERIFY(upgraded.onboardingComplete);
        QVERIFY(upgraded.clipboard);
        QVERIFY(upgraded.contentIndex);
        QCOMPARE(upgraded.hotkey, u"Ctrl+Alt+F9"_s);
        // Prepared profiles and previews deliberately skip the first-run UI.
        QVERIFY(ws::Settings::defaults().onboardingComplete);
    }

    void settingsSaveFailure()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        // A directory cannot be atomically replaced by a settings file.
        QVERIFY(QDir().mkpath(ws::Settings::filePath()));
        QVERIFY(!ws::Settings::defaults().saveChecked());
    }

    void systemSwitchesMigration()
    {
        const QString id = u"winshun.switches"_s;
        {
            QTemporaryDir profile;
            QVERIFY(profile.isValid());
            ws::Settings::useProfile(profile.path());
            ws::Settings settings;
            settings.load();
            QVERIFY(!settings.plugin(id) || !settings.plugin(id)->enabled);
            settings.save();
            settings.load();
            QVERIFY(!settings.plugin(id) || !settings.plugin(id)->enabled);
        }
        for (const bool oldSearchSystem : {true, false}) {
            QTemporaryDir profile;
            QVERIFY(profile.isValid());
            ws::Settings::useProfile(profile.path());
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Results/SearchSystem"_s, oldSearchSystem);
            ini.sync();
            ws::Settings settings;
            settings.load();
            QVERIFY(settings.plugin(id));
            QCOMPARE(settings.plugin(id)->enabled, oldSearchSystem);
            QVERIFY(settings.plugin(id)->confirmed.contains(u"system:settings"_s));
            for (ws::PluginConfig& config : settings.plugins)
                if (config.id == id)
                    config.enabled = false;
            settings.save();
            settings.load();
            QVERIFY(!settings.plugin(id)->enabled);
        }
        {
            QTemporaryDir profile;
            QVERIFY(profile.isValid());
            ws::Settings::useProfile(profile.path());
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Plugin.winshun.switches/Enabled"_s, false);
            ini.sync();
            ws::Settings settings;
            settings.load();
            QVERIFY(settings.plugin(id));
            QVERIFY(!settings.plugin(id)->enabled);
        }
    }

    void englishOnOpen()
    {
        // Off unless set: the input method as the user left it (GitHub #201).
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(!settings.englishOnOpen);
        settings.englishOnOpen = true;
        settings.save();
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        QCOMPARE(ini.value(u"Launcher/EnglishOnOpen"_s).toBool(), true);
        ws::Settings restored;
        restored.load();
        QVERIFY(restored.englishOnOpen);
        ini.setValue(u"Launcher/EnglishOnOpen"_s, false);
        ini.sync();
        restored.load();
        QVERIFY(!restored.englishOnOpen);

        // What it sets, and when it is still the user's untouched state.
        using ws::win::InputMode;
        const InputMode chinese {.open = true, .conversion = IME_CMODE_NATIVE | IME_CMODE_SYMBOL, .sentence = 8};
        const InputMode letters = ws::win::lettersMode(chinese);
        QVERIFY(!letters.open);
        QCOMPARE(letters.conversion, DWORD {IME_CMODE_SYMBOL});
        QCOMPARE(letters.sentence, DWORD {8});
        QVERIFY(ws::win::sameLetters(letters, {.open = false, .conversion = IME_CMODE_ROMAN, .sentence = 0}));
        QVERIFY(!ws::win::sameLetters(letters, {.open = true, .conversion = IME_CMODE_SYMBOL, .sentence = 8}));
        QVERIFY(!ws::win::sameLetters(letters, {.open = false, .conversion = IME_CMODE_NATIVE, .sentence = 8}));
        QVERIFY(!ws::win::lettersMode({.open = true, .conversion = IME_CMODE_FULLSHAPE}).open);
        QCOMPARE(ws::win::lettersMode({.open = true, .conversion = IME_CMODE_FULLSHAPE}).conversion, DWORD {0});

        // WeChat's input method, as read in the box (the native bit does not
        // follow Shift): every opening switches, whatever it reads.
        const auto opening = [](const InputMode& before) {
            const InputMode after = ws::win::lettersMode(before); // what switchToLetters sets
            return std::pair {after, !ws::win::sameLetters(after, before)};
        };
        const auto [first, firstChanged] = opening({.open = true, .conversion = IME_CMODE_NATIVE});
        QVERIFY(firstChanged);
        QCOMPARE(first, (InputMode {.open = false, .conversion = 0}));
        const InputMode shifted {.open = true, .conversion = 0}; // Chinese again by Shift in the box
        QVERIFY(!ws::win::sameLetters(shifted, first)); // the user's: not put back on closing
        const auto [second, secondChanged] = opening(shifted); // the next opening
        QVERIFY(secondChanged);
        QCOMPARE(second, (InputMode {.open = false, .conversion = 0}));
        QVERIFY(!opening({.open = false, .conversion = 0}).second); // English already: nothing to put back

        // Cold first-boot TSF desync and post-open settle guard merge semantics.
        QVERIFY(!ws::win::needsLettersSwitch({.open = false, .conversion = IME_CMODE_SYMBOL}));
        QVERIFY(ws::win::needsLettersSwitch({.open = true, .conversion = 0}));
        QVERIFY(ws::win::needsLettersSwitch({.open = false, .conversion = IME_CMODE_NATIVE}));
        QVERIFY(ws::win::needsLettersSwitch({.open = false, .conversion = IME_CMODE_FULLSHAPE}));

        // IMM32 reads English at t=0 while TSF compartment already reports Chinese: combined view catches it.
        const InputMode desynced = ws::win::combineInputMode(
            {.open = false, .conversion = IME_CMODE_SYMBOL, .sentence = 4},
            true,
            DWORD {IME_CMODE_NATIVE | IME_CMODE_SYMBOL});
        QVERIFY(desynced.open);
        QCOMPARE(desynced.conversion, DWORD {IME_CMODE_NATIVE | IME_CMODE_SYMBOL});
        QCOMPARE(desynced.sentence, DWORD {4});
        QVERIFY(ws::win::needsLettersSwitch(desynced));

        // Initial t=0 switch saw cold uninitialized context (changed=false);
        // 40 ms later cold TSF pushed Chinese and settle guard re-switched (changed=true).
        // Merging records the true Chinese before-state so hiding restores it.
        const HIMC fakeContext = reinterpret_cast<HIMC>(static_cast<std::uintptr_t>(0x1234));
        const ws::win::LettersSwitch coldInitial {
            .context = fakeContext,
            .changed = false,
            .before = {.open = false, .conversion = 0},
            .after = {.open = false, .conversion = 0},
        };
        const ws::win::LettersSwitch asyncChinese {
            .context = fakeContext,
            .changed = true,
            .before = {.open = true, .conversion = IME_CMODE_NATIVE},
            .after = {.open = false, .conversion = 0},
            .tsfBeforeConversion = DWORD {IME_CMODE_NATIVE},
        };
        const ws::win::LettersSwitch mergedCold = ws::win::mergeLettersSwitch(coldInitial, asyncChinese);
        QVERIFY(mergedCold.changed);
        QCOMPARE(mergedCold.before, asyncChinese.before);
        QCOMPARE(mergedCold.tsfBeforeConversion, std::optional<DWORD> {IME_CMODE_NATIVE});

        // If t=0 already recorded a real before-state, a later settle retry keeps that original before-state.
        const ws::win::LettersSwitch warmInitial {
            .context = fakeContext,
            .changed = true,
            .before = {.open = true, .conversion = IME_CMODE_NATIVE | IME_CMODE_SYMBOL, .sentence = 8},
            .after = {.open = false, .conversion = IME_CMODE_SYMBOL, .sentence = 8},
            .tsfBeforeConversion = DWORD {IME_CMODE_NATIVE | IME_CMODE_SYMBOL},
        };
        const ws::win::LettersSwitch mergedWarm = ws::win::mergeLettersSwitch(warmInitial, asyncChinese);
        QVERIFY(mergedWarm.changed);
        QCOMPARE(mergedWarm.before, warmInitial.before);
        QCOMPARE(mergedWarm.tsfBeforeConversion, warmInitial.tsfBeforeConversion);

        // First activation after boot uses a wider bounded settle schedule than warm openings.
        const auto firstSched = ws::win::lettersSettleSchedule(true);
        const auto warmSched = ws::win::lettersSettleSchedule(false);
        QVERIFY(!firstSched.empty() && !warmSched.empty());
        int firstTotal = 0;
        for (int ms : firstSched)
            firstTotal += ms;
        int warmTotal = 0;
        for (int ms : warmSched)
            warmTotal += ms;
        QVERIFY(firstTotal > warmTotal);
        QVERIFY(firstTotal <= 650);
        QVERIFY(warmTotal <= 200);
    }

    void explorerTypingFrame() // GitHub #556: the frame over Explorer's selected file can be turned off, and stays off
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(settings.explorerTypingFrame); // on by default, as since #548
        settings.explorerTypingFrame = false;
        settings.save();
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        QCOMPARE(ini.value(u"Launcher/ExplorerTypingFrame"_s).toBool(), false);
        ws::Settings restored;
        restored.load();
        QVERIFY(!restored.explorerTypingFrame);
        settings.explorerTypingFrame = true;
        settings.save();
        restored.load();
        QVERIFY(restored.explorerTypingFrame);
    }

    void explorerPinPicture()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(settings.explorerPinPicture);
        settings.explorerPinPicture = false;
        settings.save();
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        QCOMPARE(ini.value(u"Launcher/ExplorerPinPicture"_s).toBool(), false);
        ws::Settings restored;
        restored.load();
        QVERIFY(!restored.explorerPinPicture);
        settings.explorerPinPicture = true;
        settings.save();
        restored.load();
        QVERIFY(restored.explorerPinPicture);

        // 挂到晾衣绳 under it: a switch of its own, on by default.
        QVERIFY(settings.explorerHangPicture);
        settings.explorerHangPicture = false;
        settings.save();
        QCOMPARE(QSettings(settled(ws::Settings::filePath()), QSettings::IniFormat).value(u"Launcher/ExplorerHangPicture"_s).toBool(), false);
        restored.load();
        QVERIFY(!restored.explorerHangPicture);
        QVERIFY(restored.explorerPinPicture);

        // The pictures 贴到屏幕 is on: in the launcher, the clipboard history and Explorer alike.
        for (const QString& ok : {
                 u"C:\\img\\a.png"_s,
                 u"C:\\img\\photo.JPG"_s,
                 u"C:\\Users\\ZHAO\\临时文件\\123\\图 (三方).webp"_s,
                 u"D:/shots/sample.WEBP"_s,
                 u"D:\\phone\\IMG_001.heic"_s,
                 u"D:\\phone\\IMG_002.heif"_s,
                 u"D:\\web\\banner.avif"_s,
                 u"D:\\scan\\page.tiff"_s,
                 u"D:\\app\\app.ico"_s,
                 u"D:\\photo\\old.jfif"_s,
             }) {
            QVERIFY2(ws::isPinnablePicture(ok), qPrintable(ok));
        }
        for (const QString& bad : {
                 u"C:\\img\\vector.svg"_s,
                 u"C:\\img\\design.psd"_s,
                 u"C:\\img\\note.txt"_s,
                 u"C:\\img\\fake.png.txt"_s,
                 u"C:\\dir.png\\readme"_s,
                 u"C:\\img\\noext"_s,
                 u"C:\\img\\trailingdot."_s,
             }) {
            QVERIFY2(!ws::isPinnablePicture(bad), qPrintable(bad));
        }
        // Explorer's entry is one verb per extension (ShellMenu.cpp), which the
        // uninstaller takes away by a list of its own: the same extensions.
        QFile script(QStringLiteral(WINSHUN_INSTALLER_SCRIPT));
        QVERIFY2(script.open(QIODevice::ReadOnly), qPrintable(script.fileName()));
        const QString text = QString::fromUtf8(script.readAll());
        const qsizetype from = text.indexOf(u"Pictures := StringSplit('");
        QVERIFY2(from >= 0, "the uninstaller's picture extensions are not where they were");
        const qsizetype start = from + QStringView(u"Pictures := StringSplit('").size();
        const QStringList uninstalled = text.sliced(start, text.indexOf(u'\'', start) - start).split(u',');
        QStringList pinned;
        for (const QStringView extension : ws::kPinnablePictureExtensions)
            pinned.append(extension.toString());
        QCOMPARE(uninstalled, pinned);
        QVERIFY2(text.contains(u"'\\shell\\WinShun.PinPictureLine'"), "the uninstaller leaves 挂到晾衣绳 behind");
    }

    void letterJumpOnOpenDelay()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        QCOMPARE(settings.letterJumpOnOpenDelayMs, 0);
        settings.load();
        QCOMPARE(settings.letterJumpOnOpenDelayMs, 0);
        for (const int delayMs : {1000, 5000, 0}) {
            settings.letterJumpOnOpenDelayMs = delayMs;
            QVERIFY(settings.saveChecked());
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            QCOMPARE(ini.value(u"Results/LetterJumpOnOpenDelayMs"_s).toInt(), delayMs);
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.letterJumpOnOpenDelayMs, delayMs);
        }
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        const struct {
            int stored;
            int expected;
        } cases[] = {{-1, 0}, {5001, 5000}};
        for (const auto& value : cases) {
            ini.setValue(u"Results/LetterJumpOnOpenDelayMs"_s, value.stored);
            ini.sync();
            settings.load();
            QCOMPARE(settings.letterJumpOnOpenDelayMs, value.expected);
        }
    }

    void startListOptions()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.recentItems, 5);
        QVERIFY(settings.favoritesOnStart);
        settings.recentItems = 20;
        settings.favoritesOnStart = false;
        settings.save();
        ws::Settings restored;
        restored.load();
        QCOMPARE(restored.recentItems, 20);
        QVERIFY(!restored.favoritesOnStart);
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        for (const int invalid : {-1, 0, 10000}) {
            ini.setValue(u"Results/RecentItems"_s, invalid);
            ini.sync();
            restored.load();
            QCOMPARE(restored.recentItems, std::clamp(invalid, 1, 200));
        }
    }

    // The row of apps in the box opened from the taskbar: which apps, and the ones taken out of it.
    void homeAppsOptions()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.homeApps, u"frequent"_s);
        QVERIFY(settings.homeAppsHidden.isEmpty());
        settings.save();
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            QVERIFY(!ini.contains(u"Results/HomeAppsHidden"_s)); // nothing in the file for those who never used it
        }
        const QStringList hidden {uR"(shell:AppsFolder\Microsoft.WindowsCalculator_8wekyb3d8bbwe!App)"_s, uR"(D:\工具\便携 程序.exe)"_s};
        for (const QString& choice : {u"favorites"_s, u"none"_s, u"frequent"_s}) {
            settings.homeApps = choice;
            settings.homeAppsHidden = hidden;
            settings.save();
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.homeApps, choice);
            QCOMPARE(restored.homeAppsHidden, hidden);
        }
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        for (const auto& [written, read] : {std::pair {u" Favorites "_s, u"favorites"_s}, std::pair {u"NONE"_s, u"none"_s},
                 std::pair {u"all"_s, u"frequent"_s}, std::pair {QString(), u"frequent"_s}}) {
            ini.setValue(u"Results/HomeApps"_s, written);
            ini.sync();
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.homeApps, read);
        }
    }

    void searchBoxRows()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.maxRows, 8);
        settings.maxRows = 14;
        settings.save();
        ws::Settings restored;
        restored.load();
        QCOMPARE(restored.maxRows, 14);
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        for (const int invalid : {-1, 0, 3, 21, 10000}) {
            ini.setValue(u"Appearance/MaxRows"_s, invalid);
            ini.sync();
            restored.load();
            QCOMPARE(restored.maxRows, std::clamp(invalid, 4, 20));
        }
        // The favorites' lines as icons (feedback 2026-11-28): 1..10.
        for (const int invalid : {-1, 0, 11, 10000}) {
            ini.setValue(u"Results/FavoriteTileLines"_s, invalid);
            ini.sync();
            restored.load();
            QCOMPARE(restored.favoriteTileLines, std::clamp(invalid, 1, 10));
        }
    }

    void clipboardOpeningPosition()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.clipboardOpenAt, u"caret"_s);
        QVERIFY(!settings.clipboardPauseInFullScreen);
        for (const QString& at : {u"pointer"_s, u"last"_s, u"caret"_s}) {
            settings.clipboardOpenAt = at;
            settings.clipboardPauseInFullScreen = at != u"caret";
            settings.save();
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.clipboardOpenAt, at);
            QCOMPARE(restored.clipboardPauseInFullScreen, at != u"caret");
        }
        // Clipboard/AtPointer, the switch until 0.37: on opens by the pointer;
        // an unknown place is by the caret (GitHub #376).
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.remove(u"Clipboard/OpenAt"_s);
            ini.setValue(u"Clipboard/AtPointer"_s, true);
        }
        ws::Settings migrated;
        migrated.load();
        QCOMPARE(migrated.clipboardOpenAt, u"pointer"_s);
        migrated.save();
        QVERIFY(!QSettings(settled(ws::Settings::filePath()), QSettings::IniFormat).contains(u"Clipboard/AtPointer"_s));
        QSettings(settled(ws::Settings::filePath()), QSettings::IniFormat).setValue(u"Clipboard/OpenAt"_s, u"somewhere"_s);
        ws::Settings unknown;
        unknown.load();
        QCOMPARE(unknown.clipboardOpenAt, u"caret"_s);
    }

    // The tab the clipboard opens on (GitHub #404): 全部 unless chosen; a
    // tab's key kept, written in any case; anything else is 全部.
    void clipboardOpenTab()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.clipboardOpenTab, u"all"_s);
        for (const QString& tab : {u"last"_s, u"text"_s, u"pinned"_s, u"group:42"_s, u"all"_s}) {
            settings.clipboardOpenTab = tab;
            settings.save();
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.clipboardOpenTab, tab);
        }
        const auto read = [](const QString& written) {
            QSettings(settled(ws::Settings::filePath()), QSettings::IniFormat).setValue(u"Clipboard/OpenTab"_s, written);
            ws::Settings s;
            s.load();
            return s.clipboardOpenTab;
        };
        QCOMPARE(read(u" Group:7 "_s), u"group:7"_s);
        QCOMPARE(read(u"Links"_s), u"links"_s);
        for (const QString& wrong : {u"group:"_s, u"group:0"_s, u"group:-3"_s, u"groups"_s, u"上次"_s, QString()})
            QCOMPARE(read(wrong), u"all"_s);
    }

    // 在终端中打开 (GitHub #386): the command prompt unless chosen; a choice
    // and its own command line kept; an unknown one is the command prompt.
    void terminalChoice()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.terminal, u"cmd"_s);
        QVERIFY(settings.terminalCommand.isEmpty());
        settings.terminal = u"custom"_s;
        settings.terminalCommand = uR"(C:\msys64\msys2_shell.cmd -ucrt64 -here)"_s;
        settings.save();
        ws::Settings restored;
        restored.load();
        QCOMPARE(restored.terminal, u"custom"_s);
        QCOMPARE(restored.terminalCommand, uR"(C:\msys64\msys2_shell.cmd -ucrt64 -here)"_s);
        QSettings(settled(ws::Settings::filePath()), QSettings::IniFormat).setValue(u"Results/Terminal"_s, u"PWSH"_s);
        ws::Settings cased;
        cased.load();
        QCOMPARE(cased.terminal, u"pwsh"_s);
        QSettings(settled(ws::Settings::filePath()), QSettings::IniFormat).setValue(u"Results/Terminal"_s, u"fish"_s);
        ws::Settings unknown;
        unknown.load();
        QCOMPARE(unknown.terminal, u"cmd"_s);
    }

    // 界面大小: four steps, kept as written (密集 is the one line per result, GitHub #352);
    // an unknown name is 标准.
    void uiSize()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.uiSize, u"standard"_s);
        for (const QString size : {u"dense"_s, u"compact"_s, u"roomy"_s, u"standard"_s}) {
            settings.uiSize = size;
            settings.save();
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.uiSize, size);
        }
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Appearance/UiSize"_s, u"huge"_s);
        }
        ws::Settings invalid;
        invalid.load();
        QCOMPARE(invalid.uiSize, u"standard"_s);

        using ws::uisize::Size;
        QVERIFY(ws::uisize::parse(u"dense") == Size::Dense);
        QVERIFY(ws::uisize::parse(u"compact") == Size::Compact);
        QVERIFY(ws::uisize::parse(u"roomy") == Size::Roomy);
        QVERIFY(ws::uisize::parse(u"huge") == Size::Standard);
        // The search field is as high as UiScale.qml's 密集; the dialog bar keeps 紧凑's rows.
        QCOMPARE(ws::uisize::metrics(u"dense").header, 44);
        QCOMPARE(ws::uisize::metrics(u"dense").barHeight, ws::uisize::metrics(u"compact").barHeight);
        QCOMPARE(ws::uisize::metrics(u"dense").barRow, ws::uisize::metrics(u"compact").barRow);
        QCOMPARE(ws::uisize::metrics(u"dense").askHeight, ws::uisize::metrics(u"compact").askHeight);

        // Validation, stepping (Ctrl++ / Ctrl+- / Ctrl+0) and feedback messages.
        QVERIFY(ws::uisize::isValid(u"dense"));
        QVERIFY(ws::uisize::isValid(u"compact"));
        QVERIFY(ws::uisize::isValid(u"standard"));
        QVERIFY(ws::uisize::isValid(u"roomy"));
        QVERIFY(!ws::uisize::isValid(u"huge"));
        QVERIFY(!ws::uisize::isValid(u"follow"));
        QCOMPARE(ws::uisize::fontStep(Size::Dense), 0);
        QCOMPARE(ws::uisize::fontStep(Size::Compact), 0);
        QCOMPARE(ws::uisize::fontStep(Size::Standard), 1);
        QCOMPARE(ws::uisize::fontStep(Size::Roomy), 2);

        const auto upFromStandard = ws::uisize::step(Size::Standard, +1);
        QCOMPARE(upFromStandard.size, Size::Roomy);
        QVERIFY(upFromStandard.changed && !upFromStandard.atLimit);
        QVERIFY(ws::uisize::feedback(upFromStandard, +1).contains(u"宽松"_s));

        const auto upAtMax = ws::uisize::step(Size::Roomy, +1);
        QCOMPARE(upAtMax.size, Size::Roomy);
        QVERIFY(!upAtMax.changed && upAtMax.atLimit);
        QVERIFY(ws::uisize::feedback(upAtMax, +1).contains(u"已是最大"_s));

        const auto downFromStandard = ws::uisize::step(Size::Standard, -1);
        QCOMPARE(downFromStandard.size, Size::Compact);
        QVERIFY(downFromStandard.changed && !downFromStandard.atLimit);
        const auto downToDense = ws::uisize::step(Size::Compact, -1);
        QCOMPARE(downToDense.size, Size::Dense);
        QVERIFY(downToDense.changed && !downToDense.atLimit);
        const auto downAtMin = ws::uisize::step(Size::Dense, -1);
        QCOMPARE(downAtMin.size, Size::Dense);
        QVERIFY(!downAtMin.changed && downAtMin.atLimit);
        QVERIFY(ws::uisize::feedback(downAtMin, -1).contains(u"已是最小"_s));

        const auto resetFromRoomy = ws::uisize::step(Size::Roomy, 0);
        QCOMPARE(resetFromRoomy.size, Size::Standard);
        QVERIFY(resetFromRoomy.changed && !resetFromRoomy.atLimit);
        QVERIFY(ws::uisize::feedback(resetFromRoomy, 0).contains(u"已恢复默认"_s));

        const auto resetAtStandard = ws::uisize::step(Size::Standard, 0);
        QCOMPARE(resetAtStandard.size, Size::Standard);
        QVERIFY(!resetAtStandard.changed && !resetAtStandard.atLimit);
        QVERIFY(ws::uisize::feedback(resetAtStandard, 0).contains(u"已是默认"_s));

        // Clipboard feedback copy.
        QVERIFY(ws::uisize::feedback({Size::Compact, true, false}, -1, true, false).contains(u"剪贴板大小"_s));
        QVERIFY(ws::uisize::feedback({Size::Roomy, true, false}, 0, true, true).contains(u"跟随界面大小"_s));
        QVERIFY(ws::uisize::feedback({Size::Standard, false, false}, 0, true, true).contains(u"已跟随界面大小"_s));
    }

    // 剪贴板大小: its own step, kept as written; unknown names fall back to following 界面大小.
    void clipboardUiSize()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.clipboardUiSize, u"follow"_s);
        for (const QString size : {u"dense"_s, u"compact"_s, u"standard"_s, u"roomy"_s, u"follow"_s}) {
            settings.clipboardUiSize = size;
            settings.save();
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.clipboardUiSize, size);
        }
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Clipboard/UiSize"_s, u"huge"_s);
        }
        ws::Settings invalid;
        invalid.load();
        QCOMPARE(invalid.clipboardUiSize, u"follow"_s);
    }

    void previewHotkey()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.previewHotkey, u"Alt+P"_s);
        for (const QString& key : {u"Space"_s, u"Ctrl+Shift+P"_s, u"F8"_s, QString()}) {
            settings.previewHotkey = key;
            settings.save();
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.previewHotkey, key);
        }
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        for (const QString& key : {u"P"_s, u"Enter"_s, u"Ctrl+C"_s, u"Ctrl+P"_s, u"Ctrl+J"_s, u"Alt+F4"_s, u"Shift+F10"_s}) {
            ini.setValue(u"Results/PreviewHotkey"_s, key);
            ini.sync();
            settings.load();
            QCOMPARE(settings.previewHotkey, u"Alt+P"_s);
        }
        ini.setValue(u"Results/PreviewHotkey"_s, u" ctrl + shift + p "_s);
        ini.sync();
        settings.load();
        QCOMPARE(settings.previewHotkey, u"Ctrl+Shift+P"_s);
        ini.remove(u"Results/PreviewHotkey"_s);
        ini.sync();
        settings.load();
        QCOMPARE(settings.previewHotkey, u"Alt+P"_s);
    }

    void revealHotkey()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings s;
        s.load();
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        const auto setting = u"Results/RevealHotkey"_s;
        ini.setValue(setting, u" ctrl + g "_s);
        ini.sync();
        s.load();
        QVERIFY(s.fileHotkeyTaken(u"Ctrl+G"_s)); // #937: dialog jump is in another window
        s.save();
        s.load();
        ini.sync();
        QCOMPARE(ini.value(setting).toString(), u"Ctrl+G"_s);
        for (const auto& key : {u"Ctrl+C"_s, u"Space"_s, u"Alt+P"_s, u"Alt+Q"_s, u"Alt+T"_s, QString()}) {
            ini.setValue(u"Results/OpenHotkey"_s, u"Alt+Q"_s);
            ini.setValue(u"Results/TerminalHotkey"_s, u"Alt+T"_s);
            ini.setValue(setting, key);
            ini.sync();
            s.load();
            s.save();
            s.load();
            ini.sync();
            QVERIFY2(ini.value(setting).toString().isEmpty(), qPrintable(key));
            QVERIFY(!s.fileHotkeyTaken(u"Ctrl+G"_s));
        }
    }

    void fileActionHotkeys()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings s;
        s.load();
        QVERIFY(s.terminalHotkey.isEmpty());
        s.terminalHotkey = u"alt+t"_s;
        s.openHotkey = u"Alt+Q"_s;
        s.resultPrograms = {{u"C:\\Program Files\\编辑器.exe"_s, u"alt+e"_s},
            {u"D:\\other.exe"_s, u"Alt+T"_s}, {u"D:\\x.exe"_s, u"Alt+E"_s},
            {u"C:\\y.exe"_s, u"Alt+P"_s}, {u"C:\\z.exe"_s, u"Alt+Q"_s}};
        s.save();
        ws::Settings restored;
        restored.load();
        QCOMPARE(restored.terminalHotkey, u"Alt+T"_s);
        QCOMPARE(restored.resultPrograms.size(), 5);
        QCOMPARE(restored.resultPrograms.first().path, s.resultPrograms.first().path);
        QCOMPARE(restored.resultPrograms.first().hotkey, u"Alt+E"_s);
        for (int i = 1; i < 5; ++i)
            QVERIFY(restored.resultPrograms[i].hotkey.isEmpty());
        restored.resultPrograms.clear();
        restored.save();
        s.load();
        QVERIFY(s.resultPrograms.isEmpty());
    }

    // GitHub #293: a second key for Enter; none by default, never Space,
    // nor the preview's.
    void openHotkey()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(settings.openHotkey.isEmpty());
        for (const QString& key : {u"Alt+Q"_s, u"F1"_s, u"Ctrl+Shift+O"_s, QString()}) {
            settings.openHotkey = key;
            settings.save();
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.openHotkey, key);
        }
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        for (const QString& key : {u"Space"_s, u"Shift+Space"_s, u"Q"_s, u"Enter"_s, u"Tab"_s, u"Ctrl+C"_s, u"Ctrl+1"_s, u"Alt+P"_s}) {
            ini.setValue(u"Results/OpenHotkey"_s, key); // Alt+P: the preview's
            ini.sync();
            settings.load();
            QVERIFY2(settings.openHotkey.isEmpty(), qPrintable(key));
        }
        ini.setValue(u"Results/OpenHotkey"_s, u" alt + q "_s);
        ini.sync();
        settings.load();
        QCOMPARE(settings.openHotkey, u"Alt+Q"_s);
        QCOMPARE(ws::previewkeys::normalizedOpen(u"Space"_s), QString());
        QCOMPARE(ws::previewkeys::normalizedOpen(u"alt+q"_s), u"Alt+Q"_s);
    }

    void previewShortcutRules()
    {
        using namespace ws::previewkeys;
        QVERIFY(allowed(u"Space"_s));
        QVERIFY(allowed(u"Alt+P"_s));
        QVERIFY(allowed(u"Ctrl+Shift+P"_s));
        QVERIFY(allowed(u"F8"_s));
        // The marks beside the letters are keys too: the ones the window has not taken.
        for (const QString& key : {u"Ctrl+]"_s, u"Alt+["_s, u"Ctrl+/"_s, u"Alt+;"_s, u"Ctrl+Alt+\\"_s, u"Alt+,"_s, u"Alt+."_s,
                 u"Alt+-"_s, u"Alt+="_s, u"Alt+'"_s})
            QVERIFY2(allowed(key), qPrintable(key));
        for (const QString& key : {u"Shift+Space"_s, u"Alt+Space"_s, u"P"_s, u"Shift+P"_s, u"Shift+1"_s, u"Shift+`"_s,
                 u"Ctrl+1"_s, u"Alt+1"_s, u"Ctrl+C"_s, u"Ctrl+Shift+C"_s, u"Ctrl+R"_s,
                 u"Ctrl+J"_s, u"Ctrl+K"_s, u"Ctrl+N"_s, u"Ctrl+P"_s, u"Ctrl+U"_s, u"Ctrl+D"_s, u"Ctrl+,"_s,
                 u"Ctrl+-"_s, u"Ctrl+="_s, u"Ctrl+Shift+="_s, // the window's zoom (SearchKeys.zoomIn / zoomOut)
                 u"Shift+]"_s, u"Shift+,"_s, // Shift alone with a mark: the capital sign the search box types
                 u"Alt+F4"_s, u"Shift+F10"_s, u"Meta+P"_s, u"Ctrl+P, Ctrl+O"_s,
                 u"Ctrl+Home"_s, u"Ctrl+Shift+End"_s, u"Ctrl+PageUp"_s, u"Ctrl+PageDown"_s})
            QVERIFY2(!allowed(key), qPrintable(key));
        const QKeySequence space(u"Space"_s);
        QVERIFY(matches(space, Qt::Key_Space, Qt::NoModifier));
        QVERIFY(matches(space, Qt::Key_Space, Qt::KeypadModifier));
        QVERIFY(!matches(space, Qt::Key_Space, Qt::ShiftModifier));
        QVERIFY(!matches(space, Qt::Key_Space, Qt::ControlModifier));
        QVERIFY(!matches(QKeySequence(), Qt::Key_Space, Qt::NoModifier));
        QVERIFY(matches(QKeySequence(u"Alt+P"_s), Qt::Key_P, Qt::AltModifier));
        QVERIFY(!matches(QKeySequence(u"Alt+P"_s), Qt::Key_P, Qt::AltModifier | Qt::ShiftModifier));
        // DialogBar (#836): Space previews on an empty box even with Alt+P; with
        // text typed, Space only previews when previewHotkey is Space and the
        // selection has moved (or a preview was opened).
        QVERIFY(spacePreviews(false, true, true, false));
        QVERIFY(spacePreviews(false, true, true, true));
        QVERIFY(!spacePreviews(false, true, false, false));
        QVERIFY(!spacePreviews(false, true, false, true));
        QVERIFY(spacePreviews(true, true, true, false));
        QVERIFY(!spacePreviews(true, true, false, false));
        QVERIFY(spacePreviews(true, true, false, true));
        // Launcher: Space previews only when previewHotkey is Space, either on
        // an empty box or once the selection has moved.
        QVERIFY(!spacePreviews(false, false, true, false));
        QVERIFY(!spacePreviews(false, false, false, true));
        QVERIFY(spacePreviews(true, false, true, false));
        QVERIFY(!spacePreviews(true, false, false, false));
        QVERIFY(spacePreviews(true, false, false, true));
    }

    void oneCommander()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.fileManager = u"onecommander"_s;
        settings.save();
        ws::Settings restored;
        restored.load();
        QCOMPARE(restored.fileManager, settings.fileManager);

        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        ini.setValue(u"Launcher/FileManager"_s, u" OneCommander "_s);
        ini.sync();
        restored.load();
        QCOMPARE(restored.fileManager, u"onecommander"_s);

        settings.fileManager = u"rustyfiles"_s;
        settings.save();
        restored.load();
        QCOMPARE(restored.fileManager, u"rustyfiles"_s);
        ini.setValue(u"Launcher/FileManager"_s, u" Rustyfiles "_s);
        ini.sync();
        restored.load();
        QCOMPARE(restored.fileManager, u"rustyfiles"_s);

        settings.fileManager = u"tessoa"_s;
        settings.save();
        restored.load();
        QCOMPARE(restored.fileManager, u"tessoa"_s);
        ini.setValue(u"Launcher/FileManager"_s, u" Tessoa "_s);
        ini.sync();
        restored.load();
        QCOMPARE(restored.fileManager, u"tessoa"_s);
        ini.setValue(u"Launcher/FileManager"_s, u"unknown"_s);
        ini.sync();
        restored.load();
        QCOMPARE(restored.fileManager, u"explorer"_s);

        QVERIFY(!restored.openInOriginTab);
        settings.openInOriginTab = true;
        settings.save();
        restored.load();
        QVERIFY(restored.openInOriginTab);
    }

    void everythingCompat() // GitHub #40: off unless asked for, kept once on
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(!settings.everythingCompat);
        settings.everythingCompat = true;
        settings.save();
        ws::Settings read;
        read.load();
        QVERIFY(read.everythingCompat);
    }

    void uriProtocol() // GitHub #358: winshun:// links are on unless turned off, and stay off
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(settings.uriProtocol);
        settings.uriProtocol = false;
        settings.save();
        ws::Settings read;
        read.load();
        QVERIFY(!read.uriProtocol);
    }

    // GitHub #655: a restart or an elevated start names the data folder with
    // --profile; the copy is still the portable one (清理并退出 stayed gone).
    void portableProfileIsTheDataFolderBesideTheProgram()
    {
        const QString data = u"D:\\Tools\\WinShun\\data"_s;
        QVERIFY(ws::Settings::isPortableProfile(data, data));
        QVERIFY(ws::Settings::isPortableProfile(u"d:/tools/winshun/data/"_s, data)); // case, separators, a trailing one
        QVERIFY(!ws::Settings::isPortableProfile(u"D:\\Tools\\WinShun\\data2"_s, data));
        QVERIFY(!ws::Settings::isPortableProfile(u"D:\\Other\\data"_s, data)); // a test run's own profile
        QVERIFY(!ws::Settings::isPortableProfile({}, data)); // an installed copy
        QVERIFY(!ws::Settings::isPortableProfile(data, {})); // no data folder beside the program
        QVERIFY(!ws::Settings::isPortableProfile({}, {}));
    }

    // GitHub #643: a portable copy is removed by deleting its folder, so a new
    // one adds nothing to Windows unless asked.
    void newPortableCopyAddsNothingToWindows()
    {
        const auto adds = [](const ws::Settings& s) {
            return QList<bool> {s.explorerMenu, s.explorerPinPicture, s.explorerHangPicture, s.uriProtocol};
        };
        const QList<bool> none {false, false, false, false};
        const QList<bool> all {true, true, true, true};
        const auto portable = qScopeGuard([] { ws::Settings::setRemovedByDeleting(false); });
        ws::Settings::setRemovedByDeleting(true);

        QTemporaryDir fresh;
        QVERIFY(fresh.isValid());
        ws::Settings::useProfile(fresh.path());
        ws::Settings first;
        first.load();
        QCOMPARE(adds(first), none);
        QCOMPARE(adds(ws::Settings::defaults()), none); // 恢复默认设置 too
        ws::Settings second; // nothing saved in between: loading alone has written to the ini by now
        second.load();
        QCOMPARE(adds(second), none);
        second.explorerMenu = true; // asked for: it stays
        QVERIFY(second.saveChecked());
        ws::Settings asked;
        asked.load();
        QVERIFY(asked.explorerMenu);

        // A copy used before, whose ini does not say: it had them, it keeps them.
        QTemporaryDir used;
        QVERIFY(used.isValid());
        ws::Settings::useProfile(used.path());
        QSettings(ws::Settings::filePath(), QSettings::IniFormat).setValue(u"Setup/Completed"_s, true);
        ws::Settings old;
        old.load();
        QCOMPARE(adds(old), all);

        // Installed (and Scoop, which cleans up when uninstalled): as before.
        ws::Settings::setRemovedByDeleting(false);
        QTemporaryDir installed;
        QVERIFY(installed.isValid());
        ws::Settings::useProfile(installed.path());
        ws::Settings usual;
        usual.load();
        QCOMPARE(adds(usual), all);
    }

    // GitHub #351: with the Everything compatibility on, the folders excluded
    // are indexed for the programs asking over it and left out of Win顺's
    // own searches; a whole drive stays out of the index all the same.
    void everythingCompatKeepsExcludedFoldersIndexed()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        settings.excludedPaths = {u"D:\\Work\\Skipped"_s, u"Q:\\"_s};
        settings.excludedNames = {u"node_modules"_s};
        const auto has = [](const std::vector<std::wstring>& list, const wchar_t* item) {
            return std::ranges::any_of(list, [&](const std::wstring& s) { return ws::win32::equalsIgnoreCase(s, item); });
        };
        QVERIFY(has(settings.crawlRules().excludedPaths, L"D:\\Work\\Skipped"));
        QVERIFY(has(settings.crawlRules().excludedNames, L"node_modules"));
        QVERIFY(settings.hiddenRules().excludedPaths.empty() && settings.hiddenRules().excludedNames.empty());

        settings.everythingCompat = true;
        const ws::CrawlRules indexed = settings.crawlRules();
        QVERIFY(!has(indexed.excludedPaths, L"D:\\Work\\Skipped"));
        QVERIFY(has(indexed.excludedPaths, L"Q:"));
        QVERIFY(indexed.excludedNames.empty());
        const ws::CrawlRules hidden = settings.hiddenRules();
        QCOMPARE(hidden.excludedPaths, std::vector<std::wstring> {L"D:\\Work\\Skipped"});
        QCOMPARE(hidden.excludedNames, std::vector<std::wstring> {L"node_modules"});
    }

    // A folder excluded by a mapped drive's letter ("Z:\rushes", "Z:\") is the
    // share's: network places are indexed by their UNC paths, and the letter
    // matched nothing there, so what was excluded was still found. A share
    // excluded whole, or inside an excluded folder, is not read at all.
    // Only a newly created key for an unused drive letter is touched: no
    // connection is made, no existing mapping changed.
    void excludedOnMappedDrive()
    {
        QString drive;
        std::wstring key;
        HKEY mapping = nullptr;
        const DWORD drives = ::GetLogicalDrives();
        for (wchar_t letter = L'Z'; letter >= L'D'; --letter) {
            if (drives & (DWORD {1} << (letter - L'A')))
                continue;
            key = L"Network\\" + std::wstring(1, letter);
            DWORD disposition = 0;
            if (::RegCreateKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &mapping, &disposition)
                != ERROR_SUCCESS)
                continue;
            if (disposition == REG_CREATED_NEW_KEY) {
                drive = QString(QChar(letter)) + u':';
                break;
            }
            ::RegCloseKey(mapping);
            mapping = nullptr;
        }
        QVERIFY2(mapping, "No unused drive letter for an isolated mapping");
        const auto cleanup = qScopeGuard([&] {
            ::RegCloseKey(mapping);
            ::RegDeleteKeyW(HKEY_CURRENT_USER, key.c_str());
        });
        const std::wstring remote = L"\\\\wsnas-test\\Video";
        QCOMPARE(::RegSetValueExW(mapping, L"RemotePath", 0, REG_SZ, reinterpret_cast<const BYTE*>(remote.c_str()),
                     static_cast<DWORD>((remote.size() + 1) * sizeof(wchar_t))), ERROR_SUCCESS);

        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        settings.shares = {{u"\\\\wsnas-test\\Video"_s, {}}, {u"\\\\wsnas-test\\Docs"_s, {}}};
        const auto has = [](const std::vector<std::wstring>& list, const wchar_t* item) {
            return std::ranges::any_of(list, [&](const std::wstring& s) { return ws::win32::equalsIgnoreCase(s, item); });
        };
        const auto sharePaths = [&] {
            QStringList paths;
            for (const ws::ShareConfig& share : settings.shareOptions().shares)
                paths.append(QString::fromStdWString(share.path));
            return paths;
        };

        // A folder on the drive: its share's folder, in the rules and as the key.
        settings.excludedPaths = {drive + u"\\rushes\\"_s};
        QVERIFY(has(settings.crawlRules().excludedPaths, L"\\\\wsnas-test\\Video\\rushes"));
        QCOMPARE(QString::fromStdWString(ws::Settings::excludedCompareKey(drive + u"\\rushes"_s)), u"\\\\wsnas-test\\Video\\rushes"_s);
        QVERIFY(ws::Crawler(settings.crawlRules()).isExcludedPath(L"\\\\wsnas-test\\Video\\rushes\\a.mov"));
        QVERIFY(!settings.excludesShare(u"\\\\wsnas-test\\Video"_s));
        QCOMPARE(sharePaths(), (QStringList {u"\\\\wsnas-test\\Video"_s, u"\\\\wsnas-test\\Docs"_s}));

        // The whole drive: its share is left out, the other one stays.
        settings.excludedPaths = {drive + u'\\'};
        QVERIFY(has(settings.crawlRules().excludedPaths, L"\\\\wsnas-test\\Video"));
        QVERIFY(settings.excludesShare(u"\\\\wsnas-test\\Video"_s));
        QVERIFY(!settings.excludesShare(u"\\\\wsnas-test\\Docs"_s));
        QCOMPARE(sharePaths(), QStringList {u"\\\\wsnas-test\\Docs"_s});
        // ... and stays a whole drive for Everything's way of excluding.
        settings.everythingCompat = true;
        QVERIFY(has(settings.crawlRules().excludedPaths, L"\\\\wsnas-test\\Video"));
        QVERIFY(settings.hiddenRules().excludedPaths.empty());
        QCOMPARE(sharePaths(), QStringList {u"\\\\wsnas-test\\Docs"_s});
        settings.everythingCompat = false;

        // Written as the share itself, or as a folder a share was added in.
        settings.excludedPaths = {u"\\\\wsnas-test\\docs"_s};
        QCOMPARE(sharePaths(), QStringList {u"\\\\wsnas-test\\Video"_s});
        settings.shares = {{u"\\\\wsnas-test\\Docs\\Team\\2026"_s, {}}};
        settings.excludedPaths = {u"\\\\wsnas-test\\Docs\\Team"_s};
        QVERIFY(settings.excludesShare(u"\\\\wsnas-test\\Docs\\Team\\2026"_s));
        QVERIFY(sharePaths().isEmpty());

        // A name rule is for the folders in a share, not for the share added by its path.
        settings.excludedPaths.clear();
        settings.excludedNames = {u"2026"_s};
        QCOMPARE(sharePaths(), QStringList {u"\\\\wsnas-test\\Docs\\Team\\2026"_s});
    }

    // GitHub #406: Win顺's own data folder stays out of the index, the
    // plugins installed in it do not (ranked with the program folders).
    void ownFolderKeepsItsPlugins()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        settings.excludedPaths = {u"D:\\Work\\Skipped"_s}; // not %TEMP%, which the profile is in: that would win
        const std::wstring data = QDir::toNativeSeparators(QDir(profile.path()).absolutePath()).toStdWString();
        const ws::CrawlRules rules = settings.crawlRules();
        const ws::Crawler crawler(rules);
        QVERIFY(crawler.keptFolders() == std::vector<std::wstring> {data + L"\\plugins"});
        QVERIFY(crawler.isExcludedPath(data + L"\\state.ini"));
        QVERIFY(crawler.isExcludedPath(data + L"\\clipboard\\1.png"));
        QVERIFY(!crawler.isExcludedPath(data + L"\\plugins\\crazy-zxx.yigengming\\main.ps1"));
        QVERIFY(crawler.dirPriorityFlags(data + L"\\plugins", L"plugins") & ws::EntryFlag::LowPriority);

        // A custom index folder elsewhere changes nothing of that; the user's
        // own exclusion of the plugins wins.
        QTemporaryDir indexes;
        settings.indexFolder = indexes.path();
        QCOMPARE(ws::Crawler(settings.crawlRules()).keptFolders().size(), std::size_t {1});
        settings.excludedPaths.append(profile.path() + u"/plugins"_s);
        QVERIFY(ws::Crawler(settings.crawlRules()).keptFolders().empty());
    }

    // GitHub #673: what the index leaves out of Win顺's own is told to the
    // search box, so that a folder asked for by name is walked instead of
    // coming up empty without a word.
    void ownFoldersAreToldApart()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        const std::wstring data = QDir::toNativeSeparators(QDir(profile.path()).absolutePath()).toStdWString();

        ws::OwnFolders own = settings.ownFolders();
        QVERIFY(own.holds(data));
        QVERIFY(own.holds(data + L"\\history.txt"));
        QVERIFY(own.holds(data + L"\\clipboard\\images"));
        QVERIFY(!own.holds(data + L"x")); // a sibling whose name starts alike
        QVERIFY(!own.holds(data.substr(0, data.rfind(L'\\'))));
        QVERIFY(!own.holds(data + L"\\plugins")); // indexed (GitHub #406)
        QVERIFY(!own.holds(data + L"\\plugins\\crazy-zxx.yigengming\\main.ps1"));
        QVERIFY(own.holds(data + L"\\plugins-old"));
        // The very folders crawlRules() leaves out.
        const auto leftOut = [&](const std::wstring& path) {
            const std::vector<std::wstring> excluded = settings.crawlRules().excludedPaths;
            return std::ranges::find(excluded, path) != excluded.end();
        };
        QVERIFY(leftOut(own.data));

        // The index moved elsewhere is one of them too; moved "into" the data
        // folder, it is the same one and the plugins stay indexed.
        QTemporaryDir indexes;
        settings.indexFolder = indexes.path();
        const std::wstring moved = QDir::toNativeSeparators(indexes.path()).toStdWString();
        own = settings.ownFolders();
        QVERIFY(own.holds(moved + L"\\index.bin"));
        QVERIFY(leftOut(own.index));
        settings.indexFolder = profile.path();
        own = settings.ownFolders();
        QVERIFY(own.index.empty());
        QVERIFY(!own.holds(data + L"\\plugins\\a.txt"));

        // A drive's root is never left out (an empty drive for the index).
        settings.indexFolder = u"Q:\\"_s;
        QVERIFY(settings.ownFolders().index.empty());
    }

    // GitHub #714: asked for (off until then), the data folder's names are in
    // the index, ranked with the program folders; a moved index stays out.
    void ownDataFolderSearchedWhenAsked()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(!settings.searchOwnData);
        settings.excludedPaths = {u"D:\\Work\\Skipped"_s}; // not %TEMP%, which the profile is in: that would win
        const std::wstring data = QDir::toNativeSeparators(QDir(profile.path()).absolutePath()).toStdWString();
        const std::wstring name = QDir(profile.path()).dirName().toStdWString();
        QVERIFY(ws::Crawler(settings.crawlRules()).isExcludedPath(data + L"\\history.txt"));
        QCOMPARE(settings.unindexedFolders(), settings.ownFolders());

        settings.searchOwnData = true;
        const ws::Crawler crawler(settings.crawlRules());
        QVERIFY(!crawler.isExcludedPath(data + L"\\history.txt"));
        QVERIFY(!crawler.isExcludedPath(data + L"\\clipboard\\1.png"));
        QVERIFY(crawler.dirPriorityFlags(data, name) & ws::EntryFlag::LowPriority);
        QVERIFY(crawler.dirPriorityFlags(data + L"\\plugins", L"plugins") & ws::EntryFlag::LowPriority);
        QVERIFY(!settings.unindexedFolders().holds(data + L"\\history.txt"));
        // The folders themselves are still told apart: what is in them is never read.
        QVERIFY(settings.ownFolders().holds(data + L"\\history.txt"));

        QTemporaryDir indexes;
        settings.indexFolder = indexes.path();
        const std::wstring moved = QDir::toNativeSeparators(indexes.path()).toStdWString();
        QVERIFY(ws::Crawler(settings.crawlRules()).isExcludedPath(moved + L"\\index.bin"));
        QVERIFY(settings.unindexedFolders().holds(moved + L"\\index.bin"));

        settings.indexFolder.clear();
        settings.save();
        ws::Settings again;
        again.load();
        QVERIFY(again.searchOwnData);
    }

    void opusTyping()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(!settings.opusTyping);
        QVERIFY(!settings.oneCommanderTyping); // asked for, as Opus's
        QVERIFY(!settings.desktopTyping); // GitHub #314: asked for, as the others
        settings.desktopTyping = true;
        settings.save();
        {
            ws::Settings read;
            read.load();
            QVERIFY(read.desktopTyping);
        }
        for (const bool explorer : {false, true}) {
            for (const bool opus : {true, false}) {
                settings.explorerTyping = explorer;
                settings.opusTyping = opus;
                settings.oneCommanderTyping = !opus; // each on its own
                settings.save();
                ws::Settings read;
                read.load();
                QCOMPARE(read.explorerTyping, explorer);
                QCOMPARE(read.opusTyping, opus);
                QCOMPARE(read.oneCommanderTyping, !opus);
            }
        }
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        ini.remove(u"Launcher/OpusTyping"_s); // an older profile keeps Opus's own typing
        ini.sync();
        settings.load();
        QVERIFY(!settings.opusTyping);
        QVERIFY(settings.explorerTyping);
    }

    void arkeTyping()
    {
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        ini.remove(u"Launcher/ArkeTyping"_s);
        ini.sync();
        ws::Settings settings;
        settings.load();
        QVERIFY(!settings.arkeTyping);
        for (const bool arke : {true, false}) {
            settings.arkeTyping = arke;
            settings.oneCommanderTyping = !arke;
            settings.save();
            ws::Settings read;
            read.load();
            QCOMPARE(read.arkeTyping, arke);
            QCOMPARE(read.oneCommanderTyping, !arke);
        }
    }

    // GitHub #82: typed in Opus, that tab's folder (the default, for an older
    // profile and a value nobody knows too) or the whole PC.
    void opusTypingScope()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.opusTypingScope, u"folder"_s);
        settings.opusTypingScope = u"all"_s;
        settings.save();
        ws::Settings read;
        read.load();
        QCOMPARE(read.opusTypingScope, u"all"_s);

        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        ini.setValue(u"Launcher/OpusTypingScope"_s, u"elsewhere"_s);
        ini.sync();
        read.load();
        QCOMPARE(read.opusTypingScope, u"folder"_s);
    }

    // GitHub #110: typed in a folder's window, its rows first (the new
    // default, for a profile from before too) or that folder alone.
    void folderTyping()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.folderTyping, u"first"_s);
        settings.folderTyping = u"only"_s;
        settings.save();
        ws::Settings read;
        read.load();
        QCOMPARE(read.folderTyping, u"only"_s);

        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        ini.setValue(u"Launcher/FolderTyping"_s, u" Only "_s); // by hand
        ini.sync();
        read.load();
        QCOMPARE(read.folderTyping, u"only"_s);
        settings.folderTyping = u"level"_s; // this level only (GitHub #182)
        settings.save();
        read.load();
        QCOMPARE(read.folderTyping, u"level"_s);
        ini.setValue(u"Launcher/FolderTyping"_s, u" LEVEL "_s);
        ini.sync();
        read.load();
        QCOMPARE(read.folderTyping, u"level"_s);
        for (const QString& value : {u"everywhere"_s, QString()}) {
            ini.setValue(u"Launcher/FolderTyping"_s, value);
            ini.sync();
            read.load();
            QCOMPARE(read.folderTyping, u"first"_s);
        }
        ini.remove(u"Launcher/FolderTyping"_s); // a profile from before: the folder first
        ini.sync();
        read.load();
        QCOMPARE(read.folderTyping, u"first"_s);
    }

    void selectedDrivesRoundTrip()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        ws::Settings::useProfile(temporary.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(!settings.selectedDrives);
        settings.selectedDrives = QStringList{u"c:"_s, u"D:\\"_s, u"C:"_s, u"invalid"_s};
        settings.save();
        settings.load();
        QCOMPARE(*settings.selectedDrives, (QStringList{u"C:"_s, u"D:"_s}));
        settings.selectedDrives = QStringList{};
        settings.save();
        settings.load();
        QVERIFY(settings.selectedDrives && settings.selectedDrives->isEmpty());
        settings.selectedDrives.reset();
        settings.save();
        settings.load();
        QVERIFY(!settings.selectedDrives);
    }

    // #505: the folders of portable programs, the programs hidden and the
    // names given to apps; nothing in the file for those who never used them.
    void userAppsRoundTrip()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        ws::Settings::useProfile(temporary.path());
        ws::Settings settings;
        settings.load();
        QVERIFY(settings.portableFolders.isEmpty() && settings.hiddenApps.isEmpty() && settings.appNames.isEmpty());

        const QString folder = uR"(D:\Apps, Tools)"_s; // one folder, though a comma is in it
        const QString patcher = uR"(D:\Apps\RevokeMsgPatcher.exe)"_s;
        const QString word = u"shell:AppsFolder\\Microsoft.Office.WINWORD.EXE.15"_s;
        settings.portableFolders = {folder};
        settings.hiddenApps = {folder + uR"(\Helper.exe)"_s};
        QVERIFY(settings.setAppName(patcher, u"  微信\n防撤回 "_s));
        QVERIFY(settings.setAppName(word, u"文档"_s));
        QVERIFY(!settings.setAppName(patcher.toLower(), u"微信 防撤回"_s)); // the same name again
        QVERIFY(!settings.setAppName(uR"(D:\Apps\Other.exe)"_s, u" "_s)); // no name, none to drop
        settings.save();
        settings.load();
        QCOMPARE(settings.portableFolders, QStringList {folder});
        QCOMPARE(settings.hiddenApps, QStringList {folder + uR"(\Helper.exe)"_s});
        QCOMPARE(settings.appNames.size(), 2);
        QCOMPARE(settings.appNames[0].path, patcher);
        QCOMPARE(settings.appNames[0].name, u"微信 防撤回"_s);
        QCOMPARE(settings.appNames[1].name, u"文档"_s);
        QVERIFY(settings.userApps() == (ws::UserApps {settings.portableFolders, settings.appNames, settings.hiddenApps}));

        // A name emptied goes, and the app has its own again.
        QVERIFY(settings.setAppName(patcher, u"\u200B"_s));
        QCOMPARE(settings.appNames.size(), 1);
        QCOMPARE(settings.appNames[0].path, word);

        // Written by hand: tidied, each path once, none without a name.
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.remove(u"AppNames"_s);
            ini.beginWriteArray(u"AppNames"_s, 3);
            const std::pair<QString, QString> rows[] {{uR"( E:\x.exe )"_s, u"甲"_s}, {uR"(e:\X.EXE)"_s, u"乙"_s}, {uR"(E:\y.exe)"_s, u"\u200B"_s}};
            for (int i = 0; i < 3; ++i) {
                ini.setArrayIndex(i);
                ini.setValue(u"Path"_s, rows[i].first);
                ini.setValue(u"Name"_s, rows[i].second);
            }
            ini.endArray();
            ini.setValue(u"Apps/PortableFolders"_s, QStringList {uR"(D:\Apps)"_s, uR"(d:\apps)"_s, u" "_s});
        }
        settings.load();
        QCOMPARE(settings.appNames.size(), 1);
        QCOMPARE(settings.appNames[0].path, uR"(E:\x.exe)"_s);
        QCOMPARE(settings.appNames[0].name, u"甲"_s);
        QCOMPARE(settings.portableFolders, QStringList {uR"(D:\Apps)"_s});

        // All taken away: the keys go too.
        settings.portableFolders.clear();
        settings.hiddenApps.clear();
        settings.appNames.clear();
        settings.save();
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        QVERIFY(!ini.contains(u"Apps/PortableFolders"_s) && !ini.contains(u"Apps/Hidden"_s));
        QVERIFY(!ini.childGroups().contains(u"AppNames"_s));
    }

    // GitHub #132: skipped file names, Office's and WPS's lock files by
    // default; an emptied list stays empty, and one written by hand is read
    // as the settings window keeps it.
    void skippedFileNames()
    {
        QCOMPARE(ws::Settings::fileNamePatterns(u" ~$* ; Thumbs.db，*.TMP、新建 文本文档*\n~$*;THUMBS.DB"_s),
            (QStringList {u"~$*"_s, u"Thumbs.db"_s, u"*.TMP"_s, u"新建 文本文档*"_s}));
        QVERIFY(ws::Settings::fileNamePatterns(u"D:\\x\\~$*, a/b, c:d, ,"_s).isEmpty());
        QVERIFY(ws::Settings::fileNamePatterns(u"*; *.*; ?; **"_s).isEmpty()); // every file

        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        ws::Settings::useProfile(temporary.path());
        ws::Settings settings;
        settings.load();
        QCOMPARE(settings.excludedFileNames, QStringList {u"~$*"_s});
        settings.excludedFileNames.clear();
        settings.save();
        settings.load();
        QVERIFY(settings.excludedFileNames.isEmpty());
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Index/ExcludedFileNames"_s, u"~$*; *.tmp~"_s);
        }
        settings.load();
        QCOMPARE(settings.excludedFileNames, (QStringList {u"~$*"_s, u"*.tmp~"_s}));
    }

    void wslFolders()
    {
        const QString path = u"\\\\wsl.localhost\\Ubuntu\\home\\Dev"_s;
        QCOMPARE(ws::Settings::sharePath(u"\"\\\\wsl$\\Ubuntu\\home\\Dev\\\""_s), path);
        QCOMPARE(ws::Settings::sharePath(u"file://wsl.localhost/Ubuntu/home/Dev"_s), path);
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.shares = {{path, u"项目"_s}, {u"\\\\wsl.localhost\\Ubuntu\\home\\dev"_s, {}}};
        settings.save();
        ws::Settings again;
        again.load();
        QCOMPARE(again.shares.size(), 2);
        QCOMPARE(again.shares[0].path, path);
        QCOMPARE(again.shareOptions().shares.size(), std::size_t {2});
    }

    void shareScanSettings()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.networkScanScheduled = true;
        settings.networkScanFrom = 22 * 60 + 30;
        settings.networkScanUntil = 6 * 60 + 45;
        settings.shares = {
            {u"\\\\nas\\docs"_s, {}, false, {true, 23 * 60, 6 * 60 + 30, 3}, true},
            {u"\\\\wsl.localhost\\Ubuntu\\home\\dev"_s, {}, true, {false, 9 * 60, 18 * 60, 1}, false},
            {u"\\\\127.0.0.1"_s, {}, false, {false, 22 * 60, 7 * 60, 2}, true},
        };
        settings.save();
        ws::Settings again;
        again.load();
        QCOMPARE(again.networkScanScheduled, true);
        QCOMPARE(again.networkScanFrom, 22 * 60 + 30);
        QCOMPARE(again.networkScanUntil, 6 * 60 + 45);
        QCOMPARE(again.shares, settings.shares);
        // Share 0 uses its custom window; share 1 inherits global window while keeping its own maxDepth;
        // share 2 overrides global with "always allow".
        const auto opts = again.shareOptions();
        QCOMPARE(opts.shares.size(), std::size_t {3});
        QCOMPARE(opts.shares[0].scan, (ws::ShareScan {true, 23 * 60, 6 * 60 + 30, 3}));
        QCOMPARE(opts.shares[1].scan, (ws::ShareScan {true, 22 * 60 + 30, 6 * 60 + 45, 1}));
        QCOMPARE(opts.shares[2].scan, (ws::ShareScan {false, 22 * 60, 7 * 60, 2}));

        // Clamping and backwards-compatible migration of profiles written before ScanCustomSchedule.
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Network/ScanFrom"_s, -10);
            ini.setValue(u"Network/ScanUntil"_s, 2000);
            ini.setValue(u"Shares/1/ScanFrom"_s, -1);
            ini.setValue(u"Shares/1/ScanUntil"_s, 9999);
            ini.setValue(u"Shares/1/ScanDepth"_s, -5);
            ini.remove(u"Shares/1/ScanCustomSchedule"_s); // legacy ScanScheduled=true stays custom
            for (const QString& key : {u"ScanCustomSchedule"_s, u"ScanScheduled"_s, u"ScanFrom"_s, u"ScanUntil"_s, u"ScanDepth"_s})
                ini.remove(u"Shares/2/"_s + key); // legacy unscheduled follows global
            ini.remove(u"Shares/3/ScanCustomSchedule"_s); // legacy ScanScheduled=false follows global
        }
        again.load();
        QCOMPARE(again.networkScanFrom, 0);
        QCOMPARE(again.networkScanUntil, 1439);
        QVERIFY(again.shares[0].customScanSchedule);
        QCOMPARE(again.shares[0].scan.fromMinute, 0);
        QCOMPARE(again.shares[0].scan.untilMinute, 1439);
        QCOMPARE(again.shares[0].scan.maxDepth, 0);
        QVERIFY(!again.shares[1].customScanSchedule);
        QCOMPARE(again.shares[1].scan, ws::ShareScan {});
        QVERIFY(!again.shares[2].customScanSchedule);
        QCOMPARE(again.effectiveShareScan(again.shares[1]), (ws::ShareScan {true, 0, 1439, 0}));

        // Server root normalization and exclusion in Settings.
        QCOMPARE(ws::Settings::sharePath(u"\\\\127.0.0.1"_s), u"\\\\127.0.0.1"_s);
        QCOMPARE(ws::Settings::sharePath(u"\"\\\\127.0.0.1\\\""_s), u"\\\\127.0.0.1"_s);
        QCOMPARE(ws::Settings::sharePath(u"//nas/"_s), u"\\\\nas"_s);
        QVERIFY(ws::Settings::sharePath(u"\\\\wsl.localhost"_s).isEmpty());
        QVERIFY(ws::Settings::sharePath(u"\\\\wsl$"_s).isEmpty());
        QVERIFY(ws::Settings::sharePath(u"\\\\bad:host"_s).isEmpty());
        again.excludedPaths = {u"\\\\127.0.0.1"_s};
        QVERIFY(again.excludesShare(u"\\\\127.0.0.1"_s));
        QCOMPARE(again.shareOptions().shares.size(), std::size_t {2});
    }

    // GitHub #114: a WebDAV folder, as its web address or as Windows writes
    // it, is kept in one form: one added twice is seen (addShare), and two
    // spellings of one in the settings file become one.
    void webDavFolders()
    {
        const QString small = u"\\\\127.0.0.1@8714\\small"_s;
        QCOMPARE(ws::Settings::sharePath(u"http://127.0.0.1:8714/small/"_s), small);
        QCOMPARE(ws::Settings::sharePath(u"\\\\127.0.0.1@8714\\DavWWWRoot\\small"_s), small);
        QCOMPARE(ws::Settings::sharePath(u"\"\\\\127.0.0.1@8714\\davwwwroot\\small\\\""_s), small);
        QCOMPARE(ws::Settings::sharePath(u"//127.0.0.1@8714/small"_s), small);
        QCOMPARE(ws::Settings::sharePath(u"https://NAS/dav"_s), u"\\\\nas@SSL\\dav"_s);
        QCOMPARE(ws::Settings::sharePath(u"\\\\nas@SSL@443\\DavWWWRoot\\dav"_s), u"\\\\nas@SSL\\dav"_s);
        QCOMPARE(ws::Settings::sharePath(u"\\\\nas@SSL@5006"_s), u"\\\\nas@SSL@5006\\DavWWWRoot"_s);
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.shares = {{u"\\\\127.0.0.1@8714\\DavWWWRoot\\small"_s, {}}, {small, {}},
            {u"http://127.0.0.1:8714/many"_s, {}}};
        settings.save();
        ws::Settings again;
        again.load();
        QCOMPARE(again.shares.size(), 2);
        QCOMPARE(again.shares[0].path, small);
        QCOMPARE(again.shares[1].path, u"\\\\127.0.0.1@8714\\many"_s);
    }

    void fileTypePrefixes()
    {
        auto types = ws::Settings::defaultFileTypes();
        QCOMPARE(types[0].keyword, u"documents"_s);
        const auto folder = ws::splitFileTypeQuery(u"  :FoLdEr 报告 2026 "_s, types, u"folder");
        QCOMPARE(folder.type, std::optional<int>(-2));
        QCOMPARE(folder.words, u"报告 2026"_s);
        const auto pictures = ws::splitFileTypeQuery(u":pictures"_s, types, u"folder");
        QCOMPARE(pictures.type, std::optional<int>(1));
        QVERIFY(pictures.words.isEmpty());
        types.append({u"设计图"_s, {u"dwg"_s, u"dxf"_s}, {}, u"cad"_s});
        QCOMPARE(ws::splitFileTypeQuery(u":CAD 泵 size:>1mb"_s, types, u"folder").words, u"泵 size:>1mb"_s);
        const auto suffixFolder = ws::splitFileTypeQuery(u"报告 :folder"_s, types, u"folder");
        QCOMPARE(suffixFolder.type, std::optional<int>(-2));
        QCOMPARE(suffixFolder.words, u"报告"_s);
        for (const QString text : {u":unknown 报告"_s, u"\":folder\" 报告"_s, u"C:\\folder\\报告"_s, u"报告 \":folder\""_s}) {
            const auto literal = ws::splitFileTypeQuery(text, types, u"folder");
            QVERIFY(!literal.type);
            QCOMPARE(literal.words, text);
        }
        QCOMPARE(ws::normalizedTypeKeyword(u" :CAD "), std::optional<QString>(u"cad"_s));
        QVERIFY(!ws::normalizedTypeKeyword(u"bad prefix"));
        QVERIFY(!ws::normalizedTypeKeyword(u"a:b"));
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        ws::Settings::useProfile(temporary.path());
        ws::Settings settings;
        settings.fileTypes = types;
        settings.folderKeyword = u"dir"_s;
        settings.showModifiedTime = true;
        settings.save();
        ws::Settings loaded;
        loaded.load();
        QCOMPARE(loaded.fileTypes, types);
        QCOMPARE(loaded.folderKeyword, u"dir"_s);
        QVERIFY(loaded.showModifiedTime);
    }

    // .ts is TypeScript far more often than a recording, so 视频 no longer
    // has it (website feedback 3c098fef: 视频 full of sources). Everyone's
    // file holds the kinds since its first run: a list still exactly as it
    // was written then follows the defaults, one edited since stays as it is.
    void videoKindLeavesTypeScriptToCode()
    {
        const auto extensionsOf = [](const ws::Settings& s, QStringView id) {
            for (const ws::FileType& type : s.fileTypes) {
                if (type.id == id)
                    return type.extensions;
            }
            return QStringList();
        };
        const ws::Settings defaults = ws::Settings::defaults();
        QVERIFY(!extensionsOf(defaults, u"videos").contains(u"ts"_s));
        QVERIFY(extensionsOf(defaults, u"videos").contains(u"m2ts"_s));
        QVERIFY(extensionsOf(defaults, u"code").contains(u"ts"_s));

        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings::defaults().save();
        const QString written = u"mp4 mkv avi mov wmv flv webm m4v mpg mpeg ts m2ts 3gp rm rmvb vob"_s; // up to 0.79.0
        const auto store = [](const QString& extensions) {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            QCOMPARE(ini.value(u"FileTypes/3/Id"_s).toString(), u"videos"_s);
            ini.setValue(u"FileTypes/3/Extensions"_s, extensions);
        };
        store(written);
        ws::Settings untouched;
        untouched.load();
        QCOMPARE(extensionsOf(untouched, u"videos"), extensionsOf(defaults, u"videos"));
        store(written + u" mxf"_s);
        ws::Settings edited;
        edited.load();
        QCOMPARE(extensionsOf(edited, u"videos"), (written + u" mxf"_s).split(u' '));
    }

    // The strip's order after 不限: 文件夹 among the kinds (folderChipAt), any of
    // them moved anywhere, the kinds' own order with it; saved, and kept
    // inside the list when the file says otherwise.
    void stripOrder()
    {
        const auto kind = [](const QString& name) { return ws::FileType {name, {name}}; };
        const auto names = [](const ws::Settings& s) {
            QStringList list;
            for (const ws::FileType& type : s.fileTypes)
                list.append(type.name);
            list.insert(s.folderChipAt, u"文件夹"_s);
            return list;
        };
        ws::Settings settings;
        settings.fileTypes = {kind(u"文档"_s), kind(u"图片"_s), kind(u"视频"_s)};
        QCOMPARE(settings.folderChipAt, 0);
        QVERIFY(settings.moveStripChip(0, 2)); // 文件夹 after 图片
        QCOMPARE(names(settings), (QStringList {u"文档"_s, u"图片"_s, u"文件夹"_s, u"视频"_s}));
        QCOMPARE(settings.folderChipAt, 2);
        QVERIFY(settings.moveStripChip(3, 0)); // 视频 first: 文件夹 stays after 图片
        QCOMPARE(names(settings), (QStringList {u"视频"_s, u"文档"_s, u"图片"_s, u"文件夹"_s}));
        QCOMPARE(settings.folderChipAt, 3);
        QVERIFY(settings.moveStripChip(1, 2)); // a kind past a kind
        QCOMPARE(names(settings), (QStringList {u"视频"_s, u"图片"_s, u"文档"_s, u"文件夹"_s}));
        QVERIFY(!settings.moveStripChip(1, 1));
        QVERIFY(!settings.moveStripChip(-1, 0));
        QVERIFY(!settings.moveStripChip(0, 4)); // four places
        QCOMPARE(names(settings), (QStringList {u"视频"_s, u"图片"_s, u"文档"_s, u"文件夹"_s}));

        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        settings.save();
        ws::Settings loaded;
        loaded.load();
        QCOMPARE(names(loaded), names(settings));
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Results/FolderChipAt"_s, 9); // past the kinds: after the last
        }
        loaded.load();
        QCOMPARE(loaded.folderChipAt, 3);
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Results/FolderChipAt"_s, -2);
        }
        loaded.load();
        QCOMPARE(loaded.folderChipAt, 0);
    }

    // [QuickFilters]: saved as written; a file edited by hand is tidied.
    void quickFilterSettings()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        QVERIFY(settings.quickFilters.isEmpty());
        settings.quickFilters = {{u"排除回收站"_s, u"!$RECYCLE.BIN\\"_s, u"nobin"_s}, {u"大 PDF"_s, u"ext:pdf size:>10mb"_s, {}, u"largest"_s}};
        settings.save();
        ws::Settings loaded;
        loaded.load();
        QCOMPARE(loaded.quickFilters, settings.quickFilters);
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"QuickFilters/size"_s, 6);
            ini.setValue(u"QuickFilters/3/Name"_s, u"  大   pdf "_s); // the second's name again, any case
            ini.setValue(u"QuickFilters/3/Query"_s, u"ext:pdf"_s);
            ini.setValue(u"QuickFilters/4/Name"_s, u"没有条件"_s);
            ini.setValue(u"QuickFilters/5/Query"_s, u"!tmp\\"_s); // no name
            ini.setValue(u"QuickFilters/6/Name"_s, u"坏的"_s);
            ini.setValue(u"QuickFilters/6/Query"_s, u" regex:( "_s);
        }
        loaded.load();
        QCOMPARE(loaded.quickFilters.size(), 3);
        QCOMPARE(loaded.quickFilters[2], (ws::QuickFilter {u"坏的"_s, u"regex:("_s})); // kept, to be put right
        // Keywords by hand: tidied as a kind of file's; one taken (the folders', a kind's, another filter's) or unusable is none.
        loaded.fileTypes = {{u"文档"_s, {u"docx"_s}, {}, u"doc"_s, {}}};
        loaded.save();
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"QuickFilters/size"_s, 5);
            ini.setValue(u"QuickFilters/1/Keyword"_s, u" :NoBin "_s);
            ini.setValue(u"QuickFilters/2/Keyword"_s, u"nobin"_s);
            ini.setValue(u"QuickFilters/3/Keyword"_s, u"doc"_s);
            ini.setValue(u"QuickFilters/4/Name"_s, u"第四个"_s);
            ini.setValue(u"QuickFilters/4/Query"_s, u"ext:md"_s);
            ini.setValue(u"QuickFilters/4/Keyword"_s, u"two words"_s);
            ini.setValue(u"QuickFilters/5/Name"_s, u"第五个"_s);
            ini.setValue(u"QuickFilters/5/Query"_s, u"ext:txt"_s);
            ini.setValue(u"QuickFilters/5/Keyword"_s, loaded.folderKeyword);
            ini.setValue(u"QuickFilters/2/Sort"_s, u" Newest "_s); // GitHub #392: tidied as the settings' sort
            ini.setValue(u"QuickFilters/4/Sort"_s, u"biggest"_s); // no such order: none
        }
        loaded.load();
        QCOMPARE(loaded.quickFilters.size(), 5);
        QCOMPARE(loaded.quickFilters[1].sort, u"newest"_s);
        QVERIFY(loaded.quickFilters[3].sort.isEmpty());
        QVERIFY(loaded.quickFilters[0].sort.isEmpty());
        QCOMPARE(loaded.fileTypes.value(0).keyword, u"doc"_s);
        QCOMPARE(loaded.quickFilters[0].keyword, u"nobin"_s);
        for (int i = 1; i < 5; ++i)
            QVERIFY2(loaded.quickFilters[i].keyword.isEmpty(), qPrintable(loaded.quickFilters[i].name));
        loaded.save(); // one with a keyword is written with it, and read back so
        ws::Settings again;
        again.load();
        QCOMPARE(again.quickFilters, loaded.quickFilters);
        QVERIFY(!ws::Settings::quickFilterProblem(u"regex:("_s).isEmpty());
        QVERIFY(!ws::Settings::quickFilterProblem(u"  "_s).isEmpty());
        QVERIFY(ws::Settings::quickFilterProblem(u"!$RECYCLE.BIN\\"_s).isEmpty());
        QVERIFY(ws::Settings::quickFilterProblem(u"ext:pdf size:>10mb"_s).isEmpty());
        // None left: the group goes from the file.
        loaded.quickFilters.clear();
        loaded.save();
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        QVERIFY(!ini.childGroups().contains(u"QuickFilters"_s));
    }

    void fileTypeFolderSettings()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.fileTypes = {{u"工作 CSV"_s, {u"csv"_s}, {}, u"cw"_s, u"H:\\__work__"_s}};
        settings.save();
        ws::Settings loaded;
        loaded.load();
        QCOMPARE(loaded.fileTypes, settings.fileTypes);
        const auto parsed = ws::splitFileTypeQuery(u"cw:"_s, loaded.fileTypes, u"folder");
        QCOMPARE(parsed.type, std::optional<int>(0));
        QVERIFY(parsed.words.isEmpty());
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"FileTypes/1/Folder"_s, u"\"H:/工作 目录/\""_s);
        }
        loaded.load();
        QCOMPARE(loaded.fileTypes[0].folder, u"H:\\工作 目录"_s);
        // 旧配置没有范围字段，维持原来的全索引搜索。
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.remove(u"FileTypes/1/Folder"_s);
        }
        loaded.load();
        QVERIFY(loaded.fileTypes[0].folder.isEmpty());
        loaded.save();
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        QVERIFY(!ini.contains(u"FileTypes/1/Folder"_s));
    }

    // A kind of every file, for those who want 文件夹 and 文件 alone: "*" or
    // "*.*" (as a Chinese input method types them too) is kEveryFileExtension
    // alone. The other lists of extensions (skipped, preferred) take none.
    void everyFileKind()
    {
        const QStringList every {QString::fromLatin1(ws::kEveryFileExtension)};
        QCOMPARE(ws::Settings::fileTypeExtensions(u"*"_s), every);
        QCOMPARE(ws::Settings::fileTypeExtensions(u" *.* "_s), every);
        QCOMPARE(ws::Settings::fileTypeExtensions(u"＊。＊"_s), every);
        QCOMPARE(ws::Settings::fileTypeExtensions(u"jpg，* png"_s), every); // every file has those already
        QCOMPARE(ws::Settings::fileTypeExtensions(u"jpg *.PNG"_s), (QStringList {u"jpg"_s, u"png"_s})); // a pattern of one kind
        QVERIFY(ws::Settings::fileTypeExtensions(u"..."_s).isEmpty());
        QVERIFY(ws::Settings::fileExtensions(u"* *.*"_s).isEmpty());

        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings settings;
        settings.fileTypes = {{u"文件"_s, every}};
        settings.save();
        ws::Settings loaded;
        loaded.load();
        QCOMPARE(loaded.fileTypes, settings.fileTypes);
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            QCOMPARE(ini.value(u"FileTypes/1/Extensions"_s).toString(), u"*"_s);
            ini.setValue(u"FileTypes/1/Extensions"_s, u"*.*"_s); // edited by hand
        }
        loaded.load();
        QCOMPARE(loaded.fileTypes.value(0).extensions, every);
    }

    // Limits still at the default of an older version take the new default;
    // ones the user set, and a list of extensions set by hand, stay.
    void contentDefaults_data()
    {
        QTest::addColumn<int>("version"); // 0: no DefaultsVersion
        QTest::addColumn<QList<double>>("written");
        QTest::addColumn<QString>("extensions");
        QTest::addColumn<QList<double>>("expected"); // -1: the new default
        QTest::addColumn<bool>("defaultExtensions");

        QTest::newRow("before 3, untouched") << 0 << QList<double> {64, 8, 16, 512} << u"txt"_s
                                             << QList<double> {-1, -1, -1, -1} << true;
        QTest::newRow("before 3, one set") << 2 << QList<double> {64, 3, 16, 512} << u"txt, md"_s
                                           << QList<double> {-1, 3, -1, -1} << false;
        QTest::newRow("3, untouched") << 3 << QList<double> {16, 2, 4, 100} << QString()
                                      << QList<double> {-1, -1, -1, -1} << true;
        QTest::newRow("3, text set to 1 KB") << 3 << QList<double> {1.0 / 1024, 2, 4, 100} << QString()
                                             << QList<double> {1.0 / 1024, -1, -1, -1} << true;
        QTest::newRow("3, txt set by hand") << 3 << QList<double> {16, 8, 4, 512} << u"txt"_s
                                            << QList<double> {-1, 8, -1, 512} << false;
        // The new defaults are what the user now sets, the old ones too.
        QTest::newRow("4, old values set") << 4 << QList<double> {16, 2, 4, 100} << QString()
                                           << QList<double> {16, 2, 4, 100} << true;
    }

    void contentDefaults()
    {
        QFETCH(int, version);
        QFETCH(QList<double>, written);
        QFETCH(QString, extensions);
        QFETCH(QList<double>, expected);
        QFETCH(bool, defaultExtensions);

        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            if (version)
                ini.setValue(u"Content/DefaultsVersion"_s, version);
            for (int k = 0; k < 4; ++k)
                ini.setValue(kSizeKeys[k], written[k]);
            if (!extensions.isEmpty())
                ini.setValue(u"Content/Extensions"_s, extensions.split(u", "_s));
        }
        const ws::Settings d = ws::Settings::defaults();
        ws::Settings settings;
        settings.load();
        for (std::size_t k = 0; k < 4; ++k) {
            const double want = expected[k] < 0 ? d.contentMaxSizeMB[k] : expected[k];
            QCOMPARE(settings.contentMaxSizeMB[k], want);
        }
        if (defaultExtensions)
            QCOMPARE(settings.contentExtensions, d.contentExtensions);
        else
            QCOMPARE(settings.contentExtensions, extensions.split(u", "_s));

        // Migrated once: loading again changes nothing, and the file holds it.
        ws::Settings again;
        again.load();
        QCOMPARE(again.contentMaxSizeMB, settings.contentMaxSizeMB);
        QCOMPARE(again.contentExtensions, settings.contentExtensions);
        QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
        QCOMPARE(ini.value(u"Content/DefaultsVersion"_s).toInt(), 4);
    }

    // The folder menu's groups (GitHub #51): all on by default, kept when
    // saved, and a file with none on reads back as all on.
    void folderMenuGroups()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings fresh;
        fresh.load();
        QVERIFY(fresh.folderMenuFavorites && fresh.folderMenuRecent && fresh.folderMenuWindows);

        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Launcher/FolderMenuFavorites"_s, false);
            ini.setValue(u"Launcher/FolderMenuRecent"_s, true);
            ini.setValue(u"Launcher/FolderMenuWindows"_s, false);
        }
        ws::Settings some;
        some.load();
        QVERIFY(!some.folderMenuFavorites && some.folderMenuRecent && !some.folderMenuWindows);

        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Launcher/FolderMenuRecent"_s, false);
        }
        ws::Settings none;
        none.load();
        QVERIFY(none.folderMenuFavorites && none.folderMenuRecent && none.folderMenuWindows);
    }

    void folderMenuFavoriteKindsAndAppsExpanded()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings fresh;
        fresh.load();
        QVERIFY(fresh.folderMenuFavoriteFolders && fresh.folderMenuFavoriteFiles && fresh.folderMenuFavoriteApps
            && fresh.folderMenuFavoritePlaces && fresh.folderMenuFavoriteCommands);
        QVERIFY(fresh.folderMenuAppsExpanded);

        fresh.folderMenuFavoriteApps = false;
        fresh.folderMenuFavoritePlaces = false;
        fresh.folderMenuAppsExpanded = false;
        QVERIFY(fresh.saveChecked());

        ws::Settings restored;
        restored.load();
        QVERIFY(restored.folderMenuFavoriteFolders && restored.folderMenuFavoriteFiles && !restored.folderMenuFavoriteApps
            && !restored.folderMenuFavoritePlaces && restored.folderMenuFavoriteCommands);
        QVERIFY(!restored.folderMenuAppsExpanded);

        // A hand-edited file with all five kinds off restores all five.
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Launcher/FolderMenuFavoriteFolders"_s, false);
            ini.setValue(u"Launcher/FolderMenuFavoriteFiles"_s, false);
            ini.setValue(u"Launcher/FolderMenuFavoriteApps"_s, false);
            ini.setValue(u"Launcher/FolderMenuFavoritePlaces"_s, false);
            ini.setValue(u"Launcher/FolderMenuFavoriteCommands"_s, false);
        }
        ws::Settings recovered;
        recovered.load();
        QVERIFY(recovered.folderMenuFavoriteFolders && recovered.folderMenuFavoriteFiles && recovered.folderMenuFavoriteApps
            && recovered.folderMenuFavoritePlaces && recovered.folderMenuFavoriteCommands);
    }

    // The double click is a choice of its own (GitHub #196): on as it always
    // was, and off stays off with the middle button on.
    void folderMenuTriggers()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings fresh;
        fresh.load();
        QVERIFY(fresh.folderMenuDouble && !fresh.folderMenuMiddle);

        fresh.folderMenuDouble = false;
        fresh.folderMenuMiddle = true;
        fresh.save();
        ws::Settings again;
        again.load();
        QVERIFY(!again.folderMenuDouble && again.folderMenuMiddle);

        // A hand-edited file with no trigger or no place gets them back.
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Launcher/FolderMenuDouble"_s, false);
            ini.setValue(u"Launcher/FolderMenuMiddle"_s, false);
            ini.setValue(u"Launcher/FolderMenuExplorer"_s, false);
            ini.setValue(u"Launcher/FolderMenuDesktop"_s, false);
            ini.setValue(u"Launcher/FolderMenuArke"_s, false);
        }
        ws::Settings none;
        none.load();
        QVERIFY(none.folderMenuDouble && none.folderMenuExplorer && none.folderMenuDesktop && none.folderMenuArke);

        // Arke alone is a place (GitHub #669): on by default, and kept so.
        none.folderMenuExplorer = none.folderMenuDesktop = false;
        none.save();
        ws::Settings arke;
        arke.load();
        QVERIFY(arke.folderMenuArke && !arke.folderMenuExplorer && !arke.folderMenuDesktop);
    }

    // The actions under the menu's lists (GitHub #200): all on as before, each
    // kept on its own.
    void folderMenuItems()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings fresh;
        fresh.load();
        QVERIFY(fresh.folderMenuItemSearch && fresh.folderMenuItemCopyPath && fresh.folderMenuItemCmd && fresh.folderMenuItemPowerShell
            && fresh.folderMenuItemFavorite && fresh.folderMenuItemSettings);
        QVERIFY(!fresh.folderMenuFiles); // a folder's column: its folders only, until asked (#384)

        fresh.folderMenuItemCopyPath = false;
        fresh.folderMenuItemCmd = false;
        fresh.folderMenuItemSettings = false;
        fresh.folderMenuFiles = true;
        fresh.save();
        ws::Settings again;
        again.load();
        QVERIFY(again.folderMenuItemSearch && !again.folderMenuItemCopyPath && !again.folderMenuItemCmd && again.folderMenuItemPowerShell
            && again.folderMenuItemFavorite && !again.folderMenuItemSettings);
        QVERIFY(again.folderMenuFiles);
    }

    // What a new install has on, as Listary has it (GitHub #372): the folder
    // menu, the dialog bar, typing in a folder window; and what it leaves off
    // until wanted: 粘贴为文件. A file from before without their keys keeps
    // the first two on and typing off, as they were; a choice written stays.
    void newInstallDefaults()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings fresh;
        fresh.load();
        QVERIFY(fresh.dialogBar);
        QVERIFY(fresh.dialogBarSuggestions); // listed as it is clicked into (GitHub #417: can be turned off)
        QVERIFY(!fresh.dialogBarFolderOnly && !fresh.dialogBarFolderFirst); // the whole PC (GitHub #507)
        QCOMPARE(fresh.folderMenu, u"auto"_s);
        QVERIFY(fresh.explorerTyping);
        QVERIFY(fresh.dialogTyping); // GitHub #686: as in a folder's window
        QVERIFY(!fresh.dialogBarHover); // its list on hover only once asked for
        QVERIFY(fresh.dialogJump);
        QVERIFY(!fresh.pasteFileEnabled);
        QVERIFY(fresh.pasteFileCtrlV && fresh.pasteFileMenu); // its ways, once it is on
        fresh.dialogBar = false;
        fresh.dialogBarSuggestions = false;
        fresh.dialogBarFolderFirst = true;
        fresh.folderMenu = u"off"_s;
        fresh.explorerTyping = false;
        fresh.save();
        ws::Settings again;
        again.load();
        QVERIFY(!again.dialogBar);
        QVERIFY(!again.dialogBarSuggestions);
        QVERIFY(again.dialogBarFolderFirst && !again.dialogBarFolderOnly);
        QCOMPARE(again.folderMenu, u"off"_s);
        QVERIFY(!again.explorerTyping);

        QTemporaryDir older;
        QVERIFY(older.isValid());
        ws::Settings::useProfile(older.path());
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Launcher/Hotkey"_s, u"Alt+Space"_s); // a file from before the keys
        }
        ws::Settings upgraded;
        upgraded.load();
        QVERIFY(upgraded.dialogBar);
        QVERIFY(upgraded.dialogBarSuggestions); // as before the key
        QVERIFY(!upgraded.dialogBarFolderFirst); // 0.52.0 had it first with no key: the whole PC again
        QCOMPARE(upgraded.folderMenu, u"auto"_s);
        QVERIFY(!upgraded.explorerTyping); // an upgrade changes nothing
        QVERIFY(!upgraded.dialogTyping); // ... as typing in a folder's window
        QVERIFY(!upgraded.pasteFileEnabled); // new: off, as 截图 is
        upgraded.explorerTyping = true;
        upgraded.dialogTyping = false;
        upgraded.dialogBarHover = true;
        upgraded.save();
        ws::Settings chosen;
        chosen.load();
        QVERIFY(chosen.explorerTyping && !chosen.dialogTyping && chosen.dialogBarHover); // once written, its own

        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Launcher/FolderMenu"_s, u"sideways"_s);
            ini.setValue(u"PasteFile/Enabled"_s, true);
            ini.setValue(u"PasteFile/CtrlV"_s, false);
        }
        ws::Settings written;
        written.load();
        QCOMPARE(written.folderMenu, u"auto"_s); // a stranger: as before
        QVERIFY(written.pasteFileEnabled && !written.pasteFileCtrlV && written.pasteFileMenu);
    }

    // GitHub #44: the other sorts and the double-click setting. A click opens
    // by default; every sort name is kept, and a stranger reads as the best match.
    // A number written by hand that is none ("abc", "", "1h") reads as the
    // default, not as the 0 a failed conversion gives ("每 0 小时", GitHub
    // #114); a 0 written as one stays 0 (the WebDAV folders: only at start).
    void numbersWrittenByHand()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        const ws::Settings d;
        const auto read = [](const QString& key, const QVariant& value) {
            {
                QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
                ini.setValue(key, value);
            }
            ws::Settings s;
            s.load();
            return s;
        };
        for (const QString& text : {u"abc"_s, QString(), u"1h"_s}) {
            QCOMPARE(read(u"Network/VerifyHoursUnwatched"_s, text).networkVerifyHoursUnwatched, d.networkVerifyHoursUnwatched);
            QCOMPARE(read(u"Network/Threads"_s, text).networkThreads, d.networkThreads);
        }
        QCOMPARE(read(u"Network/VerifyHoursUnwatched"_s, u"0"_s).networkVerifyHoursUnwatched, 0);
        QCOMPARE(read(u"Network/VerifyHoursUnwatched"_s, u"6"_s).networkVerifyHoursUnwatched, 6);
        QCOMPARE(read(u"Network/Threads"_s, u"8"_s).networkThreads, 8);
        QCOMPARE(read(u"Content/MaxFileSizeMB"_s, u"lots"_s).contentMaxSizeMB[0], d.contentMaxSizeMB[0]);
    }

    void sortAndDoubleClick()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings fresh;
        fresh.load();
        QCOMPARE(fresh.sort, u"match"_s);
        QVERIFY(!fresh.doubleClickToOpen);
        QVERIFY(!fresh.clickPreviews);
        QVERIFY(!fresh.defaultSystemMenu);
        QCOMPARE(fresh.favoriteStyle, u"list"_s);
        QVERIFY(!fresh.favoriteTiles());
        QVERIFY(!fresh.favoriteIconsOnly());
        QCOMPARE(fresh.favoriteTileLines, 3);
        QVERIFY(fresh.pinnedOnTop);
        QVERIFY(!fresh.keepPinned);
        QVERIFY(!fresh.pinnedCloses);
        QVERIFY(!fresh.clipboardKeepPinned);
        QVERIFY(fresh.previewFollowsPointer);
        QVERIFY(fresh.previewRestore); // GitHub #258: a preview left open comes back, unless turned off
        QVERIFY(!fresh.clipboardPreviewRestore); // the clipboard's closes with it (GitHub #174), unless turned on
        QVERIFY(fresh.clipboardLinkTitles); // a link's preview says what page it is (GitHub #573), unless turned off
        QVERIFY(!fresh.clipboardMaskSecrets); // a key copied is listed as any text (GitHub #590), unless turned on
        QVERIFY(!fresh.clipboardPrivateWindows); // what is copied in a private window stays out (GitHub #789), unless turned on
        QVERIFY(fresh.searchWindows); // the open windows are listed (GitHub #591), unless turned off
        QCOMPARE(fresh.pluginMaxResident, 8); // GitHub #252

        for (const QStringView name : ws::kSortNames) {
            ws::Settings s;
            s.load();
            s.sort = name.toString();
            s.doubleClickToOpen = true;
            s.clickPreviews = true;
            s.defaultSystemMenu = true;
            s.favoriteStyle = u"icons"_s;
            s.favoriteTileLines = 6;
            s.pinnedOnTop = false;
            s.keepPinned = true;
            s.pinnedCloses = true;
            s.clipboardKeepPinned = true;
            s.previewFollowsPointer = false;
            s.previewRestore = false;
            s.clipboardPreviewRestore = true;
            s.clipboardLinkTitles = false;
            s.clipboardMaskSecrets = true;
            s.clipboardPrivateWindows = true;
            s.searchWindows = false;
            s.pluginMaxResident = 0; // no limit
            s.save();
            ws::Settings back;
            back.load();
            QCOMPARE(back.sort, name.toString());
            QVERIFY(back.doubleClickToOpen);
            QVERIFY(back.clickPreviews);
            QVERIFY(back.defaultSystemMenu);
            QCOMPARE(back.favoriteStyle, u"icons"_s);
            QVERIFY(back.favoriteTiles());
            QVERIFY(back.favoriteIconsOnly());
            QCOMPARE(back.favoriteTileLines, 6);
            QVERIFY(!back.pinnedOnTop);
            QVERIFY(back.keepPinned);
            QVERIFY(back.pinnedCloses);
            QVERIFY(back.clipboardKeepPinned);
            QVERIFY(!back.previewFollowsPointer);
            QVERIFY(!back.previewRestore);
            QVERIFY(back.clipboardPreviewRestore);
            QVERIFY(!back.clipboardLinkTitles);
            QVERIFY(back.clipboardMaskSecrets);
            QVERIFY(back.clipboardPrivateWindows);
            QVERIFY(!back.searchWindows);
            QCOMPARE(back.pluginMaxResident, 0);
        }
        { // the cap is kept within reason, whatever the file says
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.setValue(u"Plugins/MaxResident"_s, 500);
            raw.sync();
            ws::Settings clamped;
            clamped.load();
            QCOMPARE(clamped.pluginMaxResident, 64);
            raw.setValue(u"Plugins/MaxResident"_s, -3);
            raw.sync();
            clamped.load();
            QCOMPARE(clamped.pluginMaxResident, 0);
            raw.setValue(u"Plugins/MaxResident"_s, 8);
            raw.sync();
        }
        QCOMPARE(ws::sortIndex(u"newest"), 1);
        QCOMPARE(ws::sortIndex(u"smallest"), 7);
        QCOMPARE(ws::sortIndex(u"nonsense"), 0);

        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Results/Sort"_s, u"alphabetical"_s);
        }
        ws::Settings odd;
        odd.load();
        QCOMPARE(odd.sort, u"match"_s);
    }

    // GitHub #52: a new install starts with auto and the known folders; an
    // older file, which indexed whole disks, goes on so (and says so in the
    // file). The folders stay as written: an emptied list is not filled again.
    void indexScope()
    {
        QTemporaryDir fresh;
        QVERIFY(fresh.isValid());
        ws::Settings::useProfile(fresh.path());
        ws::Settings installed;
        installed.load();
        QCOMPARE(installed.indexScope, u"auto"_s);
        QCOMPARE(installed.indexFolders, ws::Settings::defaultIndexFolders());
        QCOMPARE(installed.folderVerifyHours, 24);
        QCOMPARE(installed.followIndexedLinks, false);
        QCOMPARE(QSettings(settled(ws::Settings::filePath()), QSettings::IniFormat).value(u"Index/Scope"_s).toString(), u"auto"_s);

        QTemporaryDir old;
        QVERIFY(old.isValid());
        ws::Settings::useProfile(old.path());
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Index/RescanOnStartup"_s, true);
        }
        ws::Settings upgraded;
        upgraded.load();
        QCOMPARE(upgraded.indexScope, u"drives"_s);
        QCOMPARE(QSettings(settled(ws::Settings::filePath()), QSettings::IniFormat).value(u"Index/Scope"_s).toString(), u"drives"_s);
        ws::Settings again;
        again.load();
        QCOMPARE(again.indexScope, u"drives"_s);

        // Kept as written, nested ones and variables too; an empty list stays empty.
        const QStringList written {u"D:\\Work"_s, u"D:\\Work\\Sub"_s, u"%USERPROFILE%\\Desktop"_s, u"E:\\"_s};
        again.indexScope = u"folders"_s;
        again.indexFolders = written;
        again.folderVerifyHours = 4;
        again.followIndexedLinks = true;
        again.save();
        ws::Settings back;
        back.load();
        QCOMPARE(back.indexScope, u"folders"_s);
        QCOMPARE(back.indexFolders, written);
        QCOMPARE(back.folderVerifyHours, 4);
        QCOMPARE(back.followIndexedLinks, true);
        back.indexFolders.clear();
        back.save();
        ws::Settings emptied;
        emptied.load();
        QVERIFY(emptied.indexFolders.isEmpty());

        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Index/Scope"_s, u"Everything"_s);
            ini.setValue(u"Index/FolderVerifyHours"_s, 1000);
        }
        ws::Settings odd;
        odd.load();
        QCOMPARE(odd.indexScope, u"auto"_s);
        QCOMPARE(odd.folderVerifyHours, 24 * 7);
    }

    // GitHub #52 review: the known folders are not written into the file
    // when it is read. A list never set follows them (OneDrive taking the
    // documents, say) until only the chosen folders are first indexed, which
    // takes them as they are then, for good; one changed in any way (by the
    // AI too, which knows no flag) is written. An emptied list stays empty.
    void indexFoldersUnset()
    {
        if (ws::Settings::defaultIndexFolders().isEmpty())
            QSKIP("no known folders on a local disk here");
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        const auto written = [] { return QSettings(settled(ws::Settings::filePath()), QSettings::IniFormat).contains(u"Index/Folders"_s); };
        ws::Settings fresh;
        fresh.load();
        QVERIFY(!fresh.indexFoldersChosen);
        QCOMPARE(fresh.indexFolders, ws::Settings::defaultIndexFolders());
        QVERIFY(!written());
        fresh.save();
        QVERIFY(!written());
        ws::Settings same;
        same.load();
        QVERIFY(!same.indexFoldersChosen);

        // The first time the chosen folders are in effect: taken, once.
        QVERIFY(fresh.chooseDefaultIndexFolders());
        QVERIFY(fresh.indexFoldersChosen);
        QCOMPARE(fresh.indexFolders, ws::Settings::defaultIndexFolders());
        QVERIFY(!fresh.chooseDefaultIndexFolders());
        fresh.save();
        QVERIFY(written());
        ws::Settings taken;
        taken.load();
        QVERIFY(taken.indexFoldersChosen);
        QCOMPARE(taken.indexFolders, ws::Settings::defaultIndexFolders());
        QVERIFY(!taken.chooseDefaultIndexFolders());

        // Emptied: stays so, and is not filled again.
        taken.indexFolders.clear();
        taken.save();
        ws::Settings emptied;
        emptied.load();
        QVERIFY(emptied.indexFoldersChosen);
        QVERIFY(!emptied.chooseDefaultIndexFolders());
        QVERIFY(emptied.indexFolders.isEmpty());

        // Changed without the flag (an edit that knows nothing of it): written all the same.
        QTemporaryDir other;
        QVERIFY(other.isValid());
        ws::Settings::useProfile(other.path());
        ws::Settings edited;
        edited.load();
        edited.indexFolders.removeLast();
        ws::Settings takenAsIs = edited; // the chosen folders come into effect after that edit
        QCOMPARE(takenAsIs.chooseDefaultIndexFolders(), !edited.indexFolders.isEmpty());
        QCOMPARE(takenAsIs.indexFolders, edited.indexFolders); // not put back to the known ones
        edited.save();
        QVERIFY(written());
        ws::Settings back;
        back.load();
        QVERIFY(back.indexFoldersChosen);
        QCOMPARE(back.indexFolders, edited.indexFolders);
    }

    // GitHub #52 review: whether only the chosen folders are indexed. Never
    // with the disks read whole, nor with drives; while the index service is
    // wanted and only on its way (stopped, starting, not answering), whole
    // disks for folders and auto alike: else every login that comes before
    // the service would drop the rest of each disk and read it again.
    void foldersInEffect()
    {
        using State = ws::ntfs::ServiceState;
        ws::Settings s;
        const auto in = [&](const char* scope, const char* access, bool walked, bool elevated, bool wanted, State state) {
            s.indexScope = QString::fromLatin1(scope);
            s.indexAccess = QString::fromLatin1(access);
            return s.foldersInEffect(walked, elevated, wanted, state);
        };
        // Read whole (through the service, or as administrator), or drives: never.
        QVERIFY(!in("folders", "auto", false, false, true, State::Running));
        QVERIFY(!in("folders", "direct", false, true, false, State::Unknown));
        QVERIFY(!in("drives", "walk", true, false, false, State::Unknown));
        QVERIFY(!in("drives", "auto", true, false, true, State::NotInstalled));
        // Walked for good: told to walk, or no service (not installed, disabled).
        QVERIFY(in("folders", "walk", true, false, false, State::Unknown));
        QVERIFY(in("auto", "walk", true, false, false, State::Unknown));
        QVERIFY(in("folders", "auto", true, false, true, State::NotInstalled));
        QVERIFY(in("folders", "auto", true, false, true, State::Disabled));
        QVERIFY(in("auto", "auto", true, false, true, State::NotInstalled));
        QVERIFY(in("auto", "service", true, false, true, State::Disabled));
        // As administrator, told to use the service that is not there: folders only when told so.
        QVERIFY(in("folders", "service", true, true, true, State::NotInstalled));
        QVERIFY(!in("auto", "service", true, true, true, State::NotInstalled));
        // The service on its way: whole disks, folders or auto alike.
        for (const State state : {State::Stopped, State::Starting, State::Running, State::Unknown}) {
            QVERIFY2(!in("folders", "auto", true, false, true, state), ws::ntfs::ServiceVolumeAccess::stateName(state));
            QVERIFY2(!in("folders", "service", true, true, true, state), ws::ntfs::ServiceVolumeAccess::stateName(state));
            QVERIFY2(!in("auto", "auto", true, false, true, state), ws::ntfs::ServiceVolumeAccess::stateName(state));
        }
    }

    // As IndexService takes them: full, the letter upper case, "D:" for a
    // drive; network places and what is no full path left out.
    void indexFolderPaths()
    {
        ws::Settings s;
        s.indexFolders = {u"d:\\Work\\"_s, u"E:\\"_s, u"e:"_s, u"\\\\nas\\docs"_s, u"Documents"_s, u"F:Work"_s, u"  "_s};
        const std::vector<std::wstring> expected {L"D:\\Work", L"E:", L"E:"};
        QCOMPARE(s.indexFolderPaths(), expected);
        QVERIFY(ws::Settings::isNetworkPath(u"\\\\nas\\docs"_s));
        QVERIFY(!ws::Settings::isNetworkPath(u"C:\\Windows"_s));

        // None inside another, none on a network, every one there.
        const QStringList defaults = ws::Settings::defaultIndexFolders();
        for (const QString& f : defaults) {
            QVERIFY2(QFileInfo(f).isDir(), qPrintable(f));
            QVERIFY(!ws::Settings::isNetworkPath(f));
            for (const QString& o : defaults)
                QVERIFY2(f == o || !f.startsWith(o + u'\\', Qt::CaseInsensitive), qPrintable(f + u" in "_s + o));
        }

        // Manual input & environment variables (#421): cleaned without auto-expanding,
        // while indexFolderPath and resolvedEnvPath expand %VAR% at runtime.
        QCOMPARE(ws::Settings::cleanFolderPath(u"  \"%USERPROFILE%/Documents/\"  "_s), u"%USERPROFILE%\\Documents"_s);
        QCOMPARE(ws::Settings::cleanFolderPath(u"\"D:\\Work\\\""_s), u"D:\\Work"_s);
        QCOMPARE(ws::Settings::cleanFolderPath(u"d:"_s), u"d:\\"_s);
        QCOMPARE(ws::Settings::cleanFolderPath(u"%TEMP%"_s), u"%TEMP%"_s);
        QVERIFY(ws::Settings::hasEnvVar(u"%TEMP%"_s));
        QVERIFY(ws::Settings::hasEnvVar(u"%USERPROFILE%\\Projects"_s));
        QVERIFY(!ws::Settings::hasEnvVar(u"D:\\100%_done"_s));
        QVERIFY(!ws::Settings::hasEnvVar(u"D:\\a%%b"_s));
        const QString resolvedTemp = ws::Settings::resolvedEnvPath(u"%TEMP%"_s);
        QVERIFY(!resolvedTemp.isEmpty());
        QVERIFY(QFileInfo(resolvedTemp).isDir());
        QVERIFY(ws::Settings::resolvedEnvPath(u"C:\\Windows"_s).isEmpty()); // no %VAR%
        QVERIFY(ws::Settings::resolvedEnvPath(u"%WINSHUN_NO_SUCH_VAR_421%\\Sub"_s).isEmpty()); // unresolved

        // %VAR% paths survive save/load verbatim and still expand in indexFolderPaths() and crawlRules().
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings envSettings;
        envSettings.load();
        envSettings.indexFolders = {u"%TEMP%"_s, u"%WINSHUN_NO_SUCH_VAR_421%\\Work"_s};
        envSettings.indexFoldersChosen = true;
        envSettings.excludedPaths = {u"%TEMP%"_s, u"%WINSHUN_NO_SUCH_VAR_421%\\Cache"_s};
        envSettings.save();

        ws::Settings loaded;
        loaded.load();
        QCOMPARE(loaded.indexFolders, envSettings.indexFolders);
        QCOMPARE(loaded.excludedPaths, envSettings.excludedPaths);
        const std::vector<std::wstring> indexed = loaded.indexFolderPaths();
        QCOMPARE(indexed.size(), std::size_t(1)); // unresolved env var skipped, %TEMP% expanded
        QCOMPARE(indexed.front(), ws::Settings::indexFolderPath(resolvedTemp));
        const ws::CrawlRules rules = loaded.crawlRules();
        QVERIFY(std::ranges::any_of(rules.excludedPaths, [&](const std::wstring& p) {
            return _wcsicmp(p.c_str(), ws::Settings::excludedCompareKey(resolvedTemp).c_str()) == 0;
        }));
    }

    // `WinShun.exe --settings --settings-at 9,0` to a copy that is running: the place travels
    // with the command (it was dropped, and the window opened on its first page).
    void settingsCommandCarriesThePlace()
    {
        namespace sc = ws::settingscommand;
        QCOMPARE(sc::make({}), u"settings"_s);
        QCOMPARE(sc::make(u"9,0"_s), u"settings:9,0"_s);
        QCOMPARE(sc::make(u"indexAccess"_s), u"settings:indexAccess"_s);
        QString place = u"left over"_s;
        QVERIFY(sc::parse(u"settings"_s, &place));
        QVERIFY(place.isEmpty());
        QVERIFY(sc::parse(u"settings:9,1"_s, &place));
        QCOMPARE(place, u"9,1"_s);
        QVERIFY(sc::parse(u"settings:indexAccess"_s, &place));
        QCOMPARE(place, u"indexAccess"_s);
        QVERIFY(sc::parse(u"settings:"_s, &place)); // no place: just open
        QVERIFY(place.isEmpty());
        QVERIFY(sc::parse(u"settings"_s, nullptr));
        // Other commands are not this one.
        for (const QString& other : {u"toggle"_s, u"quit"_s, u"show"_s, u"query:settings"_s, u"settingsx"_s, QString()})
            QVERIFY2(!sc::parse(other, &place), qPrintable(other));
        // What make() builds, parse() reads back.
        for (const QString& at : {u"0,0"_s, u"9,2"_s, u"indexAccess"_s}) {
            QVERIFY(sc::parse(sc::make(at), &place));
            QCOMPARE(place, at);
        }
    }

    // 单击一条时: a choice of four (none | select | copy | paste). The 单击粘贴 switch it was, left on, is "paste".
    void clipboardClickActionAndTheOldSwitch()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        ws::Settings fresh;
        fresh.load();
        QCOMPARE(fresh.clipboardClickAction, u"select"_s);
        for (const QString& action : {u"none"_s, u"copy"_s, u"paste"_s, u"select"_s}) {
            fresh.clipboardClickAction = action;
            QVERIFY(fresh.saveChecked());
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.clipboardClickAction, action);
        }
        const auto write = [](const std::optional<bool>& oldSwitch, const QString& action = {}) {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.remove(u"Clipboard/ClickAction"_s);
            raw.remove(u"Clipboard/ClickToPaste"_s);
            if (oldSwitch)
                raw.setValue(u"Clipboard/ClickToPaste"_s, *oldSwitch);
            if (!action.isEmpty())
                raw.setValue(u"Clipboard/ClickAction"_s, action);
            raw.sync();
        };
        const auto loaded = [] {
            ws::Settings s;
            s.load();
            return s;
        };
        write(true);
        ws::Settings upgraded = loaded();
        QCOMPARE(upgraded.clipboardClickAction, u"paste"_s);
        QVERIFY(upgraded.saveChecked());
        QVERIFY(!QSettings(settled(ws::Settings::filePath()), QSettings::IniFormat).contains(u"Clipboard/ClickToPaste"_s));
        write(false);
        QCOMPARE(loaded().clipboardClickAction, u"select"_s);
        write(true, u"copy"_s); // the new key wins over a left-over switch
        QCOMPARE(loaded().clipboardClickAction, u"copy"_s);
        write(std::nullopt, u"bogus"_s);
        QCOMPARE(loaded().clipboardClickAction, u"select"_s);
    }

    void clipboardScreenshotsPreferenceAndPolicy()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());

        // Fresh install: both copied images and Win顺 screenshots default on ("all").
        ws::Settings fresh;
        fresh.load();
        QVERIFY(fresh.clipboardImages);
        QCOMPARE(fresh.clipboardScreenshots, u"all"_s);

        // Independent round-trip of all valid modes, even when Clipboard/Images is off.
        fresh.clipboardImages = false;
        for (const QString& mode : {u"all"_s, u"copied"_s, u"off"_s}) {
            fresh.clipboardScreenshots = mode;
            QVERIFY(fresh.saveChecked());
            ws::Settings restored;
            restored.load();
            QVERIFY(!restored.clipboardImages);
            QCOMPARE(restored.clipboardScreenshots, mode);
        }

        // Legacy INI without Clipboard/Screenshots: follows Clipboard/Images so users who had
        // images off do not suddenly start recording screenshots on upgrade.
        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.setValue(u"Clipboard/Images"_s, false);
            raw.remove(u"Clipboard/Screenshots"_s);
            raw.sync();
        }
        ws::Settings migratedOff;
        migratedOff.load();
        QVERIFY(!migratedOff.clipboardImages);
        QCOMPARE(migratedOff.clipboardScreenshots, u"off"_s);

        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.setValue(u"Clipboard/Images"_s, true);
            raw.remove(u"Clipboard/Screenshots"_s);
            raw.sync();
        }
        ws::Settings migratedOn;
        migratedOn.load();
        QVERIFY(migratedOn.clipboardImages);
        QCOMPARE(migratedOn.clipboardScreenshots, u"all"_s);

        // Corrupt values fall back to the same default (respecting Clipboard/Images).
        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.setValue(u"Clipboard/Images"_s, false);
            raw.setValue(u"Clipboard/Screenshots"_s, u"bogus"_s);
            raw.sync();
        }
        ws::Settings invalidOff;
        invalidOff.load();
        QCOMPARE(invalidOff.clipboardScreenshots, u"off"_s);

        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.setValue(u"Clipboard/Images"_s, true);
            raw.setValue(u"Clipboard/Screenshots"_s, u"  COPIED  "_s);
            raw.sync();
        }
        ws::Settings normalized;
        normalized.load();
        QCOMPARE(normalized.clipboardScreenshots, u"copied"_s);

        // Recording decision matrix: clipboardImages governs non-screenshot images,
        // clipboardScreenshots governs Win顺 screenshots independently.
        ws::Settings s = ws::Settings::defaults();
        s.clipboard = true;

        // Master switch off or paused blocks everything.
        s.clipboard = false;
        s.clipboardImages = true;
        s.clipboardScreenshots = u"all"_s;
        for (bool copy : {false, true}) {
            for (bool shot : {false, true})
                QVERIFY(!s.shouldRecordClipboardImage(copy, shot, false));
        }
        s.clipboard = true;
        for (bool copy : {false, true}) {
            for (bool shot : {false, true})
                QVERIFY(!s.shouldRecordClipboardImage(copy, shot, true));
        }

        // Images on, screenshots = copied: copied pictures & copied screenshots recorded;
        // pin/save screenshots (copy=false) are NOT recorded.
        s.clipboardImages = true;
        s.clipboardScreenshots = u"copied"_s;
        QVERIFY(s.shouldRecordClipboardImage(true, false));
        QVERIFY(s.shouldRecordClipboardImage(false, false));
        QVERIFY(s.shouldRecordClipboardImage(true, true));
        QVERIFY(!s.shouldRecordClipboardImage(false, true));

        // Images on, screenshots = off: copied pictures recorded, screenshots never recorded.
        s.clipboardScreenshots = u"off"_s;
        QVERIFY(s.shouldRecordClipboardImage(true, false));
        QVERIFY(!s.shouldRecordClipboardImage(true, true));
        QVERIFY(!s.shouldRecordClipboardImage(false, true));

        // Images off, screenshots = all / copied: screenshots still recorded independently!
        s.clipboardImages = false;
        s.clipboardScreenshots = u"all"_s;
        QVERIFY(!s.shouldRecordClipboardImage(true, false));
        QVERIFY(!s.shouldRecordClipboardImage(false, false));
        QVERIFY(s.shouldRecordClipboardImage(true, true));
        QVERIFY(s.shouldRecordClipboardImage(false, true));

        s.clipboardScreenshots = u"copied"_s;
        QVERIFY(!s.shouldRecordClipboardImage(true, false));
        QVERIFY(s.shouldRecordClipboardImage(true, true));
        QVERIFY(!s.shouldRecordClipboardImage(false, true));
    }

    void settingsEdgeScrollPreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());

        // Default is standard.
        ws::Settings fresh;
        fresh.load();
        QCOMPARE(fresh.settingsEdgeScroll, u"standard"_s);

        // All valid modes round-trip cleanly.
        for (const QString& mode : {u"off"_s, u"light"_s, u"standard"_s, u"steady"_s}) {
            fresh.settingsEdgeScroll = mode;
            QVERIFY(fresh.saveChecked());
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.settingsEdgeScroll, mode);
        }

        // Case/whitespace is normalized and invalid values fall back to standard.
        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.setValue(u"Appearance/SettingsEdgeScroll"_s, u"  STEADY "_s);
            raw.sync();
        }
        ws::Settings normalized;
        normalized.load();
        QCOMPARE(normalized.settingsEdgeScroll, u"steady"_s);

        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.setValue(u"Appearance/SettingsEdgeScroll"_s, u"bogus"_s);
            raw.sync();
        }
        ws::Settings fallback;
        fallback.load();
        QCOMPARE(fallback.settingsEdgeScroll, u"standard"_s);
    }

    // 拾穗计划's works already shown: empty on a new profile (the settings
    // window's first opening fills it), and a list of one comes back as a list
    // of one (INI files write it as a bare string).
    void gleaningSeenWorksRoundTrip()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());

        ws::Settings fresh;
        fresh.load();
        QVERIFY(fresh.gleaningSeenWorks.isEmpty());

        for (const QStringList& seen : {QStringList {u"winshun"_s}, QStringList {u"winshun"_s, u"macshun"_s}}) {
            fresh.gleaningSeenWorks = seen;
            QVERIFY(fresh.saveChecked());
            ws::Settings restored;
            restored.load();
            QCOMPARE(restored.gleaningSeenWorks, seen);
        }
    }

    void dialogJumpShortcut()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());
        const QString path = settled(ws::Settings::filePath());
        const QString key = u"Launcher/DialogJumpHotkey"_s;
        const auto roundTrip = [&] {
            ws::Settings settings;
            settings.load();
            settings.save();
            return QSettings(settled(path), QSettings::IniFormat).value(key).toString();
        };
        QCOMPARE(roundTrip(), u"Ctrl+G"_s);
        ws::Settings settings;
        settings.hotkey = u"Ctrl+Q"_s;
        QVERIFY(settings.dialogJumpHotkeyTaken(u"control+q"_s));
        QVERIFY(settings.dialogJumpHotkeyTaken(settings.previewHotkey));
        QVERIFY(settings.dialogJumpHotkeyTaken(u"Ctrl+1"_s));
        QVERIFY(!settings.dialogJumpHotkeyTaken(u"Ctrl+G"_s)); // clipboard group search is local
        {
            QSettings ini(path, QSettings::IniFormat);
            ini.setValue(u"Launcher/DialogJump"_s, false);
            ini.setValue(key, u"Ctrl+Q"_s);
        }
        QCOMPARE(roundTrip(), u"Ctrl+Q"_s);
        QVERIFY(!QSettings(path, QSettings::IniFormat).value(u"Launcher/DialogJump"_s).toBool());
        for (const auto& invalid : {u""_s, u"A"_s, u"Shift+A"_s, u"Ctrl+V"_s, u"Alt+F4"_s, u"Alt+B"_s, u"Ctrl+Q+G"_s}) {
            QSettings(path, QSettings::IniFormat).setValue(key, invalid);
            QCOMPARE(roundTrip(), u"Ctrl+G"_s);
        }
    }

    // GitHub #438: dialog bar empty-query sources default all on, persist
    // selectively (including all off), and default on when upgrading old INIs.
    void dialogBarSuggestionSourcesPreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());

        ws::Settings fresh;
        fresh.load();
        QVERIFY(fresh.dialogBarSuggestOpen);
        QVERIFY(fresh.dialogBarSuggestClipboard);
        QVERIFY(fresh.dialogBarSuggestFavorites);
        QVERIFY(fresh.dialogBarSuggestRecent);

        fresh.dialogBarSuggestClipboard = false;
        fresh.dialogBarSuggestRecent = false;
        QVERIFY(fresh.saveChecked());
        ws::Settings partial;
        partial.load();
        QVERIFY(partial.dialogBarSuggestOpen);
        QVERIFY(!partial.dialogBarSuggestClipboard);
        QVERIFY(partial.dialogBarSuggestFavorites);
        QVERIFY(!partial.dialogBarSuggestRecent);

        // All four off is valid (search-only dialog bar).
        partial.dialogBarSuggestOpen = false;
        partial.dialogBarSuggestFavorites = false;
        QVERIFY(partial.saveChecked());
        ws::Settings none;
        none.load();
        QVERIFY(!none.dialogBarSuggestOpen);
        QVERIFY(!none.dialogBarSuggestClipboard);
        QVERIFY(!none.dialogBarSuggestFavorites);
        QVERIFY(!none.dialogBarSuggestRecent);

        QTemporaryDir older;
        QVERIFY(older.isValid());
        ws::Settings::useProfile(older.path());
        {
            QSettings ini(settled(ws::Settings::filePath()), QSettings::IniFormat);
            ini.setValue(u"Launcher/DialogBarSuggestions"_s, true);
            ini.sync();
        }
        ws::Settings upgraded;
        upgraded.load();
        QVERIFY(upgraded.dialogBarSuggestOpen && upgraded.dialogBarSuggestClipboard
            && upgraded.dialogBarSuggestFavorites && upgraded.dialogBarSuggestRecent);
    }

    // GitHub #440: hover tip categories default all on, persist selectively,
    // upgrade cleanly, and recover if a hand-edited INI turns all three off.
    void hoverTipKindsPreference()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());

        ws::Settings fresh;
        fresh.load();
        QVERIFY(fresh.hoverTips);
        QVERIFY(fresh.hoverTipsInterface);
        QVERIFY(fresh.hoverTipsActions);
        QVERIFY(fresh.hoverTipsPaths);

        fresh.hoverTipsInterface = false;
        QVERIFY(fresh.saveChecked());
        ws::Settings restored;
        restored.load();
        QVERIFY(restored.hoverTips);
        QVERIFY(!restored.hoverTipsInterface);
        QVERIFY(restored.hoverTipsActions);
        QVERIFY(restored.hoverTipsPaths);

        // Hand-edited all-false recovers to all-true (use Appearance/HoverTips=false for off).
        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.setValue(u"Appearance/HoverTipsInterface"_s, false);
            raw.setValue(u"Appearance/HoverTipsActions"_s, false);
            raw.setValue(u"Appearance/HoverTipsPaths"_s, false);
            raw.sync();
        }
        ws::Settings recovered;
        recovered.load();
        QVERIFY(recovered.hoverTipsInterface && recovered.hoverTipsActions && recovered.hoverTipsPaths);
    }

    // GitHub #874: idle timeout for clearing the search box on reopen, legacy
    // Launcher/ClearOnOpen migration, clamping, and wall-clock elapsed boundary.
    void clearAfterMinutesPreferenceAndTrigger()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        ws::Settings::useProfile(profile.path());

        ws::Settings fresh;
        fresh.load();
        QCOMPARE(fresh.clearAfterMinutes, -1);

        // Save 10 minutes -> persists new key and keeps legacy ClearOnOpen=false.
        fresh.clearAfterMinutes = 10;
        QVERIFY(fresh.saveChecked());
        ws::Settings loaded;
        loaded.load();
        QCOMPARE(loaded.clearAfterMinutes, 10);
        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            QCOMPARE(raw.value(u"Launcher/ClearAfterMinutes"_s).toInt(), 10);
            QCOMPARE(raw.value(u"Launcher/ClearOnOpen"_s).toBool(), false);
        }

        // Save 0 (every opening) -> legacy ClearOnOpen stays true.
        loaded.clearAfterMinutes = 0;
        QVERIFY(loaded.saveChecked());
        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            QCOMPARE(raw.value(u"Launcher/ClearAfterMinutes"_s).toInt(), 0);
            QCOMPARE(raw.value(u"Launcher/ClearOnOpen"_s).toBool(), true);
        }

        // Out-of-range hand edits clamp cleanly to [-1, 1440].
        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.setValue(u"Launcher/ClearAfterMinutes"_s, 9999);
            raw.sync();
        }
        ws::Settings high;
        high.load();
        QCOMPARE(high.clearAfterMinutes, 1440);
        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.setValue(u"Launcher/ClearAfterMinutes"_s, -5);
            raw.sync();
        }
        ws::Settings low;
        low.load();
        QCOMPARE(low.clearAfterMinutes, -1);

        // Legacy profile with only Launcher/ClearOnOpen=true migrates to 0 (every opening).
        QTemporaryDir legacyOn;
        QVERIFY(legacyOn.isValid());
        ws::Settings::useProfile(legacyOn.path());
        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.setValue(u"Launcher/ClearOnOpen"_s, true);
            raw.sync();
        }
        ws::Settings migrated;
        migrated.load();
        QCOMPARE(migrated.clearAfterMinutes, 0);

        // Trigger boundaries (wall-clock ms so sleep/hibernate counts as idle).
        constexpr qint64 t0 = 1'700'000'000'000LL;
        QVERIFY(!ws::Settings::shouldClearSearchOnOpen(-1, t0, t0 + 86'400'000LL));
        QVERIFY(ws::Settings::shouldClearSearchOnOpen(0, 0, t0));
        QVERIFY(ws::Settings::shouldClearSearchOnOpen(0, t0, t0));
        QVERIFY(!ws::Settings::shouldClearSearchOnOpen(10, 0, t0));
        QVERIFY(!ws::Settings::shouldClearSearchOnOpen(10, t0, t0 + 10 * 60'000LL - 1));
        QVERIFY(ws::Settings::shouldClearSearchOnOpen(10, t0, t0 + 10 * 60'000LL));
        QVERIFY(ws::Settings::shouldClearSearchOnOpen(10, t0, t0 + 2 * 3600'000LL));
        QVERIFY(!ws::Settings::shouldClearSearchOnOpen(10, t0, t0 - 60'000LL)); // clock moved backwards
    }

    void favoriteStyleMigratesLegacyFlagAndFallbacksCleanly()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        ws::Settings::useProfile(dir.path());

        // Legacy profile with only Results/FavoriteTiles=true migrates to "tiles".
        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.setValue(u"Results/FavoriteTiles"_s, true);
            raw.sync();
        }
        ws::Settings legacy;
        legacy.load();
        QCOMPARE(legacy.favoriteStyle, u"tiles"_s);
        QVERIFY(legacy.favoriteTiles());
        QVERIFY(!legacy.favoriteIconsOnly());

        // Saving "icons" persists Results/FavoriteStyle=icons and keeps legacy FavoriteTiles=true.
        legacy.favoriteStyle = u"icons"_s;
        legacy.save();
        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            QCOMPARE(raw.value(u"Results/FavoriteStyle"_s).toString(), u"icons"_s);
            QCOMPARE(raw.value(u"Results/FavoriteTiles"_s).toBool(), true);
        }
        ws::Settings icons;
        icons.load();
        QCOMPARE(icons.favoriteStyle, u"icons"_s);
        QVERIFY(icons.favoriteTiles());
        QVERIFY(icons.favoriteIconsOnly());

        // Saving "list" sets legacy FavoriteTiles=false.
        icons.favoriteStyle = u"list"_s;
        icons.save();
        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            QCOMPARE(raw.value(u"Results/FavoriteStyle"_s).toString(), u"list"_s);
            QCOMPARE(raw.value(u"Results/FavoriteTiles"_s).toBool(), false);
        }

        // Invalid value falls back to "list".
        {
            QSettings raw(settled(ws::Settings::filePath()), QSettings::IniFormat);
            raw.setValue(u"Results/FavoriteStyle"_s, u"grid"_s);
            raw.sync();
        }
        ws::Settings bad;
        bad.load();
        QCOMPARE(bad.favoriteStyle, u"list"_s);
        QVERIFY(!bad.favoriteTiles());
        QVERIFY(!bad.favoriteIconsOnly());
    }
};

QTEST_GUILESS_MAIN(SettingsTest)
#include "tst_settings.moc"
