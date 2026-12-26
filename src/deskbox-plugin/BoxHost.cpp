#include "BoxHost.h"

#include "IdleTrim.h"
#include "PopupMenu.h"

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

enum class DragMode { None, Move, ResizeLeft, ResizeRight, ResizeBottom, ResizeBottomLeft, ResizeBottomRight, ItemPress };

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
    int itemPressIndex = -1;
    RECT dragStartWindowRect {};
    bool trackingMouse = false;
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
        m_look.boxOpacityPct = std::clamp(settings.boxOpacityPct, 40, 100);
        m_dirtyLook = true;
    }
    if (m_hostHwnd)
        ::PostMessageW(m_hostHwnd, kMsgWake, 0, 0);
}

void BoxHost::setSmartItems(const std::string& tabId, std::vector<FileEntry> items, std::wstring notice)
{
    {
        const std::lock_guard lock(m_mutex);
        m_smartCache[tabId] = std::move(items);
        if (notice.empty())
            m_smartNotices.erase(tabId);
        else
            m_smartNotices[tabId] = std::move(notice);
        m_dirtyLook = true;
    }
    if (m_hostHwnd)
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
        m_renderer = std::make_unique<BoxRenderer>();
        m_renderer->init();
        m_iconCache = std::make_unique<IconCache>([this] {
            if (m_hostHwnd && ::IsWindow(m_hostHwnd))
                ::PostMessageW(m_hostHwnd, kMsgIconsReady, 0, 0);
        });

        processSync();

        MSG msg {};
        while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (m_stopRequested.load())
                break;
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }

        // Clean up watchers, drop targets, windows, and renderer on this STA thread.
        m_watchers.clear();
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
    if (msg == kMsgWake) {
        self->processSync();
        return 0;
    }
    if (msg == kMsgIconsReady) {
        for (auto& [id, bw] : self->m_windows)
            self->paintBox(*bw);
        return 0;
    }
    if (msg == kMsgFolderChanged) {
        for (auto& [id, bw] : self->m_windows) {
            if (const Tab* t = bw->state.box.currentTab(); t && t->kind == BoxKind::Folder) {
                self->refreshBoxContent(*bw, true);
                self->paintBox(*bw);
            }
        }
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
    if (self->m_taskbarMsg != 0 && msg == self->m_taskbarMsg) {
        // Explorer restarted: re-attach every desktop box to the new desktop host!
        self->applyZOrderAll(false);
        return 0;
    }
    if (msg == WM_DISPLAYCHANGE) {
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
    bool needRefresh = false;
    {
        const std::lock_guard lock(m_mutex);
        needLayout = m_dirtyLayout;
        needLook = m_dirtyLook;
        needRefresh = m_dirtyRefresh;
        m_dirtyLayout = m_dirtyLook = m_dirtyRefresh = false;
    }

    if (needLayout) {
        rebuildWindows();
        rebuildWatchers();
    } else if (needLook || needRefresh) {
        for (auto& [id, bw] : m_windows) {
            refreshBoxContent(*bw, needRefresh);
            paintBox(*bw);
        }
    }
}

void BoxHost::rebuildWindows()
{
    LayoutState layout;
    {
        const std::lock_guard lock(m_mutex);
        layout = m_layout;
    }

    std::set<std::string> keep;
    for (const Box& b : layout.boxes)
        keep.insert(b.id);

    // Destroy windows for removed boxes.
    for (auto it = m_windows.begin(); it != m_windows.end();) {
        if (!keep.contains(it->first)) {
            if (it->second->hwnd) {
                if (it->second->dropTarget) {
                    ::RevokeDragDrop(it->second->hwnd);
                    it->second->dropTarget->Release();
                    it->second->dropTarget = nullptr;
                }
                ::DestroyWindow(it->second->hwnd);
            }
            it = m_windows.erase(it);
        } else {
            ++it;
        }
    }

    const RectI workLogical = primaryWorkAreaLogical();
    const auto monitors = enumerateMonitors();
    UINT primaryDpi = 96;
    for (const MonitorInfo& m : monitors) {
        if (m.primary) {
            primaryDpi = m.dpi;
            break;
        }
    }

    for (const Box& b : layout.boxes) {
        auto it = m_windows.find(b.id);
        const bool isNew = (it == m_windows.end());
        if (isNew) {
            auto bw = std::make_unique<BoxWindow>();
            bw->id = b.id;
            bw->state.box = b;
            const double scale = static_cast<double>(primaryDpi) / 96.0;
            const RectI clamped = clampBoxRect(RectI {b.x, b.y, b.x + b.width, b.y + b.height}, workLogical, b.collapsed);
            const int pxX = static_cast<int>(std::lround(clamped.left * scale));
            const int pxY = static_cast<int>(std::lround(clamped.top * scale));
            const int pxW = static_cast<int>(std::lround(clamped.width() * scale));
            const int pxH = static_cast<int>(std::lround(clamped.height() * scale));

            bw->hwnd = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW, kBoxClass, L"WinShunDeskBox",
                WS_POPUP, pxX, pxY, pxW, pxH, nullptr, nullptr, ::GetModuleHandleW(nullptr), this);
            if (!bw->hwnd)
                continue;
            ::SetPropW(bw->hwnd, L"DeskBoxPtr", bw.get());

            // Register OLE IDropTarget for dragging files into Folder tabs.
            BoxWindow* rawBw = bw.get();
            bw->dropTarget = new BoxDropTarget(BoxDropTarget::Callbacks {
                .canAccept = [this, rawBw]() {
                    const Tab* t = rawBw->state.box.currentTab();
                    return t && t->kind == BoxKind::Folder && !rawBw->state.box.collapsed;
                },
                .onDragFeedback = [this, rawBw](bool active, bool copyMode) {
                    rawBw->state.dropActive = active;
                    rawBw->state.dropCopyMode = copyMode;
                    paintBox(*rawBw);
                },
                .onDropFiles = [this, rawBw](const std::vector<std::wstring>& files, bool copyMode) {
                    const Tab* t = rawBw->state.box.currentTab();
                    if (!t || t->kind != BoxKind::Folder)
                        return;
                    const std::wstring target = resolveTabFolder(*rawBw, *t);
                    if (target.empty())
                        return;
                    if (shellTransferFiles(files, target, copyMode, rawBw->hwnd)) {
                        refreshBoxContent(*rawBw, true);
                        paintBox(*rawBw);
                    }
                },
            });
            ::RegisterDragDrop(bw->hwnd, bw->dropTarget);
            it = m_windows.emplace(b.id, std::move(bw)).first;
        } else {
            it->second->state.box = b;
            const UINT dpi = dpiForWindow(it->second->hwnd);
            const double scale = static_cast<double>(dpi) / 96.0;
            const RectI clamped = clampBoxRect(RectI {b.x, b.y, b.x + b.width, b.y + b.height}, workLogical, b.collapsed);
            const int pxX = static_cast<int>(std::lround(clamped.left * scale));
            const int pxY = static_cast<int>(std::lround(clamped.top * scale));
            const int pxW = static_cast<int>(std::lround(clamped.width() * scale));
            const int pxH = static_cast<int>(std::lround(clamped.height() * scale));
            ::SetWindowPos(it->second->hwnd, nullptr, pxX, pxY, pxW, pxH, SWP_NOZORDER | SWP_NOACTIVATE);
        }

        BoxWindow& bw = *it->second;
        refreshBoxContent(bw, true);
        if (layout.hidden && !m_peekActive.load()) {
            ::ShowWindow(bw.hwnd, SW_HIDE);
        } else {
            paintBox(bw);
            ::ShowWindow(bw.hwnd, SW_SHOWNA);
            if (m_peekActive.load())
                setPeekLayer(bw.hwnd, true, false);
            else
                attachToDesktopLayer(bw.hwnd);
        }
    }
}

