#include "PdfPageRenderer.h"

#include <QMetaObject>
#include <QQuickAsyncImageProvider>
#include <QQuickImageResponse>
#include <QQuickTextureFactory>
#include <QStringList>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <set>
#include <tuple>
#include <utility>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

namespace {

constexpr int kReopened = 3; // a document whose pages keep ending its reader is not opened again after this
constexpr auto kFindSlice = 60ms; // the words are looked for this long at a time, between two pages drawn
// ... and this long in all. A file found by its name need not have the words
// in it, and going through a book of thousands of pages keeps a core busy.
constexpr auto kFindTime = 4s;

} // namespace

class PdfPageRenderer::Job {
public:
    quint64 serial = 0;
    Part part;
    bool thumbnail = false;
    std::function<void(QImage)> done; // empty: called, or cancelled
};

struct PdfPageRenderer::Open {
    quint64 serial = 0;
    Document document;
    std::size_t pages = 0;
    int reopened = 0;
    std::set<std::uint32_t> bad; // pages that ended the reader, not tried again
    std::chrono::steady_clock::duration looked {}; // for the words
};

PdfPageRenderer::PdfPageRenderer(Found found)
    : m_found(std::move(found))
{
}

PdfPageRenderer::~PdfPageRenderer()
{
    ++m_serial; // gives up the page being drawn
}

void PdfPageRenderer::finish(Job& job, QImage picture)
{
    if (const auto done = std::exchange(job.done, {}))
        done(std::move(picture));
}

quint64 PdfPageRenderer::open(Document document)
{
    const std::lock_guard lock(m_mutex);
    const quint64 serial = ++m_serial;
    m_next = std::move(document);
    m_changed = true;
    for (const std::shared_ptr<Job>& job : std::exchange(m_jobs, {}))
        finish(*job, {});
    if (!m_thread.joinable())
        m_thread = std::jthread([this](const std::stop_token& stop) { run(stop); });
    m_wake.notify_one();
    return serial;
}

void PdfPageRenderer::close()
{
    if (m_thread.joinable())
        open({});
}

std::shared_ptr<PdfPageRenderer::Job> PdfPageRenderer::draw(
    quint64 serial, const Part& part, std::function<void(QImage)> done, bool thumbnail)
{
    auto job = std::make_shared<Job>();
    job->serial = serial;
    job->part = part;
    job->thumbnail = thumbnail;
    job->done = std::move(done);
    const std::lock_guard lock(m_mutex);
    if (serial != m_serial.load()) {
        finish(*job, {});
        return job;
    }
    m_jobs.push_back(job);
    m_wake.notify_one();
    return job;
}

bool PdfPageRenderer::cancel(const std::shared_ptr<Job>& job)
{
    if (!job)
        return false;
    const std::lock_guard lock(m_mutex);
    std::erase(m_jobs, job);
    return std::exchange(job->done, {}) != nullptr;
}

void PdfPageRenderer::run(const std::stop_token& stop)
{
    Open open;
    const std::function<bool()> cancelled = [&] { return stop.stop_requested() || m_serial.load() != open.serial; };
    std::unique_lock lock(m_mutex);
    while (m_wake.wait(lock, stop, [&] { return m_changed || !m_jobs.empty() || open.document.findFrom; })) {
        if (stop.stop_requested())
            break;
        if (std::exchange(m_changed, false)) {
            Open before = std::exchange(open, {});
            open.serial = m_serial.load();
            open.document = std::exchange(m_next, {});
            open.pages = open.document.reader ? open.document.reader->sizes().size() : 0;
            lock.unlock();
            before = {}; // its process ends here
            lock.lock();
            continue;
        }
        if (!m_jobs.empty()) {
            // Main-view pages before thumbnails; within each tier, nearest to
            // where the view is, and the whole before a zoomed-in part of it.
            const int current = m_current.load();
            const auto priority = [current](const std::shared_ptr<Job>& job) {
                return std::tuple(job->thumbnail ? 1 : 0, std::abs(static_cast<int>(job->part.page) - current), job->part.width);
            };
            const auto next = std::ranges::min_element(m_jobs, {}, priority);
            const std::shared_ptr<Job> job = *next;
            m_jobs.erase(next);
            lock.unlock();
            QImage picture = drawNow(open, job->part, cancelled);
            lock.lock();
            finish(*job, std::move(picture));
            continue;
        }
        // Nothing to draw: the words, a slice at a time.
        const std::uint32_t from = *std::exchange(open.document.findFrom, std::nullopt);
        lock.unlock();
        std::optional<extractproto::Match> match;
        const auto began = std::chrono::steady_clock::now();
        if (open.document.reader && open.document.reader->alive())
            match = open.document.reader->find(from, kFindSlice, cancelled);
        open.looked += std::chrono::steady_clock::now() - began;
        if (match && match->found && match->page < open.pages && !cancelled() && m_found)
            m_found(open.serial, static_cast<int>(match->page), match->y);
        lock.lock();
        if (match && !match->found && match->page > from && match->page < open.pages && open.looked < kFindTime)
            open.document.findFrom = match->page;
    }
}

