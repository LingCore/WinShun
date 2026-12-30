#pragma once

// Host-rendered native UI windows for plugins (`ui_open`, `ui_update`,
// `ui_close` + `ui/event` notifications). Uses WinShun's own QML engine,
// 4 visual styles, Phosphor icons, DWM frameless window frame, and native
// file/folder dialogs while keeping plugin code completely out-of-process.

#include "PluginUiSpec.h"

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <functional>
#include <map>
#include <memory>
#include <utility>

class QQmlEngine;
class QQuickWindow;

namespace ws {

class SavedWindowSize;
class WindowFrame;

class PluginUiController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Created by PluginUiManager")

    Q_PROPERTY(QString pluginId READ pluginId CONSTANT FINAL)
    Q_PROPERTY(QString pluginName READ pluginName CONSTANT FINAL)
    Q_PROPERTY(bool official READ official CONSTANT FINAL)
    Q_PROPERTY(QString windowId READ windowId CONSTANT FINAL)
    Q_PROPERTY(QString title READ title NOTIFY chromeChanged FINAL)
    Q_PROPERTY(QString subtitle READ subtitle NOTIFY chromeChanged FINAL)
    Q_PROPERTY(QString iconSource READ iconSource NOTIFY chromeChanged FINAL)
    Q_PROPERTY(QString iconGlyph READ iconGlyph NOTIFY chromeChanged FINAL)
    Q_PROPERTY(bool resizable READ resizable NOTIFY chromeChanged FINAL)
    Q_PROPERTY(bool closeOnEscape READ closeOnEscape NOTIFY chromeChanged FINAL)
    Q_PROPERTY(bool closeOnCtrlD READ closeOnCtrlD NOTIFY chromeChanged FINAL)
    Q_PROPERTY(bool collapsible READ collapsible NOTIFY chromeChanged FINAL)
    Q_PROPERTY(bool collapsed READ collapsed NOTIFY chromeChanged FINAL)
    Q_PROPERTY(bool alwaysOnTop READ alwaysOnTop NOTIFY chromeChanged FINAL)
    Q_PROPERTY(bool toggleTopmostOnCtrlT READ toggleTopmostOnCtrlT NOTIFY chromeChanged FINAL)
    Q_PROPERTY(int collapsedHeight READ collapsedHeight NOTIFY chromeChanged FINAL)
    Q_PROPERTY(QVariantList titleBarActions READ titleBarActions NOTIFY chromeChanged FINAL)
    Q_PROPERTY(QVariantList shortcuts READ shortcuts NOTIFY chromeChanged FINAL)
    Q_PROPERTY(bool scrollable READ scrollable NOTIFY chromeChanged FINAL)
    Q_PROPERTY(int padding READ padding NOTIFY chromeChanged FINAL)
    Q_PROPERTY(QVariantList toolbar READ toolbar NOTIFY treeChanged FINAL)
    Q_PROPERTY(QVariantList body READ body NOTIFY treeChanged FINAL)
    Q_PROPERTY(QVariantMap footer READ footer NOTIFY footerChanged FINAL)
    Q_PROPERTY(QVariantMap values READ values NOTIFY valuesChanged FINAL)
    Q_PROPERTY(int patchSeq READ patchSeq NOTIFY patchChanged FINAL)
    Q_PROPERTY(QString noticeText READ noticeText NOTIFY noticeChanged FINAL)
    Q_PROPERTY(QString noticeTone READ noticeTone NOTIFY noticeChanged FINAL)
    Q_PROPERTY(int noticeDurationMs READ noticeDurationMs NOTIFY noticeChanged FINAL)
    Q_PROPERTY(int noticeSeq READ noticeSeq NOTIFY noticeChanged FINAL)
    Q_PROPERTY(QString focusTarget READ focusTarget NOTIFY focusChanged FINAL)
    Q_PROPERTY(int focusSeq READ focusSeq NOTIFY focusChanged FINAL)

public:
    struct Hooks {
        std::function<void(const QJsonObject& event)> emitEvent;
        std::function<void()> closeWindow;
        std::function<void(const QString& text)> copyText;
        std::function<void(const QString& url)> openUrl;
        std::function<void(bool)> setAlwaysOnTop;
        std::function<QString(const QString& title, const QStringList& extensions)> pickFile;
        std::function<QString(const QString& title)> pickFolder;
    };

    PluginUiController(QString pluginId, QString pluginName, bool official, QString defaultIcon,
        plugin::ui::WindowSpec spec, Hooks hooks, QObject* parent = nullptr);

