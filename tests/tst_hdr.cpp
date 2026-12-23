// HDR capture tone mapping (Hdr.cpp) and warm HDR Grabber lifecycle (Grabber.cpp):
// reference parity across SDR-range and HDR-highlight frames, 2560x1600 latency
// guard, and trim/reuse of the warm WGC device.
#include "Grabber.h"
#include "Hdr.h"

#include <QElapsedTimer>
#include <QScopeGuard>
#include <QTest>
#include <QThread>

#include <windows.h>
#include <pdh.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

using namespace ws::capture;
using namespace Qt::StringLiterals;

namespace {

QImage referenceMapScRgbToSdr(const std::uint16_t* pixels, int width, int height, int rowBytes, double sdrWhiteNits)
{
    const float scale = static_cast<float>(80.0 / std::max(sdrWhiteNits, 1.0));
    constexpr float kMaxFiniteHalf = 65504.0f;
    const auto row = [&](int y) {
        return reinterpret_cast<const std::uint16_t*>(reinterpret_cast<const std::uint8_t*>(pixels) + std::size_t(rowBytes) * y);
    };
    float brightest = 0.0f;
    for (int y = 0; y < height; ++y) {
        const std::uint16_t* p = row(y);
        for (int x = 0; x < width; ++x)
            for (int c = 0; c < 3; ++c) {
                const float v = halfToFloat(p[x * 4 + c]);
                if (std::isfinite(v) && v > 0.0f)
                    brightest = std::max(brightest, v * scale);
            }
    }
    constexpr float knee = 0.8f;
    const bool roll = brightest > 1.0f + 1e-4f;
    const float wp = (brightest - knee) / (1.0f - knee);
    const auto channel = [scale](std::uint16_t raw) -> float {
        const float v = halfToFloat(raw);
        if (std::isnan(v) || v <= 0.0f)
            return 0.0f;
        if (!std::isfinite(v))
            return kMaxFiniteHalf * scale;
        return std::min(v, kMaxFiniteHalf) * scale;
    };
    QImage out(width, height, QImage::Format_RGB32);
    for (int y = 0; y < height; ++y) {
        const std::uint16_t* p = row(y);
        auto* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < width; ++x) {
            float r = channel(p[x * 4]);
            float g = channel(p[x * 4 + 1]);
            float b = channel(p[x * 4 + 2]);
            const float m = std::max({r, g, b});
            if (roll && m > knee) {
                const float t = (m - knee) / (1.0f - knee);
                const float mapped = knee + (1.0f - knee) * (t * (1.0f + t / (wp * wp)) / (1.0f + t));
                const float f = mapped / m;
                r *= f;
                g *= f;
                b *= f;
            }
            o[x] = qRgb(encodeSrgb(r), encodeSrgb(g), encodeSrgb(b));
        }
    }
    return out;
}

std::optional<double> dedicatedVideoMb()
{
    PDH_HQUERY query = nullptr;
    if (::PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS)
        return std::nullopt;
    const auto close = qScopeGuard([query] { ::PdhCloseQuery(query); });
    const std::wstring path = L"\\GPU Process Memory(pid_" + std::to_wstring(::GetCurrentProcessId()) + L"_*)\\Dedicated Usage";
    PDH_HCOUNTER counter = nullptr;
    if (::PdhAddEnglishCounterW(query, path.c_str(), 0, &counter) != ERROR_SUCCESS || ::PdhCollectQueryData(query) != ERROR_SUCCESS)
        return std::nullopt;
    DWORD size = 0;
    DWORD count = 0;
    ::PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &size, &count, nullptr);
    if (!size)
        return 0.0;
    std::vector<std::byte> buffer(size);
    auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
    if (::PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &size, &count, items) != ERROR_SUCCESS)
        return std::nullopt;
    double total = 0.0;
    for (DWORD i = 0; i < count; ++i)
        total += static_cast<double>(items[i].FmtValue.largeValue) / 1048576.0;
    return total;
}

} // namespace

