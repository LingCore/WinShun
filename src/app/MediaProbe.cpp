#include "MediaProbe.h"

#include <QFile>
#include <QIODevice>
#include <QBuffer>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <cstdint>

using namespace Qt::StringLiterals;

namespace ws::media {

namespace {

constexpr qint64 kMaxMoovRead = 4 * 1024 * 1024; // 4 MiB cap on moov metadata scan
constexpr qint64 kMaxWavHeaderRead = 64 * 1024;
constexpr int kMaxBoxDepth = 10;

quint32 be32(const uchar* p)
{
    return (static_cast<quint32>(p[0]) << 24) | (static_cast<quint32>(p[1]) << 16)
        | (static_cast<quint32>(p[2]) << 8) | static_cast<quint32>(p[3]);
}

quint64 be64(const uchar* p)
{
    return (static_cast<quint64>(be32(p)) << 32) | be32(p + 4);
}

quint16 le16(const uchar* p)
{
    return static_cast<quint16>(p[0]) | (static_cast<quint16>(p[1]) << 8);
}

quint32 le32(const uchar* p)
{
    return static_cast<quint32>(p[0]) | (static_cast<quint32>(p[1]) << 8)
        | (static_cast<quint32>(p[2]) << 16) | (static_cast<quint32>(p[3]) << 24);
}

QString fourccString(const uchar* p)
{
    QString s;
    s.reserve(4);
    for (int i = 0; i < 4; ++i) {
        const uchar c = p[i];
        if (c >= 0x20 && c <= 0x7E)
            s.append(QLatin1Char(static_cast<char>(c)));
    }
    return s.trimmed();
}

bool isVideoFourcc(const QString& cc)
{
    static const std::array<QLatin1StringView, 16> kVideo {
        QLatin1StringView("hvc1"), QLatin1StringView("hev1"), QLatin1StringView("dvh1"), QLatin1StringView("dvhe"),
        QLatin1StringView("avc1"), QLatin1StringView("avc3"), QLatin1StringView("av01"), QLatin1StringView("vp09"),
        QLatin1StringView("vp08"), QLatin1StringView("apch"), QLatin1StringView("apcn"), QLatin1StringView("apcs"),
        QLatin1StringView("apco"), QLatin1StringView("ap4h"), QLatin1StringView("ap4x"), QLatin1StringView("mp4v"),
    };
    return std::ranges::any_of(kVideo, [&](QLatin1StringView v) { return cc == v; });
}

bool isAudioFourcc(const QString& cc)
{
    static const std::array<QLatin1StringView, 16> kAudio {
        QLatin1StringView("mp4a"), QLatin1StringView("twos"), QLatin1StringView("sowt"), QLatin1StringView("ipcm"),
        QLatin1StringView("lpcm"), QLatin1StringView("in24"), QLatin1StringView("in32"), QLatin1StringView("fl32"),
        QLatin1StringView("fl64"), QLatin1StringView("raw"),  QLatin1StringView("ac-3"), QLatin1StringView("ec-3"),
        QLatin1StringView("fLaC"), QLatin1StringView("Opus"), QLatin1StringView("alac"), QLatin1StringView("ulaw"),
    };
    return std::ranges::any_of(kAudio, [&](QLatin1StringView v) { return cc == v; });
}

void parseHvcC(const uchar* data, qsizetype len, ProbeInfo& info)
{
    // ISO/IEC 14496-15 HEVCDecoderConfigurationRecord: at least 23 bytes.
    if (len < 23 || data[0] != 1)
        return;
    const int chroma = data[16] & 0x03;
    const int depth = 8 + (data[17] & 0x07);
    if (chroma >= 1 && chroma <= 3)
        info.chromaFormat = chroma;
    if (depth >= 8 && depth <= 16)
        info.bitDepth = depth;
}

void parseStsd(const uchar* data, qsizetype len, ProbeInfo& info)
{
    // FullBox: version(1) + flags(3) + entry_count(4) = 8 bytes
    if (len < 16)
        return;
    const quint32 count = std::min<quint32>(be32(data + 4), 16);
    qsizetype pos = 8;
    for (quint32 i = 0; i < count && pos + 8 <= len; ++i) {
        const quint32 entrySize = be32(data + pos);
        if (entrySize < 8 || pos + static_cast<qsizetype>(entrySize) > len)
            break;
        const QString cc = fourccString(data + pos + 4);
        if (isVideoFourcc(cc)) {
            if (info.videoCodec.isEmpty())
                info.videoCodec = cc;
            // VisualSampleEntry has 78 bytes of fixed fields after the 8-byte box header.
            if ((cc == u"hvc1" || cc == u"hev1" || cc == u"dvh1" || cc == u"dvhe") && entrySize > 86) {
                qsizetype sub = pos + 86;
                const qsizetype entryEnd = pos + static_cast<qsizetype>(entrySize);
                while (sub + 8 <= entryEnd) {
                    const quint32 subSize = be32(data + sub);
                    if (subSize < 8 || sub + static_cast<qsizetype>(subSize) > entryEnd)
                        break;
                    if (std::memcmp(data + sub + 4, "hvcC", 4) == 0) {
                        parseHvcC(data + sub + 8, static_cast<qsizetype>(subSize) - 8, info);
                        break;
                    }
                    sub += static_cast<qsizetype>(subSize);
                }
            }
        } else if (isAudioFourcc(cc)) {
            if (info.audioCodec.isEmpty())
                info.audioCodec = cc;
        }
        pos += static_cast<qsizetype>(entrySize);
    }
}

void scanBoxes(const uchar* data, qsizetype len, int depth, ProbeInfo& info)
{
    if (depth > kMaxBoxDepth)
        return;
    qsizetype pos = 0;
    while (pos + 8 <= len) {
        quint64 size = be32(data + pos);
        qsizetype header = 8;
        if (size == 1) {
            if (pos + 16 > len)
                break;
            size = be64(data + pos + 8);
            header = 16;
        } else if (size == 0) {
            size = static_cast<quint64>(len - pos);
        }
        if (size < static_cast<quint64>(header) || size > static_cast<quint64>(len - pos))
            break;
        const uchar* type = data + pos + 4;
        const uchar* payload = data + pos + header;
        const qsizetype payloadLen = static_cast<qsizetype>(size) - header;

        if (std::memcmp(type, "stsd", 4) == 0) {
            parseStsd(payload, payloadLen, info);
        } else if (std::memcmp(type, "hdlr", 4) == 0 && payloadLen >= 12 && std::memcmp(payload + 8, "soun", 4) == 0) {
            info.audioHandler = true;
        } else if (std::memcmp(type, "trak", 4) == 0 || std::memcmp(type, "mdia", 4) == 0
            || std::memcmp(type, "minf", 4) == 0 || std::memcmp(type, "stbl", 4) == 0) {
            scanBoxes(payload, payloadLen, depth + 1, info);
        }
        pos += static_cast<qsizetype>(size);
    }
}

void parseFtyp(const uchar* data, qsizetype len, ProbeInfo& info)
{
    if (len < 8)
        return;
    info.validHeader = true;
    const QString major = fourccString(data);
    info.brand = major;
    info.container = (major == u"qt") ? u"mov"_s : u"mp4"_s;
    // Compatible brands start at offset 8 (4 bytes each); prefer recognizing XAVC.
    for (qsizetype off = 8; off + 4 <= len; off += 4) {
        if (std::memcmp(data + off, "XAVC", 4) == 0) {
            info.brand = u"XAVC"_s;
            break;
        }
    }
}

void probeIsoBmff(QIODevice& dev, ProbeInfo& info)
{
    const qint64 total = dev.size();
    qint64 pos = 0;
    int topBoxes = 0;
    while (pos + 8 <= total && topBoxes < 64) {
        ++topBoxes;
        if (!dev.seek(pos))
            break;
        uchar hdr[16] {};
        const qint64 got = dev.read(reinterpret_cast<char*>(hdr), 16);
        if (got < 8)
            break;
        quint64 size = be32(hdr);
        qint64 header = 8;
        if (size == 1) {
            if (got < 16)
                break;
            size = be64(hdr + 8);
            header = 16;
        } else if (size == 0) {
            size = static_cast<quint64>(total - pos);
        }
        if (size < static_cast<quint64>(header) || size > static_cast<quint64>(total - pos))
            break;
        const uchar* type = hdr + 4;
        const qint64 payloadSize = static_cast<qint64>(size) - header;

        if (std::memcmp(type, "ftyp", 4) == 0 && payloadSize <= 1024) {
            if (dev.seek(pos + header)) {
                const QByteArray buf = dev.read(payloadSize);
                parseFtyp(reinterpret_cast<const uchar*>(buf.constData()), buf.size(), info);
            }
        } else if (std::memcmp(type, "moov", 4) == 0) {
            info.validHeader = true;
            if (info.container.isEmpty())
                info.container = u"mp4"_s;
            const qint64 toRead = std::min(payloadSize, kMaxMoovRead);
            if (dev.seek(pos + header)) {
                const QByteArray buf = dev.read(toRead);
                scanBoxes(reinterpret_cast<const uchar*>(buf.constData()), buf.size(), 0, info);
                info.scannedTracks = buf.size() == payloadSize && !info.videoCodec.isEmpty();
            }
            break; // moov found and parsed
        }
        pos += static_cast<qint64>(size);
    }
}

void probeWav(QIODevice& dev, ProbeInfo& info)
{
    if (!dev.seek(0))
        return;
    const QByteArray buf = dev.read(std::min(dev.size(), kMaxWavHeaderRead));
    if (buf.size() < 12)
        return;
    const auto* d = reinterpret_cast<const uchar*>(buf.constData());
    if ((std::memcmp(d, "RIFF", 4) != 0 && std::memcmp(d, "RF64", 4) != 0) || std::memcmp(d + 8, "WAVE", 4) != 0)
        return;
    info.validHeader = true;
    info.container = u"wav"_s;
    qsizetype pos = 12;
    while (pos + 8 <= buf.size()) {
        const quint32 chunkSize = le32(d + pos + 4);
        if (std::memcmp(d + pos, "fmt ", 4) == 0 && pos + 8 + 16 <= buf.size()) {
            const uchar* fmt = d + pos + 8;
            const quint16 tag = le16(fmt);
            info.audioChannels = le16(fmt + 2);
            info.audioBits = le16(fmt + 14);
            if (tag == 1)
                info.audioCodec = u"pcm"_s;
            else if (tag == 3)
                info.audioCodec = u"ieee_float"_s;
            else if (tag == 0xFFFE)
                info.audioCodec = u"extensible"_s;
            else
                info.audioCodec = u"wav_%1"_s.arg(tag, 0, 16);
            break;
        }
        const qsizetype advance = 8 + static_cast<qsizetype>(chunkSize) + (chunkSize & 1u);
        if (advance <= 8 || pos + advance > buf.size())
            break;
        pos += advance;
    }
}

ProbeInfo probeDevice(QIODevice& dev)
{
    ProbeInfo info;
    if (dev.size() < 12)
        return info;
    uchar head[12] {};
    if (dev.read(reinterpret_cast<char*>(head), 12) < 12)
        return info;
    // Matroska / WebM EBML header
    if (head[0] == 0x1A && head[1] == 0x45 && head[2] == 0xDF && head[3] == 0xA3) {
        info.validHeader = true;
        info.container = u"mkv"_s;
        return info;
    }
    // RIFF / RF64 WAVE
    if ((std::memcmp(head, "RIFF", 4) == 0 || std::memcmp(head, "RF64", 4) == 0)
        && std::memcmp(head + 8, "WAVE", 4) == 0) {
        probeWav(dev, info);
        return info;
    }
    // ISO BMFF (MP4 / MOV / M4V / 3GP): first box is usually ftyp, moov, mdat, wide, free or skip.
    const uchar* box = head + 4;
    if (std::memcmp(box, "ftyp", 4) == 0 || std::memcmp(box, "moov", 4) == 0 || std::memcmp(box, "mdat", 4) == 0
        || std::memcmp(box, "wide", 4) == 0 || std::memcmp(box, "free", 4) == 0 || std::memcmp(box, "skip", 4) == 0) {
        probeIsoBmff(dev, info);
        return info;
    }
    return info;
}

} // namespace

bool ProbeInfo::isHevc() const
{
    return videoCodec == u"hvc1" || videoCodec == u"hev1" || videoCodec == u"dvh1" || videoCodec == u"dvhe";
}

bool ProbeInfo::isHighBitOr422() const
{
    return bitDepth >= 10 || chromaFormat >= 2;
}

bool ProbeInfo::isLpcmInMp4() const
{
    return audioCodec == u"twos" || audioCodec == u"ipcm" || audioCodec == u"sowt" || audioCodec == u"lpcm"
        || audioCodec == u"in24" || audioCodec == u"in32" || audioCodec == u"fl32" || audioCodec == u"fl64";
}

bool ProbeInfo::mayHaveAudioTrack() const
{
    // We inspect MP4/MOV track entries. For other containers (e.g. Opus
    // in TS), an empty codec tells us nothing about the presence of audio.
    return !scannedTracks || audioHandler || !audioCodec.isEmpty();
}

QString ProbeInfo::chromaLabel() const
{
    switch (chromaFormat) {
    case 1:
        return u"4:2:0"_s;
    case 2:
        return u"4:2:2"_s;
    case 3:
        return u"4:4:4"_s;
    default:
        return {};
    }
}

QString ProbeInfo::codecSummary() const
{
    QStringList parts;
    if (isHevc()) {
        QString v = u"H.265"_s;
        if (bitDepth >= 10)
            v += u" %1-bit"_s.arg(bitDepth);
        const QString ch = chromaLabel();
        if (!ch.isEmpty() && (bitDepth >= 10 || chromaFormat >= 2))
            v += u" "_s + ch;
        parts.append(v);
    } else if (videoCodec == u"av01") {
        parts.append(u"AV1"_s);
    } else if (videoCodec == u"vp09") {
        parts.append(u"VP9"_s);
    } else if (videoCodec.startsWith(u"ap")) {
        parts.append(u"ProRes"_s);
    } else if (videoCodec == u"avc1" || videoCodec == u"avc3") {
        parts.append(u"H.264"_s);
    }
    if (isLpcmInMp4()) {
        parts.append(u"LPCM"_s);
    } else if (container == u"wav" && (audioBits > 16 || audioCodec == u"ieee_float" || audioChannels > 2)) {
        QString a = u"WAV"_s;
        if (audioBits > 0)
            a += u" %1-bit"_s.arg(audioBits);
        if (audioCodec == u"ieee_float")
            a += u" Float"_s;
        parts.append(a);
    }
    return parts.join(u" + "_s);
}

ProbeInfo probeFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return probeDevice(file);
}

ProbeInfo probeBuffer(const QByteArray& bytes)
{
    QByteArray copy = bytes;
    QBuffer buffer(&copy);
    if (!buffer.open(QIODevice::ReadOnly))
        return {};
    return probeDevice(buffer);
}

} // namespace ws::media
