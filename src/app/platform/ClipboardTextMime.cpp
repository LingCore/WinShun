#include "ClipboardTextMime.h"

#include <QGuiApplication>
#include <QMetaType>
#include <QStringView>
#include <QVariant>
#include <QWindowsMimeConverter>

using namespace Qt::StringLiterals;

namespace ws::clipboardtext {

namespace {

// Far beyond any text a paste wants: a stream that never ends stops here.
constexpr qsizetype kMaxBytes = qsizetype(256) * 1024 * 1024;

QByteArray globalBytes(HGLOBAL global)
{
    if (!global)
        return {};
    const SIZE_T size = ::GlobalSize(global);
    if (size == 0 || size > SIZE_T(kMaxBytes))
        return {};
    const void* bytes = ::GlobalLock(global);
    if (!bytes)
        return {};
    QByteArray copy(static_cast<const char*>(bytes), qsizetype(size));
    ::GlobalUnlock(global);
    return copy;
}

QByteArray streamBytes(IStream* stream)
{
    if (!stream)
        return {};
    // To the start, as Qt does; a stream that only goes forward refuses,
    // and is read from where it is.
    stream->Seek(LARGE_INTEGER {}, STREAM_SEEK_SET, nullptr);
    QByteArray bytes;
    char buffer[16384];
    for (;;) {
        ULONG got = 0;
        const HRESULT hr = stream->Read(buffer, sizeof buffer, &got);
        if (FAILED(hr))
            break;
        if (got > 0) {
            if (bytes.size() + qsizetype(got) > kMaxBytes)
                return {};
            bytes.append(buffer, qsizetype(got));
        }
        if (hr == S_FALSE || got == 0)
            break;
    }
    return bytes;
}

QByteArray ask(IDataObject* data, CLIPFORMAT format, DWORD tymed)
{
    FORMATETC wanted {format, nullptr, DVASPECT_CONTENT, -1, tymed};
    STGMEDIUM medium {}; // TYMED_NULL: an answer that fills nothing in reads as nothing
    if (FAILED(data->GetData(&wanted, &medium)))
        return {};
    QByteArray bytes;
    if (medium.tymed == TYMED_HGLOBAL) // whichever was asked for
        bytes = globalBytes(medium.hGlobal);
    else if (medium.tymed == TYMED_ISTREAM)
        bytes = streamBytes(medium.pstm);
    ::ReleaseStgMedium(&medium);
    return bytes;
}

bool canGet(IDataObject* data, CLIPFORMAT format)
{
    FORMATETC wanted {format, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    if (data->QueryGetData(&wanted) == S_OK)
        return true;
    wanted.tymed = TYMED_ISTREAM;
    return data->QueryGetData(&wanted) == S_OK;
}

// UTF-16 up to its first NUL, or to the end when it has none; an odd last
// byte is no character.
QString unicodeText(const QByteArray& bytes)
{
    const QStringView all(reinterpret_cast<const char16_t*>(bytes.constData()), bytes.size() / 2);
    const qsizetype end = all.indexOf(QChar(u'\0'));
    QString text = (end < 0 ? all : all.first(end)).toString();
    text.replace("\r\n"_L1, "\n"_L1);
    return text;
}

// CF_TEXT is in the PC's ANSI code page, as Qt reads it, its CRs dropped as
// Qt drops them.
QString ansiText(const QByteArray& bytes)
{
    const qsizetype end = bytes.indexOf('\0');
    QByteArray line = end < 0 ? bytes : bytes.first(end);
    line.removeIf([](char c) { return c == '\r'; });
    return QString::fromLocal8Bit(line);
}

class TextReader final : public QWindowsMimeConverter {
public:
    bool canConvertToMime(const QString& mimeType, IDataObject* data) const override
    {
        return data && mimeType.startsWith(u"text/plain") && offered(data);
    }

    QVariant convertToMime(const QString& mimeType, IDataObject* data, QMetaType preferredType) const override
    {
        if (!canConvertToMime(mimeType, data))
            return {};
        QString text = read(data);
        if (preferredType.id() == QMetaType::QString)
            return text;
        return std::move(text).toUtf8();
    }

    // Writing stays Qt's own.
    bool canConvertFromMime(const FORMATETC&, const QMimeData*) const override { return false; }
    bool convertFromMime(const FORMATETC&, const QMimeData*, STGMEDIUM*) const override { return false; }
    QList<FORMATETC> formatsForMime(const QString&, const QMimeData*) const override { return {}; }
    QString mimeForFormat(const FORMATETC&) const override { return {}; }
};

} // namespace

void install()
{
    static bool installed = false;
    if (installed || QGuiApplication::platformName() != u"windows")
        return;
    installed = true;
    // Qt keeps it in its list to the end and frees none it did not make;
    // nor does anything here, so it outlives every paste.
    new TextReader;
}

bool offered(IDataObject* data)
{
    return canGet(data, CF_UNICODETEXT) || canGet(data, CF_TEXT);
}

QString read(IDataObject* data)
{
    const QString text = unicodeText(readFormat(data, CF_UNICODETEXT));
    if (!text.isEmpty())
        return text;
    return ansiText(readFormat(data, CF_TEXT));
}

QByteArray readFormat(IDataObject* data, CLIPFORMAT format)
{
    QByteArray bytes = ask(data, format, TYMED_HGLOBAL);
    if (bytes.isEmpty())
        bytes = ask(data, format, TYMED_ISTREAM); // some hand text over only as a stream
    return bytes;
}

} // namespace ws::clipboardtext
