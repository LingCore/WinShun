#include "Hdr.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QUuid>

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <vector>
#include <cwchar>
#include <algorithm>
#include <array>
#include <barrier>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

using namespace Qt::StringLiterals;
using Microsoft::WRL::ComPtr;

namespace ws::capture {

namespace {

// Windows 11 24H2 tells HDR from wide colour gamut; before it, the older
// call's "advanced colour" on a non-WCG monitor means HDR.
bool targetIsHdr(const DISPLAYCONFIG_PATH_TARGET_INFO& target)
{
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 info2 {};
    info2.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2;
    info2.header.size = sizeof info2;
    info2.header.adapterId = target.adapterId;
    info2.header.id = target.id;
    if (::DisplayConfigGetDeviceInfo(&info2.header) == ERROR_SUCCESS)
        return info2.activeColorMode == DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR;
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO info {};
    info.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
    info.header.size = sizeof info;
    info.header.adapterId = target.adapterId;
    info.header.id = target.id;
    if (::DisplayConfigGetDeviceInfo(&info.header) == ERROR_SUCCESS)
        return info.advancedColorEnabled && !info.wideColorEnforced;
    return false;
}

constexpr float kKnee = 0.8f;
constexpr float kMaxFiniteHalf = 65504.0f; // largest finite IEEE 754 binary16
constexpr std::uint16_t kHalfPosInf = 0x7C00u;

struct SdrLut {
    float scale = 0.0f;
    std::uint16_t kneeRaw = 0; // largest finite positive half with halfToFloat(raw) * scale <= kKnee
    std::array<std::uint8_t, 65536> table {};
};

std::shared_ptr<const SdrLut> sdrLutFor(float scale)
{
    static std::mutex mutex;
    static std::shared_ptr<const SdrLut> cached;
    {
        const std::lock_guard lock(mutex);
        if (cached && cached->scale == scale)
            return cached;
    }
    auto built = std::make_shared<SdrLut>();
    built->scale = scale;
    std::uint16_t raw = 0;
    for (; raw < kHalfPosInf; ++raw) {
        const float v = halfToFloat(raw) * scale;
        if (v <= kKnee)
            built->kneeRaw = raw;
        if (v >= 1.0f) {
            std::fill(built->table.begin() + raw, built->table.begin() + kHalfPosInf, std::uint8_t {255});
            break;
        }
        built->table[raw] = encodeSrgb(v);
    }
    built->table[kHalfPosInf] = encodeSrgb(kMaxFiniteHalf * scale);
    // raw > kHalfPosInf (NaNs, negatives, -Inf): zero-initialized in `table`.
    {
        const std::lock_guard lock(mutex);
        cached = built;
    }
    return built;
}

// Non-negative half bits [0..0x7C00] mapped to float (+Inf clamped to kMaxFiniteHalf);
// built only on demand when an HDR highlight frame actually needs Reinhard roll-off.
const std::array<float, kHalfPosInf + 1>& positiveHalfFloats()
{
    static const std::array<float, kHalfPosInf + 1> table = [] {
        std::array<float, kHalfPosInf + 1> t {};
        for (std::uint32_t h = 0; h < kHalfPosInf; ++h)
            t[h] = halfToFloat(static_cast<std::uint16_t>(h));
        t[kHalfPosInf] = kMaxFiniteHalf;
        return t;
    }();
    return table;
}

// Fast sRGB encoding for [0, 1] used on the >kKnee roll-off pixels: exact linear
// segment below 0.0031308, 4096-step piecewise linear LUT above (max error 0.004 LSB).
std::uint8_t encodeSrgbFast(float c) noexcept
{
    if (c <= 0.0f)
        return 0;
    if (c >= 1.0f)
        return 255;
    constexpr float kBreak = 0.0031308f;
    if (c <= kBreak)
        return static_cast<std::uint8_t>(c * (12.92f * 255.0f) + 0.5f);
    constexpr int kSteps = 4096;
    constexpr float kSpan = 1.0f - kBreak;
    constexpr float kInvStep = static_cast<float>(kSteps) / kSpan;
    static const std::array<float, kSteps + 1> table = [] {
        std::array<float, kSteps + 1> t {};
        for (int i = 0; i <= kSteps; ++i) {
            const float x = kBreak + kSpan * (static_cast<float>(i) / static_cast<float>(kSteps));
            t[static_cast<std::size_t>(i)] = (1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f) * 255.0f;
        }
        return t;
    }();
    const float pos = (c - kBreak) * kInvStep;
    const int idx = std::min(static_cast<int>(pos), kSteps - 1);
    const float frac = pos - static_cast<float>(idx);
    const float scaled = table[static_cast<std::size_t>(idx)]
        + (table[static_cast<std::size_t>(idx + 1)] - table[static_cast<std::size_t>(idx)]) * frac;
    return static_cast<std::uint8_t>(scaled + 0.5f);
}

} // namespace

// Whether the monitor (by its GDI name, "\\.\DISPLAY1") shows HDR, and at
// which SDR white level Windows composes SDR content there.
DisplayColorMode displayColorMode(const wchar_t* device)
{
    DisplayColorMode mode;
    UINT32 pathCount = 0;
    UINT32 modeCount = 0;
    if (::GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS)
        return mode;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (::QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) != ERROR_SUCCESS)
        return mode;
    for (UINT32 i = 0; i < pathCount; ++i) {
        const DISPLAYCONFIG_PATH_INFO& path = paths[i];
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source {};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof source;
        source.header.adapterId = path.sourceInfo.adapterId;
        source.header.id = path.sourceInfo.id;
        if (::DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || std::wcscmp(source.viewGdiDeviceName, device) != 0)
            continue;
        mode.hdr = targetIsHdr(path.targetInfo);
        // In thousandths of 80 nits (scRGB 1.0).
        DISPLAYCONFIG_SDR_WHITE_LEVEL white {};
        white.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
        white.header.size = sizeof white;
        white.header.adapterId = path.targetInfo.adapterId;
        white.header.id = path.targetInfo.id;
        if (::DisplayConfigGetDeviceInfo(&white.header) == ERROR_SUCCESS && white.SDRWhiteLevel > 0)
            mode.sdrWhiteNits = white.SDRWhiteLevel / 1000.0 * 80.0;
        break;
    }
    return mode;
}

