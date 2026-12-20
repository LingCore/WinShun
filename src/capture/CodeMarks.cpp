#include "CodeMarks.h"

#include <QCoreApplication>
#include <QPointer>

#include <thread>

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
    const bool samePicture = picture.cacheKey() == m_picture.cacheKey();
    if (rect == m_rect && samePicture)
        return;
    ++m_ticket;
    m_picture = picture;
    m_rect = rect;
    const bool readable = !picture.isNull() && rect.width() >= kSmallest && rect.height() >= kSmallest;
    QList<QrCode> still = samePicture && readable ? m_codes : QList<QrCode>();
    still.removeIf([&](const QrCode& code) { return !rect.contains(code.box); });
    show(std::move(still));
    if (readable)
        m_settle.start();
    else
        m_settle.stop();
}

void CodeMarks::clear()
{
    m_settle.stop();
    ++m_ticket;
    m_picture = QImage();
    m_rect = QRect();
    show({});
}

void CodeMarks::read()
{
    const QRect rect = m_rect & m_picture.rect();
    if (rect.isEmpty())
        return;
    // The answer comes back through the application object, which outlives this.
    std::thread([self = QPointer<CodeMarks>(this), ticket = m_ticket, pixels = m_picture.copy(rect), origin = rect.topLeft()] {
        QList<QrCode> codes = findQrCodes(pixels);
        if (codes.size() > kMost)
            codes.resize(kMost);
        for (QrCode& code : codes)
            code.box.translate(origin);
        QMetaObject::invokeMethod(qApp, [self, ticket, codes = std::move(codes)]() mutable {
            if (self && ticket == self->m_ticket)
                self->show(std::move(codes));
        }, Qt::QueuedConnection);
    }).detach();
}

void CodeMarks::show(QList<QrCode> codes)
{
    if (codes == m_codes)
        return;
    m_codes = std::move(codes);
    emit changed();
}

} // namespace ws::capture

#include "moc_CodeMarks.cpp"
