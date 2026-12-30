#pragma once
#include "History.h"

#include "SearchTypes.h"

#include <QByteArrayView>
#include <QObject>
#include <QString>
#include <QStringList>

#include <chrono>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ws {

class NameMatcher;
struct ParsedQuery;

// A place in Windows to open by name or by what it is about: a page of
// Settings, a Control Panel item or task ("查看网络连接", which 适配器 finds
// too), or a tool or folder from WinShun's own list (places.txt).
struct PlaceInfo {
    QString name; // in the Windows display language
    QString key; // the same in every language: the Settings index's Filename, or "winshun/<id>"
    // What opens it: "ms-settings:display", "shell:::{...}",
    // "%windir%\system32\control.exe /name Microsoft.DeviceManager", "diskmgmt.msc".
    QString command;
    // "app:<AppUserModelID>" for that app's logo, an icon in a module
    // ("%SystemRoot%\System32\netcenter.dll,-1"), or a file or shell path
    // whose icon it takes.
    QString icon;
    AppKind kind = AppKind::ControlPanel; // Setting, ControlPanel, Security or Tool
    // Where it is, for its row to say in place of its kind: a page or an
    // option of Win顺's settings ("Win顺 设置 › 剪贴板"). Empty for the rest.
    QString origin;
    QStringList keywords; // Windows': other words people look for it by
    QStringList ownKeywords; // places.txt's: what people call it ("网卡"), worth more
    bool page = false; // the entry of a page of Settings itself, not of a task on it
    // A system switch (places.txt "switch ="): "bluetooth", "theme". The row
    // shows its state and Enter flips it; `command` opens its page (Ctrl+Enter).
    // ownKeywords name the switch; onWords and offWords are words that mean
    // a state of it ("深色" is the theme, on), found as keywords too.
    QString switchId;
    QStringList onWords;
    QStringList offWords;

    // Filled by prepare() from the fields above: UTF-8, ASCII folded, no duplicates.
    std::string nameUtf8;
    std::vector<std::string> folded; // keywords
    std::vector<std::string> ownFolded; // ownKeywords, onWords and offWords

    void prepare();
    QString path() const; // placePath(key)
};

using PlaceList = std::vector<PlaceInfo>;

// The user is an administrator, even when Win顺 runs with the user's normal
// rights: an elevated token, a split one (UAC's filtered half), or a full
// one in the Administrators group (UAC off). Decides whether "run as
// administrator" means anything here (the 管理员直读 mode, GitHub #21).
bool userIsAdministrator();

// What the place "以管理员身份重新启动 Win顺" of places.txt opens (GitHub
// #288): no program, the launcher carries it out. Listed only where it does
// something: an administrator's account, Win顺 running with normal rights.
inline constexpr QStringView kRestartElevatedCommand = u"winshun:restart-as-administrator";
// The place "剪贴板历史": Win顺's own window, opened by the launcher.
inline constexpr QStringView kClipboardCommand = u"winshun:clipboard";
inline constexpr QStringView kGuideCommand = u"winshun:settings/guide"; // 功能一览

// Windows power and session actions in places.txt (GitHub #428):
// "winshun:power/shutdown", "restart", "sleep", "hibernate", "lock", "signout".
// They come with the 系统开关 plugin (GitHub #477): listed only while it is
// on and its 电源命令 setting is (SystemCatalog::setPowerCommands). Carried
// out by Win顺 (platform/Power), which has the shutdown privilege a plugin
// lacks; disruptive actions require a second press to confirm. A weak guess
// ranks behind apps and ordinary pages; one that asks first is no guess when
// its whole name was typed, initials included ("gj", "cq": PlaceHit::entire).
// Found by pinyin or a guess, either gives way to every row spelled as typed,
// files and folders too ("gj": a folder GJ).
inline constexpr QStringView kPowerCommandPrefix = u"winshun:power/";
bool isPowerCommand(QStringView command) noexcept;
QStringView powerCommandAction(QStringView command) noexcept;
bool powerCommandNeedsConfirm(QStringView command) noexcept;
// The place "清空回收站" of places.txt (GitHub #696), carried out by Win顺
// (shell::emptyRecycleBin): Windows asks before anything is deleted.
inline constexpr QStringView kEmptyRecycleBinCommand = u"winshun:recycle-bin/empty";
// Listed only while 系统开关 is on and its commands are (setPowerCommands).
bool comesWithSwitches(QStringView command) noexcept;

