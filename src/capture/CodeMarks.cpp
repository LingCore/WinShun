#include "CodeMarks.h"

#include <QCoreApplication>
#include <QPointer>

#include <thread>
#include <utility>

namespace ws::capture {

CodeMarks::CodeMarks(QObject* parent)
    : QObject(parent)
{
    m_settle.setSingleShot(true);
    m_settle.setInterval(kSettleMs);
    connect(&m_settle, &QTimer::timeout, this, &CodeMarks::read);
}

void CodeMarks::watch(const QImage& picture, const QRect& rect)
{
    if (rect == m_rect && picture.cacheKey() == m_picture.cacheKey())
        return;
    clear();
    m_picture = picture;
    m_rect = rect;
    if (!picture.isNull() && rect.width() >= kSmallest && rect.height() >= kSmallest)
        m_settle.start();
}

void CodeMarks::clear()
{
    m_settle.stop();
    ++m_ticket;
    m_picture = QImage();
    m_rect = QRect();
    if (!std::exchange(m_codes, {}).isEmpty())
        emit changed();
}

void CodeMarks::read()
{
    const QRect rect = m_rect & m_picture.rect();
    if (rect.isEmpty())
        return;
    // The answer comes back through the application object, which outlives this.
    std::thread([self = QPointer<CodeMarks>(this), ticket = m_ticket, pixels = m_picture.copy(rect), origin = rect.topLeft()] {
        QList<QrCode> codes = findQrCodes(pixels, false);
        if (codes.size() > kMost)
            codes.resize(kMost);
        for (QrCode& code : codes)
            code.box.translate(origin);
        QMetaObject::invokeMethod(qApp, [self, ticket, codes = std::move(codes)]() mutable {
            if (self)
                self->found(ticket, std::move(codes));
        }, Qt::QueuedConnection);
    }).detach();
}

void CodeMarks::found(int ticket, QList<QrCode> codes)
{
    if (ticket != m_ticket || codes == m_codes)
        return;
    m_codes = std::move(codes);
    emit changed();
}

} // namespace ws::capture

#include "moc_CodeMarks.cpp"
