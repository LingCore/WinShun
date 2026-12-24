#include "PdfPageModel.h"

#include <QHash>
#include <QRectF>
#include <QVariant>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <span>
#include <utility>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

namespace {

constexpr qreal kPad = 16; // around the pages (logical), as a picture's in PreviewBody.qml
constexpr qreal kGap = 12; // between two of them
constexpr qreal kLargest = 2; // a page is made no wider than this many times its printed size
constexpr qreal kPicturePixels = 9'000'000; // of a whole page in one picture (36 MB); an A4 page at 300 dpi
constexpr qreal kPictureSide = 8192; // what every graphics card takes
constexpr int kDrawnSide = 200'000; // of a page a part is drawn of (extract/PdfPages.cpp)
// Drawn anew once the size has rested this long, the place this long.
constexpr auto kSizeRests = 90ms;
constexpr auto kPlaceRests = 60ms;

qreal onPixel(qreal v)
{
    return std::round(v);
}

} // namespace

PdfPageModel::PdfPageModel(std::shared_ptr<PdfPageRenderer> renderer, QObject* parent)
    : QAbstractListModel(parent)
    , m_renderer(std::move(renderer))
{
    m_settle.setSingleShot(true);
    connect(&m_settle, &QTimer::timeout, this, &PdfPageModel::settle);
}

void PdfPageModel::open(Document document)
{
    beginResetModel();
    m_rows.clear();
    m_document = std::move(document);
    m_document.page = std::clamp(m_document.page, 0, std::max(0, pageCount() - 1));
    m_openAt = m_document.page;
    m_openDown = m_document.down;
    m_first = 0;
    m_zoom = 1;
    m_at = {};
    m_untouched = true;
    m_settled = m_drawn = false;
    endResetModel();
    const int before = std::exchange(m_current, pageCount() > 0 ? m_document.page : -1);
    m_renderer->setCurrentPage(std::max(0, m_current));
    layOut();
    emit opened();
    if (before != m_current)
        emit currentPageChanged();
}

void PdfPageModel::close()
{
    if (pageCount() > 0)
        open({});
}

QSize PdfPageModel::pageSize(const extractproto::PageSize& size, qreal width, qreal dpr, qreal zoom)
{
    const qreal printed = size.width / 72.0 * 96 * dpr;
    const qreal wide = std::min(std::max(1.0, (width - 2 * kPad) * dpr), kLargest * printed);
    const int w = std::max(8, static_cast<int>(onPixel(wide * zoom)));
    return {w, std::max(8, static_cast<int>(std::min(1e8, onPixel(w * (static_cast<qreal>(size.height) / size.width)))))};
}

QSize PdfPageModel::pictureSize(QSize shown)
{
    const qreal w = shown.width();
    const qreal h = shown.height();
    const qreal scale = std::min({1.0, std::sqrt(kPicturePixels / (w * h)), kPictureSide / std::max(w, h)});
    if (scale >= 1)
        return shown;
    return {std::max(1, static_cast<int>(w * scale)), std::max(1, static_cast<int>(h * scale))};
}

qreal PdfPageModel::heightFor(qreal width, qreal dpr, qreal most) const
{
    const std::vector<extractproto::PageSize>& sizes = m_document.sizes;
    qreal height = 2 * kPad;
    for (std::size_t i = 0; i < sizes.size() && height < most; ++i)
        height += pageSize(sizes[i], width, dpr).height() / dpr + (i > 0 ? kGap : 0);
    return std::min(height, most);
}

void PdfPageModel::layOut()
{
    const auto count = static_cast<std::size_t>(pageCount());
    m_sizes.resize(count);
    m_tops.resize(count);
    const qreal pad = onPixel(kPad * m_dpr);
    const qreal gap = onPixel(kGap * m_dpr);
    qreal y = pad;
    int widest = 0;
    for (std::size_t i = 0; i < count; ++i) {
        m_sizes[i] = pageSize(m_document.sizes[i], m_view.width() / m_dpr, m_dpr, m_zoom);
        m_tops[i] = y;
        y += m_sizes[i].height() + gap;
        widest = std::max(widest, m_sizes[i].width());
    }
    m_height = count > 0 ? y - gap + pad : 0;
    m_width = count > 0 ? std::max<qreal>(m_view.width(), widest + 2 * pad) : 0;
}

int PdfPageModel::pageAt(qreal y) const
{
    const auto after = std::ranges::upper_bound(m_tops, y);
    return std::max(0, static_cast<int>(after - m_tops.begin()) - 1);
}

qreal PdfPageModel::left(int page) const
{
    return onPixel((m_width - m_sizes[static_cast<std::size_t>(page)].width()) / 2);
}

