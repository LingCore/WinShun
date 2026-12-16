#include "PhosphorGlyph.h"

#include "Phosphor.h"

#include <QFont>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QQuickWindow>
#include <QRawFont>
#include <QSGImageNode>
#include <QSGTexture>

#include <cmath>
#include <memory>
#include <mutex>
#include <optional>

namespace ws {

namespace {

// The outlines at a large size, unhinted, scaled down: the shape as designed.
constexpr int kOutlineSize = 1024;
// Around the em square (some icons reach its edge): the anti-aliased fringe.
constexpr int kSpare = 1;

const QRawFont& outlines(const QString& family)
{
    static QHash<QString, QRawFont> fonts; // the GUI thread only
    auto found = fonts.find(family);
    if (found == fonts.end()) {
        QFont font(family);
        font.setPixelSize(kOutlineSize);
        font.setHintingPreference(QFont::PreferNoHinting);
        font.setStyleStrategy(QFont::NoFontMerging);
        found = fonts.insert(family, QRawFont::fromFont(font));
    }
    return *found;
}

// An icon of our own (family kDrawnFamily, its name for text), outlined on
// Phosphor Regular's grid: 256 units, strokes 16 wide with round ends and
// corners, the top left at 0. Empty: no such icon.
// "copyPath": a box holding "\\..", resources/icons/copy-path.svg.
QPainterPath drawnOutline(const QString& name)
{
    if (name != u"copyPath")
        return {};
    QPainterPath lines;
    lines.addRoundedRect(QRectF(32, 48, 192, 160), 8, 8);
    lines.moveTo(72, 96);
    lines.lineTo(96, 160);
    lines.moveTo(112, 96);
    lines.lineTo(136, 160);
    QPainterPathStroker pen;
    pen.setWidth(16);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    QPainterPath outline = pen.createStroke(lines);
    outline.addEllipse(QPointF(168, 160), 8, 8);
    outline.addEllipse(QPointF(200, 160), 8, 8);
    return outline;
}

constexpr qreal kDrawnGrid = 256;

// Compact Alpha8 mask cache (GUI thread only): an 18x18 icon mask is ~360 B,
// so 512 entries stay well under 250 KB while discarding temporary QPainterPath
// and QVectorPath tessellation buffers immediately after rasterizing.
struct MaskKey {
    QString family;
    QString text;
    int em = 0;   // device pixels, in 64ths
    int left = 0; // the em's place in the image, in 64ths of a device pixel
    int top = 0;
    int pixels = 0;
    bool operator==(const MaskKey&) const = default;
};

size_t qHash(const MaskKey& key, size_t seed = 0)
{
    return qHashMulti(seed, key.family, key.text, key.em, key.left, key.top, key.pixels);
}

constexpr qsizetype kMasksKept = 512;

QHash<MaskKey, QImage>& maskCache()
{
    static QHash<MaskKey, QImage> cache; // GUI thread only
    return cache;
}

// Per-window shared QSGTexture cache keyed by shape + premultiplied color.
// Entries store std::weak_ptr<QSGTexture>; live SharedGlyphNodes hold
// std::shared_ptr<QSGTexture>, so identical icons share one GPU/atlas texture
// and unused textures are automatically freed on the render thread the moment
// their last QSGNode is destroyed (e.g. when a settings page unloads).
struct TextureKey {
    QString family;
    QString text;
    int em = 0;
    int left = 0;
    int top = 0;
    int pixels = 0;
    QRgb rgba = 0;
    bool operator==(const TextureKey&) const = default;
};

size_t qHash(const TextureKey& key, size_t seed = 0)
{
    return qHashMulti(seed, key.family, key.text, key.em, key.left, key.top, key.pixels, key.rgba);
}

struct WindowTextureCache {
    std::mutex mutex;
    QHash<TextureKey, std::weak_ptr<QSGTexture>> entries;

