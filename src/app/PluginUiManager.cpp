#include "PluginUiManager.h"

#include "SavedWindowSize.h"
#include "SystemTheme.h"
#include "ToastPolicy.h"
#include "WindowFrame.h"
#include "platform/Shell.h"
#include "platform/WindowEffects.h"
#include "platform/WindowGraphics.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QCursor>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QScreen>
#include <QStyleHints>
#include <QSurfaceFormat>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

QString findTextInNodes(const QJsonArray& nodes, const QString& targetId)
{
    for (const QJsonValue& v : nodes) {
        if (!v.isObject())
            continue;
        const QJsonObject o = v.toObject();
        if (o.value(u"id"_s).toString() == targetId) {
            if (o.contains(u"text"_s))
                return o.value(u"text"_s).toString();
            if (o.contains(u"value"_s))
                return o.value(u"value"_s).toVariant().toString();
            return {};
        }
        if (o.value(u"children"_s).isArray()) {
            const QString found = findTextInNodes(o.value(u"children"_s).toArray(), targetId);
            if (!found.isEmpty())
                return found;
        }
        const QString type = o.value(u"type"_s).toString();
        if (type == u"split") {
            for (const QString& side : {u"first"_s, u"second"_s}) {
                if (o.value(side).isObject()) {
                    const QString found = findTextInNodes(QJsonArray {o.value(side)}, targetId);
                    if (!found.isEmpty())
                        return found;
                }
            }
        } else if (type == u"tabs" && o.value(u"tabs"_s).isArray()) {
            for (const QJsonValue& tv : o.value(u"tabs"_s).toArray()) {
                if (tv.isObject()) {
                    const QString found = findTextInNodes(tv.toObject().value(u"body"_s).toArray(), targetId);
                    if (!found.isEmpty())
                        return found;
                }
            }
        } else if (type == u"settingRow" && o.value(u"control"_s).isObject()) {
            const QString found = findTextInNodes(QJsonArray {o.value(u"control"_s)}, targetId);
            if (!found.isEmpty())
                return found;
        }
    }
    return {};
}

bool updateTabCurrentInNodes(QJsonArray& nodes, const QString& targetId, const QString& tabId)
{
    for (qsizetype i = 0; i < nodes.size(); ++i) {
        if (!nodes[i].isObject())
            continue;
        QJsonObject o = nodes[i].toObject();
        const QString type = o.value(u"type"_s).toString();
        bool changed = false;
        if (type == u"tabs" && o.value(u"id"_s).toString() == targetId) {
            o.insert(u"current"_s, tabId);
            nodes[i] = o;
            return true;
        }
        if (o.value(u"children"_s).isArray()) {
            QJsonArray ch = o.value(u"children"_s).toArray();
            if (updateTabCurrentInNodes(ch, targetId, tabId)) {
                o.insert(u"children"_s, ch);
                changed = true;
            }
        }
        if (!changed && type == u"split") {
            for (const QString& side : {u"first"_s, u"second"_s}) {
                if (o.value(side).isObject()) {
                    QJsonArray wrap {o.value(side)};
                    if (updateTabCurrentInNodes(wrap, targetId, tabId)) {
                        o.insert(side, wrap.first());
                        changed = true;
                        break;
                    }
                }
            }
        }
        if (!changed && type == u"tabs" && o.value(u"tabs"_s).isArray()) {
            QJsonArray tabs = o.value(u"tabs"_s).toArray();
            for (qsizetype t = 0; t < tabs.size(); ++t) {
                QJsonObject tab = tabs[t].toObject();
                QJsonArray body = tab.value(u"body"_s).toArray();
                if (updateTabCurrentInNodes(body, targetId, tabId)) {
                    tab.insert(u"body"_s, body);
                    tabs[t] = tab;
                    o.insert(u"tabs"_s, tabs);
                    changed = true;
                    break;
                }
            }
        }
        if (changed) {
            nodes[i] = o;
            return true;
        }
    }
    return false;
}

std::vector<std::pair<QString, QString>> fileFiltersFor(const QStringList& extensions)
{
    std::vector<std::pair<QString, QString>> filters;
    if (!extensions.isEmpty()) {
        QStringList globs;
        for (const QString& ext : extensions) {
            if (!ext.isEmpty())
                globs.push_back(u"*."_s + ext);
        }
        if (!globs.isEmpty())
            filters.emplace_back(QCoreApplication::translate("PluginUiWindow", "支持的文件 (%1)").arg(globs.join(u", "_s)), globs.join(u';'));
    }
    filters.emplace_back(QCoreApplication::translate("PluginUiWindow", "所有文件"), u"*.*"_s);
    return filters;
}

