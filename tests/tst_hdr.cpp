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
    const double safeSdrWhite = std::max(sdrWhiteNits, 1.0);
    const float sdrScale = static_cast<float>(80.0 / safeSdrWhite);
    constexpr float kMaxFiniteHalf = 65504.0f;
    const auto row = [&](int y) {
        return reinterpret_cast<const std::uint16_t*>(reinterpret_cast<const std::uint8_t*>(pixels) + std::size_t(rowBytes) * y);
    };
    const auto pqEncode = [](double nits) {
        constexpr double m1 = 2610.0 / 16384.0, m2 = 2523.0 / 32.0;
        constexpr double c1 = 3424.0 / 4096.0, c2 = 2413.0 / 128.0, c3 = 2392.0 / 128.0;
        const double y = std::clamp(nits / 10000.0, 0.0, 1.0);
        if (y <= 0.0)
            return 0.0;
        const double ym1 = std::pow(y, m1);
        return std::pow((c1 + c2 * ym1) / (1.0 + c3 * ym1), m2);
    };
    const auto pqDecode = [](double e) {
        constexpr double m1 = 2610.0 / 16384.0, m2 = 2523.0 / 32.0;
        constexpr double c1 = 3424.0 / 4096.0, c2 = 2413.0 / 128.0, c3 = 2392.0 / 128.0;
        const double clamped = std::clamp(e, 0.0, 1.0);
        if (clamped <= 0.0)
            return 0.0;
        const double ep = std::pow(clamped, 1.0 / m2);
        return 10000.0 * std::pow(std::max(ep - c1, 0.0) / std::max(c2 - c3 * ep, 1e-12), 1.0 / m1);
    };

    double maxNits = 0.0;
    std::uint64_t overSdr = 0;
    const double sdrThreshold = safeSdrWhite * 1.02;
    const std::int64_t totalPixels = std::int64_t(width) * height;
    std::vector<double> lumSamples;
    lumSamples.reserve(static_cast<std::size_t>(totalPixels));
    for (int y = 0; y < height; ++y) {
        const std::uint16_t* p = row(y);
        for (int x = 0; x < width; ++x) {
            double m = 0.0;
            for (int c = 0; c < 3; ++c) {
                const float v = halfToFloat(p[x * 4 + c]);
                if (std::isfinite(v) && v > 0.0f)
                    m = std::max(m, static_cast<double>(v) * 80.0);
            }
            maxNits = std::max(maxNits, m);
            if (m > sdrThreshold)
                ++overSdr;
            lumSamples.push_back(m);
        }
    }
    const bool hdr = maxNits > safeSdrWhite * (1.0 + 1e-4);
    double dstWhiteNits = safeSdrWhite;
    double srcPeakNits = maxNits;
    bool roll = false;
    double pqSrcPeak = 0.0, maxLum = 1.0, ks = 1.0;
    if (hdr) {
        std::ranges::sort(lumSamples);
        const std::size_t rank = totalPixels > 100
            ? static_cast<std::size_t>(std::ceil(static_cast<double>(totalPixels) * 0.999)) - 1
            : static_cast<std::size_t>(totalPixels) - 1;
        const double p999Nits = lumSamples[std::min(rank, lumSamples.size() - 1)];
        const double ratio = static_cast<double>(overSdr) / static_cast<double>(totalPixels);
        const double t = std::clamp((ratio - 0.05) / 0.20, 0.0, 1.0);
        const double hdrWeight = t * t * (3.0 - 2.0 * t);
        srcPeakNits = std::clamp(std::max(p999Nits, safeSdrWhite * 1.05), safeSdrWhite * 1.05, maxNits);
        const double desired = safeSdrWhite + hdrWeight * (std::max(safeSdrWhite, 203.0) - safeSdrWhite);
        dstWhiteNits = std::clamp(desired, safeSdrWhite, srcPeakNits);
        pqSrcPeak = pqEncode(srcPeakNits);
        const double pqDstWhite = pqEncode(dstWhiteNits);
        if (pqSrcPeak > 0.0 && pqDstWhite < pqSrcPeak * (1.0 - 1e-4)) {
            roll = true;
            maxLum = pqDstWhite / pqSrcPeak;
            ks = std::max(0.0, 1.5 * maxLum - 0.5);
        }
    }

    const auto channel = [](std::uint16_t raw) -> double {
        const float v = halfToFloat(raw);
        if (std::isnan(v) || v <= 0.0f)
            return 0.0;
        if (!std::isfinite(v))
            return kMaxFiniteHalf;
        return std::min(v, kMaxFiniteHalf);
    };
    const double dstScale = 80.0 / dstWhiteNits;
    QImage out(width, height, QImage::Format_RGB32);
    for (int y = 0; y < height; ++y) {
        const std::uint16_t* p = row(y);
        auto* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < width; ++x) {
            const double r = channel(p[x * 4]);
            const double g = channel(p[x * 4 + 1]);
            const double b = channel(p[x * 4 + 2]);
            double gain = hdr ? dstScale : static_cast<double>(sdrScale);
            if (roll) {
                const double m = std::max({r, g, b});
                if (m > 0.0) {
                    const double e1 = pqEncode(m * 80.0) / pqSrcPeak;
                    if (e1 > ks) {
                        double e2 = maxLum;
                        if (e1 < 1.0) {
                            const double u = (e1 - ks) / (1.0 - ks);
                            const double u2 = u * u, u3 = u2 * u;
                            e2 = (2.0 * u3 - 3.0 * u2 + 1.0) * ks
                                + (u3 - 2.0 * u2 + u) * (1.0 - ks)
                                + (-2.0 * u3 + 3.0 * u2) * maxLum;
                        }
                        gain = std::clamp(pqDecode(e2 * pqSrcPeak) / dstWhiteNits, 0.0, 1.0) / m;
                    }
                }
            }
            o[x] = qRgb(encodeSrgb(static_cast<float>(r * gain)),
                encodeSrgb(static_cast<float>(g * gain)),
                encodeSrgb(static_cast<float>(b * gain)));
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

        // 2. HDR-highlight parity (BT.2390 PQ EETF + reference-white adaptation).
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
            QVERIFY2(maxDiff <= 2, qPrintable(u"max channel diff %1 at %2 nits"_s.arg(maxDiff).arg(nits)));
        }

        // 2b. #922: HDR game/video on low Windows SDR brightness slider (80 nits) must
        // not overexpose diffuse white (203 nits) or crush 400..1000 nit highlights into white,
        // while a mostly-SDR desktop with a small HDR highlight stays bright and crisp.
        {
            constexpr int kW2 = 100;
            constexpr int kH2 = 10;
            std::vector<std::uint16_t> game(std::size_t(kW2) * kH2 * 4);
            const auto fillPx = [](std::uint16_t* p, float nits) {
                const std::uint16_t h = floatToHalf(nits / 80.0f);
                p[0] = p[1] = p[2] = h;
                p[3] = 0x3C00;
            };
            // Representative HDR10 frame: shadows 36 nits, skin 150 nits, diffuse white 203 nits,
            // bright sky 400 nits, sun 700 & 1000 nits.
            for (int i = 0; i < kW2 * kH2; ++i) {
                const float nits = i < 300 ? 36.0f : i < 550 ? 150.0f : i < 800 ? 203.0f
                                 : i < 920 ? 400.0f : i < 980 ? 700.0f : 1000.0f;
                fillPx(&game[std::size_t(i) * 4], nits);
            }
            const QImage mapped = mapScRgbToSdr(game.data(), kW2, kH2, kW2 * 8, 80.0);
            const int midGrey = qRed(mapped.pixel(0, 0));
            const int skin = qRed(mapped.pixel(50, 3));
            const int diffuseWhite = qRed(mapped.pixel(50, 6));
            const int sky = qRed(mapped.pixel(50, 8));
            const int glare = qRed(mapped.pixel(50, 9));
            const int peak = qRed(mapped.pixel(99, 9));
            qInfo("#922 HDR game (80-nit SDR slider): 36->%d, 150->%d, 203->%d, 400->%d, 700->%d, 1000->%d",
                midGrey, skin, diffuseWhite, sky, glare, peak);
            // Previously 150->251, 203->253, 400->254 (completely overexposed!).
            QVERIFY2(skin <= 220, qPrintable(u"150-nit skin overexposed: %1"_s.arg(skin)));
            QVERIFY2(diffuseWhite >= 210 && diffuseWhite <= 236, qPrintable(u"203-nit diffuse white out of range: %1"_s.arg(diffuseWhite)));
            QVERIFY2(sky > diffuseWhite + 8 && sky < peak, qPrintable(u"400-nit sky lacks highlight separation: %1 vs %2..%3"_s.arg(sky).arg(diffuseWhite).arg(peak)));
            QVERIFY2(glare > sky && peak == 255, qPrintable(u"700..1000 nit peak compression broken: %1..%2"_s.arg(glare).arg(peak)));

            // Mostly-SDR desktop (98% <= 240 nits) + 2% HDR highlight (800 nits) + 1 stray 4000-nit outlier:
            // SDR white stays bright and the single 4000-nit pixel must not crush the frame.
            std::vector<std::uint16_t> desktop(std::size_t(kW2) * kH2 * 4);
            for (int i = 0; i < kW2 * kH2; ++i)
                fillPx(&desktop[std::size_t(i) * 4], i < 980 ? 240.0f : i < 999 ? 800.0f : 4000.0f);
            const QImage desktopMapped = mapScRgbToSdr(desktop.data(), kW2, kH2, kW2 * 8, 240.0);
            const int sdrWhite = qRed(desktopMapped.pixel(0, 0));
            const int hdrBadge = qRed(desktopMapped.pixel(85, 9));
            qInfo("#922 mixed desktop (240-nit SDR + 2%% 800-nit + 1x 4000-nit): SDR white->%d, 800-nit->%d", sdrWhite, hdrBadge);
            QVERIFY2(sdrWhite >= 225, qPrintable(u"SDR desktop white dimmed too much: %1"_s.arg(sdrWhite)));
            QVERIFY2(hdrBadge > sdrWhite && hdrBadge >= 250, qPrintable(u"800-nit highlight crushed by single 4000-nit outlier: %1"_s.arg(hdrBadge)));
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