    void pruneExpiredLocked()
    {
        for (auto it = entries.begin(); it != entries.end();) {
            if (it->expired())
                it = entries.erase(it);
            else
                ++it;
        }
    }
};

std::mutex g_windowCacheMutex;
QHash<QQuickWindow*, std::shared_ptr<WindowTextureCache>> g_windowCaches;

std::shared_ptr<WindowTextureCache> textureCacheFor(QQuickWindow* window)
{
    std::lock_guard lock(g_windowCacheMutex);
    auto it = g_windowCaches.find(window);
    if (it != g_windowCaches.end())
        return *it;

    auto cache = std::make_shared<WindowTextureCache>();
    g_windowCaches.insert(window, cache);

    // Clear weak entries when the scene graph resets or the window dies.
    QObject::connect(window, &QQuickWindow::sceneGraphInvalidated, window, [cache]() {
        std::lock_guard cacheLock(cache->mutex);
        cache->entries.clear();
    }, Qt::DirectConnection);
    QObject::connect(window, &QObject::destroyed, [window]() {
        std::lock_guard mapLock(g_windowCacheMutex);
        g_windowCaches.remove(window);
    });
    return cache;
}

QImage tintMask(const QImage& mask, const QColor& color)
{
    const int w = mask.width();
    const int h = mask.height();
    QImage out(w, h, QImage::Format_ARGB32_Premultiplied);
    const QRgb rgba = color.rgba();
    const unsigned a0 = qAlpha(rgba);
    if (a0 == 0) {
        out.fill(0);
        return out;
    }
    const unsigned r0 = qRed(rgba);
    const unsigned g0 = qGreen(rgba);
    const unsigned b0 = qBlue(rgba);
    const auto mul255 = [](unsigned x, unsigned y) -> unsigned {
        const unsigned t = x * y + 128u;
        return (t + (t >> 8)) >> 8;
    };
    for (int y = 0; y < h; ++y) {
        const uchar* src = mask.constScanLine(y);
        auto* dst = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const unsigned cov = src[x];
            if (cov == 0) {
                dst[x] = 0;
            } else {
                const unsigned a = (a0 == 255u) ? cov : mul255(a0, cov);
                dst[x] = qRgba(mul255(r0, a), mul255(g0, a), mul255(b0, a), a);
            }
        }
    }
    return out;
}

class SharedGlyphNode final : public QSGNode {
public:
    SharedGlyphNode(QSGImageNode* image, std::shared_ptr<QSGTexture> texture)
        : m_image(image)
        , m_texture(std::move(texture))
    {
        m_image->setTexture(m_texture.get());
        m_image->setOwnsTexture(false);
        m_image->setFiltering(QSGTexture::Nearest);
        appendChildNode(m_image);
    }

    ~SharedGlyphNode() override
    {
        // Destroy the child QSGImageNode before dropping the shared QSGTexture.
        removeAllChildNodes();
        delete m_image;
    }

    void setTexture(std::shared_ptr<QSGTexture> texture)
    {
        if (m_texture == texture)
            return;
        m_image->setTexture(texture.get());
        m_texture = std::move(texture);
    }

    void setRect(const QRectF& rect) { m_image->setRect(rect); }

private:
    QSGImageNode* m_image = nullptr;
    std::shared_ptr<QSGTexture> m_texture;
};

} // namespace

void PhosphorGlyph::clearMaskCache()
{
    maskCache().clear();
}

PhosphorGlyph::PhosphorGlyph(QQuickItem* parent)
    : QQuickItem(parent)
{
    setFlag(ItemHasContents);
    setImplicitSize(m_em, m_em);
}

void PhosphorGlyph::setGlyph(const QString& glyph)
{
    if (m_glyph == glyph)
        return;
    m_glyph = glyph;
    resolve();
    emit iconChanged();
}

void PhosphorGlyph::setIconName(const QString& name)
{
    if (m_iconName == name)
        return;
    m_iconName = name;
    resolve();
    emit iconChanged();
}

void PhosphorGlyph::setFilled(bool filled)
{
    if (m_filled == filled)
        return;
    m_filled = filled;
    resolve();
    emit iconChanged();
}

void PhosphorGlyph::setCaption(bool caption)
{
    if (m_caption == caption)
        return;
    m_caption = caption;
    resolve();
    emit iconChanged();
}