QRect PdfPageModel::pageRect(int page) const
{
    return {QPoint(static_cast<int>(left(page)), static_cast<int>(m_tops[static_cast<std::size_t>(page)])),
        m_sizes[static_cast<std::size_t>(page)]};
}

PdfPageModel::Place PdfPageModel::placeAt(qreal y) const
{
    Place place;
    place.page = pageAt(y);
    const auto i = static_cast<std::size_t>(place.page);
    const qreal height = m_sizes[i].height();
    const qreal within = y - m_tops[i];
    place.down = std::clamp(within / height, 0.0, 1.0);
    place.beyond = within - std::clamp(within, 0.0, height);
    return place;
}

qreal PdfPageModel::positionOf(const Place& place) const
{
    const auto i = static_cast<std::size_t>(place.page);
    return m_tops[i] + place.down * m_sizes[i].height() + place.beyond;
}

QPointF PdfPageModel::clamped(QPointF at) const
{
    return {onPixel(std::clamp(at.x(), 0.0, std::max(0.0, m_width - m_view.width()))),
        onPixel(std::clamp(at.y(), 0.0, std::max(0.0, m_height - m_view.height())))};
}

QPointF PdfPageModel::opening() const
{
    if (m_openAt == 0 && m_openDown <= 0)
        return {0, 0};
    // A word found: a third of the view above it, so that what leads to it is in sight.
    const auto i = static_cast<std::size_t>(m_openAt);
    return clamped({0, m_tops[i] + m_openDown * m_sizes[i].height() - m_view.height() / 3.0});
}

QPointF PdfPageModel::setView(qreal width, qreal height, qreal dpr)
{
    const QSize view(static_cast<int>(std::floor(width * dpr + 0.01)), static_cast<int>(std::floor(height * dpr + 0.01)));
    if (pageCount() == 0 || view.isEmpty() || dpr <= 0) {
        if (dpr > 0) {
            m_dpr = dpr;
            m_view = view;
        }
        return {};
    }
    if (view == m_view && dpr == m_dpr && !m_rows.isEmpty())
        return m_at / m_dpr;
    const bool laid = !m_rows.isEmpty();
    // What is at the top of the view stays there; sideways, its middle.
    const Place top = placeAt(m_at.y());
    const qreal middle = m_width > 0 ? (m_at.x() + m_view.width() / 2.0) / m_width : 0.5;
    const qreal scale = dpr / m_dpr;
    m_dpr = dpr;
    m_view = view;
    layOut();
    m_at = m_untouched ? opening() : clamped({middle * m_width - m_view.width() / 2.0,
        positionOf({top.page, top.down, top.beyond * scale})});
    m_settled = false;
    m_settle.start(m_drawn ? kSizeRests : 0ms); // just opened: as soon as the window has its size
    emit laidOut();
    moved();
    if (laid)
        emit dataChanged(index(0), index(rowCount() - 1), {XRole, YRole, WidthRole, HeightRole});
    return m_at / m_dpr;
}

QPointF PdfPageModel::zoomTo(qreal zoom, qreal x, qreal y)
{
    zoom = std::clamp(zoom, kLeastZoom, kMostZoom);
    if (m_rows.isEmpty() || std::abs(zoom - m_zoom) < 0.0001)
        return m_at / m_dpr;
    const QPointF pointer(x * m_dpr, y * m_dpr);
    const Place down = placeAt(m_at.y() + pointer.y());
    const auto i = static_cast<std::size_t>(down.page);
    const qreal across = (m_at.x() + pointer.x() - left(down.page)) / m_sizes[i].width();
    m_zoom = zoom;
    m_untouched = false;
    layOut();
    m_at = clamped({left(down.page) + across * m_sizes[i].width() - pointer.x(), positionOf(down) - pointer.y()});
    m_settled = false;
    m_settle.start(kSizeRests);
    emit laidOut();
    moved();
    emit dataChanged(index(0), index(rowCount() - 1), {XRole, YRole, WidthRole, HeightRole});
    return m_at / m_dpr;
}

void PdfPageModel::moveTo(qreal contentX, qreal contentY)
{
    const QPointF at(contentX * m_dpr, contentY * m_dpr);
    if (m_rows.isEmpty() || at == m_at)
        return;
    if ((at - m_at).manhattanLength() > 0.75)
        m_untouched = false;
    m_at = at;
    moved();
}

