#include "PhosphorIcons.h"

#include "winshun.h"

#include <objbase.h>
#include <wincodec.h>

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>

namespace deskbox {
namespace {

constexpr wchar_t kPhosphorResource[] = L"PHOSPHOR_DESKBOX";
// Phosphor.ttf metrics: UPM = 1024, ascent = 960, descent = -64 (baseline at 15/16 of em).
constexpr float kBaselineFraction = 960.f / 1024.f;
constexpr wchar_t kBundledUiFontName[] = L"AlibabaPuHuiTi-3-55-Regular.ttf";

std::filesystem::path findBundledUiFontFile(const std::filesystem::path& explicitFile)
{
    std::error_code ec;
    if (!explicitFile.empty() && std::filesystem::is_regular_file(explicitFile, ec))
        return explicitFile;

    if (const DWORD need = ::GetEnvironmentVariableW(L"WS_APP_DIR", nullptr, 0); need > 1) {
        std::wstring appDir(need - 1, L'\0');
        if (::GetEnvironmentVariableW(L"WS_APP_DIR", appDir.data(), need) > 0) {
            const std::filesystem::path p = std::filesystem::path(appDir) / L"fonts" / kBundledUiFontName;
            if (std::filesystem::is_regular_file(p, ec))
                return p;
        }
    }

    // Fallback: look near our executable (covers portable layouts and dev builds).
    wchar_t exeBuf[MAX_PATH * 2] {};
    if (::GetModuleFileNameW(nullptr, exeBuf, static_cast<DWORD>(std::size(exeBuf))) > 0) {
        std::filesystem::path dir = std::filesystem::path(exeBuf).parent_path();
        for (int up = 0; up < 5 && !dir.empty(); ++up) {
            for (const std::filesystem::path& cand : {
                     dir / L"fonts" / kBundledUiFontName,
                     dir / L"resources" / L"fonts" / kBundledUiFontName,
                 }) {
                if (std::filesystem::is_regular_file(cand, ec))
                    return cand;
            }
            dir = dir.parent_path();
        }
    }
    return {};
}

bool isPuHuiTiRequest(const std::wstring& s)
{
    if (s.empty())
        return false;
    std::wstring low = s;
    ::CharLowerBuffW(low.data(), static_cast<DWORD>(low.size()));
    return low.find(L"puhuiti") != std::wstring::npos || low.find(L"\u666e\u60e0\u4f53") != std::wstring::npos;
}

} // namespace

PhosphorFont::~PhosphorFont()
{
    reset();
}

void PhosphorFont::reset()
{
    m_fontFace.Reset();
    if (m_loaderRegistered && m_factory5 && m_loader)
        m_factory5->UnregisterFontFileLoader(m_loader.Get());
    m_loaderRegistered = false;
    m_loader.Reset();
    m_factory5.Reset();
    m_ownedBytes.clear();
}

bool PhosphorFont::init(IDWriteFactory* writeFactory, const std::filesystem::path& fallbackFile)
{
    if (m_fontFace)
        return true;
    if (!writeFactory)
        return false;

    const void* fontData = nullptr;
    UINT32 fontSize = 0;

    if (HRSRC res = ::FindResourceW(nullptr, kPhosphorResource, MAKEINTRESOURCEW(10))) {
        if (HGLOBAL loaded = ::LoadResource(nullptr, res)) {
            fontData = ::LockResource(loaded);
            fontSize = ::SizeofResource(nullptr, res);
        }
    }
    if ((!fontData || fontSize == 0) && !fallbackFile.empty()) {
        std::ifstream in(fallbackFile, std::ios::binary);
        if (in) {
            m_ownedBytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            if (!m_ownedBytes.empty()) {
                fontData = m_ownedBytes.data();
                fontSize = static_cast<UINT32>(m_ownedBytes.size());
            }
        }
    }
    if (!fontData || fontSize == 0)
        return false;

    if (FAILED(writeFactory->QueryInterface(IID_PPV_ARGS(&m_factory5))) || !m_factory5)
        return false;
    if (FAILED(m_factory5->CreateInMemoryFontFileLoader(&m_loader)) || !m_loader)
        return false;
    if (FAILED(m_factory5->RegisterFontFileLoader(m_loader.Get()))) {
        m_loader.Reset();
        return false;
    }
    m_loaderRegistered = true;

    Microsoft::WRL::ComPtr<IDWriteFontFile> fontFile;
    if (FAILED(m_loader->CreateInMemoryFontFileReference(m_factory5.Get(), fontData, fontSize, nullptr, &fontFile)) || !fontFile) {
        reset();
        return false;
    }

    IDWriteFontFile* files[] = {fontFile.Get()};
    if (FAILED(m_factory5->CreateFontFace(DWRITE_FONT_FACE_TYPE_TRUETYPE, 1, files, 0, DWRITE_FONT_SIMULATIONS_NONE, &m_fontFace)) || !m_fontFace) {
        reset();
        return false;
    }
    return true;
}

bool PhosphorFont::draw(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, PhIcon icon,
    float cx, float cy, float emSize, D2D1_COLOR_F color) const
{
    if (!m_fontFace || !rt || !brush || emSize <= 0.f)
        return false;

    const UINT32 codePoint = static_cast<UINT32>(icon);
    UINT16 glyphIndex = 0;
    if (FAILED(m_fontFace->GetGlyphIndices(&codePoint, 1, &glyphIndex)) || glyphIndex == 0)
        return false;

    const float advance = emSize;
    DWRITE_GLYPH_OFFSET offset {0.f, 0.f};
    DWRITE_GLYPH_RUN run {};
    run.fontFace = m_fontFace.Get();
    run.fontEmSize = emSize;
    run.glyphCount = 1;
    run.glyphIndices = &glyphIndex;
    run.glyphAdvances = &advance;
    run.glyphOffsets = &offset;
    run.isSideways = FALSE;
    run.bidiLevel = 0;

    // Align the 1024-UPM square container cleanly onto whole physical pixels.
    const float originX = std::round(cx - emSize * 0.5f);
    const float originY = std::round(cy + emSize * (kBaselineFraction - 0.5f));
    brush->SetColor(color);
    rt->DrawGlyphRun(D2D1::Point2F(originX, originY), &run, brush, DWRITE_MEASURING_MODE_NATURAL);
    return true;
}

// ---- UiFontCollection ---------------------------------------------------------

bool UiFontCollection::init(IDWriteFactory* writeFactory, const std::filesystem::path& explicitFontFile)
{
    if (m_collection)
        return true;
    if (m_attempted && explicitFontFile.empty())
        return false;
    m_attempted = true;
    if (!writeFactory)
        return false;

    const std::filesystem::path fontPath = findBundledUiFontFile(explicitFontFile);
    if (fontPath.empty())
        return false;

    Microsoft::WRL::ComPtr<IDWriteFactory5> f5;
    if (FAILED(writeFactory->QueryInterface(IID_PPV_ARGS(&f5))) || !f5)
        return false;

    Microsoft::WRL::ComPtr<IDWriteFontFile> fontFile;
    if (FAILED(f5->CreateFontFileReference(fontPath.c_str(), nullptr, &fontFile)) || !fontFile)
        return false;

    // First build a standalone font set from the bundled file to read its exact DirectWrite family name.
    Microsoft::WRL::ComPtr<IDWriteFontSetBuilder1> probeBuilder;
    if (FAILED(f5->CreateFontSetBuilder(&probeBuilder)) || !probeBuilder)
        return false;
    if (FAILED(probeBuilder->AddFontFile(fontFile.Get())))
        return false;

    Microsoft::WRL::ComPtr<IDWriteFontSet> bundledSet;
    if (FAILED(probeBuilder->CreateFontSet(&bundledSet)) || !bundledSet)
        return false;

    Microsoft::WRL::ComPtr<IDWriteLocalizedStrings> familyNames;
    BOOL exists = FALSE;
    if (SUCCEEDED(bundledSet->GetPropertyValues(0, DWRITE_FONT_PROPERTY_ID_FAMILY_NAME, &exists, &familyNames)) && exists && familyNames) {
        UINT32 idx = 0;
        BOOL foundEn = FALSE;
        if (FAILED(familyNames->FindLocaleName(L"en-us", &idx, &foundEn)) || !foundEn)
            idx = 0;
        UINT32 len = 0;
        if (SUCCEEDED(familyNames->GetStringLength(idx, &len)) && len > 0) {
            std::wstring name(len + 1, L'\0');
            if (SUCCEEDED(familyNames->GetString(idx, name.data(), len + 1))) {
                name.resize(len);
                m_bundledFamily = std::move(name);
            }
        }
    }
    if (m_bundledFamily.empty())
        m_bundledFamily = L"Alibaba PuHuiTi 3.0";

    // Merge the bundled font set with the Windows system font set so both Win顺's bundled font
    // AND any user-selected system font / fallback glyphs resolve seamlessly.
    Microsoft::WRL::ComPtr<IDWriteFontSetBuilder1> mergedBuilder;
    if (FAILED(f5->CreateFontSetBuilder(&mergedBuilder)) || !mergedBuilder)
        return false;
    if (FAILED(mergedBuilder->AddFontSet(bundledSet.Get())))
        return false;
    Microsoft::WRL::ComPtr<IDWriteFontSet> sysSet;
    if (SUCCEEDED(f5->GetSystemFontSet(&sysSet)) && sysSet)
        mergedBuilder->AddFontSet(sysSet.Get());

    Microsoft::WRL::ComPtr<IDWriteFontSet> mergedSet;
    if (FAILED(mergedBuilder->CreateFontSet(&mergedSet)) || !mergedSet)
        return false;
    if (FAILED(f5->CreateFontCollectionFromFontSet(mergedSet.Get(), &m_collection)) || !m_collection)
        return false;
    return true;
}

std::wstring UiFontCollection::resolveFamily(const std::wstring& requested) const
{
    if (!m_bundledFamily.empty() && isPuHuiTiRequest(requested))
        return m_bundledFamily;
    return requested;
}

UiFontCollection& sharedUiFonts(IDWriteFactory* writeFactory)
{
    static std::mutex s_mu;
    static UiFontCollection s_fonts;
    const std::lock_guard lock(s_mu);
    if (!s_fonts.collection() && writeFactory) {
#ifdef WINSHUN_DESKBOX_UI_FONT
        s_fonts.init(writeFactory, winshun::fsPath(WINSHUN_DESKBOX_UI_FONT));
#else
        s_fonts.init(writeFactory);
#endif
    }
    return s_fonts;
}

namespace {

#pragma pack(push, 1)
struct IcoDirHeader {
    std::uint16_t reserved = 0;
    std::uint16_t type = 1; // 1 = ICO
    std::uint16_t count = 0;
};

struct IcoDirEntry {
    std::uint8_t width = 0;
    std::uint8_t height = 0;
    std::uint8_t colorCount = 0;
    std::uint8_t reserved = 0;
    std::uint16_t planes = 1;
    std::uint16_t bitCount = 32;
    std::uint32_t bytesInRes = 0;
    std::uint32_t imageOffset = 0;
};
#pragma pack(pop)

struct ScopedComInit {
    bool shouldUninit = false;
    ScopedComInit()
    {
        const HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        shouldUninit = (hr == S_OK || hr == S_FALSE);
    }
    ~ScopedComInit()
    {
        if (shouldUninit)
            ::CoUninitialize();
    }
};

bool renderGlyphPng(ID2D1Factory* d2d, IWICImagingFactory* wic, const PhosphorFont& font,
    PhIcon icon, D2D1_COLOR_F color, UINT sizePx, std::vector<std::uint8_t>& pngOut)
{
    Microsoft::WRL::ComPtr<IWICBitmap> wicBmp;
    if (FAILED(wic->CreateBitmap(sizePx, sizePx, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &wicBmp)) || !wicBmp)
        return false;

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.f, 96.f);
    Microsoft::WRL::ComPtr<ID2D1RenderTarget> rt;
    if (FAILED(d2d->CreateWicBitmapRenderTarget(wicBmp.Get(), props, &rt)) || !rt)
        return false;

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(rt->CreateSolidColorBrush(color, &brush)) || !brush)
        return false;

