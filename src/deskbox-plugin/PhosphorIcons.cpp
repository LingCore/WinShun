#include "PhosphorIcons.h"

#include "winshun.h"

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

} // namespace deskbox