class TestHdr : public QObject {
    Q_OBJECT

private slots:
    // Reference parity across SDR-range and HDR-highlight frames (including
    // negatives, subnormals, NaN, +/-Inf, padded row pitch) plus a 2560x1600
    // latency guard: single-threaded std::pow per channel took ~200 ms on an
    // HDR laptop and made every capture feel half a beat late.
    void mappingMatchesReferenceAndStaysFast()
    {
        // 1. SDR-range parity (brightest <= 1.0 after scaling): bit-exact across
        //    subnormals, negatives, NaN, +/-Inf, and padded rows.
        constexpr int kW = 19;
        constexpr int kH = 5;
        constexpr int kPitchHalfs = (kW + 5) * 4;
        std::vector<std::uint16_t> sdrFrame(std::size_t(kPitchHalfs) * kH, 0xFFFF);
        const std::array<std::uint16_t, 12> specials {
            0x0000, // +0
            0x8000, // -0
            0x0001, // smallest subnormal
            0x03FF, // largest subnormal
            0xBC00, // -1.0 (out of gamut)
            0xFC00, // -Inf
            0x7E00, // +qNaN
            0xFE01, // -qNaN
            0x7C00, // +Inf (does not raise finite brightest, maps to 255)
            floatToHalf(0.002f), // linear segment of sRGB
            floatToHalf(0.5f),
            floatToHalf(1.0f),
        };
        for (int y = 0; y < kH; ++y) {
            for (int x = 0; x < kW; ++x) {
                std::uint16_t* p = &sdrFrame[std::size_t(y) * kPitchHalfs + std::size_t(x) * 4];
                const int idx = y * kW + x;
                if (idx < int(specials.size())) {
                    p[0] = specials[std::size_t(idx)];
                    p[1] = specials[std::size_t((idx + 3) % specials.size())];
                    p[2] = specials[std::size_t((idx + 7) % specials.size())];
                } else {
                    p[0] = floatToHalf(float(x) / float(kW));
                    p[1] = floatToHalf(float(y) / float(kH));
                    p[2] = floatToHalf(float((x + y) % kW) / float(kW) * 2.5f); // stays <= 1.0 at 240 nits
                }
                p[3] = 0x7BFF; // alpha must not affect brightest or output
            }
        }
        const QImage sdrActual = mapScRgbToSdr(sdrFrame.data(), kW, kH, kPitchHalfs * 2, 240.0);
        const QImage sdrExpected = referenceMapScRgbToSdr(sdrFrame.data(), kW, kH, kPitchHalfs * 2, 240.0);
        QCOMPARE(sdrActual, sdrExpected);

        // 2. HDR-highlight parity (brightest > 1.0 -> extended Reinhard roll-off).
        std::vector<std::uint16_t> hdrFrame = sdrFrame;
        for (int y = 0; y < kH; ++y) {
            std::uint16_t* p = &hdrFrame[std::size_t(y) * kPitchHalfs + std::size_t(y) * 4];
            p[0] = floatToHalf(2.4f + float(y) * 2.5f);
            p[1] = floatToHalf(0.9f + float(y) * 0.4f);
            p[2] = floatToHalf(0.3f);
        }
        for (double nits : {80.0, 240.0}) {
            const QImage actual = mapScRgbToSdr(hdrFrame.data(), kW, kH, kPitchHalfs * 2, nits);
            const QImage expected = referenceMapScRgbToSdr(hdrFrame.data(), kW, kH, kPitchHalfs * 2, nits);
            QCOMPARE(actual.size(), expected.size());
            int maxDiff = 0;
            for (int y = 0; y < kH; ++y) {
                const auto* a = reinterpret_cast<const QRgb*>(actual.constScanLine(y));
                const auto* e = reinterpret_cast<const QRgb*>(expected.constScanLine(y));
                for (int x = 0; x < kW; ++x) {
                    maxDiff = std::max(maxDiff, std::abs(qRed(a[x]) - qRed(e[x])));
                    maxDiff = std::max(maxDiff, std::abs(qGreen(a[x]) - qGreen(e[x])));
                    maxDiff = std::max(maxDiff, std::abs(qBlue(a[x]) - qBlue(e[x])));
                }
            }
            QVERIFY2(maxDiff <= 1, qPrintable(u"max channel diff %1 at %2 nits"_s.arg(maxDiff).arg(nits)));
        }

        // 3. 2560x1600 latency guard: both SDR-range desktop and HDR highlights.
        constexpr int kBenchW = 2560;
        constexpr int kBenchH = 1600;
        std::vector<std::uint16_t> big(std::size_t(kBenchW) * kBenchH * 4);
        const std::uint16_t white = floatToHalf(3.0f); // 240 nits SDR white
        const std::uint16_t mid = floatToHalf(1.2f);
        const std::uint16_t low = floatToHalf(0.25f);
        for (int y = 0; y < kBenchH; ++y) {
            std::uint16_t* row = big.data() + std::size_t(y) * kBenchW * 4;
            for (int x = 0; x < kBenchW; ++x) {
                row[x * 4 + 0] = (x & 1) ? white : mid;
                row[x * 4 + 1] = mid;
                row[x * 4 + 2] = low;
                row[x * 4 + 3] = 0x3C00;
            }
        }
        const auto medianMs = [&](const std::vector<std::uint16_t>& buf) -> qint64 {
            std::array<qint64, 3> times {};
            for (qint64& t : times) {
                QElapsedTimer clock;
                clock.start();
                const QImage mapped = mapScRgbToSdr(buf.data(), kBenchW, kBenchH, kBenchW * 8, 240.0);
                t = clock.elapsed();
                if (mapped.size() != QSize(kBenchW, kBenchH))
                    return -1;
            }
            std::ranges::sort(times);
            return times[1];
        };
        const qint64 sdrMs = medianMs(big);
        QVERIFY(sdrMs >= 0);
        // Inject HDR highlights across 25% of pixels to exercise the roll-off path too.
        const std::uint16_t peak = floatToHalf(12.5f);
        for (int y = 0; y < kBenchH / 2; ++y) {
            std::uint16_t* row = big.data() + std::size_t(y) * kBenchW * 4;
            for (int x = 0; x < kBenchW / 2; ++x)
                row[x * 4 + 0] = peak;
        }
        const qint64 hdrMs = medianMs(big);
        QVERIFY(hdrMs >= 0);
        qInfo("mapScRgbToSdr 2560x1600 median: SDR-range %lld ms, HDR-highlights %lld ms", sdrMs, hdrMs);
        QVERIFY2(sdrMs < 40, qPrintable(u"SDR-range 2560x1600 took %1 ms"_s.arg(sdrMs)));
        QVERIFY2(hdrMs < 50, qPrintable(u"HDR-highlights 2560x1600 took %1 ms"_s.arg(hdrMs)));
    }

