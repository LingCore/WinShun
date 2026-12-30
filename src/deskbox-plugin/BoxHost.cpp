#include "BoxHost.h"

#include "IdleTrim.h"
#include "PopupMenu.h"

#include <imm.h>
#include <mmsystem.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <fstream>
#include <iterator>
#include <set>

namespace deskbox {
namespace {

constexpr wchar_t kHostClass[] = L"WinShunDeskBoxHost";
constexpr wchar_t kBoxClass[] = L"WinShunDeskBoxWindow";
constexpr UINT kMsgWake = WM_APP + 1;
constexpr UINT kMsgIconsReady = WM_APP + 2;
constexpr UINT kMsgFolderChanged = WM_APP + 3;
constexpr UINT kMsgStop = WM_APP + 4;
constexpr UINT kMsgPeekChange = WM_APP + 5;
constexpr UINT kMsgDesktopDblClick = WM_APP + 6;
constexpr UINT kMsgDesktopView = WM_APP + 7;
constexpr UINT kMsgDesktopMenu = WM_APP + 8;
constexpr UINT kMsgDesktopParent = WM_APP + 9;
constexpr UINT kMsgRestoreOwner = WM_APP + 10;
constexpr UINT kMsgDesktopZOrder = WM_APP + 11;

constexpr UINT_PTR kTimerFade = 1;
constexpr UINT_PTR kTimerEdgeTuck = 2;
constexpr UINT_PTR kTimerScroll = 3;
constexpr UINT_PTR kTimerTooltip = 4;
constexpr UINT_PTR kTimerDesktopMenu = 6;
constexpr UINT_PTR kTimerTabScroll = 7;
constexpr UINT_PTR kTimerEdgeExpand = 8;
constexpr UINT kDesktopMenuTimeoutMs = 2500;
constexpr UINT_PTR kTimerCaret = 5;
constexpr UINT_PTR kTimerHostIconFlush = 1;
constexpr UINT_PTR kTimerHostIdleTrim = 2;
constexpr UINT_PTR kTimerHostSaveLayout = 3;
constexpr UINT_PTR kTimerHostSaveAppearance = 4;
constexpr UINT_PTR kTimerHostDeferredLayout = 5;

enum class DragMode {
    None,
    HeaderPress,
    Move,
    ResizeLeft,
    ResizeRight,
    ResizeBottom,
    ResizeBottomLeft,
    ResizeBottomRight,
    ScrollbarThumb,
    ItemPress,
    TabPress,
    TabDrag,
};

int resizeEdges(DragMode mode)
{
    switch (mode) {
    case DragMode::ResizeLeft: return 1;
    case DragMode::ResizeRight: return 2;
    case DragMode::ResizeBottom: return 4;
    case DragMode::ResizeBottomLeft: return 1 | 4;
    case DragMode::ResizeBottomRight: return 2 | 4;
    default: return 0;
    }
}

POINT screenPoint(HWND hwnd, LPARAM lp)
{
    POINT pt {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ::ClientToScreen(hwnd, &pt);
    return pt;
}

struct AccentPreset {
    const char* hex;
    const wchar_t* zhName;
    const wchar_t* enName;
};

constexpr AccentPreset kAccentPresets[] = {
    {"", L"\u8ddf\u968f\u4e3b\u9898", L"Theme"},
    {"#C84B31", L"\u6696\u7ea2", L"Warm Red"},
    {"#0078D4", L"\u6674\u84dd", L"Azure"},
    {"#2F855A", L"\u7fe0\u7eff", L"Emerald"},
    {"#D97706", L"\u7425\u73c0", L"Amber"},
    {"#7C3AED", L"\u7d2b\u7f57\u5170", L"Violet"},
};

int accentPresetIndex(const std::string& hex)
{
    std::string up = hex;
    for (char& c : up) {
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
    }
    for (int i = 0; i < static_cast<int>(std::size(kAccentPresets)); ++i) {
        if (up == kAccentPresets[i].hex)
            return i;
    }
    return 0;
}

std::wstring readClipboardText()
{
    if (!::IsClipboardFormatAvailable(CF_UNICODETEXT) || !::OpenClipboard(nullptr))
        return {};
    std::wstring out;
    if (HANDLE h = ::GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* ptr = static_cast<const wchar_t*>(::GlobalLock(h))) {
            for (const wchar_t* p = ptr; *p && out.size() < 80; ++p) {
                if (*p == L'\r' || *p == L'\n' || *p == L'\t') {
                    if (!out.empty() && out.back() != L' ')
                        out.push_back(L' ');
                } else if (*p >= 0x20 && *p != 0x7F) {
                    out.push_back(*p);
                }
            }
            ::GlobalUnlock(h);
        }
    }
    ::CloseClipboard();
    while (!out.empty() && out.back() == L' ')
        out.pop_back();
    return out;
}

// Out-of-context WinEvents run on the subscribing UI thread. On Win10,
// Win+D can reparent the existing DefView without recreating the taskbar.
thread_local HWND s_desktopListener = nullptr;
thread_local bool s_zOrderQueued = false;

void CALLBACK desktopParentChanged(HWINEVENTHOOK, DWORD, HWND hwnd, LONG object, LONG child, DWORD, DWORD)
{
    if (!hwnd || object != OBJID_WINDOW || child != CHILDID_SELF || !s_desktopListener)
        return;
    wchar_t cls[64] {};
    if (::GetClassNameW(hwnd, cls, 64) && std::wstring_view(cls) == L"SHELLDLL_DefView")
        ::PostMessageW(s_desktopListener, kMsgDesktopParent, 0, 0);
}

void CALLBACK desktopZOrderChanged(HWINEVENTHOOK, DWORD, HWND hwnd, LONG object, LONG child, DWORD, DWORD)
{
    if (hwnd != ::GetDesktopWindow() || object != OBJID_CLIENT || child != CHILDID_SELF)
        return;
    if (s_desktopListener && !s_zOrderQueued && ::PostMessageW(s_desktopListener, kMsgDesktopZOrder, 0, 0))
        s_zOrderQueued = true;
}

BoxHost* s_hookHost = nullptr;
DWORD s_lastDesktopClickTick = 0;
POINT s_lastDesktopClickPt {};
POINT s_lastDesktopDownPt {};
bool s_haveDesktopDown = false;

bool isDesktopBlankHwnd(HWND hwnd)
{
    if (!hwnd)
        return false;
    wchar_t cls[64] {};
    if (::GetClassNameW(hwnd, cls, 64) <= 0)
        return false;
    const std::wstring_view leaf(cls);
    if (leaf != L"Progman" && leaf != L"WorkerW" && leaf != L"SHELLDLL_DefView" && leaf != L"SysListView32")
        return false;
    HWND root = ::GetAncestor(hwnd, GA_ROOT);
    if (!root)
        return false;
    wchar_t rootCls[64] {};
    if (::GetClassNameW(root, rootCls, 64) <= 0)
        return false;
    const std::wstring_view rootView(rootCls);
    return rootView == L"Progman" || rootView == L"WorkerW";
}

RectI logicalRect(const RECT& rect, UINT dpi)
{
    const auto logical = [scale = dpi / 96.0](LONG px) { return static_cast<int>(std::lround(px / scale)); };
    return {logical(rect.left), logical(rect.top), logical(rect.right), logical(rect.bottom)};
}

RectI dockedExpandedRect(const Box& b, const RectI& work, const std::string& edge)
{
    const int h = b.collapsed ? kCollapsedHeight : std::max(kMinBoxHeight, b.height);
    const int w = std::max(kMinBoxWidth, b.width);
    RectI r {b.x, b.y, b.x + w, b.y + h};
    if (edge == "top") {
        r.top = work.top;
        r.bottom = r.top + h;
    } else if (edge == "left") {
        r.left = work.left;
        r.right = r.left + w;
    } else {
        r.right = work.right;
        r.left = r.right - w;
    }
    return clampBoxRect(r, work, b.collapsed);
}

struct ScopedFlag {
    bool& flag;
    explicit ScopedFlag(bool& f) : flag(f) { flag = true; }
    ~ScopedFlag() { flag = false; }
    ScopedFlag(const ScopedFlag&) = delete;
    ScopedFlag& operator=(const ScopedFlag&) = delete;
};

struct ScopedDepth {
    int& depth;
    explicit ScopedDepth(int& d) : depth(d) { ++depth; }
    ~ScopedDepth() { --depth; }
    ScopedDepth(const ScopedDepth&) = delete;
    ScopedDepth& operator=(const ScopedDepth&) = delete;
};

template <class Fn>
struct ScopedExit {
    Fn fn;
    explicit ScopedExit(Fn f) : fn(std::move(f)) {}
    ~ScopedExit() { fn(); }
    ScopedExit(const ScopedExit&) = delete;
    ScopedExit& operator=(const ScopedExit&) = delete;
};
template <class Fn>
ScopedExit(Fn) -> ScopedExit<Fn>;

bool isDesktopToken(const std::string& raw)
{
    std::string s = winshun::trim(raw);
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return s == "%desktop%";
}

std::wstring lowerNameKey(std::wstring s)
{
    if (!s.empty())
        ::CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    return s;
}

bool copyTextToClipboard(const std::wstring& text)
{
    if (!::OpenClipboard(nullptr))
        return false;
    ::EmptyClipboard();
    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = ::GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        if (void* p = ::GlobalLock(mem)) {
            std::memcpy(p, text.c_str(), bytes);
            ::GlobalUnlock(mem);
            ::SetClipboardData(CF_UNICODETEXT, mem);
        } else {
            ::GlobalFree(mem);
        }
    }
    ::CloseClipboard();
    return mem != nullptr;
}

} // namespace

struct BoxHost::BoxWindow {
    std::string id;
    HWND hwnd = nullptr;
    Surface surface;
    RenderState state;
    std::vector<HitZone> hits;
    std::vector<FileEntry> rawItems;
    std::vector<std::wstring> subPathStack; // relative subfolder segments navigated into
    BoxDropTarget* dropTarget = nullptr;

    DragMode dragMode = DragMode::None;
    POINT dragStartScreen {};
    POINT itemPressClient {};
    std::wstring itemPressPath;
    bool selectOnRelease = false;
    bool toggleOnRelease = false;
    ULONGLONG reorderScrollTick = 0;

    std::wstring orderKey() const
    {
        std::wstring key;
        for (const auto& part : subPathStack)
            key += part + L"\\";
        return key;
    }

    Insertion insertionSlot(POINT screen) const
    {
        ::ScreenToClient(hwnd, &screen);
        if (screen.y < state.itemViewport.top)
            return {};
        if (state.visibleItems.empty())
            return {0};
        return BoxRenderer::insertionSlot(hits, screen, state.lastRenderedListView);
    }

    bool desktopRoot() const
    {
        const Tab* tab = state.box.currentTab();
        return tab && tab->kind == BoxKind::Folder && subPathStack.empty() && isDesktopToken(tab->folderPath);
    }
    std::string pressedTabId;
    int tabScroll = 0;
    POINT tabDragClient {};
    void clearTabDrag()
    {
        if (tabScroll)
            ::KillTimer(hwnd, kTimerTabScroll);
        tabScroll = 0;
        state.tabInsert = state.dragFirstTab = -1;
        pressedTabId.clear();
    }
    HitKind lastDownHitKind = HitKind::None;
    RECT dragStartWindowRect {};
    bool trackingMouse = false;

    BYTE fadeAlpha = 255;
    ULONGLONG fadeStartTick = 0;
    double scrollFromY = 0.0;
    double scrollPosY = 0.0;
    double scrollTargetY = 0.0;
    int scrollDir = 0;
    LARGE_INTEGER scrollStartQpc {};
    int scrollDragStartY = 0;
    int scrollDragStartScroll = 0;
    bool hasPainted = false;
    int dragHoverTab = -1;
    ULONGLONG dragHoverStartTick = 0;
    bool edgeExpanded = false;
    bool edgeExpandPending = false;
    bool pendingOwnerRestore = false;

    void stopWheel()
    {
        if (state.wheelMotion == WheelMotion::Idle)
            return;
        state.wheelMotion = WheelMotion::Idle;
        state.hoverIndex = -1;
        scrollDir = 0;
        scrollStartQpc.QuadPart = 0;
        ::KillTimer(hwnd, kTimerScroll);
    }

    void resetScroll()
    {
        stopWheel();
        state.scrollY = 0;
        scrollFromY = 0.0;
        scrollPosY = 0.0;
        scrollTargetY = 0.0;
    }
};

BoxHost::BoxHost(std::filesystem::path dataDir, HostCallbacks cb)
    : m_dataDir(std::move(dataDir))
    , m_cb(std::move(cb))
{
}

BoxHost::~BoxHost()
{
    stop();
}

void BoxHost::start(const LayoutState& initialLayout, const Look& look, const HostSettings& settings)
{
    {
        const std::lock_guard lock(m_mutex);
        m_layout = initialLayout;
        m_look = look;
        m_settings = settings;
        m_dirtyLayout = true;
    }
    m_stopRequested = false;
    m_thread = std::thread([this] { uiThreadMain(); });
}

void BoxHost::stop()
{
    m_stopRequested = true;
    if (m_hostHwnd && ::IsWindow(m_hostHwnd))
        ::PostMessageW(m_hostHwnd, kMsgStop, 0, 0);
    if (m_thread.joinable())
        m_thread.join();
    m_hostHwnd = nullptr;
}

void BoxHost::applyLayout(const LayoutState& layout)
{
    {
        const std::lock_guard lock(m_mutex);
        m_layout = layout;
        m_dirtyLayout = true;
    }
    if (m_hostHwnd)
        ::PostMessageW(m_hostHwnd, kMsgWake, 0, 0);
}

void BoxHost::applyLook(const Look& look)
{
    {
        const std::lock_guard lock(m_mutex);
        m_look = look;
        m_dirtyLook = true;
    }
    if (m_hostHwnd)
        ::PostMessageW(m_hostHwnd, kMsgWake, 0, 0);
}

void BoxHost::applySettings(const HostSettings& settings)
{
    {
        const std::lock_guard lock(m_mutex);
        m_settings = settings;
        m_look.boxOpacityPct = std::clamp(settings.boxOpacityPct, 0, 100);
        m_look.boxBlurPct = std::clamp(settings.boxBlurPct, 0, 100);
        m_dirtyLook = true;
    }
    if (m_hostHwnd)
        ::PostMessageW(m_hostHwnd, kMsgWake, 0, 0);
}

void BoxHost::applyAppearanceValues(int opacityPct, int blurPct, bool schedulePersist)
{
    const int op = std::clamp(opacityPct, 0, 100);
    const int bl = std::clamp(blurPct, 0, 100);
    bool changed = false;
    {
        const std::lock_guard lock(m_mutex);
        if (m_look.boxOpacityPct != op || m_look.boxBlurPct != bl
            || m_settings.boxOpacityPct != op || m_settings.boxBlurPct != bl) {
            m_look.boxOpacityPct = op;
            m_look.boxBlurPct = bl;
            m_settings.boxOpacityPct = op;
            m_settings.boxBlurPct = bl;
            m_dirtyPaintOnly = true;
            changed = true;
        }
        if (schedulePersist)
            m_pendingAppearanceSave = true;
    }
    if ((changed || schedulePersist) && m_hostHwnd)
        ::PostMessageW(m_hostHwnd, kMsgWake, 0, 0);
}

void BoxHost::setSmartItems(const std::string& tabId, std::vector<FileEntry> items, std::wstring notice)
{
    bool changed = false;
    {
        const std::lock_guard lock(m_mutex);
        auto it = m_smartCache.find(tabId);
        const bool itemsSame = (it != m_smartCache.end() && it->second == items);
        auto nit = m_smartNotices.find(tabId);
        const std::wstring prevNotice = (nit != m_smartNotices.end()) ? nit->second : std::wstring();
        const bool noticeSame = (prevNotice == notice);
        if (!itemsSame || !noticeSame) {
            m_smartCache[tabId] = std::move(items);
            if (notice.empty())
                m_smartNotices.erase(tabId);
            else
                m_smartNotices[tabId] = std::move(notice);
            m_dirtySmartTabs.insert(tabId);
            changed = true;
        }
    }
    if (changed && m_hostHwnd)
        ::PostMessageW(m_hostHwnd, kMsgWake, 0, 0);
}

void BoxHost::setNoteContent(const std::string& tabId, std::wstring text)
{
    {
        const std::lock_guard lock(m_mutex);
        m_noteCache[tabId] = std::move(text);
        m_dirtyLook = true;
    }
    if (m_hostHwnd)
        ::PostMessageW(m_hostHwnd, kMsgWake, 0, 0);
}

void BoxHost::togglePeek(const std::string& focusBoxId)
{
    setPeek(!m_peekActive.load(), focusBoxId);
}

void BoxHost::setPeek(bool active, const std::string& focusBoxId)
{
    m_peekActive = active;
    {
        const std::lock_guard lock(m_mutex);
        m_pendingFocusBox = focusBoxId;
    }
    if (m_hostHwnd)
        ::PostMessageW(m_hostHwnd, kMsgPeekChange, active ? 1 : 0, 0);
}

void BoxHost::toggleHidden()
{
    LayoutState snapshot;
    {
        const std::lock_guard lock(m_mutex);
        m_layout.hidden = !m_layout.hidden;
        if (m_layout.hidden)
            m_peekActive = false;
        m_dirtyLayout = true;
        snapshot = m_layout;
    }
    if (m_hostHwnd)
        ::PostMessageW(m_hostHwnd, kMsgWake, 0, 0);
    if (m_cb.onLayoutChanged)
        m_cb.onLayoutChanged(snapshot);
}

void BoxHost::togglePrivacy()
{
    LayoutState snapshot;
    {
        const std::lock_guard lock(m_mutex);
        m_layout.privacyMode = !m_layout.privacyMode;
        m_dirtyLook = true;
        snapshot = m_layout;
    }
    if (m_hostHwnd)
        ::PostMessageW(m_hostHwnd, kMsgWake, 0, 0);
    if (m_cb.onLayoutChanged)
        m_cb.onLayoutChanged(snapshot);
}

void BoxHost::refreshAllFolders()
{
    {
        const std::lock_guard lock(m_mutex);
        m_dirtyRefresh = true;
    }
    if (m_hostHwnd)
        ::PostMessageW(m_hostHwnd, kMsgWake, 0, 0);
}

void BoxHost::uiThreadMain()
{
    try {
        m_uiThreadId = ::GetCurrentThreadId();
        const HRESULT ole = ::OleInitialize(nullptr);
        m_taskbarMsg = taskbarCreatedMessage();

        WNDCLASSEXW hostWc {};
        hostWc.cbSize = sizeof(hostWc);
        hostWc.lpfnWndProc = hostWndProc;
        hostWc.hInstance = ::GetModuleHandleW(nullptr);
        hostWc.lpszClassName = kHostClass;
        ::RegisterClassExW(&hostWc);

        WNDCLASSEXW boxWc {};
        boxWc.cbSize = sizeof(boxWc);
        boxWc.style = CS_DBLCLKS;
        boxWc.lpfnWndProc = boxWndProc;
        boxWc.hInstance = ::GetModuleHandleW(nullptr);
        boxWc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
        boxWc.lpszClassName = kBoxClass;
        ::RegisterClassExW(&boxWc);

        m_hostHwnd = ::CreateWindowExW(0, kHostClass, L"", WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, ::GetModuleHandleW(nullptr), this);
        watchDesktopParent();
        m_zOrderHook = ::SetWinEventHook(EVENT_OBJECT_REORDER, EVENT_OBJECT_REORDER,
            nullptr, desktopZOrderChanged, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        m_desktopView = savedDesktopView();
        requestDesktopView();
        m_renderer = std::make_unique<BoxRenderer>();
        m_renderer->init();
        m_iconCache = std::make_unique<IconCache>([this] {
            if (!m_iconsDirty.exchange(true, std::memory_order_acq_rel) && m_hostHwnd && ::IsWindow(m_hostHwnd))
                ::PostMessageW(m_hostHwnd, kMsgIconsReady, 0, 0);
        });
        m_folderWatcher = std::make_unique<MultiFolderWatcher>([this](std::set<std::wstring> changed) {
            {
                const std::lock_guard lock(m_mutex);
                m_changedFolders.insert(changed.begin(), changed.end());
            }
            if (m_hostHwnd && ::IsWindow(m_hostHwnd))
                ::PostMessageW(m_hostHwnd, kMsgFolderChanged, 0, 0);
        });

        m_rename.setOnClosed([this](HWND owner) {
            for (auto& [id, bw] : m_windows) {
                if (bw->hwnd == owner) {
                    scheduleEdgeTuckIfOutside(*bw);
                    break;
                }
            }
        });

        processSync();

        ULONGLONG lastSlowInput = 0;
        MSG msg {};
        while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (m_stopRequested.load())
                break;
            if (msg.message == WM_KEYDOWN && m_cb.onLog) {
                const auto now = ::GetTickCount64();
                const DWORD delay = static_cast<DWORD>(now) - msg.time;
                if (delay >= 100 && now - lastSlowInput >= 5000) {
                    lastSlowInput = now;
                    m_cb.onLog("warning", std::string(m_rename.owner() ? "rename" : "box")
                        + " input queue_ms=" + std::to_string(delay));
                }
            }
            if (m_rename.handleKey(msg))
                continue;
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }

        cancelDesktopMenu();
        m_rename.stop();
        // Flush any debounced saves and restore OS timer resolution before destroying windows.
        flushPendingLayoutSave();
        flushPendingAppearanceSave();
        if (m_highResTimerActive) {
            ::timeEndPeriod(1);
            m_highResTimerActive = false;
        }
        m_wallpaperBlur.clear();
        // Clean up hooks, watchers, drop targets, windows, and renderer on this STA thread.
        s_desktopListener = nullptr;
        s_zOrderQueued = false;
        if (m_zOrderHook)
            ::UnhookWinEvent(m_zOrderHook);
        m_zOrderHook = nullptr;
        if (m_desktopParentHook)
            ::UnhookWinEvent(m_desktopParentHook);
        m_desktopParentHook = nullptr;
        if (m_mouseHook) {
            ::UnhookWindowsHookEx(m_mouseHook);
            m_mouseHook = nullptr;
        }
        if (s_hookHost == this)
            s_hookHost = nullptr;
        if (m_hidIconsForDesktopDblClick && winshun::env("WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE") != "1") {
            m_hidIconsForDesktopDblClick = false;
            setDesktopIconsVisible(true);
        }
        m_tooltip.hide();
        m_folderWatcher.reset();
        for (auto& [id, bw] : m_windows) {
            if (bw->hwnd) {
                if (bw->dropTarget) {
                    ::RevokeDragDrop(bw->hwnd);
                    bw->dropTarget->Release();
                    bw->dropTarget = nullptr;
                }
                ::DestroyWindow(bw->hwnd);
                bw->hwnd = nullptr;
            }
        }
        m_windows.clear();
        m_pendingView = {};
        m_iconCache.reset();
        m_renderer.reset();
        if (m_hostHwnd) {
            ::DestroyWindow(m_hostHwnd);
            m_hostHwnd = nullptr;
        }
        if (SUCCEEDED(ole))
            ::OleUninitialize();
    } catch (...) {
        if (m_cb.onLog)
            m_cb.onLog("error", "BoxHost UI thread crashed unexpectedly");
    }
}

