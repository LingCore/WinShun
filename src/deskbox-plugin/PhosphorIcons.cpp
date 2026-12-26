#include "PhosphorIcons.h"

#include <cmath>
#include <fstream>
#include <iterator>

namespace deskbox {
namespace {

constexpr wchar_t kPhosphorResource[] = L"PHOSPHOR_DESKBOX";
// Phosphor.ttf metrics: UPM = 1024, ascent = 960, descent = -64 (baseline at 15/16 of em).
constexpr float kBaselineFraction = 960.f / 1024.f;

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

} // namespace deskbox
