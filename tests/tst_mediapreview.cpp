#include "MediaDecoderClient.h"
#include "MediaProbe.h"
#include "Manifest.h"
#include "../src/media-plugin/Rotate.h"

#include <vector>

#include <QByteArray>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <numbers>

using namespace Qt::StringLiterals;

namespace {

QByteArray be32(quint32 v)
{
    QByteArray b(4, '\0');
    qToBigEndian(v, b.data());
    return b;
}

QByteArray le16(quint16 v)
{
    QByteArray b(2, '\0');
    qToLittleEndian(v, b.data());
    return b;
}

QByteArray le32(quint32 v)
{
    QByteArray b(4, '\0');
    qToLittleEndian(v, b.data());
    return b;
}

QByteArray mp4Box(const char type[4], const QByteArray& payload)
{
    return be32(static_cast<quint32>(8 + payload.size())) + QByteArray(type, 4) + payload;
}

QByteArray makeHvcC(int chromaFormat, int bitDepth)
{
    QByteArray p(23, '\0');
    p[0] = 1; // configurationVersion
    p[1] = static_cast<char>(chromaFormat >= 2 ? 4 : 1); // profile_idc (4 = RExt)
    p[16] = static_cast<char>(0xFC | (chromaFormat & 0x03));
    p[17] = static_cast<char>(0xF8 | ((bitDepth - 8) & 0x07));
    p[18] = static_cast<char>(0xF8 | ((bitDepth - 8) & 0x07));
    return mp4Box("hvcC", p);
}

QByteArray makeVisualEntry(const char fourcc[4], const QByteArray& childBoxes)
{
    QByteArray body(78, '\0'); // VisualSampleEntry fixed fields
    body += childBoxes;
    return mp4Box(fourcc, body);
}

QByteArray makeAudioEntry(const char fourcc[4])
{
    QByteArray body(28, '\0'); // AudioSampleEntry fixed fields
    return mp4Box(fourcc, body);
}

QByteArray makeStsd(const QByteArray& entry)
{
    QByteArray payload;
    payload += be32(0); // version + flags
    payload += be32(1); // entry_count
    payload += entry;
    return mp4Box("stsd", payload);
}

QByteArray wrapTrack(const QByteArray& stsd)
{
    return mp4Box("trak", mp4Box("mdia", mp4Box("minf", mp4Box("stbl", stsd))));
}

QByteArray makeSyntheticSonyXavcMp4()
{
    // Sony cameras write ftyp (with XAVC compatible brand), then large mdat, then moov at the end.
    const QByteArray ftyp = mp4Box("ftyp", QByteArray("mp42", 4) + be32(0) + QByteArray("mp42XAVC", 8));
    const QByteArray mdat = mp4Box("mdat", QByteArray(4096, '\x55'));
    const QByteArray vTrack = wrapTrack(makeStsd(makeVisualEntry("hvc1", makeHvcC(2, 10))));
    const QByteArray aTrack = wrapTrack(makeStsd(makeAudioEntry("twos")));
    const QByteArray moov = mp4Box("moov", vTrack + aTrack);
    return ftyp + mdat + moov;
}

QByteArray makeSyntheticStandardHevcMp4()
{
    const QByteArray ftyp = mp4Box("ftyp", QByteArray("isom", 4) + be32(0) + QByteArray("isommp41", 8));
    const QByteArray vTrack = wrapTrack(makeStsd(makeVisualEntry("hvc1", makeHvcC(1, 8))));
    const QByteArray aTrack = wrapTrack(makeStsd(makeAudioEntry("mp4a")));
    const QByteArray moov = mp4Box("moov", vTrack + aTrack);
    return ftyp + moov;
}

QByteArray makeFloat32Wav(double seconds, int sampleRate = 48000)
{
    const int channels = 2;
    const int frames = static_cast<int>(seconds * sampleRate);
    QByteArray pcm;
    pcm.resize(frames * channels * 4);
    auto* out = reinterpret_cast<float*>(pcm.data());
    for (int i = 0; i < frames; ++i) {
        const float s = static_cast<float>(0.25 * std::sin(2.0 * std::numbers::pi * 440.0 * i / sampleRate));
        out[i * 2] = s;
        out[i * 2 + 1] = s;
    }
    QByteArray fmt;
    fmt += le16(3); // WAVE_FORMAT_IEEE_FLOAT
    fmt += le16(channels);
    fmt += le32(sampleRate);
    fmt += le32(sampleRate * channels * 4);
    fmt += le16(channels * 4);
    fmt += le16(32);

    QByteArray body = QByteArray("WAVE", 4)
        + QByteArray("fmt ", 4) + le32(static_cast<quint32>(fmt.size())) + fmt
        + QByteArray("data", 4) + le32(static_cast<quint32>(pcm.size())) + pcm;
    return QByteArray("RIFF", 4) + le32(static_cast<quint32>(body.size())) + body;
}

} // namespace