void PhosphorGlyph::setOverlay(const QString& overlay)
{
    if (m_overlay == overlay)
        return;
    m_overlay = overlay;
    emit iconChanged();
}

void PhosphorGlyph::setEm(qreal em)
{
    if (m_em == em)
        return;
    m_em = em;
    setImplicitSize(em, em);
    layout();
    emit sizeChanged();
}

void PhosphorGlyph::setColor(const QColor& color)
{
    if (m_color == color)
        return;
    m_color = color;
    m_dirty = true;
    update();
    emit colorChanged();
}

void PhosphorGlyph::setInkScale(qreal scale)
{
    if (m_inkScale == scale)
        return;
    m_inkScale = scale;
    layout();
    emit inkScaleChanged();
}

// Which icon, and what draws it:
//   one outlined here ("copyPath")               this item, kDrawnFamily
//   a Phosphor name, or a Segoe code with one    this item, the Phosphor font
//   a caption button, a Segoe code without one   the system icon font (fontDrawn)
//   a Phosphor name that is not one              nothing: a "ph:..." spec must
//     never reach the system font, as Phosphor and Segoe share the PUA
void PhosphorGlyph::resolve()
{
    if (!isComponentComplete())
        return; // once, when all of them are set
    QString text;
    QString family;
    if (m_glyph == u"copyPath") {
        text = m_glyph;
        family = kDrawnFamily;
    } else if (!m_caption && !(m_glyph.isEmpty() && m_iconName.isEmpty())) {
        const QString spec = m_iconName.isEmpty() ? m_glyph
                                                  : (m_filled ? QStringLiteral("ph-fill:") : QStringLiteral("ph:")) + m_iconName;
        if (const std::optional<phosphor::Icon> icon = phosphor::resolve(spec)) {
            text = icon->text;
            family = icon->family;
        }
    }
    const bool fontDrawn = text.isEmpty() && m_iconName.isEmpty() && !m_glyph.isEmpty();
    if (text != m_text || family != m_family) {
        m_text = text;
        m_family = family;
        layout();
    }
    if (fontDrawn != m_fontDrawn) {
        m_fontDrawn = fontDrawn;
        emit fontDrawnChanged();
    }
}

void PhosphorGlyph::componentComplete()
{
    QQuickItem::componentComplete();
    resolve();
    layout();
}

void PhosphorGlyph::geometryChange(const QRectF& now, const QRectF& before)
{
    QQuickItem::geometryChange(now, before);
    if (now.size() != before.size())
        layout(); // the em is centred on the item
}

void PhosphorGlyph::itemChange(ItemChange change, const ItemChangeData& value)
{
    QQuickItem::itemChange(change, value);
    if (change == ItemDevicePixelRatioHasChanged || (change == ItemSceneChange && value.window))
        layout(); // another screen: other whole pixels
}