LRESULT CALLBACK BoxHost::hostWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto* self = reinterpret_cast<BoxHost*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    if (!self)
        return ::DefWindowProcW(hwnd, msg, wp, lp);

    if (msg == kMsgStop) {
        ::PostQuitMessage(0);
        return 0;
    }
    if (msg == WM_COPYDATA) {
        const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lp);
        if (cds && cds->dwData == kCopyDataDeskBoxCmd && cds->lpData && cds->cbData > 0 && cds->cbData <= 256) {
            std::string cmd(static_cast<const char*>(cds->lpData), cds->cbData);
            while (!cmd.empty() && (cmd.back() == '\0' || cmd.back() == '\r' || cmd.back() == '\n'))
                cmd.pop_back();
            if (!cmd.empty() && self->m_cb.onExternalCommand)
                self->m_cb.onExternalCommand(cmd);
            return TRUE;
        }
        return FALSE;
    }
    // Shell drag/drop and popup menus pump messages. Never destroy their owner mid-call.
    if (msg == WM_TIMER && wp == kTimerHostDeferredLayout) {
        if (!self->m_dragActive && !self->m_menuOpen) {
            ::KillTimer(hwnd, wp);
            self->rebuildWindows();
            self->rebuildWatchers();
        }
        return 0;
    }
    if (msg == kMsgDesktopView) {
        auto& pending = self->m_pendingView;
        if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto view = pending.get();
            if (view && *view != self->m_desktopView) {
                self->m_desktopView = *view;
                if (!self->m_placedIcons.empty())
                    ::SetTimer(hwnd, kTimerHostDeferredLayout, 100, nullptr);
            }
        }
        return 0;
    }
    if (msg == kMsgWake) {
        self->processSync();
        return 0;
    }
    if (msg == kMsgIconsReady) {
        // Coalesce burst icon arrivals into ~30 Hz batch repaints instead of painting per icon.
        ::SetTimer(hwnd, kTimerHostIconFlush, 32, nullptr);
        return 0;
    }
    if (msg == WM_TIMER && wp == kTimerHostIconFlush) {
        ::KillTimer(hwnd, kTimerHostIconFlush);
        self->m_iconsDirty.store(false, std::memory_order_release);
        for (auto& [id, bw] : self->m_windows) {
            if (!bw->hwnd || !::IsWindowVisible(bw->hwnd) || bw->state.box.collapsed || bw->state.capsuleMode)
                continue;
            const Tab* t = bw->state.box.currentTab();
            if ((!bw->state.desktopIcon && (!t || t->kind == BoxKind::Note)) || bw->state.visibleItems.empty())
                continue;
            self->paintBox(*bw);
        }
        return 0;
    }
    if (msg == WM_TIMER && wp == kTimerHostIdleTrim) {
        ::KillTimer(hwnd, kTimerHostIdleTrim);
        self->trimIdleResources();
        return 0;
    }
    if (msg == WM_TIMER && wp == kTimerHostSaveLayout) {
        ::KillTimer(hwnd, kTimerHostSaveLayout);
        self->flushPendingLayoutSave();
        return 0;
    }
    if (msg == WM_TIMER && wp == kTimerHostSaveAppearance) {
        ::KillTimer(hwnd, kTimerHostSaveAppearance);
        self->flushPendingAppearanceSave();
        return 0;
    }
    if (msg == kMsgFolderChanged) {
        std::set<std::wstring> changed;
        {
            const std::lock_guard lock(self->m_mutex);
            changed.swap(self->m_changedFolders);
        }
        if (changed.empty())
            return 0;
        const std::wstring pubDesktop = publicDesktopFolder();
        FolderCache cache;
        if (!self->m_placedIcons.empty()
            && (changed.contains(pubDesktop) || changed.contains(winshun::wide(resolveKnownPath("%DESKTOP%"))))) {
            LayoutState layout;
            {
                const std::lock_guard lock(self->m_mutex);
                layout = self->m_layout;
            }
            self->syncDesktopIcons(layout, cache);
        }
        for (auto& [id, bw] : self->m_windows) {
            const Tab* t = bw->state.box.currentTab();
            if (!t || t->kind != BoxKind::Folder)
                continue;
            const std::wstring dir = self->resolveTabFolder(*bw, *t);
            const bool affects = changed.contains(dir)
                || (bw->subPathStack.empty() && isDesktopToken(t->folderPath) && !pubDesktop.empty() && changed.contains(pubDesktop));
            if (affects) {
                self->refreshBoxContent(*bw, true, &cache);
                self->paintBox(*bw);
            }
        }
        return 0;
    }
    // Observe deactivation once on the host, not on each box. Focus can
    // move between boxes, the rename editor and menus during a single Peek.
    if (msg == WM_ACTIVATEAPP && !wp && self->m_peekActive.load()) {
        self->setPeek(false);
        return 0;
    }
    if (msg == kMsgPeekChange) {
        const bool active = wp != 0;
        std::string focusId;
        {
            const std::lock_guard lock(self->m_mutex);
            focusId = self->m_pendingFocusBox;
            self->m_pendingFocusBox.clear();
            if (active && self->m_layout.hidden)
                self->m_layout.hidden = false;
        }
        self->applyZOrderAll(active, focusId);
        return 0;
    }
    if (msg == kMsgDesktopDblClick) {
        self->handleDesktopBlankDoubleClick();
        return 0;
    }
    if (self->m_taskbarMsg != 0 && msg == self->m_taskbarMsg) {
        self->watchDesktopParent();
        self->requestDesktopView();
        self->applyZOrderAll(false);
        return 0;
    }
    if (msg == kMsgDesktopParent) {
        if (!self->m_peekActive.load())
            self->reconcileDesktopLayer();
        return 0;
    }
    if (msg == kMsgDesktopZOrder) {
        s_zOrderQueued = false;
        if (!self->m_peekActive.load())
            self->reconcileDesktopLayer();
        return 0;
    }
    if (msg == WM_SETTINGCHANGE && wp == SPI_SETDESKWALLPAPER) {
        self->m_wallpaperBlur.clear();
        for (auto& [id, bw] : self->m_windows) {
            if (bw->hwnd && ::IsWindowVisible(bw->hwnd))
                self->paintBox(*bw);
        }
        return 0;
    }
    if (msg == WM_SETTINGCHANGE || msg == WM_THEMECHANGED || msg == WM_DISPLAYCHANGE) {
        self->requestDesktopView();
        if (msg != WM_DISPLAYCHANGE && (!self->m_placedIcons.empty()
                || (msg == WM_SETTINGCHANGE && wp == SPI_SETWORKAREA)))
            ::SetTimer(hwnd, kTimerHostDeferredLayout, 100, nullptr);
    }
    if (msg == WM_DISPLAYCHANGE) {
        self->m_wallpaperBlur.clear();
        self->rebuildWindows();
        return 0;
    }
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}

void BoxHost::processSync()
{
    wsplugin::Working working;
    bool needLayout = false;
    bool needLook = false;
    bool needPaintOnly = false;
    bool needRefresh = false;
    bool scheduleAppearSave = false;
    std::set<std::string> dirtySmart;
    {
        const std::lock_guard lock(m_mutex);
        needLayout = m_dirtyLayout;
        needLook = m_dirtyLook;
        needPaintOnly = m_dirtyPaintOnly;
        needRefresh = m_dirtyRefresh;
        scheduleAppearSave = m_pendingAppearanceSave;
        dirtySmart.swap(m_dirtySmartTabs);
        m_dirtyLayout = m_dirtyLook = m_dirtyPaintOnly = m_dirtyRefresh = false;
    }

    if (scheduleAppearSave && m_hostHwnd && ::IsWindow(m_hostHwnd))
        ::SetTimer(m_hostHwnd, kTimerHostSaveAppearance, 220, nullptr);

    updateDesktopHook();
    if (needLayout) {
        rebuildWindows();
        rebuildWatchers();
    } else if (needLook || needRefresh) {
        if (needRefresh)
            rebuildWatchers();
        FolderCache cache;
        for (auto& [id, bw] : m_windows) {
            refreshBoxContent(*bw, needRefresh, needRefresh ? &cache : nullptr);
            if (bw->hwnd && ::IsWindowVisible(bw->hwnd))
                paintBox(*bw);
        }
    } else if (needPaintOnly) {
        for (auto& [id, bw] : m_windows) {
            if (bw->hwnd && ::IsWindowVisible(bw->hwnd))
                paintBox(*bw);
        }
    } else if (!dirtySmart.empty()) {
        for (auto& [id, bw] : m_windows) {
            const Tab* t = bw->state.box.currentTab();
            if (t && t->kind == BoxKind::Smart && dirtySmart.contains(t->id)) {
                refreshBoxContent(*bw, false);
                if (bw->hwnd && ::IsWindowVisible(bw->hwnd))
                    paintBox(*bw);
            }
        }
    }
}