class MediaPreviewTest : public QObject {
    Q_OBJECT

private slots:
    void rotatedFrames()
    {
        // Odd sizes span tile boundaries. Padding at both ends of the
        // conversion must stay out of the pixels.
        constexpr int w = 71, h = 37, pitch = w + 3;
        std::vector<std::uint32_t> src(pitch * h);
        for (std::size_t i = 0; i < src.size(); ++i)
            src[i] = std::uint32_t(i + 1);
        for (int angle : {90, 180, 270}) {
            const int width = angle == 180 ? w : h, height = angle == 180 ? h : w;
            const int stride = width + 5;
            std::vector<std::uint32_t> dst(stride * height);
            ws::mediadec::rotateBgra(reinterpret_cast<const std::uint8_t*>(src.data()), w, h, pitch * 4,
                reinterpret_cast<std::uint8_t*>(dst.data()), width, height, stride * 4, angle);
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    const int sx = angle == 90 ? y : angle == 180 ? w - 1 - x : w - 1 - y;
                    const int sy = angle == 90 ? h - 1 - x : angle == 180 ? h - 1 - y : x;
                    QCOMPARE(dst[y * stride + x], src[sy * pitch + sx]);
                }
                QCOMPARE(dst[y * stride + width], 0u);
            }
        }
    }
    void probeDetectsSonyXavc10Bit422Lpcm();
    void probeDetectsStandardHevcAndFloatWav();
    void videoWithoutWindowsAudio();
    void probeHandlesDamagedBytesSafely();
    void manifestIsValid();
    void decoderHandlesFloat32WavAndDamagedFile();
    void decoderHandlesRealSony10Bit422HevcLpcmMp4();
};

void MediaPreviewTest::probeDetectsSonyXavc10Bit422Lpcm()
{
    const QByteArray bytes = makeSyntheticSonyXavcMp4();
    const ws::media::ProbeInfo info = ws::media::probeBuffer(bytes);
    QVERIFY(info.validHeader);
    QCOMPARE(info.container, u"mp4"_s);
    QCOMPARE(info.brand, u"XAVC"_s);
    QVERIFY(info.isHevc());
    QVERIFY(info.isHighBitOr422());
    QCOMPARE(info.bitDepth, 10);
    QCOMPARE(info.chromaFormat, 2);
    QCOMPARE(info.chromaLabel(), u"4:2:2"_s);
    QVERIFY(info.isLpcmInMp4());
    QCOMPARE(info.codecSummary(), u"H.265 10-bit 4:2:2 + LPCM"_s);
}