    rt->BeginDraw();
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));
    const float center = static_cast<float>(sizePx) * 0.5f;
    const float emSize = static_cast<float>(sizePx) * 0.875f; // 14 / 21 / 28 px inside 16 / 24 / 32 px
    const bool drawn = font.draw(rt.Get(), brush.Get(), icon, center, center, emSize, color);
    if (FAILED(rt->EndDraw()) || !drawn)
        return false;

    // Un-premultiply PBGRA -> straight BGRA so anti-aliased glyph edges never show dark halos.
    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateFormatConverter(&converter)) || !converter)
        return false;
    if (FAILED(converter->Initialize(wicBmp.Get(), GUID_WICPixelFormat32bppBGRA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return false;

    Microsoft::WRL::ComPtr<IStream> memStream;
    if (FAILED(::CreateStreamOnHGlobal(nullptr, TRUE, &memStream)) || !memStream)
        return false;

    Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) || !encoder)
        return false;
    if (FAILED(encoder->Initialize(memStream.Get(), WICBitmapEncoderNoCache)))
        return false;

    Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(encoder->CreateNewFrame(&frame, nullptr)) || !frame)
        return false;
    if (FAILED(frame->Initialize(nullptr)))
        return false;
    if (FAILED(frame->SetSize(sizePx, sizePx)))
        return false;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&fmt)))
        return false;
    if (FAILED(frame->WriteSource(converter.Get(), nullptr)))
        return false;
    if (FAILED(frame->Commit()) || FAILED(encoder->Commit()))
        return false;

    HGLOBAL hMem = nullptr;
    if (FAILED(::GetHGlobalFromStream(memStream.Get(), &hMem)) || !hMem)
        return false;
    const SIZE_T byteCount = ::GlobalSize(hMem);
    if (byteCount == 0)
        return false;
    const void* locked = ::GlobalLock(hMem);
    if (!locked)
        return false;
    pngOut.assign(static_cast<const std::uint8_t*>(locked), static_cast<const std::uint8_t*>(locked) + byteCount);
    ::GlobalUnlock(hMem);
    return true;
}