    QString pluginId() const { return m_pluginId; }
    QString pluginName() const { return m_pluginName; }
    bool official() const { return m_official; }
    QString windowId() const { return m_spec.id; }
    QString title() const { return m_spec.title; }
    QString subtitle() const { return m_spec.subtitle; }
    QString iconSource() const { return m_spec.iconSource.isEmpty() && m_spec.iconGlyph.isEmpty() ? m_defaultIcon : m_spec.iconSource; }
    QString iconGlyph() const { return m_spec.iconGlyph; }
    bool resizable() const { return m_spec.resizable; }
    bool closeOnEscape() const { return m_spec.closeOnEscape; }
    bool closeOnCtrlD() const { return m_spec.closeOnCtrlD; }
    bool collapsible() const { return m_spec.collapsible; }
    bool collapsed() const { return m_spec.collapsed; }
    bool alwaysOnTop() const { return m_spec.alwaysOnTop; }
    bool toggleTopmostOnCtrlT() const { return m_spec.toggleTopmostOnCtrlT; }
    int collapsedHeight() const { return m_spec.collapsedHeight; }
    QVariantList titleBarActions() const { return m_titleBarActions; }
    QVariantList shortcuts() const { return m_shortcuts; }
    bool scrollable() const { return m_spec.scrollable; }
    int padding() const { return m_spec.padding; }
    QVariantList toolbar() const { return m_toolbar; }
    QVariantList body() const { return m_body; }
    QVariantMap footer() const { return m_footer; }
    QVariantMap values() const { return m_values; }
    int patchSeq() const { return m_patchSeq; }
    QString noticeText() const { return m_noticeText; }
    QString noticeTone() const { return m_noticeTone; }
    int noticeDurationMs() const { return m_noticeDurationMs; }
    int noticeSeq() const { return m_noticeSeq; }
    QString focusTarget() const { return m_focusTarget; }
    int focusSeq() const { return m_focusSeq; }

    const plugin::ui::WindowSpec& spec() const { return m_spec; }
    QJsonObject currentValuesJson() const;

    void replaceSpec(plugin::ui::WindowSpec spec);
    bool applyUpdate(const plugin::ui::UpdateSpec& update, const plugin::ui::Context& ctx, QString* error);
    void flashNotice(const QString& text, const QString& tone = QStringLiteral("info"), int durationMs = 2500);
    void emitClosedEvent();

    // Read a node property with live patch overrides (avoids rebuilding QML tree).
    Q_INVOKABLE QVariant nodeProp(const QVariantMap& node, const QString& key, const QVariant& fallback = {}) const;
    // Whether a node can stretch vertically (fill: true on fixed-height controls
    // like input/choice/text/button expands horizontally only, never vertically).
    Q_INVOKABLE bool nodeFillsHeight(const QVariantMap& node, bool listByDefault = false) const;
    // Whether any currently visible node in a vertical list stretches vertically.
    Q_INVOKABLE bool listHasVerticalFill(const QVariantList& nodes, bool listByDefault = false) const;
    Q_INVOKABLE QVariant valueOf(const QString& id, const QVariant& fallback = {}) const;
    Q_INVOKABLE void setValue(const QString& id, const QVariant& value, bool emitEvent = true, const QString& eventType = QStringLiteral("change"));
    Q_INVOKABLE void clickButton(const QString& id, const QString& copy, const QString& copyFrom, const QString& openUrl, bool closeAfter);
    Q_INVOKABLE void chromeAction(const QString& id);
    Q_INVOKABLE void shortcutEvent(const QString& id);
    Q_INVOKABLE void toggleTopmost();
    Q_INVOKABLE void listEvent(const QString& id, const QString& type, const QString& itemId, const QVariant& itemData, const QString& actionId = {});
    Q_INVOKABLE void tabChanged(const QString& id, const QString& tabId);
    Q_INVOKABLE void pickFile(const QString& id, const QString& dialogTitle, const QStringList& extensions);
    Q_INVOKABLE void pickFolder(const QString& id, const QString& dialogTitle);
    Q_INVOKABLE void copyText(const QString& text);
    Q_INVOKABLE void openExternalUrl(const QString& url);
    Q_INVOKABLE void requestClose();

signals:
    void chromeChanged();
    void treeChanged();
    void footerChanged();
    void valuesChanged();
    void patchChanged();
    void noticeChanged();
    void focusChanged();
    void insertRequested(const QString& target, const QString& text);

private:
    void syncFromSpec(bool rebuildTree, bool rebuildFooter);
    QString textForCopyFrom(const QString& targetId) const;
    void fireEvent(QJsonObject event);
    void actionEvent(const QJsonArray& commands, const QString& type, const QString& id);