bool anyHdrMonitor()
{
    if (qEnvironmentVariableIsSet("WINSHUN_TEST_HDR_CAPTURE") || qEnvironmentVariableIsSet("WINSHUN_TEST_DXGI_DUP"))
        return true;
    UINT32 pathCount = 0;
    UINT32 modeCount = 0;
    if (::GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS)
        return false;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (::QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) != ERROR_SUCCESS)
        return false;
    return std::ranges::any_of(paths, [](const DISPLAYCONFIG_PATH_INFO& path) { return targetIsHdr(path.targetInfo); });
}

float halfToFloat(std::uint16_t h)
{
    const std::uint32_t sign = (h & 0x8000u) << 16;
    std::uint32_t exp = (h >> 10) & 0x1Fu;
    std::uint32_t mant = h & 0x3FFu;
    std::uint32_t bits = 0;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else { // a subnormal half: normalised
            exp = 127 - 15 + 1;
            while (!(mant & 0x400u)) {
                mant <<= 1;
                --exp;
            }
            mant &= 0x3FFu;
            bits = sign | (exp << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp - 15 + 127) << 23) | (mant << 13);
    }
    float f = 0;
    std::memcpy(&f, &bits, sizeof f);
    return f;
}

std::uint8_t encodeSrgb(float c)
{
    if (!std::isfinite(c))
        c = std::isnan(c) || c < 0.0f ? 0.0f : 1.0f;
    c = std::clamp(c, 0.0f, 1.0f);
    const float v = c <= 0.0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return static_cast<std::uint8_t>(std::lround(v * 255.0f));
}