void BoxHost::trimIdleResources()
{
    if (m_rename.owner()) {
        ::SetTimer(m_hostHwnd, kTimerHostIdleTrim, 15000, nullptr);
        return;
    }
    if (m_menuOpen)
        return;
    for (const auto& [id, bw] : m_windows) {
        if (bw->dragMode != DragMode::None || bw->state.wheelMotion != WheelMotion::Idle || bw->fadeAlpha != 255)
            return;
    }
    // DWM retains its own composited texture for UpdateLayeredWindow windows, so we can
    // safely release the process-local DIBs, software D2D target, and stale icon bitmaps.
    m_tooltip.hide();
    m_wallpaperBlur.clear();
    for (auto& [id, bw] : m_windows) {
        if (!::IsWindowVisible(bw->hwnd))
            bw->state.displayedIcons.clear();
        bw->surface.reset();
    }
    if (m_renderer)
        m_renderer->trimIdle();
    if (m_iconCache)
        m_iconCache->trimIdle();
    ::HeapCompact(::GetProcessHeap(), 0);
    ::SetProcessWorkingSetSizeEx(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
}

LRESULT CALLBACK BoxHost::desktopMouseProc(int nCode, WPARAM wp, LPARAM lp)
{
    if (nCode == HC_ACTION && s_hookHost && s_hookHost->m_hostHwnd) {
        const auto* ms = reinterpret_cast<const MSLLHOOKSTRUCT*>(lp);
        if (ms && (ms->flags & LLMHF_INJECTED) == 0) {
            if (wp == WM_LBUTTONDOWN) {
                s_lastDesktopDownPt = ms->pt;
                s_haveDesktopDown = true;
            } else if (wp == WM_LBUTTONUP) {
                const bool wasDrag = s_haveDesktopDown
                    && (std::abs(ms->pt.x - s_lastDesktopDownPt.x) > 12
                        || std::abs(ms->pt.y - s_lastDesktopDownPt.y) > 12);
                s_haveDesktopDown = false;
                if (wasDrag) {
                    s_lastDesktopClickTick = 0;
                } else {
                    HWND under = ::WindowFromPoint(ms->pt);
                    if (isDesktopBlankHwnd(under)) {
                        const DWORD now = ms->time;
                        const DWORD dblMs = std::max<DWORD>(350, ::GetDoubleClickTime());
                        // Physical-pixel tolerance forgiving enough for 150%/200% DPI hand jitter.
                        const int tolX = std::max(10, ::GetSystemMetrics(SM_CXDOUBLECLK) * 2);
                        const int tolY = std::max(10, ::GetSystemMetrics(SM_CYDOUBLECLK) * 2);
                        const int dx = std::abs(ms->pt.x - s_lastDesktopClickPt.x);
                        const int dy = std::abs(ms->pt.y - s_lastDesktopClickPt.y);
                        if (s_lastDesktopClickTick != 0 && (now - s_lastDesktopClickTick) <= dblMs
                            && dx <= tolX && dy <= tolY) {
                            s_lastDesktopClickTick = 0;
                            ::PostMessageW(s_hookHost->m_hostHwnd, kMsgDesktopDblClick, 0, 0);
                        } else {
                            s_lastDesktopClickTick = now;
                            s_lastDesktopClickPt = ms->pt;
                        }
                    } else {
                        s_lastDesktopClickTick = 0;
                    }
                }
            }
        }
    }
    return ::CallNextHookEx(nullptr, nCode, wp, lp);
}

void BoxHost::watchDesktopParent()
{
    if (m_desktopParentHook)
        ::UnhookWinEvent(m_desktopParentHook);
    s_desktopListener = m_hostHwnd;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(::GetShellWindow(), &pid);
    m_desktopParentHook = ::SetWinEventHook(EVENT_OBJECT_PARENTCHANGE, EVENT_OBJECT_PARENTCHANGE,
        nullptr, desktopParentChanged, pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
}

void BoxHost::reconcileDesktopLayer(HWND host)
{
    if (m_peekActive.load() || m_reconcilingZOrder > 0)
        return;
    if (!host)
        host = findDesktopHost();
    if (!host || !::IsWindow(host))
        return;
    std::vector<HWND> visible;
    std::vector<HWND> pending;
    visible.reserve(m_windows.size());
    for (const auto& [id, bw] : m_windows) {
        if (!bw->hwnd || !::IsWindowVisible(bw->hwnd))
            continue;
        visible.push_back(bw->hwnd);
        if (bw->pendingOwnerRestore)
            pending.push_back(bw->hwnd);
    }
    if (visible.empty())
        return;
    const ScopedDepth guard(m_reconcilingZOrder);
    keepBoxesAboveDesktop(visible, pending, host);
}

void BoxHost::updateDesktopHook()
{
    bool want = false;
    {
        const std::lock_guard lock(m_mutex);
        want = m_settings.doubleClickHide && !m_layout.nativeDesktop;
    }
    if (winshun::env("WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE") == "1")
        want = false;
    if (want && !m_mouseHook) {
        s_hookHost = this;
        s_lastDesktopClickTick = 0;
        s_haveDesktopDown = false;
        m_mouseHook = ::SetWindowsHookExW(WH_MOUSE_LL, desktopMouseProc, ::GetModuleHandleW(nullptr), 0);
        if (!m_mouseHook && m_cb.onLog)
            m_cb.onLog("warning", "SetWindowsHookExW(WH_MOUSE_LL) failed for doubleClickHide");
    } else if (!want && m_mouseHook) {
        ::UnhookWindowsHookEx(m_mouseHook);
        m_mouseHook = nullptr;
        if (s_hookHost == this)
            s_hookHost = nullptr;
    }
}

void BoxHost::handleDesktopBlankDoubleClick()
{
    bool nowHidden = false;
    {
        const std::lock_guard lock(m_mutex);
        if (m_layout.nativeDesktop)
            return;
        m_layout.hidden = !m_layout.hidden;
        nowHidden = m_layout.hidden;
    }
    if (nowHidden) {
        m_peekActive = false;
        m_rename.close();
        cancelDesktopMenu();
        if (winshun::env("WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE") != "1" && desktopIconsVisible()) {
            m_hidIconsForDesktopDblClick = true;
            setDesktopIconsVisible(false);
        }
        for (auto& [id, bw] : m_windows) {
            if (bw->hwnd)
                ::ShowWindow(bw->hwnd, SW_HIDE);
        }
    } else {
        if (m_hidIconsForDesktopDblClick && winshun::env("WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE") != "1") {
            m_hidIconsForDesktopDblClick = false;
            setDesktopIconsVisible(true);
        }
        const ScopedDepth zGuard(m_reconcilingZOrder);
        for (auto& [id, bw] : m_windows) {
            if (!bw->hwnd)
                continue;
            showBoxWindow(bw->hwnd, false);
            if (bw->state.box.edgeDock)
                setEdgeCapsuleState(*bw, true);
            else
                startFadeIn(*bw);
        }
    }
    saveAndNotifyLayout();
}

void BoxHost::startFadeIn(BoxWindow& bw)
{
    if (!bw.hwnd || !::IsWindow(bw.hwnd))
        return;
    bw.fadeAlpha = 36;
    bw.fadeStartTick = ::GetTickCount64();
    syncAnimationTimerResolution();
    ::SetTimer(bw.hwnd, kTimerFade, 7, nullptr);
    RECT rc {};
    if (::GetWindowRect(bw.hwnd, &rc) && bw.surface.dc
        && bw.surface.width == (rc.right - rc.left) && bw.surface.height == (rc.bottom - rc.top)) {
        presentBox(bw);
    } else {
        paintBox(bw);
    }
}

void BoxHost::flushPendingAppearanceSave()
{
    int op = 72;
    int bl = 60;
    {
        const std::lock_guard lock(m_mutex);
        if (!m_pendingAppearanceSave)
            return;
        m_pendingAppearanceSave = false;
        op = m_settings.boxOpacityPct;
        bl = m_settings.boxBlurPct;
    }
    if (m_cb.onPersistAppearance)
        m_cb.onPersistAppearance(op, bl);
}

void BoxHost::syncAnimationTimerResolution()
{
    bool anyActive = false;
    for (const auto& [id, bw] : m_windows) {
        if (bw->state.wheelMotion == WheelMotion::Glide || bw->fadeAlpha < 255) {
            anyActive = true;
            break;
        }
    }
    if (anyActive && !m_highResTimerActive) {
        if (::timeBeginPeriod(1) == TIMERR_NOERROR)
            m_highResTimerActive = true;
    } else if (!anyActive && m_highResTimerActive) {
        ::timeEndPeriod(1);
        m_highResTimerActive = false;
    }
}

bool BoxHost::canEdgeTuck(const BoxWindow& bw) const
{
    return bw.state.box.edgeDock && bw.edgeExpanded && !bw.state.capsuleMode
        && !m_menuOpen && !m_dragActive && !m_peekActive.load()
        && bw.dragMode == DragMode::None
        && !bw.state.searchActive && bw.state.filterQuery.empty()
        && !bw.state.dropActive
        && m_rename.owner() != bw.hwnd;
}

int BoxHost::edgeExpandDelayMs()
{
    const std::lock_guard lock(m_mutex);
    return std::clamp(m_settings.edgeExpandDelayMs, 0, 2000);
}

int BoxHost::edgeCollapseDelayMs()
{
    const std::lock_guard lock(m_mutex);
    return std::clamp(m_settings.edgeCollapseDelayMs, 0, 3000);
}

void BoxHost::cancelEdgeExpand(BoxWindow& bw)
{
    if (bw.hwnd)
        ::KillTimer(bw.hwnd, kTimerEdgeExpand);
    bw.edgeExpandPending = false;
}

void BoxHost::scheduleEdgeTuckIfOutside(BoxWindow& bw)
{
    if (!bw.hwnd || !::IsWindow(bw.hwnd) || !canEdgeTuck(bw))
        return;
    POINT cur {};
    RECT rc {};
    if (::GetCursorPos(&cur) && ::GetWindowRect(bw.hwnd, &rc) && ::PtInRect(&rc, cur))
        return;
    const int delayMs = edgeCollapseDelayMs();
    if (delayMs <= 0)
        setEdgeCapsuleState(bw, true);
    else
        ::SetTimer(bw.hwnd, kTimerEdgeTuck, static_cast<UINT>(delayMs), nullptr);
}

void BoxHost::scheduleEdgeTuckForId(const std::string& boxId)
{
    if (auto it = m_windows.find(boxId); it != m_windows.end())
        scheduleEdgeTuckIfOutside(*it->second);
}

void BoxHost::setEdgeCapsuleState(BoxWindow& bw, bool capsule)
{
    if (!bw.hwnd || !::IsWindow(bw.hwnd))
        return;
    RECT cur {};
    ::GetWindowRect(bw.hwnd, &cur);
    UINT dpi = dpiForWindow(bw.hwnd);
    const RectI work = workAreaLogicalForRect(cur, &dpi);

    if (bw.state.box.dockEdge.empty()) {
        const RectI boxR {bw.state.box.x, bw.state.box.y, bw.state.box.x + bw.state.box.width, bw.state.box.y + bw.state.box.height};
        bw.state.box.dockEdge = nearestDockEdge(boxR, work);
    }
    const RectI expanded = dockedExpandedRect(bw.state.box, work, bw.state.box.dockEdge);
    bw.state.box.x = expanded.left;
    if (bw.state.box.dockEdge == "top")
        bw.state.box.y = expanded.top;

    cancelEdgeExpand(bw);
    if (capsule) {
        ::KillTimer(bw.hwnd, kTimerEdgeTuck);
        bw.state.capsuleMode = true;
        bw.edgeExpanded = false;
        const RectI cap = edgeCapsuleRect(expanded, work, bw.state.box.dockEdge);
        const auto px = boxPixelRect(cap, dpi);
        ::SetWindowPos(bw.hwnd, nullptr, px.left, px.top, px.width(), px.height(), SWP_NOZORDER | SWP_NOACTIVATE);
        paintBox(bw);
    } else {
        ::KillTimer(bw.hwnd, kTimerEdgeTuck);
        bw.state.capsuleMode = false;
        bw.edgeExpanded = true;
        const auto px = boxPixelRect(expanded, dpi);
        ::SetWindowPos(bw.hwnd, nullptr, px.left, px.top, px.width(), px.height(), SWP_NOZORDER | SWP_NOACTIVATE);
        startFadeIn(bw);
    }
}

std::vector<RectI> BoxHost::siblingRects(const BoxWindow& bw, UINT dpi) const
{
    std::vector<RectI> siblings;
    for (const auto& [id, other] : m_windows) {
        if (other->state.desktopIcon || id == bw.id || !other->hwnd || !::IsWindowVisible(other->hwnd))
            continue;
        RECT rc {};
        if (::GetWindowRect(other->hwnd, &rc))
            siblings.push_back(logicalRect(rc, dpi));
    }
    return siblings;
}

BoxHost::BoxWindow* BoxHost::findBoxWindowAtScreen(POINT pt, const std::string& excludeId)
{
    for (auto& [id, bw] : m_windows) {
        if (bw->state.desktopIcon || id == excludeId || !bw->hwnd || !::IsWindowVisible(bw->hwnd))
            continue;
        RECT rc {};
        if (::GetWindowRect(bw->hwnd, &rc) && ::PtInRect(&rc, pt))
            return bw.get();
    }
    return nullptr;
}

BoxHost::BoxWindow* BoxHost::findBoxHeaderAtScreen(POINT pt, const std::string& excludeId)
{
    for (auto& [id, bw] : m_windows) {
        if (bw->state.desktopIcon || bw->state.capsuleMode || id == excludeId || !bw->hwnd || !::IsWindowVisible(bw->hwnd))
            continue;
        RECT rc {};
        if (!::GetWindowRect(bw->hwnd, &rc))
            continue;
        const UINT dpi = dpiForWindow(bw->hwnd);
        const int headerPx = static_cast<int>(std::lround(static_cast<double>(kCollapsedHeight) * dpi / 96.0));
        RECT headerRc = rc;
        headerRc.bottom = std::min(rc.bottom, rc.top + std::max(1, headerPx));
        if (::PtInRect(&headerRc, pt))
            return bw.get();
    }
    return nullptr;
}

void BoxHost::clearTabDropHighlights()
{
    for (auto& [id, bw] : m_windows) {
        bool changed = false;
        if (bw->state.tabDropTarget) {
            bw->state.tabDropTarget = false;
            changed = true;
        }
        if (!bw->state.mergeTargetTitle.empty()) {
            bw->state.mergeTargetTitle.clear();
            changed = true;
        }
        if (changed)
            paintBox(*bw);
    }
}

void BoxHost::switchActiveTab(BoxWindow& bw, int nextIndex)
{
    if (nextIndex < 0 || nextIndex >= static_cast<int>(bw.state.box.tabs.size()) || nextIndex == bw.state.box.activeTab)
        return;
    bw.state.box.activeTab = nextIndex;
    bw.subPathStack.clear();
    bw.state.filterQuery.clear();
    bw.state.searchActive = false;
    bw.state.searchCaretVisible = false;
    bw.state.otherTabMatchIndex = -1;
    bw.state.otherTabMatchCount = 0;
    bw.state.otherTabMatchTitle.clear();
    ::KillTimer(bw.hwnd, kTimerCaret);
    bw.resetScroll();
    bw.state.selection = {};
    refreshBoxContent(bw, true);
    rebuildWatchers();
    paintBox(bw);
    saveAndNotifyLayout();
}

void BoxHost::showTabOverflowMenu(BoxWindow& bw, const RECT& anchorClientRect)
{
    if (bw.state.box.tabs.size() < 2)
        return;
    Look look;
    {
        const std::lock_guard lock(m_mutex);
        look = m_look;
    }
    std::vector<MenuEntry> entries;
    entries.reserve(bw.state.box.tabs.size());
    for (int i = 0; i < static_cast<int>(bw.state.box.tabs.size()); ++i) {
        const Tab& t = bw.state.box.tabs[static_cast<std::size_t>(i)];
        const PhIcon icon = t.kind == BoxKind::Smart ? PhIcon::Sparkle
            : t.kind == BoxKind::Note                ? PhIcon::NotePencil
                                                     : PhIcon::Folder;
        entries.push_back(MenuEntry {
            .id = i + 1,
            .text = winshun::wide(t.title),
            .checked = (i == bw.state.box.activeTab),
            .icon = icon,
        });
    }
    POINT tl {anchorClientRect.left, anchorClientRect.top};
    POINT br {anchorClientRect.right, anchorClientRect.bottom};
    ::ClientToScreen(bw.hwnd, &tl);
    ::ClientToScreen(bw.hwnd, &br);
    const RECT anchorScreen {tl.x, tl.y, br.x, br.y};
    const POINT pt {tl.x, br.y};
    const std::string boxId = bw.id;
    const ScopedExit tuckCheck {[this, boxId] { scheduleEdgeTuckForId(boxId); }};
    int cmd = 0;
    {
        const ScopedFlag guard {m_menuOpen};
        cmd = showThemedMenu(bw.hwnd, pt, look, entries, &anchorScreen);
    }
    if (cmd >= 1 && cmd <= static_cast<int>(bw.state.box.tabs.size()))
        switchActiveTab(bw, cmd - 1);
}

bool BoxHost::sameDragView(const BoxWindow& bw) const
{
    const Tab* tab = bw.state.box.currentTab();
    return m_dragSource == &bw && tab && tab->id == m_dragTab && bw.orderKey() == m_dragFolder;
}

bool BoxHost::canInsertIcon(const BoxWindow& bw) const
{
    if (m_fileOrigin != FileOrigin::DesktopIcon || !bw.desktopRoot() || bw.state.globalPrivacy
        || bw.state.box.privacy || !m_dragSource || m_dragSource->state.visibleItems.empty())
        return false;
    const auto& item = m_dragSource->state.visibleItems.front();
    return matchesCategoryFilter(bw.state.box.currentTab()->filterMode, item.isFolder, item.ext)
        && (bw.state.filterQuery.empty() || matchesQuery(item.name, bw.state.filterQuery));
}

void BoxHost::placeReturnedIcon(BoxWindow& bw, const FilePaths& paths, int slot)
{
    auto& state = bw.state;
    const auto& items = state.visibleItems;
    const auto found = std::ranges::find(items, paths.front(), &FileEntry::fullPath);
    if (found == items.end())
        return;

    // The preview excluded this icon. Refresh has just reinserted it in sort order.
    slot = std::min(slot, static_cast<int>(items.size()) - 1);
    const int current = static_cast<int>(found - items.begin());
    reorderItems(bw, paths, current < slot ? slot + 1 : slot);
    state.selection.select(items, slot);

    // Appending to a full grid row can push the new item below the viewport.
    const int top = (slot / state.itemsPerRow) * state.scrollRowStepPx;
    const int height = state.itemViewport.bottom - state.itemViewport.top;
    const int minY = std::max(0, top + state.scrollRowStepPx - height);
    const int y = std::clamp(state.scrollY, std::min(top, minY), top);
    bw.resetScroll();
    state.scrollY = y;
    bw.scrollPosY = bw.scrollTargetY = y;
}

bool BoxHost::reorderItems(BoxWindow& bw, const FilePaths& paths, int slot)
{
    Tab* tab = bw.state.box.currentTab();
    if (!tab)
        return false;
    auto order = reorderedPaths(bw.state.visibleItems, paths, slot);
    if (order.empty())
        return false;
    if (!bw.state.filterQuery.empty()) {
        // Reorder just the matching slots. Clearing a search must not shuffle hidden files.
        auto filter = std::exchange(bw.state.filterQuery, {});
        refreshBoxContent(bw, false);
        bw.state.filterQuery = std::move(filter);
        const std::set<std::wstring> matches(order.begin(), order.end());
        auto next = order.begin();
        FilePaths all;
        for (const auto& item : bw.state.visibleItems) {
            if (!matches.contains(item.fullPath))
                all.push_back(item.fullPath);
            else if (next != order.end())
                all.push_back(*next++);
        }
        if (next == order.end() && all.size() == bw.state.visibleItems.size())
            order = std::move(all);
    }
    tab->manualOrders[bw.orderKey()] = std::move(order);
    refreshBoxContent(bw, false);
    return true;
}

bool BoxHost::acceptsDrop(const BoxWindow& bw) const
{
    const Tab* tab = bw.state.box.currentTab();
    if (bw.state.box.collapsed || !tab)
        return false;
    if (sameDragView(bw))
        return bw.state.insertion.slot >= 0;
    if (tab->kind != BoxKind::Folder)
        return false;
    // All desktop categories share the same folder. A loose icon can be put
    // back in it, but moving a categorized file to itself would be misleading.
    return m_fileOrigin != FileOrigin::DesktopBox || !bw.desktopRoot();
}

void BoxHost::dragItems(BoxWindow& bw, const FilePaths& paths)
{
    if (paths.empty() || m_dragActive || bw.state.globalPrivacy || bw.state.box.privacy)
        return;
    const HWND owner = bw.hwnd;
    const std::string id = bw.id;
    const ScopedExit tuckCheck {[this, id] { scheduleEdgeTuckForId(id); }};
    const bool desktop = bw.state.desktopIcon || bw.desktopRoot();
    bool hideNative = false;
    {
        const std::lock_guard lock(m_mutex);
        hideNative = m_layout.hideDesktopIcons;
    }
    Surface surface;
    FileDragImage image;
    if (paths.size() == 1) {
        const auto item = BoxRenderer::hitTest(bw.hits, bw.itemPressClient.x, bw.itemPressClient.y);
        const auto& items = bw.state.visibleItems;
        if (item.kind == HitKind::Item && item.index >= 0 && item.index < static_cast<int>(items.size())
            && items[item.index].fullPath == paths.front()) {
            Look look;
            {
                const std::lock_guard lock(m_mutex);
                look = m_look;
            }
            image = m_renderer->dragImage(surface, look, bw.state, item, bw.itemPressClient);
        }
    }
    FileDragResult result;
    {
        const ScopedFlag dragging(m_dragActive);
        m_fileOrigin = bw.state.desktopIcon ? FileOrigin::DesktopIcon : desktop ? FileOrigin::DesktopBox : FileOrigin::Other;
        m_restoreIcon.reset();
        m_reorderSlot = -1;
        m_dragSource = &bw;
        m_dragTab = bw.state.box.currentTab() ? bw.state.box.currentTab()->id : "";
        m_dragFolder = bw.orderKey();
        std::function<bool(POINT)> hit;
        if (desktop && hideNative && !desktopIconsVisible())
            hit = [](POINT pt) { return isDesktopBlankHwnd(::WindowFromPoint(pt)); };
        result = startShellFileDrag(paths, std::move(hit), image);
        m_dragSource = nullptr;
        m_fileOrigin = FileOrigin::Other;
    }
    if (FAILED(result.status) && m_cb.onLog)
        m_cb.onLog("warning", "Shell file drag HRESULT=" + std::to_string(result.status));

    if (m_reorderSlot >= 0) {
        if (reorderItems(bw, paths, m_reorderSlot)) {
            paintBox(bw);
            saveAndNotifyLayout();
        }
        return;
    }
    if (result.desktopPoint || m_restoreIcon) {
        std::vector<DesktopPosition> positions;
        if (result.desktopPoint) {
            const POINT pt = *result.desktopPoint;
            MONITORINFO mi {sizeof(mi)};
            if (!::GetMonitorInfoW(::MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi))
                return;
            const RectI work {mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom};
            std::vector<RectI> occupied;
            for (const auto& [key, other] : m_windows) {
                RECT r {};
                if (other.get() == &bw && bw.state.desktopIcon)
                    continue;
                if (::GetWindowRect(other->hwnd, &r))
                    occupied.push_back({r.left, r.top, r.right, r.bottom});
            }
            const auto metrics = desktopIconMetrics(m_desktopView, dpiForRect(work));
            DesktopPosition center {pt.x, pt.y};
            if (bw.state.desktopIcon && image.side > 0) {
                center.x += image.side / 2 - image.hotspot.x;
                center.y += image.side / 2 - image.hotspot.y;
            }
            positions = desktopGroupPositions(center, work, metrics, std::move(occupied), paths.size());
        }
        LayoutState layout;
        {
            const std::lock_guard lock(m_mutex);
            if (m_restoreIcon)
                m_layout.desktopIcons.erase(paths.front());
            else if (m_layout.hideDesktopIcons) {
                for (std::size_t i = 0; i < positions.size(); ++i)
                    m_layout.desktopIcons[paths[i]] = positions[i];
            }
            layout = m_layout;
        }
        FolderCache cache;
        syncDesktopIcons(layout, cache);
        for (auto& [key, box] : m_windows) {
            if (!box->desktopRoot())
                continue;
            box->state.selection = {};
            refreshBoxContent(*box, true, &cache);
            if (m_restoreIcon && key == m_restoreIcon->target && m_restoreIcon->slot >= 0)
                placeReturnedIcon(*box, paths, m_restoreIcon->slot);
            paintBox(*box);
        }
        rebuildWatchers();
        saveAndNotifyLayout(true);
    } else if (auto it = m_windows.find(id); it != m_windows.end() && it->second->hwnd == owner) {
        refreshBoxContent(*it->second, true);
        paintBox(*it->second);
    }
}

void BoxHost::requestDesktopView()
{
    // Explorer may be busy or restarting. Never wait for a COM call on the
    // interaction thread, even during shutdown. The worker owns no BoxHost state.
    {
        const std::lock_guard lock(m_mutex);
        if (m_layout.nativeDesktop)
            return;
    }
    if (m_pendingView.valid() || !m_hostHwnd)
        return;
    std::packaged_task<std::optional<DesktopView>()> read([]() -> std::optional<DesktopView> {
        if (FAILED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
            return std::nullopt;
        std::optional<DesktopView> view;
        try {
            view = explorerDesktopView();
        } catch (...) {
            // Keep the saved desktop metrics if the Shell is unavailable.
        }
        ::CoUninitialize();
        return view;
    });
    m_pendingView = read.get_future();
    std::thread([hwnd = m_hostHwnd, task = std::move(read)]() mutable {
        try {
            task();
            DWORD process = 0;
            if (::GetWindowThreadProcessId(hwnd, &process) && process == ::GetCurrentProcessId())
                ::PostMessageW(hwnd, kMsgDesktopView, 0, 0);
        } catch (...) {
        }
    }).detach();
}

void BoxHost::syncDesktopIcons(const LayoutState& layout, FolderCache& cache)
{
    if (m_placedIcons.empty() && (layout.desktopIcons.empty() || !layout.hideDesktopIcons))
        return;
    if (m_dragActive || m_menuOpen) {
        ::SetTimer(m_hostHwnd, kTimerHostDeferredLayout, 100, nullptr);
        return;
    }
    const ScopedDepth zGuard(m_reconcilingZOrder);
    std::vector<RectI> occupied;
    for (const auto& [id, bw] : m_windows) {
        RECT r {};
        if (!bw->state.desktopIcon && ::GetWindowRect(bw->hwnd, &r))
            occupied.push_back({r.left, r.top, r.right, r.bottom});
    }

    // A restored layout is only a set of positions. Never open an arbitrary
    // path from a backup; take the file from the same listing as the boxes.
    m_placedIcons.clear();
    if (layout.hideDesktopIcons && !layout.desktopIcons.empty()) {
        std::map<UINT, DesktopIconMetrics> perDpi;
        for (const auto& dir : {winshun::wide(resolveKnownPath("%DESKTOP%")), publicDesktopFolder()}) {
            if (dir.empty())
                continue;
            auto [it, added] = cache.try_emplace(dir);
            if (added)
                it->second.second = enumerateFolder(dir, &it->second.first);
            for (const FileEntry& entry : it->second.second) {
                const auto pos = layout.desktopIcons.find(entry.fullPath);
                if (pos == layout.desktopIcons.end())
                    continue;
                const POINT pt {pos->second.x, pos->second.y};
                MONITORINFO mi {sizeof(mi)};
                if (!::GetMonitorInfoW(::MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi))
                    continue;
                const RectI work {mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom};
                const UINT dpi = dpiForRect(work);
                auto [metrics, first] = perDpi.try_emplace(dpi);
                if (first)
                    metrics->second = desktopIconMetrics(m_desktopView, dpi);
                const auto rect = desktopIconRect(pos->second, work, metrics->second, occupied);
                if (!rect)
                    continue; // No room: keep the item accessible in its category.
                const std::string key = "icon:" + winshun::utf8(entry.fullPath);
                auto window = m_windows.find(key);
                if (window == m_windows.end()) {
                    auto icon = std::make_unique<BoxWindow>();
                    icon->id = key;
                    icon->state.desktopIcon = true;
                    icon->hwnd = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW, kBoxClass, L"WinShunDesktopIcon",
                        WS_POPUP, rect->left, rect->top, rect->width(), rect->height(), nullptr, nullptr, ::GetModuleHandleW(nullptr), this);
                    if (!icon->hwnd)
                        continue;
                    ::SetPropW(icon->hwnd, L"DeskBoxPtr", icon.get());
                    window = m_windows.emplace(key, std::move(icon)).first;
                }
                BoxWindow& bw = *window->second;
                if (!bw.state.desktopIcon)
                    continue;
                bw.state.desktopMetrics = metrics->second;
                bw.state.visibleItems = {entry};
                refreshBoxContent(bw, false);
                ::SetWindowPos(bw.hwnd, nullptr, rect->left, rect->top, rect->width(), rect->height(), SWP_NOZORDER | SWP_NOACTIVATE);
                if (layout.hidden && !m_peekActive.load()) {
                    ::ShowWindow(bw.hwnd, SW_HIDE);
                } else {
                    paintBox(bw);
                    showBoxWindow(bw.hwnd, m_peekActive.load());
                }
                occupied.push_back(*rect);
                m_placedIcons.insert(entry.fullPath);
            }
        }
    }
    std::erase_if(m_windows, [this](const auto& pair) {
        const auto& bw = *pair.second;
        if (!bw.state.desktopIcon || m_placedIcons.contains(bw.state.visibleItems.front().fullPath))
            return false;
        if (bw.hwnd == m_rename.owner())
            m_rename.close();
        ::DestroyWindow(bw.hwnd);
        return true;
    });
}

void BoxHost::rebuildWindows()
{
    if (m_dragActive || m_menuOpen) {
        ::SetTimer(m_hostHwnd, kTimerHostDeferredLayout, 100, nullptr);
        return;
    }
    LayoutState layout;
    {
        const std::lock_guard lock(m_mutex);
        layout = m_layout;
    }

    const bool storageChanged = m_storageParent != layout.storageParent;
    m_storageParent = layout.storageParent;
    if (layout.nativeDesktop && m_hidIconsForDesktopDblClick) {
        m_hidIconsForDesktopDblClick = false;
        if (winshun::env("WINSHUN_DESKBOX_NO_DESKTOP_TOGGLE") != "1")
            setDesktopIconsVisible(true);
    }
    if (layout.hidden || layout.privacyMode) {
        cancelDesktopMenu();
        m_rename.close();
    }
    std::set<std::string> keep;
    for (const Box& b : layout.boxes)
        keep.insert(b.id);

    // Destroy windows for removed boxes.
    for (auto it = m_windows.begin(); it != m_windows.end();) {
        if (!it->second->state.desktopIcon && !keep.contains(it->first)) {
            if (it->second->hwnd) {
                if (it->second->dropTarget) {
                    ::RevokeDragDrop(it->second->hwnd);
                    it->second->dropTarget->Release();
                    it->second->dropTarget = nullptr;
                }
                if (it->second->hwnd == m_rename.owner())
                    m_rename.close();
                ::DestroyWindow(it->second->hwnd);
            }
            it = m_windows.erase(it);
        } else {
            ++it;
        }
    }

    m_tooltip.hide();
    const auto monitors = enumerateMonitors();
    FolderCache folderCache;

    std::vector<RectI> workAreas;
    std::vector<UINT> dpis(layout.boxes.size(), 96);
    for (std::size_t i = 0; i < layout.boxes.size(); ++i) {
        const auto& b = layout.boxes[i];
        // The saved header can be just above a second, vertically stacked display.
        workAreas.push_back(workAreaLogicalForBox(monitors, b.x, b.y, b.width, kCollapsedHeight, &dpis[i]));
    }
    const auto bounds = fitBoxRects(layout.boxes, workAreas);
    for (std::size_t i = 0; i < layout.boxes.size(); ++i) {
        const auto& b = layout.boxes[i];
        const auto px = boxPixelRect(bounds[i], dpis[i]);

        auto it = m_windows.find(b.id);
        const bool isNew = (it == m_windows.end());
        if (isNew) {
            auto bw = std::make_unique<BoxWindow>();
            bw->id = b.id;
            bw->state.box = b;

            bw->hwnd = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW, kBoxClass, L"WinShunDeskBox",
                WS_POPUP, px.left, px.top, px.width(), px.height(), nullptr, nullptr, ::GetModuleHandleW(nullptr), this);
            if (!bw->hwnd)
                continue;
            ::SetPropW(bw->hwnd, L"DeskBoxPtr", bw.get());

            // Register OLE IDropTarget for dragging files into Folder tabs (and hover-switching tabs).
            BoxWindow* rawBw = bw.get();
            bw->dropTarget = new BoxDropTarget(BoxDropTarget::Callbacks {
                .canAccept = [this, rawBw]() {
                    return acceptsDrop(*rawBw);
                },
                .onDragFeedback = [this, rawBw](bool active, bool copyMode, POINT screenPt) {
                    if (active && rawBw->state.box.collapsed)
                        return;
                    if (active && rawBw->state.box.edgeDock && rawBw->state.capsuleMode)
                        setEdgeCapsuleState(*rawBw, false);
                    bool switchedTab = false;
                    if (active) {
                        POINT clientPt = screenPt;
                        ::ScreenToClient(rawBw->hwnd, &clientPt);
                        const HitZone z = BoxRenderer::hitTest(rawBw->hits, clientPt.x, clientPt.y);
                        if (z.kind == HitKind::Tab && z.index >= 0
                            && z.index < static_cast<int>(rawBw->state.box.tabs.size())
                            && z.index != rawBw->state.box.activeTab) {
                            const ULONGLONG now = ::GetTickCount64();
                            if (rawBw->dragHoverTab != z.index) {
                                rawBw->dragHoverTab = z.index;
                                rawBw->dragHoverStartTick = now;
                            } else if (now - rawBw->dragHoverStartTick >= 380) {
                                rawBw->state.box.activeTab = z.index;
                                rawBw->subPathStack.clear();
                                rawBw->state.filterQuery.clear();
                                rawBw->resetScroll();
                                rawBw->state.selection = {};
                                rawBw->dragHoverTab = -1;
                                refreshBoxContent(*rawBw, true);
                                rebuildWatchers();
                                saveAndNotifyLayout();
                                switchedTab = true;
                            }
                        } else {
                            rawBw->dragHoverTab = -1;
                        }
                    } else {
                        rawBw->dragHoverTab = -1;
                    }
                    const bool reorder = active && sameDragView(*rawBw);
                    const bool place = reorder || (active && canInsertIcon(*rawBw));
                    const auto previous = rawBw->state.insertion;
                    if (place && rawBw->state.maxScrollY > 0) {
                        POINT client = screenPt;
                        ::ScreenToClient(rawBw->hwnd, &client);
                        const RECT& view = rawBw->state.itemViewport;
                        const int edge = ::MulDiv(16, dpiForWindow(rawBw->hwnd), 96);
                        const int direction = client.y < view.top ? 0 : client.y < view.top + edge ? -1 : client.y >= view.bottom - edge ? 1 : 0;
                        const auto now = ::GetTickCount64();
                        if (direction && now - rawBw->reorderScrollTick >= 100) {
                            const int step = std::max(1, rawBw->state.scrollRowStepPx / 2);
                            const int y = std::clamp(rawBw->state.scrollY + direction * step, 0, rawBw->state.maxScrollY);
                            if (y != rawBw->state.scrollY) {
                                rawBw->reorderScrollTick = now;
                                rawBw->state.scrollY = y;
                                rawBw->scrollPosY = rawBw->scrollTargetY = y;
                                paintBox(*rawBw);
                            }
                        }
                    }
                    rawBw->state.insertion = place ? rawBw->insertionSlot(screenPt) : Insertion {};
                    const bool nextDropActive = active && !reorder && acceptsDrop(*rawBw);
                    rawBw->state.dropRestore = nextDropActive && m_fileOrigin == FileOrigin::DesktopIcon && rawBw->desktopRoot();
                    if (switchedTab || previous != rawBw->state.insertion || rawBw->state.dropActive != nextDropActive || rawBw->state.dropCopyMode != copyMode) {
                        rawBw->state.dropActive = nextDropActive;
                        rawBw->state.dropCopyMode = copyMode;
                        paintBox(*rawBw);
                    }
                    if (!active)
                        scheduleEdgeTuckIfOutside(*rawBw);
                },
                .onDropFiles = [this, rawBw](const FilePaths& files, bool copyMode, POINT screenPt) {
                    const ScopedExit tuckCheck {[this, boxId = rawBw->id] { scheduleEdgeTuckForId(boxId); }};
                    if (rawBw->hwnd)
                        ::KillTimer(rawBw->hwnd, kTimerEdgeTuck);
                    rawBw->dragHoverTab = -1;
                    if (sameDragView(*rawBw)) {
                        m_reorderSlot = rawBw->insertionSlot(screenPt).slot;
                        return m_reorderSlot >= 0;
                    }
                    const Tab* t = rawBw->state.box.currentTab();
                    if (m_fileOrigin == FileOrigin::DesktopIcon && rawBw->desktopRoot()) {
                        const int slot = canInsertIcon(*rawBw) ? rawBw->insertionSlot(screenPt).slot : -1;
                        m_restoreIcon = IconReturn {rawBw->id, slot};
                        return true;
                    }
                    if (!t || t->kind != BoxKind::Folder || !prepareFolder(*rawBw, *t))
                        return false;
                    if (!shellTransferFiles(files, resolveTabFolder(*rawBw, *t), copyMode, rawBw->hwnd)) {
                        if (m_cb.onNotify)
                            m_cb.onNotify(tr(currentLanguage(), "未完成拖放，请检查权限和文件占用。公共桌面请按 Ctrl 复制。",
                                "未完成拖放，請檢查權限及檔案占用。公用桌面請按 Ctrl 複製。",
                                "Drop incomplete. Check access and file locks. Use Ctrl to copy public desktop items."));
                        return false;
                    }
                    refreshBoxContent(*rawBw, true);
                    if (rawBw->state.visibleItems.empty() && m_cb.onLog) {
                        // A successful shell operation can still leave an empty view.
                        // Distinguish enumeration from filtering without logging paths.
                        m_cb.onLog("warning", "deskbox stage=drop_refresh visible=0 entries=" + std::to_string(rawBw->rawItems.size())
                                + " sources=" + std::to_string(files.size()) + " copy=" + std::to_string(copyMode)
                                + " search=" + std::to_string(!rawBw->state.filterQuery.empty()));
                    }
                    paintBox(*rawBw);
                    return true;
                },
            });
            const HRESULT hr = ::RegisterDragDrop(bw->hwnd, bw->dropTarget);
            if (FAILED(hr) && m_cb.onLog)
                m_cb.onLog("warning", "RegisterDragDrop HRESULT=" + std::to_string(hr));
            it = m_windows.emplace(b.id, std::move(bw)).first;
        } else {
            const auto* oldTab = it->second->state.box.currentTab();
            const auto* newTab = b.currentTab();
            if (!oldTab || !newTab || oldTab->id != newTab->id || oldTab->folderPath != newTab->folderPath
                || (storageChanged && !storageCategory(*newTab).empty())) {
                it->second->subPathStack.clear();
                it->second->state.selection = {};
                it->second->resetScroll();
                if (m_rename.owner() == it->second->hwnd)
                    m_rename.close();
            }
            it->second->state.box = b;
            if (!b.edgeDock) {
                cancelEdgeExpand(*it->second);
                ::KillTimer(it->second->hwnd, kTimerEdgeTuck);
                it->second->state.capsuleMode = false;
                it->second->edgeExpanded = false;
            }
            ::SetWindowPos(it->second->hwnd, nullptr, px.left, px.top, px.width(), px.height(), SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    const ScopedDepth zGuard(m_reconcilingZOrder);
    syncDesktopIcons(layout, folderCache);
    for (auto& [id, window] : m_windows) {
        BoxWindow& bw = *window;
        if (bw.state.desktopIcon)
            continue;
        refreshBoxContent(bw, true, &folderCache);
        if (layout.hidden && !m_peekActive.load()) {
            ::ShowWindow(bw.hwnd, SW_HIDE);
        } else {
            if (bw.state.box.edgeDock && !m_peekActive.load() && !bw.edgeExpanded)
                setEdgeCapsuleState(bw, true);
            else
                paintBox(bw);
            showBoxWindow(bw.hwnd, m_peekActive.load());
        }
    }
}

void BoxHost::rebuildWatchers()
{
    std::set<std::wstring> wanted;
    if (!m_placedIcons.empty()) {
        wanted.insert(winshun::wide(resolveKnownPath("%DESKTOP%")));
        wanted.insert(publicDesktopFolder());
        wanted.erase(L"");
    }
    for (const auto& [id, bw] : m_windows) {
        if (const Tab* t = bw->state.box.currentTab(); t && t->kind == BoxKind::Folder) {
            const std::wstring folder = resolveTabFolder(*bw, *t);
            if (!folder.empty() && (storageCategory(*t).empty()
                    || ::GetFileAttributesW(folder.c_str()) != INVALID_FILE_ATTRIBUTES))
                wanted.insert(folder);
            if (bw->subPathStack.empty() && isDesktopToken(t->folderPath)) {
                if (const std::wstring pub = publicDesktopFolder(); !pub.empty())
                    wanted.insert(pub);
            }
        }
    }
    if (m_folderWatcher)
        m_folderWatcher->setFolders(std::move(wanted));
}

Lang BoxHost::currentLanguage()
{
    const std::lock_guard lock(m_mutex);
    return m_look.lang;
}

bool BoxHost::prepareFolder(const BoxWindow& bw, const Tab& tab)
{
    if (storageCategory(tab).empty())
        return true;
    const auto path = winshun::fsPath(resolveTabPath(tab, m_storageParent));
    const bool missing = ::GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES;
    if (!safeStorageDirectory(path, true, m_storageParent)) {
        if (m_cb.onLog)
            m_cb.onLog("warning", "storage directory: access or reparse point");
        if (m_cb.onNotify)
            m_cb.onNotify(tr(currentLanguage(), "请检查收纳位置是否可用、有写入权限且不含目录链接。",
                "請檢查收納位置是否可用、有寫入權限且不含目錄連結。",
                "Check that the storage location is available, writable and free of folder links."));
        return false;
    }
    if (missing)
        rebuildWatchers();
    return !resolveTabFolder(bw, tab).empty();
}

std::wstring BoxHost::resolveTabFolder(const BoxWindow& bw, const Tab& tab) const
{
    const std::string resolved = resolveTabPath(tab, m_storageParent);
    if (resolved.empty())
        return {};
    std::filesystem::path p = winshun::fsPath(resolved);
    if (!storageCategory(tab).empty() && !safeStorageDirectory(p, false, m_storageParent))
        return {};
    for (const std::wstring& seg : bw.subPathStack)
        p /= seg;
    return p.lexically_normal().wstring();
}

std::filesystem::path BoxHost::noteFileForTab(const Tab& tab) const
{
    if (!tab.notePath.empty())
        return winshun::fsPath(resolveKnownPath(tab.notePath));
    return m_dataDir / L"notes" / (winshun::wide(tab.id) + L".md");
}

std::wstring BoxHost::loadNoteText(const Tab& tab) const
{
    const std::filesystem::path p = noteFileForTab(tab);
    std::ifstream in(p, std::ios::binary);
    if (!in)
        return {};
    const std::string utf8Text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return winshun::wide(utf8Text);
}

void BoxHost::refreshBoxContent(BoxWindow& bw, bool reloadDisk, FolderCache* cache)
{
    Look look;
    HostSettings settings;
    bool globalPrivacy = false;
    {
        const std::lock_guard lock(m_mutex);
        look = m_look;
        settings = m_settings;
        globalPrivacy = m_layout.privacyMode;
        bw.state.externalFolders = m_layout.externalFolders;
    }
    bw.state.globalPrivacy = globalPrivacy;
    bw.state.peekActive = m_peekActive.load();
    bw.state.showExtensions = settings.showExtensions;
    bw.state.defaultListView = settings.defaultListView;
    if (globalPrivacy || bw.state.box.privacy) {
        if (bw.hwnd == m_rename.owner())
            m_rename.close();
        if (m_desktopMenu && bw.hwnd == m_desktopMenu->owner)
            cancelDesktopMenu();
        bw.state.selection = {};
        bw.state.hoverIndex = -1;
    }
    if (bw.state.desktopIcon)
        return;
    bw.state.nowSec = static_cast<std::int64_t>(std::time(nullptr));
    bw.state.currentSubfolder = bw.subPathStack.empty() ? std::wstring() : bw.subPathStack.back();
    bw.state.statusNotice.clear();

    const Tab* tab = bw.state.box.currentTab();
    if (!tab) {
        bw.rawItems.clear();
        bw.state.visibleItems.clear();
        return;
    }

    auto readFolderCached = [&](const std::wstring& dir, bool* existsOut) -> const std::vector<FileEntry>& {
        if (cache) {
            if (auto it = cache->find(dir); it != cache->end()) {
                if (existsOut) *existsOut = it->second.first;
                return it->second.second;
            }
            bool ex = false;
            auto list = enumerateFolder(dir, &ex);
            auto [ins, _] = cache->emplace(dir, std::make_pair(ex, std::move(list)));
            if (existsOut) *existsOut = ins->second.first;
            return ins->second.second;
        }
        static thread_local std::vector<FileEntry> scratch;
        scratch = enumerateFolder(dir, existsOut);
        return scratch;
    };

    if (tab->kind == BoxKind::Folder) {
        if (reloadDisk) {
            const std::wstring dir = resolveTabFolder(bw, *tab);
            bool exists = false;
            bw.rawItems = readFolderCached(dir, &exists);
            // Merge C:\Users\Public\Desktop when viewing Desktop root so all installed
            // app shortcuts (Steam, WeChat, etc.) appear alongside user desktop items.
            if (bw.subPathStack.empty() && isDesktopToken(tab->folderPath)) {
                if (const std::wstring pub = publicDesktopFolder(); !pub.empty()) {
                    std::set<std::wstring> seen;
                    for (const FileEntry& e : bw.rawItems)
                        seen.insert(lowerNameKey(e.name));
                    bool pubExists = false;
                    for (const FileEntry& pe : readFolderCached(pub, &pubExists)) {
                        if (seen.insert(lowerNameKey(pe.name)).second)
                            bw.rawItems.push_back(pe);
                    }
                    exists = exists || pubExists;
                }
            }
            if (!dir.empty() && !storageCategory(*tab).empty() && bw.subPathStack.empty()
                && bw.rawItems.empty() && bw.state.filterQuery.empty()) {
                bw.state.statusNotice = storageDropHint(look.lang);
            } else if (!exists) {
                bw.state.statusNotice = trW(look.lang,
                    L"\u6587\u4ef6\u5939\u4e0d\u5b58\u5728\u6216\u65e0\u6cd5\u8bbf\u95ee",
                    L"Folder is missing or unavailable");
            }
        }
        EntryScope scope;
        if (bw.subPathStack.empty())
            scope.category = tab->filterMode;
        if (bw.desktopRoot() && !m_placedIcons.empty())
            scope.excluded = &m_placedIcons;
        bw.state.visibleItems = filterAndSort(bw.rawItems, bw.state.filterQuery, tab->sortBy, tab->sortDesc, scope);
    } else if (tab->kind == BoxKind::Smart) {
        bool haveCache = false;
        {
            const std::lock_guard lock(m_mutex);
            if (auto it = m_smartCache.find(tab->id); it != m_smartCache.end()) {
                bw.rawItems = it->second;
                haveCache = true;
            }
            if (auto nit = m_smartNotices.find(tab->id); nit != m_smartNotices.end())
                bw.state.statusNotice = nit->second;
        }
        if (!haveCache) {
            bw.rawItems.clear();
            if (bw.state.statusNotice.empty())
                bw.state.statusNotice = trW(look.lang, L"\u6b63\u5728\u4ece Win\u987a \u7d22\u5f15\u52a0\u8f7d\u2026", L"Loading from WinShun index\u2026");
            if (m_cb.onRequestSmartRefresh)
                m_cb.onRequestSmartRefresh(bw.id, tab->id);
        }
        bw.state.visibleItems = filterAndSort(bw.rawItems, bw.state.filterQuery, tab->sortBy, tab->sortDesc);
    } else if (tab->kind == BoxKind::Note) {
        bw.rawItems.clear();
        bw.rawItems.shrink_to_fit();
        bw.state.visibleItems.clear();
        bw.state.visibleItems.shrink_to_fit();
        std::wstring cached;
        {
            const std::lock_guard lock(m_mutex);
            if (auto it = m_noteCache.find(tab->id); it != m_noteCache.end())
                cached = it->second;
        }
        bw.state.noteText = !cached.empty() ? cached : loadNoteText(*tab);
    }

    if (const auto it = tab->manualOrders.find(bw.orderKey()); it != tab->manualOrders.end())
        applyManualOrder(bw.state.visibleItems, it->second);
    bw.state.selection.reconcile(bw.state.visibleItems);
}

void BoxHost::paintBox(BoxWindow& bw)
{
    if (!bw.hwnd || !::IsWindow(bw.hwnd) || !m_renderer)
        return;
    wsplugin::Working working;
    RECT rc {};
    if (!::GetWindowRect(bw.hwnd, &rc))
        return;
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0 || !bw.surface.ensure(w, h))
        return;

    Look look;
    {
        const std::lock_guard lock(m_mutex);
        look = m_look;
    }
    bw.state.peekActive = m_peekActive.load();
    bw.state.windowScreenRect = rc;
    const bool needBackdrop = !bw.state.desktopIcon && look.boxBlurPct > 0 && !bw.state.peekActive && !bw.state.globalPrivacy && !bw.state.box.privacy;
    bw.state.backdrop = needBackdrop ? m_wallpaperBlur.getForRect(rc, look.boxBlurPct) : nullptr;
    bw.state.iconProvider = [this, desktop = bw.state.desktopIcon](const FileEntry& entry, int pixelSize) {
        return m_iconCache ? m_iconCache->getOrRequest(entry, pixelSize, desktop) : nullptr;
    };

    const UINT dpi = dpiForWindow(bw.hwnd);
    if (!m_renderer->render(bw.surface, look, dpi, bw.state, bw.hits))
        return;

    bw.hasPainted = true;
    presentBox(bw);
    if (bw.state.wheelMotion != WheelMotion::Glide && bw.fadeAlpha == 255 && m_hostHwnd && ::IsWindow(m_hostHwnd))
        ::SetTimer(m_hostHwnd, kTimerHostIdleTrim, 15000, nullptr);
}

void BoxHost::presentBox(BoxWindow& bw)
{
    if (!bw.hwnd || !::IsWindow(bw.hwnd) || !bw.surface.dc || bw.surface.width <= 0 || bw.surface.height <= 0)
        return;
    RECT rc {};
    if (!::GetWindowRect(bw.hwnd, &rc))
        return;
    POINT ptSrc {0, 0};
    POINT ptDst {rc.left, rc.top};
    SIZE sz {bw.surface.width, bw.surface.height};
    BLENDFUNCTION bf {};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = bw.fadeAlpha;
    bf.AlphaFormat = AC_SRC_ALPHA;
    ::UpdateLayeredWindow(bw.hwnd, nullptr, &ptDst, &sz, bw.surface.dc, &ptSrc, 0, &bf, ULW_ALPHA);
}

void BoxHost::applyZOrderAll(bool activateFirst, const std::string& focusBoxId)
{
    const bool peek = m_peekActive.load();
    bool hidden = false;
    {
        const std::lock_guard lock(m_mutex);
        hidden = m_layout.hidden;
    }

    const ScopedDepth zGuard(m_reconcilingZOrder);
    bool activated = false;
    for (auto& [id, bw] : m_windows) {
        if (!bw->hwnd || !::IsWindow(bw->hwnd))
            continue;
        if (hidden && !peek) {
            ::ShowWindow(bw->hwnd, SW_HIDE);
            continue;
        }
        const bool shouldActivate = peek && activateFirst && !activated && (focusBoxId.empty() || focusBoxId == id);
        showBoxWindow(bw->hwnd, peek, shouldActivate);
        if (shouldActivate)
            activated = true;
        if (peek) {
            if (bw->state.box.edgeDock && bw->state.capsuleMode)
                setEdgeCapsuleState(*bw, false);
            else
                startFadeIn(*bw);
        } else {
            if (bw->state.box.edgeDock)
                setEdgeCapsuleState(*bw, true);
            else
                paintBox(*bw);
        }
    }
}

void BoxHost::syncLayoutFromWindowsLocked()
{
    for (Box& b : m_layout.boxes) {
        if (auto it = m_windows.find(b.id); it != m_windows.end())
            b = it->second->state.box;
    }
}

void BoxHost::saveAndNotifyLayout(bool immediate)
{
    {
        const std::lock_guard lock(m_mutex);
        syncLayoutFromWindowsLocked();
        m_pendingLayoutSave = true;
    }
    if (immediate || !m_hostHwnd || !::IsWindow(m_hostHwnd)) {
        flushPendingLayoutSave();
    } else {
        ::SetTimer(m_hostHwnd, kTimerHostSaveLayout, 200, nullptr);
    }
}

void BoxHost::flushPendingLayoutSave()
{
    LayoutState snapshot;
    bool shouldNotify = false;
    {
        const std::lock_guard lock(m_mutex);
        if (m_pendingLayoutSave) {
            m_pendingLayoutSave = false;
            syncLayoutFromWindowsLocked();
            snapshot = m_layout;
            shouldNotify = true;
        }
    }
    if (shouldNotify && m_cb.onLayoutChanged)
        m_cb.onLayoutChanged(snapshot);
}

LRESULT CALLBACK BoxHost::boxWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto* self = reinterpret_cast<BoxHost*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* bw = static_cast<BoxWindow*>(::GetPropW(hwnd, L"DeskBoxPtr"));
    if (!self || !bw)
        return ::DefWindowProcW(hwnd, msg, wp, lp);
    return self->handleBoxMessage(*bw, msg, wp, lp);
}

LRESULT BoxHost::handleBoxMessage(BoxWindow& bw, UINT msg, WPARAM wp, LPARAM lp)
{
    if (m_desktopMenu && (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MOUSEWHEEL
            || msg == WM_KEYDOWN || (msg == WM_DESTROY && bw.hwnd == m_desktopMenu->owner)))
        cancelDesktopMenu();
    switch (msg) {
    case kMsgDesktopMenu:
        checkDesktopMenu(bw);
        return 0;
    case kMsgRestoreOwner:
        bw.pendingOwnerRestore = false;
        if (!m_peekActive.load() && ::IsWindowVisible(bw.hwnd))
            reconcileDesktopLayer();
        return 0;
    case WM_WINDOWPOSCHANGING: {
        // Clicking a box must not raise it over apps. Let Explorer move the
        // entire owner group together on Win+D, including after leaving Peek.
        auto& pos = *reinterpret_cast<WINDOWPOS*>(lp);
        if (handleBoxWindowPosChanging(bw.hwnd, pos, m_peekActive.load(), kMsgRestoreOwner))
            bw.pendingOwnerRestore = true;
        return 0;
    }
    case WM_WINDOWPOSCHANGED: {
        const auto& pos = *reinterpret_cast<const WINDOWPOS*>(lp);
        if (!m_peekActive.load() && m_reconcilingZOrder == 0 && !(pos.flags & SWP_NOZORDER) && ::IsWindowVisible(bw.hwnd)) {
            if (const HWND host = findDesktopHost()) {
                std::vector<HWND> visible;
                std::vector<HWND> pending;
                visible.reserve(m_windows.size());
                for (const auto& [id, other] : m_windows) {
                    if (!other->hwnd || !::IsWindowVisible(other->hwnd))
                        continue;
                    visible.push_back(other->hwnd);
                    if (other->pendingOwnerRestore)
                        pending.push_back(other->hwnd);
                }
                const ScopedDepth zGuard(m_reconcilingZOrder);
                handleBoxWindowPosChanged(bw.hwnd, pos, false, visible, pending, host);
            }
        }
        break;
    }
    case WM_DPICHANGED: {
        if (bw.state.desktopIcon) {
            ::SetTimer(m_hostHwnd, kTimerHostDeferredLayout, 100, nullptr);
            return 0;
        }
        const auto* suggested = reinterpret_cast<const RECT*>(lp);
        if (suggested) {
            ::SetWindowPos(bw.hwnd, nullptr, suggested->left, suggested->top,
                suggested->right - suggested->left, suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        paintBox(bw);
        // Windows supplies a suggested rectangle per window, before all
        // monitors report the new work area. Reconcile the group once settled.
        if (bw.dragMode == DragMode::None)
            ::SetTimer(m_hostHwnd, kTimerHostDeferredLayout, 100, nullptr);
        return 0;
    }
    case WM_SETCURSOR: {
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt {};
            ::GetCursorPos(&pt);
            ::ScreenToClient(bw.hwnd, &pt);
            const HitZone z = BoxRenderer::hitTest(bw.hits, pt.x, pt.y);
            LPCWSTR cursor = IDC_ARROW;
            switch (z.kind) {
            case HitKind::ResizeLeft:
            case HitKind::ResizeRight:
                cursor = IDC_SIZEWE;
                break;
            case HitKind::ResizeBottom:
                cursor = IDC_SIZENS;
                break;
            case HitKind::ResizeBottomLeft:
                cursor = IDC_SIZENESW;
                break;
            case HitKind::ResizeBottomRight:
                cursor = IDC_SIZENWSE;
                break;
            case HitKind::Tab:
            case HitKind::BackButton:
            case HitKind::SearchButton:
            case HitKind::PrivacyButton:
            case HitKind::ViewButton:
            case HitKind::CollapseButton:
            case HitKind::MenuButton:
            case HitKind::FilterClear:
            case HitKind::SwitchMatchTab:
                cursor = IDC_HAND;
                break;
            default:
                break;
            }
            ::SetCursor(::LoadCursorW(nullptr, cursor));
            return TRUE;
        }
        break;
    }
    case WM_TIMER: {
        if (wp == kTimerDesktopMenu) {
            checkDesktopMenu(bw);
            return 0;
        }
        if (wp == kTimerFade) {
            const ULONGLONG elapsed = ::GetTickCount64() - bw.fadeStartTick;
            if (elapsed >= 120) {
                bw.fadeAlpha = 255;
                ::KillTimer(bw.hwnd, kTimerFade);
                syncAnimationTimerResolution();
                if (m_hostHwnd && ::IsWindow(m_hostHwnd))
                    ::SetTimer(m_hostHwnd, kTimerHostIdleTrim, 15000, nullptr);
            } else {
                const double t = static_cast<double>(elapsed) / 120.0;
                const double eased = 1.0 - std::pow(1.0 - t, 3.0);
                bw.fadeAlpha = static_cast<BYTE>(std::clamp<int>(36 + static_cast<int>(std::lround(219.0 * eased)), 36, 255));
            }
            // Zero-repaint alpha presentation: reuses the cached DIB surface directly.
            presentBox(bw);
            return 0;
        }
        if (wp == kTimerScroll && bw.state.wheelMotion == WheelMotion::Glide) {
            constexpr double kScrollGlideSec = 0.165; // matches Win顺's crisp OutCubic ListWheelScroll feel
            LARGE_INTEGER nowQpc {}, freq {};
            ::QueryPerformanceCounter(&nowQpc);
            ::QueryPerformanceFrequency(&freq);
            const double elapsedSec = (bw.scrollStartQpc.QuadPart > 0 && freq.QuadPart > 0)
                ? static_cast<double>(nowQpc.QuadPart - bw.scrollStartQpc.QuadPart) / static_cast<double>(freq.QuadPart)
                : kScrollGlideSec;

            const double maxScroll = static_cast<double>(bw.state.maxScrollY);
            bw.scrollTargetY = std::clamp(bw.scrollTargetY, 0.0, maxScroll);
            const int prevIntY = bw.state.scrollY;
            const bool settled = elapsedSec >= kScrollGlideSec || std::abs(bw.scrollTargetY - bw.scrollPosY) <= 0.5;
            if (settled) {
                bw.scrollPosY = bw.scrollTargetY;
                bw.state.scrollY = static_cast<int>(std::lround(bw.scrollPosY));
            } else {
                const double t = std::clamp(elapsedSec / kScrollGlideSec, 0.0, 1.0);
                const double inv = 1.0 - t;
                const double eased = 1.0 - inv * inv * inv; // OutCubic
                bw.scrollPosY = bw.scrollFromY + (bw.scrollTargetY - bw.scrollFromY) * eased;
                bw.state.scrollY = std::clamp(static_cast<int>(std::lround(bw.scrollPosY)), 0, bw.state.maxScrollY);
            }
            if (bw.state.scrollY != prevIntY)
                paintBox(bw);
            if (!settled)
                return 0;
        }
        if (wp == kTimerScroll) {
            // Resolve hover once against the final painted hit zones. While rows
            // move, even a stationary pointer crosses item boundaries and gaps.
            if (bw.state.wheelMotion == WheelMotion::Idle)
                return 0;
            bw.stopWheel();
            syncAnimationTimerResolution();
            POINT cur {};
            if (!m_menuOpen && bw.dragMode == DragMode::None && ::GetCursorPos(&cur)
                && ::WindowFromPoint(cur) == bw.hwnd && ::ScreenToClient(bw.hwnd, &cur)) {
                const auto hit = BoxRenderer::hitTest(bw.hits, cur.x, cur.y);
                if (hit.kind == HitKind::Item) {
                    bw.state.hoverIndex = hit.index;
                    paintBox(bw);
                }
            }
            if (m_hostHwnd)
                ::SetTimer(m_hostHwnd, kTimerHostIdleTrim, 15000, nullptr);
            return 0;
        }
        if (wp == kTimerTabScroll) {
            if (bw.dragMode == DragMode::TabDrag && bw.tabScroll) {
                bw.state.dragFirstTab += bw.tabScroll;
                bw.state.tabInsert += bw.tabScroll;
                paintBox(bw);
                if (bw.state.dragFirstTab <= 0 || bw.state.tabInsert >= static_cast<int>(bw.state.box.tabs.size())) {
                    ::KillTimer(bw.hwnd, kTimerTabScroll);
                    bw.tabScroll = 0;
                }
            }
            return 0;
        }
        if (wp == kTimerTooltip) {
            ::KillTimer(bw.hwnd, kTimerTooltip);
            if (m_menuOpen || bw.dragMode != DragMode::None || bw.state.wheelMotion != WheelMotion::Idle
                || bw.state.capsuleMode || bw.state.globalPrivacy || bw.state.box.privacy) {
                return 0;
            }
            Look look;
            {
                const std::lock_guard lock(m_mutex);
                look = m_look;
            }
            if (bw.state.hoverTab >= 0 && bw.state.hoverTab < static_cast<int>(bw.state.box.tabs.size())) {
                for (const auto& hit : bw.hits) {
                    if (hit.kind == HitKind::Tab && hit.index == bw.state.hoverTab && hit.truncated) {
                        POINT anchor {hit.rect.left, hit.rect.bottom};
                        ::ClientToScreen(bw.hwnd, &anchor);
                        m_tooltip.show(anchor, look, winshun::wide(bw.state.box.tabs[hit.index].title), {});
                        break;
                    }
                }
            } else if (!bw.state.box.collapsed && bw.state.hoverIndex >= 0 && bw.state.hoverIndex < static_cast<int>(bw.state.visibleItems.size())) {
                const bool zh = look.lang != Lang::En;
                const FileEntry& entry = bw.state.visibleItems[static_cast<std::size_t>(bw.state.hoverIndex)];
                std::wstring detail;
                if (entry.isFolder) {
                    detail = zh ? L"\u6587\u4ef6\u5939" : L"Folder";
                } else {
                    detail = formatFileSize(entry.sizeBytes);
                }
                if (entry.modifiedSec > 0) {
                    const std::wstring mt = formatModifiedTime(entry.modifiedSec, bw.state.nowSec, zh);
                    if (!mt.empty())
                        detail += (detail.empty() ? L"" : L" \u00b7 ") + mt;
                }
                POINT anchor {};
                ::GetCursorPos(&anchor);
                m_tooltip.show(anchor, look, entry.name, detail);
            }
            return 0;
        }
        if (wp == kTimerCaret) {
            if (!bw.state.searchActive || ::GetFocus() != bw.hwnd) {
                ::KillTimer(bw.hwnd, kTimerCaret);
                if (bw.state.searchCaretVisible) {
                    bw.state.searchCaretVisible = false;
                    paintBox(bw);
                }
                return 0;
            }
            bw.state.searchCaretVisible = !bw.state.searchCaretVisible;
            paintBox(bw);
            return 0;
        }
        if (wp == kTimerEdgeExpand) {
            cancelEdgeExpand(bw);
            if (!bw.state.box.edgeDock || !bw.state.capsuleMode || m_menuOpen)
                return 0;
            POINT cur {};
            RECT rc {};
            if (!::GetCursorPos(&cur) || !::GetWindowRect(bw.hwnd, &rc) || !::PtInRect(&rc, cur))
                return 0;
            setEdgeCapsuleState(bw, false);
            return 0;
        }
        if (wp == kTimerEdgeTuck) {
            ::KillTimer(bw.hwnd, kTimerEdgeTuck);
            if (!canEdgeTuck(bw))
                return 0;
            POINT cur {};
            RECT rc {};
            if (::GetCursorPos(&cur) && ::GetWindowRect(bw.hwnd, &rc) && ::PtInRect(&rc, cur))
                return 0;
            setEdgeCapsuleState(bw, true);
            return 0;
        }
        break;
    }
    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        if (!bw.trackingMouse) {
            TRACKMOUSEEVENT tme {sizeof(tme), TME_LEAVE, bw.hwnd, 0};
            ::TrackMouseEvent(&tme);
            bw.trackingMouse = true;
        }
        if (bw.state.box.edgeDock) {
            ::KillTimer(bw.hwnd, kTimerEdgeTuck);
            if (bw.state.capsuleMode) {
                const int delayMs = edgeExpandDelayMs();
                if (delayMs <= 0) {
                    setEdgeCapsuleState(bw, false);
                } else if (!bw.edgeExpandPending) {
                    bw.edgeExpandPending = true;
                    ::SetTimer(bw.hwnd, kTimerEdgeExpand, static_cast<UINT>(delayMs), nullptr);
                }
                return 0;
            }
        }

        if (bw.dragMode == DragMode::TabPress) {
            const POINT cur = screenPoint(bw.hwnd, lp);
            if (std::abs(cur.x - bw.dragStartScreen.x) >= 10 || std::abs(cur.y - bw.dragStartScreen.y) >= 10)
                bw.dragMode = DragMode::TabDrag;
            else
                return 0;
        }
        if (bw.dragMode == DragMode::TabDrag) {
            const POINT cur = screenPoint(bw.hwnd, lp);
            bw.tabDragClient = {x, y};
            const auto drop = BoxRenderer::tabDrop(bw.hits, bw.tabDragClient, static_cast<int>(bw.state.box.tabs.size()));
            BoxWindow* target = drop.slot >= 0 ? nullptr : findBoxWindowAtScreen(cur, bw.id);
            if (bw.tabScroll != drop.scroll) {
                bw.tabScroll = drop.scroll;
                if (bw.tabScroll)
                    ::SetTimer(bw.hwnd, kTimerTabScroll, 400, nullptr);
                else
                    ::KillTimer(bw.hwnd, kTimerTabScroll);
            }
            if (bw.state.tabInsert != drop.slot) {
                bw.state.tabInsert = drop.slot;
                paintBox(bw);
            }
            for (auto& [otherId, otherBw] : m_windows) {
                const bool want = (otherBw.get() == target);
                if (otherBw->state.tabDropTarget != want) {
                    otherBw->state.tabDropTarget = want;
                    paintBox(*otherBw);
                }
            }
            ::SetCursor(::LoadCursorW(nullptr, drop.slot >= 0 ? IDC_SIZEWE : target ? IDC_HAND : IDC_SIZEALL));
            return 0;
        }

        if (bw.dragMode == DragMode::ScrollbarThumb) {
            const float travel = std::max(1.f, bw.state.scrollbarTrackH - bw.state.scrollbarThumbH);
            const int dy = y - bw.scrollDragStartY;
            const int next = std::clamp(bw.scrollDragStartScroll
                    + static_cast<int>(std::lround(static_cast<double>(dy) * static_cast<double>(bw.state.maxScrollY) / static_cast<double>(travel))),
                0, bw.state.maxScrollY);
            if (next != bw.state.scrollY) {
                bw.state.scrollY = next;
                bw.scrollPosY = static_cast<double>(next);
                bw.scrollTargetY = static_cast<double>(next);
                MSG nextMove {};
                if (!::PeekMessageW(&nextMove, bw.hwnd, WM_MOUSEMOVE, WM_MOUSEMOVE, PM_NOREMOVE))
                    paintBox(bw);
            }
            return 0;
        }

        if (bw.dragMode == DragMode::ItemPress && !bw.itemPressPath.empty()) {
            if (!(wp & MK_LBUTTON) || ::GetCapture() != bw.hwnd) {
                bw.dragMode = DragMode::None;
                bw.itemPressPath.clear();
            } else if (std::abs(x - bw.itemPressClient.x) >= 6 || std::abs(y - bw.itemPressClient.y) >= 6) {
                const auto path = std::exchange(bw.itemPressPath, {});
                bw.dragMode = DragMode::None;
                ::ReleaseCapture();
                if (bw.state.selection.paths.contains(path))
                    dragItems(bw, bw.state.selection.ordered(bw.state.visibleItems));
                return 0;
            }
        } else if (bw.dragMode != DragMode::None && bw.dragMode != DragMode::ItemPress) {
            const POINT cur = screenPoint(bw.hwnd, lp);
            const int dx = cur.x - bw.dragStartScreen.x;
            const int dy = cur.y - bw.dragStartScreen.y;
            if (bw.dragMode == DragMode::HeaderPress) {
                if (!dx && !dy)
                    return 0;
                bw.dragMode = DragMode::Move;
            }
            RECT r = bw.dragStartWindowRect;
            UINT dpi = dpiForWindow(bw.hwnd);
            workAreaLogicalForRect(r, &dpi);
            const double scale = static_cast<double>(dpi) / 96.0;
            const int minW = static_cast<int>(std::lround(kMinBoxWidth * scale));
            const int minH = static_cast<int>(std::lround(kMinBoxHeight * scale));
            const int resizeMask = resizeEdges(bw.dragMode);
            if (bw.dragMode == DragMode::Move)
                ::OffsetRect(&r, dx, dy);
            if (resizeMask & 1)
                r.left = std::min(r.right - minW, r.left + dx);
            if (resizeMask & 2)
                r.right = std::max(r.left + minW, r.right + dx);
            if (resizeMask & 4)
                r.bottom = std::max(r.top + minH, r.bottom + dy);

            const bool flush = (wp & MK_SHIFT) != 0;
            const int gap = flush ? 0 : kSnapGap;
            // Dragging a whole box over another box's header offers a one-drop merge.
            BoxWindow* mergeTarget = (!flush && bw.dragMode == DragMode::Move && !bw.state.desktopIcon)
                ? findBoxHeaderAtScreen(cur, bw.id)
                : nullptr;
            if (bw.dragMode == DragMode::Move) {
                for (auto& [otherId, otherBw] : m_windows) {
                    if (otherId == bw.id)
                        continue;
                    const bool want = (otherBw.get() == mergeTarget);
                    if (otherBw->state.tabDropTarget != want) {
                        otherBw->state.tabDropTarget = want;
                        paintBox(*otherBw);
                    }
                }
            }
            std::wstring nextMergeTitle;
            if (mergeTarget) {
                const Tab* mt = mergeTarget->state.box.currentTab();
                nextMergeTitle = mt ? winshun::wide(mt->title) : winshun::wide(mergeTarget->id);
                ::SetCursor(::LoadCursorW(nullptr, IDC_HAND));
            }
            const bool mergeTitleChanged = (bw.state.mergeTargetTitle != nextMergeTitle);
            bw.state.mergeTargetTitle = std::move(nextMergeTitle);

            // Live magnetic snapping during drag/resize (hold Alt to temporarily free-drag).
            bool snapEnabled = true;
            {
                const std::lock_guard lock(m_mutex);
                snapEnabled = m_settings.snapToGrid;
            }
            const bool altHeld = (::GetKeyState(VK_MENU) & 0x8000) != 0;
            bool didSnap = false;
            if ((snapEnabled || flush) && !altHeld && !mergeTarget) {
                UINT curDpi = dpi;
                const RectI curWork = workAreaLogicalForRect(r, &curDpi);
                const auto logical = logicalRect(r, curDpi);
                const auto siblings = siblingRects(bw, curDpi);
                const RectI snapped = bw.dragMode == DragMode::Move
                    ? snapBoxRect(logical, curWork, siblings, {.collapsed = bw.state.box.collapsed, .gap = gap}, &didSnap)
                    : snapResizeRect(logical, resizeMask, curWork, siblings, gap, &didSnap);
                const auto px = boxPixelRect(snapped, curDpi);
                r = {px.left, px.top, px.right, px.bottom};
            }
            const bool snapChanged = (bw.state.snapActive != didSnap);
            bw.state.snapActive = didSnap;
            const int newW = r.right - r.left;
            const int newH = r.bottom - r.top;
            bool blurEnabled = false;
            {
                const std::lock_guard lock(m_mutex);
                blurEnabled = m_look.boxBlurPct > 0;
            }
            const bool needLiveBackdropMove = blurEnabled && !bw.state.peekActive && !bw.state.globalPrivacy && !bw.state.box.privacy;
            if (bw.dragMode == DragMode::Move && !snapChanged && !mergeTitleChanged && !needLiveBackdropMove && bw.hasPainted) {
                // Zero-repaint pure compositor move (works even after idle DIB reclaim):
                // DWM keeps the layered window texture and slides it at native refresh rate.
                ::SetWindowPos(bw.hwnd, nullptr, r.left, r.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                return 0;
            }
            ::SetWindowPos(bw.hwnd, nullptr, r.left, r.top, newW, newH, SWP_NOZORDER | SWP_NOACTIVATE);
            // Coalesce high-polling-rate mouse move/resize events so 1000 Hz mice never build lag.
            MSG nextMove {};
            if (!::PeekMessageW(&nextMove, bw.hwnd, WM_MOUSEMOVE, WM_MOUSEMOVE, PM_NOREMOVE))
                paintBox(bw);
            return 0;
        }

        const HitZone z = BoxRenderer::hitTest(bw.hits, x, y);
        const int newHoverItem = z.kind == HitKind::Item && bw.state.wheelMotion == WheelMotion::Idle ? z.index : -1;
        const int newHoverTab = (z.kind == HitKind::Tab) ? z.index : -1;
        const HitKind newHoverBtn = (z.kind == HitKind::TabOverflow || z.kind == HitKind::BackButton
                                        || z.kind == HitKind::SearchButton
                                        || z.kind == HitKind::PrivacyButton
                                        || z.kind == HitKind::ViewButton || z.kind == HitKind::CollapseButton
                                        || z.kind == HitKind::MenuButton || z.kind == HitKind::FilterClear
                                        || z.kind == HitKind::SwitchMatchTab
                                        || z.kind == HitKind::ScrollbarThumb || z.kind == HitKind::ScrollbarTrack)
            ? z.kind
            : HitKind::None;
        if (newHoverItem != bw.state.hoverIndex || newHoverTab != bw.state.hoverTab || newHoverBtn != bw.state.hoverButton) {
            if (newHoverItem != bw.state.hoverIndex || newHoverTab != bw.state.hoverTab) {
                m_tooltip.hide();
                ::KillTimer(bw.hwnd, kTimerTooltip);
                if ((newHoverItem >= 0 || (newHoverTab >= 0 && z.truncated)) && !bw.state.globalPrivacy && !bw.state.box.privacy)
                    ::SetTimer(bw.hwnd, kTimerTooltip, 450, nullptr);
            }
            bw.state.hoverIndex = newHoverItem;
            bw.state.hoverTab = newHoverTab;
            bw.state.hoverButton = newHoverBtn;
            paintBox(bw);
        }
        return 0;
    }
    case WM_MOUSELEAVE: {
        bw.trackingMouse = false;
        cancelEdgeExpand(bw);
        ::KillTimer(bw.hwnd, kTimerTooltip);
        m_tooltip.hide();
        if (bw.state.hoverIndex != -1 || bw.state.hoverTab != -1 || bw.state.hoverButton != HitKind::None) {
            bw.state.hoverIndex = -1;
            bw.state.hoverTab = -1;
            bw.state.hoverButton = HitKind::None;
            paintBox(bw);
        }
        scheduleEdgeTuckIfOutside(bw);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        ::KillTimer(bw.hwnd, kTimerTooltip);
        m_tooltip.hide();
        ::SetFocus(bw.hwnd);
        if (bw.state.box.edgeDock && bw.state.capsuleMode) {
            setEdgeCapsuleState(bw, false);
            return 0;
        }
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        const HitZone z = BoxRenderer::hitTest(bw.hits, x, y);
        bw.lastDownHitKind = z.kind;
        switch (z.kind) {
        case HitKind::Tab:
            if (z.index >= 0 && z.index < static_cast<int>(bw.state.box.tabs.size())) {
                if (!bw.state.box.locked) {
                    bw.dragMode = DragMode::TabPress;
                    bw.pressedTabId = bw.state.box.tabs[z.index].id;
                    bw.state.hoverTab = -1;
                    const auto first = std::ranges::find(bw.hits, HitKind::Tab, &HitZone::kind);
                    bw.state.dragFirstTab = first->index;
                    bw.dragStartScreen = screenPoint(bw.hwnd, lp);
                    ::SetCapture(bw.hwnd);
                }
                switchActiveTab(bw, z.index);
            }
            return 0;
        case HitKind::TabOverflow:
            showTabOverflowMenu(bw, z.rect);
            return 0;
        case HitKind::BackButton:
            if (!bw.subPathStack.empty()) {
                bw.subPathStack.pop_back();
                bw.resetScroll();
                closeBoxSearch(bw, true);
                refreshBoxContent(bw, true);
                rebuildWatchers();
                paintBox(bw);
            }
            return 0;
        case HitKind::SearchButton:
            if (bw.state.searchActive)
                closeBoxSearch(bw, true);
            else
                openBoxSearch(bw);
            return 0;
        case HitKind::PrivacyButton:
            bw.state.box.privacy = !bw.state.box.privacy;
            paintBox(bw);
            saveAndNotifyLayout();
            return 0;
        case HitKind::ViewButton:
            if (Tab* t = bw.state.box.currentTab()) {
                const bool currentlyList = (t->viewMode == ViewMode::List) || (t->viewMode == ViewMode::Inherit && bw.state.defaultListView);
                t->viewMode = currentlyList ? ViewMode::Grid : ViewMode::List;
                bw.resetScroll();
                paintBox(bw);
                saveAndNotifyLayout();
            }
            return 0;
        case HitKind::CollapseButton: {
            toggleRollUp(bw);
            return 0;
        }
        case HitKind::MenuButton: {
            POINT tl {z.rect.left, z.rect.top};
            POINT br {z.rect.right, z.rect.bottom};
            ::ClientToScreen(bw.hwnd, &tl);
            ::ClientToScreen(bw.hwnd, &br);
            const RECT anchorScreen {tl.x, tl.y, br.x, br.y};
            POINT pt {br.x, br.y};
            showBoxHeaderMenu(bw, pt, &anchorScreen);
            return 0;
        }
        case HitKind::FilterClear:
            closeBoxSearch(bw, true);
            return 0;
        case HitKind::SwitchMatchTab:
            if (z.index >= 0 && z.index < static_cast<int>(bw.state.box.tabs.size())
                && z.index != bw.state.box.activeTab) {
                bw.state.box.activeTab = z.index;
                bw.subPathStack.clear();
                bw.resetScroll();
                refreshBoxContent(bw, true);
                updateOtherTabSearchHint(bw);
                bw.state.selection.select(bw.state.visibleItems, 0);
                rebuildWatchers();
                paintBox(bw);
                saveAndNotifyLayout();
            }
            return 0;
        case HitKind::ScrollbarThumb:
            if (bw.state.maxScrollY > 0) {
                bw.stopWheel();
                syncAnimationTimerResolution();
                bw.dragMode = DragMode::ScrollbarThumb;
                bw.scrollDragStartY = y;
                bw.scrollDragStartScroll = bw.state.scrollY;
                ::SetCapture(bw.hwnd);
            }
            return 0;
        case HitKind::ScrollbarTrack:
            if (bw.state.maxScrollY > 0) {
                const float travel = std::max(1.f, bw.state.scrollbarTrackH - bw.state.scrollbarThumbH);
                const float rel = std::clamp((static_cast<float>(y) - bw.state.scrollbarTrackTop - bw.state.scrollbarThumbH * 0.5f) / travel, 0.f, 1.f);
                const int target = static_cast<int>(std::lround(rel * static_cast<float>(bw.state.maxScrollY)));
                bw.scrollTargetY = static_cast<double>(target);
                bw.scrollPosY = static_cast<double>(target);
                bw.state.scrollY = target;
                bw.stopWheel();
                syncAnimationTimerResolution();
                paintBox(bw);
            }
            return 0;
        case HitKind::Item:
            if (z.index < 0 || z.index >= static_cast<int>(bw.state.visibleItems.size()))
                return 0;
            bw.stopWheel();
            syncAnimationTimerResolution();
            bw.itemPressPath = bw.state.visibleItems[z.index].fullPath;
            // A press inside a group can start a drag. Collapse/toggle only on a plain release.
            bw.selectOnRelease = !(wp & MK_SHIFT) && bw.state.selection.paths.contains(bw.itemPressPath);
            bw.toggleOnRelease = (wp & MK_CONTROL) != 0;
            if (!bw.selectOnRelease)
                bw.state.selection.select(bw.state.visibleItems, z.index, bw.toggleOnRelease, (wp & MK_SHIFT) != 0);
            bw.dragMode = DragMode::ItemPress;
            bw.itemPressClient = POINT {x, y};
            ::SetCapture(bw.hwnd);
            paintBox(bw);
            return 0;
        case HitKind::HeaderDrag:
            if (!bw.state.box.locked) {
                // The first click of a double-click must not snap or save a temporary position.
                bw.dragMode = DragMode::HeaderPress;
                bw.dragStartScreen = screenPoint(bw.hwnd, lp);
                ::GetWindowRect(bw.hwnd, &bw.dragStartWindowRect);
                ::SetCapture(bw.hwnd);
            }
            return 0;
        case HitKind::ResizeLeft:
        case HitKind::ResizeRight:
        case HitKind::ResizeBottom:
        case HitKind::ResizeBottomLeft:
        case HitKind::ResizeBottomRight:
            if (!bw.state.box.locked) {
                bw.dragMode = z.kind == HitKind::ResizeLeft        ? DragMode::ResizeLeft
                    : z.kind == HitKind::ResizeRight               ? DragMode::ResizeRight
                    : z.kind == HitKind::ResizeBottom              ? DragMode::ResizeBottom
                    : z.kind == HitKind::ResizeBottomLeft          ? DragMode::ResizeBottomLeft
                                                                   : DragMode::ResizeBottomRight;
                bw.dragStartScreen = screenPoint(bw.hwnd, lp);
                ::GetWindowRect(bw.hwnd, &bw.dragStartWindowRect);
                ::SetCapture(bw.hwnd);
            }
            return 0;
        default:
            if (z.kind == HitKind::None && !(wp & (MK_CONTROL | MK_SHIFT)) && !bw.state.selection.paths.empty()) {
                bw.state.selection = {};
                paintBox(bw);
            }
            return 0;
        }
    }
    case WM_CAPTURECHANGED:
        if (bw.dragMode != DragMode::None) {
            const bool hadDropHighlights = (bw.dragMode == DragMode::TabDrag || bw.dragMode == DragMode::Move);
            const bool wasSnapActive = bw.state.snapActive;
            bw.dragMode = DragMode::None;
            bw.itemPressPath.clear();
            const bool wasTabPress = !bw.pressedTabId.empty();
            bw.clearTabDrag();
            bw.state.snapActive = false;
            if (hadDropHighlights)
                clearTabDropHighlights();
            if (wasSnapActive || wasTabPress)
                paintBox(bw);
            scheduleEdgeTuckIfOutside(bw);
        }
        break;
    case WM_LBUTTONUP: {
        if (bw.dragMode != DragMode::None) {
            const ScopedExit tuckCheck {[this, boxId = bw.id] { scheduleEdgeTuckForId(boxId); }};
            const DragMode finished = bw.dragMode;
            int tabSlot = -1;
            bool validTab = false;
            if (finished == DragMode::TabDrag) {
                const auto* active = bw.state.box.currentTab();
                validTab = active && active->id == bw.pressedTabId && !bw.state.box.locked;
                // Scrolling may have brought different-width tabs under a stationary pointer.
                // In that case commit the insertion line that was actually shown.
                const POINT pt {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                tabSlot = pt.x == bw.tabDragClient.x && pt.y == bw.tabDragClient.y
                    ? bw.state.tabInsert
                    : BoxRenderer::tabDrop(bw.hits, pt, static_cast<int>(bw.state.box.tabs.size())).slot;
            }
            if (finished == DragMode::ItemPress && bw.selectOnRelease) {
                const auto& items = bw.state.visibleItems;
                const auto at = std::ranges::find(items, bw.itemPressPath, &FileEntry::fullPath);
                if (at != items.end())
                    bw.state.selection.select(items, static_cast<int>(at - items.begin()), bw.toggleOnRelease);
                paintBox(bw);
            }
            bw.dragMode = DragMode::None;
            bw.itemPressPath.clear();
            bw.clearTabDrag();
            bw.state.snapActive = false;
            ::ReleaseCapture();

            if (finished == DragMode::TabPress) {
                paintBox(bw);
                return 0;
            }
            if (finished == DragMode::TabDrag) {
                clearTabDropHighlights();
                if (validTab && tabSlot >= 0 && moveActiveTab(bw.state.box, tabSlot)) {
                    updateOtherTabSearchHint(bw);
                    saveAndNotifyLayout();
                }
                paintBox(bw);
                if (validTab && tabSlot < 0) {
                    const std::string srcBoxId = bw.id;
                    const std::string tabId = bw.state.box.currentTab()->id;
                    const POINT cur = screenPoint(bw.hwnd, lp);
                    if (BoxWindow* target = findBoxWindowAtScreen(cur, srcBoxId)) {
                        const std::string dstBoxId = target->id;
                        bool merged = false;
                        {
                            const std::lock_guard lock(m_mutex);
                            syncLayoutFromWindowsLocked();
                            merged = mergeTabIntoBox(m_layout, srcBoxId, tabId, dstBoxId);
                        }
                        if (merged) {
                            rebuildWindows();
                            rebuildWatchers();
                            saveAndNotifyLayout();
                            return 0;
                        }
                    } else if (bw.state.box.tabs.size() >= 2) {
                        RECT selfRc {};
                        ::GetWindowRect(bw.hwnd, &selfRc);
                        ::InflateRect(&selfRc, 16, 16);
                        if (!::PtInRect(&selfRc, cur)) {
                            const UINT dpi = dpiForWindow(bw.hwnd);
                            const double scale = static_cast<double>(dpi) / 96.0;
                            const int dropX = static_cast<int>(std::lround(cur.x / scale)) - bw.state.box.width / 2;
                            const int dropY = static_cast<int>(std::lround(cur.y / scale)) - 18;
                            bool split = false;
                            {
                                const std::lock_guard lock(m_mutex);
                                syncLayoutFromWindowsLocked();
                                split = splitTabToNewBox(m_layout, srcBoxId, tabId, dropX, dropY).has_value();
                            }
                            if (split) {
                                rebuildWindows();
                                rebuildWatchers();
                                saveAndNotifyLayout();
                                return 0;
                            }
                        }
                    }
                }
                return 0;
            }

            if (finished == DragMode::ScrollbarThumb) {
                paintBox(bw);
                return 0;
            }
            if (finished != DragMode::ItemPress && finished != DragMode::HeaderPress) {
                const bool flush = (wp & MK_SHIFT) != 0;
                if (finished == DragMode::Move && !bw.state.desktopIcon) {
                    const POINT cur = screenPoint(bw.hwnd, lp);
                    BoxWindow* mergeTarget = flush ? nullptr : findBoxHeaderAtScreen(cur, bw.id);
                    clearTabDropHighlights();
                    if (mergeTarget) {
                        const std::string srcBoxId = bw.id;
                        const std::string dstBoxId = mergeTarget->id;
                        bool merged = false;
                        {
                            const std::lock_guard lock(m_mutex);
                            syncLayoutFromWindowsLocked();
                            merged = mergeBoxIntoBox(m_layout, srcBoxId, dstBoxId);
                        }
                        if (merged) {
                            rebuildWindows();
                            rebuildWatchers();
                            saveAndNotifyLayout();
                            return 0;
                        }
                    }
                }
                RECT rc {};
                ::GetWindowRect(bw.hwnd, &rc);
                UINT dpi = dpiForWindow(bw.hwnd);
                const RectI work = workAreaLogicalForRect(rc, &dpi);
                const auto logical = logicalRect(rc, dpi);
                bool snap = true;
                {
                    const std::lock_guard lock(m_mutex);
                    snap = m_settings.snapToGrid;
                }
                const bool altHeld = (::GetKeyState(VK_MENU) & 0x8000) != 0;
                RectI snapped = clampBoxRect(logical, work, bw.state.box.collapsed);
                if ((snap || flush) && !altHeld) {
                    const int gap = flush ? 0 : kSnapGap;
                    const auto siblings = siblingRects(bw, dpi);
                    snapped = finished == DragMode::Move
                        ? snapBoxRect(logical, work, siblings, {.grid = true, .collapsed = bw.state.box.collapsed, .gap = gap})
                        : snapResizeRect(logical, resizeEdges(finished), work, siblings, gap);
                }

                bw.state.box.x = snapped.left;
                bw.state.box.y = snapped.top;
                bw.state.box.width = snapped.width();
                if (!bw.state.box.collapsed)
                    bw.state.box.height = snapped.height();

                if (bw.state.box.edgeDock && finished == DragMode::Move) {
                    bw.state.box.dockEdge = nearestDockEdge(snapped, work);
                    snapped = dockedExpandedRect(bw.state.box, work, bw.state.box.dockEdge);
                    bw.state.box.x = snapped.left;
                    bw.state.box.y = snapped.top;
                }

                const auto px = boxPixelRect(snapped, dpi);
                ::SetWindowPos(bw.hwnd, nullptr, px.left, px.top, px.width(), px.height(), SWP_NOZORDER | SWP_NOACTIVATE);
                paintBox(bw);
                saveAndNotifyLayout();
                if (!m_placedIcons.empty())
                    ::SetTimer(m_hostHwnd, kTimerHostDeferredLayout, 100, nullptr);
            }
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        const HitZone z = BoxRenderer::hitTest(bw.hits, x, y);
        // Header buttons and tabs respond to every single click: never swallow the 2nd rapid click.
        if (BoxRenderer::isSingleClickControl(z.kind))
            return handleBoxMessage(bw, WM_LBUTTONDOWN, wp, lp);
        if (z.kind == HitKind::HeaderDrag && bw.lastDownHitKind == HitKind::HeaderDrag) {
            // Double-click title bar toggles roll-up collapse (only when both clicks hit HeaderDrag).
            toggleRollUp(bw);
            return 0;
        }
        if (z.kind == HitKind::NoteBody) {
            if (const Tab* t = bw.state.box.currentTab(); t && m_cb.onEditNote)
                m_cb.onEditNote(bw.id, t->id);
            return 0;
        }
        if (z.kind == HitKind::Item && z.index >= 0 && z.index < static_cast<int>(bw.state.visibleItems.size())) {
            const FileEntry entry = bw.state.visibleItems[static_cast<std::size_t>(z.index)];
            activateItem(bw, entry);
            return 0;
        }
        return 0;
    }
    case WM_RBUTTONUP: {
        cancelEdgeExpand(bw);
        ::KillTimer(bw.hwnd, kTimerTooltip);
        m_tooltip.hide();
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        POINT screen {x, y};
        ::ClientToScreen(bw.hwnd, &screen);
        const HitZone z = BoxRenderer::hitTest(bw.hits, x, y);
        if (z.kind == HitKind::Tab && z.index >= 0 && z.index < static_cast<int>(bw.state.box.tabs.size())) {
            showTabContextMenu(bw, z.index, screen);
        } else if (z.kind == HitKind::Item && z.index >= 0 && z.index < static_cast<int>(bw.state.visibleItems.size())) {
            bw.state.selection.select(bw.state.visibleItems, z.index);
            const auto entry = bw.state.visibleItems[z.index];
            paintBox(bw);
            if (!bw.state.desktopIcon || !requestDesktopMenu(bw, entry, screen))
                showItemContextMenu(bw, entry, screen);
        } else if (!bw.state.desktopIcon) {
            showBoxHeaderMenu(bw, screen);
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        if (bw.dragMode == DragMode::TabDrag || bw.dragMode == DragMode::TabPress)
            return 0;
        ::KillTimer(bw.hwnd, kTimerTooltip);
        m_tooltip.hide();
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (delta == 0)
            return 0;
        if (bw.state.box.tabs.size() >= 2) {
            POINT pt {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ::ScreenToClient(bw.hwnd, &pt);
            const HitZone hz = BoxRenderer::hitTest(bw.hits, pt.x, pt.y);
            if (hz.kind == HitKind::Tab || hz.kind == HitKind::TabOverflow) {
                const int step = delta > 0 ? -1 : 1;
                const int nextIdx = std::clamp(bw.state.box.activeTab + step, 0, static_cast<int>(bw.state.box.tabs.size()) - 1);
                switchActiveTab(bw, nextIdx);
                return 0;
            }
        }
        if (bw.state.maxScrollY <= 0)
            return 0;
        UINT sysLines = 3;
        ::SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &sysLines, 0);
        const UINT dpi = dpiForWindow(bw.hwnd);
        const int fallbackRow = static_cast<int>(std::lround((bw.state.lastRenderedListView ? 32.0 : 82.0) * dpi / 96.0));
        const int rowStep = bw.state.scrollRowStepPx > 0 ? bw.state.scrollRowStepPx : fallbackRow;

        const bool gliding = bw.state.wheelMotion == WheelMotion::Glide;
        const double curPos = gliding ? bw.scrollPosY : static_cast<double>(bw.state.scrollY);
        const double nextTarget = computeWheelScrollTarget(curPos, bw.scrollTargetY, bw.scrollDir, gliding,
            delta, rowStep, bw.state.lastRenderedListView, static_cast<int>(sysLines), bw.state.maxScrollY);

        if (std::abs(nextTarget - curPos) > 0.25 || std::abs(nextTarget - bw.scrollTargetY) > 0.25) {
            bw.scrollDir = delta > 0 ? -1 : 1;
            bw.scrollPosY = curPos;
            bw.scrollTargetY = nextTarget;
            if (std::abs(delta) < 120) {
                // Precision touchpad / high-res wheel: track pointer 1:1 with zero artificial lag.
                bw.scrollPosY = nextTarget;
                bw.state.scrollY = std::clamp(static_cast<int>(std::lround(nextTarget)), 0, bw.state.maxScrollY);
                bw.state.wheelMotion = WheelMotion::Direct;
                // Precision wheels have no glide timer; wait for a pause in the input burst.
                ::SetTimer(bw.hwnd, kTimerScroll, 90, nullptr);
                syncAnimationTimerResolution();
                paintBox(bw);
            } else {
                // Discrete mouse wheel: smooth 165 ms OutCubic glide from current position to row-aligned target
                // (no jarring initial teleport jump; immediate reversal discards old momentum).
                bw.scrollFromY = curPos;
                ::QueryPerformanceCounter(&bw.scrollStartQpc);
                bw.state.wheelMotion = WheelMotion::Glide;
                syncAnimationTimerResolution();
                ::SetTimer(bw.hwnd, kTimerScroll, 8, nullptr);
            }
        }
        return 0;
    }
    case WM_SETFOCUS: {
        if (bw.state.searchActive) {
            bw.state.searchCaretVisible = true;
            ::SetTimer(bw.hwnd, kTimerCaret, 530, nullptr);
            paintBox(bw);
        }
        return 0;
    }
    case WM_KILLFOCUS: {
        ::KillTimer(bw.hwnd, kTimerCaret);
        bool needRepaint = bw.state.searchCaretVisible;
        if (bw.state.desktopIcon && (!m_desktopMenu || m_desktopMenu->owner != bw.hwnd) && !bw.state.selection.paths.empty()) {
            bw.state.selection = {};
            needRepaint = true;
        }
        bw.state.searchCaretVisible = false;
        bool closedSearch = false;
        if (bw.state.searchActive && bw.state.filterQuery.empty()) {
            bw.state.searchActive = false;
            bw.state.otherTabMatchIndex = -1;
            bw.state.otherTabMatchCount = 0;
            bw.state.otherTabMatchTitle.clear();
            needRepaint = true;
            closedSearch = true;
        }
        if (needRepaint)
            paintBox(bw);
        if (closedSearch)
            scheduleEdgeTuckIfOutside(bw);
        return 0;
    }
    case WM_IME_STARTCOMPOSITION: {
        const Tab* t = bw.state.box.currentTab();
        if (t && t->kind != BoxKind::Note) {
            if (!bw.state.searchActive)
                openBoxSearch(bw);
            if (HIMC himc = ::ImmGetContext(bw.hwnd)) {
                const RECT& r = bw.state.searchInputRect;
                const LONG cx = r.right > r.left
                    ? std::clamp<LONG>(static_cast<LONG>(std::lround(bw.state.searchCaretX)), r.left + 4, r.right - 8)
                    : 24;
                const LONG cy = r.bottom > r.top ? r.top + 3 : 40;
                COMPOSITIONFORM cf {};
                cf.dwStyle = CFS_POINT;
                cf.ptCurrentPos = POINT {cx, cy};
                ::ImmSetCompositionWindow(himc, &cf);
                CANDIDATEFORM cdf {};
                cdf.dwStyle = CFS_CANDIDATEPOS;
                cdf.ptCurrentPos = POINT {cx, (r.bottom > r.top ? r.bottom + 2 : cy + 22)};
                ::ImmSetCandidateWindow(himc, &cdf);
                ::ImmReleaseContext(bw.hwnd, himc);
            }
        }
        return ::DefWindowProcW(bw.hwnd, msg, wp, lp);
    }
    case WM_CHAR: {
        const wchar_t ch = static_cast<wchar_t>(wp);
        // Handle the translated character once. Handling only VK_SPACE would
        // leave a queued WM_CHAR which opens search behind the preview.
        if (ch == L' ' && !bw.state.searchActive && bw.state.filterQuery.empty()
            && !(::GetKeyState(VK_SHIFT) & 0x8000) && !(::GetKeyState(VK_CONTROL) & 0x8000)) {
            if ((lp & (1L << 30)) || bw.state.globalPrivacy || bw.state.box.privacy || bw.state.box.collapsed
                || bw.state.capsuleMode || bw.state.selection.paths.size() != 1 || bw.dragMode != DragMode::None)
                return 0;
            const int index = bw.state.selection.focusedIndex(bw.state.visibleItems);
            if (index >= 0 && m_cb.onPreview)
                m_cb.onPreview(bw.hwnd, bw.state.visibleItems[index].fullPath);
            return 0;
        }
        if (ch >= 0x20 && ch != 0x7F && !bw.state.globalPrivacy && !bw.state.box.privacy) {
            const Tab* t = bw.state.box.currentTab();
            if (t && t->kind != BoxKind::Note) {
                if (bw.state.filterQuery.size() < 80) {
                    if (bw.state.box.collapsed)
                        openBoxSearch(bw);
                    if (!bw.state.searchActive) {
                        bw.state.searchActive = true;
                        bw.state.searchCaretVisible = true;
                        ::SetTimer(bw.hwnd, kTimerCaret, 530, nullptr);
                    } else {
                        bw.state.searchCaretVisible = true;
                    }
                    bw.state.filterQuery.push_back(ch);
                    bw.resetScroll();
                    refreshBoxContent(bw, false);
                    updateOtherTabSearchHint(bw);
                    bw.state.selection.select(bw.state.visibleItems, 0);
                    paintBox(bw);
                }
            }
        }
        return 0;
    }
    case WM_KEYDOWN: {
        if (wp == VK_ESCAPE && (bw.dragMode == DragMode::TabDrag || bw.dragMode == DragMode::TabPress)) {
            ::ReleaseCapture();
            return 0;
        }
        if ((bw.state.globalPrivacy || bw.state.box.privacy) && wp != VK_ESCAPE)
            return 0;
        if (wp == 'A' && (::GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            bw.state.selection.selectAll(bw.state.visibleItems);
            paintBox(bw);
            return 0;
        }
        if (!bw.state.desktopIcon && wp == 'F' && (::GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            openBoxSearch(bw);
            return 0;
        }
        if (wp == VK_ESCAPE) {
            if (bw.state.searchActive || !bw.state.filterQuery.empty()) {
                closeBoxSearch(bw, true);
            } else if (bw.state.selection.paths.size() > 1) {
                bw.state.selection = {};
                paintBox(bw);
            } else if (m_peekActive.load()) {
                setPeek(false);
            }
            return 0;
        }
        if (wp == VK_BACK) {
            if (!bw.state.filterQuery.empty()) {
                bw.state.filterQuery.pop_back();
                bw.state.searchCaretVisible = true;
                refreshBoxContent(bw, false);
                updateOtherTabSearchHint(bw);
                bw.state.selection.select(bw.state.visibleItems, 0);
                paintBox(bw);
            } else if (bw.state.searchActive) {
                closeBoxSearch(bw, true);
            } else if (!bw.subPathStack.empty()) {
                bw.subPathStack.pop_back();
                bw.resetScroll();
                refreshBoxContent(bw, true);
                rebuildWatchers();
                paintBox(bw);
            }
            return 0;
        }
        const int selected = bw.state.selection.focusedIndex(bw.state.visibleItems);
        // Rename, open and recycle remain single-item actions.
        if (bw.state.selection.paths.size() > 1 && (wp == VK_DELETE || wp == VK_F2 || wp == VK_RETURN))
            return 0;
        if (wp == VK_RETURN && selected >= 0 && selected < static_cast<int>(bw.state.visibleItems.size())) {
            const FileEntry entry = bw.state.visibleItems[static_cast<std::size_t>(selected)];
            if ((::GetKeyState(VK_MENU) & 0x8000) != 0) {
                showFileProperties(entry.fullPath, bw.hwnd);
                return 0;
            }
            activateItem(bw, entry);
            return 0;
        }
        if (wp == VK_F2 && selected >= 0 && selected < static_cast<int>(bw.state.visibleItems.size())) {
            const FileEntry& entry = bw.state.visibleItems[static_cast<std::size_t>(selected)];
            beginRename(bw, entry);
            return 0;
        }
        if (wp == VK_DELETE && selected >= 0 && selected < static_cast<int>(bw.state.visibleItems.size())) {
            const FileEntry entry = bw.state.visibleItems[static_cast<std::size_t>(selected)];
            const bool icon = bw.state.desktopIcon;
            // A Shell confirmation may pump a watcher update that removes the icon window.
            if (shellTrashFiles({entry.fullPath}, bw.hwnd) && !icon) {
                refreshBoxContent(bw, true);
                paintBox(bw);
            }
            return 0;
        }
        if (wp == 'C' && (::GetKeyState(VK_CONTROL) & 0x8000) != 0
            && selected >= 0 && selected < static_cast<int>(bw.state.visibleItems.size())) {
            const auto files = bw.state.selection.ordered(bw.state.visibleItems);
            const bool shiftHeld = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
            bool copied;
            if (shiftHeld) {
                std::wstring text;
                for (const auto& path : files) {
                    if (!text.empty())
                        text += L"\r\n";
                    text += path;
                }
                copied = copyTextToClipboard(text);
            } else {
                copied = copyFilesToClipboard(files);
            }
            if (copied && m_cb.onNotify) {
                Lang lang;
                {
                    const std::lock_guard lock(m_mutex);
                    lang = m_look.lang;
                }
                m_cb.onNotify(shiftHeld ? tr(lang, "已复制路径", "已複製路徑", "Paths copied")
                                        : tr(lang, "已复制文件", "已複製檔案", "Files copied"));
            }
            return 0;
        }
        if (wp == 'V' && (::GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            if (bw.state.searchActive) {
                if (const std::wstring text = readClipboardText(); !text.empty()) {
                    const std::size_t room = bw.state.filterQuery.size() < 80 ? (80 - bw.state.filterQuery.size()) : 0;
                    if (room > 0) {
                        bw.state.filterQuery.append(text, 0, std::min(room, text.size()));
                        bw.state.searchCaretVisible = true;
                        bw.resetScroll();
                        refreshBoxContent(bw, false);
                        updateOtherTabSearchHint(bw);
                        bw.state.selection.select(bw.state.visibleItems, 0);
                        paintBox(bw);
                    }
                    return 0;
                }
            }
            if (const Tab* t = bw.state.box.currentTab(); t && t->kind == BoxKind::Folder && clipboardHasFiles()) {
                if (!prepareFolder(bw, *t))
                    return 0;
                const std::wstring dir = resolveTabFolder(bw, *t);
                if (pasteFilesFromClipboard(dir, bw.hwnd)) {
                    refreshBoxContent(bw, true);
                    paintBox(bw);
                }
            }
            return 0;
        }
        if (wp == VK_F5) {
            if (bw.state.desktopIcon || bw.desktopRoot())
                requestDesktopView();
            if (const Tab* t = bw.state.box.currentTab()) {
                if (t->kind == BoxKind::Smart) {
                    if (m_cb.onRequestSmartRefresh)
                        m_cb.onRequestSmartRefresh(bw.id, t->id);
                } else if (t->kind == BoxKind::Folder) {
                    refreshBoxContent(bw, true);
                    paintBox(bw);
                }
            }
            return 0;
        }
        if ((wp == VK_DOWN || wp == VK_UP) && !bw.state.visibleItems.empty()) {
            const int count = static_cast<int>(bw.state.visibleItems.size());
            const int next = selected < 0 ? 0 : std::clamp(selected + (wp == VK_DOWN ? 1 : -1), 0, count - 1);
            bw.state.selection.select(bw.state.visibleItems, next, false, (::GetKeyState(VK_SHIFT) & 0x8000) != 0);
            paintBox(bw);
            return 0;
        }
        return 0;
    }
    default:
        return ::DefWindowProcW(bw.hwnd, msg, wp, lp);
    }
    return ::DefWindowProcW(bw.hwnd, msg, wp, lp);
}

void BoxHost::openItem(const std::wstring& path)
{
    m_cb.onOpenPath(path, PathAction::Open);
    if (m_peekActive.load())
        setPeek(false);
}

void BoxHost::activateItem(BoxWindow& bw, const FileEntry& entry)
{
    if (bw.state.opensInsideBox(entry)) {
        bw.subPathStack.push_back(entry.name);
        bw.state.filterQuery.clear();
        bw.resetScroll();
        bw.state.selection = {};
        refreshBoxContent(bw, true);
        rebuildWatchers();
        paintBox(bw);
    } else {
        openItem(entry.fullPath);
    }
}

void BoxHost::beginRename(BoxWindow& bw, const FileEntry& entry)
{
    if (bw.state.globalPrivacy || bw.state.box.privacy)
        return;
    ::KillTimer(bw.hwnd, kTimerTooltip);
    m_tooltip.hide();
    const UINT dpi = dpiForWindow(bw.hwnd);
    const auto px = [dpi](int n) { return ::MulDiv(n, dpi, 96); };
    const auto& items = bw.state.visibleItems;
    const auto found = std::ranges::find(items, entry.fullPath, &FileEntry::fullPath);
    const int index = found == items.end() ? -1 : static_cast<int>(found - items.begin());
    if (index >= 0 && !bw.state.desktopIcon && bw.state.scrollRowStepPx > 0) {
        const int row = index / bw.state.itemsPerRow;
        const int height = bw.state.itemViewport.bottom - bw.state.itemViewport.top;
        const int step = bw.state.scrollRowStepPx;
        const int y = std::clamp(bw.state.scrollY, std::max(0, (row + 1) * step - std::max(height, step)), row * step);
        if (y != bw.state.scrollY) {
            bw.resetScroll();
            bw.state.scrollY = y;
            bw.scrollTargetY = bw.scrollPosY = y;
            paintBox(bw);
        }
    }

    // A new file may be excluded by this tab's filter. Anchor it to the
    // content area in that case instead of editing a different, visible file.
    RECT label = bw.state.itemViewport;
    label.bottom = label.top + px(32);
    for (const auto& hit : bw.hits) {
        if (hit.kind != HitKind::Item || hit.index != index)
            continue;
        label = hit.rect;
        if (bw.state.desktopIcon) {
            const auto& metrics = bw.state.desktopMetrics;
            label.top += metrics.iconPx + 2 * metrics.padding;
        } else if (bw.state.lastRenderedListView) {
            label.left += px(28);
        } else {
            label.top += px(44);
        }
        break;
    }
    ::MapWindowPoints(bw.hwnd, nullptr, reinterpret_cast<POINT*>(&label), 2);
    Look look;
    {
        const std::lock_guard lock(m_mutex);
        look = m_look;
    }
    if (m_cb.renameFile && m_rename.open(bw.hwnd, label, bw.state.lastRenderedListView, dpi,
            look, entry.fullPath, entry.name, entry.isFolder, m_cb.renameFile))
        return;
    if (m_cb.onLog)
        m_cb.onLog("warning", "Could not create inline rename editor, using host dialog");
    if (m_cb.onRequestRenameFile)
        m_cb.onRequestRenameFile(winshun::utf8(entry.fullPath), winshun::utf8(entry.name));
}

void BoxHost::toggleRollUp(BoxWindow& bw)
{
    RECT rc {};
    if (!::GetWindowRect(bw.hwnd, &rc))
        return;
    UINT dpi = 96;
    const auto work = workAreaLogicalForRect(rc, &dpi);
    auto& box = bw.state.box;
    box.collapsed = !box.collapsed;
    if (box.collapsed)
        closeBoxSearch(bw, true);
    // Keep the saved anchor for the next roll-up, including after a restart.
    const int top = box.collapsed ? box.y : ::MulDiv(rc.top, 96, dpi);
    const auto bounds = clampBoxRect({box.x, top, box.x + box.width, top + box.height}, work, box.collapsed);
    const auto px = boxPixelRect(bounds, dpi);
    ::SetWindowPos(bw.hwnd, nullptr, rc.left, px.top, rc.right - rc.left, px.height(), SWP_NOZORDER | SWP_NOACTIVATE);
    paintBox(bw);
    saveAndNotifyLayout();
}

void BoxHost::openBoxSearch(BoxWindow& bw)
{
    const Tab* t = bw.state.box.currentTab();
    if (!t || t->kind == BoxKind::Note)
        return;
    if (bw.state.box.collapsed)
        toggleRollUp(bw);
    if (bw.state.box.edgeDock && bw.state.capsuleMode)
        setEdgeCapsuleState(bw, false);
    bw.state.searchActive = true;
    bw.state.searchCaretVisible = true;
    ::SetFocus(bw.hwnd);
    ::SetTimer(bw.hwnd, kTimerCaret, 530, nullptr);
    updateOtherTabSearchHint(bw);
    paintBox(bw);
}

void BoxHost::closeBoxSearch(BoxWindow& bw, bool clearQuery)
{
    ::KillTimer(bw.hwnd, kTimerCaret);
    const bool hadQuery = !bw.state.filterQuery.empty();
    const bool wasActive = bw.state.searchActive || bw.state.searchCaretVisible || bw.state.otherTabMatchIndex >= 0;
    bw.state.searchActive = false;
    bw.state.searchCaretVisible = false;
    bw.state.otherTabMatchIndex = -1;
    bw.state.otherTabMatchCount = 0;
    bw.state.otherTabMatchTitle.clear();
    if (clearQuery)
        bw.state.filterQuery.clear();
    if (clearQuery && hadQuery) {
        bw.resetScroll();
        refreshBoxContent(bw, false);
        paintBox(bw);
    } else if (wasActive) {
        paintBox(bw);
    }
    scheduleEdgeTuckIfOutside(bw);
}

void BoxHost::updateOtherTabSearchHint(BoxWindow& bw)
{
    bw.state.otherTabMatchIndex = -1;
    bw.state.otherTabMatchCount = 0;
    bw.state.otherTabMatchTitle.clear();
    if (bw.state.filterQuery.empty() || !bw.state.visibleItems.empty() || bw.state.box.tabs.size() < 2)
        return;

    const std::wstring pubDesktop = publicDesktopFolder();
    int bestIndex = -1;
    int bestCount = 0;
    for (int i = 0; i < static_cast<int>(bw.state.box.tabs.size()); ++i) {
        if (i == bw.state.box.activeTab)
            continue;
        const Tab& t = bw.state.box.tabs[static_cast<std::size_t>(i)];
        if (t.kind == BoxKind::Note)
            continue;
        std::vector<FileEntry> raw;
        EntryScope scope;
        if (t.kind == BoxKind::Folder) {
            const std::string resolved = resolveTabPath(t, m_storageParent);
            if (resolved.empty())
                continue;
            bool exists = false;
            if (!storageCategory(t).empty() && !safeStorageDirectory(winshun::fsPath(resolved), false, m_storageParent))
                continue;
            raw = enumerateFolder(winshun::wide(resolved), &exists);
            if (isDesktopToken(t.folderPath) && !pubDesktop.empty()) {
                std::set<std::wstring> seen;
                for (const FileEntry& e : raw)
                    seen.insert(lowerNameKey(e.name));
                bool pubExists = false;
                for (const FileEntry& pe : enumerateFolder(pubDesktop, &pubExists)) {
                    if (seen.insert(lowerNameKey(pe.name)).second)
                        raw.push_back(pe);
                }
            }
            if (isDesktopToken(t.folderPath) && !m_placedIcons.empty())
                scope.excluded = &m_placedIcons;
            scope.category = t.filterMode;
        } else if (t.kind == BoxKind::Smart) {
            const std::lock_guard lock(m_mutex);
            if (auto it = m_smartCache.find(t.id); it != m_smartCache.end())
                raw = it->second;
        }
        const int count = static_cast<int>(countMatches(raw, bw.state.filterQuery, scope));
        if (count > bestCount) {
            bestCount = count;
            bestIndex = i;
        }
    }
    if (bestIndex >= 0 && bestCount > 0) {
        bw.state.otherTabMatchIndex = bestIndex;
        bw.state.otherTabMatchCount = bestCount;
        bw.state.otherTabMatchTitle = winshun::wide(bw.state.box.tabs[static_cast<std::size_t>(bestIndex)].title);
    }
}

void BoxHost::showBoxHeaderMenu(BoxWindow& bw, POINT screenPt, const RECT* anchorRect)
{
    Look look;
    bool dblClickHide = true;
    bool deskCtxMenu = true;
    bool native = false;
    {
        const std::lock_guard lock(m_mutex);
        look = m_look;
        dblClickHide = m_settings.doubleClickHide;
        deskCtxMenu = m_settings.desktopContextMenu;
        native = m_layout.nativeDesktop;
    }
    const bool iconsHidden = !native && !desktopIconsVisible();
    const bool zh = look.lang != Lang::En;
    Tab* tab = bw.state.box.currentTab();
    const bool isFolder = tab && tab->kind == BoxKind::Folder;
    const bool isSmart = tab && tab->kind == BoxKind::Smart;
    const bool isNote = tab && tab->kind == BoxKind::Note;
    const bool canUndo = m_cb.hasUndoHistory && m_cb.hasUndoHistory();
    const bool canPaste = isFolder && clipboardHasFiles();
    const int accentIdx = accentPresetIndex(bw.state.box.accentHex);

    enum Cmd {
        kSearchBox = 1,
        kNewFolder,
        kNewTextFile,
        kNewMarkdown,
        kNewBox,
        kPaste,
        kOpenFolder,
        kOpenTerminal,
        kEditNote,
        kRefresh,
        kViewGrid,
        kViewList,
        kSortName,
        kSortMod,
        kSortSize,
        kSortType,
        kSortAsc,
        kSortDesc,
        kToggleCollapse,
        kToggleEdgeDock,
        kTogglePrivacy,
        kToggleLock,
        kRenameBox,
        kAccentBase = 50, // 50..55 for kAccentPresets
        kAutoCategorize = 70,
        kPreviewOrganize,
        kUndoOrganize,
        kOpenRecycleBin,
        kToggleDesktopIcons,
        kToggleDblClickHide,
        kToggleDesktopMenu,
        kOpenWelcome,
        kManage,
        kRemoveBox,
        kMergeBase = 200,
    };

    std::vector<MenuEntry> entries;

    // 1. Primary creation & file actions for this box.
    if (isFolder) {
        entries.push_back(MenuEntry {.id = kSearchBox, .text = zh ? L"\u641c\u7d22\u6b64\u76d2\u5b50\u2026" : L"Search This Box\u2026", .shortcut = L"Ctrl+F", .icon = PhIcon::MagnifyingGlass});
        std::vector<MenuEntry> newSub = {
            {.id = kNewFolder, .text = zh ? L"\u6587\u4ef6\u5939" : L"Folder", .icon = PhIcon::FolderPlus},
            {.id = kNewTextFile, .text = zh ? L"\u6587\u672c\u6587\u6863 (.txt)" : L"Text Document (.txt)", .icon = PhIcon::FileText},
            {.id = kNewMarkdown, .text = zh ? L"Markdown \u7b14\u8bb0 (.md)" : L"Markdown Note (.md)", .icon = PhIcon::NotePencil},
            MenuEntry::sep(),
            {.id = kNewBox, .text = zh ? L"\u65b0\u5efa\u684c\u9762\u76d2\u5b50\u2026" : L"New Desktop Box\u2026", .icon = PhIcon::SquaresFour},
        };
        entries.push_back(MenuEntry {.text = zh ? L"\u65b0\u5efa" : L"New", .icon = PhIcon::Plus, .children = std::move(newSub)});
        entries.push_back(MenuEntry {.id = kPaste, .text = zh ? L"\u7c98\u8d34" : L"Paste", .shortcut = L"Ctrl+V", .enabled = canPaste, .icon = PhIcon::Clipboard});
        entries.push_back(MenuEntry {.id = kOpenFolder, .text = openInFileManagerText(look.lang), .icon = PhIcon::FolderOpen});
        entries.push_back(MenuEntry {.id = kOpenTerminal, .text = zh ? L"\u5728\u6b64\u6253\u5f00\u7ec8\u7aef" : L"Open in Terminal", .icon = PhIcon::TerminalWindow});
        entries.push_back(MenuEntry::sep());
    } else if (isSmart) {
        entries.push_back(MenuEntry {.id = kSearchBox, .text = zh ? L"\u641c\u7d22\u6b64\u76d2\u5b50\u2026" : L"Search This Box\u2026", .shortcut = L"Ctrl+F", .icon = PhIcon::MagnifyingGlass});
        entries.push_back(MenuEntry {.id = kRefresh, .text = zh ? L"\u7acb\u5373\u5237\u65b0\u667a\u80fd\u76d2\u5b50" : L"Refresh Smart Box", .shortcut = L"F5", .icon = PhIcon::ArrowsClockwise});
        entries.push_back(MenuEntry {.id = kNewBox, .text = zh ? L"\u65b0\u5efa\u684c\u9762\u76d2\u5b50\u2026" : L"New Desktop Box\u2026", .icon = PhIcon::Plus});
        entries.push_back(MenuEntry::sep());
    } else if (isNote) {
        entries.push_back(MenuEntry {.id = kEditNote, .text = zh ? L"\u7f16\u8f91\u968f\u624b\u8bb0\u2026" : L"Edit Quick Note\u2026", .icon = PhIcon::NotePencil});
        entries.push_back(MenuEntry {.id = kNewBox, .text = zh ? L"\u65b0\u5efa\u684c\u9762\u76d2\u5b50\u2026" : L"New Desktop Box\u2026", .icon = PhIcon::Plus});
        entries.push_back(MenuEntry::sep());
    }

    // 2. Cascading Sort + Appearance & Behavior submenus (keeps top-level menu ultra-compact!).
    if (tab && !isNote) {
        const bool manual = tab->manualOrders.contains(bw.orderKey());
        std::vector<MenuEntry> sortSub = {
            {.id = kSortName, .text = zh ? L"\u6309\u540d\u79f0" : L"Name", .checked = !manual && tab->sortBy == SortBy::Name},
            {.id = kSortMod, .text = zh ? L"\u6309\u4fee\u6539\u65f6\u95f4" : L"Date Modified", .checked = !manual && tab->sortBy == SortBy::Modified},
            {.id = kSortSize, .text = zh ? L"\u6309\u5927\u5c0f" : L"Size", .checked = !manual && tab->sortBy == SortBy::Size},
            {.id = kSortType, .text = zh ? L"\u6309\u7c7b\u578b" : L"Type", .checked = !manual && tab->sortBy == SortBy::Type},
            MenuEntry::sep(),
            {.id = kSortAsc, .text = zh ? L"\u5347\u5e8f" : L"Ascending", .checked = !manual && !tab->sortDesc, .icon = PhIcon::SortAscending},
            {.id = kSortDesc, .text = zh ? L"\u964d\u5e8f" : L"Descending", .checked = !manual && tab->sortDesc, .icon = PhIcon::SortDescending},
        };
        if (manual)
            sortSub.insert(sortSub.begin(), MenuEntry::section(winshun::wide(tr(look.lang, "手动排序", "手動排序", "Manual order"))));
        entries.push_back(MenuEntry {.text = zh ? L"\u6392\u5e8f\u65b9\u5f0f" : L"Sort By", .icon = PhIcon::ArrowsDownUp, .children = std::move(sortSub)});
    }

    {
        std::vector<MenuEntry> lookSub;
        if (tab) {
            lookSub.push_back(MenuEntry {
                .id = kRenameBox,
                .text = bw.state.box.tabs.size() >= 2
                    ? trW(look.lang, L"\u91cd\u547d\u540d\u5f53\u524d\u6807\u7b7e\u9875\u2026", L"\u91cd\u65b0\u547d\u540d\u76ee\u524d\u5206\u9801\u2026", L"Rename Current Tab\u2026")
                    : trW(look.lang, L"\u91cd\u547d\u540d\u6b64\u76d2\u5b50\u2026", L"\u91cd\u65b0\u547d\u540d\u6b64\u76d2\u5b50\u2026", L"Rename Box\u2026"),
                .icon = PhIcon::PencilSimple,
            });
            lookSub.push_back(MenuEntry::sep());
        }
        if (tab && !isNote) {
            const bool listNow = tab->viewMode == ViewMode::List || (tab->viewMode == ViewMode::Inherit && bw.state.defaultListView);
            lookSub.push_back(MenuEntry {.id = kViewGrid, .text = zh ? L"\u56fe\u6807\u7f51\u683c\u89c6\u56fe" : L"Icon Grid View", .checked = !listNow, .icon = PhIcon::SquaresFour});
            lookSub.push_back(MenuEntry {.id = kViewList, .text = zh ? L"\u7d27\u51d1\u5217\u8868\u89c6\u56fe" : L"Compact List View", .checked = listNow, .icon = PhIcon::List});
            lookSub.push_back(MenuEntry::sep());
        }
        lookSub.push_back(MenuEntry {.id = kToggleCollapse, .text = zh ? L"\u5377\u8d77\u4e3a\u6807\u9898\u6761" : L"Roll Up to Header", .checked = bw.state.box.collapsed, .icon = PhIcon::CaretUp});
        lookSub.push_back(MenuEntry {.id = kToggleEdgeDock, .text = zh ? L"\u8d34\u8fb9\u81ea\u52a8\u6536\u8d77\uff08\u80f6\u56ca\uff09" : L"Edge Auto-Dock Capsule", .checked = bw.state.box.edgeDock, .icon = PhIcon::SidebarSimple});
        lookSub.push_back(MenuEntry {.id = kTogglePrivacy, .text = zh ? L"\u9690\u79c1\u906e\u853d\u6b64\u76d2\u5b50" : L"Privacy Shield This Box", .checked = bw.state.box.privacy, .icon = PhIcon::EyeSlash});
        lookSub.push_back(MenuEntry {.id = kToggleLock, .text = zh ? L"\u9501\u5b9a\u4f4d\u7f6e\u4e0e\u5927\u5c0f" : L"Lock Position & Size", .checked = bw.state.box.locked, .icon = PhIcon::LockSimple});
        lookSub.push_back(MenuEntry::sep());
        for (int i = 0; i < static_cast<int>(std::size(kAccentPresets)); ++i) {
            const std::uint32_t swatch = i == 0 ? look.accent : argbOf(kAccentPresets[i].hex);
            lookSub.push_back(MenuEntry {
                .id = kAccentBase + i,
                .text = (zh ? L"\u70b9\u7f00\u8272\uff1a" : L"Accent: ") + std::wstring(zh ? kAccentPresets[i].zhName : kAccentPresets[i].enName),
                .checked = (i == accentIdx),
                .swatchArgb = swatch,
            });
        }
        entries.push_back(MenuEntry {.text = zh ? L"\u5916\u89c2\u4e0e\u884c\u4e3a" : L"Appearance & Behavior", .icon = PhIcon::Palette, .children = std::move(lookSub)});
    }
    std::vector<std::string> mergeTargets;
    {
        std::vector<MenuEntry> mergeSub;
        for (const auto& [otherId, otherBw] : m_windows) {
            if (otherBw->state.desktopIcon || otherId == bw.id)
                continue;
            const Tab* ot = otherBw->state.box.currentTab();
            std::wstring label = ot ? winshun::wide(ot->title) : winshun::wide(otherId);
            if (otherBw->state.box.tabs.size() > 1)
                label += L" (" + std::to_wstring(otherBw->state.box.tabs.size()) + L")";
            mergeSub.push_back(MenuEntry {
                .id = kMergeBase + static_cast<int>(mergeTargets.size()),
                .text = std::move(label),
                .icon = PhIcon::SquaresFour,
            });
            mergeTargets.push_back(otherId);
        }
        if (!mergeSub.empty()) {
            entries.push_back(MenuEntry {
                .text = trW(look.lang, L"\u5408\u5e76\u5230", L"\u5408\u4f75\u81f3", L"Merge Into"),
                .icon = PhIcon::SquaresFour,
                .children = std::move(mergeSub),
            });
        }
    }
    entries.push_back(MenuEntry::sep());

    // 3. Desktop Organize + Desktop Settings submenus.
    {
        std::vector<MenuEntry> orgSub = {
            {.id = kAutoCategorize, .text = zh ? L"按类型收纳…" : L"Organize by Category…", .icon = PhIcon::Sparkle},
            {.id = kPreviewOrganize, .text = zh ? L"\u6574\u7406\u684c\u9762\u6587\u4ef6\uff08\u9884\u89c8\u79fb\u52a8\uff09\u2026" : L"Organize Desktop Files (Preview)\u2026", .icon = PhIcon::Broom},
        };
        if (native)
            orgSub.front().text = zh ? L"预览按类型收纳…" : L"Preview Category Moves…";
        if (canUndo)
            orgSub.push_back(MenuEntry {.id = kUndoOrganize, .text = zh ? L"\u64a4\u9500\u4e0a\u6b21\u6574\u7406" : L"Undo Last Organize", .icon = PhIcon::ArrowUUpLeft});
        orgSub.push_back(MenuEntry::sep());
        orgSub.push_back(MenuEntry {.id = kOpenRecycleBin, .text = zh ? L"\u6253\u5f00\u56de\u6536\u7ad9" : L"Open Recycle Bin", .icon = PhIcon::Trash});
        entries.push_back(MenuEntry {.text = zh ? L"\u684c\u9762\u6574\u7406" : L"Organize Desktop", .icon = PhIcon::Broom, .children = std::move(orgSub)});
    }
    {
        std::vector<MenuEntry> deskSub = {
            {.id = kToggleDesktopIcons, .text = zh ? L"\u9690\u85cf\u7cfb\u7edf\u539f\u751f\u684c\u9762\u56fe\u6807" : L"Hide Native Desktop Icons", .checked = iconsHidden, .icon = PhIcon::Eye},
            {.id = kToggleDblClickHide, .text = zh ? L"\u53cc\u51fb\u684c\u9762\u7a7a\u767d\u5904\u9690\u85cf\u5168\u90e8" : L"Double-Click Desktop to Hide All", .checked = dblClickHide, .icon = PhIcon::CursorClick},
            {.id = kToggleDesktopMenu, .text = zh ? L"\u6dfb\u52a0\u5230\u684c\u9762\u53f3\u952e\u83dc\u5355\uff08\u7ecf\u5178\u83dc\u5355\uff09" : L"Add to Desktop Right-Click Menu", .checked = deskCtxMenu, .icon = PhIcon::SquaresFour},
            MenuEntry::sep(),
            {.id = kOpenWelcome, .text = zh ? L"\u65b0\u624b\u4e0a\u624b\u63d0\u793a\u4e0e\u51b2\u7a81\u68c0\u6d4b\u2026" : L"Quick Tips & Conflict Check\u2026", .icon = PhIcon::Info},
        };
        if (native)
            std::erase_if(deskSub, [](const MenuEntry& e) { return e.id == kToggleDesktopIcons || e.id == kToggleDblClickHide; });
        entries.push_back(MenuEntry {.text = zh ? L"\u684c\u9762\u8bbe\u7f6e" : L"Desktop Settings", .icon = PhIcon::SlidersHorizontal, .children = std::move(deskSub)});
    }
    entries.push_back(MenuEntry::sep());
    entries.push_back(MenuEntry {.id = kManage, .text = zh ? L"\u7ba1\u7406\u684c\u9762\u76d2\u5b50\u4e0e\u89c4\u5219\u2026" : L"Manage Boxes & Rules\u2026", .icon = PhIcon::GearSix});
    entries.push_back(MenuEntry {.id = kRemoveBox, .text = zh ? L"\u79fb\u9664\u6b64\u76d2\u5b50\uff08\u4e0d\u5220\u6587\u4ef6\uff09" : L"Remove This Box (Keep Files)", .danger = true, .icon = PhIcon::Trash});

    const ScopedExit tuckCheck {[this, boxId = bw.id] { scheduleEdgeTuckForId(boxId); }};
    const ScopedFlag guard {m_menuOpen};
    const int cmd = showThemedMenu(bw.hwnd, screenPt, look, entries, anchorRect);

    if (cmd >= kMergeBase && cmd < kMergeBase + static_cast<int>(mergeTargets.size())) {
        const std::string srcId = bw.id;
        const std::string dstId = mergeTargets[static_cast<std::size_t>(cmd - kMergeBase)];
        bool ok = false;
        {
            const std::lock_guard lock(m_mutex);
            syncLayoutFromWindowsLocked();
            ok = mergeBoxIntoBox(m_layout, srcId, dstId);
        }
        if (ok) {
            rebuildWindows();
            rebuildWatchers();
            saveAndNotifyLayout();
        }
        return;
    }

    if (cmd >= kAccentBase && cmd < kAccentBase + static_cast<int>(std::size(kAccentPresets))) {
        bw.state.box.accentHex = kAccentPresets[cmd - kAccentBase].hex;
        paintBox(bw);
        saveAndNotifyLayout();
        return;
    }

    auto createAndRename = [&](std::optional<std::wstring> created, const char* zhFail, const char* enFail) {
        if (created) {
            refreshBoxContent(bw, true);
            paintBox(bw);
            const std::filesystem::path path(*created);
            beginRename(bw, FileEntry {.name = path.filename().wstring(), .fullPath = *created, .isFolder = cmd == kNewFolder});
        } else if (m_cb.onNotify) {
            m_cb.onNotify(zh ? zhFail : enFail);
        }
    };

    if (isFolder && (cmd == kNewFolder || cmd == kNewTextFile || cmd == kNewMarkdown
            || cmd == kPaste || cmd == kOpenFolder || cmd == kOpenTerminal) && !prepareFolder(bw, *tab))
        return;
    switch (cmd) {
    case kSearchBox:
        openBoxSearch(bw);
        break;
    case kNewFolder:
        if (isFolder)
            createAndRename(createUniqueSubfolder(resolveTabFolder(bw, *tab), zh),
                "\u65b0\u5efa\u6587\u4ef6\u5939\u5931\u8d25\uff0c\u8bf7\u68c0\u67e5\u76ee\u5f55\u6743\u9650", "Could not create folder; check directory permissions");
        break;
    case kNewTextFile:
        if (isFolder)
            createAndRename(createUniqueTextFile(resolveTabFolder(bw, *tab), zh),
                "\u65b0\u5efa\u6587\u672c\u6587\u6863\u5931\u8d25\uff0c\u8bf7\u68c0\u67e5\u76ee\u5f55\u6743\u9650", "Could not create text file; check directory permissions");
        break;
    case kNewMarkdown:
        if (isFolder)
            createAndRename(createUniqueMarkdownFile(resolveTabFolder(bw, *tab), zh),
                "\u65b0\u5efa Markdown \u7b14\u8bb0\u5931\u8d25\uff0c\u8bf7\u68c0\u67e5\u76ee\u5f55\u6743\u9650", "Could not create Markdown file; check directory permissions");
        break;
    case kNewBox:
        if (m_cb.onAddNewBox)
            m_cb.onAddNewBox();
        break;
    case kPaste:
        if (isFolder && pasteFilesFromClipboard(resolveTabFolder(bw, *tab), bw.hwnd)) {
            refreshBoxContent(bw, true);
            paintBox(bw);
        }
        break;
    case kOpenFolder:
        if (tab)
            m_cb.onOpenPath(resolveTabFolder(bw, *tab), PathAction::Open);
        break;
    case kOpenTerminal:
        if (isFolder)
            m_cb.onOpenPath(resolveTabFolder(bw, *tab), PathAction::Terminal);
        break;
    case kOpenRecycleBin:
        shellOpenRecycleBin();
        break;
    case kEditNote:
        if (tab && m_cb.onEditNote)
            m_cb.onEditNote(bw.id, tab->id);
        break;
    case kRefresh:
        if (isSmart) {
            if (m_cb.onRequestSmartRefresh)
                m_cb.onRequestSmartRefresh(bw.id, tab->id);
        } else {
            refreshBoxContent(bw, true);
            paintBox(bw);
        }
        break;
    case kViewGrid:
    case kViewList:
        if (tab) {
            tab->viewMode = cmd == kViewGrid ? ViewMode::Grid : ViewMode::List;
            bw.resetScroll();
            paintBox(bw);
            saveAndNotifyLayout();
        }
        break;
    case kSortName:
    case kSortMod:
    case kSortSize:
    case kSortType:
        if (tab) {
            const SortBy next = cmd == kSortName ? SortBy::Name
                : cmd == kSortMod                ? SortBy::Modified
                : cmd == kSortSize               ? SortBy::Size
                                                 : SortBy::Type;
            if (!tab->manualOrders.erase(bw.orderKey()) && tab->sortBy == next)
                tab->sortDesc = !tab->sortDesc;
            else {
                tab->sortBy = next;
                tab->sortDesc = (next == SortBy::Modified || next == SortBy::Size);
            }
            refreshBoxContent(bw, false);
            paintBox(bw);
            saveAndNotifyLayout();
        }
        break;
    case kSortAsc:
    case kSortDesc:
        if (tab) {
            tab->manualOrders.erase(bw.orderKey());
            tab->sortDesc = (cmd == kSortDesc);
            refreshBoxContent(bw, false);
            paintBox(bw);
            saveAndNotifyLayout();
        }
        break;
    case kToggleCollapse: {
        toggleRollUp(bw);
        break;
    }
    case kToggleEdgeDock: {
        bw.state.box.edgeDock = !bw.state.box.edgeDock;
        if (bw.state.box.edgeDock) {
            RECT rc {};
            ::GetWindowRect(bw.hwnd, &rc);
            UINT dpi = dpiForWindow(bw.hwnd);
            const RectI work = workAreaLogicalForRect(rc, &dpi);
            const RectI boxR {bw.state.box.x, bw.state.box.y, bw.state.box.x + bw.state.box.width, bw.state.box.y + bw.state.box.height};
            bw.state.box.dockEdge = nearestDockEdge(boxR, work);
            setEdgeCapsuleState(bw, true);
        } else {
            bw.state.box.dockEdge.clear();
            bw.state.capsuleMode = false;
            bw.edgeExpanded = false;
            cancelEdgeExpand(bw);
            ::KillTimer(bw.hwnd, kTimerEdgeTuck);
            RECT rc {};
            ::GetWindowRect(bw.hwnd, &rc);
            UINT dpi = 96;
            const auto work = workAreaLogicalForRect(rc, &dpi);
            const auto& box = bw.state.box;
            const auto px = boxPixelRect(clampBoxRect({box.x, box.y, box.x + box.width, box.y + box.height}, work, box.collapsed), dpi);
            ::SetWindowPos(bw.hwnd, nullptr, px.left, px.top, px.width(), px.height(), SWP_NOZORDER | SWP_NOACTIVATE);
            paintBox(bw);
        }
        saveAndNotifyLayout();
        break;
    }
    case kTogglePrivacy:
        bw.state.box.privacy = !bw.state.box.privacy;
        paintBox(bw);
        saveAndNotifyLayout();
        break;
    case kToggleLock:
        bw.state.box.locked = !bw.state.box.locked;
        paintBox(bw);
        saveAndNotifyLayout();
        break;
    case kRenameBox:
        if (Tab* cur = bw.state.box.currentTab(); cur && m_cb.onRequestRenameTab)
            m_cb.onRequestRenameTab(bw.id, cur->id, cur->title);
        break;
    case kAutoCategorize:
        if (m_cb.onAutoCategorizeDesktop)
            m_cb.onAutoCategorizeDesktop();
        break;
    case kPreviewOrganize:
        if (m_cb.onPreviewOrganize)
            m_cb.onPreviewOrganize();
        break;
    case kUndoOrganize:
        if (m_cb.onUndoOrganize)
            m_cb.onUndoOrganize();
        break;
    case kToggleDesktopIcons:
        if (m_cb.onToggleDesktopIcons)
            m_cb.onToggleDesktopIcons(!iconsHidden);
        break;
    case kToggleDblClickHide: {
        const bool next = !dblClickHide;
        {
            const std::lock_guard lock(m_mutex);
            m_settings.doubleClickHide = next;
        }
        updateDesktopHook();
        if (m_cb.onToggleDoubleClickHide)
            m_cb.onToggleDoubleClickHide(next);
        break;
    }
    case kToggleDesktopMenu: {
        const bool next = !deskCtxMenu;
        {
            const std::lock_guard lock(m_mutex);
            m_settings.desktopContextMenu = next;
        }
        if (m_cb.onToggleDesktopContextMenu)
            m_cb.onToggleDesktopContextMenu(next);
        break;
    }
    case kOpenWelcome:
        if (m_cb.onOpenWelcome)
            m_cb.onOpenWelcome();
        break;
    case kManage:
        if (m_cb.onOpenManager)
            m_cb.onOpenManager(bw.id);
        break;
    case kRemoveBox:
        if (m_cb.onRemoveBox)
            m_cb.onRemoveBox(bw.id);
        break;
    default:
        break;
    }
}

void BoxHost::showTabContextMenu(BoxWindow& bw, int tabIndex, POINT screenPt)
{
    if (tabIndex < 0 || tabIndex >= static_cast<int>(bw.state.box.tabs.size()))
        return;
    Look look;
    {
        const std::lock_guard lock(m_mutex);
        look = m_look;
    }
    const Tab targetTab = bw.state.box.tabs[static_cast<std::size_t>(tabIndex)];
    const bool multiTab = bw.state.box.tabs.size() >= 2;

    enum Cmd { kRename = 1, kSplit = 2, kClose = 3, kMergeBase = 100 };

    std::vector<MenuEntry> entries;
    entries.push_back(MenuEntry {
        .id = kRename,
        .text = trW(look.lang, L"\u91cd\u547d\u540d\u6807\u7b7e\u9875\u2026", L"\u91cd\u65b0\u547d\u540d\u5206\u9801\u2026", L"Rename Tab\u2026"),
        .icon = PhIcon::PencilSimple,
    });
    if (multiTab) {
        entries.push_back(MenuEntry {
            .id = kSplit,
            .text = trW(look.lang, L"\u62c6\u5206\u4e3a\u72ec\u7acb\u76d2\u5b50", L"\u62c6\u5206\u70ba\u7368\u7acb\u76d2\u5b50", L"Split into New Box"),
            .icon = PhIcon::ArrowSquareOut,
        });
    }

    std::vector<std::string> mergeTargets;
    std::vector<MenuEntry> mergeSub;
    for (const auto& [otherId, otherBw] : m_windows) {
        if (otherBw->state.desktopIcon || otherId == bw.id)
            continue;
        const Tab* ot = otherBw->state.box.currentTab();
        std::wstring label = ot ? winshun::wide(ot->title) : winshun::wide(otherId);
        if (otherBw->state.box.tabs.size() > 1)
            label += L" (" + std::to_wstring(otherBw->state.box.tabs.size()) + L")";
        mergeSub.push_back(MenuEntry {
            .id = kMergeBase + static_cast<int>(mergeTargets.size()),
            .text = std::move(label),
            .icon = PhIcon::SquaresFour,
        });
        mergeTargets.push_back(otherId);
    }
    if (!mergeSub.empty()) {
        entries.push_back(MenuEntry::sep());
        entries.push_back(MenuEntry {
            .text = trW(look.lang, L"\u5408\u5e76\u5230", L"\u5408\u4f75\u81f3", L"Merge Into"),
            .icon = PhIcon::SquaresFour,
            .children = std::move(mergeSub),
        });
    }

    if (multiTab) {
        entries.push_back(MenuEntry::sep());
        entries.push_back(MenuEntry {
            .id = kClose,
            .text = trW(look.lang, L"\u5173\u95ed\u6b64\u6807\u7b7e\u9875\uff08\u4e0d\u5220\u6587\u4ef6\uff09",
                L"\u95dc\u9589\u6b64\u5206\u9801\uff08\u4e0d\u522a\u6a94\u6848\uff09", L"Close Tab (Keep Files)"),
            .danger = true,
            .icon = PhIcon::X,
        });
    }

    const ScopedExit tuckCheck {[this, boxId = bw.id] { scheduleEdgeTuckForId(boxId); }};
    int cmd;
    {
        const ScopedFlag guard {m_menuOpen};
        cmd = showThemedMenu(bw.hwnd, screenPt, look, entries);
    }

    if (cmd == kRename) {
        if (m_cb.onRequestRenameTab)
            m_cb.onRequestRenameTab(bw.id, targetTab.id, targetTab.title);
    } else if (cmd == kSplit && multiTab) {
        const std::string srcId = bw.id;
        const int newX = bw.state.box.x + 32;
        const int newY = bw.state.box.y + 32;
        bool ok = false;
        {
            const std::lock_guard lock(m_mutex);
            syncLayoutFromWindowsLocked();
            ok = splitTabToNewBox(m_layout, srcId, targetTab.id, newX, newY).has_value();
        }
        if (ok) {
            rebuildWindows();
            rebuildWatchers();
            saveAndNotifyLayout();
        }
    } else if (cmd >= kMergeBase && cmd < kMergeBase + static_cast<int>(mergeTargets.size())) {
        const std::string srcId = bw.id;
        const std::string dstId = mergeTargets[static_cast<std::size_t>(cmd - kMergeBase)];
        bool ok = false;
        {
            const std::lock_guard lock(m_mutex);
            syncLayoutFromWindowsLocked();
            ok = mergeTabIntoBox(m_layout, srcId, targetTab.id, dstId);
        }
        if (ok) {
            rebuildWindows();
            rebuildWatchers();
            saveAndNotifyLayout();
        }
    } else if (cmd == kClose && bw.state.box.tabs.size() >= 2) {
        bw.state.box.tabs.erase(bw.state.box.tabs.begin() + tabIndex);
        bw.state.box.activeTab = std::clamp(bw.state.box.activeTab, 0, static_cast<int>(bw.state.box.tabs.size()) - 1);
        bw.subPathStack.clear();
        bw.state.filterQuery.clear();
        bw.resetScroll();
        bw.state.selection = {};
        refreshBoxContent(bw, true);
        rebuildWatchers();
        paintBox(bw);
        saveAndNotifyLayout();
    }
}

bool BoxHost::requestDesktopMenu(BoxWindow& bw, const FileEntry& entry, POINT screenPt)
{
    ::SetFocus(bw.hwnd);
    cancelDesktopMenu();
    if (!::SetTimer(bw.hwnd, kTimerDesktopMenu, kDesktopMenuTimeoutMs + 16, nullptr))
        return false;
    m_desktopMenu = openDesktopMenu(bw.hwnd, screenPt, entry.fullPath, ::GetKeyState(VK_SHIFT) < 0, kMsgDesktopMenu);
    return true;
}

void BoxHost::cancelDesktopMenu()
{
    if (auto menu = std::exchange(m_desktopMenu, {})) {
        ::KillTimer(menu->owner, kTimerDesktopMenu);
        menu->cancel();
    }
}

void BoxHost::checkDesktopMenu(BoxWindow& bw)
{
    using State = DesktopMenu::State;
    if (!m_desktopMenu || m_desktopMenu->owner != bw.hwnd)
        return;
    const auto menu = m_desktopMenu;
    if (::GetTickCount64() - menu->started >= kDesktopMenuTimeoutMs)
        menu->failWhileLoading();
    const auto state = menu->state.load();
    if (state == State::Loading || state == State::Tracking)
        return;
    ::KillTimer(bw.hwnd, kTimerDesktopMenu);
    m_desktopMenu.reset();
    if (bw.state.visibleItems.empty() || bw.state.globalPrivacy || bw.state.box.privacy || !::IsWindowVisible(bw.hwnd))
        return;
    const auto entry = bw.state.visibleItems.front();
    const auto elapsed = state == State::Unavailable ? ::GetTickCount64() - menu->started : menu->loadMs.load();
    if (m_cb.onLog && (elapsed >= 150 || state == State::Unavailable || state == State::InvokeFailed)) {
        std::string detail;
        if (state == State::Unavailable)
            detail = " unavailable";
        if (state == State::InvokeFailed)
            detail = " invoke HRESULT=" + std::to_string(menu->invocation);
        m_cb.onLog("warning", "desktop menu load_ms=" + std::to_string(elapsed) + detail);
    }
    if (state == State::InvokeFailed && m_cb.onNotify) {
        Lang lang;
        {
            const std::lock_guard lock(m_mutex);
            lang = m_look.lang;
        }
        m_cb.onNotify(tr(lang, "系统菜单命令未完成，请检查文件和权限。错误码 ",
            "系統選單命令未完成，請檢查檔案和權限。錯誤碼 ",
            "Windows could not complete the command. Check the file and permissions. Error ")
            + std::to_string(menu->invocation));
    }
    if (state == State::Open) {
        openItem(menu->path);
    } else if (state == State::Rename) {
        beginRename(bw, entry);
    } else if (state == State::Unavailable && ::GetForegroundWindow() == menu->foreground) {
        showItemContextMenu(bw, entry, menu->point);
    } else if (::GetFocus() != bw.hwnd) {
        bw.state.selection = {};
        paintBox(bw);
    }
}

void BoxHost::showItemContextMenu(BoxWindow& bw, const FileEntry& entry, POINT screenPt)
{
    Look look;
    {
        const std::lock_guard lock(m_mutex);
        look = m_look;
    }
    const bool zh = look.lang != Lang::En;
    using enum ItemMenu::Command;
    const auto entries = ItemMenu::entries(look.lang, bw.state, entry);

    const ScopedExit tuckCheck {[this, boxId = bw.id] { scheduleEdgeTuckForId(boxId); }};
    const ScopedFlag guard {m_menuOpen};
    const int cmd = showThemedMenu(bw.hwnd, screenPt, look, entries);

    switch (cmd) {
    case kOpen:
        openItem(entry.fullPath);
        break;
    case kReveal:
        m_cb.onOpenPath(entry.fullPath, PathAction::Reveal);
        break;
    case kCopyFile:
        if (copyFilesToClipboard({entry.fullPath}) && m_cb.onNotify)
            m_cb.onNotify(zh ? "\u5df2\u590d\u5236\u6587\u4ef6" : "File copied");
        break;
    case kCopyPath:
        if (copyTextToClipboard(entry.fullPath) && m_cb.onNotify)
            m_cb.onNotify(zh ? "\u5df2\u590d\u5236\u8def\u5f84" : "Path copied");
        break;
    case kRename:
        beginRename(bw, entry);
        break;
    case kTrash:
        if (shellTrashFiles({entry.fullPath}, bw.hwnd)) {
            refreshBoxContent(bw, true);
            paintBox(bw);
        }
        break;
    case kProperties:
        showFileProperties(entry.fullPath, bw.hwnd);
        break;
    case kSystemMenu:
        if (bw.state.desktopIcon) {
            requestDesktopMenu(bw, entry, screenPt);
            break;
        }
        if (const auto result = showNativeContextMenu(bw.hwnd, screenPt, entry.fullPath); result == DesktopMenu::State::Open)
            openItem(entry.fullPath);
        else if (result == DesktopMenu::State::Rename)
            beginRename(bw, entry);
        refreshBoxContent(bw, true);
        paintBox(bw);
        break;
    default:
        break;
    }
}

} // namespace deskbox