void MediaPreviewTest::probeDetectsStandardHevcAndFloatWav()
{
    const ws::media::ProbeInfo hevc = ws::media::probeBuffer(makeSyntheticStandardHevcMp4());
    QVERIFY(hevc.validHeader);
    QVERIFY(hevc.isHevc());
    QVERIFY(!hevc.isHighBitOr422());
    QVERIFY(!hevc.isLpcmInMp4());
    QCOMPARE(hevc.bitDepth, 8);
    QCOMPARE(hevc.chromaFormat, 1);
    QCOMPARE(hevc.codecSummary(), u"H.265"_s);

    const ws::media::ProbeInfo wav = ws::media::probeBuffer(makeFloat32Wav(0.1));
    QVERIFY(wav.validHeader);
    QCOMPARE(wav.container, u"wav"_s);
    QCOMPARE(wav.audioCodec, u"ieee_float"_s);
    QCOMPARE(wav.audioBits, 32);
    QCOMPARE(wav.audioChannels, 2);
    QCOMPARE(wav.codecSummary(), u"WAV 32-bit Float"_s);
}

void MediaPreviewTest::videoWithoutWindowsAudio()
{
    const auto video = wrapTrack(makeStsd(makeVisualEntry("avc1", {})));
    const auto audio = wrapTrack(makeStsd(makeAudioEntry("alac")));
    const auto skipped = ws::media::probeBuffer(mp4Box("moov", video + audio));
    QCOMPARE(skipped.audioCodec, u"alac"_s);
    QVERIFY(skipped.mayHaveAudioTrack());
    QVERIFY(!ws::media::probeBuffer(mp4Box("moov", video)).mayHaveAudioTrack());
    const auto sound = mp4Box("hdlr", QByteArray(8, '\0') + "soun");
    QVERIFY(ws::media::probeBuffer(mp4Box("moov", video + mp4Box("trak", mp4Box("mdia", sound)))).mayHaveAudioTrack());
    QVERIFY(ws::media::probeBuffer(mp4Box("ftyp", QByteArray("isom", 4) + be32(0))).mayHaveAudioTrack());
    // No audio metadata from this probe for TS or MKV. Let the decoder check.
    QVERIFY(ws::media::probeBuffer(QByteArray(188, '\x47')).mayHaveAudioTrack());
    QVERIFY(ws::media::probeBuffer(QByteArray::fromHex("1a45dfa38000000000000000")).mayHaveAudioTrack());
}

void MediaPreviewTest::probeHandlesDamagedBytesSafely()
{
    const ws::media::ProbeInfo empty = ws::media::probeBuffer({});
    QVERIFY(!empty.validHeader);
    const ws::media::ProbeInfo junk = ws::media::probeBuffer(QByteArray("not a media file at all 1234567890"));
    QVERIFY(!junk.validHeader);
    QCOMPARE(junk.codecSummary(), QString());
}

void MediaPreviewTest::manifestIsValid()
{
    QFile file(QStringLiteral(WS_MEDIA_MANIFEST));
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.fileName()));
    QString error;
    const std::optional<ws::plugin::Manifest> manifest = ws::plugin::Manifest::parse(file.readAll(), &error);
    QVERIFY2(manifest.has_value(), qPrintable(error));
    QCOMPARE(manifest->id, u"winshun.media"_s);
    QVERIFY(manifest->runtime.has_value());
    QVERIFY(!manifest->resident());
}

