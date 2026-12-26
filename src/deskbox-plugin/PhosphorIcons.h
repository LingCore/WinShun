// Official Phosphor 2.1.2 Regular icon renderer for winshun.deskbox.
// Loads the 3.6 KB subset font (icons/PhosphorDeskBox.ttf) embedded as RCDATA
// resource PHOSPHOR_DESKBOX via DirectWrite's in-memory font loader (zero GDI+,
// zero temp files, zero system font fallback) and draws pixel-aligned vector
// glyphs directly onto any Direct2D render target.
#pragma once

#include <d2d1.h>
#include <dwrite_3.h>
#include <wrl/client.h>

#include <cstdint>
#include <filesystem>
#include <vector>

namespace deskbox {

// Code points from src/deskbox-plugin/icons/make-subset.py (Phosphor 2.1.2 Regular).
enum class PhIcon : std::uint32_t {
    Eye = 0xE220, // eye
    EyeSlash = 0xE224, // eye-slash
    SquaresFour = 0xE464, // squares-four
    List = 0xE2F0, // list
    CaretUp = 0xE13C, // caret-up
    CaretDown = 0xE136, // caret-down
    CaretRight = 0xE13A, // caret-right
    ArrowLeft = 0xE058, // arrow-left
    DotsThree = 0xE1FE, // dots-three
    DotsSixVertical = 0xEAE2, // dots-six-vertical
    LockSimple = 0xE308, // lock-simple
    X = 0xE4F6, // x
    Check = 0xE182, // check
    MagnifyingGlass = 0xE30C, // magnifying-glass
    Folder = 0xE24A, // folder
    File = 0xE230, // file
};

class PhosphorFont {
public:
    PhosphorFont() = default;
    ~PhosphorFont();

    PhosphorFont(const PhosphorFont&) = delete;
    PhosphorFont& operator=(const PhosphorFont&) = delete;

    // Loads PhosphorDeskBox.ttf from embedded RCDATA resource PHOSPHOR_DESKBOX,
    // or from an explicit fallback path (used by unit tests without WinShunDeskBox's RC).
    bool init(IDWriteFactory* writeFactory, const std::filesystem::path& fallbackFile = {});
    void reset();
    bool ready() const noexcept { return m_fontFace != nullptr; }

    // Draws `icon` centered at (cx, cy) inside an `emSize x emSize` square container
    // (exact Phosphor 1024-UPM optical grid, matching Win顺's Glyph.qml).
    bool draw(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, PhIcon icon,
        float cx, float cy, float emSize, D2D1_COLOR_F color) const;

private:
    Microsoft::WRL::ComPtr<IDWriteFactory5> m_factory5;
    Microsoft::WRL::ComPtr<IDWriteInMemoryFontFileLoader> m_loader;
    Microsoft::WRL::ComPtr<IDWriteFontFace> m_fontFace;
    std::vector<std::uint8_t> m_ownedBytes;
    bool m_loaderRegistered = false;
};

// Loads Win顺's bundled UI font (<WS_APP_DIR>\fonts\AlibabaPuHuiTi-3-55-Regular.ttf)
// merged with the Windows system font set via DirectWrite's zero-copy file reference,
// so box labels, menus, and tooltips render the exact same Alibaba PuHuiTi 3.0 font
// as Win顺 itself while preserving full fallback to user-chosen system fonts.
class UiFontCollection {
public:
    UiFontCollection() = default;
    ~UiFontCollection() = default;

    UiFontCollection(const UiFontCollection&) = delete;
    UiFontCollection& operator=(const UiFontCollection&) = delete;

    // Initializes lazily from `explicitFontFile` (if given), %WS_APP_DIR%\fonts\AlibabaPuHuiTi-3-55-Regular.ttf,
    // or fallback paths near the executable. Safe to call repeatedly.
    bool init(IDWriteFactory* writeFactory, const std::filesystem::path& explicitFontFile = {});

    // Returns the merged IDWriteFontCollection (nullptr if bundled font wasn't found -> system default).
    IDWriteFontCollection* collection() const noexcept { return m_collection.Get(); }
    // DirectWrite typographic family name of the loaded bundled font (e.g. L"Alibaba PuHuiTi 3.0").
    const std::wstring& bundledFamily() const noexcept { return m_bundledFamily; }
    // Maps Qt/Win顺 font family names (including "Alibaba PuHuiTi 3.0 55 Regular" / "阿里巴巴普惠体 3.0")
    // to the exact DirectWrite family name in `collection()`.
    std::wstring resolveFamily(const std::wstring& requested) const;

private:
    Microsoft::WRL::ComPtr<IDWriteFontCollection1> m_collection;
    std::wstring m_bundledFamily;
    bool m_attempted = false;
};

// Shared process-wide UI font collection (DirectWrite font collections are thread-safe).
UiFontCollection& sharedUiFonts(IDWriteFactory* writeFactory);

} // namespace deskbox