    QString m_pluginId;
    QString m_pluginName;
    bool m_official = false;
    QString m_defaultIcon;
    plugin::ui::WindowSpec m_spec;
    Hooks m_hooks;

    QVariantList m_toolbar;
    QVariantList m_body;
    QVariantMap m_footer;
    QVariantMap m_values;
    QVariantMap m_beforeEdit; // draft values are visible immediately, committed on blur or live timer
    QVariantList m_titleBarActions;
    QVariantList m_shortcuts;
    QVariantMap m_patches; // nodeId -> QVariantMap of patched properties
    int m_patchSeq = 0;

    QString m_noticeText;
    QString m_noticeTone = QStringLiteral("info");
    int m_noticeDurationMs = 2500;
    int m_noticeSeq = 0;

    QString m_focusTarget;
    int m_focusSeq = 0;
};

class PluginUiManager : public QObject {
    Q_OBJECT

public:
    struct Options {
        // Asked for as each window opens, never held: App makes its QML engine
        // in createWindow, after this manager exists (a pointer taken now would
        // be null for the whole run).
        std::function<QQmlEngine*()> engine;
        QString stateFile; // state.ini for SavedWindowSize; empty disables persistence
        std::function<void(const QString& pluginId, const QJsonObject& event)> sendEvent;
        std::function<void(const QString& pluginId)> onUserInteraction;
        std::function<bool(const QString& pluginId)> mayActivateForeground;
        std::function<QString(const QString& pluginId)> pluginDisplayName;
        std::function<QString(const QString& pluginId)> pluginDefaultIcon;
        std::function<bool(const QString& pluginId)> pluginIsOfficial;
        std::function<QString(const QString& pluginId)> pluginDir;
        std::function<bool()> isDarkMode;
        // Optional test overrides (null uses native clipboard/shell dialogs).
        std::function<void(const QString& text)> copyText;
        std::function<void(const QString& url)> openUrl;
        std::function<QString(QQuickWindow* owner, const QString& title, const QStringList& extensions)> pickFile;
        std::function<QString(QQuickWindow* owner, const QString& title)> pickFolder;
        bool offscreen = false; // tests / offscreen preview: never activate or steal focus
    };

    explicit PluginUiManager(Options options, QObject* parent = nullptr);
    ~PluginUiManager() override;

    QJsonObject openWindow(const QString& pluginId, const QString& dataDir, const QJsonObject& arguments, QString* error);
    QJsonObject updateWindow(const QString& pluginId, const QString& dataDir, const QJsonObject& arguments, QString* error);
    QJsonObject closeWindow(const QString& pluginId, const QJsonObject& arguments, QString* error);

    void closePluginWindows(const QString& pluginId);
    void closeAll();
    bool hasVisibleWindow(const QString& pluginId) const;
    int openWindowCount(const QString& pluginId = {}) const;

    QQuickWindow* windowFor(const QString& pluginId, const QString& windowId = QStringLiteral("main")) const;
    PluginUiController* controllerFor(const QString& pluginId, const QString& windowId = QStringLiteral("main")) const;

    // Called from App::applyTheme() so every open plugin window updates its
    // DWM backdrop / corners / dark frame immediately.
    void restyleAll(bool backdropAvailable, bool dark);

private:
    struct WindowKey {
        QString pluginId;
        QString windowId;
        auto operator<=>(const WindowKey&) const = default;
    };
    struct Entry {
        QPointer<QQuickWindow> window;
        QPointer<PluginUiController> controller;
        QPointer<WindowFrame> frame;
        QPointer<SavedWindowSize> savedSize;
        QString dataDir;
        QSize expandedSize; // valid only while collapsed
        int expandedMaxHeight = 0;
        bool closingProgrammatically = false;
    };

    void destroyEntry(const WindowKey& key, bool notifyPlugin, bool immediate = false);
    void showWindow(Entry& entry, bool activate, bool initial);
    void applyWindowState(Entry& entry, const plugin::ui::WindowSpec& spec, bool resize);
    static QString sizeGroupFor(const QString& pluginId, const QString& windowId);

    Options m_options;
    std::map<WindowKey, Entry> m_windows;
    std::vector<QPointer<QQuickWindow>> m_dying;
};

} // namespace ws
