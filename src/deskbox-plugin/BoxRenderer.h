// Direct2D software renderer (D2D1_RENDER_TARGET_TYPE_SOFTWARE) for desktop
// boxes. Draws into a 32-bit premultiplied DIB for UpdateLayeredWindow (or
// offscreen PNG export in --preview mode), returning exact hit-test geometry.
#pragma once

#include "DesktopLayer.h"
#include "Look.h"
#include "Matcher.h"
#include "Model.h"
#include "PhosphorIcons.h"
#include "ShellBridge.h"
#include "WallpaperBlur.h"

#include <d2d1.h>
#include <dwrite.h>
#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace deskbox {

// 32-bit premultiplied BGRA DIB surface for UpdateLayeredWindow & PNG export.
struct Surface {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ old = nullptr;
    void* bits = nullptr;
    int width = 0;
    int height = 0;

    Surface() = default;
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;
    ~Surface() { reset(); }

    void reset();
    bool ensure(int w, int h);
};

enum class HitKind {
    None,
    HeaderDrag,
    Tab,
    TabOverflow,
    BackButton,
    SearchButton,
    PrivacyButton,
    ViewButton,
    CollapseButton,
    MenuButton,
    FilterClear,
    SwitchMatchTab,
    ScrollbarThumb,
    ScrollbarTrack,
    Item,
    NoteBody,
    ResizeLeft,
    ResizeRight,
    ResizeBottom,
    ResizeBottomLeft,
    ResizeBottomRight,
};

struct HitZone {
    HitKind kind = HitKind::None;
    RECT rect {}; // physical pixels inside window
    int index = -1; // tab index or visible item index
    RECT icon {}; // unclipped physical icon bounds, without label or selection
    bool truncated = false;
};

struct TabDrop {
    int slot = -1; // gap in the original order, before removal
    int scroll = 0;
};

// A wrapped gap has two visual positions: end of one row or start of the next.
struct Insertion {
    int slot = -1;
    bool rowEnd = false;
    bool operator==(const Insertion&) const = default;
};

enum class WheelMotion { Idle, Glide, Direct };

struct RenderState {
    Box box;
    std::vector<FileEntry> visibleItems;
    std::wstring currentSubfolder; // non-empty when navigated into subfolder of a Folder tab
    std::wstring filterQuery;
    bool searchActive = false; // explicit search bar open (button / Ctrl+F / typing)
    bool searchCaretVisible = false;
    int otherTabMatchIndex = -1; // >=0 when current tab has 0 hits but another tab matches
    int otherTabMatchCount = 0;
    std::wstring otherTabMatchTitle;
    RECT searchInputRect {}; // output populated by render() for IME candidate positioning
    float searchCaretX = 0.f; // output populated by render()
    std::wstring noteText;
    std::wstring statusNotice; // e.g. missing folder or loading
    bool globalPrivacy = false;
    bool externalFolders = false;
    bool peekActive = false;
    bool snapActive = false;
    bool capsuleMode = false; // tucked against screen edge as a slim hover-expand pill
    bool tabDropTarget = false; // another box or tab is being dragged onto this box
    std::wstring mergeTargetTitle; // non-empty while dragging this box over another box's header
    bool desktopIcon = false; // one standalone desktop item, no box chrome
    DesktopIconMetrics desktopMetrics;
    bool dropRestore = false;
    bool dropActive = false;
    bool dropCopyMode = false;
    bool showExtensions = false;
    bool defaultListView = false;
    WheelMotion wheelMotion = WheelMotion::Idle;
    int hoverIndex = -1;
    FileSelection selection;
    Insertion insertion;
    RECT itemViewport {};
    HitKind hoverButton = HitKind::None;
    int hoverTab = -1;
    int dragFirstTab = -1;
    int tabInsert = -1;
    int scrollY = 0; // physical pixels
    int maxScrollY = 0; // output populated by render()
    int itemsPerRow = 1;
    int scrollRowStepPx = 0; // output populated by render() (rowH+gap or tileH+gap)
    bool lastRenderedListView = false; // output populated by render()
    float scrollbarTrackTop = 0.f; // output populated by render()
    float scrollbarTrackH = 0.f;
    float scrollbarThumbH = 0.f;
    RECT windowScreenRect {}; // physical screen rect for wallpaper blur slicing
    std::shared_ptr<const BlurredBackdrop> backdrop; // optional blurred monitor wallpaper
    std::int64_t nowSec = 0;
    // Pin only icons drawn in this window's viewport, not the entire directory.
    std::vector<std::shared_ptr<const IconBitmap>> displayedIcons;
    std::function<std::shared_ptr<const IconBitmap>(const FileEntry&, int pixelSize)> iconProvider;

