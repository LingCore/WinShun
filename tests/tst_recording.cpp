#include "Recording.h"
#include "CursorArt.h"
#include "CursorTrail.h"
#include "GifExport.h"
#include "KeyStream.h"
#include "RecordingAudio.h"
#include "RecordingPointer.h"
#include "RecordingWorker.h"

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QImage>
#include <QImageReader>
#include <QPainter>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>

#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <thread>

using namespace Qt::StringLiterals;
using namespace ws::capture::recording;
using Microsoft::WRL::ComPtr;

namespace {

// A 440 Hz tone never moves further than this from one frame to the next
// (10000 × 2π × 440 / 48000 = 576): a larger step is a click.
constexpr int kToneStep = 620;

// A packet's time against its place, in frames: up to half a millisecond
// either way, the same for every run.
qint64 jitter(int packet)
{
    return qint64((quint32(packet) * 2654435761u >> 16) % 49) - 24;
}

// A device's tone through a track as the recorder runs it: packets of 10 ms,
// each due at timeOf(packet) and handed over `latency` frames after its last
// frame was due, and the file written up to a tenth of a second before now.
// The left channel of what is written.
std::vector<int> playTone(AudioTrack& track, int packets, const std::function<qint64(int)>& timeOf, qint64 latency = 0)
{
    std::vector<int> out;
    std::vector<qint16> pcm(480 * kAudioChannels);
    qint64 written = 0;
    const auto writeUntil = [&](qint64 target) {
        while (written < target) {
            const qint64 count = std::min<qint64>(480, target - written);
            std::vector<int> mixed(size_t(count) * kAudioChannels);
            track.mix(mixed, written);
            for (qint64 frame = 0; frame < count; ++frame) out.push_back(mixed[size_t(frame) * kAudioChannels]);
            written += count;
        }
    };
    for (int packet = 0; packet < packets; ++packet) {
        for (int frame = 0; frame < 480; ++frame)
            pcm[size_t(frame) * kAudioChannels] = pcm[size_t(frame) * kAudioChannels + 1]
                = qint16(std::lround(10000 * std::sin((qint64(packet) * 480 + frame) * 2 * 3.141592653589793 * 440 / kAudioRate)));
        const qint64 at = timeOf(packet);
        track.add(at, pcm.data(), 480, false);
        writeUntil(at + 480 + latency - kAudioRate / 10);
    }
    writeUntil(track.end());
    return out;
}

int largestStep(const std::vector<int>& samples, qint64 from)
{
    int step = 0;
    for (size_t i = size_t(from) + 1; i < samples.size(); ++i)
        step = std::max(step, std::abs(samples[i] - samples[i - 1]));
    return step;
}

// Every frame of an MP4 as 32-bit BGRX, top row first, with its time. On
// the caller's thread, which has COM.
HRESULT forEachFrame(const QString& path, const std::function<void(qint64 ms, const unsigned char* top, LONG pitch)>& frame)
{
    HRESULT hr = ::MFStartup(MF_VERSION);
    if (FAILED(hr)) return hr;
    const auto shutdown = qScopeGuard([] { ::MFShutdown(); });
    ComPtr<IMFAttributes> attributes;
    ::MFCreateAttributes(&attributes, 1);
    attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    ComPtr<IMFSourceReader> reader;
    hr = ::MFCreateSourceReaderFromURL(reinterpret_cast<const wchar_t*>(path.utf16()), attributes.Get(), &reader);
    if (FAILED(hr)) return hr;
    ComPtr<IMFMediaType> type;
    ::MFCreateMediaType(&type);
    type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    hr = reader->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, type.Get());
    if (FAILED(hr)) return hr;
    type.Reset();
    reader->GetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &type);
    UINT32 width = 0, height = 0;
    ::MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height);
    const LONG stride = LONG(::MFGetAttributeUINT32(type.Get(), MF_MT_DEFAULT_STRIDE, width * 4));
    for (int i = 0; i < 1000; ++i) {
        DWORD flags = 0;
        LONGLONG time = 0;
        ComPtr<IMFSample> sample;
        hr = reader->ReadSample(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &flags, &time, &sample);
        if (FAILED(hr)) return hr;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        if (!sample) continue;
        ComPtr<IMFMediaBuffer> buffer;
        sample->GetBufferByIndex(0, &buffer);
        ComPtr<IMF2DBuffer> twoD;
        BYTE* top = nullptr;
        LONG pitch = 0;
        if (SUCCEEDED(buffer.As(&twoD))) {
            hr = twoD->Lock2D(&top, &pitch);
            if (FAILED(hr)) return hr;
            frame(time / 10000, top, pitch);
            twoD->Unlock2D();
        } else {
            DWORD length = 0;
            hr = buffer->Lock(&top, nullptr, &length);
            if (FAILED(hr)) return hr;
            frame(time / 10000, stride < 0 ? top + qint64(height - 1) * -stride : top, stride);
            buffer->Unlock();
        }
    }
    return S_OK;
}

// The last frame of a sample()'s MP4 (`size` × `scale`), as a player shows
// it at the region's size: a doubled video halved again, each pixel the
// mean of its 2×2 block. Null where it does not decode.
QImage lastFrame(const QString& path, QSize size, int scale)
{
    QImage frame(size, QImage::Format_RGB32);
    HRESULT decoded = E_FAIL;
    std::jthread reader([&] {
        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(com)) return;
        const auto uninit = qScopeGuard([] { ::CoUninitialize(); });
        decoded = forEachFrame(path, [&](qint64, const unsigned char* top, LONG pitch) {
            for (int y = 0; y < size.height(); ++y) {
                auto* out = reinterpret_cast<QRgb*>(frame.scanLine(y));
                for (int x = 0; x < size.width(); ++x) {
                    int sum[3] {};
                    for (int dy = 0; dy < scale; ++dy)
                        for (int dx = 0; dx < scale; ++dx)
                            for (int c = 0; c < 3; ++c)
                                sum[c] += top[qint64(y * scale + dy) * pitch + (x * scale + dx) * 4 + c];
                    const int n = scale * scale;
                    out[x] = qRgb((sum[2] + n / 2) / n, (sum[1] + n / 2) / n, (sum[0] + n / 2) / n);
                }
            }
        });
    });
    reader.join();
    return SUCCEEDED(decoded) ? frame : QImage();
}

