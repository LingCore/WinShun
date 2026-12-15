#include "Transfer.h"

#include "Http.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QUuid>
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace downloads {
namespace {

constexpr size_t maxRanges = 256;

QString safeName(QString name)
{
    name = name.section(u'/', -1).section(u'\\', -1).trimmed();
    static const QRegularExpression invalid(uR"([<>:"/\\|?*\p{Cc}\p{Cf}])"_s);
    name.replace(invalid, u"_"_s);
    if (name.size() > 180) {
        const auto dot = name.lastIndexOf(u'.');
        name = dot > name.size() - 18 ? name.left(160) + name.mid(dot) : name.left(180);
    }
    while (name.endsWith(u'.') || name.endsWith(u' '))
        name.chop(1);
    static const QRegularExpression device(uR"(^(?:con|prn|aux|nul|conin\$|conout\$|com[0-9¹²³]|lpt[0-9¹²³])\s*(?:\.|$))"_s,
        QRegularExpression::CaseInsensitiveOption);
    if (device.match(name).hasMatch())
        name.prepend(u'_');
    return name.isEmpty() ? u"download"_s : name;
}

QString validator(Http* http)
{
    const auto tag = http->header(WINHTTP_QUERY_ETAG);
    static const QRegularExpression strong(uR"(^"[\x21\x23-\x7e]*"$)"_s);
    if (strong.match(tag).hasMatch())
        return tag;
    const auto modified = http->header(WINHTTP_QUERY_LAST_MODIFIED);
    SYSTEMTIME date {};
    return !modified.contains(u'\r') && !modified.contains(u'\n') && WinHttpTimeToSystemTime(qUtf16Printable(modified), &date)
        ? modified : QString();
}

qint64 contentLength(Http* http)
{
    const auto field = http->header(WINHTTP_QUERY_CONTENT_LENGTH);
    if (field.isEmpty())
        return -1;
    bool ok = false;
    const auto n = field.toLongLong(&ok);
    return ok && n >= 0 ? n : -2;
}

// Never combine responses merely because they have the expected length.
qint64 rangeSize(Http* http, qint64 start, qint64 end)
{
    static const QRegularExpression pattern(uR"(^bytes ([0-9]+)-([0-9]+)/([0-9]+)$)"_s, QRegularExpression::CaseInsensitiveOption);
    const auto match = pattern.match(http->header(WINHTTP_QUERY_CONTENT_RANGE));
    const auto size = match.captured(3).toLongLong();
    const auto length = contentLength(http);
    if (!match.hasMatch() || size < end || match.captured(1) != QString::number(start)
        || match.captured(2) != QString::number(end - 1) || (length != -1 && length != end - start))
        return -1;
    return size;
}

} // namespace

qint64 responseSize(Http* http, int status)
{
    if (status == 200 && http->header(WINHTTP_QUERY_CONTENT_RANGE).isEmpty())
        return contentLength(http);
    const auto size = status == 206 ? rangeSize(http, 0, 1) : -1;
    return size > 0 ? size : -2;
}

bool browserResponse(Http* http, bool video)
{
    const auto type = http->header(WINHTTP_QUERY_CONTENT_TYPE).section(u';', 0, 0).trimmed().toLower();
    const auto encoding = http->header(WINHTTP_QUERY_CONTENT_ENCODING).toLower();
    if ((!encoding.isEmpty() && encoding != u"identity") || type.contains(u"html") || type.contains(u"json")
        || type.contains(u"mpegurl") || type == u"application/dash+xml")
        return false;
    return !video || type.isEmpty() || type.startsWith(u"video/") || type == u"application/octet-stream"
        || type == u"application/mp4" || type == u"application/ogg";
}

QUrl parseLink(const QString& text)
{
    const QString input = text.trimmed();
    if (input.size() > 8192 || input.contains(u'\\') || input.contains(QChar::Null))
        return {};
    QUrl url(input, QUrl::StrictMode);
    if (!url.isValid() || (url.scheme() != u"https" && url.scheme() != u"http") || url.host().isEmpty()
        || url.authority().contains(u'@') || url.port() == 0)
        return {};
    url.setFragment({});
    return url;
}