void setNativeTopmost(QWindow* window, bool enabled)
{
    ::SetWindowPos(reinterpret_cast<HWND>(window->winId()), enabled ? HWND_TOPMOST : HWND_NOTOPMOST,
        0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

} // namespace

// ---- PluginUiController ----------------------------------------------------

PluginUiController::PluginUiController(QString pluginId, QString pluginName, bool official, QString defaultIcon,
    plugin::ui::WindowSpec spec, Hooks hooks, QObject* parent)
    : QObject(parent)
    , m_pluginId(std::move(pluginId))
    , m_pluginName(std::move(pluginName))
    , m_official(official)
    , m_defaultIcon(std::move(defaultIcon))
    , m_spec(std::move(spec))
    , m_hooks(std::move(hooks))
{
    syncFromSpec(true, true);
    if (!m_spec.focus.isEmpty()) {
        m_focusTarget = m_spec.focus;
        ++m_focusSeq;
    }
}

QJsonObject PluginUiController::currentValuesJson() const
{
    return QJsonObject::fromVariantMap(m_values);
}

void PluginUiController::syncFromSpec(bool rebuildTree, bool rebuildFooter)
{
    if (rebuildTree) {
        m_beforeEdit.clear();
        m_patches.clear();
        m_toolbar = m_spec.toolbar.toVariantList();
        m_body = m_spec.body.toVariantList();
        emit treeChanged();
    }
    if (rebuildFooter) {
        m_footer = m_spec.footer.toVariantMap();
        emit footerChanged();
    }
    m_titleBarActions = m_spec.titleBarActions.toVariantList();
    m_shortcuts = m_spec.shortcuts.toVariantList();
    const QVariantMap freshValues = m_spec.values.toVariantMap();
    if (m_values != freshValues) {
        m_values = freshValues;
        emit valuesChanged();
    }
}

void PluginUiController::actionEvent(const QJsonArray& commands, const QString& type, const QString& id)
{
    if (id.isEmpty() || std::none_of(commands.cbegin(), commands.cend(), [&](const QJsonValue& action) {
            return action.toObject().value(u"id"_s).toString() == id;
        }))
        return;
    fireEvent({{u"windowId"_s, m_spec.id}, {u"type"_s, type}, {u"id"_s, id}, {u"values"_s, currentValuesJson()}});
}

void PluginUiController::chromeAction(const QString& id)
{
    actionEvent(m_spec.titleBarActions, u"chromeAction"_s, id);
}

void PluginUiController::shortcutEvent(const QString& id)
{
    actionEvent(m_spec.shortcuts, u"shortcut"_s, id);
}

void PluginUiController::toggleTopmost()
{
    if (!m_spec.toggleTopmostOnCtrlT && !m_spec.alwaysOnTop)
        return;
    m_spec.alwaysOnTop = !m_spec.alwaysOnTop;
    if (m_hooks.setAlwaysOnTop)
        m_hooks.setAlwaysOnTop(m_spec.alwaysOnTop);
    emit chromeChanged();
}

void PluginUiController::replaceSpec(plugin::ui::WindowSpec spec)
{
    m_spec = std::move(spec);
    m_focusTarget = m_spec.focus; // before the new controls, which look for it as they are made
    syncFromSpec(true, true);
    emit chromeChanged();
    if (!m_spec.focus.isEmpty()) {
        ++m_focusSeq;
        emit focusChanged();
    }
}

bool PluginUiController::applyUpdate(const plugin::ui::UpdateSpec& update, const plugin::ui::Context& ctx, QString* error)
{
    const bool hadStructureReplace = update.toolbar.has_value() || update.body.has_value();
    const bool hadChromeChange = update.title.has_value() || update.subtitle.has_value() || update.hasIcon
        || update.collapsed.has_value() || update.alwaysOnTop.has_value() || update.scrollable.has_value();
    const bool hadFooterChange = update.clearFooter || update.footer.has_value();
    const QJsonObject oldFooter = m_spec.footer;

    bool treeMutated = false;
    // A rejected patch must not silently change a later collapse, pin or draft.
    auto next = m_spec;
    if (!plugin::ui::applyUpdate(next, update, ctx, &treeMutated, error))
        return false;
    m_spec = std::move(next);
    for (auto it = update.values.constBegin(); it != update.values.constEnd(); ++it)
        m_beforeEdit.remove(it.key());

    if (hadChromeChange)
        emit chromeChanged();

    if (!update.focus.isEmpty())
        m_focusTarget = update.focus; // before the new controls, which look for it as they are made
    if (hadStructureReplace) {
        syncFromSpec(true, hadFooterChange || m_spec.footer != oldFooter);
    } else {
        // Keep the existing QML tree alive: overlay patched properties in place
        // so scroll positions, text selections and keyboard focus never jump.
        if (!update.patch.isEmpty()) {
            for (auto it = update.patch.begin(); it != update.patch.end(); ++it) {
                QVariantMap merged = m_patches.value(it.key()).toMap();
                // Pull the validated, sanitized values back from the updated spec node
                // where needed, or from the validated patch map.
                const QJsonObject fields = it.value().toObject();
                for (auto fit = fields.begin(); fit != fields.end(); ++fit)
                    merged.insert(fit.key(), fit.value().toVariant());
                m_patches.insert(it.key(), merged);
            }
            // Also refresh any sanitized items/options/image sources from the mutated spec.
            auto syncPatchedFrom = [&](auto&& self, const QJsonArray& arr) -> void {
                for (const QJsonValue& v : arr) {
                    if (!v.isObject())
                        continue;
                    const QJsonObject o = v.toObject();
                    const QString nid = o.value(u"id"_s).toString();
                    if (!nid.isEmpty() && update.patch.contains(nid)) {
                        QVariantMap clean = o.toVariantMap();
                        clean.remove(u"children"_s);
                        clean.remove(u"first"_s);
                        clean.remove(u"second"_s);
                        clean.remove(u"tabs"_s);
                        clean.remove(u"control"_s);
                        m_patches.insert(nid, clean);
                    }
                    if (o.value(u"children"_s).isArray())
                        self(self, o.value(u"children"_s).toArray());
                    const QString t = o.value(u"type"_s).toString();
                    if (t == u"split") {
                        if (o.value(u"first"_s).isObject())
                            self(self, QJsonArray {o.value(u"first"_s)});
                        if (o.value(u"second"_s).isObject())
                            self(self, QJsonArray {o.value(u"second"_s)});
                    } else if (t == u"tabs" && o.value(u"tabs"_s).isArray()) {
                        for (const QJsonValue& tv : o.value(u"tabs"_s).toArray()) {
                            if (tv.isObject())
                                self(self, tv.toObject().value(u"body"_s).toArray());
                        }
                    } else if (t == u"settingRow" && o.value(u"control"_s).isObject()) {
                        self(self, QJsonArray {o.value(u"control"_s)});
                    }
                }
            };
            syncPatchedFrom(syncPatchedFrom, m_spec.toolbar);
            syncPatchedFrom(syncPatchedFrom, m_spec.body);
            ++m_patchSeq;
            emit patchChanged();
        }
        if (hadFooterChange || m_spec.footer != oldFooter) {
            m_footer = m_spec.footer.toVariantMap();
            emit footerChanged();
        }
        const QVariantMap freshValues = m_spec.values.toVariantMap();
        if (m_values != freshValues) {
            m_values = freshValues;
            emit valuesChanged();
        }
    }

    if (update.notice)
        flashNotice(update.notice->text, update.notice->tone, update.notice->durationMs);

    if (!update.focus.isEmpty()) {
        ++m_focusSeq;
        emit focusChanged();
    }
    return true;
}

void PluginUiController::flashNotice(const QString& text, const QString& tone, int durationMs)
{
    m_noticeText = text;
    m_noticeTone = tone.isEmpty() ? u"info"_s : tone;
    m_noticeDurationMs = std::clamp(durationMs, 800, 10000);
    ++m_noticeSeq;
    emit noticeChanged();
}

void PluginUiController::emitClosedEvent()
{
    QJsonObject event;
    event.insert(u"windowId"_s, m_spec.id);
    event.insert(u"type"_s, u"close"_s);
    event.insert(u"values"_s, currentValuesJson());
    fireEvent(std::move(event));
}

QVariant PluginUiController::nodeProp(const QVariantMap& node, const QString& key, const QVariant& fallback) const
{
    const QString id = node.value(u"id"_s).toString();
    if (!id.isEmpty()) {
        const auto pit = m_patches.constFind(id);
        if (pit != m_patches.constEnd()) {
            const QVariantMap patched = pit->toMap();
            const auto kit = patched.constFind(key);
            if (kit != patched.constEnd())
                return *kit;
        }
    }
    const auto it = node.constFind(key);
    return it != node.constEnd() ? *it : fallback;
}

bool PluginUiController::nodeFillsHeight(const QVariantMap& node, bool listByDefault) const
{
    const QString type = node.value(u"type"_s).toString();
    if (type == u"split")
        return true;
    if (type == u"spacer")
        return node.value(u"fill"_s).toBool() || !node.contains(u"size"_s);
    if (type == u"list")
        return listByDefault || node.value(u"fill"_s).toBool();
    if (!node.value(u"fill"_s).toBool())
        return false;
    return type == u"textarea" || type == u"code" || type == u"tabs"
        || type == u"column" || type == u"image";
}

bool PluginUiController::listHasVerticalFill(const QVariantList& nodes, bool listByDefault) const
{
    for (const QVariant& item : nodes) {
        const QVariantMap map = item.toMap();
        if (map.isEmpty())
            continue;
        if (!nodeProp(map, u"visible"_s, true).toBool())
            continue;
        if (nodeFillsHeight(map, listByDefault))
            return true;
    }
    return false;
}

QVariant PluginUiController::valueOf(const QString& id, const QVariant& fallback) const
{
    if (id.isEmpty())
        return fallback;
    const auto it = m_values.constFind(id);
    return it != m_values.constEnd() ? *it : fallback;
}

void PluginUiController::setValue(const QString& id, const QVariant& value, bool emitEvent, const QString& eventType)
{
    if (id.isEmpty())
        return;
    const QVariant previous = m_values.value(id);
    const bool changed = previous != value;
    if (changed) {
        if (!emitEvent && !m_beforeEdit.contains(id))
            m_beforeEdit.insert(id, previous);
        m_values.insert(id, value);
        m_spec.values.insert(id, QJsonValue::fromVariant(value));
        emit valuesChanged();
    }
    if (!emitEvent)
        return;
    const bool committed = m_beforeEdit.contains(id) ? m_beforeEdit.take(id) != value : changed;
    if (!committed && eventType != u"submit")
        return;
    QJsonObject event;
    event.insert(u"windowId"_s, m_spec.id);
    event.insert(u"type"_s, eventType.isEmpty() ? u"change"_s : eventType);
    event.insert(u"id"_s, id);
    event.insert(u"value"_s, QJsonValue::fromVariant(value));
    event.insert(u"values"_s, currentValuesJson());
    fireEvent(std::move(event));
}

QString PluginUiController::textForCopyFrom(const QString& targetId) const
{
    if (targetId.isEmpty())
        return {};
    if (m_values.contains(targetId))
        return m_values.value(targetId).toString();
    if (m_patches.contains(targetId)) {
        const QVariantMap patched = m_patches.value(targetId).toMap();
        if (patched.contains(u"text"_s))
            return patched.value(u"text"_s).toString();
        if (patched.contains(u"value"_s))
            return patched.value(u"value"_s).toString();
    }
    const QString inBody = findTextInNodes(m_spec.body, targetId);
    return !inBody.isEmpty() ? inBody : findTextInNodes(m_spec.toolbar, targetId);
}

void PluginUiController::clickButton(const QString& id, const QString& copy, const QString& copyFrom, const QString& openUrl, bool closeAfter)
{
    if (!copy.isEmpty())
        copyText(copy);
    else if (!copyFrom.isEmpty()) {
        const QString text = textForCopyFrom(copyFrom);
        if (!text.isEmpty())
            copyText(text);
    }
    if (!openUrl.isEmpty())
        openExternalUrl(openUrl);
    if (!id.isEmpty()) {
        QJsonObject event;
        event.insert(u"windowId"_s, m_spec.id);
        event.insert(u"type"_s, u"click"_s);
        event.insert(u"id"_s, id);
        event.insert(u"values"_s, currentValuesJson());
        fireEvent(std::move(event));
    }
    if (closeAfter)
        requestClose();
}

void PluginUiController::listEvent(
    const QString& id, const QString& type, const QString& itemId, const QVariant& itemData, const QString& actionId)
{
    if (!id.isEmpty() && (type == u"select" || type == u"activate")) {
        if (m_values.value(id).toString() != itemId) {
            m_values.insert(id, itemId);
            m_spec.values.insert(id, itemId);
            emit valuesChanged();
        }
    }
    QJsonObject itemObj {{u"id"_s, itemId}};
    if (itemData.isValid() && !itemData.isNull())
        itemObj.insert(u"data"_s, QJsonValue::fromVariant(itemData));
    QJsonObject event;
    event.insert(u"windowId"_s, m_spec.id);
    event.insert(u"type"_s, type);
    event.insert(u"id"_s, id);
    event.insert(u"value"_s, itemId);
    event.insert(u"item"_s, itemObj);
    if (!actionId.isEmpty())
        event.insert(u"action"_s, actionId);
    event.insert(u"values"_s, currentValuesJson());
    fireEvent(std::move(event));
}

void PluginUiController::tabChanged(const QString& id, const QString& tabId)
{
    if (!id.isEmpty()) {
        updateTabCurrentInNodes(m_spec.body, id, tabId);
        if (m_patches.contains(id)) {
            QVariantMap p = m_patches.value(id).toMap();
            p.insert(u"current"_s, tabId);
            m_patches.insert(id, p);
        }
        if (m_values.value(id).toString() != tabId) {
            m_values.insert(id, tabId);
            m_spec.values.insert(id, tabId);
            emit valuesChanged();
        }
        QJsonObject event;
        event.insert(u"windowId"_s, m_spec.id);
        event.insert(u"type"_s, u"tab"_s);
        event.insert(u"id"_s, id);
        event.insert(u"value"_s, tabId);
        event.insert(u"values"_s, currentValuesJson());
        fireEvent(std::move(event));
    }
}

void PluginUiController::pickFile(const QString& id, const QString& dialogTitle, const QStringList& extensions)
{
    if (!m_hooks.pickFile)
        return;
    const QString chosen = m_hooks.pickFile(dialogTitle, extensions);
    if (!chosen.isEmpty())
        setValue(id, chosen, true, u"change"_s);
}

void PluginUiController::pickFolder(const QString& id, const QString& dialogTitle)
{
    if (!m_hooks.pickFolder)
        return;
    const QString chosen = m_hooks.pickFolder(dialogTitle);
    if (!chosen.isEmpty())
        setValue(id, chosen, true, u"change"_s);
}

void PluginUiController::copyText(const QString& text)
{
    if (text.isEmpty())
        return;
    if (m_hooks.copyText)
        m_hooks.copyText(text);
    else if (QClipboard* cb = QGuiApplication::clipboard())
        cb->setText(text);
    flashNotice(QCoreApplication::translate("PluginUiWindow", "已复制到剪贴板"), u"ok"_s, 2000);
}

void PluginUiController::openExternalUrl(const QString& url)
{
    if (!plugin::ui::isSafeExternalUrl(url))
        return;
    if (m_hooks.openUrl)
        m_hooks.openUrl(url);
    else
        QDesktopServices::openUrl(QUrl(url));
}

void PluginUiController::requestClose()
{
    if (m_hooks.closeWindow)
        m_hooks.closeWindow();
}

void PluginUiController::fireEvent(QJsonObject event)
{
    if (m_hooks.emitEvent)
        m_hooks.emitEvent(event);
}

// ---- PluginUiManager -------------------------------------------------------

PluginUiManager::PluginUiManager(Options options, QObject* parent)
    : QObject(parent)
    , m_options(std::move(options))
{
}

PluginUiManager::~PluginUiManager()
{
    closeAll();
}

QString PluginUiManager::sizeGroupFor(const QString& pluginId, const QString& windowId)
{
    return u"PluginUi."_s + pluginId + u"."_s + windowId;
}

QJsonObject PluginUiManager::openWindow(const QString& pluginId, const QString& dataDir, const QJsonObject& arguments, QString* error)
{
    QQmlEngine* engine = m_options.engine ? m_options.engine() : nullptr;
    if (!engine) {
        if (error)
            *error = u"Host UI engine is not available"_s;
        return {};
    }
    const plugin::ui::Context ctx {m_options.pluginDir ? m_options.pluginDir(pluginId) : QString(), dataDir};
    auto parsed = plugin::ui::parseOpen(arguments, ctx, error);
    if (!parsed)
        return {};

    const WindowKey key {pluginId, parsed->id};
    const bool permitted = !m_options.mayActivateForeground || m_options.mayActivateForeground(pluginId);
    const bool allowForeground = !m_options.offscreen && permitted;
    if (!permitted && parsed->alwaysOnTop) {
        parsed->hasAlwaysOnTop = false;
        parsed->alwaysOnTop = false;
    }

    if (const auto it = m_windows.find(key); it != m_windows.end() && it->second.window && it->second.controller) {
        Entry& existing = it->second;
        existing.dataDir = dataDir;
        if (!parsed->hasAlwaysOnTop)
            parsed->alwaysOnTop = existing.controller->spec().alwaysOnTop;
        applyWindowState(existing, *parsed, parsed->hasExplicitSize || !parsed->resizable);
        if (existing.controller->spec().alwaysOnTop != parsed->alwaysOnTop)
            setNativeTopmost(existing.window, parsed->alwaysOnTop);
        existing.controller->replaceSpec(std::move(*parsed));
        showWindow(existing, allowForeground, false);
        return {{u"windowId"_s, key.windowId}, {u"open"_s, true}};
    }

    if (openWindowCount(pluginId) >= plugin::ui::kMaxWindowsPerPlugin) {
        if (error)
            *error = u"单个插件最多同时打开 %1 个界面窗口"_s.arg(plugin::ui::kMaxWindowsPerPlugin);
        return {};
    }
    if (openWindowCount() >= plugin::ui::kMaxWindowsTotal) {
        if (error)
            *error = u"打开的插件界面窗口数量已达上限（%1 个）"_s.arg(plugin::ui::kMaxWindowsTotal);
        return {};
    }

    const QString rawName = m_options.pluginDisplayName ? m_options.pluginDisplayName(pluginId) : pluginId;
    const QString cleanedName = plugin::toastWords(rawName, true);
    const QString displayName = cleanedName.isEmpty() ? pluginId : cleanedName;
    const bool official = m_options.pluginIsOfficial ? m_options.pluginIsOfficial(pluginId) : pluginId.startsWith(u"winshun."_s);
    const QString defaultIcon = m_options.pluginDefaultIcon ? m_options.pluginDefaultIcon(pluginId) : QString();

    const int initW = parsed->width;
    const int initH = parsed->height;
    const int minW = parsed->minWidth;
    const int minH = parsed->minHeight;
    const bool resizable = parsed->resizable;
    const bool rememberSize = parsed->rememberSize && resizable && !m_options.stateFile.isEmpty() && !m_options.offscreen;

    auto* frame = new WindowFrame(true);
    if (!resizable || parsed->collapsed)
        frame->setFixedSize(true);

    QPointer<PluginUiManager> self(this);
    PluginUiController::Hooks hooks;
    hooks.emitEvent = [self, pluginId](const QJsonObject& event) {
        if (!self)
            return;
        if (self->m_options.onUserInteraction && event.value(u"type"_s).toString() != u"close")
            self->m_options.onUserInteraction(pluginId);
        if (self->m_options.sendEvent)
            self->m_options.sendEvent(pluginId, event);
    };
    hooks.closeWindow = [self, key] {
        if (!self)
            return;
        const auto it = self->m_windows.find(key);
        if (it != self->m_windows.end() && it->second.window)
            it->second.window->close();
    };
    hooks.copyText = m_options.copyText;
    hooks.openUrl = m_options.openUrl;
    hooks.setAlwaysOnTop = [self, key](bool enabled) {
        if (!self)
            return;
        const auto it = self->m_windows.find(key);
        if (it != self->m_windows.end() && it->second.window)
            setNativeTopmost(it->second.window, enabled);
    };
    hooks.pickFile = [self, key](const QString& title, const QStringList& extensions) -> QString {
        if (!self)
            return {};
        const auto it = self->m_windows.find(key);
        QQuickWindow* owner = it != self->m_windows.end() ? it->second.window.data() : nullptr;
        if (self->m_options.pickFile)
            return self->m_options.pickFile(owner, title, extensions);
        const HWND hwnd = owner ? reinterpret_cast<HWND>(owner->winId()) : nullptr;
        const QString caption = title.isEmpty() ? QCoreApplication::translate("PluginUiWindow", "选择文件") : title;
        return shell::pickFile(hwnd, caption, fileFiltersFor(extensions));
    };
    hooks.pickFolder = [self, key](const QString& title) -> QString {
        if (!self)
            return {};
        const auto it = self->m_windows.find(key);
        QQuickWindow* owner = it != self->m_windows.end() ? it->second.window.data() : nullptr;
        if (self->m_options.pickFolder)
            return self->m_options.pickFolder(owner, title);
        const HWND hwnd = owner ? reinterpret_cast<HWND>(owner->winId()) : nullptr;
        const QString caption = title.isEmpty() ? QCoreApplication::translate("PluginUiWindow", "选择文件夹") : title;
        return shell::pickFolder(hwnd, caption);
    };

    auto* controller = new PluginUiController(pluginId, displayName, official, defaultIcon, std::move(*parsed), std::move(hooks));

    QQmlComponent component(engine, QUrl(u"qrc:/qt/qml/WinShun/PluginUiWindow.qml"_s));
    QObject* created = component.createWithInitialProperties(
        {{u"controller"_s, QVariant::fromValue(controller)}, {u"frame"_s, QVariant::fromValue(frame)}});
    auto* window = qobject_cast<QQuickWindow*>(created);
    if (!window) {
        const QString msg = component.errorString();
        if (error)
            *error = u"无法创建插件窗口：%1"_s.arg(msg);
        delete created;
        delete controller;
        delete frame;
        return {};
    }

    controller->setParent(window);
    frame->setParent(window);
    window->setMinimumSize(QSize(minW, minH));
    window->resize(initW, initH);

    if (!m_options.offscreen)
        win::keepAlpha(window, true);
    window->create();
    frame->setWindow(window);
    connect(frame, &WindowFrame::doubleClicked, controller, [controller] {
        const QString action = controller->spec().titleBarDoubleClickAction;
        if (!action.isEmpty())
            controller->chromeAction(action);
    });
    connect(frame, &WindowFrame::captionMiddleClicked, controller, [controller] {
        if (controller->spec().closeOnTitleBarMiddleClick)
            controller->requestClose();
    });

    const bool dark = m_options.isDarkMode ? m_options.isDarkMode()
                                           : (QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark);
    if (!m_options.offscreen) {
        win::styleFramelessWindow(window, SystemTheme::backdropAvailable());
        win::setDarkFrame(window, dark);
        win::keepDarkFrameOnShow(window);
    }

    SavedWindowSize* saved = nullptr;
    if (rememberSize) {
        saved = new SavedWindowSize(m_options.stateFile, sizeGroupFor(pluginId, key.windowId), window);
        saved->setWindow(window);
        saved->placeOn(nullptr, !controller->collapsed());
    } else if (!m_options.offscreen) {
        QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
        if (!screen)
            screen = QGuiApplication::primaryScreen();
        if (screen) {
            const QRect area = screen->availableGeometry();
            const QSize fitSize = SavedWindowSize::fit(QSize(initW, initH), QSize(minW, minH), area.size());
            window->setScreen(screen);
            window->setGeometry(QRect(area.center() - QPoint(fitSize.width() / 2, fitSize.height() / 2), fitSize));
        }
    }

    Entry entry;
    entry.window = window;
    entry.controller = controller;
    entry.frame = frame;
    entry.savedSize = saved;
    entry.dataDir = dataDir;
    applyWindowState(entry, controller->spec(), false);
    if (controller->alwaysOnTop())
        setNativeTopmost(window, true);
    m_windows.emplace(key, entry);

    connect(window, &QWindow::visibleChanged, this, [this, key, window](bool visible) {
        if (visible)
            return;
        const auto it = m_windows.find(key);
        if (it == m_windows.end() || it->second.window != window)
            return;
        const bool notifyPlugin = !it->second.closingProgrammatically;
        destroyEntry(key, notifyPlugin);
    });

    showWindow(m_windows.at(key), allowForeground, true);
    return {{u"windowId"_s, key.windowId}, {u"open"_s, true}};
}

void PluginUiManager::applyWindowState(Entry& entry, const plugin::ui::WindowSpec& spec, bool resize)
{
    QQuickWindow* window = entry.window;
    const bool wasCollapsed = entry.expandedSize.isValid();
    if (spec.collapsed && !wasCollapsed) {
        if (window->windowStates().testFlag(Qt::WindowMaximized))
            window->setWindowStates(window->windowStates() & ~Qt::WindowMaximized);
        entry.expandedSize = window->size();
        entry.expandedMaxHeight = window->maximumHeight();
    }

    entry.frame->setFixedSize(!spec.resizable || spec.collapsed);
    entry.frame->setCaptionGestures(!spec.titleBarDoubleClickAction.isEmpty(), spec.closeOnTitleBarMiddleClick);
    if (wasCollapsed)
        window->setMaximumHeight(entry.expandedMaxHeight);
    window->setMinimumSize({spec.minWidth, spec.collapsed ? spec.collapsedHeight : spec.minHeight});
    const QSize requested(spec.width, spec.height);
    if (spec.collapsed) {
        if (resize)
            entry.expandedSize = requested;
        window->setMaximumHeight(spec.collapsedHeight);
        window->resize(std::max(entry.expandedSize.width(), spec.minWidth), spec.collapsedHeight);
    } else if (wasCollapsed || resize) {
        window->resize((resize ? requested : entry.expandedSize).expandedTo(window->minimumSize()));
        entry.expandedSize = {};
    }
    if (m_options.offscreen && window->contentItem())
        window->contentItem()->setSize(window->size());
}

void PluginUiManager::showWindow(Entry& entry, bool activate, bool initial)
{
    if (!entry.window)
        return;
    QQuickWindow* window = entry.window;
    if (m_options.offscreen) {
        if (window->contentItem())
            window->contentItem()->setSize(window->size());
        return;
    }
    if (initial) {
        window->setProperty("arriving", true);
        if (activate)
            win::expectActivation(window);
        win::setCloaked(window, true);
        QPointer<QQuickWindow> guarded(window);
        connect(window, &QQuickWindow::frameSwapped, this, [guarded] {
            if (guarded && guarded->isVisible())
                win::setCloaked(guarded, false);
        }, Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
        QTimer::singleShot(300, this, [guarded] {
            if (guarded && guarded->isVisible())
                win::setCloaked(guarded, false);
        });
    }
    if (!activate) {
        window->setProperty("_q_showWithoutActivating", true);
        win::showInItsState(window);
        return;
    }
    window->setProperty("_q_showWithoutActivating", false);
    win::showInItsState(window);
    window->raise();
    win::bringToFront(window);
    window->requestActivate();
}

QJsonObject PluginUiManager::updateWindow(const QString& pluginId, const QString& dataDir, const QJsonObject& arguments, QString* error)
{
    const plugin::ui::Context ctx {m_options.pluginDir ? m_options.pluginDir(pluginId) : QString(), dataDir};
    auto parsed = plugin::ui::parseUpdate(arguments, ctx, error);
    if (!parsed)
        return {};
    const WindowKey key {pluginId, parsed->id};
    const auto it = m_windows.find(key);
    if (it == m_windows.end() || !it->second.window || !it->second.controller) {
        if (error)
            *error = u"窗口「%1」未打开"_s.arg(parsed->id);
        return {};
    }
    if (parsed->alwaysOnTop.value_or(false) && m_options.mayActivateForeground && !m_options.mayActivateForeground(pluginId))
        parsed->alwaysOnTop.reset();
    if (!it->second.controller->applyUpdate(*parsed, ctx, error))
        return {};
    const plugin::ui::WindowSpec& spec = it->second.controller->spec();
    if (parsed->collapsed.has_value())
        applyWindowState(it->second, spec, false);
    if (parsed->alwaysOnTop.has_value() && it->second.window)
        setNativeTopmost(it->second.window, spec.alwaysOnTop);
    if (parsed->activate) {
        const bool allow = !m_options.offscreen && (!m_options.mayActivateForeground || m_options.mayActivateForeground(pluginId));
        if (allow)
            showWindow(it->second, true, false);
    }
    return {{u"windowId"_s, parsed->id}, {u"open"_s, true}};
}

QJsonObject PluginUiManager::closeWindow(const QString& pluginId, const QJsonObject& arguments, QString* error)
{
    if (arguments.value(u"all"_s).toBool(false)) {
        const int before = openWindowCount(pluginId);
        closePluginWindows(pluginId);
        return {{u"closed"_s, before}};
    }
    const QString id = arguments.value(u"id"_s).toString(u"main"_s).trimmed();
    if (!plugin::ui::isValidId(id)) {
        if (error)
            *error = u"id 不合法"_s;
        return {};
    }
    const WindowKey key {pluginId, id};
    if (!m_windows.contains(key))
        return {{u"closed"_s, 0}};
    destroyEntry(key, false);
    return {{u"closed"_s, 1}};
}

void PluginUiManager::destroyEntry(const WindowKey& key, bool notifyPlugin, bool immediate)
{
    const auto it = m_windows.find(key);
    if (it == m_windows.end())
        return;
    Entry entry = std::move(it->second);
    m_windows.erase(it);
    entry.closingProgrammatically = true;
    if (notifyPlugin && entry.controller)
        entry.controller->emitClosedEvent();
    if (entry.window) {
        if (entry.window->isVisible()) {
            if (!m_options.offscreen)
                win::setCloaked(entry.window, true);
            entry.window->hide();
        }
        if (immediate) {
            delete entry.window.data();
        } else {
            m_dying.erase(std::remove_if(m_dying.begin(), m_dying.end(),
                              [](const QPointer<QQuickWindow>& w) { return w.isNull(); }),
                m_dying.end());
            m_dying.push_back(entry.window);
            entry.window->deleteLater();
        }
    }
}

void PluginUiManager::closePluginWindows(const QString& pluginId)
{
    std::vector<WindowKey> keys;
    for (const auto& [k, _] : m_windows) {
        if (k.pluginId == pluginId)
            keys.push_back(k);
    }
    for (const WindowKey& k : keys)
        destroyEntry(k, false);
}

void PluginUiManager::closeAll()
{
    std::vector<WindowKey> keys;
    keys.reserve(m_windows.size());
    for (const auto& [k, _] : m_windows)
        keys.push_back(k);
    for (const WindowKey& k : keys)
        destroyEntry(k, false, true);
    auto dying = std::move(m_dying);
    m_dying.clear();
    for (const QPointer<QQuickWindow>& w : dying) {
        if (w)
            delete w.data();
    }
}

bool PluginUiManager::hasVisibleWindow(const QString& pluginId) const
{
    for (const auto& [k, entry] : m_windows) {
        if (k.pluginId == pluginId && entry.window && (entry.window->isVisible() || m_options.offscreen))
            return true;
    }
    return false;
}

int PluginUiManager::openWindowCount(const QString& pluginId) const
{
    if (pluginId.isEmpty())
        return static_cast<int>(m_windows.size());
    int count = 0;
    for (const auto& [k, _] : m_windows) {
        if (k.pluginId == pluginId)
            ++count;
    }
    return count;
}

QQuickWindow* PluginUiManager::windowFor(const QString& pluginId, const QString& windowId) const
{
    const auto it = m_windows.find({pluginId, windowId});
    return it == m_windows.end() ? nullptr : it->second.window.data();
}

PluginUiController* PluginUiManager::controllerFor(const QString& pluginId, const QString& windowId) const
{
    const auto it = m_windows.find({pluginId, windowId});
    return it == m_windows.end() ? nullptr : it->second.controller.data();
}

void PluginUiManager::restyleAll(bool backdropAvailable, bool dark)
{
    if (m_options.offscreen)
        return;
    for (auto& [_, entry] : m_windows) {
        if (!entry.window)
            continue;
        win::styleFramelessWindow(entry.window, backdropAvailable);
        win::setDarkFrame(entry.window, dark);
    }
}

} // namespace ws

#include "moc_PluginUiManager.cpp"
