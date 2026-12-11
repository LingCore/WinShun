#pragma once

// Declarative host-rendered UI specification for WinShun plugins.
// Plugins (any language, zero GUI SDK required) send plain JSON trees over
// winshun/tool (`ui_open`, `ui_update`, `ui_close`); WinShun validates every
// node against a strict allowlist, enforces resource limits and image/URL
// boundaries, renders with the host's native QML controls and all 4 themes,
// and delivers user interactions back via `ui/event` notifications.

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringView>

#include <optional>

namespace ws::plugin::ui {

inline constexpr int kMaxWindowsPerPlugin = 4;
inline constexpr int kMaxWindowsTotal = 16;
inline constexpr int kMaxTreeDepth = 12;
inline constexpr int kMaxNodes = 500;
inline constexpr int kMaxListItems = 2000;
inline constexpr int kMaxKvItems = 100;
inline constexpr int kMaxOptions = 200;
inline constexpr int kMaxTabs = 12;
inline constexpr int kMaxToolbarNodes = 16;
inline constexpr int kMaxFooterActions = 6;
inline constexpr int kMaxRowActions = 3;

inline constexpr qsizetype kMaxIdChars = 64;
inline constexpr qsizetype kMaxTitleChars = 120;
inline constexpr qsizetype kMaxShortTextChars = 500;
inline constexpr qsizetype kMaxLongTextChars = 200000;
inline constexpr qsizetype kMaxUrlChars = 8192;
inline constexpr qint64 kMaxImageBytes = 8 * 1024 * 1024;
inline constexpr qsizetype kMaxDataImageChars = 512 * 1024;

inline constexpr int kDefaultWidth = 680;
inline constexpr int kDefaultHeight = 520;
inline constexpr int kMinWindowWidth = 320;
inline constexpr int kMaxWindowWidth = 1600;
inline constexpr int kMinWindowHeight = 220;
inline constexpr int kMinCollapsedWindowHeight = 48;
inline constexpr int kMaxWindowHeight = 1200;
inline constexpr int kMaxTitleBarActions = 4;
inline constexpr int kMaxShortcuts = 12;

struct Context {
    QString pluginDir;
    QString dataDir;
};

struct Notice {
    QString text;
    QString tone = QStringLiteral("info"); // ok | info | warn | error
    int durationMs = 2500;
    friend bool operator==(const Notice&, const Notice&) = default;
};

struct WindowSpec {
    QString id = QStringLiteral("main");
    QString title;
    QString subtitle;
    QString iconSource; // validated file:// URL, or empty
    QString iconGlyph; // ph:<name> or ph-fill:<name>, or empty
    int width = kDefaultWidth;
    int height = kDefaultHeight;
    int minWidth = 400;
    int minHeight = 260;
    bool hasExplicitSize = false;
    bool resizable = true;
    bool rememberSize = true;
    bool closeOnEscape = true;
    bool closeOnCtrlD = false;
    bool closeButton = true;
    bool showSourceBadge = true;
    bool collapsible = false;
    bool collapsed = false;
    bool alwaysOnTop = false;
    bool hasAlwaysOnTop = false;
    bool toggleTopmostOnCtrlT = false;
    int collapsedHeight = 48;
    QJsonArray titleBarActions;
    QString titleBarDoubleClickAction;
    bool closeOnTitleBarMiddleClick = false;
    QJsonArray shortcuts;
    bool scrollable = true;
    int padding = 16;
    QJsonArray toolbar;
    QJsonArray body;
    QJsonObject footer; // {text, tone, actions}
    QJsonObject values; // {controlId: value}
    QString focus;
    friend bool operator==(const WindowSpec&, const WindowSpec&) = default;
};

struct UpdateSpec {
    QString id = QStringLiteral("main");
    std::optional<QString> title;
    std::optional<QString> subtitle;
    bool hasIcon = false;
    QString iconSource;
    QString iconGlyph;
    std::optional<bool> collapsed;
    std::optional<bool> alwaysOnTop;
    std::optional<QJsonArray> toolbar;
    std::optional<QJsonArray> body;
    bool clearFooter = false;
    std::optional<QJsonObject> footer;
    QJsonObject patch; // {nodeId: {prop: value}}
    QJsonObject values; // {controlId: value}
    std::optional<Notice> notice;
    QString focus;
    bool activate = false;
};

// Window / control id: [A-Za-z0-9._-], 1..kMaxIdChars.
bool isValidId(QStringView id) noexcept;

// External links a button may open: http, https, or mailto, with valid host.
bool isSafeExternalUrl(QStringView url);

// Resolves a plugin image source to a file:// URL (only regular, non-symlink,
// single-link raster files inside pluginDir or dataDir, <= kMaxImageBytes)
// or a validated data:image/(png|jpeg|webp|gif);base64,... URI.
QString resolveSafeImage(const QString& raw, const Context& ctx, QString* error = nullptr);

// Parses and validates `ui_open` arguments.
std::optional<WindowSpec> parseOpen(const QJsonObject& arguments, const Context& ctx, QString* error);

// Parses and validates `ui_update` arguments.
std::optional<UpdateSpec> parseUpdate(const QJsonObject& arguments, const Context& ctx, QString* error);

// Applies a parsed update in place onto `spec`. Sets `structureChanged` when
// toolbar, body, footer, or patched nodes changed so QML knows whether to
// refresh the rendered tree.
bool applyUpdate(WindowSpec& spec, const UpdateSpec& update, const Context& ctx, bool* structureChanged = nullptr, QString* error = nullptr);

// Walks `nodes` and gathers initial values of all named input controls.
void collectValues(const QJsonArray& nodes, QJsonObject& out);

} // namespace ws::plugin::ui