QImage mapScRgbToSdr(const std::uint16_t* pixels, int width, int height, int rowBytes, double sdrWhiteNits)
{
    if (!pixels || width <= 0 || height <= 0)
        return {};
    const float scale = static_cast<float>(80.0 / std::max(sdrWhiteNits, 1.0));
    const std::shared_ptr<const SdrLut> sdrLut = sdrLutFor(scale);
    const std::uint8_t* const lut = sdrLut->table.data();
    const std::uint16_t kneeRaw = sdrLut->kneeRaw;
    const auto row = [&](int y) {
        return reinterpret_cast<const std::uint16_t*>(reinterpret_cast<const std::uint8_t*>(pixels) + std::size_t(rowBytes) * y);
    };
    QImage out(width, height, QImage::Format_RGB32);
    if (out.isNull())
        return {};

    // Finite positive IEEE 754 binary16 values (0x0001..0x7BFF) share the exact
    // ordering of unsigned integers, so finding the brightest channel across
    // the frame needs no halfToFloat() or floating-point work.
    const auto scanMaxRaw = [&](int y0, int y1) noexcept -> std::uint16_t {
        std::uint16_t maxRaw = 0;
        for (int y = y0; y < y1; ++y) {
            const std::uint16_t* p = row(y);
            for (int x = 0; x < width; ++x, p += 4) {
                const std::uint16_t r = p[0];
                const std::uint16_t g = p[1];
                const std::uint16_t b = p[2];
                if (r < kHalfPosInf && r > maxRaw)
                    maxRaw = r;
                if (g < kHalfPosInf && g > maxRaw)
                    maxRaw = g;
                if (b < kHalfPosInf && b > maxRaw)
                    maxRaw = b;
            }
        }
        return maxRaw;
    };

    const auto mapStrip = [&](int y0, int y1, bool roll, float invWp2, const float* halfPos) noexcept {
        if (!roll) {
            for (int y = y0; y < y1; ++y) {
                const std::uint16_t* p = row(y);
                auto* o = reinterpret_cast<QRgb*>(out.scanLine(y));
                for (int x = 0; x < width; ++x, p += 4)
                    o[x] = qRgb(lut[p[0]], lut[p[1]], lut[p[2]]);
            }
            return;
        }
        constexpr float kRoom = 1.0f - kKnee;
        constexpr float kInvRoom = 1.0f / kRoom;
        for (int y = y0; y < y1; ++y) {
            const std::uint16_t* p = row(y);
            auto* o = reinterpret_cast<QRgb*>(out.scanLine(y));
            for (int x = 0; x < width; ++x, p += 4) {
                const std::uint16_t rRaw = p[0];
                const std::uint16_t gRaw = p[1];
                const std::uint16_t bRaw = p[2];
                const std::uint16_t rPos = rRaw <= kHalfPosInf ? rRaw : 0u;
                const std::uint16_t gPos = gRaw <= kHalfPosInf ? gRaw : 0u;
                const std::uint16_t bPos = bRaw <= kHalfPosInf ? bRaw : 0u;
                const std::uint16_t mPos = std::max({rPos, gPos, bPos});
                if (mPos <= kneeRaw) {
                    o[x] = qRgb(lut[rRaw], lut[gRaw], lut[bRaw]);
                    continue;
                }
                float r = halfPos[rPos] * scale;
                float g = halfPos[gPos] * scale;
                float b = halfPos[bPos] * scale;
                const float m = std::max({r, g, b});
                if (m > kKnee) {
                    const float t = (m - kKnee) * kInvRoom;
                    const float mapped = kKnee + kRoom * (t * (1.0f + t * invWp2) / (1.0f + t));
                    const float f = mapped / m;
                    r *= f;
                    g *= f;
                    b *= f;
                }
                o[x] = qRgb(encodeSrgbFast(r), encodeSrgbFast(g), encodeSrgbFast(b));
            }
        }
    };

    const std::int64_t totalPixels = std::int64_t(width) * height;
    const int hw = static_cast<int>(std::thread::hardware_concurrency());
    const int threads = totalPixels >= 262'144 && height >= 64 ? std::clamp(hw, 1, 8) : 1;

    if (threads == 1) {
        const std::uint16_t maxRaw = scanMaxRaw(0, height);
        const float brightest = maxRaw ? halfToFloat(maxRaw) * scale : 0.0f;
        const bool roll = brightest > 1.0f + 1e-4f;
        const float wp = (brightest - kKnee) / (1.0f - kKnee);
        const float invWp2 = roll ? 1.0f / (wp * wp) : 0.0f;
        const float* const halfPos = roll ? positiveHalfFloats().data() : nullptr;
        mapStrip(0, height, roll, invWp2, halfPos);
        return out;
    }

    std::vector<std::uint16_t> stripMax(static_cast<std::size_t>(threads), 0);
    bool roll = false;
    float invWp2 = 0.0f;
    const float* halfPos = nullptr;
    // One team of threads runs both passes so thread startup is paid once.
    std::barrier sync(threads, [&]() noexcept {
        const std::uint16_t maxRaw = *std::ranges::max_element(stripMax);
        const float brightest = maxRaw ? halfToFloat(maxRaw) * scale : 0.0f;
        roll = brightest > 1.0f + 1e-4f;
        if (roll) {
            const float wp = (brightest - kKnee) / (1.0f - kKnee);
            invWp2 = 1.0f / (wp * wp);
            halfPos = positiveHalfFloats().data();
        }
    });
    const auto runStrip = [&](int i) {
        const int y0 = height * i / threads;
        const int y1 = height * (i + 1) / threads;
        stripMax[static_cast<std::size_t>(i)] = scanMaxRaw(y0, y1);
        sync.arrive_and_wait();
        mapStrip(y0, y1, roll, invWp2, halfPos);
    };
    std::vector<std::thread> workers;
    workers.reserve(static_cast<std::size_t>(threads - 1));
    for (int i = 1; i < threads; ++i)
        workers.emplace_back(runStrip, i);
    runStrip(0);
    for (std::thread& w : workers)
        w.join();
    return out;
}