QString fileName(const QUrl& url, const QString& disposition)
{
    static const QRegularExpression encoded(uR"((?:^|;)\s*filename\*\s*=\s*UTF-8'[^']*'([^;]+))"_s, QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression plain(uR"rx((?:^|;)\s*filename\s*=\s*(?:"([^"]+)"|([^;]+)))rx"_s, QRegularExpression::CaseInsensitiveOption);
    const auto utf8 = encoded.match(disposition);
    if (utf8.hasMatch())
        return safeName(QUrl::fromPercentEncoding(utf8.captured(1).trimmed().toUtf8()));
    const auto simple = plain.match(disposition);
    if (simple.hasMatch())
        return safeName(simple.captured(1) + simple.captured(2));
    return safeName(url.fileName(QUrl::FullyDecoded));
}

Transfer::Transfer(const QUrl& link, const QString& directory, QObject* parent)
    : QObject(parent), id(QUuid::createUuid().toString(QUuid::WithoutBraces)), url(link), folder(directory), name(fileName(url))
{
    m_tuner.setInterval(500);
    m_tuner.setTimerType(Qt::PreciseTimer);
    connect(&m_tuner, &QTimer::timeout, this, &Transfer::tune);
    m_backoff.setSingleShot(true);
    connect(&m_backoff, &QTimer::timeout, this, [this] { request(Probe); });
}

Transfer::~Transfer()
{
    stopRequests();
    closePart();
}

QString Transfer::partPath() const
{
    return QDir::toNativeSeparators(QDir(folder).filePath(u".winshun-%1.part"_s.arg(id)));
}

bool Transfer::validSegments() const
{
    if (total <= 0 || m_segments.empty() || m_segments.size() > maxRanges || !resumable() || m_fileId.isEmpty())
        return false;
    qint64 start = 0;
    for (const auto& segment : m_segments) {
        if (segment.end <= start || segment.next < start || segment.next > segment.end || segment.end > total)
            return false;
        start = segment.end;
    }
    return start == total;
}

QJsonObject Transfer::save() const
{
    QJsonObject saved {{u"id"_s, id}, {u"folder"_s, folder}, {u"name"_s, name}, {u"total"_s, total}, {u"done"_s, state == Done}};
    if (state == Done)
        return saved; // finished links (possibly signed) are no longer needed
    saved.insert(u"url"_s, url.toString(QUrl::FullyEncoded));
    saved.insert(u"fileId"_s, m_fileId);
    if (browserSize >= -1) {
        saved.insert(u"browserSize"_s, browserSize);
        saved.insert(u"video"_s, video);
    }
    if (validSegments()) {
        QJsonArray ranges;
        for (const auto& segment : m_segments)
            ranges.append(QJsonArray {segment.next, segment.end});
        saved.insert(u"ranges"_s, ranges);
        saved.insert(u"validator"_s, m_validator);
    }
    return saved;
}

Transfer* Transfer::restore(const QJsonObject& saved, QObject* parent)
{
    const auto link = parseLink(saved.value(u"url"_s).toString());
    const auto dir = saved.value(u"folder"_s).toString();
    const auto key = saved.value(u"id"_s).toString();
    const bool done = saved.value(u"done"_s).toBool();
    if ((!done && link.isEmpty()) || !QDir::isAbsolutePath(dir) || QUuid(key).isNull() || QUuid(key).toString(QUuid::WithoutBraces) != key)
        return nullptr;
    auto* job = new Transfer(link, dir, parent);
    job->state = done ? Done : Paused;
    job->id = key;
    job->name = safeName(saved.value(u"name"_s).toString());
    job->total = saved.value(u"total"_s).toInteger(-1);
    job->m_fileId = saved.value(u"fileId"_s).toString();
    job->browserSize = saved.value(u"browserSize"_s).toInteger(-2);
    job->video = saved.value(u"video"_s).toBool();
    job->m_validator = saved.value(u"validator"_s).toString();
    for (const auto item : saved.value(u"ranges"_s).toArray()) {
        const auto pair = item.toArray();
        job->m_segments.push_back({pair.at(0).toInteger(-1), pair.at(1).toInteger(-1)});
    }
    if (done) {
        job->received = job->total;
    } else if (job->validSegments()) {
        job->received = job->total;
        for (const auto& segment : job->m_segments)
            job->received -= segment.end - segment.next;
    } else {
        job->m_segments.clear();
        job->m_validator.clear();
    }
    return job;
}

bool Transfer::openPart()
{
    const auto path = partPath();
    // An existing file is usable only when the queue has its exact identity.
    // Never truncate or remove an unrelated file, symlink or hard link.
    const bool existing = !m_fileId.isEmpty();
    HANDLE file = CreateFileW(qUtf16Printable(path), GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE, FILE_SHARE_READ,
        nullptr, existing ? OPEN_EXISTING : CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE && existing && GetLastError() == ERROR_FILE_NOT_FOUND) {
        // The user may have removed the partial file between sessions.
        m_fileId.clear();
        m_segments.clear();
        m_validator.clear();
        received = 0;
        return openPart();
    }
    if (file == INVALID_HANDLE_VALUE)
        return false;
    BY_HANDLE_FILE_INFORMATION info {};
    if (!GetFileInformationByHandle(file, &info) || info.nNumberOfLinks != 1
        || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
        CloseHandle(file);
        return false;
    }
    const auto identity = u"%1-%2-%3"_s.arg(info.dwVolumeSerialNumber).arg(info.nFileIndexHigh).arg(info.nFileIndexLow);
    if (existing && m_fileId != identity) {
        CloseHandle(file);
        return false;
    }
    m_fileId = identity;
    m_file = file;
    const auto size = (qint64(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    if (size != total) {
        m_segments.clear();
        m_validator.clear();
        received = 0;
    }
    return true;
}

void Transfer::closePart()
{
    if (m_file)
        CloseHandle(std::exchange(m_file, nullptr));
}

bool Transfer::resetFile()
{
    received = m_sample = speed = 0;
    m_segments.clear();
    m_validator.clear();
    FILE_END_OF_FILE_INFO end {};
    if (!SetFileInformationByHandle(m_file, FileEndOfFileInfo, &end, sizeof end))
        return false;
    end.EndOfFile.QuadPart = std::max<qint64>(total, 0);
    return SetFileInformationByHandle(m_file, FileEndOfFileInfo, &end, sizeof end);
}

void Transfer::start(int connections, bool chinese)
{
    zh = chinese;
    m_proxy = Proxy::current;
    state = Running;
    error.clear();
    m_limit = std::clamp(connections, 1, 32);
    m_target = std::min(m_limit, 4);
    m_rebuilds = 0;
    m_retries = 0;
    if (!openPart())
        return fail(zh ? u"无法写入目录，或临时文件已变更"_s : u"Cannot write to folder or partial file has changed"_s);
    m_sample = received;
    m_clock.start();
    request(Probe);
}

void Transfer::request(Mode mode, Segment* part)
{
    auto* http = new Http(this, m_proxy);
    m_requests.append(http);
    QString range;
    if (mode == Probe)
        range = u"0-0"_s;
    if (part) {
        part->owner = http;
        part->requestedEnd = part->end;
        part->sampled = part->next;
        part->slowTicks = 0;
        part->validated = false;
        range = u"%1-%2"_s.arg(part->next).arg(part->end - 1);
    }
    connect(http, &Http::headers, this, [=, this](int status) { onHeaders(http, mode, part, status); });
    connect(http, &Http::data, this, [this, http, part](QByteArrayView bytes) { onData(http, part, bytes); });
    connect(http, &Http::finished, this, [=, this](DWORD code) { onEnd(http, part, code); });
    http->get(url, range, mode == Range ? m_validator : QString());
}

void Transfer::onHeaders(Http* http, Mode mode, Segment* part, int status)
{
    if ((mode == Probe && (status == 400 || status == 416)) || (mode == Range && (status == 200 || status == 416))) {
        stopRequests();
        return request(Full);
    }
    if (status != 200 && status != 206) {
        if (status == 429 || status == 503)
            m_limit = m_target = std::max(1, m_target / 2);
        const auto reason = u"HTTP %1"_s.arg(status);
        return status == 408 || status == 429 || status >= 500 ? retry(reason) : fail(reason);
    }
    const auto encoding = http->header(WINHTTP_QUERY_CONTENT_ENCODING);
    if (!encoding.isEmpty() && encoding.compare(u"identity", Qt::CaseInsensitive) != 0)
        return fail(zh ? u"服务器未返回原始文件"_s : u"Unexpected content encoding"_s);
    if (browserSize >= -1 && (!browserResponse(http, video)
        || (mode != Range && browserSize >= 0 && responseSize(http, status) != browserSize)))
        return fail(zh ? u"服务器返回的文件与浏览器下载不符"_s : u"File differs from the browser download"_s);
    if (mode != Range) {
        name = fileName(url, http->header(WINHTTP_QUERY_CONTENT_DISPOSITION));
        if (video && QFileInfo(name).suffix().isEmpty()) {
            const auto mime = http->header(WINHTTP_QUERY_CONTENT_TYPE).section(u';', 0, 0).trimmed().toLower();
            if (mime == u"video/mp4" || mime == u"application/mp4")
                name = safeName(name + u".mp4"_s);
            else if (mime == u"video/webm")
                name = safeName(name + u".webm"_s);
        }
    }
    if (status == 200) {
        total = contentLength(http);
        if (total < -1 || !http->header(WINHTTP_QUERY_CONTENT_RANGE).isEmpty())
            return fail(zh ? u"文件长度无效"_s : u"Invalid file length"_s);
        if (!resetFile())
            return fail(zh ? u"无法分配磁盘空间"_s : u"Cannot allocate disk space"_s);
        m_segments.push_back({0, total});
        return; // A server ignoring Range has already sent us the full stream.
    }
    const QString version = validator(http);
    if (mode == Range) {
        if (version != m_validator || rangeSize(http, part->next, part->requestedEnd) != total)
            return fail(zh ? u"文件版本或分段范围已变化，请重试"_s : u"File version or byte range changed. Retry."_s);
        part->validated = true;
        return;
    }
    const auto size = rangeSize(http, 0, 1);
    if (mode != Probe || size <= 0)
        return fail(zh ? u"服务器返回了错误的分段"_s : u"Invalid partial response"_s);
    stopRequests();
    if (version.isEmpty())
        return request(Full); // Without a validator the resource could change between GETs.
    if (total != size || m_validator != version || !validSegments()) {
        total = size;
        if (!resetFile())
            return fail(zh ? u"磁盘空间不足或无法写入"_s : u"Not enough disk space or cannot write"_s);
        m_validator = version;
        const int count = int(std::clamp<qint64>(total / (256 * 1024), 1, m_target));
        const auto chunk = total / count;
        for (int i = 0; i < count; ++i)
            m_segments.push_back({i * chunk, i + 1 == count ? total : (i + 1) * chunk});
    }
    if (received == total)
        return publish();
    m_tuneSample = received;
    m_baseline = m_stableTicks = 0;
    m_tuner.start();
    fillConnections();
}

void Transfer::fillConnections()
{
    // Always use unassigned ranges (including a resumed queue) before
    // borrowing work from a connection that is still making progress.
    for (auto& part : m_segments) {
        if (connections() >= m_target)
            return;
        if (!part.owner && part.next < part.end) {
            request(Range, &part);
            if (state != Running || m_backoff.isActive())
                return;
        }
    }
    while (connections() < m_target && m_segments.size() < maxRanges) {
        auto donor = m_segments.end();
        qint64 largest = 0;
        for (auto i = m_segments.begin(); i != m_segments.end(); ++i) {
            if (i->owner && i->validated && i->end - i->next > largest) {
                donor = i;
                largest = i->end - i->next;
            }
        }
        if (largest < 1024 * 1024)
            return; // keep short tails on their existing connection
        const auto split = donor->next + largest / 2;
        auto tail = m_segments.insert(std::next(donor), Segment {split, donor->end});
        donor->end = split;
        request(Range, &*tail);
        if (state != Running || m_backoff.isActive())
            return;
    }
}

void Transfer::retire(Segment& part)
{
    auto* http = std::exchange(part.owner, nullptr);
    http->cancel();
    m_requests.removeOne(http);
    http->deleteLater();
}

void Transfer::tune()
{
    const auto bytes = received - std::exchange(m_tuneSample, received);
    qint64 fastest = 0;
    for (const auto& part : m_segments)
        if (part.owner)
            fastest = std::max(fastest, part.next - part.sampled);

    Segment* lagging = nullptr;
    for (auto& part : m_segments) {
        if (!part.owner)
            continue;
        const auto delta = part.next - std::exchange(part.sampled, part.next);
        const bool slow = !delta || (fastest >= 32768 && delta < fastest / 4);
        part.slowTicks = slow ? part.slowTicks + 1 : 0;
        if (part.next < part.end && part.slowTicks >= (fastest ? 3 : 6))
            lagging = &part;
    }
    // Retry only the unread suffix. Bound speculative reconnects on hosts
    // where every connection is slow and the ordinary timeout is preferable.
    if (lagging && m_rebuilds < 2) {
        ++m_rebuilds;
        retire(*lagging);
        request(Range, lagging);
        return;
    }

    if (connections() < m_target || bytes < 65536 || total - received < m_target * 1024LL * 1024)
        return;
    // Compare aggregate throughput to the previous window. Require two
    // flat samples before backing down, to absorb new connection latency.
    if (m_baseline && bytes < m_baseline + m_baseline / 6) {
        if (++m_stableTicks < 2)
            return;
        m_limit = m_target = std::max(1, m_target / 2);
        m_baseline = 0;
        for (auto i = m_segments.rbegin(); i != m_segments.rend() && connections() > m_target; ++i)
            if (i->owner)
                retire(*i);
        return;
    }
    m_stableTicks = 0;
    m_baseline = 0;
    if (m_target < m_limit) {
        m_baseline = bytes;
        m_target = std::min(m_limit, m_target * 2);
        fillConnections();
        m_target = std::max(1, connections());
    }
}

void Transfer::onData(Http* http, Segment* part, QByteArrayView bytes)
{
    auto& segment = part ? *part : m_segments.front();
    const auto expected = part ? part->requestedEnd : segment.end;
    if (expected >= 0 && bytes.size() > expected - segment.next)
        return fail(zh ? u"数据超出声明的长度"_s : u"Response exceeded its declared length"_s);
    // The original request may still send bytes assigned to a new worker.
    const bool shortened = part && part->end < expected;
    if (shortened && bytes.size() > segment.end - segment.next)
        bytes = bytes.first(segment.end - segment.next);
    OVERLAPPED at {};
    at.Offset = DWORD(segment.next);
    at.OffsetHigh = DWORD(segment.next >> 32);
    DWORD written = 0;
    if (!WriteFile(m_file, bytes.data(), DWORD(bytes.size()), &written, &at) || written != bytes.size())
        return fail(zh ? u"写入失败，请检查剩余空间"_s : u"Write failed. Check free space."_s);
    segment.next += written;
    received += written;
    if (shortened && segment.next == segment.end) {
        http->cancel();
        onEnd(http, part, 0);
    }
}

void Transfer::onEnd(Http* http, Segment* part, DWORD code)
{
    if (part)
        part->owner = nullptr;
    m_requests.removeOne(http);
    http->deleteLater();
    if (code == ERROR_WINHTTP_SECURE_FAILURE)
        return fail(zh ? u"HTTPS 证书验证失败"_s : u"HTTPS certificate verification failed"_s);
    if (code)
        return retry((zh ? u"网络错误 %1"_s : u"Network error %1"_s).arg(code));
    const auto& segment = part ? *part : m_segments.front();
    if (segment.end >= 0 && segment.next != segment.end)
        return retry(zh ? u"连接中断，文件不完整"_s : u"Connection closed early"_s);
    if (!part) {
        total = received;
    } else {
        fillConnections();
    }
    if (m_requests.isEmpty() && state == Running && !m_backoff.isActive())
        publish();
}

void Transfer::stopRequests()
{
    m_tuner.stop();
    for (auto& part : m_segments)
        part.owner = nullptr;
    m_backoff.stop();
    for (auto* request : std::as_const(m_requests)) {
        request->cancel();
        request->deleteLater();
    }
    m_requests.clear();
}

void Transfer::retry(const QString& reason)
{
    if (++m_retries > 2)
        return fail(reason);
    stopRequests();
    m_backoff.start(1000 * m_retries);
}

void Transfer::fail(const QString& message)
{
    pause();
    state = Failed;
    error = message;
    emit changed();
}

void Transfer::pause()
{
    stopRequests();
    closePart();
    speed = 0;
    state = Paused;
}

bool Transfer::discard()
{
    if (state == Done || m_fileId.isEmpty() || !QFileInfo::exists(partPath()))
        return true;
    if (state == Running || !openPart())
        return false;
    FILE_DISPOSITION_INFO remove {TRUE};
    const bool ok = SetFileInformationByHandle(m_file, FileDispositionInfo, &remove, sizeof remove);
    closePart();
    return ok;
}

void Transfer::sample()
{
    const auto elapsed = m_clock.restart();
    speed = elapsed > 0 ? std::max<qint64>(0, received - m_sample) * 1000 / elapsed : 0;
    m_sample = received;
}

void Transfer::publish()
{
    if (received != total || !FlushFileBuffers(m_file))
        return fail(zh ? u"文件未能完整写入"_s : u"Could not finish writing the file"_s);
    // Tag internet downloads on filesystems supporting alternate streams.
    const auto zone = partPath() + u":Zone.Identifier"_s;
    HANDLE stream = CreateFileW(qUtf16Printable(zone), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (stream != INVALID_HANDLE_VALUE) {
        constexpr char mark[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
        DWORD written = 0;
        const bool tagged = WriteFile(stream, mark, sizeof mark - 1, &written, nullptr) && written == sizeof mark - 1;
        CloseHandle(stream);
        if (!tagged)
            return fail(zh ? u"无法标记下载来源"_s : u"Could not mark the file's origin"_s);
    }
    // Rename by handle with ReplaceIfExists=false, including when another
    // download or an external program wins the race for the same name.
    const qsizetype dot = name.lastIndexOf(u'.');
    const QString base = dot > 0 ? name.left(dot) : name;
    const QString suffix = dot > 0 ? name.mid(dot) : QString();
    for (int n = 0; n < 10000; ++n) {
        const QString candidate = n ? base + u" (%1)"_s.arg(n) + suffix : name;
        const auto path = QDir::toNativeSeparators(QDir(folder).filePath(candidate));
        QByteArray buffer(sizeof(FILE_RENAME_INFO) + path.size() * sizeof(wchar_t), '\0');
        auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
        rename->FileNameLength = DWORD(path.toWCharArray(rename->FileName) * sizeof(wchar_t));
        if (SetFileInformationByHandle(m_file, FileRenameInfo, rename, DWORD(buffer.size()))) {
            closePart();
            name = candidate;
            m_tuner.stop();
            state = Done;
            speed = 0;
            url.clear();
            m_segments.clear();
            m_validator.clear();
            emit changed();
            return;
        }
        const DWORD code = GetLastError();
        if (code != ERROR_ALREADY_EXISTS && code != ERROR_FILE_EXISTS)
            break;
    }
    fail(zh ? u"无法保存到目标文件夹"_s : u"Cannot save in the destination folder"_s);
}

} // namespace downloads