// Win顺's own places (SystemCatalog::setOwnPlaces, GitHub #389, #390): its
// settings ("winshun/settings"), each plugin's ("winshun/settings/plugin/
// <id>"), and the pages and options of the settings window (GitHub #601:
// "winshun/settings/<page>", "winshun/settings/option/<key>"), named in
// Win顺's language. Found, remembered and kept among the favorites as any
// place is; their commands are carried out by Win顺, never the shell, and
// they are no page of Windows. A command is the winshun:// link to the same
// place without its slashes (WinShunUri.h).
inline constexpr QStringView kSettingsCommand = u"winshun:settings";
inline constexpr QStringView kSettingsPlaceCommand = u"winshun:settings/"; // + where in the settings: the three below
inline constexpr QStringView kPluginSettingsCommand = u"winshun:settings/plugin/"; // + the plugin's id
inline constexpr QStringView kSettingsOptionCommand = u"winshun:settings/option/"; // + the option's key ("Update/Automatic")
inline constexpr QStringView kHelpPlaceKeyPrefix = u"winshun/help/"; // feature-guide entries found via help queries
bool isOwnPlace(const PlaceInfo& place) noexcept;
bool isHelpPlace(const PlaceInfo& place) noexcept;
bool isOwnCommand(QStringView command) noexcept; // kSettingsCommand, or somewhere in the settings
// Whether Windows' places are in `places` (read, setPlaces): Win顺's own are
// there from the start, so an empty list no longer says they are not.
bool windowsPlacesRead(const PlaceList& places) noexcept;
// Win顺's settings as its own place: so named (in its language), with this
// icon, found by the words for settings in either language.
PlaceInfo settingsPlace(const QString& name, const QString& icon);

// "winshun-place:<key>": stands for a place in History.
QString placePath(const QString& key);
bool isPlacePath(QStringView path) noexcept;
QString placeKeyOf(QStringView path); // empty for any other path

struct PlaceHit {
    std::size_t index = 0; // into the PlaceList
    int score = 0; // higher is better
    // Found only by pinyin initials, the middle of a Chinese keyword or a
    // name read as pinyin ("ly" for 蓝牙): a guess. A system switch found so
    // ranks below the apps and pages found as well, as a wrong Enter on it
    // changes the system.
    bool weak = false;
    // Every word of the query spells out the whole name or a whole keyword
    // of places.txt, as typed or as pinyin ("gj", "guanji": 关机; "cq": 重启):
    // asked for by its name, however short. A power command that asks before
    // it acts is then no guess (SearchEngine).
    bool entire = false;
};

// The places matching `query`, best first, one per command (several tasks
// can open the same page), one per switch. A switch row and a page row of
// the same command are one concept: the page gives way unless it scores
// higher than the switch. Each word of the query must be in the name, or
// begin one of the keywords: a word of two or more Chinese characters may
// be anywhere in one, and pinyin works for both. A keyword spelled out in
// full ranks above a name that merely starts with the word, an own keyword
// (places.txt) above most names. A keyword that only the pinyin initials fit
// ranks below every name the query fills half of ("glq": 凭据管理器 above
// 隔离区's place). Recently opened places (their paths in `history`, newest
// first) rank higher.
std::vector<PlaceHit> searchPlaces(const PlaceList& places, const ParsedQuery& query, const NameMatcher& matcher,
    const QStringList& history, const History::Affinities& affinities = {});

// A command split into what to start and its arguments, environment
// variables expanded: "%windir%\system32\control.exe /name X" ->
// {"C:\Windows\system32\control.exe", "/name X"}. A shell location or URI
// ("shell:::{...}", "ms-settings:display") has no arguments.
std::pair<QString, QString> splitCommand(const QString& command);

// A command as a row shows it: the console or applet it opens
// ("diskmgmt.msc", "mmsys.cpl"), the folder ("C:\Users\me\AppData\Local\Temp"),
// the shell location ("shell:startup"), else the program and its arguments.
QString describeCommand(const QString& command);

