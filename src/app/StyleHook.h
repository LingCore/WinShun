#pragma once

#include <QColor>
#include <QPointer>
#include <QQmlComponent>
#include <QQuickItem>
#include <QString>
#include <QVarLengthArray>
#include <QVariant>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <cstdint>

namespace ws {

// Native C++ backing for Hook.qml: instantiates a theme look's Component part
// and pushes only the state properties that the part actually declares directly
// through QMetaProperty::write — avoiding 37 dynamic QML properties, per-part
// JS arrays/dictionaries, QQuickAnchors, and ~10 Qt.binding closures per Hook.
//
// Hook.qml subclasses this item solely to expose the two tiny JS helpers
// `out(name, fallback)` and `call(name, args, fallback)` so QML bindings read
// the part's output properties and helper methods with full native QV4
// dependency capture.
class StyleHook : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QQmlComponent* part READ part WRITE setPart NOTIFY partChanged FINAL)
    Q_PROPERTY(QQuickItem* item READ item NOTIFY itemChanged FINAL)
    Q_PROPERTY(bool lazy READ lazy WRITE setLazy NOTIFY lazyChanged FINAL)

    Q_PROPERTY(bool hovered READ hovered WRITE setHovered NOTIFY hoveredChanged FINAL)
    Q_PROPERTY(bool pressed READ pressed WRITE setPressed NOTIFY pressedChanged FINAL)
    Q_PROPERTY(bool checked READ checked WRITE setChecked NOTIFY checkedChanged FINAL)
    Q_PROPERTY(bool focused READ focused WRITE setFocused NOTIFY focusedChanged FINAL)
    Q_PROPERTY(bool selected READ selected WRITE setSelected NOTIFY selectedChanged FINAL)
    Q_PROPERTY(bool current READ current WRITE setCurrent NOTIFY currentChanged FINAL)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged FINAL)
    Q_PROPERTY(bool error READ error WRITE setError NOTIFY errorChanged FINAL)
    Q_PROPERTY(bool isAll READ isAll WRITE setIsAll NOTIFY isAllChanged FINAL)
    Q_PROPERTY(bool highlighted READ highlighted WRITE setHighlighted NOTIFY highlightedChanged FINAL)
    Q_PROPERTY(bool danger READ danger WRITE setDanger NOTIFY dangerChanged FINAL)
    Q_PROPERTY(bool flat READ flat WRITE setFlat NOTIFY flatChanged FINAL)
    Q_PROPERTY(bool iconOnly READ iconOnly WRITE setIconOnly NOTIFY iconOnlyChanged FINAL)
    Q_PROPERTY(bool maximized READ maximized WRITE setMaximized NOTIFY maximizedChanged FINAL)
    Q_PROPERTY(bool mixed READ mixed WRITE setMixed NOTIFY mixedChanged FINAL)

    Q_PROPERTY(int hueIndex READ hueIndex WRITE setHueIndex NOTIFY hueIndexChanged FINAL)
    Q_PROPERTY(int count READ count WRITE setCount NOTIFY countChanged FINAL)
    Q_PROPERTY(int currentIndex READ currentIndex WRITE setCurrentIndex NOTIFY currentIndexChanged FINAL)
    Q_PROPERTY(int hoveredIndex READ hoveredIndex WRITE setHoveredIndex NOTIFY hoveredIndexChanged FINAL)
    Q_PROPERTY(int pressedIndex READ pressedIndex WRITE setPressedIndex NOTIFY pressedIndexChanged FINAL)
    Q_PROPERTY(QVariant segments READ segments WRITE setSegments NOTIFY segmentsChanged FINAL)
    Q_PROPERTY(QString kind READ kind WRITE setKind NOTIFY kindChanged FINAL)
    Q_PROPERTY(QString paint READ paint WRITE setPaint NOTIFY paintChanged FINAL)
    Q_PROPERTY(qreal size READ size WRITE setSize NOTIFY sizeChanged FINAL)
    Q_PROPERTY(int orientation READ orientation WRITE setOrientation NOTIFY orientationChanged FINAL)
    Q_PROPERTY(qreal position READ position WRITE setPosition NOTIFY positionChanged FINAL)
    Q_PROPERTY(qreal extent READ extent WRITE setExtent NOTIFY extentChanged FINAL)
    Q_PROPERTY(qreal corner READ corner WRITE setCorner NOTIFY cornerChanged FINAL)
    Q_PROPERTY(QColor fill READ fill WRITE setFill NOTIFY fillChanged FINAL)
    // Explicit override (> 0), or automatic window()->effectiveDevicePixelRatio() when unset (0).
    Q_PROPERTY(qreal dpr READ dpr WRITE setDpr NOTIFY dprChanged FINAL)
    Q_PROPERTY(QString role READ role WRITE setRole NOTIFY roleChanged FINAL)
    Q_PROPERTY(QVariant extra READ extra WRITE setExtra NOTIFY extraChanged FINAL)

    Q_PROPERTY(bool inMenu READ inMenu NOTIFY inMenuChanged)