// The brightness (Y) plane of an MP4's last frame, `size` rows of its
// width, as the decoder gives it: nothing converted. Empty where it does
// not decode.
QByteArray lastLuma(const QString& path, QSize size)
{
    QByteArray luma;
    std::jthread reading([&] {
        if (FAILED(::CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return;
        const auto uninit = qScopeGuard([] { ::CoUninitialize(); });
        if (FAILED(::MFStartup(MF_VERSION))) return;
        const auto shutdown = qScopeGuard([] { ::MFShutdown(); });
        ComPtr<IMFSourceReader> reader;
        ComPtr<IMFMediaType> type;
        if (FAILED(::MFCreateSourceReaderFromURL(reinterpret_cast<const wchar_t*>(path.utf16()), nullptr, &reader))
            || FAILED(::MFCreateMediaType(&type)))
            return;
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        if (FAILED(reader->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, type.Get()))) return;
        for (int i = 0; i < 1000; ++i) {
            DWORD flags = 0;
            ComPtr<IMFSample> sample;
            if (FAILED(reader->ReadSample(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &flags, nullptr, &sample))
                || (flags & MF_SOURCE_READERF_ENDOFSTREAM))
                return;
            if (!sample) continue;
            ComPtr<IMFMediaBuffer> buffer;
            ComPtr<IMF2DBuffer> twoD;
            BYTE* top = nullptr;
            LONG pitch = 0;
            if (FAILED(sample->GetBufferByIndex(0, &buffer)) || FAILED(buffer.As(&twoD)) || FAILED(twoD->Lock2D(&top, &pitch))) return;
            luma.resize(qsizetype(size.width()) * size.height());
            for (int y = 0; y < size.height(); ++y)
                std::memcpy(luma.data() + qsizetype(y) * size.width(), top + qint64(y) * pitch, size_t(size.width()));
            twoD->Unlock2D();
        }
    });
    reading.join();
    return luma;
}

// Rows of sample()'s picture away from its moving block, and from the
// encoder's blocks around it.
bool still(int y, int height)
{
    return y < height / 2 - 4 || y >= height / 2 + 40;
}

double decibels(double squares, qint64 count)
{
    return 10 * std::log10(255.0 * 255.0 * double(count) / std::max(squares, 1e-9));
}

// How close an MP4's last frame is to sample()'s picture in brightness, in
// dB: what the encoder's quality decides.
double brightnessCloseness(const QString& path, const QImage& backdrop)
{
    const QSize size = backdrop.size();
    const QByteArray decoded = lastLuma(path, size);
    if (decoded.isEmpty()) return 0;
    // The picture's own Y, as the recording makes it (studio-range BT.709).
    const QImage bgra = backdrop.convertToFormat(QImage::Format_RGB32);
    QByteArray expected(qsizetype(size.width()) * size.height(), 0), chroma(expected.size() / 2, 0);
    bgraToNv12(bgra.constBits(), int(bgra.bytesPerLine()), size.width(), size.height(),
        reinterpret_cast<unsigned char*>(expected.data()), size.width(), reinterpret_cast<unsigned char*>(chroma.data()), size.width());
    double squares = 0;
    qint64 count = 0;
    for (int y = 0; y < size.height(); ++y) {
        if (!still(y, size.height())) continue;
        for (int x = 0; x < size.width(); ++x, ++count) {
            const qsizetype at = qsizetype(y) * size.width() + x;
            squares += std::pow(double(uchar(decoded[at])) - uchar(expected[at]), 2);
        }
    }
    return decibels(squares, count);
}

} // namespace