void MediaPreviewTest::decoderHandlesFloat32WavAndDamagedFile()
{
    const QString helper = QStringLiteral(WS_MEDIA_HELPER_EXE);
    QVERIFY2(QFile::exists(helper), qPrintable(helper));

    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString wavPath = temp.filePath(u"tone32f.wav"_s);
    {
        QFile f(wavPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(makeFloat32Wav(0.8)), makeFloat32Wav(0.8).size());
    }

    std::atomic<bool> ready {false};
    std::atomic<bool> failed {false};
    ws::MediaDecoderClient::ReadyInfo readyInfo;
    std::mutex infoMutex;

    ws::MediaDecoderClient client;
    ws::MediaDecoderClient::Callbacks cb;
    cb.onReady = [&](const ws::MediaDecoderClient::ReadyInfo& info) {
        std::lock_guard lock(infoMutex);
        readyInfo = info;
        ready.store(true);
    };
    cb.onError = [&](const QString&, int, const QString&) { failed.store(true); };

    QString launchErr;
    QVERIFY2(client.start(helper, wavPath, QSize(640, 360), 0.0, true, std::move(cb), &launchErr), qPrintable(launchErr));
    QVERIFY(QTest::qWaitFor([&] { return ready.load() || failed.load(); }, 5000));
    QVERIFY(!failed.load());
    QVERIFY(ready.load());
    {
        std::lock_guard lock(infoMutex);
        QVERIFY(!readyInfo.hasVideo);
        QVERIFY(readyInfo.hasAudio);
        QVERIFY(readyInfo.duration > 0.5);
    }
    client.stop();

    // Damaged file reports an error cleanly and never hangs.
    const QString brokenPath = temp.filePath(u"damaged.mp4"_s);
    {
        QFile f(brokenPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("this is completely corrupted mp4 garbage");
    }
    std::atomic<bool> brokenReady {false};
    std::atomic<bool> brokenFailed {false};
    ws::MediaDecoderClient::Callbacks brokenCb;
    brokenCb.onReady = [&](const ws::MediaDecoderClient::ReadyInfo&) { brokenReady.store(true); };
    brokenCb.onError = [&](const QString&, int, const QString&) { brokenFailed.store(true); };
    QVERIFY(client.start(helper, brokenPath, QSize(320, 180), 0.0, true, std::move(brokenCb)));
    QVERIFY(QTest::qWaitFor([&] { return brokenFailed.load() || brokenReady.load(); }, 5000));
    QVERIFY(brokenFailed.load());
    QVERIFY(!brokenReady.load());
    client.stop();
}

void MediaPreviewTest::decoderHandlesRealSony10Bit422HevcLpcmMp4()
{
    const QString helper = QStringLiteral(WS_MEDIA_HELPER_EXE);
    QVERIFY2(QFile::exists(helper), qPrintable(helper));

    const QString ffmpeg = QStandardPaths::findExecutable(u"ffmpeg"_s);
    if (ffmpeg.isEmpty())
        QSKIP("ffmpeg.exe not on PATH; skipping live 10-bit 4:2:2 HEVC + LPCM encode/decode check");

    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString sonyMp4 = temp.filePath(u"sony_xavc_hs_10bit_422_lpcm.mp4"_s);

    // Encode a real 10-bit 4:2:2 HEVC (hvc1, yuv422p10le) + big-endian LPCM (pcm_s16be) MP4
    // matching Sony XAVC HS cameras' stream format.
    QProcess enc;
    enc.start(ffmpeg, {
        u"-y"_s, u"-v"_s, u"error"_s,
        u"-f"_s, u"lavfi"_s, u"-i"_s, u"testsrc2=size=320x180:rate=30:duration=1.2"_s,
        u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=frequency=440:sample_rate=48000:duration=1.2"_s,
        u"-c:v"_s, u"libx265"_s, u"-pix_fmt"_s, u"yuv422p10le"_s, u"-tag:v"_s, u"hvc1"_s,
        u"-x265-params"_s, u"log-level=error:keyint=15"_s,
        u"-c:a"_s, u"pcm_s16be"_s, u"-strict"_s, u"-2"_s,
        sonyMp4
    });
    QVERIFY2(enc.waitForFinished(30000) && enc.exitCode() == 0,
        qPrintable(QString::fromUtf8(enc.readAllStandardError())));

    // 1. Pure-C++ MediaProbe must identify 10-bit 4:2:2 H.265 + LPCM directly from the MP4 container.
    const ws::media::ProbeInfo probe = ws::media::probeFile(sonyMp4);
    QVERIFY(probe.validHeader);
    QVERIFY(probe.isHevc());
    QCOMPARE(probe.bitDepth, 10);
    QCOMPARE(probe.chromaFormat, 2);
    QVERIFY(probe.isHighBitOr422());
    QVERIFY(probe.isLpcmInMp4());
    QCOMPARE(probe.codecSummary(), u"H.265 10-bit 4:2:2 + LPCM"_s);

    // 2. WinShunMediaDecode.exe must decode both the 10-bit 4:2:2 HEVC video and LPCM audio cleanly.
    std::atomic<bool> ready {false};
    std::atomic<bool> failed {false};
    std::atomic<int> frameCount {0};
    QString errMsg;
    ws::MediaDecoderClient::ReadyInfo readyInfo;
    QImage lastFrame;
    double lastPts = -1.0;
    std::mutex dataMutex;

    ws::MediaDecoderClient client;
    ws::MediaDecoderClient::Callbacks cb;
    cb.onReady = [&](const ws::MediaDecoderClient::ReadyInfo& info) {
        std::lock_guard lock(dataMutex);
        readyInfo = info;
        ready.store(true);
    };
    cb.onFrame = [&](QImage frame, double pts) {
        std::lock_guard lock(dataMutex);
        lastFrame = std::move(frame);
        lastPts = pts;
        frameCount.fetch_add(1);
    };
    cb.onError = [&](const QString& stage, int code, const QString& detail) {
        std::lock_guard lock(dataMutex);
        errMsg = u"%1 (%2): %3"_s.arg(stage).arg(code).arg(detail);
        failed.store(true);
    };

    QString launchErr;
    QVERIFY2(client.start(helper, sonyMp4, QSize(320, 180), 0.0, true, std::move(cb), &launchErr), qPrintable(launchErr));
    QVERIFY2(QTest::qWaitFor([&] { return (ready.load() && frameCount.load() >= 1) || failed.load(); }, 8000),
        qPrintable(errMsg));
    QVERIFY2(!failed.load(), qPrintable(errMsg));

    {
        std::lock_guard lock(dataMutex);
        QVERIFY(readyInfo.hasVideo);
        QVERIFY(readyInfo.hasAudio);
        QCOMPARE(readyInfo.width, 320);
        QCOMPARE(readyInfo.height, 180);
        QVERIFY(readyInfo.duration > 0.8);
        QCOMPARE(readyInfo.videoCodec, u"hevc"_s);
        QCOMPARE(readyInfo.pixelFormat, u"yuv422p10le"_s);
        QVERIFY(readyInfo.audioCodec.startsWith(u"pcm"_s));
        QVERIFY(!lastFrame.isNull());
        QCOMPARE(lastFrame.size(), QSize(320, 180));
        // Verify real non-uniform image pixels (not blank/all-black).
        const QRgb p0 = lastFrame.pixel(20, 20);
        const QRgb p1 = lastFrame.pixel(160, 90);
        const QRgb p2 = lastFrame.pixel(280, 140);
        QVERIFY(p0 != p1 || p1 != p2);
    }

    // 3. Pause, seek, and resize while paused must emit a resized frame at the seeked position.
    client.setPlaying(false);
    const int beforeSeek = frameCount.load();
    client.seek(0.6);
    QVERIFY(QTest::qWaitFor([&] { return frameCount.load() > beforeSeek; }, 4000));
    {
        std::lock_guard lock(dataMutex);
        QVERIFY2(lastPts >= 0.35, qPrintable(QString::number(lastPts)));
    }

    const int beforeResize = frameCount.load();
    client.setTargetSize(QSize(160, 90));
    QVERIFY(QTest::qWaitFor([&] { return frameCount.load() > beforeResize; }, 4000));
    {
        std::lock_guard lock(dataMutex);
        QCOMPARE(lastFrame.size(), QSize(160, 90));
    }

    client.stop();
}

QTEST_GUILESS_MAIN(MediaPreviewTest)

#include "tst_mediapreview.moc"