QPointF PdfPageModel::jumpToPage(int page)
{
    if (pageCount() == 0 || m_tops.empty())
        return {};
    const int target = std::clamp(page - 1, 0, pageCount() - 1);
    const qreal pad = onPixel(kPad * m_dpr);
    qreal y = 0.0;
    if (target > 0) {
        // Align tall pages to the top padding; center short pages (e.g.
        // landscape slides) when top alignment would leave the viewport
        // midpoint on the next page and steal the current-page highlight.
        const qreal top = m_tops[static_cast<std::size_t>(target)];
        const qreal h = m_sizes[static_cast<std::size_t>(target)].height();
        y = h + pad < m_view.height() / 2.0 ? top + h / 2.0 - m_view.height() / 2.0 : top - pad;
    }
    m_untouched = false;
    return clamped({m_at.x(), y}) / m_dpr;
}

QSizeF PdfPageModel::thumbnailSize(int page, qreal maxWidth, qreal maxHeight, qreal dpr) const
{
    if (page < 0 || page >= pageCount() || maxWidth <= 0 || maxHeight <= 0 || dpr <= 0)
        return {};
    const extractproto::PageSize& size = m_document.sizes[static_cast<std::size_t>(page)];
    const qreal aspect = size.width > 0 && size.height > 0 ? static_cast<qreal>(size.width) / size.height : 595.0 / 842.0;
    const qreal maxPxW = std::max(1.0, std::floor(maxWidth * dpr));
    const qreal maxPxH = std::max(1.0, std::floor(maxHeight * dpr));
    qreal w = maxPxW;
    qreal h = std::round(w / aspect);
    if (h > maxPxH) {
        h = maxPxH;
        w = std::round(h * aspect);
    }
    return {std::max(1.0, w) / dpr, std::max(1.0, h) / dpr};
}

QString PdfPageModel::thumbnailSource(int page, qreal width, qreal height, qreal dpr) const
{
    if (page < 0 || page >= pageCount() || width <= 0 || height <= 0 || dpr <= 0 || m_document.scheme.isEmpty())
        return {};
    PdfPageRenderer::Part part;
    part.page = static_cast<std::uint32_t>(page);
    part.width = part.partWidth = static_cast<std::uint32_t>(std::max(1, static_cast<int>(std::round(width * dpr))));
    part.height = part.partHeight = static_cast<std::uint32_t>(std::max(1, static_cast<int>(std::round(height * dpr))));
    return u"image://%1/%2"_s.arg(m_document.scheme, PdfPageRenderer::name(m_document.serial, part, true));
}

void PdfPageModel::found(quint64 serial, int page, qreal down)
{
    if (serial != m_document.serial || !m_untouched || page < 0 || page >= pageCount())
        return;
    m_openAt = page;
    m_openDown = down;
    if (!m_rows.isEmpty())
        emit placeWanted(opening() / m_dpr);
}

void PdfPageModel::moved()
{
    updateRows();
    const qreal end = m_height - m_view.height();
    const int current = m_at.y() <= 1 ? 0
        : end > 0 && m_at.y() >= end - 1 ? pageCount() - 1
        : pageAt(m_at.y() + m_view.height() / 2.0);
    if (current != m_current) {
        m_current = current;
        m_renderer->setCurrentPage(current);
        emit currentPageChanged();
    }
    // A part drawn is of what was in sight: another once the view rests.
    const auto shown = std::span(m_sizes).subspan(static_cast<std::size_t>(m_first), static_cast<std::size_t>(m_rows.size()));
    if (m_settled && std::ranges::any_of(shown, [](QSize size) { return pictureSize(size) != size; }))
        m_settle.start(kPlaceRests);
}

// The pages within three quarters of a view of what is in sight are there
// (and drawn) before they are scrolled to.
void PdfPageModel::updateRows()
{
    const qreal around = m_view.height() * 0.75;
    int first = pageAt(m_at.y() - around);
    int last = pageAt(m_at.y() + m_view.height() + around) + 1;
    const auto source = [this](int page) {
        Row row;
        // Until the size rests: the one drawn before the window was there, else blank paper.
        row.source = m_settled ? sourceFor(page) : page == m_document.page ? m_document.firstSource : QString();
        return row;
    };
    const int hadFirst = m_first;
    const int hadLast = m_first + static_cast<int>(m_rows.size());
    if (first >= hadLast || last <= hadFirst) { // none of them stays
        if (!m_rows.isEmpty()) {
            beginRemoveRows({}, 0, rowCount() - 1);
            m_rows.clear();
            endRemoveRows();
        }
        beginInsertRows({}, 0, last - first - 1);
        m_first = first;
        for (int page = first; page < last; ++page)
            m_rows.append(source(page));
        endInsertRows();
        return;
    }
    if (last < hadLast) {
        beginRemoveRows({}, last - m_first, rowCount() - 1);
        m_rows.resize(last - m_first);
        endRemoveRows();
    }
    if (first > hadFirst) {
        beginRemoveRows({}, 0, first - hadFirst - 1);
        m_rows.remove(0, first - hadFirst);
        m_first = first;
        endRemoveRows();
    }
    if (first < hadFirst) {
        beginInsertRows({}, 0, hadFirst - first - 1);
        m_first = first;
        for (int page = hadFirst - 1; page >= first; --page)
            m_rows.prepend(source(page));
        endInsertRows();
    }
    if (last > hadLast) {
        beginInsertRows({}, rowCount(), rowCount() + last - hadLast - 1);
        for (int page = hadLast; page < last; ++page)
            m_rows.append(source(page));
        endInsertRows();
    }
}

