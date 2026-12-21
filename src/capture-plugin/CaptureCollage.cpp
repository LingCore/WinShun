#include "CaptureCollage.h"

#include <QCoreApplication>
#include <QFileInfo>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace ws::captureplugin {

namespace {

// The list's small picture of each, physical px: its top left kept, the rest
// cut off when its shape is not the list's (a long screenshot shows its top).
constexpr QSize kThumbnail(160, 112);
// The preview's longest side, physical px: enough for the window at 175 %.
constexpr int kPreviewSide = 1800;

QImage thumbnailOf(const QImage& picture)
{
    if (picture.isNull())
        return {};
    // Cut to the list's shape before scaling: a very long or thin picture scaled
    // whole to fill it would be many times larger than the picture.
    const QSize part = kThumbnail.scaled(picture.size(), Qt::KeepAspectRatio).expandedTo({1, 1});
    return picture.copy(QRect(QPoint(), part)).scaled(kThumbnail, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

} // namespace

CaptureCollage::CaptureCollage(QObject* parent)
    : QAbstractListModel(parent)
{
    m_renderLater.setSingleShot(true);
    m_renderLater.setInterval(0); // one preview for a run of changes
    connect(&m_renderLater, &QTimer::timeout, this, &CaptureCollage::render);
}

QVariantList CaptureCollage::backgrounds()
{
    using capture::collage::Background;
    QVariantList list;
    for (const Background background : {Background::White, Background::Grey, Background::Black, Background::Clear}) {
        const QColor fill = capture::collage::color(background);
        // None shows a light check board in either theme (Theme.checker): a dark tick.
        const bool dark = fill.alpha() > 0 && fill.lightnessF() < 0.5;
        list.append(QVariantMap {{u"value"_s, int(background)}, {u"fill"_s, fill},
            {u"mark"_s, dark ? QColor(Qt::white) : QColor(0x1f, 0x1f, 0x1f)}});
    }
    return list;
}

int CaptureCollage::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : count();
}

QVariant CaptureCollage::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() >= count())
        return {};
    const Picture& picture = m_pictures[std::size_t(index.row())];
    switch (role) {
    case ThumbnailRole: return picture.thumbnail;
    case SizeRole: return tr("%1 × %2").arg(picture.image.width()).arg(picture.image.height());
    default: return {};
    }
}

QHash<int, QByteArray> CaptureCollage::roleNames() const
{
    return {{ThumbnailRole, "thumbnail"}, {SizeRole, "pixels"}};
}

void CaptureCollage::setDirection(int direction)
{
    const auto value = direction == Across ? capture::collage::Direction::Across : capture::collage::Direction::Down;
    if (std::exchange(m_layout.direction, value) != value)
        edited();
}

void CaptureCollage::setAlign(int align)
{
    const auto value = capture::collage::Align(std::clamp(align, int(Start), int(End)));
    if (std::exchange(m_layout.align, value) != value)
        edited();
}

void CaptureCollage::setGap(int gap)
{
    gap = std::clamp(gap, 0, maxSpace());
    if (std::exchange(m_layout.gap, gap) != gap)
        edited();
}

void CaptureCollage::setMargin(int margin)
{
    margin = std::clamp(margin, 0, maxSpace());
    if (std::exchange(m_layout.margin, margin) != margin)
        edited();
}

void CaptureCollage::setBackground(int background)
{
    const auto value = capture::collage::Background(std::clamp(background, int(White), int(Clear)));
    if (std::exchange(m_layout.background, value) != value)
        edited();
}

void CaptureCollage::setLayout(const capture::collage::Layout& layout)
{
    capture::collage::Layout kept = layout;
    kept.gap = std::clamp(kept.gap, 0, maxSpace());
    kept.margin = std::clamp(kept.margin, 0, maxSpace());
    if (std::exchange(m_layout, kept) == kept)
        return;
    emit optionsChanged();
    changed();
}

void CaptureCollage::edited()
{
    emit optionsChanged();
    emit optionsEdited();
    changed();
}