    bool isSubfolder(const FileEntry& entry) const
    {
        const Tab* tab = box.currentTab();
        return !desktopIcon && entry.isFolder && tab && tab->kind == BoxKind::Folder;
    }
    bool opensInsideBox(const FileEntry& entry) const { return !externalFolders && isSubfolder(entry); }
};

// Computes the next mouse-wheel scroll target matching Win顺's ListWheelScroll:
//   - Honors Windows SPI_GETWHEELSCROLLLINES (default 3)
//   - Snaps discrete mouse-wheel notches to exact row boundaries (never slices icons in half)
//   - Discards untravelled momentum immediately on direction reversal
//   - Preserves smooth fractional steps for precision touchpads (|wheelDelta| < 120)
double computeWheelScrollTarget(double currentPos, double prevTarget, int prevDir, bool animating,
    int wheelDelta, int rowStepPx, bool listView, int systemWheelLines, int maxScrollY) noexcept;

class BoxRenderer {
public:
    BoxRenderer() = default;
    BoxRenderer(const BoxRenderer&) = delete;
    BoxRenderer& operator=(const BoxRenderer&) = delete;
    ~BoxRenderer();

    bool init();
    // Releases software render target & cached D2D bitmaps while idle to cut RAM;
    // the next render() lazily recreates them in <0.5 ms.
    void trimIdle();

    // Renders `state` into `surface` at `dpi` (physical pixels = surface.width x height).
    // Populates `hits` and updates `state.maxScrollY`.
    bool render(Surface& surface, const Look& look, UINT dpi, RenderState& state, std::vector<HitZone>& hits);

    // The returned pixels are valid until surface is reused or destroyed.
    FileDragImage dragImage(Surface& surface, const Look& look, const RenderState& state, const HitZone& hit, POINT press);

    // Hit-tests a physical window-relative point against the last rendered zones.
    static Insertion insertionSlot(const std::vector<HitZone>& hits, POINT pt, bool list);
    static TabDrop tabDrop(const std::vector<HitZone>& hits, POINT pt, int count);
    static HitZone hitTest(const std::vector<HitZone>& hits, int px, int py);
    // True for controls that execute on every single click (so WM_LBUTTONDBLCLK
    // must dispatch as another single click rather than being swallowed).
    static constexpr bool isSingleClickControl(HitKind kind) noexcept
    {
        return kind == HitKind::Tab || kind == HitKind::TabOverflow || kind == HitKind::BackButton
            || kind == HitKind::SearchButton
            || kind == HitKind::PrivacyButton || kind == HitKind::ViewButton
            || kind == HitKind::CollapseButton || kind == HitKind::MenuButton
            || kind == HitKind::FilterClear || kind == HitKind::SwitchMatchTab;
    }
    bool phosphorReady() const noexcept { return m_phosphor.ready(); }

    // Exports a rendered 32-bit BGRA Surface to PNG (using WIC) for visual verification.
    static bool saveSurfacePng(const Surface& surface, const std::filesystem::path& pngPath);

private:
    bool makeTarget();
    void clearTargetResources();
    ID2D1SolidColorBrush* solidBrush(D2D1_COLOR_F color);
    ID2D1Bitmap* cachedBitmap(const IconBitmap& bmp);
    ID2D1Bitmap* cachedBackdropBitmap(const BlurredBackdrop& backdrop);
    float measureTabWidth(const std::wstring& title, bool active, const Look& look, float scale, IDWriteTextFormat* fmt);
    IDWriteTextFormat* textFormat(const std::wstring& family, DWRITE_FONT_WEIGHT weight, float px, Lang lang,
        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING wrap = DWRITE_WORD_WRAPPING_NO_WRAP);
    std::shared_ptr<const IconBitmap> drawFileIcon(const RenderState& state, const FileEntry& entry, const Look& look, const D2D1_RECT_F& rect, int size);
    void drawFallbackIcon(ID2D1RenderTarget* rt, const D2D1_RECT_F& iconRect, const FileEntry& entry, const Look& look);

    ID2D1Factory* m_d2d = nullptr;
    IDWriteFactory* m_write = nullptr;
    ID2D1DCRenderTarget* m_target = nullptr;
    ID2D1SolidColorBrush* m_brush = nullptr;
    PhosphorFont m_phosphor;
    std::map<std::tuple<std::wstring, int, int, int, int, int>, IDWriteTextFormat*> m_formats;
    std::map<std::tuple<std::wstring, bool, int, std::wstring>, float> m_tabWidths;

    std::uint64_t m_backdropId = 0;
    ID2D1Bitmap* m_backdropBitmap = nullptr;

    static constexpr std::size_t kMaxBitmapCache = 96;
    std::list<std::uint64_t> m_bitmapLru;
    std::unordered_map<std::uint64_t, std::pair<ID2D1Bitmap*, std::list<std::uint64_t>::iterator>> m_bitmaps;
};

} // namespace deskbox