QString PdfPageModel::sourceFor(int page) const
{
    const QSize size = pictureSize(m_sizes[static_cast<std::size_t>(page)]);
    if (page == m_document.page && size == m_document.firstSize && !m_document.firstSource.isEmpty())
        return m_document.firstSource;
    PdfPageRenderer::Part part;
    part.page = static_cast<std::uint32_t>(page);
    part.width = part.partWidth = static_cast<std::uint32_t>(size.width());
    part.height = part.partHeight = static_cast<std::uint32_t>(size.height());
    return u"image://%1/%2"_s.arg(m_document.scheme, PdfPageRenderer::name(m_document.serial, part));
}

bool PdfPageModel::updatePart(int page, Row& row) const
{
    const QRect whole = pageRect(page);
    const QRect view(QPoint(static_cast<int>(m_at.x()), static_cast<int>(m_at.y())), m_view);
    const QRect seen = view.intersected(whole).translated(-whole.topLeft());
    if (seen.isEmpty() || pictureSize(whole.size()) == whole.size() || std::max(whole.width(), whole.height()) > kDrawnSide) {
        // Out of sight, or sharp without it. One out of sight is not kept: it is as large as the view.
        if (row.partSource.isEmpty())
            return false;
        row.partSource.clear();
        row.part = {};
        return true;
    }
    if (!row.partSource.isEmpty() && row.partOf == whole.size() && row.part.contains(seen))
        return false;
    // A little more than is in sight, for the next small move.
    const int more = std::max(m_view.width(), m_view.height()) / 8;
    row.part = seen.adjusted(-more, -more, more, more).intersected(QRect(QPoint(0, 0), whole.size()));
    row.partOf = whole.size();
    PdfPageRenderer::Part part;
    part.page = static_cast<std::uint32_t>(page);
    part.width = static_cast<std::uint32_t>(whole.width());
    part.height = static_cast<std::uint32_t>(whole.height());
    part.left = static_cast<std::uint32_t>(row.part.left());
    part.top = static_cast<std::uint32_t>(row.part.top());
    part.partWidth = static_cast<std::uint32_t>(row.part.width());
    part.partHeight = static_cast<std::uint32_t>(row.part.height());
    row.partSource = u"image://%1/%2"_s.arg(m_document.scheme, PdfPageRenderer::name(m_document.serial, part));
    return true;
}

void PdfPageModel::settle()
{
    m_settled = m_drawn = true;
    for (int i = 0; i < rowCount(); ++i) {
        Row& row = m_rows[i];
        QList<int> changed;
        if (const QString source = sourceFor(m_first + i); source != row.source) {
            row.source = source;
            changed << SourceRole;
        }
        if (updatePart(m_first + i, row))
            changed << PartSourceRole << PartRole;
        if (!changed.isEmpty())
            emit dataChanged(index(i), index(i), changed);
    }
}

QVariant PdfPageModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size())
        return {};
    const int page = m_first + index.row();
    const auto i = static_cast<std::size_t>(page);
    const Row& row = m_rows[index.row()];
    switch (role) {
    case PageRole: return page + 1;
    case XRole: return left(page) / m_dpr;
    case YRole: return m_tops[i] / m_dpr;
    case WidthRole: return m_sizes[i].width() / m_dpr;
    case HeightRole: return m_sizes[i].height() / m_dpr;
    case SourceRole: return row.source;
    case PartSourceRole: return row.partSource;
    case PartRole:
        if (row.part.isEmpty())
            return QRectF();
        return QRectF(static_cast<qreal>(row.part.x()) / row.partOf.width(), static_cast<qreal>(row.part.y()) / row.partOf.height(),
            static_cast<qreal>(row.part.width()) / row.partOf.width(), static_cast<qreal>(row.part.height()) / row.partOf.height());
    default: return {};
    }
}

QHash<int, QByteArray> PdfPageModel::roleNames() const
{
    return {{PageRole, "page"}, {XRole, "pageX"}, {YRole, "pageY"}, {WidthRole, "pageWidth"}, {HeightRole, "pageHeight"},
        {SourceRole, "source"}, {PartSourceRole, "partSource"}, {PartRole, "part"}};
}

} // namespace ws

#include "moc_PdfPageModel.cpp"