class TestRecording : public QObject {
    Q_OBJECT
private slots:
    void isolatedEncoding()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        for (const bool software : {false, true}) {
            Options options;
            options.path = temporary.filePath(software ? u"software.mp4"_s : u"hardware.mp4"_s);
            options.region = QRect(0, 0, 641, 361);
            options.software = software;
            options.systemAudio = true;
            Control control;
            const WorkerProgram program {QCoreApplication::applicationFilePath(), {}};
            const auto result = recordIsolated(program, options, control, {}, 600);
            QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
            QVERIFY(result.frames >= 10);
            QCOMPARE(result.path, options.path);
            HRESULT decoded = E_FAIL;
            int frames = 0;
            std::jthread reader([&] {
                const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                if (FAILED(com)) return;
                const auto uninit = qScopeGuard([] { ::CoUninitialize(); });
                decoded = forEachFrame(result.path, [&](qint64, const unsigned char*, LONG) { ++frames; });
            });
            reader.join();
            QVERIFY(SUCCEEDED(decoded));
            QVERIFY(frames >= 10);
            control.stop = true; // the production Stop and save path leaves this set
            const auto gif = exportGifIsolated(program, result.path,
                {temporary.filePath(software ? u"software.gif"_s : u"hardware.gif"_s), 15, 1280}, control, {});
            QVERIFY2(gif.error.isEmpty(), qPrintable(gif.error));
            QVERIFY(QFileInfo::exists(result.path));
            QImageReader image(gif.path);
            QVERIFY(image.canRead());
            QVERIFY(image.imageCount() >= 5);
            QCOMPARE(image.size(), QSize(642, 362));
        }
    }

    void isolatedHardwareFailureFallsBack()
    {
        QTemporaryDir temporary;
        Options options;
        options.path = temporary.filePath(u"fallback.mp4"_s);
        options.region = QRect(0, 0, 320, 180);
        Control control;
        const WorkerProgram program {QCoreApplication::applicationFilePath(), {u"--test-fail-hardware"_s}};
        const auto result = recordIsolated(program, options, control, {}, 400);
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QCOMPARE(result.path, options.path);
        QVERIFY(result.frames > 0);
        QVERIFY(!result.hardware);
        QCOMPARE(QDir(temporary.path()).entryList({u"*.partial.mp4"_s}, QDir::Files).size(), 0);
    }

    void isolatedStallIsBoundedAndCancellable()
    {
        QTemporaryDir temporary;
        Options options;
        options.path = temporary.filePath(u"stalled.mp4"_s);
        options.region = QRect(0, 0, 320, 180);
        options.software = true;
        const WorkerProgram program {QCoreApplication::applicationFilePath(), {u"--test-stall-worker"_s}, 200};
        Control control;
        QElapsedTimer elapsed;
        elapsed.start();
        const auto failure = recordIsolated(program, options, control, {}, 400);
        QVERIFY(!failure.error.isEmpty());
        QVERIFY(elapsed.elapsed() < 3000);
        QVERIFY(!QFileInfo::exists(options.path));
        std::jthread cancel([&] { std::this_thread::sleep_for(std::chrono::milliseconds(30)); control.stop = true; });
        const auto cancelled = recordIsolated(program, options, control, {}, 400);
        QVERIFY(cancelled.error.isEmpty());
        QVERIFY(cancelled.path.isEmpty());
    }

    void pauseClock()
    {
        Timeline clock(100);
        QCOMPARE(clock.elapsed(90), 0);
        QCOMPARE(clock.elapsed(150), 50);
        clock.pause(160);
        clock.pause(170);
        QCOMPARE(clock.elapsed(1000), 60);
        clock.resume(460);
        clock.resume(500);
        QCOMPARE(clock.elapsed(510), 110);
        clock.pause(520);
        QCOMPARE(clock.elapsed(2000), 120);
        clock.resume(1520);
        QCOMPARE(clock.elapsed(1620), 220);
    }

    // GitHub #529: a microphone's track buzzed. Its packets' times are each a
    // part of a millisecond early or late; placed at those times, packets
    // overlapped or left frames empty a hundred times a second. Joined, the
    // tone comes out whole.
    void audioPacketsJoin()
    {
        AudioTrack track;
        const auto out = playTone(track, 300, [](int packet) { return qint64(packet) * 480 + jitter(packet); });
        QVERIFY2(largestStep(out, 0) <= kToneStep, qPrintable(QString::number(largestStep(out, 0))));
        QCOMPARE(track.counts().breaks, quint64(0));
        QCOMPARE(track.counts().corrected, qint64(0));
        QVERIFY(track.counts().jitter >= 10); // the times did wander
    }

    // A device counts its frames by its own crystal: a minute at 0.05 % off
    // the computer's clock is 30 ms. The track stays within a few ms of the
    // clock, a frame at a time, and still in one piece.
    void audioFollowsClock_data()
    {
        QTest::addColumn<double>("pace");
        QTest::newRow("device-slow") << 1.0005;
        QTest::newRow("device-fast") << 0.9995;
    }

    void audioFollowsClock()
    {
        QFETCH(double, pace);
        AudioTrack track;
        const int packets = 6000;
        const auto time = [pace](int packet) { return qint64(packet * 480 * pace) + jitter(packet); };
        const auto out = playTone(track, packets, time);
        QVERIFY2(largestStep(out, 0) <= kToneStep, qPrintable(QString::number(largestStep(out, 0))));
        QCOMPARE(track.counts().breaks, quint64(0));
        QVERIFY(pace > 1 ? track.counts().corrected > 1000 : track.counts().corrected < -1000);
        const qint64 off = track.end() - (time(packets - 1) + 480);
        QVERIFY2(std::abs(off) <= AudioTrack::kDriftStart + 48, qPrintable(QString::number(off)));
    }

    // Nothing played for a second (the speakers' stream then has no packets):
    // what plays next is at its own time, not straight after the last sound.
    void audioSilenceKeepsTime()
    {
        AudioTrack track;
        const qint64 later = 50 * 480 + kAudioRate;
        const auto out = playTone(track, 100, [&](int packet) { return packet < 50 ? qint64(packet) * 480 : later + qint64(packet - 50) * 480; });
        QCOMPARE(track.counts().breaks, quint64(1));
        QVERIFY(std::all_of(out.begin() + 50 * 480, out.begin() + later, [](int v) { return v == 0; }));
        QVERIFY(out[size_t(later) + 20] != 0);
        QVERIFY(largestStep(out, later) <= kToneStep);
    }

    // A device that hands its packets over later than the recorder waits
    // (150 ms against 100): the track moves later once, then is whole. Placed
    // at their times, every packet came after its place had been written.
    void audioLateDevice()
    {
        AudioTrack track;
        const auto out = playTone(track, 300, [](int packet) { return qint64(packet) * 480 + jitter(packet); }, kAudioRate * 15 / 100);
        QVERIFY2(track.counts().late <= 2, qPrintable(QString::number(track.counts().late)));
        QVERIFY(track.counts().delay >= kAudioRate * 5 / 100);
        QVERIFY(track.counts().delay <= kAudioRate * 8 / 100);
        const qint64 from = kAudioRate / 2;
        QVERIFY2(largestStep(out, from) <= kToneStep, qPrintable(QString::number(largestStep(out, from))));
        QVERIFY(std::count(out.begin() + from, out.end(), 0) < 400); // a tone's own zero crossings, no silent packets
    }

    // After a pause the first packet may begin before the pause's end: that
    // part is not recorded, and the track is not moved for it.
    void audioAfterPause()
    {
        AudioTrack track;
        std::vector<qint16> packet(480 * kAudioChannels, 1000);
        track.add(0, packet.data(), 480, false);
        std::vector<int> mixed(480 * kAudioChannels);
        track.mix(mixed, 0);
        track.rest();
        track.add(380, packet.data(), 480, false);
        track.add(860, packet.data(), 480, false);
        QCOMPARE(track.counts().late, quint64(0));
        QCOMPARE(track.counts().delay, qint64(0));
        std::fill(mixed.begin(), mixed.end(), 0);
        track.mix(mixed, 480);
        QVERIFY(std::all_of(mixed.begin(), mixed.end(), [](int v) { return v == 1000; }));
        // A silent packet is silence of its length.
        track.add(1340, nullptr, 480, false);
        std::fill(mixed.begin(), mixed.end(), 0);
        track.mix(mixed, 1340);
        QVERIFY(std::all_of(mixed.begin(), mixed.end(), [](int v) { return v == 0; }));
        QCOMPARE(track.end(), qint64(1820));
    }

    // A device's packet times start again from nothing when the computer has
    // been up for 51 hours (2^64 / 10^14 s with a 10 MHz counter): the
    // recorder's clock does not. Before, every packet then lay before the
    // recording's start and the track was silent.
    void audioDeviceTimes()
    {
        const qint64 frequency = 10'000'000, second = 10'000'000;
        const qint64 packet = 480 * second / kAudioRate;
        // Up for an hour: as given.
        const qint64 hour = 3600 * second;
        QCOMPARE(audioPacketTime(quint64(hour - 250'000), true, hour, 480, frequency), hour - 250'000);
        // As measured after 58 hours: the device 25 ms behind, less one turn.
        const qint64 now = 2'092'703'231'077;
        QVERIFY(std::abs(audioPacketTime(quint64(248'028'572'345), true, now, 480, frequency) - (now - 251'362)) <= 2);
        // After two turns (102 hours), and with a 3.6 MHz counter (142 hours a turn).
        const qint64 later = 4'000'000'000'000;
        const qint64 twoTurns = qint64(2 * 18446744073709551616.0 / double(frequency));
        QVERIFY(std::abs(audioPacketTime(quint64(later - 250'000 - twoTurns), true, later, 480, frequency) - (later - 250'000)) <= 2);
        const qint64 slowTurn = qint64(18446744073709551616.0 / 3'579'545.0), week = 7 * 24 * hour;
        QVERIFY(std::abs(audioPacketTime(quint64(week - 250'000 - slowTurn), true, week, 480, 3'579'545) - (week - 250'000)) <= 2);
        // Marked wrong by the device, or nowhere near now: when it was read.
        QCOMPARE(audioPacketTime(quint64(hour - 250'000), false, hour, 480, frequency), hour - packet);
        QCOMPARE(audioPacketTime(quint64(hour - 30 * second), true, hour, 480, frequency), hour - packet);
        QCOMPARE(audioPacketTime(quint64(hour + second), true, hour, 480, frequency), hour - packet);
        QCOMPARE(audioPacketTime(0, true, hour, 480, 0), hour - packet);
    }

    // GitHub #214: the CPU's NV12, for a driver without D3D11 video.
    void cpuNv12()
    {
        const auto convert = [](std::array<std::array<unsigned char, 3>, 4> rgb) {
            std::array<unsigned char, 16> bgra {};
            for (int i = 0; i < 4; ++i) {
                const int at = (i % 2) * 4 + (i / 2) * 8; // a 2×2 block, pitch 8
                bgra[at] = rgb[i][2];
                bgra[at + 1] = rgb[i][1];
                bgra[at + 2] = rgb[i][0];
                bgra[at + 3] = 255;
            }
            std::array<unsigned char, 6> out {};
            bgraToNv12(bgra.data(), 8, 2, 2, out.data(), 2, out.data() + 4, 2);
            return out;
        };
        const auto solid = [&](unsigned char r, unsigned char g, unsigned char b) {
            return convert({{{r, g, b}, {r, g, b}, {r, g, b}, {r, g, b}}});
        };
        using Nv12 = std::array<unsigned char, 6>;
        QCOMPARE(solid(255, 255, 255), (Nv12 {235, 235, 235, 235, 128, 128}));
        QCOMPARE(solid(0, 0, 0), (Nv12 {16, 16, 16, 16, 128, 128}));
        QCOMPARE(solid(128, 128, 128), (Nv12 {126, 126, 126, 126, 128, 128}));
        QCOMPARE(solid(255, 0, 0), (Nv12 {63, 63, 63, 63, 102, 240})); // BT.709 red
        const auto mixed = convert({{{255, 255, 255}, {0, 0, 0}, {0, 0, 0}, {255, 255, 255}}});
        QCOMPARE(mixed, (Nv12 {235, 16, 16, 235, 128, 128}));
    }

    // Twice the region's size where H.264 (level 5.2) takes it.
    void sharpScaleLimits()
    {
        QCOMPARE(sharpScale(QSize(1920, 1080), 30), 2);
        QCOMPARE(sharpScale(QSize(1920, 1080), 60), 2); // 3840 × 2160 at 60
        QCOMPARE(sharpScale(QSize(1080, 1920), 30), 2);
        QCOMPARE(sharpScale(QSize(2048, 1152), 30), 2); // 4096 × 2304: the largest frame
        QCOMPARE(sharpScale(QSize(2048, 1152), 60), 1); // too many blocks a second
        QCOMPARE(sharpScale(QSize(2050, 400), 30), 1);
        QCOMPARE(sharpScale(QSize(2560, 1440), 30), 1);
        QCOMPARE(sharpScale(QSize(641, 361), 60), 2);
        // Asked for where it cannot be: refused before anything is opened.
        QTemporaryDir temporary;
        Options options;
        options.path = temporary.filePath(u"large.mp4"_s);
        options.region = QRect(0, 0, 2560, 1440);
        options.scale = 2;
        QVERIFY(!sample(options, 100).error.isEmpty());
        QVERIFY(!QFileInfo::exists(options.path));
    }

    // What the panel says after a recording the computer did not keep up with.
    void fallenShort()
    {
        QCOMPARE(fallenShortFps(600, 10'000, 60), 0);
        QCOMPARE(fallenShortFps(545, 10'000, 60), 0); // nine tenths and more: kept up
        QCOMPARE(fallenShortFps(410, 10'000, 60), 41);
        QCOMPARE(fallenShortFps(410, 10'000, 30), 0);
        QCOMPARE(fallenShortFps(20, 1'000, 60), 0); // too short to tell
        QCOMPARE(fallenShortFps(2, 10'000, 15), 1);
    }

    // The quantizer given next to each quality: the one NVIDIA's encoder
    // works out from the quality by itself, lower for each picture quality.
    void quantizerByQuality()
    {
        QCOMPARE(quantizer(70), 25);
        QCOMPARE(quantizer(80), 22);
        QCOMPARE(quantizer(90), 19);
        QCOMPARE(quantizer(100), 16);
        QCOMPARE(quantizer(0), 46);
    }

    // An encoder that takes no quality gets a bitrate: more for each
    // quality, more for a higher rate, within what a level allows.
    void bitrateByQuality()
    {
        const QSize size(1920, 1080);
        int previous = 0;
        for (const int quality : kQualities) {
            const int rate = videoBitrate(size, 30, quality);
            QVERIFY2(rate >= previous * 3 / 2, qPrintable(u"%1 at %2"_s.arg(rate).arg(quality)));
            previous = rate;
        }
        QVERIFY(videoBitrate(size, 60, 80) > videoBitrate(size, 30, 80));
        QVERIFY(videoBitrate(size, 60, 80) < videoBitrate(size, 30, 80) * 2); // frames closer together differ less
        QVERIFY(videoBitrate(size, 15, 80) < videoBitrate(size, 30, 80));
        QCOMPARE(videoBitrate(size, 30, 80), 18'662'400); // Cap's default: 0.3 bits a pixel
        QCOMPARE(videoBitrate(QSize(3840, 2160), 60, 100), 100'000'000);
        QCOMPARE(videoBitrate(QSize(16, 16), 15, 0), 500'000);

        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        // The mode is said outright with the rate (an encoder left to itself
        // picks its own, and AMD's then does not keep to the rate). The
        // sample's picture hardly moves: at these rates both files hold all
        // of it, so it is the rates asked for that are compared.
        int asked[2] {};
        for (int i = 0; i < 2; ++i) {
            Options options;
            options.path = temporary.filePath(u"bitrate-%1.mp4"_s.arg(i));
            options.region = QRect(0, 0, 640, 360);
            options.software = true;
            options.bitrateOnly = true;
            options.quality = i ? kQualities.back() : kQualities.front();
            Result result;
            std::jthread worker([&] { result = sample(options, 600); });
            worker.join();
            QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
            asked[i] = videoBitrate(options.region.size(), options.fps, options.quality) / 1000;
            // Mode 1: eAVEncCommonRateControlMode_PeakConstrainedVBR.
            QVERIFY2(result.rate.startsWith(u"bitrate %1 kbps, peak %2 (encoder holds: mode 1, "_s.arg(asked[i]).arg(asked[i] / 2 * 3)),
                qPrintable(result.rate));
            QVERIFY(!lastFrame(result.path, options.region.size(), 1).isNull());
        }
        QVERIFY2(asked[1] >= asked[0] * 6, qPrintable(u"%1, %2"_s.arg(asked[0]).arg(asked[1])));
    }

    void neverOverwrite()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QString path = temporary.filePath(u"keep.mp4"_s);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("existing user file");
        file.close();
        Options options;
        options.path = path;
        options.region = QRect(0, 0, 640, 360);
        QVERIFY(!sample(options, 100).error.isEmpty());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("existing user file"));
    }

    void clickQueue()
    {
        ClickStream input(QRect(-200, -100, 80, 60));
        input.push(QPoint(-180, -80), false, 100);
        input.push(QPoint(-170, -70), true, 110);
        input.push(QPoint(-120, -70), false, 120); // just outside the right edge
        auto batch = input.take();
        QCOMPARE(batch.count, size_t(2));
        QCOMPARE(batch.clicks[0].point, QPoint(20, 20));
        QVERIFY(!batch.clicks[0].secondary);
        QVERIFY(batch.clicks[1].secondary);
        QCOMPARE(input.take().count, size_t(0));
        input.push(QPoint(-180, -80), false, 150);
        input.discardBefore(200); // pause/resume discards queued and delayed input
        input.push(QPoint(-180, -80), false, 199);
        QCOMPARE(input.take().count, size_t(0));
        for (int i = 0; i < 30; ++i) input.push(QPoint(-180, -80), false, 300 + i);
        batch = input.take();
        QCOMPARE(batch.count, ClickStream::capacity);
        QCOMPARE(batch.clicks[0].time, 314);
        QCOMPARE(batch.clicks[batch.count - 1].time, 329);
    }

    void clickLifetime()
    {
        ClickPulses pulses;
        for (int i = 0; i < 12; ++i) pulses.add({QPoint(i, i), 100 + i, false});
        QCOMPARE(pulses.active(120).size(), size_t(8));
        QCOMPARE(pulses.active(120).front().point, QPoint(4, 4));
        QCOMPARE(pulses.active(ClickPulses::duration + 110).size(), size_t(1));
        QVERIFY(pulses.active(ClickPulses::duration + 111).empty());
        pulses.add({QPoint(), 200, true});
        pulses.clear();
        QVERIFY(pulses.active(201).empty());
    }

    void cancelledBeforeStart()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        Options options;
        options.path = temporary.filePath(u"cancelled.mp4"_s);
        options.region = QRect(0, 0, 640, 360);
        Control control;
        control.stop = true;
        const auto result = record(options, control, {});
        QVERIFY(result.error.isEmpty());
        QVERIFY(result.path.isEmpty());
        QCOMPARE(result.frames, quint64(0));
        QVERIFY(QDir(temporary.path()).entryList(QDir::Files | QDir::Hidden).isEmpty());
    }

    void discardDuringRecording()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        Options options;
        options.path = temporary.filePath(u"discarded.mp4"_s);
        options.region = QRect(0, 0, 640, 360);
        Control control;
        Result result;
        std::jthread worker([&] {
            result = sample(options, 1200, control, [&](const Progress& progress) {
                if (progress.frames >= 2) {
                    control.discard = true;
                    control.stop = true;
                }
            });
        });
        worker.join();
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QVERIFY(result.path.isEmpty());
        QVERIFY(!QFileInfo::exists(options.path));
        QVERIFY(QDir(temporary.path()).entryList(QDir::Files | QDir::Hidden).isEmpty());
    }

    void animatedGif()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        Options options;
        options.path = temporary.filePath(u"source.mp4"_s);
        options.region = QRect(0, 0, 640, 360);
        Result source, result, cancelled, duplicate;
        const GifOptions gif {temporary.filePath(u"animated.gif"_s), 15, 320};
        HRESULT decoded = E_FAIL;
        UINT count = 0, width = 0, height = 0;
        int transparentFrames = 0, subFrames = 0;
        qint64 totalDelay = 0;
        QByteArray firstPixels;
        QByteArray loopData;
        std::jthread worker([&] {
            source = sample(options, 600);
            if (!source.error.isEmpty()) return;
            Control control;
            int previous = -1;
            result = exportGif(source.path, gif, control, [&](const Progress& value) {
                if (value.percent >= previous) previous = value.percent;
                else control.discard = true; // progress may never run backwards
            });
            if (!result.error.isEmpty() || result.path.isEmpty()) return;
            duplicate = exportGif(source.path, gif, control);
            Control cancel;
            cancelled = exportGif(source.path, {temporary.filePath(u"cancelled.gif"_s), 10, 320}, cancel,
                [&](const Progress&) { cancel.discard = true; });
            decoded = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (FAILED(decoded)) return;
            const auto uninit = qScopeGuard([] { ::CoUninitialize(); });
            ComPtr<IWICImagingFactory> factory;
            decoded = ::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
            if (FAILED(decoded)) return;
            ComPtr<IWICBitmapDecoder> decoder;
            decoded = factory->CreateDecoderFromFilename(reinterpret_cast<const wchar_t*>(gif.path.utf16()), nullptr,
                GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
            if (FAILED(decoded)) return;
            decoder->GetFrameCount(&count);
            ComPtr<IWICMetadataQueryReader> global;
            decoder->GetMetadataQueryReader(&global);
            PROPVARIANT value {};
            if (global && SUCCEEDED(global->GetMetadataByName(L"/appext/Data", &value))) {
                if (value.vt == (VT_VECTOR | VT_UI1)) loopData = QByteArray(reinterpret_cast<const char*>(value.caub.pElems), value.caub.cElems);
                ::PropVariantClear(&value);
            }
            for (UINT i = 0; i < count; ++i) {
                ComPtr<IWICBitmapFrameDecode> frame;
                decoded = decoder->GetFrame(i, &frame);
                if (FAILED(decoded)) return;
                UINT frameWidth = 0, frameHeight = 0;
                frame->GetSize(&frameWidth, &frameHeight);
                if (i == 0) { width = frameWidth; height = frameHeight; }
                if (!frameWidth || !frameHeight || frameWidth > width || frameHeight > height) { decoded = E_UNEXPECTED; return; }
                if (i > 0 && (frameWidth < width || frameHeight < height)) ++subFrames;
                ComPtr<IWICMetadataQueryReader> metadata;
                frame->GetMetadataQueryReader(&metadata);
                if (metadata && SUCCEEDED(metadata->GetMetadataByName(L"/grctlext/Delay", &value))) {
                    if (value.vt == VT_UI2) totalDelay += value.uiVal * 10;
                    ::PropVariantClear(&value);
                }
                if (i > 0 && metadata && SUCCEEDED(metadata->GetMetadataByName(L"/grctlext/TransparencyFlag", &value))) {
                    if (value.vt == VT_BOOL && value.boolVal == VARIANT_TRUE) ++transparentFrames;
                    ::PropVariantClear(&value);
                }
                if (i == 0) {
                    ComPtr<IWICFormatConverter> converter;
                    factory->CreateFormatConverter(&converter);
                    decoded = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
                    if (FAILED(decoded)) return;
                    firstPixels.resize(width * height * 4);
                    decoded = converter->CopyPixels(nullptr, width * 4, UINT(firstPixels.size()), reinterpret_cast<BYTE*>(firstPixels.data()));
                    if (FAILED(decoded)) return;
                }
            }
        });
        worker.join();
        QVERIFY2(source.error.isEmpty(), qPrintable(source.error));
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QCOMPARE(result.path, gif.path);
        QVERIFY2(SUCCEEDED(decoded), qPrintable(u"GIF decode HRESULT %1"_s.arg(quint32(decoded), 8, 16, QChar(u'0'))));
        QCOMPARE(QSize(int(width), int(height)), QSize(320, 180));
        QVERIFY(count >= 8 && count <= 10);
        QCOMPARE(result.frames, quint64(count));
        QVERIFY2(transparentFrames > 0 || subFrames > 0, "GIF delta frames should encode unchanged regions compactly");
        QImageReader animation(gif.path);
        QCOMPARE(animation.loopCount(), -1);
        for (UINT i = 0; i < count; ++i) {
            const QImage frame = animation.read();
            QVERIFY2(!frame.isNull(), qPrintable(animation.errorString()));
            QCOMPARE(frame.size(), QSize(320, 180)); // Qt composites GIF update rectangles into full pictures
            const QRgb corner = frame.pixel(3, 180 / 4);
            QVERIFY2(qRed(corner) > 210 && qGreen(corner) > 210 && qBlue(corner) > 210,
                qPrintable(u"frame %1 static pixel drifted: %2,%3,%4"_s.arg(i).arg(qRed(corner)).arg(qGreen(corner)).arg(qBlue(corner))));
        }
        QVERIFY2(totalDelay >= 560 && totalDelay <= 730, qPrintable(QString::number(totalDelay)));
        QCOMPARE(loopData, QByteArray::fromHex("03010000")); // WIC omits the sub-block terminator when reading
        QVERIFY(firstPixels.size() == 320 * 180 * 4);
        const auto* rgb = reinterpret_cast<const unsigned char*>(firstPixels.constData()) + (180 / 4 * 320 + 3) * 4;
        QVERIFY2(rgb[0] > 215 && rgb[1] > 215 && rgb[2] > 215, "GIF must contain the decoded top-down image, not an empty frame");
        QVERIFY(!duplicate.error.isEmpty());
        QVERIFY(cancelled.path.isEmpty());
        QVERIFY(!QFileInfo::exists(temporary.filePath(u"cancelled.gif"_s)));
        QVERIFY(QDir(temporary.path()).entryList(QDir::Files | QDir::Hidden).filter(u".winshun-gif"_s).isEmpty());
        QVERIFY(QFileInfo::exists(source.path)); // failure and cancellation never remove the source
        QCOMPARE(result.percent, 100);
        QCOMPARE(gifSize(QSize(1920, 1080), 1280), QSize(1280, 720));
        QCOMPARE(gifSize(QSize(200, 100), 1280), QSize(200, 100));
    }

    void encodedVideo_data()
    {
        QTest::addColumn<bool>("software");
        QTest::addColumn<QSize>("size");
        QTest::addColumn<bool>("audio");
        QTest::addColumn<int>("fps");
        QTest::addColumn<bool>("clickHighlights");
        QTest::addColumn<bool>("noVideoDevice");
        QTest::newRow("hardware") << false << QSize(640, 360) << false << 30 << false << false;
        QTest::newRow("hardware-aac") << false << QSize(640, 360) << true << 30 << false << false;
        QTest::newRow("software-odd-region") << true << QSize(641, 361) << false << 30 << false << false;
        QTest::newRow("15-frames") << false << QSize(640, 360) << false << 15 << false << false;
        QTest::newRow("60-frames") << false << QSize(640, 360) << false << 60 << false << false;
        QTest::newRow("software-60-frames-aac") << true << QSize(640, 360) << true << 60 << false << false;
        QTest::newRow("gpu-click-highlight") << false << QSize(640, 360) << false << 30 << true << false;
        // GitHub #214: hardware asked for, but the driver has no D3D11 video.
        QTest::newRow("no-video-device-odd-region") << false << QSize(641, 361) << false << 30 << false << true;
        QTest::newRow("no-video-device-click-highlight") << false << QSize(640, 360) << false << 30 << true << true;
    }

    void encodedVideo()
    {
        QFETCH(bool, software);
        QFETCH(QSize, size);
        QFETCH(bool, audio);
        QFETCH(int, fps);
        QFETCH(bool, clickHighlights);
        QFETCH(bool, noVideoDevice);
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        Options options;
        options.path = temporary.filePath(u"sample.mp4"_s);
        options.region = QRect(QPoint(), size);
        options.software = software;
        options.noVideoDevice = noVideoDevice;
        options.fps = fps;
        options.systemAudio = audio; // sample() generates a tone, never opens an endpoint
        options.clickHighlights = clickHighlights;
        Result result;
        HRESULT decoded = E_FAIL;
        QSize actual;
        qint64 duration = 0;
        QByteArray pixels;
        QByteArray lastPixels;
        bool hasAudio = false;
        HRESULT audioDecoded = E_FAIL;
        int audioPeak = 0;
        UINT32 actualFps = 0, fpsDenominator = 0;
        std::jthread worker([&] {
            result = sample(options, 600);
            if (!result.error.isEmpty()) return;
            const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (FAILED(com)) { decoded = com; return; }
            const auto uninit = qScopeGuard([] { ::CoUninitialize(); });
            decoded = ::MFStartup(MF_VERSION);
            if (FAILED(decoded)) return;
            const auto shutdown = qScopeGuard([] { ::MFShutdown(); });
            ComPtr<IMFAttributes> attributes;
            ::MFCreateAttributes(&attributes, 1);
            attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
            ComPtr<IMFSourceReader> reader;
            decoded = ::MFCreateSourceReaderFromURL(reinterpret_cast<const wchar_t*>(result.path.utf16()), attributes.Get(), &reader);
            if (FAILED(decoded)) return;
            PROPVARIANT value {};
            if (SUCCEEDED(reader->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &value))) {
                duration = qint64(value.uhVal.QuadPart) / 10000;
                ::PropVariantClear(&value);
            }
            ComPtr<IMFMediaType> type;
            ::MFCreateMediaType(&type);
            type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
            decoded = reader->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, type.Get());
            if (FAILED(decoded)) return;
            type.Reset();
            reader->GetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &type);
            UINT32 width = 0, height = 0;
            ::MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height);
            actual = QSize(int(width), int(height));
            ::MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &actualFps, &fpsDenominator);
            for (int i = 0; i < 100; ++i) {
                DWORD flags = 0;
                ComPtr<IMFSample> frame;
                decoded = reader->ReadSample(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &flags, nullptr, &frame);
                if (FAILED(decoded) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) break;
                if (!frame) continue;
                ComPtr<IMFMediaBuffer> buffer;
                frame->GetBufferByIndex(0, &buffer);
                QByteArray framePixels;
                ComPtr<IMF2DBuffer> twoD;
                if (SUCCEEDED(buffer.As(&twoD))) {
                    BYTE* top = nullptr;
                    LONG pitch = 0;
                    decoded = twoD->Lock2D(&top, &pitch);
                    if (SUCCEEDED(decoded)) {
                        framePixels.resize(actual.width() * actual.height() * 4);
                        for (int y = 0; y < actual.height(); ++y)
                            std::memcpy(framePixels.data() + y * actual.width() * 4, top + qint64(y) * pitch, size_t(actual.width()) * 4);
                        twoD->Unlock2D();
                    }
                } else {
                    BYTE* data = nullptr;
                    DWORD length = 0;
                    decoded = buffer->Lock(&data, nullptr, &length);
                    if (SUCCEEDED(decoded)) {
                        type.Reset();
                        reader->GetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &type);
                        const LONG stride = LONG(::MFGetAttributeUINT32(type.Get(), MF_MT_DEFAULT_STRIDE, UINT32(actual.width() * 4)));
                        framePixels.resize(actual.width() * actual.height() * 4);
                        for (int y = 0; y < actual.height(); ++y)
                            std::memcpy(framePixels.data() + y * actual.width() * 4, data + qint64(y) * stride, size_t(actual.width()) * 4);
                        buffer->Unlock();
                    }
                }
                if (FAILED(decoded)) break;
                if (pixels.isEmpty()) pixels = framePixels;
                lastPixels = std::move(framePixels);
                if (!clickHighlights) break;
            }
            type.Reset();
            hasAudio = SUCCEEDED(reader->GetNativeMediaType(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, &type));
            if (audio && hasAudio) {
                type.Reset();
                ::MFCreateMediaType(&type);
                type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
                type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
                type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
                type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
                audioDecoded = reader->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, type.Get());
                if (FAILED(audioDecoded)) return;
                for (int i = 0; i < 20 && audioPeak < 500; ++i) {
                    DWORD flags = 0;
                    ComPtr<IMFSample> frame;
                    audioDecoded = reader->ReadSample(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr, &flags, nullptr, &frame);
                    if (FAILED(audioDecoded) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) break;
                    if (!frame) continue;
                    ComPtr<IMFMediaBuffer> buffer;
                    audioDecoded = frame->ConvertToContiguousBuffer(&buffer);
                    if (FAILED(audioDecoded)) break;
                    BYTE* data = nullptr;
                    DWORD length = 0;
                    audioDecoded = buffer->Lock(&data, nullptr, &length);
                    if (FAILED(audioDecoded)) break;
                    for (DWORD at = 0; at + sizeof(qint16) <= length; at += sizeof(qint16)) {
                        qint16 amplitude = 0;
                        std::memcpy(&amplitude, data + at, sizeof amplitude);
                        audioPeak = std::max(audioPeak, std::abs(int(amplitude)));
                    }
                    buffer->Unlock();
                }
            }
        });
        worker.join();
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QVERIFY2(SUCCEEDED(decoded), qPrintable(u"Decode HRESULT 0x%1"_s.arg(quint32(decoded), 8, 16, QChar(u'0'))));
        QCOMPARE(actual, QSize((size.width() + 1) & ~1, (size.height() + 1) & ~1));
        QVERIFY(fpsDenominator > 0);
        QVERIFY(std::abs(double(actualFps) / fpsDenominator - fps) < 0.05); // MP4 timestamps use a rational time base
        // On time: 60 a second are 16.7 ms apart, closer than Sleep()'s 15.6 ms tick tells apart.
        QVERIFY2(result.frames >= quint64(fps * 600 / 1000 * 8 / 10), qPrintable(QString::number(result.frames)));
        QCOMPARE(hasAudio, audio);
        if (audio) {
            QVERIFY(SUCCEEDED(audioDecoded));
            QVERIFY2(audioPeak >= 500, "AAC must decode to the generated tone, not silence");
        }
        QVERIFY2(duration >= 500 && duration <= 850, qPrintable(QString::number(duration)));
        QVERIFY(pixels.size() >= actual.width() * actual.height() * 4);
        // A dark/black frame can still be a valid MP4: check decoded content.
        const auto* rgb = reinterpret_cast<const unsigned char*>(pixels.constData()) + (actual.height() / 4 * actual.width() + 5) * 4;
        QVERIFY2(rgb[0] > 225 && rgb[1] > 225 && rgb[2] > 225,
            qPrintable(u"decoded BGR: %1 %2 %3, size %4"_s.arg(rgb[0]).arg(rgb[1]).arg(rgb[2]).arg(pixels.size())));
        // The sample's moving block, rgb(40, 110, 200), starts near the left
        // edge: colours come through each conversion, not just brightness.
        const auto* block = reinterpret_cast<const unsigned char*>(pixels.constData()) + ((actual.height() / 2 + 17) * actual.width() + 45) * 4;
        QVERIFY2(std::abs(block[0] - 200) < 24 && std::abs(block[1] - 110) < 24 && std::abs(block[2] - 40) < 24,
            qPrintable(u"decoded block BGR: %1 %2 %3"_s.arg(block[0]).arg(block[1]).arg(block[2])));
        if (noVideoDevice) {
            QVERIFY(!result.hardware);
            QVERIFY2(result.encoder.contains(u"NV12 on the CPU"_s), qPrintable(result.encoder));
        }
        QVERIFY(result.bytes < 500'000);
        if (clickHighlights) {
            const auto orangePixels = [](const QByteArray& data) {
                int count = 0;
                for (qsizetype i = 0; i + 3 < data.size(); i += 4) {
                    const auto* rgb = reinterpret_cast<const unsigned char*>(data.constData() + i);
                    if (rgb[2] > 210 && rgb[1] > 110 && rgb[1] < 230 && rgb[0] < 170 && rgb[2] - rgb[0] > 70) ++count;
                }
                return count;
            };
            QVERIFY2(orangePixels(pixels) > 20, "The GPU click ring must survive MP4 encoding");
            QVERIFY2(orangePixels(lastPixels) == 0, "The click ring must fade out without altering the source frame");
        }
    }

    // A pointer's bitmaps as Windows draws them: monochrome by AND and XOR,
    // colour without alpha by its mask, colour with alpha by the alpha.
    void cursorPictureFromBits()
    {
        constexpr QRgb black = 0xff000000u, white = 0xffffffffu;
        const auto row = [](QImage& image, int y, std::initializer_list<QRgb> pixels) {
            int x = 0;
            for (QRgb pixel : pixels) image.setPixel(x++, y, pixel);
        };
        QImage mask(4, 2, QImage::Format_ARGB32);
        row(mask, 0, {black, black, white, white}); // AND
        row(mask, 1, {black, white, black, white}); // XOR
        const auto mono = cursorPicture(QImage(), mask, QPoint(1, 0));
        QCOMPARE(mono.image.size(), QSize(4, 1));
        QCOMPARE(mono.hotSpot, QPoint(1, 0));
        QCOMPARE(mono.image.pixel(0, 0), black);
        QCOMPARE(mono.image.pixel(1, 0), white);
        QCOMPARE(qAlpha(mono.image.pixel(2, 0)), 0); // the screen as it is
        QCOMPARE(qAlpha(mono.image.pixel(3, 0)), 0);
        QVERIFY(!mono.invert.isNull());
        QCOMPARE(QByteArray(reinterpret_cast<const char*>(mono.invert.constScanLine(0)), 4), QByteArray("\0\0\0\xff", 4));

        QImage color(4, 1, QImage::Format_ARGB32);
        row(color, 0, {0x00000000u, 0x00ff0000u, 0x00000000u, 0x00ffffffu});
        QImage andMask(4, 1, QImage::Format_ARGB32);
        row(andMask, 0, {black, black, white, white});
        const auto masked = cursorPicture(color, andMask, {});
        QCOMPARE(masked.image.pixel(0, 0), black);
        QCOMPARE(masked.image.pixel(1, 0), qRgb(255, 0, 0));
        QCOMPARE(qAlpha(masked.image.pixel(2, 0)), 0);
        QCOMPARE(qAlpha(masked.image.pixel(3, 0)), 0);
        QCOMPARE(QByteArray(reinterpret_cast<const char*>(masked.invert.constScanLine(0)), 4), QByteArray("\0\0\0\xff", 4));

        QImage alpha(2, 1, QImage::Format_ARGB32);
        row(alpha, 0, {qRgba(255, 0, 0, 128), qRgba(0, 0, 255, 255)});
        QImage none(2, 1, QImage::Format_ARGB32);
        row(none, 0, {white, white});
        const auto shaded = cursorPicture(alpha, none, {});
        QCOMPARE(shaded.image.format(), QImage::Format_ARGB32_Premultiplied);
        QCOMPARE(qAlpha(shaded.image.pixel(0, 0)), 128);
        QCOMPARE(shaded.image.pixel(1, 0), qRgb(0, 0, 255));
        QVERIFY(shaded.invert.isNull());
        QVERIFY(shaded.id != masked.id && masked.id != mono.id);
    }

    void confirmedSoftwareEncoderDetection()
    {
        Progress p;
        p.hardware = false;
        p.encoder = u"H264 Encoder MFT"_s;
        QVERIFY(isConfirmedSoftwareEncoder(p));
        p.encoder = u"H264 Encoder MFT (no D3D11 video: NV12 on the CPU)"_s;
        QVERIFY(isConfirmedSoftwareEncoder(p));
        p.encoder = u"Media Foundation / software"_s;
        QVERIFY(isConfirmedSoftwareEncoder(p));
        // A vendor GPU MFT that omits MFT_ENUM_HARDWARE_URL_Attribute must not be mislabeled as CPU software.
        p.encoder = u"NVIDIA H.264 Encoder MFT"_s;
        QVERIFY(!isConfirmedSoftwareEncoder(p));
        p.encoder = u"Media Foundation / D3D11"_s;
        QVERIFY(!isConfirmedSoftwareEncoder(p));
        // Hardware-flagged MFT is never reported as software.
        p.hardware = true;
        p.encoder = u"H264 Encoder MFT"_s;
        QVERIFY(!isConfirmedSoftwareEncoder(p));
    }

};

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.contains(u"--recording-worker"_s)) {
        if (args.contains(u"--test-stall-worker"_s)) { ::Sleep(30'000); return 9; }
        if (args.contains(u"--test-fail-hardware"_s)) {
            QByteArray bytes(65536, '\0');
            DWORD count = 0;
            QElapsedTimer waiting;
            waiting.start();
            while (waiting.elapsed() < 3000) {
                if (!::PeekNamedPipe(::GetStdHandle(STD_INPUT_HANDLE), bytes.data(), DWORD(bytes.size()), &count, nullptr, nullptr)) return 8;
                if (QByteArrayView(bytes.constData(), count).contains('\n')) break;
                ::Sleep(5);
            }
            const auto json = QJsonDocument::fromJson(bytes.first(qsizetype(count)).split('\n').first()).object();
            if (!json.value(u"software"_s).toBool()) return 7;
        }
        return recordingWorkerMain();
    }
    TestRecording test;
    return QTest::qExec(&test, argc, argv);
}
#include "tst_recording.moc"