bool writeMultiSizeIco(ID2D1Factory* d2d, IWICImagingFactory* wic, const PhosphorFont& font,
    PhIcon icon, D2D1_COLOR_F color, const std::filesystem::path& outPath)
{
    constexpr UINT kSizes[] = {16, 24, 32};
    std::array<std::vector<std::uint8_t>, std::size(kSizes)> pngs;
    for (std::size_t i = 0; i < std::size(kSizes); ++i) {
        if (!renderGlyphPng(d2d, wic, font, icon, color, kSizes[i], pngs[i]))
            return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(outPath.parent_path(), ec);
    const std::filesystem::path tmpPath = outPath.wstring() + L".tmp";
    std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;

    IcoDirHeader hdr {};
    hdr.count = static_cast<std::uint16_t>(std::size(kSizes));
    out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));

    std::uint32_t offset = static_cast<std::uint32_t>(sizeof(IcoDirHeader) + sizeof(IcoDirEntry) * std::size(kSizes));
    for (std::size_t i = 0; i < std::size(kSizes); ++i) {
        IcoDirEntry entry {};
        entry.width = static_cast<std::uint8_t>(kSizes[i] >= 256 ? 0 : kSizes[i]);
        entry.height = static_cast<std::uint8_t>(kSizes[i] >= 256 ? 0 : kSizes[i]);
        entry.bytesInRes = static_cast<std::uint32_t>(pngs[i].size());
        entry.imageOffset = offset;
        offset += entry.bytesInRes;
        out.write(reinterpret_cast<const char*>(&entry), sizeof(entry));
    }
    for (const auto& png : pngs)
        out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    out.close();
    if (!out)
        return false;

    std::filesystem::rename(tmpPath, outPath, ec);
    if (ec) {
        ec.clear();
        std::filesystem::remove(outPath, ec);
        ec.clear();
        std::filesystem::rename(tmpPath, outPath, ec);
    }
    return !ec;
}

} // namespace

