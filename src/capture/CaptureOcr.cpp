#include "CaptureOcr.h"

#include "Geometry.h"
#include "QrCode.h"
#include "WebAddress.h"
#include "platform/OcrFiles.h"
#include "platform/PaddleOcr.h"

#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QRegularExpression>

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <utility>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws::capture {

namespace {

// How long the reader stays loaded after the last picture.
constexpr auto kKeepLoaded = 30s;
// The search box takes one line; longer text is cut there.
constexpr int kMaxQuery = 256;

// The reading `last` belongs to is for nothing now: it stops at its next
// step. The flag of the one asked for instead.
std::shared_ptr<std::atomic<bool>> supersede(std::shared_ptr<std::atomic<bool>>& last)
{
    if (last)
        last->store(true, std::memory_order_release);
    last = std::make_shared<std::atomic<bool>>(false);
    return last;
}

} // namespace

CaptureOcr::CaptureOcr(QObject* parent)
    : QObject(parent)
    , m_thread([this](std::stop_token stop) { work(stop); })
{
}

CaptureOcr::~CaptureOcr()
{
    m_thread.request_stop();
    m_wake.notify_all();
    if (m_thread.joinable())
        m_thread.join();
}

QString CaptureOcr::programFolder()
{
    return s_programFolder.isEmpty() ? QCoreApplication::applicationDirPath() : s_programFolder;
}

bool CaptureOcr::available()
{
    return PaddleOcr::installed(programFolder());
}

void CaptureOcr::setPicture(const QImage& picture)
{
    if (picture.isNull() && m_picture.isNull())
        return;
    m_picture = picture;
    emit pictureChanged();
}

void CaptureOcr::releasePicture()
{
    m_allowAutoCopy = false;
    m_autoCopied = false;
    if (m_busy) {
        supersede(m_jobUnwanted);
        ++m_round;
        m_busy = false;
        emit changed();
    }
    m_restoreThenTranslate = false;
    setPicture({});
}

QVariantList CaptureOcr::selectionBoxes(int from, int to) const
{
    QVariantList boxes;
    for (const QRectF& box : m_map.boxes(from, to))
        boxes.append(box);
    return boxes;
}

void CaptureOcr::read(const QImage& image, double dpr, bool thenTranslate, const QString& translation, bool allowAutoCopy)
{
    clearTranslation();
    m_map = {};
    setPicture(image);
    m_pictureDpr = dpr;
    m_knownTranslation = translation.trimmed();
    m_thenTranslate = thenTranslate && m_knownTranslation.isEmpty();
    m_allowAutoCopy = allowAutoCopy && !thenTranslate && m_knownTranslation.isEmpty();
    m_autoCopied = false;
    m_pendingImage = {};
    ++m_round;
    m_unsure = false;
    m_activeLanguage.clear();
    const Unwanted unwanted = supersede(m_jobUnwanted);
    m_text.clear();
    m_message.clear();
    m_title.clear();
    m_link.clear();
    m_table.clear();
    m_tableHtml.clear();
    if (image.isNull()) {
        m_busy = false;
        m_message = tr("没有图片可以识别。");
        emit changed();
        return;
    }
    if (!available()) {
        m_busy = false;
        m_pendingImage = image;
        m_pendingDpr = dpr;
        m_pendingAllowAutoCopy = m_allowAutoCopy;
        m_message = tr("增强文字识别尚未安装。安装后可以离线使用，并继续识别这张图片。");
        emit changed();
        return;
    }
    m_busy = true;
    emit changed();
    {
        std::lock_guard lock(m_mutex);
        m_job = Job {m_round, image, ocrUpscale(image.size(), dpr), unwanted}; // an older one not started yet is dropped
    }
    m_wake.notify_all();
}

void CaptureOcr::readText(const QImage& image, double dpr, std::function<void(QString text, QString error)> done)
{
    const int ticket = ++m_textTicket;
    const Unwanted unwanted = supersede(m_textUnwanted);
    m_textDone = std::move(done);
    m_tableDone = nullptr;
    if (image.isNull()) {
        QMetaObject::invokeMethod(this, [this, ticket] { textDone(ticket, {}, tr("没有图片可以识别。")); }, Qt::QueuedConnection);
        return;
    }
    if (!available()) {
        QMetaObject::invokeMethod(this, [this, ticket] { textDone(ticket, {}, tr("增强文字识别尚未安装。")); }, Qt::QueuedConnection);
        return;
    }
    {
        std::lock_guard lock(m_mutex);
        m_textJob = TextJob {ticket, image, ocrUpscale(image.size(), dpr), false, unwanted}; // a newer request replaces any pending one
    }
    m_wake.notify_all();
}

void CaptureOcr::readTable(const QImage& image, double dpr, std::function<void(TableResult)> done)
{
    const int ticket = ++m_textTicket;
    const Unwanted unwanted = supersede(m_textUnwanted);
    m_textDone = nullptr;
    m_tableDone = std::move(done);
    if (image.isNull()) {
        QMetaObject::invokeMethod(this, [this, ticket] {
            tableDone(ticket, TableResult {.error = tr("没有图片可以识别。")});
        }, Qt::QueuedConnection);
        return;
    }
    if (!available()) {
        QMetaObject::invokeMethod(this, [this, ticket] {
            tableDone(ticket, TableResult {.error = tr("增强文字识别尚未安装。")});
        }, Qt::QueuedConnection);
        return;
    }
    {
        std::lock_guard lock(m_mutex);
        m_textJob = TextJob {ticket, image, ocrUpscale(image.size(), dpr), true, unwanted};
    }
    m_wake.notify_all();
}

void CaptureOcr::textDone(int ticket, const QString& text, const QString& error, bool unsure, const QString& activeLanguage)
{
    if (ticket != m_textTicket || !m_textDone)
        return;
    m_textUnsure = unsure;
    m_textActiveLanguage = activeLanguage;
    std::function<void(QString, QString)> cb = std::move(m_textDone);
    m_textDone = nullptr;
    cb(text, error);
}

void CaptureOcr::tableDone(int ticket, TableResult result, const QString& activeLanguage)
{
    if (ticket != m_textTicket || !m_tableDone)
        return;
    m_textUnsure = result.unsure;
    m_textActiveLanguage = activeLanguage;
    std::function<void(TableResult)> cb = std::move(m_tableDone);
    m_tableDone = nullptr;
    cb(std::move(result));
}

QString CaptureOcr::languageLabel(const QString& id)
{
    if (id == u"korean")
        return tr("韩文");
    if (id == u"eslav")
        return tr("俄文等");
    if (id == u"latin")
        return tr("拉丁字母");
    if (id == u"th")
        return tr("泰文");
    if (id == u"el")
        return tr("希腊文");
    if (id == u"devanagari")
        return tr("天城文");
    if (id == u"arabic")
        return tr("阿拉伯文等");
    return id;
}

void CaptureOcr::restoreDefaultLanguage()
{
    if (m_activeLanguage.isEmpty())
        return;
    m_restoreThenTranslate = m_thenTranslate || m_translating || !m_knownTranslation.isEmpty()
        || !m_translation.isEmpty() || !m_translationNote.isEmpty() || !m_translationNeeds.isEmpty();
    m_restoreAllowAutoCopy = m_allowAutoCopy;
    if (!m_picture.isNull()) {
        m_busy = true;
        emit changed();
    }
    {
        std::lock_guard lock(m_mutex);
        m_restoreDefaultRequested = true;
    }
    m_wake.notify_all();
}

void CaptureOcr::defaultLanguageRestored(bool ok)
{
    const bool thenTranslate = std::exchange(m_restoreThenTranslate, false);
    const bool allowAutoCopy = std::exchange(m_restoreAllowAutoCopy, true);
    if (!ok) {
        m_busy = false;
        emit changed();
        chooseLanguage();
        return;
    }
    m_activeLanguage.clear();
    if (!m_picture.isNull()) {
        read(m_picture, m_pictureDpr, thenTranslate, {}, allowAutoCopy);
    } else {
        m_busy = false;
        emit changed();
    }
}

void CaptureOcr::retry()
{
    if (!m_pendingImage.isNull() && available())
        read(std::exchange(m_pendingImage, {}), m_pendingDpr, m_thenTranslate, QString(m_knownTranslation), m_pendingAllowAutoCopy);
}

void CaptureOcr::showTexts(const QStringList& texts, const QString& title, const QString& none)
{
    clearTranslation();
    m_thenTranslate = false;
    m_knownTranslation.clear();
    m_allowAutoCopy = false;
    m_autoCopied = false;
    m_pendingImage = {};
    ++m_round;
    m_unsure = false;
    m_activeLanguage.clear();
    supersede(m_jobUnwanted); // a reading still under way is for a picture no longer shown
    m_map = {};
    m_restoreThenTranslate = false;
    setPicture({});
    m_busy = false;
    m_title = title;
    m_text = texts.join(u'\n');
    m_table.clear();
    m_tableHtml.clear();
    m_message = texts.isEmpty() ? none : QString();
    m_link = texts.size() == 1 ? qrLink(texts.first()) : QString();
    emit changed();
}

void CaptureOcr::showText(const QString& text, const QString& table, const QString& tableHtml)
{
    clearTranslation();
    m_thenTranslate = false;
    m_allowAutoCopy = false;
    m_autoCopied = false;
    m_pendingImage = {};
    ++m_round;
    m_unsure = false;
    m_activeLanguage.clear();
    supersede(m_jobUnwanted);
    m_map = {};
    m_restoreThenTranslate = false;
    setPicture({});
    m_busy = false;
    m_title.clear();
    m_link.clear();
    m_table = table;
    m_tableHtml = tableHtml;
    m_text = text;
    m_message.clear();
    emit changed();
}

void CaptureOcr::scan(const QImage& image, double dpr, std::function<void(QList<RedactLine>)> done,
    std::shared_ptr<const std::atomic<bool>> cancelled)
{
    // Reap callbacks of already-cancelled jobs on the GUI thread.
    std::erase_if(m_lineDone, [](const auto& pair) {
        return pair.second.cancelled && pair.second.cancelled->load(std::memory_order_acquire);
    });
    if (cancelled && cancelled->load(std::memory_order_acquire))
        return;
    const int ticket = ++m_lineTicket;
    if (image.isNull() || !available()) {
        if (done) {
            m_lineDone.emplace(ticket, LineCallback {std::move(done), std::move(cancelled)});
            QMetaObject::invokeMethod(this, [this, ticket] { lineScanDone(ticket, {}); }, Qt::QueuedConnection);
        }
        return;
    }
    if (done)
        m_lineDone.emplace(ticket, LineCallback {std::move(done), cancelled});
    {
        std::lock_guard lock(m_mutex);
        std::erase_if(m_lineQueue, [](const LineJob& j) { return j.cancelled && j.cancelled->load(std::memory_order_acquire); });
        m_lineQueue.push_back(LineJob {ticket, image, dpr, std::move(cancelled)});
    }
    m_wake.notify_all();
}

void CaptureOcr::lineScanDone(int ticket, QList<RedactLine> lines)
{
    const auto it = m_lineDone.find(ticket);
    if (it == m_lineDone.end())
        return;
    LineCallback entry = std::move(it->second);
    m_lineDone.erase(it);
    if (entry.cancelled && entry.cancelled->load(std::memory_order_acquire))
        return;
    if (entry.done)
        entry.done(std::move(lines));
}

void CaptureOcr::scan(const QImage& image, const QRect& region, double dpr, std::function<void(RedactScan)> done)
{
    enqueueScan(image, region, dpr, true, std::move(done));
}

void CaptureOcr::enqueueScan(const QImage& image, const QRect& region, double dpr, bool grayscale, std::function<void(RedactScan)> done)
{
    const int ticket = ++m_scanTicket;
    const Unwanted unwanted = supersede(m_scanUnwanted);
    m_scanDone = std::move(done);
    if (image.isNull() || region.intersected(image.rect()).isEmpty() || !available()) {
        QMetaObject::invokeMethod(this, [this, ticket] { scanDone(ticket, {}); }, Qt::QueuedConnection);
        return;
    }
    {
        std::lock_guard lock(m_mutex);
        m_scan = ScanJob {ticket, image, region.intersected(image.rect()), dpr, grayscale, unwanted}; // an older one not started yet is dropped
    }
    m_wake.notify_all();
}

void CaptureOcr::cancelScan()
{
    ++m_scanTicket;
    supersede(m_scanUnwanted);
    m_scanDone = nullptr;
    std::lock_guard lock(m_mutex);
    m_scan.reset();
}

void CaptureOcr::scanDone(int ticket, RedactScan scan)
{
    if (ticket != m_scanTicket || !m_scanDone)
        return; // asked again or given up since
    std::function<void(RedactScan)> done = std::move(m_scanDone);
    m_scanDone = nullptr;
    done(std::move(scan));
}

QString CaptureOcr::webAddress(const QString& text)
{
    return typedWebAddress(text).value_or(QString());
}

QString CaptureOcr::oneLine(const QString& text)
{
    return ocrOneLine(text, kMaxQuery); // lines as words: the search box is one line
}

QString CaptureOcr::mergeLines(const QString& text)
{
    return ocrMergeLines(text);
}

void CaptureOcr::search(const QString& text)
{
    const QString query = oneLine(text);
    if (!query.isEmpty())
        emit searchRequested(query);
}

void CaptureOcr::translate(const QString& text)
{
    const QString words = ocrParagraphs(text, kMaxTranslate);
    if (words.isEmpty())
        return;
    m_translating = true;
    m_translation.clear();
    m_translationNote.clear();
    m_translationNeeds.clear();
    emit translationChanged();
    emit translateRequested(words, ++m_translateTicket);
}

void CaptureOcr::setTranslation(int ticket, Translated outcome, const QString& text)
{
    if (ticket != m_translateTicket || !m_translating)
        return; // asked again, or another picture, since
    m_translating = false;
    switch (outcome) {
    case Translated::Done:
        m_translation = text.trimmed();
        break;
    case Translated::Failed:
        m_translationNote = text.trimmed().isEmpty() ? tr("翻译失败。") : tr("翻译失败：%1").arg(text.trimmed());
        break;
    case Translated::NoService: // `text`: the translate plugin's words on what to set (a key it refused …)
        m_translationNote = text.trimmed().isEmpty() ? tr("还没有设置翻译服务，设置好后再点“翻译”。")
                                                     : tr("%1。设置好后再点“翻译”。").arg(text.trimmed());
        m_translationNeeds = u"service"_s;
        break;
    case Translated::NoPlugin:
        m_translationNote = tr("需要插件库里的“翻译”插件，装好后再点“翻译”。");
        m_translationNeeds = u"plugin"_s;
        break;
    case Translated::PluginOff: // installed, switched off (GitHub #340)
        m_translationNote = tr("翻译插件关着，打开后再点“翻译”。");
        m_translationNeeds = u"on"_s;
        break;
    }
    emit translationChanged();
}

void CaptureOcr::clearTranslation()
{
    ++m_translateTicket; // an answer still on its way is for words no longer shown
    if (!translationShown())
        return;
    m_translating = false;
    m_translation.clear();
    m_translationNote.clear();
    m_translationNeeds.clear();
    emit translationChanged();
}

CaptureOcr::WebQuery CaptureOcr::webQuery(const QString& text)
{
    // The host adds the scheme if needed. Keep the original address intact
    // and mark shortened prose so its prefix cannot be opened as a link.
    const QString line = text.simplified();
    if (line.size() <= kMaxQuery || typedWebAddress(line))
        return {line};
    return {line.left(kMaxQuery), true};
}

void CaptureOcr::webSearch(const QString& text)
{
    if (!text.trimmed().isEmpty())
        emit webSearchRequested(text);
}

void CaptureOcr::done(int round, const QString& text, const OcrTable& table, const QString& error, const QList<OcrTextMap::Run>& runs,
    bool unsure, const QString& activeLanguage)
{
    if (round != m_round)
        return; // a newer picture is being read
    m_busy = false;
    m_unsure = unsure && !text.isEmpty();
    m_activeLanguage = activeLanguage;
    m_text = text;
    m_map = OcrTextMap(text, runs);
    m_table = error.isEmpty() ? table.tabbed() : QString();
    m_tableHtml = m_table.isEmpty() ? QString() : table.html();
    if (!error.isEmpty())
        m_message = tr("识别失败：%1").arg(error);
    else if (text.isEmpty())
        m_message = tr("图片里没有找到文字。");
    else
        m_message.clear();
    m_autoCopied = false;
    QString toAutoCopy;
    if (m_message.isEmpty() && m_autoCopy && m_allowAutoCopy && m_knownTranslation.isEmpty() && !m_thenTranslate
        && !text.trimmed().isEmpty()) {
        toAutoCopy = m_mergeLinesByDefault ? mergeLines(text) : text;
        if (!toAutoCopy.trimmed().isEmpty())
            m_autoCopied = true;
        else
            toAutoCopy.clear();
    }
    emit changed();
    if (!toAutoCopy.isEmpty())
        emit copyRequested(toAutoCopy);
    // The translation the pin shows already: under the words, with no second request.
    if (const QString known = std::exchange(m_knownTranslation, {}); !known.isEmpty() && m_message.isEmpty()) {
        m_translating = false;
        m_translation = known;
        m_translationNote.clear();
        m_translationNeeds.clear();
        emit translationChanged();
        return;
    }
    if (std::exchange(m_thenTranslate, false) && m_message.isEmpty())
        translate(m_text);
}

void CaptureOcr::work(const std::stop_token& stop)
{
    ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const QString folder = programFolder();
    // Its own threads besides this one, as the clipboard's: up to 4, half the processors.
    const int threads = std::clamp(static_cast<int>(std::thread::hardware_concurrency()) / 2, 1, 4);
    std::unique_ptr<PaddleOcr> reader;
    QString loadedModelKey;
    for (;;) {
        Job job;
        std::optional<TextJob> textJob;
        std::optional<ScanJob> scan;
        std::optional<LineJob> lineJob;
        bool restoreDefault = false;
        {
            std::unique_lock lock(m_mutex);
            const bool woke = m_wake.wait_for(lock, stop, kKeepLoaded,
                [this] { return m_restoreDefaultRequested || m_job.has_value() || m_textJob.has_value() || m_scan.has_value() || !m_lineQueue.empty(); });
            if (stop.stop_requested())
                break;
            if (!woke) {
                if (reader) {
                    reader.reset(); // 30 s without a picture: its memory goes
                    loadedModelKey.clear();
                    QMetaObject::invokeMethod(this, [this] { emit modelUnloaded(); }, Qt::QueuedConnection);
                }
                continue;
            }
            if (m_restoreDefaultRequested) {
                m_restoreDefaultRequested = false;
                restoreDefault = true;
            } else if (m_job) {
                job = std::move(*m_job);
                m_job.reset();
            } else if (m_textJob) {
                textJob = std::move(*m_textJob);
                m_textJob.reset();
            } else if (m_scan) {
                scan = std::move(m_scan);
                m_scan.reset();
            } else {
                lineJob = std::move(m_lineQueue.front());
                m_lineQueue.pop_front();
            }
        }
        if (restoreDefault) {
            reader.reset();
            loadedModelKey.clear();
            const bool ok = ocr::clearOwnModel();
            qInfo().noquote() << u"Screen capture: restored default OCR language -> %1"_s.arg(ok ? u"ok"_s : u"failed"_s);
            QMetaObject::invokeMethod(this, [this, ok] { defaultLanguageRestored(ok); }, Qt::QueuedConnection);
            continue;
        }
        const std::shared_ptr<const std::atomic<bool>> flag = textJob ? textJob->unwanted
            : scan ? scan->unwanted : lineJob ? lineJob->cancelled : job.unwanted;
        const auto unwanted = [&] { return (flag && flag->load(std::memory_order_acquire)) || stop.stop_requested(); };
        // Nobody hears of it, but a pin's scan is taken off the list of those waited for.
        const auto dropped = [&] {
            if (lineJob)
                QMetaObject::invokeMethod(this, [this, ticket = lineJob->ticket] { lineScanDone(ticket, {}); }, Qt::QueuedConnection);
        };
        if (unwanted()) {
            dropped();
            continue;
        }
        OcrOptions options;
        options.progress = [&] {
            if (unwanted())
                throw std::runtime_error("no longer wanted"); // out of the reading, which fails with it
        };
        QElapsedTimer clock;
        clock.start();
        QString error;
        qint64 loadMs = 0;
        const QString wantedModel = ocr::activeModelKey();
        if (reader && loadedModelKey != wantedModel) {
            reader.reset();
            loadedModelKey.clear();
        }
        if (!reader) {
            reader = PaddleOcr::load(folder, threads, &error);
            loadMs = clock.elapsed();
            if (reader) {
                loadedModelKey = wantedModel;
                const QString kind = reader->own() ? u"own"_s : reader->precise() ? u"precise"_s : u"tiny"_s;
                qInfo().noquote() << u"Screen capture: OCR reader loaded (%1) in %2 ms"_s.arg(kind).arg(loadMs);
            }
        }
        const QString activeLang = reader && reader->own() ? ocr::activeLanguageId() : QString();
        // Given up while it was read: said in the log, its time and its picture's size.
        const auto givenUp = [&](QSize size) {
            if (!unwanted())
                return false;
            qInfo().noquote() << u"Screen capture: a reading no longer wanted stopped after %1 ms, %2x%3"_s.arg(clock.elapsed())
                                     .arg(size.width()).arg(size.height());
            dropped();
            return true;
        };
        if (textJob) {
            if (textJob->table) {
                QStringList lines;
                OcrTable table;
                if (reader && !reader->readTable(textJob->image, textJob->scale, &lines, &table, &error, nullptr, options)) {
                    if (givenUp(textJob->image.size()))
                        continue;
                    lines.clear();
                    table = {};
                }
                TableResult result;
                result.text = lines.join(u'\n');
                if (error.isEmpty() && !table.isEmpty()) {
                    result.tableText = table.tabbed();
                    result.tableHtml = table.html();
                    result.rows = static_cast<int>(table.rows.size());
                    result.cols = static_cast<int>(table.rows.first().size());
                }
                result.error = error;
                result.unsure = reader && reader->unsure() && !reader->own();
                qInfo().noquote() << u"Screen capture: quick table read in %1 ms (loading %2 ms), %3x%4 at %5x, %6 lines"_s.arg(clock.elapsed())
                                         .arg(loadMs)
                                         .arg(textJob->image.width())
                                         .arg(textJob->image.height())
                                         .arg(textJob->scale, 0, 'f', 2)
                                         .arg(lines.size())
                                  + (result.rows > 0 ? u", a table of %1 rows, %2 columns"_s.arg(result.rows).arg(result.cols) : QString());
                if (!error.isEmpty())
                    qWarning().noquote() << "Screen capture: quick table recognition failed:" << error;
                QMetaObject::invokeMethod(this,
                    [this, ticket = textJob->ticket, result = std::move(result), activeLang]() mutable {
                        tableDone(ticket, std::move(result), activeLang);
                    },
                    Qt::QueuedConnection);
                continue;
            }
            QStringList lines;
            if (reader) {
                QImage picture = textJob->image;
                if (textJob->scale > 1.0)
                    picture = picture.scaled(std::max(1, static_cast<int>(std::lround(picture.width() * textJob->scale))),
                        std::max(1, static_cast<int>(std::lround(picture.height() * textJob->scale))), Qt::IgnoreAspectRatio,
                        Qt::SmoothTransformation);
                if (!reader->read(picture, &lines, &error, nullptr, options)) {
                    if (givenUp(textJob->image.size()))
                        continue;
                    lines.clear();
                }
            }
            qInfo().noquote() << u"Screen capture: quick text read in %1 ms (loading %2 ms), %3x%4 at %5x, %6 lines"_s.arg(clock.elapsed())
                                     .arg(loadMs)
                                     .arg(textJob->image.width())
                                     .arg(textJob->image.height())
                                     .arg(textJob->scale, 0, 'f', 2)
                                     .arg(lines.size());
            if (!error.isEmpty())
                qWarning().noquote() << "Screen capture: quick text recognition failed:" << error;
            QMetaObject::invokeMethod(this,
                [this, ticket = textJob->ticket, text = lines.join(u'\n'), error, unsure = reader && reader->unsure() && !reader->own(), activeLang] {
                    textDone(ticket, text, error, unsure, activeLang);
                },
                Qt::QueuedConnection);
            continue;
        }
        if (lineJob) {
            const double scale = ocrUpscale(lineJob->image.size(), lineJob->dpr);
            QList<RedactLine> lines;
            if (reader) {
                QImage picture = lineJob->image;
                if (scale > 1.0)
                    picture = picture.scaled(std::max(1, static_cast<int>(std::lround(picture.width() * scale))),
                        std::max(1, static_cast<int>(std::lround(picture.height() * scale))), Qt::IgnoreAspectRatio,
                        Qt::SmoothTransformation);
                QList<OcrPiece> pieces;
                if (!reader->readPieces(picture, &pieces, &error, options)) {
                    if (givenUp(lineJob->image.size()))
                        continue;
                } else {
                    lines.reserve(pieces.size());
                    for (const OcrPiece& p : std::as_const(pieces)) {
                        RedactLine line;
                        line.text = p.text;
                        for (const QPointF& corner : p.quad)
                            line.quad.append(corner / scale);
                        line.chars = p.chars;
                        lines.append(std::move(line));
                    }
                }
            }
            qInfo().noquote() << u"Screen capture: pin text scan read in %1 ms (loading %2 ms), %3x%4 at %5x, %6 lines"_s.arg(clock.elapsed())
                                     .arg(loadMs)
                                     .arg(lineJob->image.width())
                                     .arg(lineJob->image.height())
                                     .arg(scale, 0, 'f', 2)
                                     .arg(lines.size());
            if (!error.isEmpty())
                qWarning().noquote() << "Screen capture: pin text scan failed:" << error;
            QMetaObject::invokeMethod(this,
                [this, ticket = lineJob->ticket, lines = std::move(lines)]() mutable { lineScanDone(ticket, std::move(lines)); },
                Qt::QueuedConnection);
            continue;
        }
        if (scan) {
            const QImage region = scan->region == scan->image.rect() ? scan->image : scan->image.copy(scan->region);
            const double scale = ocrUpscale(region.size(), scan->dpr);
            RedactScan result;
            if (scan->grayscale)
                result.gray = region.convertToFormat(QImage::Format_Grayscale8);
            if (reader) {
                QImage picture = region;
                if (scale > 1.0)
                    picture = picture.scaled(std::max(1, static_cast<int>(std::lround(picture.width() * scale))),
                        std::max(1, static_cast<int>(std::lround(picture.height() * scale))), Qt::IgnoreAspectRatio,
                        Qt::SmoothTransformation);
                QList<OcrPiece> pieces;
                if (!reader->readPieces(picture, &pieces, &error, options)) {
                    if (givenUp(region.size()))
                        continue;
                } else {
                    for (const OcrPiece& p : std::as_const(pieces)) {
                        RedactLine line;
                        line.text = p.text;
                        for (const QPointF& corner : p.quad)
                            line.quad.append(corner / scale);
                        line.chars = p.chars;
                        result.lines.append(std::move(line));
                    }
                }
            }
            qInfo().noquote() << u"Screen capture: scan for redaction read in %1 ms (loading %2 ms), %3x%4 at %5x, %6 lines"_s.arg(clock.elapsed())
                                     .arg(loadMs)
                                     .arg(region.width())
                                     .arg(region.height())
                                     .arg(scale, 0, 'f', 2)
                                     .arg(result.lines.size());
            if (!error.isEmpty())
                qWarning().noquote() << "Screen capture: scan for redaction failed:" << error;
            QMetaObject::invokeMethod(this, [this, ticket = scan->ticket, result = std::move(result)]() mutable { scanDone(ticket, std::move(result)); },
                Qt::QueuedConnection);
            continue;
        }
        QStringList lines;
        OcrTable table;
        QList<OcrPiece> placed;
        if (reader && !reader->readTable(job.image, job.scale, &lines, &table, &error, &placed, options)) {
            if (givenUp(job.image.size()))
                continue;
            lines.clear();
            placed.clear();
        }
        // The words with each line's place in the picture: the same lines,
        // put together from the pieces as they stand in it.
        QList<OcrTextMap::Run> runs;
        if (!placed.isEmpty()) {
            lines.clear();
            int at = 0; // where the line starts in the words
            for (const OcrLaidLine& laid : ocrLaidLines(placed)) {
                for (const auto& [start, piece] : laid.parts) {
                    const OcrPiece& p = placed[piece];
                    runs.append({at + start, RedactLine {p.quad, p.text, p.chars}});
                }
                lines.append(laid.text);
                at += static_cast<int>(laid.text.size()) + 1;
            }
        }
        qInfo().noquote() << u"Screen capture: text read in %1 ms (loading %2 ms), %3x%4 at %5x, %6 lines"_s.arg(clock.elapsed())
                                 .arg(loadMs)
                                 .arg(job.image.width())
                                 .arg(job.image.height())
                                 .arg(job.scale, 0, 'f', 2)
                                 .arg(lines.size())
                          + (table.isEmpty() ? QString() : u", a table of %1 rows, %2 columns, %3 merged cells"_s.arg(table.rows.size()).arg(table.rows.first().size()).arg(table.spans.size()));
        if (!error.isEmpty())
            qWarning().noquote() << "Screen capture: text recognition failed:" << error;
        QMetaObject::invokeMethod(this,
            [this, round = job.round, text = lines.join(u'\n'), table = std::move(table), error, runs = std::move(runs),
                unsure = reader && reader->unsure() && !reader->own(), activeLang] { // own: the language was chosen already
                done(round, text, table, error, runs, unsure, activeLang);
            },
            Qt::QueuedConnection);
    }
}

} // namespace ws::capture

#include "moc_CaptureOcr.cpp"
