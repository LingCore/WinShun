#include "StyleHook.h"

#include <QByteArrayView>
#include <QDebug>
#include <QJSValue>
#include <QMetaProperty>
#include <QQmlContext>
#include <QQuickWindow>

#include <array>
#include <string_view>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

enum Prop : std::uint8_t {
    PropHovered = 0,
    PropPressed,
    PropChecked,
    PropFocused,
    PropSelected,
    PropCurrent,
    PropActive,
    PropError,
    PropIsAll,
    PropHighlighted,
    PropDanger,
    PropMaximized,
    PropMixed,
    PropHueIndex,
    PropCount,
    PropCurrentIndex,
    PropHoveredIndex,
    PropPressedIndex,
    PropSegments,
    PropKind,
    PropPaint,
    PropSize,
    PropOrientation,
    PropPosition,
    PropExtent,
    PropCorner,
    PropFill,
    PropDpr,
    PropFlat,
    PropIconOnly,
    PropRole,
    // Derived legacy names (themes/brand, themes/tactile)
    PropRaised,
    PropInField,
    PropBar,
    PropInMenu,
    PropKeyed,
    PropCheckbox,
    PropCountTotal
};

static_assert(PropCountTotal <= 64, "Prop count must fit in uint64_t mask");

struct PropName {
    std::string_view name;
    std::uint8_t id;
};

constexpr std::array<PropName, PropCountTotal> kPropNames {{
    {"hovered",      PropHovered},
    {"pressed",      PropPressed},
    {"checked",      PropChecked},
    {"focused",      PropFocused},
    {"selected",     PropSelected},
    {"current",      PropCurrent},
    {"active",       PropActive},
    {"error",        PropError},
    {"isAll",        PropIsAll},
    {"highlighted",  PropHighlighted},
    {"danger",       PropDanger},
    {"maximized",    PropMaximized},
    {"mixed",        PropMixed},
    {"hueIndex",     PropHueIndex},
    {"count",        PropCount},
    {"currentIndex", PropCurrentIndex},
    {"hoveredIndex", PropHoveredIndex},
    {"pressedIndex", PropPressedIndex},
    {"segments",     PropSegments},
    {"kind",         PropKind},
    {"paint",        PropPaint},
    {"size",         PropSize},
    {"orientation",  PropOrientation},
    {"position",     PropPosition},
    {"extent",       PropExtent},
    {"corner",       PropCorner},
    {"fill",         PropFill},
    {"dpr",          PropDpr},
    {"flat",         PropFlat},
    {"iconOnly",     PropIconOnly},
    {"role",         PropRole},
    {"raised",       PropRaised},
    {"inField",      PropInField},
    {"bar",          PropBar},
    {"inMenu",       PropInMenu},
    {"keyed",        PropKeyed},
    {"checkbox",     PropCheckbox},
}};

int findPropId(std::string_view name)
{
    for (const PropName& entry : kPropNames) {
        if (entry.name == name)
            return entry.id;
    }
    return -1;
}

constexpr std::uint64_t propBit(std::uint8_t propId)
{
    return std::uint64_t(1) << propId;
}

QVariantMap toVariantMap(const QVariant& value)
{
    if (!value.isValid() || value.isNull())
        return {};
    if (value.metaType().id() == QMetaType::QVariantMap)
        return value.toMap();
    if (value.canConvert<QJSValue>()) {
        const QJSValue js = value.value<QJSValue>();
        if (js.isObject() && !js.isNull() && !js.isUndefined())
            return js.toVariant().toMap();
        return {};
    }
    return value.toMap();
}

} // namespace

StyleHook::StyleHook(QQuickItem* parent)
    : QQuickItem(parent)
{
}

void StyleHook::setPart(QQmlComponent* part)
{
    if (m_part == part)
        return;
    m_part = part;
    emit partChanged();
    if (isComponentComplete())
        rebuild();
}

void StyleHook::setLazy(bool value)
{
    if (flag(FlagLazy) == value)
        return;
    if (value)
        m_flags |= FlagLazy;
    else
        m_flags &= ~FlagLazy;
    emit lazyChanged();
    if (!value && !m_item && m_part && isComponentComplete())
        rebuild();
}

void StyleHook::setBoolProp(Flag f, std::uint8_t propId, bool value, void (StyleHook::*signal)())
{
    if (flag(f) == value)
        return;
    if (value)
        m_flags |= f;
    else
        m_flags &= ~f;
    pushProp(propId);
    emit (this->*signal)();
}

