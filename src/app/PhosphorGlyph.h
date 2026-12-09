#pragma once

#include <QColor>
#include <QImage>
#include <QQuickItem>
#include <QtQml/qqmlregistration.h>

namespace ws {

// An icon (Glyph.qml is this item, with the theme's colour): a Phosphor icon
// by name (iconName) or by its legacy Segoe Fluent / MDL2 code point (glyph),
// see phosphor::resolve, or one outlined here (kDrawnFamily).
//
// The glyph's outline is filled by QPainter into an Alpha8 mask exactly as
// many device pixels wide as it needs, the centre of the em square on a pixel
// centre or edge, the same across and down, shown texel for texel (nearest
// filtering), so a symmetric icon is symmetric in pixels. Masks are shared
// across instances and tinted into per-window shared QSGTextures, avoiding
// duplicate textures and retained QVectorPath caches.
class PhosphorGlyph : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    // A legacy Segoe code point, or the name of an icon outlined here ("copyPath").
    Q_PROPERTY(QString glyph READ glyph WRITE setGlyph NOTIFY iconChanged FINAL)
    // A Phosphor icon by name, e.g. "heart"; filled picks the Fill weight.
    // Prefer this for new icons: the name is stable, a Segoe code is not.
    Q_PROPERTY(QString iconName READ iconName WRITE setIconName NOTIFY iconChanged FINAL)
    Q_PROPERTY(bool filled READ filled WRITE setFilled NOTIFY iconChanged FINAL)
    // A window's caption button: Windows' own glyph, as its own windows have.
    Q_PROPERTY(bool caption READ caption WRITE setCaption NOTIFY iconChanged FINAL)
    // A second font glyph drawn over the first, as MDL2 fills pair with their
    // outlines: PinnedFill is only the head, the needle is in Pin. Only where
    // the system font draws (fontDrawn): a Phosphor icon is whole in one glyph.
    Q_PROPERTY(QString overlay READ overlay WRITE setOverlay NOTIFY iconChanged FINAL)
    // The icon's container: an even square (14, 16, 18, 20, 24), and the
    // item's implicit size. A Phosphor icon's em square is exactly this box.
    Q_PROPERTY(qreal size READ em WRITE setEm NOTIFY sizeChanged FINAL)
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY colorChanged FINAL)
    // A pressed key's icon, a little smaller (KeySurface's contentScale).
    Q_PROPERTY(qreal inkScale READ inkScale WRITE setInkScale NOTIFY inkScaleChanged FINAL)
    // Not drawn here: the system icon font's glyph (GlyphFont.qml).
    Q_PROPERTY(bool fontDrawn READ fontDrawn NOTIFY fontDrawnChanged FINAL)

public:
    explicit PhosphorGlyph(QQuickItem* parent = nullptr);

    // Not a font: `text` names an icon outlined here on Phosphor's grid
    // (copyPath), drawn the same way as a font's.
    static constexpr QLatin1StringView kDrawnFamily {"ws-drawn"};

    // Drop cached Alpha8 glyph masks (GUI thread only, e.g. on idle memory trim).
    static void clearMaskCache();

    QString glyph() const { return m_glyph; }
    void setGlyph(const QString& glyph);
    QString iconName() const { return m_iconName; }
    void setIconName(const QString& name);
    bool filled() const { return m_filled; }
    void setFilled(bool filled);
    bool caption() const { return m_caption; }
    void setCaption(bool caption);
    QString overlay() const { return m_overlay; }
    void setOverlay(const QString& overlay);
    qreal em() const { return m_em; }
    void setEm(qreal em);
    QColor color() const { return m_color; }
    void setColor(const QColor& color);
    qreal inkScale() const { return m_inkScale; }
    void setInkScale(qreal scale);
    bool fontDrawn() const { return m_fontDrawn; }

    // What is drawn here: the icon's character and its font (kDrawnFamily:
    // its name); empty where nothing is (no icon, or fontDrawn).
    QString text() const { return m_text; }
    QString family() const { return m_family; }

signals:
    void iconChanged();
    void sizeChanged();
    void colorChanged();
    void inkScaleChanged();
    void fontDrawnChanged();

protected:
    void componentComplete() override;
    void geometryChange(const QRectF& now, const QRectF& before) override;
    void itemChange(ItemChange change, const ItemChangeData& value) override;
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData*) override;

private:
    void resolve(); // which icon, by what: after glyph, iconName, filled or caption changed
    void layout();  // the GUI thread: the font & Alpha8 mask; updatePaintNode only tints/shares textures

    QString m_glyph;
    QString m_iconName;
    QString m_overlay;
    QString m_text;
    QString m_family;
    QColor m_color;
    qreal m_em = 16;
    qreal m_inkScale = 1;
    QImage m_mask; // Format_Alpha8, shared by all icons of the same shape/size/phase
    QPointF m_at;  // the image's top left in the item, logical pixels
    int m_em64 = 0;
    int m_left64 = 0;
    int m_top64 = 0;
    int m_pixels = 0; // the image's side
    bool m_filled = false;
    bool m_caption = false;
    bool m_fontDrawn = false;
    bool m_dirty = true;
};

} // namespace ws