QImage PdfPageRenderer::drawNow(Open& open, const Part& part, const std::function<bool()>& cancelled)
{
    Document& document = open.document;
    if (open.bad.contains(part.page) || part.page >= open.pages || cancelled())
        return {};
    if (!document.reader || !document.reader->alive()) {
        if (!document.reopen || open.reopened >= kReopened)
            return {};
        ++open.reopened;
        document.reader.reset();
        DocExtractor::Opened again = document.reopen(cancelled);
        if (!again.reader || again.reader->sizes().size() != open.pages) // changed meanwhile
            return {};
        document.reader = std::move(again.reader);
    }
    std::shared_ptr<const void> pixels = document.reader->draw(part, cancelled);
    if (!pixels && !document.reader->alive() && !cancelled())
        open.bad.insert(part.page);
    return pixels ? picture(std::move(pixels), part) : QImage();
}

QImage PdfPageRenderer::picture(std::shared_ptr<const void> pixels, const Part& part)
{
    if (!pixels)
        return {};
    auto* const keep = new std::shared_ptr<const void>(std::move(pixels));
    return QImage(static_cast<const uchar*>(keep->get()), static_cast<int>(part.partWidth), static_cast<int>(part.partHeight),
        static_cast<qsizetype>(part.partWidth) * 4, QImage::Format_RGB32,
        [](void* kept) { delete static_cast<std::shared_ptr<const void>*>(kept); }, keep);
}

QString PdfPageRenderer::name(quint64 serial, const Part& part, bool thumbnail)
{
    QString name = (thumbnail ? u"t/%1/%2/%3/%4"_s : u"%1/%2/%3/%4"_s).arg(serial).arg(part.page).arg(part.width).arg(part.height);
    if (part.partWidth != part.width || part.partHeight != part.height)
        name += u"/%1/%2/%3/%4"_s.arg(part.left).arg(part.top).arg(part.partWidth).arg(part.partHeight);
    return name;
}

std::optional<PdfPageRenderer::ParsedName> PdfPageRenderer::parseName(const QString& name)
{
    QStringList pieces = name.split(u'/');
    bool thumbnail = false;
    if (!pieces.isEmpty() && pieces.first() == u"t") {
        thumbnail = true;
        pieces.removeFirst();
    }
    if (pieces.size() != 4 && pieces.size() != 8)
        return std::nullopt;
    quint64 numbers[8] {};
    for (qsizetype i = 0; i < pieces.size(); ++i) {
        bool ok = false;
        numbers[i] = pieces[i].toULongLong(&ok);
        if (!ok || (i > 0 && numbers[i] > 0xFFFFFFFFu))
            return std::nullopt;
    }
    Part part;
    part.page = static_cast<std::uint32_t>(numbers[1]);
    part.width = static_cast<std::uint32_t>(numbers[2]);
    part.height = static_cast<std::uint32_t>(numbers[3]);
    part.left = static_cast<std::uint32_t>(numbers[4]);
    part.top = static_cast<std::uint32_t>(numbers[5]);
    part.partWidth = pieces.size() == 8 ? static_cast<std::uint32_t>(numbers[6]) : part.width;
    part.partHeight = pieces.size() == 8 ? static_cast<std::uint32_t>(numbers[7]) : part.height;
    return ParsedName {numbers[0], part, thumbnail};
}

namespace {

// One picture asked for by QML. It lives on the thread QML loads pictures on;
// what is drawn comes from the renderer's.
class PageResponse : public QQuickImageResponse {
public:
    PageResponse(std::shared_ptr<PdfPageRenderer> renderer, const QString& name)
        : m_renderer(std::move(renderer))
    {
        if (const auto wanted = PdfPageRenderer::parseName(name)) {
            m_job = m_renderer->draw(wanted->serial, wanted->part, [this](QImage picture) {
                m_picture = std::move(picture);
                finishSoon();
            }, wanted->thumbnail);
        } else {
            finishSoon();
        }
    }
    ~PageResponse() override { m_renderer->cancel(m_job); }
    QQuickTextureFactory* textureFactory() const override { return QQuickTextureFactory::textureFactoryForImage(m_picture); }
    QString errorString() const override { return m_picture.isNull() ? u"the page was not drawn"_s : QString(); }
    void cancel() override
    {
        if (m_renderer->cancel(m_job)) // else it is on its way already
            finishSoon();
    }

private:
    // Posted: the engine deletes this once it is told, which is not to happen under the renderer's lock.
    void finishSoon() { QMetaObject::invokeMethod(this, &QQuickImageResponse::finished, Qt::QueuedConnection); }

    const std::shared_ptr<PdfPageRenderer> m_renderer;
    QImage m_picture;
    std::shared_ptr<PdfPageRenderer::Job> m_job;
};

class PageProvider : public QQuickAsyncImageProvider {
public:
    explicit PageProvider(std::shared_ptr<PdfPageRenderer> renderer)
        : m_renderer(std::move(renderer))
    {
    }
    QQuickImageResponse* requestImageResponse(const QString& id, const QSize&) override { return new PageResponse(m_renderer, id); }

private:
    const std::shared_ptr<PdfPageRenderer> m_renderer;
};

} // namespace

QQuickImageProvider* PdfPageRenderer::imageProvider(std::shared_ptr<PdfPageRenderer> renderer)
{
    return new PageProvider(std::move(renderer));
}

} // namespace ws