void StyleHook::setHovered(bool value)     { setBoolProp(FlagHovered,     PropHovered,     value, &StyleHook::hoveredChanged); }
void StyleHook::setPressed(bool value)     { setBoolProp(FlagPressed,     PropPressed,     value, &StyleHook::pressedChanged); }
void StyleHook::setChecked(bool value)     { setBoolProp(FlagChecked,     PropChecked,     value, &StyleHook::checkedChanged); }
void StyleHook::setFocused(bool value)     { setBoolProp(FlagFocused,     PropFocused,     value, &StyleHook::focusedChanged); }
void StyleHook::setSelected(bool value)    { setBoolProp(FlagSelected,    PropSelected,    value, &StyleHook::selectedChanged); }
void StyleHook::setCurrent(bool value)     { setBoolProp(FlagCurrent,     PropCurrent,     value, &StyleHook::currentChanged); }
void StyleHook::setActive(bool value)      { setBoolProp(FlagActive,      PropActive,      value, &StyleHook::activeChanged); }
void StyleHook::setError(bool value)       { setBoolProp(FlagError,       PropError,       value, &StyleHook::errorChanged); }
void StyleHook::setIsAll(bool value)       { setBoolProp(FlagIsAll,       PropIsAll,       value, &StyleHook::isAllChanged); }
void StyleHook::setHighlighted(bool value) { setBoolProp(FlagHighlighted, PropHighlighted, value, &StyleHook::highlightedChanged); }
void StyleHook::setDanger(bool value)      { setBoolProp(FlagDanger,      PropDanger,      value, &StyleHook::dangerChanged); }
void StyleHook::setFlat(bool value)        { setBoolProp(FlagFlat,        PropFlat,        value, &StyleHook::flatChanged); }
void StyleHook::setIconOnly(bool value)    { setBoolProp(FlagIconOnly,    PropIconOnly,    value, &StyleHook::iconOnlyChanged); }
void StyleHook::setMaximized(bool value)   { setBoolProp(FlagMaximized,   PropMaximized,   value, &StyleHook::maximizedChanged); }
void StyleHook::setMixed(bool value)       { setBoolProp(FlagMixed,       PropMixed,       value, &StyleHook::mixedChanged); }

void StyleHook::setHueIndex(int value)
{
    if (m_hueIndex == value)
        return;
    m_hueIndex = value;
    pushProp(PropHueIndex);
    emit hueIndexChanged();
}

void StyleHook::setCount(int value)
{
    if (m_count == value)
        return;
    m_count = value;
    pushProp(PropCount);
    emit countChanged();
}

void StyleHook::setCurrentIndex(int value)
{
    if (m_currentIndex == value)
        return;
    m_currentIndex = value;
    pushProp(PropCurrentIndex);
    emit currentIndexChanged();
}

void StyleHook::setHoveredIndex(int value)
{
    if (m_hoveredIndex == value)
        return;
    m_hoveredIndex = value;
    pushProp(PropHoveredIndex);
    emit hoveredIndexChanged();
}

void StyleHook::setPressedIndex(int value)
{
    if (m_pressedIndex == value)
        return;
    m_pressedIndex = value;
    pushProp(PropPressedIndex);
    emit pressedIndexChanged();
}

void StyleHook::setSegments(const QVariant& value)
{
    m_segments = value;
    pushProp(PropSegments);
    emit segmentsChanged();
}

void StyleHook::setKind(const QString& value)
{
    if (m_kind == value)
        return;
    m_kind = value;
    pushProp(PropKind);
    pushProp(PropCheckbox);
    emit kindChanged();
}

void StyleHook::setPaint(const QString& value)
{
    if (m_paint == value)
        return;
    m_paint = value;
    pushProp(PropPaint);
    emit paintChanged();
}

void StyleHook::setSize(qreal value)
{
    if (m_size == value)
        return;
    m_size = value;
    pushProp(PropSize);
    emit sizeChanged();
}

void StyleHook::setOrientation(int value)
{
    if (m_orientation == value)
        return;
    m_orientation = value;
    pushProp(PropOrientation);
    emit orientationChanged();
}

void StyleHook::setPosition(qreal value)
{
    if (m_position == value)
        return;
    m_position = value;
    pushProp(PropPosition);
    emit positionChanged();
}

void StyleHook::setExtent(qreal value)
{
    if (m_extent == value)
        return;
    m_extent = value;
    pushProp(PropExtent);
    emit extentChanged();
}

void StyleHook::setCorner(qreal value)
{
    if (m_corner == value)
        return;
    m_corner = value;
    pushProp(PropCorner);
    emit cornerChanged();
}

