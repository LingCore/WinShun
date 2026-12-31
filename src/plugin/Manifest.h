#pragma once

// A plugin's plugin.json (the plugin design, §1.3 and appendix B): read,
// checked, and kept as plain values. Errors are sentences for the settings
// page ("commands[0].keyword 含空格"). Unknown fields are ignored; a
// `manifest` newer than kManifestVersion is refused.

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QString>
#include <QStringList>
#include <QStringView>

#include <cstdint>
#include <optional>
#include <utility>

namespace ws::plugin {

inline constexpr int kManifestVersion = 1;
inline constexpr const char* kProtocolVersion = "1";

// A string, or {zh, zh_TW, en, ru}: shown in the interface's language.
struct Text {
    QString zh;
    QString en;
    QString ru {};
    QString zhTw {};
    bool isEmpty() const noexcept { return zh.isEmpty() && en.isEmpty() && ru.isEmpty() && zhTw.isEmpty(); }
    static Text fromObject(const QJsonObject& o);
    QString pick(const QString& locale) const; // the locale's, else fallback
    friend bool operator==(const Text&, const Text&) = default;
};

enum class Permission : std::uint32_t {
    FilesWrite = 1u << 0,
    Processes = 1u << 1,
    ClipboardRead = 1u << 2,
    ClipboardWrite = 1u << 3,
    Ui = 1u << 4,
    Network = 1u << 5,
    WinshunSearch = 1u << 6,
    WinshunOpen = 1u << 7,
    WinshunHistory = 1u << 8,
    FilesRead = 1u << 9,
    WinshunContent = 1u << 10,
    Notifications = 1u << 11, // winshun/notify with "toast": a system notification (Host gates it)
    NetworkListen = 1u << 12, // it opens ports for devices nearby (a declaration)
    SystemSettings = 1u << 13, // change Windows settings; switch-provider integration
    // Runs as administrator when Win顺 itself does (never a UAC prompt of its
    // own): only runtime.program exe, not with sandbox strict, and only from
    // its own folder (Host::runsElevated).
    Elevated = 1u << 14,
    // Win顺's own settings backup, made for it and restored from a file of its
    // (backup_export, backup_restore: the cloud backup plugin, GitHub #276).
    WinshunBackup = 1u << 15,
    // Shut down, restart, sleep or hibernate the computer (the `power` tool, 0.41.0).
    // Win顺 does it: a plugin's restricted token has no shutdown privilege.
    SystemPower = 1u << 16,
    // The words selected in the window in front (the `selected_text` tool,
    // 0.41.0). Win顺 reads them: a plugin's job keeps it from other programs'
    // windows (app/platform/SelectedText.h).
    SelectionRead = 1u << 17,
    // Those words written over (the `replace_selection` tool), by Win顺 again.
    SelectionWrite = 1u << 18,
};

struct Permissions {
    std::uint32_t flags = 0;
    QStringList readPaths; // files:read: what it says it reads (a declaration)
    QStringList listens; // network:listen: the ports it says it opens ("TCP 53317-53320")
    bool has(Permission p) const noexcept { return (flags & static_cast<std::uint32_t>(p)) != 0; }
    QStringList names() const; // "processes", "clipboard:read" …
    friend bool operator==(const Permissions&, const Permissions&) = default;
};
std::optional<Permission> permissionFromName(QStringView name);
QString permissionName(Permission p);

enum class RunMode { Once, Resident };
enum class Program { Python, Pwsh, PowerShell, Node, Exe };
enum class Encoding { Utf8, Oem };
enum class StartWhen { Lazy, Eager };
enum class SandboxLevel { Normal, Strict };

struct Runtime {
    RunMode mode = RunMode::Once;
    Program program = Program::Python;
    QString programPath; // Program::Exe: relative to the plugin folder
    QString hostQtVersion; // nonempty: opt in to the host's Qt, major.minor[.minimumPatch]
    QStringList args;
    QString script; // relative to the plugin folder; empty for Exe
    QString cwd; // relative to the plugin folder; empty: the folder
    QList<std::pair<QString, QString>> env;
    Encoding encoding = Encoding::Utf8;
    int timeoutMs = 0; // one query; filled in with the mode's default
    int debounceMs = 0;
    int idleExitSec = 600; // resident; 0: never
    StartWhen start = StartWhen::Lazy;
    int memoryMB = 512;
    SandboxLevel sandbox = SandboxLevel::Normal;
    friend bool operator==(const Runtime&, const Runtime&) = default;
};

struct Trigger {
    enum class Kind { Regex, Push, Files };
    Kind kind = Kind::Regex;
    QString regex; // Regex
    int minLength = 1;
    int maxLength = 64;
    int maxItems = 3; // Push: how many rows it may push (3 at most)
    QString fileKind; // Files: file | folder | any
    QStringList extensions;
    int maxFiles = 20;
    Text title; // Files: the result menu's entry ("用局域网发送…"); empty: the command's title
    QString setting; // Files: the entry shows only while this bool setting is on ("if")
    friend bool operator==(const Trigger&, const Trigger&) = default;
};

// Lightweight content-matched command suggestion (commands[].suggest):
// evaluated by the host without waking the plugin process or sending network
// requests; Enter fills `<keyword> <input>` to run the command.
struct Suggest {
    QString regex;
    int minLength = 1;
    int maxLength = 4096;
    bool whenEmpty = true; // true: only when no direct local file/app result matched
    Text title; // empty: the command's title
    Text subtitle; // empty: the host's default hint
    friend bool operator==(const Suggest&, const Suggest&) = default;
};

struct Action {
    QString id;
    Text title;
    QString key; // "Enter", "Ctrl+Enter", "Shift+Enter"
    friend bool operator==(const Action&, const Action&) = default;
};

// A zero-code command's `run`.
struct Run {
    enum class Kind { None, Url, Program, Folder, Search, Items };
    Kind kind = Kind::None;
    QString url; // Url: with %s for the words
    QString home; // Url: what the keyword alone opens
    QString program; // Program: what to start (%VARS% allowed)
    QString args; // Program: with %s for the words
    QString cwd;
    // Program (GitHub #344): the words are looked for as these, listed
    // under the command's row, and the one chosen is what %s gets:
    // "files", "folders" or "paths" (both); empty: the words themselves.
    QString suggest;
    QString folder; // Folder
    QString query; // Search: with %s
    QString scope; // Search: all | files | folders | content
    QJsonArray items; // Items: item objects (Items.h)
    friend bool operator==(const Run&, const Run&) = default;
};

struct Command {
    QString id;
    Text title;
    Text description;
    Text hint;
    QString icon;
    QStringList keywords;
    QList<Trigger> triggers;
    QList<Suggest> suggest;
    enum class Mode { List, Instant };
    Mode mode = Mode::List;
    QList<Action> actions;
    Run run; // Kind::None: the plugin's process answers
    int cacheSeconds = 0;
    bool contentSearch = false; // optional provider of indexed content results
    bool history = true; // what is typed after its keyword goes into the search history (GitHub #395)
    // The item the command's own shortcut (recorded on the plugin's card) runs
    // at once, as Enter on its row: the screenshot's "start". Empty: the
    // shortcut opens the search box with the keyword typed (GitHub #647).
    QString shortcutRuns;
    // Its shortcut opens the search box with the words selected in the window
    // in front after the keyword, selected so typing replaces them (GitHub #725).
    bool shortcutTakesSelection = false;
    // It looks one word up and answers in the dictionary's rows (the translate
    // plugin's `dict`): translate_text with `dictionary` asks it about the
    // text it has just had translated, for the bubble of the gestures' 划词翻译
    // (GitHub #731). The plugin must also say it translates.
    bool wordLookup = false;
    QJsonObject ai;
    bool zeroCode() const noexcept { return run.kind != Run::Kind::None; }
    friend bool operator==(const Command&, const Command&) = default;
};

struct Setting {
    QString key;
    QString type; // text | password | bool | number | choice | folder | file | hotkey
    Text title;
    Text hint;
    QJsonValue defaultValue;
    QJsonArray options; // choice
    // A number's range, the step its values go by (from min, else from 0)
    // and the unit after it (0.33.0, GitHub #359). Both ends: a slider, its
    // step 1 unless given, its default min unless given. Whoever sets the
    // value, it is kept to them (fit); older Win顺 ignore them.
    std::optional<double> min;
    std::optional<double> max;
    std::optional<double> step;
    Text unit;
    // A text of several lines (0.41.0): a box the card's width under its
    // title, Enter starts a new line. Older Win顺 show one line.
    bool multiline = false;
    // Kept and told to the plugin as any setting is, but with no row on its
    // card and not found by the settings search (0.41.0): for a value the
    // plugin's own settings window edits. Older Win顺 show it as a row.
    bool hidden = false;
    // Its row only while a choice setting holds one of these values (0.53.0,
    // "showWhen": {"provider": ["deepl"]}): a service's key with that service
    // chosen. Kept and told to the plugin as ever; the settings search still
    // finds the card by its title. Older Win顺 show the row always.
    QString showWhenKey;
    QStringList showWhenValues;
    bool shownWith(const QJsonObject& values) const;
    // A file's kinds (0.49.0), lower case without the dot: what the picker
    // lists first ("所有文件" too). Older Win顺 list every file.
    QStringList extensions;
    bool slider() const noexcept { return min && max; }
    bool bounded() const noexcept { return min || max || step; } // its values are fitted
    int decimals() const; // the digits after the point its steps need (step's, min's, max's)
    // Within min and max; with a step, the nearest of min + n × step and
    // max (the last step may be shorter), rounded to decimals().
    double fit(double value) const;
    QString numberText(double value) const; // fitted, as the settings file keeps it: "0.3", "2000"
    friend bool operator==(const Setting&, const Setting&) = default;
};

struct Manifest {
    int manifestVersion = 0;
    QString id;
    Text name;
    QString version;
    Text description;
    QString author;
    QString homepage;
    QString license;
    QString icon; // relative path; may be empty
    QString minWinShun;
    std::optional<Runtime> runtime; // none: every command is zero-code
    Permissions permissions;
    QList<Command> commands;
    QList<Setting> settings;
    bool aiExpose = false;
    // A resident plugin with windows of its own (`ui`; GitHub #138): a
    // submenu of Win顺's tray menu with this title, its entries asked for
    // (trayMenu) as the menu opens; what it does with Win顺's pictures (the
    // clipboard history's, picture files among the results): "pin" (贴到屏幕)
    // and "edit" (编辑), asked for as `picture`; a 设置 button on its card
    // that asks it to show its own settings window (showSettings).
    Text trayMenu;
    QStringList pictures;
    bool settingsWindow = false;
    bool searchPlaceholder = false; // provides plain text for the empty launcher
    bool systemSwitches = false; // provider of the search UI's existing switch rows
    bool webSearch = false; // declarative URL provider; no process or static keyword commands
    QJsonObject embeddedPng; // winshun.design: lower-case extension -> PNG member in the drawing
    // The command that translates (GitHub #340): Win顺 hands it a text as
    // its words for the screenshot's 翻译; its first row's `copy` is the
    // translation, a row with id "setup" says no service is set up yet.
    QString translate;

    const Command* command(QStringView commandId) const;
    bool resident() const noexcept { return runtime && runtime->mode == RunMode::Resident; }
    friend bool operator==(const Manifest&, const Manifest&) = default;

    // The text of a plugin.json. Nothing, with `error` a sentence, when it
    // is not a manifest Win顺 can use.
    static std::optional<Manifest> parse(const QByteArray& json, QString* error);
    static std::optional<Manifest> load(const QString& path, QString* error);
};

// "1.2.0" against "1.10": numeric by segment, missing segments 0, a
// pre-release suffix (-beta) ranks below the plain version. <0, 0, >0.
int compareVersions(QStringView a, QStringView b);
bool validPluginId(QStringView id) noexcept; // [a-z0-9._-], 1–64, no leading/trailing dot
// Win顺's own plugins ("winshun.", a prefix not given out): trusted as they
// come, as the bundled ones are. Nothing to say yes to when one is turned on,
// nor when a newer version asks for more.
inline bool officialPluginId(QStringView id) noexcept
{
    return id.startsWith(u"winshun.", Qt::CaseInsensitive);
}
// A relative path that stays inside a folder: not absolute, no "..".
bool insideFolder(QStringView relative) noexcept;

} // namespace ws::plugin