void PhosphorGlyph::layout()
{
    if (!isComponentComplete())
        return;
    m_dirty = true;
    update();
    if (m_text.isEmpty() || m_em <= 0 || !window()) {
        m_mask = {};
        m_pixels = 0;
        return;
    }
    const qreal dpr = window()->effectiveDevicePixelRatio();
    const qreal full = m_em * dpr; // device pixels; often not whole (18 at 125 %: 22.5)
    // Pressed (inkScale): whole device pixels smaller, so each step of the
    // press is a size of its own, drawn as crisply as the full one.
    const qreal em = m_inkScale == 1 ? full : std::max<qreal>(1, std::round(full * m_inkScale));
    // The icons are symmetric about the em's centre, so that goes on a pixel
    // centre or a pixel edge, the same one across and down: then an x, a plus
    // or a chevron comes out mirror- and diagonal-symmetric in pixels too.
    // Which of the two: the one that keeps a stroke through the centre (em/16
    // wide) crisp, a pixel centre for an odd width, an edge for an even one.
    // The full size's, also while pressed: the centre stays where it was.
    const qreal phase = qRound(full / 16) % 2 ? 0.5 : 0.0;
    const auto middle = [&](qreal box) { return std::round(box * dpr / 2 - phase) + phase; };
    const QPointF top = QPointF(middle(width()), middle(height())) - QPointF(em, em) / 2;
    const QPointF origin(std::floor(top.x() + 1e-6) - kSpare, std::floor(top.y() + 1e-6) - kSpare);
    m_pixels = int(std::ceil(top.x() + em - 1e-6)) + kSpare - int(origin.x()); // the same down: one phase
    // Nudged off the exact half pixel, where a box on one would make the
    // nearest sample a tie that can take a column twice (as ResultRow's icons).
    m_at = origin / dpr + QPointF(1.0 / 64, 1.0 / 64);
    m_em64 = qRound(em * 64);
    m_left64 = qRound((top.x() - origin.x()) * 64);
    m_top64 = qRound((top.y() - origin.y()) * 64);

    if (m_pixels <= 0) {
        m_mask = {};
        return;
    }

    auto& cache = maskCache();
    const MaskKey key {m_family, m_text, m_em64, m_left64, m_top64, m_pixels};
    if (const auto known = cache.constFind(key); known != cache.cend()) {
        m_mask = *known;
        return;
    }

    QPainterPath path; // the grid's top left at 0
    qreal scale = 0;
    qreal baseline = 0;
    if (m_family == kDrawnFamily) {
        path = drawnOutline(m_text);
        scale = em / kDrawnGrid;
    } else if (const QRawFont& font = outlines(m_family); font.isValid()) {
        for (const quint32 index : font.glyphIndexesForString(m_text))
            path.addPath(font.pathForGlyph(index)); // the baseline at 0
        scale = em / font.pixelSize();
        baseline = font.ascent() * scale;
    }
    if (path.isEmpty()) {
        m_mask = {};
        m_pixels = 0;
        return;
    }
    QTransform place;
    place.translate(top.x() - origin.x(), top.y() - origin.y() + baseline);
    place.scale(scale, scale);
    QPainterPath placed = place.map(path);
    placed.setFillRule(Qt::WindingFill);

    QImage mask(m_pixels, m_pixels, QImage::Format_Alpha8);
    mask.fill(0);
    QPainter painter(&mask);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillPath(placed, Qt::white);
    painter.end();

    if (cache.size() >= kMasksKept)
        cache.clear();
    cache.insert(key, mask);
    m_mask = mask;
}

QSGNode* PhosphorGlyph::updatePaintNode(QSGNode* old, UpdatePaintNodeData*)
{
    if (m_pixels <= 0 || m_mask.isNull() || !window()) {
        delete old;
        return nullptr;
    }
    auto* node = static_cast<SharedGlyphNode*>(old);
    if (!node || m_dirty) {
        const std::shared_ptr<WindowTextureCache> cache = textureCacheFor(window());
        const TextureKey key {m_family, m_text, m_em64, m_left64, m_top64, m_pixels, m_color.rgba()};
        std::shared_ptr<QSGTexture> texture;
        {
            std::lock_guard lock(cache->mutex);
            if (const auto it = cache->entries.constFind(key); it != cache->entries.cend())
                texture = it->lock();
        }
        if (!texture) {
            const QImage tinted = tintMask(m_mask, m_color);
            QSGTexture* raw = window()->createTextureFromImage(
                tinted, QQuickWindow::CreateTextureOptions(QQuickWindow::TextureHasAlphaChannel) | QQuickWindow::TextureCanUseAtlas);
            if (!raw) {
                delete node;
                return nullptr;
            }
            texture = std::shared_ptr<QSGTexture>(raw);
            std::lock_guard lock(cache->mutex);
            if (cache->entries.size() > 512)
                cache->pruneExpiredLocked();
            cache->entries.insert(key, texture);
        }
        if (!node)
            node = new SharedGlyphNode(window()->createImageNode(), std::move(texture));
        else
            node->setTexture(std::move(texture));
        m_dirty = false;
    }
    const qreal side = m_pixels / window()->effectiveDevicePixelRatio();
    node->setRect(QRectF(m_at, QSizeF(side, side)));
    return node;
}

} // namespace ws

#include "moc_PhosphorGlyph.cpp"