// One entry of the Settings search index that Windows ships
// (%WINDIR%\ImmersiveControlPanel\Settings\AllSystemSettings_*.xml), as written.
struct SettingsIndexEntry {
    QString key; // <Filename>
    QString deepLink; // Control Panel and the like; empty for a page of Settings
    QString page; // the page of Settings it is on
    QString policyIds; // older files only: the page's ms-settings: names, "sound;sound-devices;..."
    QString host; // <HostID>: the program that shows it
    QString icon;
    QString condition; // "shcond://v1#IsServer;1": shown only where this holds
    QString description; // its name, as an indirect string ("@shell32.dll,-24389")
    QStringList keywords; // indirect strings, each resolving to a ';'-separated list ("@shell32.dll,-25174")
};

std::vector<SettingsIndexEntry> parseSettingsIndex(QByteArrayView xml);

// Which of a page's ms-settings: names opens the page itself: the one its id
// names ("installed-apps" for SettingsPageInstalledApps), else the one the
// others extend ("sound" for "sound-devices" ...), else the first.
QString choosePageUri(const QString& page, const QString& policyIds);

// What opens a deep link of the index ("Microsoft.DeviceManager" ->
// "%windir%\system32\control.exe /name Microsoft.DeviceManager"); empty if
// it is not one WinShun can open.
QString commandForDeepLink(const QString& deepLink);

// Applies WinShun's own list (places.txt): keywords for places already in
// `places` (a block headed by their command: the page's own entry if one of
// them is, else each of them) and places of its own (a block with "open =").
// A place of its own with "switch =" is a system switch (PlaceInfo::switchId);
// its "on =" and "off =" are words for its states. Names are written
// "中文 | English"; `chinese` picks the first. Returns the
// headers of keyword blocks that matched no place.
QStringList applyPlaceExtras(PlaceList& places, QStringView text, bool chinese);

// The list of places, read in the background (some 0.3 s) and again when
// Windows updates its index or changes its display language.
class SystemCatalog : public QObject {
    Q_OBJECT

public:
    explicit SystemCatalog(QObject* parent = nullptr);
    ~SystemCatalog() override;

    // Empty until the first load finishes; then what was read and Win顺's
    // own places (setOwnPlaces). Thread-safe.
    std::shared_ptr<const PlaceList> places() const;
    // Puts this list in as if it had been read (tests). Thread-safe.
    void setPlaces(std::shared_ptr<const PlaceList> places);
    // Win顺's own places (isOwnPlace), in places() along with what is read;
    // each prepared here. changed() follows. Call from the owner thread.
    void setOwnPlaces(PlaceList own);
    // The power commands (isPowerCommand) in places(), or left out: the
    // 系统开关 plugin's (GitHub #477). Off until told. changed() follows a
    // change. Call from the owner thread.
    void setPowerCommands(bool on);

    // Reads the list again in the background if the index files or the
    // display language changed since the last read (a check of well under a
    // millisecond), or regardless with `force`. Call from the owner thread.
    void refresh(bool force = false);

signals:
    void changed(); // a new list is in

private:
    struct Outcome {
        quint64 fingerprint = 0;
        std::shared_ptr<const PlaceList> places; // null: not read
    };

    void publish(const Outcome& outcome);
    void merge(); // m_places from m_read and m_own; m_mutex held

    mutable std::mutex m_mutex;
    std::shared_ptr<const PlaceList> m_read; // guarded by m_mutex; null: not read
    PlaceList m_own; // guarded by m_mutex
    bool m_powerCommands = false; // guarded by m_mutex
    std::shared_ptr<const PlaceList> m_places; // guarded by m_mutex: both, null while there are neither

    // Owner thread only.
    quint64 m_fingerprint = 0;
    bool m_busy = false;
    bool m_again = false; // refresh(true) arrived while busy
    std::jthread m_worker; // last: stopped and joined before the members above go
};

// Reads the Settings index in the Windows display language and adds
// WinShun's own list. Empty only when stopped.
PlaceList loadPlaces(const std::stop_token& stop);

// Hash of the index files' names, sizes and write times and of the display language.
quint64 placesFingerprint();

} // namespace ws