bool exportPhosphorIco(PhIcon icon, D2D1_COLOR_F color, const std::filesystem::path& outPath,
    const std::filesystem::path& fallbackFontFile)
{
    ScopedComInit com;
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d;
    if (FAILED(::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf())) || !d2d)
        return false;
    Microsoft::WRL::ComPtr<IDWriteFactory> dw;
    if (FAILED(::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(dw.GetAddressOf()))) || !dw)
        return false;
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    if (FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic)
        return false;

    PhosphorFont font;
    std::filesystem::path fb = fallbackFontFile;
#ifdef WINSHUN_DESKBOX_PHOSPHOR_FONT
    if (fb.empty())
        fb = winshun::fsPath(WINSHUN_DESKBOX_PHOSPHOR_FONT);
#endif
    if (!font.init(dw.Get(), fb))
        return false;
    return writeMultiSizeIco(d2d.Get(), wic.Get(), font, icon, color, outPath);
}

std::array<std::wstring, 5> ensureDesktopMenuIcons(const std::filesystem::path& dir, bool darkMenu,
    const std::filesystem::path& fallbackFontFile)
{
    std::array<std::wstring, 5> paths {};
    if (dir.empty())
        return paths;

    struct MenuIconSpec {
        const wchar_t* stem;
        PhIcon icon;
    };
    constexpr MenuIconSpec kSpecs[5] = {
        {L"organize", PhIcon::Sparkle},
        {L"toggle", PhIcon::Eye},
        {L"peek", PhIcon::ArrowSquareOut},
        {L"privacy", PhIcon::EyeSlash},
        {L"manage", PhIcon::GearSix},
    };
    const wchar_t* tone = darkMenu ? L"dark" : L"light";

    std::error_code ec;
    bool allPresent = true;
    for (std::size_t i = 0; i < 5; ++i) {
        const std::filesystem::path p = dir / (std::wstring(L"v1-") + kSpecs[i].stem + L"-" + tone + L".ico");
        paths[i] = p.wstring();
        if (!std::filesystem::is_regular_file(p, ec) || std::filesystem::file_size(p, ec) == 0)
            allPresent = false;
    }
    if (allPresent)
        return paths;

    ScopedComInit com;
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d;
    Microsoft::WRL::ComPtr<IDWriteFactory> dw;
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    if (FAILED(::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf())) || !d2d
        || FAILED(::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(dw.GetAddressOf()))) || !dw
        || FAILED(::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) {
        return {};
    }

    PhosphorFont font;
    std::filesystem::path fb = fallbackFontFile;
#ifdef WINSHUN_DESKBOX_PHOSPHOR_FONT
    if (fb.empty())
        fb = winshun::fsPath(WINSHUN_DESKBOX_PHOSPHOR_FONT);
#endif
    if (!font.init(dw.Get(), fb))
        return {};

    // Crisp monochrome matching Windows 11 dark (#2B2B2B) and light (#F9F9F9) Explorer context menus.
    const D2D1_COLOR_F ink = darkMenu
        ? D2D1::ColorF(0xEAEAEAu, 0.96f)
        : D2D1::ColorF(0x222222u, 0.92f);

    for (std::size_t i = 0; i < 5; ++i) {
        const std::filesystem::path p(paths[i]);
        if (std::filesystem::is_regular_file(p, ec) && std::filesystem::file_size(p, ec) > 0)
            continue;
        if (!writeMultiSizeIco(d2d.Get(), wic.Get(), font, kSpecs[i].icon, ink, p))
            paths[i].clear();
    }
    return paths;
}

} // namespace deskbox