public:
    explicit StyleHook(QQuickItem* parent = nullptr);

    QQmlComponent* part() const { return m_part; }
    void setPart(QQmlComponent* part);

    QQuickItem* item() const { return m_item; }

    bool lazy() const { return flag(FlagLazy); }
    void setLazy(bool value);

    bool hovered() const { return flag(FlagHovered); }
    void setHovered(bool value);
    bool pressed() const { return flag(FlagPressed); }
    void setPressed(bool value);
    bool checked() const { return flag(FlagChecked); }
    void setChecked(bool value);
    bool focused() const { return flag(FlagFocused); }
    void setFocused(bool value);
    bool selected() const { return flag(FlagSelected); }
    void setSelected(bool value);
    bool current() const { return flag(FlagCurrent); }
    void setCurrent(bool value);
    bool active() const { return flag(FlagActive); }
    void setActive(bool value);
    bool error() const { return flag(FlagError); }
    void setError(bool value);
    bool isAll() const { return flag(FlagIsAll); }
    void setIsAll(bool value);
    bool highlighted() const { return flag(FlagHighlighted); }
    void setHighlighted(bool value);
    bool danger() const { return flag(FlagDanger); }
    void setDanger(bool value);
    bool flat() const { return flag(FlagFlat); }
    void setFlat(bool value);
    bool iconOnly() const { return flag(FlagIconOnly); }
    void setIconOnly(bool value);
    bool maximized() const { return flag(FlagMaximized); }
    void setMaximized(bool value);
    bool mixed() const { return flag(FlagMixed); }
    void setMixed(bool value);

    int hueIndex() const { return m_hueIndex; }
    void setHueIndex(int value);
    int count() const { return m_count; }
    void setCount(int value);
    int currentIndex() const { return m_currentIndex; }
    void setCurrentIndex(int value);
    int hoveredIndex() const { return m_hoveredIndex; }
    void setHoveredIndex(int value);
    int pressedIndex() const { return m_pressedIndex; }
    void setPressedIndex(int value);

    QVariant segments() const { return m_segments; }
    void setSegments(const QVariant& value);
    QString kind() const { return m_kind; }
    void setKind(const QString& value);
    QString paint() const { return m_paint; }
    void setPaint(const QString& value);
    qreal size() const { return m_size; }
    void setSize(qreal value);
    int orientation() const { return m_orientation; }
    void setOrientation(int value);
    qreal position() const { return m_position; }
    void setPosition(qreal value);
    qreal extent() const { return m_extent; }
    void setExtent(qreal value);
    qreal corner() const { return m_corner; }
    void setCorner(qreal value);
    QColor fill() const { return m_fill; }
    void setFill(const QColor& value);
    qreal dpr() const { return m_dpr > 0 ? m_dpr : m_windowDpr; }
    void setDpr(qreal value);
    QString role() const { return m_role; }
    void setRole(const QString& value);
    QVariant extra() const { return m_extraRaw; }
    void setExtra(const QVariant& value);

    bool inMenu() const;

signals:
    void partChanged();
    void itemChanged();
    void lazyChanged();

    void hoveredChanged();
    void pressedChanged();
    void checkedChanged();
    void focusedChanged();
    void selectedChanged();
    void currentChanged();
    void activeChanged();
    void errorChanged();
    void isAllChanged();
    void highlightedChanged();
    void dangerChanged();
    void flatChanged();
    void iconOnlyChanged();
    void maximizedChanged();
    void mixedChanged();

    void hueIndexChanged();
    void countChanged();
    void currentIndexChanged();
    void hoveredIndexChanged();
    void pressedIndexChanged();
    void segmentsChanged();
    void kindChanged();
    void paintChanged();
    void sizeChanged();
    void orientationChanged();
    void positionChanged();
    void extentChanged();
    void cornerChanged();
    void fillChanged();
    void dprChanged();
    void roleChanged();
    void extraChanged();
    void inMenuChanged();

protected:
    void componentComplete() override;
    void geometryChange(const QRectF& now, const QRectF& before) override;
    void itemChange(ItemChange change, const ItemChangeData& value) override;

private:
    enum Flag : std::uint16_t {
        FlagLazy        = 1u << 0,
        FlagHovered     = 1u << 1,
        FlagPressed     = 1u << 2,
        FlagChecked     = 1u << 3,
        FlagFocused     = 1u << 4,
        FlagSelected    = 1u << 5,
        FlagCurrent     = 1u << 6,
        FlagActive      = 1u << 7,
        FlagError       = 1u << 8,
        FlagIsAll       = 1u << 9,
        FlagHighlighted = 1u << 10,
        FlagDanger      = 1u << 11,
        FlagFlat        = 1u << 12,
        FlagIconOnly    = 1u << 13,
        FlagMaximized   = 1u << 14,
        FlagMixed       = 1u << 15,
    };

    struct TargetBinding {
        std::uint8_t prop = 0;
        std::int16_t metaIndex = -1;
    };

    bool flag(Flag f) const { return (m_flags & f) != 0; }
    void setBoolProp(Flag f, std::uint8_t propId, bool value, void (StyleHook::*signal)());
    QVariant propValue(std::uint8_t propId) const;
    void pushProp(std::uint8_t propId);
    void applyExtraTo(QQuickItem* target, std::uint64_t previousOverrides);
    void rebuild();
    void refreshWindowDpr();

    QPointer<QQmlComponent> m_part;
    QPointer<QQuickItem> m_item;

    std::uint16_t m_flags = FlagActive;
    std::uint64_t m_targetMask = 0;
    std::uint64_t m_extraOverrideMask = 0;
    QVarLengthArray<TargetBinding, 12> m_targets;

    int m_hueIndex = -1;
    int m_count = 0;
    int m_currentIndex = -1;
    int m_hoveredIndex = -1;
    int m_pressedIndex = -1;
    int m_orientation = Qt::Horizontal;

    qreal m_size = 0;
    qreal m_position = 0;
    qreal m_extent = 0;
    qreal m_corner = -1;
    qreal m_dpr = 0;
    qreal m_windowDpr = 1;

    QString m_kind;
    QString m_paint {QStringLiteral("all")};
    QString m_role;
    QColor m_fill {Qt::transparent};
    QVariant m_segments {QVariantList {}};
    QVariant m_extraRaw;
    QVariantMap m_extraMap;
};

} // namespace ws