void StyleHook::setFill(const QColor& value)
{
    if (m_fill == value)
        return;
    m_fill = value;
    pushProp(PropFill);
    emit fillChanged();
}

void StyleHook::setDpr(qreal value)
{
    const qreal effectiveBefore = dpr();
    m_dpr = value > 0 ? value : 0;
    const qreal effectiveAfter = dpr();
    if (effectiveAfter == effectiveBefore)
        return;
    pushProp(PropDpr);
    emit dprChanged();
}

void StyleHook::setRole(const QString& value)
{
    if (m_role == value)
        return;
    const bool wasInMenu = inMenu();
    m_role = value;
    pushProp(PropRole);
    pushProp(PropRaised);
    pushProp(PropInField);
    pushProp(PropBar);
    pushProp(PropInMenu);
    pushProp(PropKeyed);
    emit roleChanged();
    if (inMenu() != wasInMenu)
        emit inMenuChanged();
}

bool StyleHook::inMenu() const
{
    return m_role == u"menu"_s;
}

void StyleHook::setExtra(const QVariant& value)
{
    m_extraRaw = value;
    QVariantMap next = toVariantMap(value);
    if (next == m_extraMap)
        return;
    const std::uint64_t previousOverrides = m_extraOverrideMask;
    m_extraMap = std::move(next);
    m_extraOverrideMask = 0;
    for (auto it = m_extraMap.cbegin(); it != m_extraMap.cend(); ++it) {
        const QByteArray utf8 = it.key().toUtf8();
        if (const int id = findPropId(std::string_view(utf8.constData(), static_cast<size_t>(utf8.size()))); id >= 0)
            m_extraOverrideMask |= propBit(static_cast<std::uint8_t>(id));
    }
    if (m_item)
        applyExtraTo(m_item, previousOverrides);
    emit extraChanged();
}

QVariant StyleHook::propValue(std::uint8_t propId) const
{
    switch (propId) {
    case PropHovered:      return hovered();
    case PropPressed:      return pressed();
    case PropChecked:      return checked();
    case PropFocused:      return focused();
    case PropSelected:     return selected();
    case PropCurrent:      return current();
    case PropActive:       return active();
    case PropError:        return error();
    case PropIsAll:        return isAll();
    case PropHighlighted:  return highlighted();
    case PropDanger:       return danger();
    case PropMaximized:    return maximized();
    case PropMixed:        return mixed();
    case PropHueIndex:     return m_hueIndex;
    case PropCount:        return m_count;
    case PropCurrentIndex: return m_currentIndex;
    case PropHoveredIndex: return m_hoveredIndex;
    case PropPressedIndex: return m_pressedIndex;
    case PropSegments:     return m_segments;
    case PropKind:         return m_kind;
    case PropPaint:        return m_paint;
    case PropSize:         return m_size;
    case PropOrientation:  return m_orientation;
    case PropPosition:     return m_position;
    case PropExtent:       return m_extent;
    case PropCorner:       return m_corner;
    case PropFill:         return m_fill;
    case PropDpr:          return dpr();
    case PropFlat:         return flat();
    case PropIconOnly:     return iconOnly();
    case PropRole:         return m_role;
    case PropRaised:       return m_role == u"rowAction"_s;
    case PropInField:      return m_role == u"scope"_s || m_role == u"fieldKey"_s;
    case PropBar:          return m_role != u"menu"_s;
    case PropInMenu:       return m_role == u"menu"_s;
    case PropKeyed:        return m_role == u"scope"_s;
    case PropCheckbox:     return m_kind == u"check"_s;
    default:               return {};
    }
}

void StyleHook::pushProp(std::uint8_t propId)
{
    if (!m_item)
        return;
    const std::uint64_t bit = propBit(propId);
    if ((m_targetMask & bit) == 0 || (m_extraOverrideMask & bit) != 0)
        return;
    for (const TargetBinding& binding : m_targets) {
        if (binding.prop == propId) {
            m_item->metaObject()->property(binding.metaIndex).write(m_item, propValue(propId));
            return;
        }
    }
}

void StyleHook::applyExtraTo(QQuickItem* target, std::uint64_t previousOverrides)
{
    const QMetaObject* mo = target->metaObject();
    // Restore any standard Hook property that used to be overridden by `extra`
    // and is no longer present in `m_extraMap`.
    const std::uint64_t restored = previousOverrides & ~m_extraOverrideMask & m_targetMask;
    if (restored != 0) {
        for (const TargetBinding& binding : m_targets) {
            if ((restored & propBit(binding.prop)) != 0)
                mo->property(binding.metaIndex).write(target, propValue(binding.prop));
        }
    }
    for (auto it = m_extraMap.cbegin(); it != m_extraMap.cend(); ++it) {
        const QByteArray key = it.key().toUtf8();
        const int idx = mo->indexOfProperty(key.constData());
        if (idx >= 0) {
            const QMetaProperty prop = mo->property(idx);
            if (prop.isWritable())
                prop.write(target, it.value());
        }
    }
}