    // Keeping the HDR WGC Grabber warm and trimmed across idle avoids a
    // ~140 ms synchronous prepare() on the next hotkey; verify trim() leaves
    // the warm HDR device usable for subsequent captures.
    void grabberStaysWarmAcrossTrim()
    {
        const bool hadEnv = qEnvironmentVariableIsSet("WINSHUN_TEST_HDR_CAPTURE");
        const QByteArray oldEnv = qgetenv("WINSHUN_TEST_HDR_CAPTURE");
        const auto restoreEnv = qScopeGuard([&] {
            if (hadEnv)
                qputenv("WINSHUN_TEST_HDR_CAPTURE", oldEnv);
            else
                qunsetenv("WINSHUN_TEST_HDR_CAPTURE");
        });
        qputenv("WINSHUN_TEST_HDR_CAPTURE", "1");
        QVERIFY(anyHdrMonitor());
        Grabber grabber;
        const std::vector<Grabber::Shot> shots = grabber.grab();
        if (shots.empty() || !shots.front().wgc)
            QSKIP("WGC not available here");
        QVERIFY(grabber.hasHdrDevice());
        QVERIFY(!grabber.keepsAdapter(nullptr));
        grabber.trim();
        const std::vector<Grabber::Shot> afterTrim = grabber.grab();
        QCOMPARE(afterTrim.size(), shots.size());
        QVERIFY(!afterTrim.front().image.isNull());
        QVERIFY(afterTrim.front().wgc);
        QVERIFY(afterTrim.front().hdr);
        QVERIFY(grabber.hasHdrDevice());
    }

    // DXGI Desktop Duplication (primary HDR capture path) must not leak a full
    // screen of dedicated VRAM per capture (Windows 11 WGC StartCapture/Close
    // leaks ~32.5 MB per R16G16B16A16_FLOAT session on NVIDIA).
    void dxgiDuplicationDoesNotLeakVram()
    {
        const bool hadEnv = qEnvironmentVariableIsSet("WINSHUN_TEST_DXGI_DUP");
        const QByteArray oldEnv = qgetenv("WINSHUN_TEST_DXGI_DUP");
        const auto restoreEnv = qScopeGuard([&] {
            if (hadEnv)
                qputenv("WINSHUN_TEST_DXGI_DUP", oldEnv);
            else
                qunsetenv("WINSHUN_TEST_DXGI_DUP");
        });
        qputenv("WINSHUN_TEST_DXGI_DUP", "1");
        QVERIFY(anyHdrMonitor());
        Grabber grabber;
        QString report;
        const std::vector<Grabber::Shot> first = grabber.grab(&report);
        if (first.empty() || !report.contains(u"by DXGI"_s))
            QSKIP("DXGI Desktop Duplication not available here");
        QVERIFY(!first.front().image.isNull());
        QVERIFY(grabber.hasHdrDevice());
        grabber.trim();
        QThread::msleep(60);
        const std::optional<double> vramBefore = dedicatedVideoMb();
        for (int i = 0; i < 8; ++i) {
            QString r;
            const std::vector<Grabber::Shot> shots = grabber.grab(&r);
            QCOMPARE(shots.size(), first.size());
            QVERIFY(!shots.front().image.isNull());
            QVERIFY(r.contains(u"by DXGI"_s));
        }
        grabber.trim();
        QThread::msleep(80);
        const std::optional<double> vramAfter = dedicatedVideoMb();
        if (vramBefore && vramAfter) {
            const double delta = *vramAfter - *vramBefore;
            qInfo("DXGI duplication 8 shots dedicated VRAM: %.1f -> %.1f MB (delta %.1f MB)", *vramBefore, *vramAfter, delta);
            QVERIFY2(delta < 32.0, qPrintable(u"DXGI duplication leaked %1 MB dedicated VRAM over 8 shots"_s.arg(delta, 0, 'f', 1)));
        }
    }
};

QTEST_MAIN(TestHdr)
#include "tst_hdr.moc"