QString CaptureCollage::sizeText() const
{
    return m_size.isEmpty() ? QString() : tr("%1 × %2").arg(m_size.width()).arg(m_size.height());
}

void CaptureCollage::add(const QImage& picture)
{
    if (picture.isNull())
        return;
    beginInsertRows({}, count(), count());
    m_pictures.push_back({picture, thumbnailOf(picture)});
    endInsertRows();
    emit countChanged();
    changed();
}

void CaptureCollage::move(int from, int to)
{
    if (from < 0 || from >= count() || to < 0 || to >= count() || from == to)
        return;
    // A model's move names the place before which it goes: past itself when going down.
    if (!beginMoveRows({}, from, from, {}, to > from ? to + 1 : to))
        return;
    Picture moved = std::move(m_pictures[std::size_t(from)]);
    m_pictures.erase(m_pictures.begin() + from);
    m_pictures.insert(m_pictures.begin() + to, std::move(moved));
    endMoveRows();
    changed();
}

void CaptureCollage::remove(int index)
{
    if (index < 0 || index >= count())
        return;
    beginRemoveRows({}, index, index);
    m_pictures.erase(m_pictures.begin() + index);
    endRemoveRows();
    emit countChanged();
    changed();
}

void CaptureCollage::clear()
{
    if (m_pictures.empty())
        return;
    beginResetModel();
    m_pictures.clear();
    m_pictures.shrink_to_fit(); // the pictures can be long screenshots
    endResetModel();
    emit countChanged();
    changed();
}

void CaptureCollage::drop(const QList<QUrl>& urls)
{
    QStringList files;
    for (const QUrl& url : urls) {
        if (url.isLocalFile())
            files.append(url.toLocalFile());
    }
    if (files.isEmpty())
        say(tr("只能拖入电脑上的图片文件"), true);
    else
        emit filesDropped(files);
}

QImage CaptureCollage::composed()
{
    if (m_pictures.empty())
        return {};
    std::vector<QImage> images;
    std::vector<QSize> sizes;
    images.reserve(m_pictures.size());
    sizes.reserve(m_pictures.size());
    for (const Picture& picture : m_pictures) {
        images.push_back(picture.image);
        sizes.push_back(picture.image.size());
    }
    QImage whole = capture::collage::compose(images, m_layout);
    if (whole.isNull()) {
        say(capture::collage::place(sizes, m_layout).size.isEmpty()
                ? tr("太长了，拼不出来：去掉几张或换个方向")
                : tr("内存不够，拼不出这么大的图，去掉几张再试"),
            true);
    }
    return whole;
}

void CaptureCollage::copy()
{
    if (const QImage whole = composed(); !whole.isNull()) {
        emit copyRequested(whole);
        say(tr("已复制"));
    }
}

void CaptureCollage::save(bool ask)
{
    if (const QImage whole = composed(); !whole.isNull())
        emit saveRequested(whole, ask);
}

void CaptureCollage::pin()
{
    if (const QImage whole = composed(); !whole.isNull())
        emit pinRequested(whole);
}

void CaptureCollage::edit()
{
    if (const QImage whole = composed(); !whole.isNull())
        emit editRequested(whole);
}

void CaptureCollage::changed()
{
    m_renderLater.start();
}

void CaptureCollage::render()
{
    std::vector<QSize> sizes;
    sizes.reserve(m_pictures.size());
    for (const Picture& picture : m_pictures)
        sizes.push_back(picture.image.size());
    m_size = capture::collage::place(sizes, m_layout).size;
    if (m_size.isEmpty()) {
        m_preview = {};
    } else {
        std::vector<QImage> images;
        images.reserve(m_pictures.size());
        for (const Picture& picture : m_pictures)
            images.push_back(picture.image);
        const double scale = std::min(1.0, double(kPreviewSide) / std::max(m_size.width(), m_size.height()));
        m_preview = capture::collage::compose(images, m_layout, scale);
        m_preview.setDevicePixelRatio(1);
    }
    emit previewChanged();
}

} // namespace ws::captureplugin

#include "moc_CaptureCollage.cpp"