void StyleHook::rebuild()
{
    const bool hadItem = (m_item != nullptr);
    if (QQuickItem* old = m_item) {
        m_item = nullptr;
        m_targets.clear();
        m_targetMask = 0;
        old->setParentItem(nullptr);
        old->setVisible(false);
        old->deleteLater();
    }

    if (!m_part || (lazy() && !isVisible())) {
        if (hadItem)
            emit itemChanged();
        return;
    }

    QQmlContext* ctx = m_part->creationContext();
    if (!ctx)
        ctx = qmlContext(this);

    QObject* created = m_part->beginCreate(ctx);
    auto* made = qobject_cast<QQuickItem*>(created);
    if (!made) {
        if (created) {
            m_part->completeCreate();
            delete created;
        }
        qWarning() << "Hook: the part could not be made:" << m_part->errorString();
        if (hadItem)
            emit itemChanged();
        return;
    }

    made->setParent(this);
    made->setParentItem(this);
    made->setPosition(QPointF(0, 0));
    made->setSize(QSizeF(width(), height()));

    const QMetaObject* mo = made->metaObject();
    const int start = QQuickItem::staticMetaObject.propertyCount();
    const int total = mo->propertyCount();
    for (int i = start; i < total; ++i) {
        const QMetaProperty prop = mo->property(i);
        if (!prop.isWritable())
            continue;
        const int id = findPropId(prop.name());
        if (id < 0)
            continue;
        const auto propId = static_cast<std::uint8_t>(id);
        const std::uint64_t bit = propBit(propId);
        // Keep the most derived declaration if a property was redeclared.
        if ((m_targetMask & bit) != 0) {
            for (TargetBinding& existing : m_targets) {
                if (existing.prop == propId) {
                    existing.metaIndex = static_cast<std::int16_t>(i);
                    break;
                }
            }
        } else {
            m_targets.push_back({propId, static_cast<std::int16_t>(i)});
            m_targetMask |= bit;
        }
    }

    // Write initial state before completeCreate() so Behaviors on the part do
    // not animate from defaults (matches Hook.qml's createObject(hook, now)).
    for (const TargetBinding& binding : m_targets) {
        if ((m_extraOverrideMask & propBit(binding.prop)) == 0)
            mo->property(binding.metaIndex).write(made, propValue(binding.prop));
    }
    if (!m_extraMap.isEmpty())
        applyExtraTo(made, 0);

    m_part->completeCreate();
    // A part's own "property var segments: []" is applied as it completes,
    // over what was written above: the list is written again, with a change
    // made meanwhile, before m_item was there to take it.
    for (const TargetBinding& binding : m_targets) {
        if (binding.prop == PropSegments && (m_extraOverrideMask & propBit(binding.prop)) == 0)
            mo->property(binding.metaIndex).write(made, propValue(binding.prop));
    }
    if (made->size() != QSizeF(width(), height()))
        made->setSize(QSizeF(width(), height()));

    m_item = made;
    emit itemChanged();
}

void StyleHook::refreshWindowDpr()
{
    const qreal next = window() ? window()->effectiveDevicePixelRatio() : 1.0;
    if (next == m_windowDpr)
        return;
    const qreal before = dpr();
    m_windowDpr = next;
    if (dpr() != before) {
        pushProp(PropDpr);
        emit dprChanged();
    }
}

void StyleHook::componentComplete()
{
    QQuickItem::componentComplete();
    refreshWindowDpr();
    if (!m_item)
        rebuild();
}

void StyleHook::geometryChange(const QRectF& now, const QRectF& before)
{
    QQuickItem::geometryChange(now, before);
    if (m_item && now.size() != before.size())
        m_item->setSize(now.size());
}

void StyleHook::itemChange(ItemChange change, const ItemChangeData& value)
{
    QQuickItem::itemChange(change, value);
    if (change == ItemVisibleHasChanged && value.boolValue && !m_item && m_part && isComponentComplete()) {
        rebuild();
    } else if (change == ItemDevicePixelRatioHasChanged || (change == ItemSceneChange && value.window)) {
        refreshWindowDpr();
    }
}

} // namespace ws

#include "moc_StyleHook.cpp"