std::uint16_t floatToHalf(float value)
{
    // Round to nearest even, as in Fabian Giesen's float_to_half_fast3_rtne.
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    const std::uint32_t sign = bits & 0x8000'0000u;
    bits ^= sign;
    std::uint16_t half = 0;
    if (bits >= (127u + 16) << 23) { // 65536 or more: infinity; NaN stays one
        half = bits > 0x7F80'0000u ? 0x7E00 : 0x7C00;
    } else if (bits < (127u - 14) << 23) { // a subnormal half or zero: the FPU rounds it in place
        constexpr std::uint32_t kMagicBits = ((127u - 15) + (23 - 10) + 1) << 23;
        float magic = 0;
        std::memcpy(&magic, &kMagicBits, sizeof magic);
        float f = 0;
        std::memcpy(&f, &bits, sizeof f);
        f += magic;
        std::memcpy(&bits, &f, sizeof bits);
        half = static_cast<std::uint16_t>(bits - kMagicBits);
    } else {
        const std::uint32_t odd = (bits >> 13) & 1;
        bits -= (127u - 15) << 23;
        bits += 0xFFF + odd;
        half = static_cast<std::uint16_t>(bits >> 13);
    }
    return static_cast<std::uint16_t>(half | (sign >> 16));
}

float decodeSrgb(std::uint8_t encoded)
{
    static const std::array<float, 256> table = [] {
        std::array<float, 256> t {};
        for (int i = 0; i < 256; ++i) {
            const float v = i / 255.0f;
            t[i] = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    return table[encoded];
}

HdrPixels HdrPixels::fromScRgb(const std::uint16_t* pixels, int width, int height, int rowBytes, double sdrWhiteNits)
{
    HdrPixels out;
    if (!pixels || width <= 0 || height <= 0)
        return out;
    out.width = width;
    out.height = height;
    out.sdrWhiteNits = sdrWhiteNits;
    out.rgba.resize(std::size_t(width) * std::size_t(height) * 4);
    const std::size_t row = std::size_t(width) * 4;
    for (int y = 0; y < height; ++y) {
        const auto* from = reinterpret_cast<const std::uint8_t*>(pixels) + std::size_t(rowBytes) * std::size_t(y);
        std::memcpy(out.rgba.data() + row * std::size_t(y), from, row * sizeof(std::uint16_t));
    }
    return out;
}

HdrPixels HdrPixels::copy(const QRect& rect) const
{
    const QRect inside = rect & QRect(0, 0, width, height);
    if (isNull() || inside != rect || rect.isEmpty())
        return {};
    return fromScRgb(rgba.data() + (std::size_t(rect.y()) * std::size_t(width) + std::size_t(rect.x())) * 4, rect.width(),
        rect.height(), width * 4 * static_cast<int>(sizeof(std::uint16_t)), sdrWhiteNits);
}

void paintSdrOver(HdrPixels& hdr, const QImage& plain, const QImage& drawn)
{
    if (hdr.isNull() || plain.size() != QSize(hdr.width, hdr.height) || drawn.size() != plain.size())
        return;
    const QImage before = plain.convertToFormat(QImage::Format_RGB32);
    const QImage after = drawn.convertToFormat(QImage::Format_RGB32);
    const float white = static_cast<float>(std::max(hdr.sdrWhiteNits, 1.0) / 80.0);
    constexpr std::uint16_t kOne = 0x3C00; // 1.0: opaque
    for (int y = 0; y < hdr.height; ++y) {
        const auto* b = reinterpret_cast<const QRgb*>(before.constScanLine(y));
        const auto* a = reinterpret_cast<const QRgb*>(after.constScanLine(y));
        std::uint16_t* p = hdr.rgba.data() + std::size_t(y) * std::size_t(hdr.width) * 4;
        for (int x = 0; x < hdr.width; ++x, p += 4) {
            if (((a[x] ^ b[x]) & 0x00FF'FFFFu) == 0)
                continue;
            p[0] = floatToHalf(decodeSrgb(static_cast<std::uint8_t>(qRed(a[x]))) * white);
            p[1] = floatToHalf(decodeSrgb(static_cast<std::uint8_t>(qGreen(a[x]))) * white);
            p[2] = floatToHalf(decodeSrgb(static_cast<std::uint8_t>(qBlue(a[x]))) * white);
            p[3] = kOne;
        }
    }
}

bool writeJxr(const QString& path, const HdrPixels& pixels)
{
    if (pixels.isNull())
        return false;
    // RPC_E_CHANGED_MODE: the thread has COM already (an STA, Qt's GUI thread), which WIC takes too.
    const HRESULT init = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const auto uninit = qScopeGuard([init] {
        if (SUCCEEDED(init))
            ::CoUninitialize();
    });
    const QString native = QDir::toNativeSeparators(path);
    const QFileInfo info(native);
    if (!info.dir().exists())
        return false;
    const QString tempPath = QDir::toNativeSeparators(
        info.dir().filePath(u".winshun-hdr-%1.jxr"_s.arg(QUuid::createUuid().toString(QUuid::WithoutBraces))));
    auto removeTemp = qScopeGuard([&] { QFile::remove(tempPath); });
    const auto* tempName = reinterpret_cast<const wchar_t*>(tempPath.utf16());
    const auto encode = [&]() -> HRESULT {
        ComPtr<IWICImagingFactory> factory;
        HRESULT hr = ::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        ComPtr<IWICStream> stream;
        if (SUCCEEDED(hr))
            hr = factory->CreateStream(&stream);
        if (SUCCEEDED(hr))
            hr = stream->InitializeFromFilename(tempName, GENERIC_WRITE);
        ComPtr<IWICBitmapEncoder> encoder;
        if (SUCCEEDED(hr))
            hr = factory->CreateEncoder(GUID_ContainerFormatWmp, nullptr, &encoder);
        if (SUCCEEDED(hr))
            hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IPropertyBag2> options;
        if (SUCCEEDED(hr))
            hr = encoder->CreateNewFrame(&frame, &options);
        if (SUCCEEDED(hr)) {
            PROPBAG2 option {};
            option.pstrName = const_cast<LPOLESTR>(L"Lossless");
            VARIANT value;
            ::VariantInit(&value);
            value.vt = VT_BOOL;
            value.boolVal = VARIANT_TRUE;
            hr = options->Write(1, &option, &value);
        }
        if (SUCCEEDED(hr))
            hr = frame->Initialize(options.Get());
        if (SUCCEEDED(hr))
            hr = frame->SetSize(UINT(pixels.width), UINT(pixels.height));
        WICPixelFormatGUID format = GUID_WICPixelFormat64bppRGBAHalf;
        if (SUCCEEDED(hr))
            hr = frame->SetPixelFormat(&format);
        if (SUCCEEDED(hr) && !::IsEqualGUID(format, GUID_WICPixelFormat64bppRGBAHalf))
            hr = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT; // it would want them converted: not as they are
        const UINT stride = UINT(pixels.width) * 4 * sizeof(std::uint16_t);
        if (SUCCEEDED(hr)) {
            hr = frame->WritePixels(UINT(pixels.height), stride, stride * UINT(pixels.height),
                reinterpret_cast<BYTE*>(const_cast<std::uint16_t*>(pixels.rgba.data())));
        }
        if (SUCCEEDED(hr))
            hr = frame->Commit();
        if (SUCCEEDED(hr))
            hr = encoder->Commit();
        return hr;
    };
    const HRESULT hr = encode();
    if (FAILED(hr)) {
        qWarning().noquote() << u"Screen capture: no HDR file at %1 (0x%2)"_s.arg(native).arg(static_cast<quint32>(hr), 8, 16, QChar(u'0'));
        return false;
    }
    const std::wstring wTemp = tempPath.toStdWString();
    const std::wstring wTarget = native.toStdWString();
    bool replaced = false;
    if (::GetFileAttributesW(wTarget.c_str()) != INVALID_FILE_ATTRIBUTES)
        replaced = ::ReplaceFileW(wTarget.c_str(), wTemp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr) != FALSE;
    if (!replaced)
        replaced = ::MoveFileExW(wTemp.c_str(), wTarget.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
    if (!replaced) {
        qWarning().noquote() << u"Screen capture: could not place HDR file at %1 (error %2)"_s.arg(native).arg(::GetLastError());
        return false;
    }
    removeTemp.dismiss();
    return true;
}

} // namespace ws::capture