void BoxHost::rebuildWatchers()
{
    std::set<std::wstring> wanted;
    for (const auto& [id, bw] : m_windows) {
        if (const Tab* t = bw->state.box.currentTab(); t && t->kind == BoxKind::Folder) {
            const std::wstring folder = resolveTabFolder(*bw, *t);
            if (!folder.empty())
                wanted.insert(folder);
            if (bw->subPathStack.empty() && isDesktopToken(t->folderPath)) {
                if (const std::wstring pub = publicDesktopFolder(); !pub.empty())
                    wanted.insert(pub);
            }
        }
    }
    for (auto it = m_watchers.begin(); it != m_watchers.end();) {
        if (!wanted.contains(it->first))
            it = m_watchers.erase(it);
        else
            ++it;
    }
    for (const std::wstring& folder : wanted) {
        if (!m_watchers.contains(folder)) {
            m_watchers.emplace(folder, std::make_unique<FolderWatcher>(folder, [this] {
                if (m_hostHwnd && ::IsWindow(m_hostHwnd))
                    ::PostMessageW(m_hostHwnd, kMsgFolderChanged, 0, 0);
            }));
        }
    }
}

std::wstring BoxHost::resolveTabFolder(const BoxWindow& bw, const Tab& tab) const
{
    const std::string resolved = resolveKnownPath(tab.folderPath);
    if (resolved.empty())
        return {};
    std::filesystem::path p = winshun::fsPath(resolved);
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

void BoxHost::refreshBoxContent(BoxWindow& bw, bool reloadDisk)
{
    Look look;
    HostSettings settings;
    bool globalPrivacy = false;
    {
        const std::lock_guard lock(m_mutex);
        look = m_look;
        settings = m_settings;
        globalPrivacy = m_layout.privacyMode;
    }
    bw.state.globalPrivacy = globalPrivacy;
    bw.state.peekActive = m_peekActive.load();
    bw.state.showExtensions = settings.showExtensions;
    bw.state.defaultListView = settings.defaultListView;
    bw.state.nowSec = static_cast<std::int64_t>(std::time(nullptr));
    bw.state.currentSubfolder = bw.subPathStack.empty() ? std::wstring() : bw.subPathStack.back();
    bw.state.statusNotice.clear();

    const Tab* tab = bw.state.box.currentTab();
    if (!tab) {
        bw.rawItems.clear();
        bw.state.visibleItems.clear();
        return;
    }

    if (tab->kind == BoxKind::Folder) {
        if (reloadDisk) {
            const std::wstring dir = resolveTabFolder(bw, *tab);
            bool exists = false;
            bw.rawItems = enumerateFolder(dir, &exists);
            // Merge C:\Users\Public\Desktop when viewing Desktop root so all installed
            // app shortcuts (Steam, WeChat, etc.) appear alongside user desktop items.
            if (bw.subPathStack.empty() && isDesktopToken(tab->folderPath)) {
                if (const std::wstring pub = publicDesktopFolder(); !pub.empty()) {
                    std::set<std::wstring> seen;
                    for (const FileEntry& e : bw.rawItems)
                        seen.insert(lowerNameKey(e.name));
                    bool pubExists = false;
                    for (FileEntry& pe : enumerateFolder(pub, &pubExists)) {
                        if (seen.insert(lowerNameKey(pe.name)).second)
                            bw.rawItems.push_back(std::move(pe));
                    }
                    exists = exists || pubExists;
                }
            }
            if (!exists) {
                bw.state.statusNotice = trW(look.lang,
                    L"\u6587\u4ef6\u5939\u4e0d\u5b58\u5728\u6216\u65e0\u6cd5\u8bbf\u95ee",
                    L"Folder is missing or unavailable");
            }
        }
        std::vector<FileEntry> scoped;
        if (tab->filterMode.empty() || !bw.subPathStack.empty()) {
            scoped = bw.rawItems;
        } else {
            scoped.reserve(bw.rawItems.size());
            for (const FileEntry& e : bw.rawItems) {
                if (matchesCategoryFilter(tab->filterMode, e.isFolder, e.ext))
                    scoped.push_back(e);
            }
        }
        bw.state.visibleItems = filterAndSort(scoped, bw.state.filterQuery, tab->sortBy, tab->sortDesc);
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
        bw.state.visibleItems.clear();
        std::wstring cached;
        {
            const std::lock_guard lock(m_mutex);
            if (auto it = m_noteCache.find(tab->id); it != m_noteCache.end())
                cached = it->second;
        }
        bw.state.noteText = !cached.empty() ? cached : loadNoteText(*tab);
    }

    if (bw.state.selectedIndex >= static_cast<int>(bw.state.visibleItems.size()))
        bw.state.selectedIndex = -1;
}

void BoxHost::paintBox(BoxWindow& bw)
{
    if (!bw.hwnd || !::IsWindow(bw.hwnd) || !m_renderer)
        return;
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
    bw.state.iconProvider = [this](const FileEntry& entry, int pixelSize) {
        return m_iconCache ? m_iconCache->getOrRequest(entry.fullPath, entry.isFolder, pixelSize) : nullptr;
    };

    const UINT dpi = dpiForWindow(bw.hwnd);
    if (!m_renderer->render(bw.surface, look, dpi, bw.state, bw.hits))
        return;

    POINT ptSrc {0, 0};
    POINT ptDst {rc.left, rc.top};
    SIZE sz {w, h};
    BLENDFUNCTION bf {};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = 255;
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

    bool activated = false;
    for (auto& [id, bw] : m_windows) {
        if (!bw->hwnd || !::IsWindow(bw->hwnd))
            continue;
        if (hidden && !peek) {
            ::ShowWindow(bw->hwnd, SW_HIDE);
            continue;
        }
        ::ShowWindow(bw->hwnd, SW_SHOWNA);
        const bool shouldActivate = peek && activateFirst && !activated && (focusBoxId.empty() || focusBoxId == id);
        setPeekLayer(bw->hwnd, peek, shouldActivate);
        if (shouldActivate)
            activated = true;
        paintBox(*bw);
    }
}

void BoxHost::saveAndNotifyLayout()
{
    LayoutState snapshot;
    {
        const std::lock_guard lock(m_mutex);
        for (Box& b : m_layout.boxes) {
            if (auto it = m_windows.find(b.id); it != m_windows.end())
                b = it->second->state.box;
        }
        snapshot = m_layout;
    }
    if (m_cb.onLayoutChanged)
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
    wsplugin::Working working;
    switch (msg) {
    case WM_WINDOWPOSCHANGING: {
        // When not in Peek mode, keep window anchored at bottom Z-order so it never covers active apps.
        if (!m_peekActive.load()) {
            auto* wpInfo = reinterpret_cast<WINDOWPOS*>(lp);
            wpInfo->hwndInsertAfter = HWND_BOTTOM;
        }
        return 0;
    }
    case WM_DPICHANGED: {
        const auto* suggested = reinterpret_cast<const RECT*>(lp);
        if (suggested) {
            ::SetWindowPos(bw.hwnd, nullptr, suggested->left, suggested->top,
                suggested->right - suggested->left, suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        paintBox(bw);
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
            case HitKind::PrivacyButton:
            case HitKind::ViewButton:
            case HitKind::CollapseButton:
            case HitKind::MenuButton:
            case HitKind::FilterClear:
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
    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        if (!bw.trackingMouse) {
            TRACKMOUSEEVENT tme {sizeof(tme), TME_LEAVE, bw.hwnd, 0};
            ::TrackMouseEvent(&tme);
            bw.trackingMouse = true;
        }

        if (bw.dragMode == DragMode::ItemPress && bw.itemPressIndex >= 0
            && bw.itemPressIndex < static_cast<int>(bw.state.visibleItems.size())) {
            if (std::abs(x - bw.itemPressClient.x) >= 6 || std::abs(y - bw.itemPressClient.y) >= 6) {
                const std::wstring dragPath = bw.state.visibleItems[static_cast<std::size_t>(bw.itemPressIndex)].fullPath;
                bw.dragMode = DragMode::None;
                bw.itemPressIndex = -1;
                ::ReleaseCapture();
                startShellFileDrag({dragPath});
                refreshBoxContent(bw, true);
                paintBox(bw);
                return 0;
            }
        } else if (bw.dragMode != DragMode::None && bw.dragMode != DragMode::ItemPress) {
            POINT cur {};
            ::GetCursorPos(&cur);
            const int dx = cur.x - bw.dragStartScreen.x;
            const int dy = cur.y - bw.dragStartScreen.y;
            RECT r = bw.dragStartWindowRect;
            UINT dpi = dpiForWindow(bw.hwnd);
            const RectI work = workAreaLogicalForRect(r, &dpi);
            const double scale = static_cast<double>(dpi) / 96.0;
            const int minW = static_cast<int>(std::lround(kMinBoxWidth * scale));
            const int minH = static_cast<int>(std::lround(kMinBoxHeight * scale));
            int resizeMask = 0;
            switch (bw.dragMode) {
            case DragMode::Move:
                ::OffsetRect(&r, dx, dy);
                break;
            case DragMode::ResizeRight:
                r.right = std::max(r.left + minW, r.right + dx);
                resizeMask = 2;
                break;
            case DragMode::ResizeLeft:
                r.left = std::min(r.right - minW, r.left + dx);
                resizeMask = 1;
                break;
            case DragMode::ResizeBottom:
                r.bottom = std::max(r.top + minH, r.bottom + dy);
                resizeMask = 4;
                break;
            case DragMode::ResizeBottomRight:
                r.right = std::max(r.left + minW, r.right + dx);
                r.bottom = std::max(r.top + minH, r.bottom + dy);
                resizeMask = 2 | 4;
                break;
            case DragMode::ResizeBottomLeft:
                r.left = std::min(r.right - minW, r.left + dx);
                r.bottom = std::max(r.top + minH, r.bottom + dy);
                resizeMask = 1 | 4;
                break;
            default:
                break;
            }

            // Live magnetic snapping during drag/resize (hold Alt to temporarily free-drag).
            bool snapEnabled = true;
            {
                const std::lock_guard lock(m_mutex);
                snapEnabled = m_settings.snapToGrid;
            }
            const bool altHeld = (::GetKeyState(VK_MENU) & 0x8000) != 0;
            bool didSnap = false;
            if (snapEnabled && !altHeld) {
                UINT curDpi = dpi;
                const RectI curWork = workAreaLogicalForRect(r, &curDpi);
                const double curScale = static_cast<double>(curDpi) / 96.0;
                RectI logical {
                    static_cast<int>(std::lround(r.left / curScale)),
                    static_cast<int>(std::lround(r.top / curScale)),
                    static_cast<int>(std::lround(r.right / curScale)),
                    static_cast<int>(std::lround(r.bottom / curScale)),
                };
                std::vector<RectI> siblings;
                for (const auto& [otherId, otherBw] : m_windows) {
                    if (otherId == bw.id || !otherBw->hwnd || !::IsWindowVisible(otherBw->hwnd))
                        continue;
                    RECT orc {};
                    if (::GetWindowRect(otherBw->hwnd, &orc)) {
                        siblings.push_back(RectI {
                            static_cast<int>(std::lround(orc.left / curScale)),
                            static_cast<int>(std::lround(orc.top / curScale)),
                            static_cast<int>(std::lround(orc.right / curScale)),
                            static_cast<int>(std::lround(orc.bottom / curScale)),
                        });
                    }
                }
                const RectI snapped = bw.dragMode == DragMode::Move
                    ? snapBoxRect(logical, curWork, siblings, false, kSnapGrid, kSnapEdge, &didSnap)
                    : snapResizeRect(logical, resizeMask, curWork, siblings, false, kSnapGrid, kSnapEdge, &didSnap);
                r.left = static_cast<LONG>(std::lround(snapped.left * curScale));
                r.top = static_cast<LONG>(std::lround(snapped.top * curScale));
                r.right = static_cast<LONG>(std::lround(snapped.right * curScale));
                r.bottom = static_cast<LONG>(std::lround(snapped.bottom * curScale));
            }
            bw.state.snapActive = didSnap;
            ::SetWindowPos(bw.hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
            paintBox(bw);
            return 0;
        }

        const HitZone z = BoxRenderer::hitTest(bw.hits, x, y);
        const int newHoverItem = (z.kind == HitKind::Item) ? z.index : -1;
        const int newHoverTab = (z.kind == HitKind::Tab) ? z.index : -1;
        const HitKind newHoverBtn = (z.kind == HitKind::BackButton || z.kind == HitKind::PrivacyButton
                                        || z.kind == HitKind::ViewButton || z.kind == HitKind::CollapseButton
                                        || z.kind == HitKind::MenuButton)
            ? z.kind
            : HitKind::None;
        if (newHoverItem != bw.state.hoverIndex || newHoverTab != bw.state.hoverTab || newHoverBtn != bw.state.hoverButton) {
            bw.state.hoverIndex = newHoverItem;
            bw.state.hoverTab = newHoverTab;
            bw.state.hoverButton = newHoverBtn;
            paintBox(bw);
        }
        return 0;
    }
    case WM_MOUSELEAVE: {
        bw.trackingMouse = false;
        if (bw.state.hoverIndex != -1 || bw.state.hoverTab != -1 || bw.state.hoverButton != HitKind::None) {
            bw.state.hoverIndex = -1;
            bw.state.hoverTab = -1;
            bw.state.hoverButton = HitKind::None;
            paintBox(bw);
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        ::SetFocus(bw.hwnd);
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        const HitZone z = BoxRenderer::hitTest(bw.hits, x, y);
        switch (z.kind) {
        case HitKind::Tab:
            if (z.index >= 0 && z.index < static_cast<int>(bw.state.box.tabs.size()) && z.index != bw.state.box.activeTab) {
                bw.state.box.activeTab = z.index;
                bw.subPathStack.clear();
                bw.state.filterQuery.clear();
                bw.state.scrollY = 0;
                bw.state.selectedIndex = -1;
                refreshBoxContent(bw, true);
                rebuildWatchers();
                paintBox(bw);
                saveAndNotifyLayout();
            }
            return 0;
        case HitKind::BackButton:
            if (!bw.subPathStack.empty()) {
                bw.subPathStack.pop_back();
                bw.state.scrollY = 0;
                bw.state.filterQuery.clear();
                refreshBoxContent(bw, true);
                rebuildWatchers();
                paintBox(bw);
            }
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
                bw.state.scrollY = 0;
                paintBox(bw);
                saveAndNotifyLayout();
            }
            return 0;
        case HitKind::CollapseButton: {
            bw.state.box.collapsed = !bw.state.box.collapsed;
            const UINT dpi = dpiForWindow(bw.hwnd);
            const double scale = static_cast<double>(dpi) / 96.0;
            const int h = static_cast<int>(std::lround((bw.state.box.collapsed ? kCollapsedHeight : bw.state.box.height) * scale));
            RECT rc {};
            ::GetWindowRect(bw.hwnd, &rc);
            ::SetWindowPos(bw.hwnd, nullptr, rc.left, rc.top, rc.right - rc.left, h, SWP_NOZORDER | SWP_NOACTIVATE);
            paintBox(bw);
            saveAndNotifyLayout();
            return 0;
        }
        case HitKind::MenuButton: {
            POINT pt {x, y};
            ::ClientToScreen(bw.hwnd, &pt);
            showBoxHeaderMenu(bw, pt);
            return 0;
        }
        case HitKind::FilterClear:
            bw.state.filterQuery.clear();
            refreshBoxContent(bw, false);
            paintBox(bw);
            return 0;
        case HitKind::Item:
            bw.state.selectedIndex = z.index;
            bw.dragMode = DragMode::ItemPress;
            bw.itemPressClient = POINT {x, y};
            bw.itemPressIndex = z.index;
            ::SetCapture(bw.hwnd);
            paintBox(bw);
            return 0;
        case HitKind::HeaderDrag:
            if (!bw.state.box.locked) {
                bw.dragMode = DragMode::Move;
                ::GetCursorPos(&bw.dragStartScreen);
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
                ::GetCursorPos(&bw.dragStartScreen);
                ::GetWindowRect(bw.hwnd, &bw.dragStartWindowRect);
                ::SetCapture(bw.hwnd);
            }
            return 0;
        default:
            return 0;
        }
    }
    case WM_LBUTTONUP: {
        if (bw.dragMode != DragMode::None) {
            const DragMode finished = bw.dragMode;
            bw.dragMode = DragMode::None;
            bw.itemPressIndex = -1;
            bw.state.snapActive = false;
            ::ReleaseCapture();

            if (finished != DragMode::ItemPress) {
                RECT rc {};
                ::GetWindowRect(bw.hwnd, &rc);
                UINT dpi = dpiForWindow(bw.hwnd);
                const RectI work = workAreaLogicalForRect(rc, &dpi);
                const double scale = static_cast<double>(dpi) / 96.0;
                RectI logical {
                    static_cast<int>(std::lround(rc.left / scale)),
                    static_cast<int>(std::lround(rc.top / scale)),
                    static_cast<int>(std::lround(rc.right / scale)),
                    static_cast<int>(std::lround(rc.bottom / scale)),
                };
                bool snap = true;
                std::vector<RectI> siblings;
                {
                    const std::lock_guard lock(m_mutex);
                    snap = m_settings.snapToGrid;
                }
                for (const auto& [otherId, otherBw] : m_windows) {
                    if (otherId == bw.id || !otherBw->hwnd || !::IsWindowVisible(otherBw->hwnd))
                        continue;
                    RECT orc {};
                    if (::GetWindowRect(otherBw->hwnd, &orc)) {
                        siblings.push_back(RectI {
                            static_cast<int>(std::lround(orc.left / scale)),
                            static_cast<int>(std::lround(orc.top / scale)),
                            static_cast<int>(std::lround(orc.right / scale)),
                            static_cast<int>(std::lround(orc.bottom / scale)),
                        });
                    }
                }
                const bool altHeld = (::GetKeyState(VK_MENU) & 0x8000) != 0;
                const RectI snapped = (finished == DragMode::Move && snap && !altHeld)
                    ? snapBoxRect(logical, work, siblings, true, kSnapGrid, kSnapEdge)
                    : clampBoxRect(logical, work, bw.state.box.collapsed);

                bw.state.box.x = snapped.left;
                bw.state.box.y = snapped.top;
                bw.state.box.width = snapped.width();
                if (!bw.state.box.collapsed)
                    bw.state.box.height = snapped.height();

                ::SetWindowPos(bw.hwnd, nullptr,
                    static_cast<int>(std::lround(snapped.left * scale)),
                    static_cast<int>(std::lround(snapped.top * scale)),
                    static_cast<int>(std::lround(snapped.width() * scale)),
                    static_cast<int>(std::lround(snapped.height() * scale)),
                    SWP_NOZORDER | SWP_NOACTIVATE);
                paintBox(bw);
                saveAndNotifyLayout();
            }
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        const HitZone z = BoxRenderer::hitTest(bw.hits, x, y);
        if (z.kind == HitKind::HeaderDrag) {
            // Double-click title bar toggles roll-up collapse!
            bw.state.box.collapsed = !bw.state.box.collapsed;
            const UINT dpi = dpiForWindow(bw.hwnd);
            const double scale = static_cast<double>(dpi) / 96.0;
            const int h = static_cast<int>(std::lround((bw.state.box.collapsed ? kCollapsedHeight : bw.state.box.height) * scale));
            RECT rc {};
            ::GetWindowRect(bw.hwnd, &rc);
            ::SetWindowPos(bw.hwnd, nullptr, rc.left, rc.top, rc.right - rc.left, h, SWP_NOZORDER | SWP_NOACTIVATE);
            paintBox(bw);
            saveAndNotifyLayout();
            return 0;
        }
        if (z.kind == HitKind::NoteBody) {
            if (const Tab* t = bw.state.box.currentTab(); t && m_cb.onEditNote)
                m_cb.onEditNote(bw.id, t->id);
            return 0;
        }
        if (z.kind == HitKind::Item && z.index >= 0 && z.index < static_cast<int>(bw.state.visibleItems.size())) {
            const FileEntry entry = bw.state.visibleItems[static_cast<std::size_t>(z.index)];
            const Tab* tab = bw.state.box.currentTab();
            if (entry.isFolder && tab && tab->kind == BoxKind::Folder) {
                bw.subPathStack.push_back(entry.name);
                bw.state.filterQuery.clear();
                bw.state.scrollY = 0;
                bw.state.selectedIndex = -1;
                refreshBoxContent(bw, true);
                rebuildWatchers();
                paintBox(bw);
            } else {
                shellOpenPath(entry.fullPath);
                if (m_peekActive.load())
                    setPeek(false);
            }
            return 0;
        }
        return 0;
    }
    case WM_RBUTTONUP: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        POINT screen {x, y};
        ::ClientToScreen(bw.hwnd, &screen);
        const HitZone z = BoxRenderer::hitTest(bw.hits, x, y);
        if (z.kind == HitKind::Item && z.index >= 0 && z.index < static_cast<int>(bw.state.visibleItems.size())) {
            bw.state.selectedIndex = z.index;
            paintBox(bw);
            showItemContextMenu(bw, bw.state.visibleItems[static_cast<std::size_t>(z.index)], screen);
        } else {
            showBoxHeaderMenu(bw, screen);
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        const UINT dpi = dpiForWindow(bw.hwnd);
        const int step = static_cast<int>(std::lround(44.0 * dpi / 96.0));
        const int next = std::clamp(bw.state.scrollY - (delta / WHEEL_DELTA) * step, 0, bw.state.maxScrollY);
        if (next != bw.state.scrollY) {
            bw.state.scrollY = next;
            paintBox(bw);
        }
        return 0;
    }
    case WM_CHAR: {
        const wchar_t ch = static_cast<wchar_t>(wp);
        if (ch >= 0x20 && ch != 0x7F) {
            const Tab* t = bw.state.box.currentTab();
            if (t && t->kind != BoxKind::Note) {
                bw.state.filterQuery.push_back(ch);
                bw.state.scrollY = 0;
                refreshBoxContent(bw, false);
                bw.state.selectedIndex = bw.state.visibleItems.empty() ? -1 : 0;
                paintBox(bw);
            }
        }
        return 0;
    }
    case WM_KEYDOWN: {
        if (wp == VK_ESCAPE) {
            if (!bw.state.filterQuery.empty()) {
                bw.state.filterQuery.clear();
                refreshBoxContent(bw, false);
                paintBox(bw);
            } else if (m_peekActive.load()) {
                setPeek(false);
            }
            return 0;
        }
        if (wp == VK_BACK) {
            if (!bw.state.filterQuery.empty()) {
                bw.state.filterQuery.pop_back();
                refreshBoxContent(bw, false);
                paintBox(bw);
            } else if (!bw.subPathStack.empty()) {
                bw.subPathStack.pop_back();
                bw.state.scrollY = 0;
                refreshBoxContent(bw, true);
                rebuildWatchers();
                paintBox(bw);
            }
            return 0;
        }
        if (wp == VK_RETURN && bw.state.selectedIndex >= 0 && bw.state.selectedIndex < static_cast<int>(bw.state.visibleItems.size())) {
            const FileEntry entry = bw.state.visibleItems[static_cast<std::size_t>(bw.state.selectedIndex)];
            const Tab* tab = bw.state.box.currentTab();
            if (entry.isFolder && tab && tab->kind == BoxKind::Folder) {
                bw.subPathStack.push_back(entry.name);
                bw.state.filterQuery.clear();
                bw.state.scrollY = 0;
                bw.state.selectedIndex = -1;
                refreshBoxContent(bw, true);
                rebuildWatchers();
                paintBox(bw);
            } else {
                shellOpenPath(entry.fullPath);
                if (m_peekActive.load())
                    setPeek(false);
            }
            return 0;
        }
        if ((wp == VK_DOWN || wp == VK_UP) && !bw.state.visibleItems.empty()) {
            const int count = static_cast<int>(bw.state.visibleItems.size());
            if (bw.state.selectedIndex < 0)
                bw.state.selectedIndex = 0;
            else
                bw.state.selectedIndex = std::clamp(bw.state.selectedIndex + (wp == VK_DOWN ? 1 : -1), 0, count - 1);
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

void BoxHost::showBoxHeaderMenu(BoxWindow& bw, POINT screenPt)
{
    Look look;
    {
        const std::lock_guard lock(m_mutex);
        look = m_look;
    }
    // Reflect live Windows state in case the user toggled "Show desktop icons" directly.
    const bool iconsHidden = !desktopIconsVisible();
    const bool zh = look.lang != Lang::En;
    Tab* tab = bw.state.box.currentTab();
    const bool canUndo = m_cb.hasUndoHistory && m_cb.hasUndoHistory();

    enum Cmd {
        kAutoCategorize = 1,
        kOrganizeDesktop,
        kUndoOrganize,
        kToggleDesktopIcons,
        kAddBox,
        kOpenFolder,
        kEditNote,
        kRefresh,
        kViewGrid,
        kViewList,
        kSortName,
        kSortMod,
        kSortSize,
        kSortType,
        kToggleCollapse,
        kTogglePrivacy,
        kToggleLock,
        kManage,
    };

    std::vector<MenuEntry> entries;
    // Desktop organization actions right at the top where users expect them!
    entries.push_back(MenuEntry {.id = kAutoCategorize,
        .text = zh ? L"\u4e00\u952e\u6309\u7c7b\u578b\u5206\u76d2\u6574\u7406\u684c\u9762" : L"Auto-Categorize Desktop into Boxes"});
    entries.push_back(MenuEntry {.id = kOrganizeDesktop,
        .text = zh ? L"\u6574\u7406\u684c\u9762\u6587\u4ef6\uff08\u9884\u89c8\u79fb\u52a8\uff09\u2026" : L"Organize Desktop Files (Preview)\u2026"});
    if (canUndo) {
        entries.push_back(MenuEntry {.id = kUndoOrganize,
            .text = zh ? L"\u64a4\u9500\u4e0a\u6b21\u6574\u7406" : L"Undo Last Organize"});
    }
    entries.push_back(MenuEntry {.id = kToggleDesktopIcons,
        .text = zh ? L"\u9690\u85cf\u7cfb\u7edf\u539f\u751f\u684c\u9762\u56fe\u6807" : L"Hide Native Desktop Icons",
        .checked = iconsHidden});
    entries.push_back(MenuEntry::sep());

    if (tab && tab->kind == BoxKind::Folder) {
        entries.push_back(MenuEntry {.id = kOpenFolder, .text = zh ? L"\u5728\u8d44\u6e90\u7ba1\u7406\u5668\u4e2d\u6253\u5f00" : L"Open in File Explorer"});
        entries.push_back(MenuEntry {.id = kRefresh, .text = zh ? L"\u5237\u65b0" : L"Refresh"});
        entries.push_back(MenuEntry::sep());
    } else if (tab && tab->kind == BoxKind::Smart) {
        entries.push_back(MenuEntry {.id = kRefresh, .text = zh ? L"\u7acb\u5373\u5237\u65b0\u667a\u80fd\u76d2\u5b50" : L"Refresh Smart Box"});
        entries.push_back(MenuEntry::sep());
    } else if (tab && tab->kind == BoxKind::Note) {
        entries.push_back(MenuEntry {.id = kEditNote, .text = zh ? L"\u7f16\u8f91\u968f\u624b\u8bb0\u2026" : L"Edit Quick Note\u2026"});
        entries.push_back(MenuEntry::sep());
    }

    if (tab && tab->kind != BoxKind::Note) {
        const bool listNow = tab->viewMode == ViewMode::List || (tab->viewMode == ViewMode::Inherit && bw.state.defaultListView);
        entries.push_back(MenuEntry {.id = kViewGrid, .text = zh ? L"\u56fe\u6807\u7f51\u683c\u89c6\u56fe" : L"Icon Grid View", .checked = !listNow});
        entries.push_back(MenuEntry {.id = kViewList, .text = zh ? L"\u7d27\u51d1\u5217\u8868\u89c6\u56fe" : L"Compact List View", .checked = listNow});
        entries.push_back(MenuEntry::sep());
        entries.push_back(MenuEntry {.id = kSortName, .text = zh ? L"\u6309\u540d\u79f0\u6392\u5e8f" : L"Sort by Name", .checked = tab->sortBy == SortBy::Name});
        entries.push_back(MenuEntry {.id = kSortMod, .text = zh ? L"\u6309\u4fee\u6539\u65f6\u95f4\u6392\u5e8f" : L"Sort by Modified", .checked = tab->sortBy == SortBy::Modified});
        entries.push_back(MenuEntry {.id = kSortSize, .text = zh ? L"\u6309\u5927\u5c0f\u6392\u5e8f" : L"Sort by Size", .checked = tab->sortBy == SortBy::Size});
        entries.push_back(MenuEntry {.id = kSortType, .text = zh ? L"\u6309\u7c7b\u578b\u6392\u5e8f" : L"Sort by Type", .checked = tab->sortBy == SortBy::Type});
        entries.push_back(MenuEntry::sep());
    }

    entries.push_back(MenuEntry {.id = kToggleCollapse, .text = zh ? L"\u5377\u8d77\u4e3a\u6807\u9898\u6761" : L"Roll Up to Header", .checked = bw.state.box.collapsed});
    entries.push_back(MenuEntry {.id = kTogglePrivacy, .text = zh ? L"\u9690\u79c1\u906e\u853d\u6b64\u76d2\u5b50" : L"Privacy Shield This Box", .checked = bw.state.box.privacy});
    entries.push_back(MenuEntry {.id = kToggleLock, .text = zh ? L"\u9501\u5b9a\u4f4d\u7f6e\u4e0e\u5927\u5c0f" : L"Lock Position & Size", .checked = bw.state.box.locked});
    entries.push_back(MenuEntry::sep());
    entries.push_back(MenuEntry {.id = kAddBox, .text = zh ? L"\u65b0\u5efa\u684c\u9762\u76d2\u5b50\u2026" : L"New Desktop Box\u2026"});
    entries.push_back(MenuEntry {.id = kManage, .text = zh ? L"\u7ba1\u7406\u684c\u9762\u76d2\u5b50\u4e0e\u89c4\u5219\u2026" : L"Manage Boxes & Rules\u2026"});

    const int cmd = showThemedMenu(bw.hwnd, screenPt, look, entries);

    switch (cmd) {
    case kAutoCategorize:
        if (m_cb.onAutoCategorizeDesktop)
            m_cb.onAutoCategorizeDesktop();
        break;
    case kOrganizeDesktop:
        if (m_cb.onOrganizeDesktop)
            m_cb.onOrganizeDesktop();
        break;
    case kUndoOrganize:
        if (m_cb.onUndoOrganize)
            m_cb.onUndoOrganize();
        break;
    case kToggleDesktopIcons:
        if (m_cb.onToggleDesktopIcons)
            m_cb.onToggleDesktopIcons(!iconsHidden);
        break;
    case kAddBox:
        if (m_cb.onAddNewBox)
            m_cb.onAddNewBox();
        break;
    case kOpenFolder:
        if (tab)
            shellOpenPath(resolveTabFolder(bw, *tab));
        break;
    case kEditNote:
        if (tab && m_cb.onEditNote)
            m_cb.onEditNote(bw.id, tab->id);
        break;
    case kRefresh:
        if (tab && tab->kind == BoxKind::Smart) {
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
            bw.state.scrollY = 0;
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
            if (tab->sortBy == next)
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
    case kToggleCollapse: {
        bw.state.box.collapsed = !bw.state.box.collapsed;
        const UINT dpi = dpiForWindow(bw.hwnd);
        const double scale = static_cast<double>(dpi) / 96.0;
        const int h = static_cast<int>(std::lround((bw.state.box.collapsed ? kCollapsedHeight : bw.state.box.height) * scale));
        RECT rc {};
        ::GetWindowRect(bw.hwnd, &rc);
        ::SetWindowPos(bw.hwnd, nullptr, rc.left, rc.top, rc.right - rc.left, h, SWP_NOZORDER | SWP_NOACTIVATE);
        paintBox(bw);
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
    case kManage:
        if (m_cb.onOpenManager)
            m_cb.onOpenManager(bw.id);
        break;
    default:
        break;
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
    enum Cmd { kOpen = 1, kReveal, kCopyPath, kTrash, kSystemMenu };

    const std::vector<MenuEntry> entries = {
        {.id = kOpen, .text = zh ? L"\u6253\u5f00" : L"Open"},
        {.id = kReveal, .text = zh ? L"\u6253\u5f00\u6240\u5728\u6587\u4ef6\u5939" : L"Show in Folder"},
        {.id = kCopyPath, .text = zh ? L"\u590d\u5236\u5b8c\u6574\u8def\u5f84" : L"Copy Full Path"},
        MenuEntry::sep(),
        {.id = kTrash, .text = zh ? L"\u5220\u9664\u5230\u56de\u6536\u7ad9" : L"Move to Recycle Bin", .danger = true},
        MenuEntry::sep(),
        {.id = kSystemMenu, .text = zh ? L"Windows \u7cfb\u7edf\u53f3\u952e\u83dc\u5355\u2026" : L"Windows System Menu\u2026"},
    };

    const int cmd = showThemedMenu(bw.hwnd, screenPt, look, entries);

    switch (cmd) {
    case kOpen:
        shellOpenPath(entry.fullPath);
        if (m_peekActive.load())
            setPeek(false);
        break;
    case kReveal:
        shellRevealPath(entry.fullPath);
        break;
    case kCopyPath:
        if (copyTextToClipboard(entry.fullPath) && m_cb.onNotify)
            m_cb.onNotify(zh ? "\u5df2\u590d\u5236\u8def\u5f84" : "Path copied");
        break;
    case kTrash:
        if (shellTrashFiles({entry.fullPath}, bw.hwnd)) {
            refreshBoxContent(bw, true);
            paintBox(bw);
        }
        break;
    case kSystemMenu:
        showNativeContextMenu(bw.hwnd, screenPt, entry.fullPath);
        refreshBoxContent(bw, true);
        paintBox(bw);
        break;
    default:
        break;
    }
}

} // namespace deskbox
