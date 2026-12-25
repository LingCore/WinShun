#include "UiaScanner.h"

#include "FocusWatch.h"
#include "ThreadNote.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <oleacc.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <deque>
#include <unordered_map>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace winfind {

namespace {

constexpr DWORD kMsgTimeoutMs = 150;
constexpr std::size_t kMaxListItems = 2500;
constexpr std::size_t kMaxVirtualListItems = 500;
constexpr std::size_t kMaxWindowTargets = 600;
constexpr std::size_t kMaxVisitedNodes = 3400;
constexpr int kMaxTreeDepth = 14;
constexpr std::size_t kMaxNameChars = 140;
constexpr std::size_t kMaxDetailChars = 96;
constexpr auto kControlBudget = std::chrono::milliseconds(650);
constexpr auto kWindowBudget = std::chrono::milliseconds(750);

std::wstring windowClass(HWND hwnd)
{
    if (!hwnd)
        return {};
    wchar_t buf[128] {};
    const int n = ::GetClassNameW(hwnd, buf, static_cast<int>(std::size(buf)));
    return n > 0 ? std::wstring(buf, static_cast<std::size_t>(n)) : std::wstring {};
}

std::wstring windowTitleOf(HWND hwnd)
{
    if (!hwnd)
        return {};
    wchar_t buf[256] {};
    const int n = ::InternalGetWindowText(hwnd, buf, static_cast<int>(std::size(buf)));
    return n > 0 ? std::wstring(buf, static_cast<std::size_t>(n)) : std::wstring {};
}

bool isListBoxClass(HWND hwnd)
{
    const std::wstring cls = windowClass(hwnd);
    return _wcsicmp(cls.c_str(), L"ListBox") == 0 || _wcsicmp(cls.c_str(), L"TListBox") == 0;
}

bool isListViewClass(HWND hwnd)
{
    const std::wstring cls = windowClass(hwnd);
    return _wcsicmp(cls.c_str(), L"SysListView32") == 0 || _wcsicmp(cls.c_str(), L"TListView") == 0;
}

bool isTreeViewClass(HWND hwnd)
{
    const std::wstring cls = windowClass(hwnd);
    return _wcsicmp(cls.c_str(), L"SysTreeView32") == 0 || _wcsicmp(cls.c_str(), L"TTreeView") == 0;
}

std::wstring trimWide(std::wstring_view s)
{
    std::size_t b = 0;
    while (b < s.size() && (std::iswspace(s[b]) || s[b] == L'\u200E' || s[b] == L'\u200F'))
        ++b;
    std::size_t e = s.size();
    while (e > b && (std::iswspace(s[e - 1]) || s[e - 1] == L'\u200E' || s[e - 1] == L'\u200F'))
        --e;
    std::wstring out;
    out.reserve(e - b);
    bool prevSpace = false;
    for (std::size_t i = b; i < e; ++i) {
        const wchar_t c = s[i];
        if (c == L'\r' || c == L'\n' || c == L'\t') {
            if (!prevSpace) {
                out.push_back(L' ');
                prevSpace = true;
            }
        } else {
            out.push_back(c);
            prevSpace = (c == L' ');
        }
    }
    return out;
}

std::wstring takeBstr(BSTR b)
{
    if (!b)
        return {};
    std::wstring s(b, ::SysStringLen(b));
    ::SysFreeString(b);
    return trimWide(s);
}

std::wstring capDisplayText(std::wstring s, std::size_t maxLen)
{
    if (s.size() <= maxLen || maxLen < 2)
        return s;
    std::size_t cut = maxLen - 1;
    // Do not split a UTF-16 surrogate pair.
    if (cut > 0 && s[cut - 1] >= 0xD800 && s[cut - 1] <= 0xDBFF)
        --cut;
    while (cut > 0 && std::iswspace(s[cut - 1]))
        --cut;
    s.resize(cut);
    s.push_back(L'\u2026');
    return s;
}

Kind kindOfControlType(CONTROLTYPEID ct) noexcept
{
    switch (ct) {
    case UIA_ListItemControlTypeId:
    case UIA_DataItemControlTypeId:
        return Kind::ListItem;
    case UIA_TreeItemControlTypeId:
        return Kind::TreeItem;
    case UIA_TabItemControlTypeId:
        return Kind::Tab;
    case UIA_ButtonControlTypeId:
    case UIA_SplitButtonControlTypeId:
        return Kind::Button;
    case UIA_CheckBoxControlTypeId:
    case UIA_RadioButtonControlTypeId:
        return Kind::CheckBox;
    case UIA_MenuItemControlTypeId:
        return Kind::MenuItem;
    case UIA_HyperlinkControlTypeId:
        return Kind::Link;
    case UIA_ComboBoxControlTypeId:
        return Kind::ComboBox;
    case UIA_EditControlTypeId:
        return Kind::Input;
    default:
        return Kind::Other;
    }
}

bool isInteractiveType(CONTROLTYPEID ct) noexcept
{
    return kindOfControlType(ct) != Kind::Other;
}

bool isContextContainer(CONTROLTYPEID ct) noexcept
{
    return ct == UIA_TabControlTypeId || ct == UIA_GroupControlTypeId || ct == UIA_ToolBarControlTypeId
        || ct == UIA_MenuBarControlTypeId || ct == UIA_ListControlTypeId || ct == UIA_TreeControlTypeId
        || ct == UIA_DataGridControlTypeId || ct == UIA_PaneControlTypeId;
}

bool shouldSkipSubtree(CONTROLTYPEID ct) noexcept
{
    // Skip window chrome (Minimize/Maximize/Close) and scrollbars to keep results
    // safe and noise-free.
    return ct == UIA_TitleBarControlTypeId || ct == UIA_ScrollBarControlTypeId || ct == UIA_ThumbControlTypeId
        || ct == UIA_HeaderControlTypeId || ct == UIA_HeaderItemControlTypeId;
}

bool rectValid(const RECT& r) noexcept
{
    return r.right > r.left && r.bottom > r.top;
}

RECT windowFrameRect(HWND hwnd)
{
    RECT r {};
    if (!hwnd || !::IsWindow(hwnd))
        return r;
    if (FAILED(::DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r)))
        ::GetWindowRect(hwnd, &r);
    return r;
}

RECT clientScreenRect(HWND hwnd)
{
    RECT c {};
    if (!hwnd || !::IsWindow(hwnd) || !::GetClientRect(hwnd, &c))
        return {};
    ::MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&c), 2);
    return c;
}

// For a Report-view SysListView32, subtract the SysHeader32 column header height
// from the top of the clip area so a half-scrolled top row never frames over headers.
RECT listVisibleClientRect(HWND control)
{
    RECT clip = clientScreenRect(control);
    if (!rectValid(clip))
        return clip;
    if (isListViewClass(control)) {
        if (const HWND header = ::FindWindowExW(control, nullptr, L"SysHeader32", nullptr);
            header && ::IsWindowVisible(header)) {
            RECT hr {};
            if (::GetWindowRect(header, &hr) && hr.bottom > clip.top && hr.bottom < clip.bottom)
                clip.top = hr.bottom;
        }
    }
    return clip;
}

bool sendTimeout(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, DWORD_PTR* out = nullptr)
{
    DWORD_PTR dummy = 0;
    return ::SendMessageTimeoutW(hwnd, msg, wp, lp, SMTO_ABORTIFHUNG | SMTO_BLOCK, kMsgTimeoutMs,
               out ? out : &dummy) != 0;
}

std::wstring extractSubColumnDetail(IUIAutomationElement* item, const std::wstring& primaryName)
{
    ComPtr<IUIAutomationElementArray> children;
    if (!item || FAILED(item->GetCachedChildren(&children)) || !children)
        return {};
    int count = 0;
    if (FAILED(children->get_Length(&count)) || count <= 0)
        return {};
    std::wstring detail;
    const int capped = std::min(count, 6);
    for (int i = 0; i < capped; ++i) {
        ComPtr<IUIAutomationElement> child;
        if (FAILED(children->GetElement(i, &child)) || !child)
            continue;
        BSTR b = nullptr;
        if (FAILED(child->get_CachedName(&b)))
            continue;
        const std::wstring text = takeBstr(b);
        if (text.empty())
            continue;
        // Skip first cell when it repeats the item's own Name.
        if (i == 0 && text == primaryName)
            continue;
        if (!detail.empty())
            detail.append(L" · ");
        detail.append(text);
    }
    return detail;
}

void populatePatterns(IUIAutomationElement* elem, bool cached,
    ComPtr<IUIAutomationSelectionItemPattern>& sel,
    ComPtr<IUIAutomationScrollItemPattern>& scroll,
    ComPtr<IUIAutomationInvokePattern>& invoke,
    ComPtr<IUIAutomationTogglePattern>& toggle,
    ComPtr<IUIAutomationExpandCollapsePattern>& expand,
    ComPtr<IUIAutomationLegacyIAccessiblePattern>& legacy)
{
    if (!elem)
        return;
    const auto get = [&](PATTERNID pid, auto& out) {
        IUnknown* unk = nullptr;
        const HRESULT hr = cached ? elem->GetCachedPattern(pid, &unk) : elem->GetCurrentPattern(pid, &unk);
        if (SUCCEEDED(hr) && unk) {
            unk->QueryInterface(IID_PPV_ARGS(&out));
            unk->Release();
        }
    };
    get(UIA_SelectionItemPatternId, sel);
    get(UIA_ScrollItemPatternId, scroll);
    get(UIA_InvokePatternId, invoke);
    get(UIA_TogglePatternId, toggle);
    get(UIA_ExpandCollapsePatternId, expand);
    get(UIA_LegacyIAccessiblePatternId, legacy);
}

// Click a screen point directly on a window without stealing activation if needed,
// or post double-click to the control for secondary activation of classic items.
void postDoubleClickAt(HWND hwnd, POINT screenPt)
{
    if (!hwnd || !::IsWindow(hwnd))
        return;
    POINT client = screenPt;
    ::ScreenToClient(hwnd, &client);
    const LPARAM lp = MAKELPARAM(client.x, client.y);
    ::PostMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, lp);
    ::PostMessageW(hwnd, WM_LBUTTONUP, 0, lp);
    ::PostMessageW(hwnd, WM_LBUTTONDBLCLK, MK_LBUTTON, lp);
    ::PostMessageW(hwnd, WM_LBUTTONUP, 0, lp);
}

} // namespace

UiaSession::UiaSession() = default;

UiaSession::~UiaSession()
{
    clear();
    m_uia.Reset();
    if (m_comOwned)
        ::CoUninitialize();
}

bool UiaSession::ensureReady()
{
    if (m_uia)
        return true;
    const HRESULT coHr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(coHr))
        m_comOwned = true;
    else if (coHr != RPC_E_CHANGED_MODE)
        return false;

    HRESULT hr = ::CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_uia));
    if (FAILED(hr) || !m_uia)
        hr = ::CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_uia));
    if (FAILED(hr) || !m_uia)
        return false;

    ComPtr<IUIAutomation2> uia2;
    if (SUCCEEDED(m_uia.As(&uia2)) && uia2) {
        uia2->put_ConnectionTimeout(200);
        uia2->put_TransactionTimeout(800);
    }
    return true;
}

void UiaSession::clear()
{
    m_generation = 0;
    m_root = nullptr;
    m_control = nullptr;
    m_isListBox = false;
    m_uiaClip = {};
    m_live.clear();
}

ComPtr<IUIAutomationCacheRequest> UiaSession::makeCacheRequest(bool includeChildren) const
{
    ComPtr<IUIAutomationCacheRequest> req;
    if (!m_uia || FAILED(m_uia->CreateCacheRequest(&req)) || !req)
        return nullptr;
    req->AddProperty(UIA_NamePropertyId);
    req->AddProperty(UIA_HelpTextPropertyId);
    req->AddProperty(UIA_ControlTypePropertyId);
    req->AddProperty(UIA_BoundingRectanglePropertyId);
    req->AddProperty(UIA_IsOffscreenPropertyId);
    req->AddProperty(UIA_IsEnabledPropertyId);
    req->AddProperty(UIA_SelectionItemIsSelectedPropertyId);
    req->AddProperty(UIA_ToggleToggleStatePropertyId);
    req->AddProperty(UIA_AccessKeyPropertyId);
    req->AddPattern(UIA_SelectionItemPatternId);
    req->AddPattern(UIA_ScrollItemPatternId);
    req->AddPattern(UIA_InvokePatternId);
    req->AddPattern(UIA_TogglePatternId);
    req->AddPattern(UIA_ExpandCollapsePatternId);
    req->AddPattern(UIA_LegacyIAccessiblePatternId);
    req->put_TreeScope(includeChildren ? static_cast<TreeScope>(TreeScope_Element | TreeScope_Children)
                                       : TreeScope_Element);
    return req;
}

RECT UiaSession::clipRectFor(HWND window, HWND control) const
{
    if (control && ::IsWindow(control)) {
        const RECT c = listVisibleClientRect(control);
        if (rectValid(c))
            return c;
    }
    return windowFrameRect(window);
}

RECT UiaSession::freshElementBounds(const LiveItem& item) const
{
    if (m_isListBox && m_control && ::IsWindow(m_control) && item.listIndex >= 0) {
        RECT r {};
        if (sendTimeout(m_control, LB_GETITEMRECT, static_cast<WPARAM>(item.listIndex), reinterpret_cast<LPARAM>(&r))) {
            ::MapWindowPoints(m_control, nullptr, reinterpret_cast<POINT*>(&r), 2);
            return clipTargetRect(r, clipRectFor(m_root, m_control));
        }
        return {};
    }
    if (item.element) {
        RECT r {};
        if (SUCCEEDED(item.element->get_CurrentBoundingRectangle(&r)) && rectValid(r)) {
            const RECT clip = rectValid(m_uiaClip)
                ? m_uiaClip
                : clipRectFor(m_root, (m_mode == Mode::Control || item.kind == Kind::ListItem || item.kind == Kind::TreeItem)
                                          ? m_control
                                          : nullptr);
            return clipTargetRect(r, clip);
        }
    }
    const RECT fallbackClip = rectValid(m_uiaClip)
        ? m_uiaClip
        : clipRectFor(m_root, m_mode == Mode::Control ? m_control : nullptr);
    return clipTargetRect(item.lastBounds, fallbackClip);
}

ScanResult UiaSession::scanControl(HWND root, HWND control, std::uint64_t generation, std::stop_token stop)
{
    ScanResult out;
    out.generation = generation;
    out.mode = Mode::Control;
    out.root = root;
    out.control = control;

    clear();
    if (!root || !control || !::IsWindow(root) || !::IsWindow(control) || ::IsHungAppWindow(root)) {
        out.failed = true;
        return out;
    }

    out.windowBounds = windowFrameRect(root);
    ::GetWindowRect(control, &out.anchorBounds);
    out.windowTitle = windowTitleOf(root);

    DWORD pid = 0;
    ::GetWindowThreadProcessId(root, &pid);
    if (FocusWatch::isHigherIntegrity(pid)) {
        out.elevatedBlocked = true;
        out.failed = true;
        return out;
    }

    m_generation = generation;
    m_mode = Mode::Control;
    m_root = root;
    m_control = control;

    const auto deadline = std::chrono::steady_clock::now() + kControlBudget;

    // Fast, zero-injection native path for Win32 ListBox (Windows auto-marshals LB_GETTEXT).
    if (isListBoxClass(control)) {
        m_isListBox = true;
        DWORD_PTR rawCount = 0;
        if (!sendTimeout(control, LB_GETCOUNT, 0, 0, &rawCount)) {
            out.failed = true;
            return out;
        }
        const int count = static_cast<int>(rawCount);
        if (count <= 0)
            return out;
        if (static_cast<std::size_t>(count) > kMaxListItems) {
            out.skippedHuge = true;
            return out;
        }
        const LONG_PTR style = ::GetWindowLongPtrW(control, GWL_STYLE);
        const bool multi = (style & (LBS_MULTIPLESEL | LBS_EXTENDEDSEL)) != 0;
        DWORD_PTR curSel = static_cast<DWORD_PTR>(LB_ERR);
        if (!multi)
            sendTimeout(control, LB_GETCURSEL, 0, 0, &curSel);

        const RECT clip = clipRectFor(root, control);
        out.targets.reserve(static_cast<std::size_t>(count));
        m_live.reserve(static_cast<std::size_t>(count));

        for (int i = 0; i < count; ++i) {
            if (stop.stop_requested() || std::chrono::steady_clock::now() > deadline) {
                out.truncated = true;
                break;
            }
            DWORD_PTR len = 0;
            if (!sendTimeout(control, LB_GETTEXTLEN, static_cast<WPARAM>(i), 0, &len) || len == static_cast<DWORD_PTR>(LB_ERR))
                continue;
            std::wstring text(static_cast<std::size_t>(len) + 1, L'\0');
            DWORD_PTR got = 0;
            if (!sendTimeout(control, LB_GETTEXT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(text.data()), &got)
                || got == static_cast<DWORD_PTR>(LB_ERR))
                continue;
            text.resize(static_cast<std::size_t>(got));
            text = trimWide(text);
            if (text.empty())
                continue;

            RECT itemRect {};
            if (sendTimeout(control, LB_GETITEMRECT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&itemRect)))
                ::MapWindowPoints(control, nullptr, reinterpret_cast<POINT*>(&itemRect), 2);
            const RECT clipped = clipTargetRect(itemRect, clip);

            bool selected = false;
            if (multi) {
                DWORD_PTR sel = 0;
                if (sendTimeout(control, LB_GETSEL, static_cast<WPARAM>(i), 0, &sel))
                    selected = static_cast<int>(sel) > 0;
            } else {
                selected = static_cast<int>(curSel) == i;
            }

            const std::size_t idx = out.targets.size();
            Target t;
            t.id = idx;
            t.kind = Kind::ListItem;
            t.name = capDisplayText(std::move(text), kMaxNameChars);
            t.bounds = clipped;
            t.listIndex = i;
            t.selected = selected;
            t.offscreen = !rectValid(clipped);
            out.targets.push_back(std::move(t));

            LiveItem live;
            live.kind = Kind::ListItem;
            live.listIndex = i;
            live.lastBounds = clipped;
            m_live.push_back(std::move(live));
        }
        return out;
    }

    // Pre-check item count & LVS_OWNERDATA on classic Win32 ListView / TreeView before touching UIA.
    const bool isLv = isListViewClass(control);
    const bool isTv = isTreeViewClass(control);
    if (isLv) {
        DWORD_PTR rawCount = 0;
        if (!sendTimeout(control, LVM_GETITEMCOUNT, 0, 0, &rawCount)) {
            out.failed = true;
            return out;
        }
        const std::size_t count = static_cast<std::size_t>(rawCount);
        if (count == 0)
            return out;
        const LONG_PTR style = ::GetWindowLongPtrW(control, GWL_STYLE);
        const bool ownerData = (style & LVS_OWNERDATA) != 0;
        if ((ownerData && count > kMaxVirtualListItems) || count > kMaxListItems) {
            out.skippedHuge = true;
            return out;
        }
    } else if (isTv) {
        DWORD_PTR rawCount = 0;
        if (!sendTimeout(control, TVM_GETCOUNT, 0, 0, &rawCount)) {
            out.failed = true;
            return out;
        }
        const std::size_t count = static_cast<std::size_t>(rawCount);
        if (count == 0)
            return out;
        if (count > kMaxListItems) {
            out.skippedHuge = true;
            return out;
        }
    }

    if (!ensureReady()) {
        out.failed = true;
        return out;
    }

    ComPtr<IUIAutomationElement> ctrlElem;
    if (FAILED(m_uia->ElementFromHandle(control, &ctrlElem)) || !ctrlElem) {
        out.failed = true;
        return out;
    }

    // Build condition matching ListItem | DataItem | TreeItem.
    VARIANT vList {}, vData {}, vTree {};
    vList.vt = vData.vt = vTree.vt = VT_I4;
    vList.lVal = UIA_ListItemControlTypeId;
    vData.lVal = UIA_DataItemControlTypeId;
    vTree.lVal = UIA_TreeItemControlTypeId;
    ComPtr<IUIAutomationCondition> cList, cData, cTree, cListOrData, cAny;
    m_uia->CreatePropertyCondition(UIA_ControlTypePropertyId, vList, &cList);
    m_uia->CreatePropertyCondition(UIA_ControlTypePropertyId, vData, &cData);
    m_uia->CreatePropertyCondition(UIA_ControlTypePropertyId, vTree, &cTree);
    m_uia->CreateOrCondition(cList.Get(), cData.Get(), &cListOrData);
    m_uia->CreateOrCondition(cListOrData.Get(), cTree.Get(), &cAny);

    const ComPtr<IUIAutomationCacheRequest> cache = makeCacheRequest(isLv);
    if (!cAny || !cache) {
        out.failed = true;
        return out;
    }

    // TreeView nests TreeItems under parent TreeItems; ListView has direct ListItem children.
    const TreeScope scope = isTv ? TreeScope_Subtree : TreeScope_Children;
    ComPtr<IUIAutomationElementArray> found;
    if (FAILED(ctrlElem->FindAllBuildCache(scope, cAny.Get(), cache.Get(), &found)) || !found) {
        out.failed = true;
        return out;
    }

    int count = 0;
    found->get_Length(&count);
    if (count <= 0)
        return out;

    // Use UIA's own coordinate space for clipping so mixed DPI-awareness windows
    // (e.g. DPI-unaware classic dialogs at 150%) always align with UIA child rects.
    RECT clip {};
    if (FAILED(ctrlElem->get_CurrentBoundingRectangle(&clip)) || !rectValid(clip))
        clip = clipRectFor(root, control);
    else if (isLv) {
        // Trim report-view column header height if present in the same UIA space.
        VARIANT vHdr {};
        vHdr.vt = VT_I4;
        vHdr.lVal = UIA_HeaderControlTypeId;
        ComPtr<IUIAutomationCondition> cHdr;
        ComPtr<IUIAutomationElement> hdrElem;
        if (SUCCEEDED(m_uia->CreatePropertyCondition(UIA_ControlTypePropertyId, vHdr, &cHdr)) && cHdr
            && SUCCEEDED(ctrlElem->FindFirst(TreeScope_Children, cHdr.Get(), &hdrElem)) && hdrElem) {
            RECT hr {};
            if (SUCCEEDED(hdrElem->get_CurrentBoundingRectangle(&hr)) && hr.bottom > clip.top && hr.bottom < clip.bottom)
                clip.top = hr.bottom;
        }
    }
    m_uiaClip = clip;
    const std::size_t cap = std::min<std::size_t>(static_cast<std::size_t>(count), kMaxListItems);
    out.targets.reserve(cap);
    m_live.reserve(cap);

    for (int i = 0; i < static_cast<int>(cap); ++i) {
        if (stop.stop_requested() || std::chrono::steady_clock::now() > deadline) {
            out.truncated = true;
            break;
        }
        ComPtr<IUIAutomationElement> elem;
        if (FAILED(found->GetElement(i, &elem)) || !elem)
            continue;

        BSTR nameB = nullptr;
        elem->get_CachedName(&nameB);
        std::wstring name = takeBstr(nameB);

        std::wstring detail;
        if (isLv)
            detail = extractSubColumnDetail(elem.Get(), name);
        if (name.empty() && !detail.empty()) {
            name = std::move(detail);
            detail.clear();
        }
        if (name.empty())
            continue;

        CONTROLTYPEID ct = UIA_ListItemControlTypeId;
        elem->get_CachedControlType(&ct);
        RECT bounds {};
        elem->get_CachedBoundingRectangle(&bounds);
        const RECT clipped = clipTargetRect(bounds, clip);
        BOOL offscreen = FALSE;
        elem->get_CachedIsOffscreen(&offscreen);
        BOOL enabled = TRUE;
        elem->get_CachedIsEnabled(&enabled);

        VARIANT vSel {};
        bool selected = false;
        if (SUCCEEDED(elem->GetCachedPropertyValue(UIA_SelectionItemIsSelectedPropertyId, &vSel))) {
            if (vSel.vt == VT_BOOL)
                selected = vSel.boolVal != VARIANT_FALSE;
            ::VariantClear(&vSel);
        }

        LiveItem live;
        live.kind = kindOfControlType(ct);
        live.listIndex = i;
        live.lastBounds = clipped;
        live.element = elem;
        populatePatterns(elem.Get(), true, live.selection, live.scroll, live.invoke, live.toggle, live.expand, live.legacy);

        const std::size_t idx = out.targets.size();
        Target t;
        t.id = idx;
        t.kind = live.kind;
        t.name = capDisplayText(std::move(name), kMaxNameChars);
        t.detail = capDisplayText(std::move(detail), kMaxDetailChars);
        t.bounds = clipped;
        t.listIndex = i;
        t.selected = selected;
        t.offscreen = offscreen != FALSE || !rectValid(clipped);
        t.enabled = enabled != FALSE;
        out.targets.push_back(std::move(t));
        m_live.push_back(std::move(live));
    }
    if (static_cast<std::size_t>(count) > cap)
        out.truncated = true;
    return out;
}

ScanResult UiaSession::scanWindow(HWND root, HWND focusedControl, std::uint64_t generation, std::stop_token stop)
{
    ScanResult out;
    out.generation = generation;
    out.mode = Mode::Window;
    out.root = root;
    out.control = focusedControl;

    clear();
    if (!root || !::IsWindow(root) || ::IsHungAppWindow(root)) {
        out.failed = true;
        return out;
    }

    out.windowBounds = windowFrameRect(root);
    if (focusedControl && ::IsWindow(focusedControl))
        ::GetWindowRect(focusedControl, &out.anchorBounds);
    else
        out.anchorBounds = out.windowBounds;
    out.windowTitle = windowTitleOf(root);

    DWORD pid = 0;
    ::GetWindowThreadProcessId(root, &pid);
    if (FocusWatch::isHigherIntegrity(pid)) {
        out.elevatedBlocked = true;
        out.failed = true;
        return out;
    }

    if (!ensureReady()) {
        out.failed = true;
        return out;
    }

    m_generation = generation;
    m_mode = Mode::Window;
    m_root = root;
    m_control = focusedControl;

    ComPtr<IUIAutomationTreeWalker> walker;
    if (FAILED(m_uia->get_ControlViewWalker(&walker)) || !walker) {
        out.failed = true;
        return out;
    }

    const ComPtr<IUIAutomationCacheRequest> cache = makeCacheRequest(false);
    if (!cache) {
        out.failed = true;
        return out;
    }

    ComPtr<IUIAutomationElement> rootElem;
    if (FAILED(m_uia->ElementFromHandleBuildCache(root, cache.Get(), &rootElem)) || !rootElem) {
        out.failed = true;
        return out;
    }

    struct Node {
        ComPtr<IUIAutomationElement> elem;
        std::wstring context;
        int depth = 0;
    };

    const auto deadline = std::chrono::steady_clock::now() + kWindowBudget;
    // Use rootElem's UIA bounding rect so child UIA rects clip in the exact same DPI space.
    RECT winClip {};
    if (FAILED(rootElem->get_CachedBoundingRectangle(&winClip)) || !rectValid(winClip))
        winClip = out.windowBounds;
    m_uiaClip = winClip;

    std::deque<Node> queue;
    queue.push_back({rootElem, {}, 0});
    std::size_t visited = 0;

    // Suppress overlapping duplicate controls exposed by wrapper containers
    // (same kind + identical name + bounds within 4 px on every edge).
    struct SeenKey {
        Kind kind;
        std::wstring name;
        bool operator==(const SeenKey&) const = default;
    };
    struct SeenKeyHash {
        std::size_t operator()(const SeenKey& k) const noexcept
        {
            return std::hash<std::wstring> {}(k.name) ^ (static_cast<std::size_t>(k.kind) * 2654435761u);
        }
    };
    std::unordered_map<SeenKey, std::vector<RECT>, SeenKeyHash> seenBounds;

    const auto isOverlappingDuplicate = [&](Kind k, const std::wstring& n, const RECT& r) -> bool {
        auto it = seenBounds.find(SeenKey {k, n});
        if (it == seenBounds.end())
            return false;
        for (const RECT& prev : it->second) {
            if (std::abs(prev.left - r.left) <= 4 && std::abs(prev.top - r.top) <= 4
                && std::abs(prev.right - r.right) <= 4 && std::abs(prev.bottom - r.bottom) <= 4)
                return true;
        }
        return false;
    };

    while (!queue.empty()) {
        if (stop.stop_requested() || visited >= kMaxVisitedNodes || out.targets.size() >= kMaxWindowTargets
            || std::chrono::steady_clock::now() > deadline) {
            out.truncated = true;
            break;
        }
        Node cur = std::move(queue.front());
        queue.pop_front();
        ++visited;

        CONTROLTYPEID ct = 0;
        cur.elem->get_CachedControlType(&ct);
        if (cur.depth > 0 && shouldSkipSubtree(ct))
            continue;

        BSTR nameB = nullptr;
        cur.elem->get_CachedName(&nameB);
        std::wstring name = takeBstr(nameB);

        const Kind kind = kindOfControlType(ct);
        if (kind == Kind::Input && name.empty()) {
            BSTR helpB = nullptr;
            cur.elem->get_CachedHelpText(&helpB);
            name = takeBstr(helpB);
        }
        name = capDisplayText(std::move(name), kMaxNameChars);

        BOOL enabled = TRUE;
        cur.elem->get_CachedIsEnabled(&enabled);
        BOOL offscreen = FALSE;
        cur.elem->get_CachedIsOffscreen(&offscreen);
        RECT bounds {};
        cur.elem->get_CachedBoundingRectangle(&bounds);
        const RECT clipped = clipTargetRect(bounds, winClip);

        if (cur.depth > 0 && isInteractiveType(ct) && !name.empty()) {
            // Skip invisible controls on inactive pages (empty rect outside the window frame);
            // keep scrollable ListItems/TreeItems even when scrolled out of view, and keep
            // controls whose bounding rect lies inside the window frame even if the window
            // itself is partially off-monitor.
            const bool scrollableKind = (kind == Kind::ListItem || kind == Kind::TreeItem);
            if ((scrollableKind || rectValid(clipped)) && !isOverlappingDuplicate(kind, name, clipped)) {
                seenBounds[SeenKey {kind, name}].push_back(clipped);

                LiveItem live;
                live.kind = kind;
                live.lastBounds = clipped;
                live.element = cur.elem;
                populatePatterns(cur.elem.Get(), true, live.selection, live.scroll, live.invoke, live.toggle, live.expand,
                    live.legacy);

                BSTR keyB = nullptr;
                cur.elem->get_CachedAccessKey(&keyB);
                std::wstring shortcut = takeBstr(keyB);

                bool selected = false;
                VARIANT vSel {};
                if (SUCCEEDED(cur.elem->GetCachedPropertyValue(UIA_SelectionItemIsSelectedPropertyId, &vSel))) {
                    if (vSel.vt == VT_BOOL)
                        selected = vSel.boolVal != VARIANT_FALSE;
                    ::VariantClear(&vSel);
                }

                bool checked = false;
                bool hasToggle = false;
                VARIANT vToggle {};
                if (SUCCEEDED(cur.elem->GetCachedPropertyValue(UIA_ToggleToggleStatePropertyId, &vToggle))) {
                    if (vToggle.vt == VT_I4) {
                        hasToggle = true;
                        checked = vToggle.lVal == ToggleState_On;
                    }
                    ::VariantClear(&vToggle);
                }
                if (!hasToggle && ct == UIA_RadioButtonControlTypeId) {
                    hasToggle = true;
                    checked = selected;
                }

                const std::size_t idx = out.targets.size();
                Target t;
                t.id = idx;
                t.kind = kind;
                t.name = name;
                if (!cur.context.empty() && cur.context != name)
                    t.detail = capDisplayText(cur.context, kMaxDetailChars);
                t.shortcut = std::move(shortcut);
                t.bounds = clipped;
                t.selected = selected;
                t.checked = checked;
                t.hasToggle = hasToggle;
                t.offscreen = offscreen != FALSE || !rectValid(clipped);
                t.enabled = enabled != FALSE;
                out.targets.push_back(std::move(t));
                m_live.push_back(std::move(live));
            }
        }

        // Do not descend inside atomic leaf controls (Buttons, Links, CheckBoxes, Inputs).
        // Descend into containers, TreeItems, AND ListItems/DataItems so Win11 Settings /
        // WinUI 3 / WPF cards that nest ToggleSwitches, Buttons, or Inputs inside a ListItem
        // are discovered with the card title as breadcrumb detail.
        if (cur.depth >= kMaxTreeDepth)
            continue;
        if (cur.depth > 0 && (kind == Kind::Button || kind == Kind::CheckBox || kind == Kind::Link || kind == Kind::Input))
            continue;
        // Avoid crawling deep web Document DOMs past a shallow cap while still keeping browser Tabs/ToolBars.
        if (ct == UIA_DocumentControlTypeId && cur.depth >= 4)
            continue;

        std::wstring nextCtx = cur.context;
        if (cur.depth > 0 && (isContextContainer(ct) || kind == Kind::ListItem || kind == Kind::TreeItem)
            && !name.empty() && name != out.windowTitle && name.size() <= 48)
            nextCtx = name;

        ComPtr<IUIAutomationElement> child;
        if (FAILED(walker->GetFirstChildElementBuildCache(cur.elem.Get(), cache.Get(), &child)))
            continue;

        // Bound children per container so a 50,000-row virtual list or wide grid row doesn't starve the window.
        int siblings = 0;
        const int siblingCap = (kind == Kind::ListItem) ? 16
            : (ct == UIA_ListControlTypeId || ct == UIA_DataGridControlTypeId || ct == UIA_TreeControlTypeId) ? 250
            : 400;
        while (child && siblings < siblingCap) {
            if (stop.stop_requested() || std::chrono::steady_clock::now() > deadline) {
                out.truncated = true;
                break;
            }
            queue.push_back({child, nextCtx, cur.depth + 1});
            ++siblings;
            ComPtr<IUIAutomationElement> next;
            if (FAILED(walker->GetNextSiblingElementBuildCache(child.Get(), cache.Get(), &next)))
                break;
            child = std::move(next);
        }
    }

    return out;
}

std::optional<RECT> UiaSession::previewItem(std::uint64_t generation, std::size_t targetIndex, bool applySelection)
{
    if (generation != m_generation || targetIndex >= m_live.size())
        return std::nullopt;
    if (!m_root || !::IsWindow(m_root) || ::IsHungAppWindow(m_root))
        return std::nullopt;

    const LiveItem& item = m_live[targetIndex];
    const bool isListOrTree = (item.kind == Kind::ListItem || item.kind == Kind::TreeItem);

    if (applySelection && isListOrTree) {
        if (m_isListBox && m_control && ::IsWindow(m_control) && item.listIndex >= 0) {
            const LONG_PTR style = ::GetWindowLongPtrW(m_control, GWL_STYLE);
            const bool multi = (style & (LBS_MULTIPLESEL | LBS_EXTENDEDSEL)) != 0;
            if (multi) {
                sendTimeout(m_control, LB_SETSEL, FALSE, static_cast<LPARAM>(-1));
                sendTimeout(m_control, LB_SETSEL, TRUE, static_cast<LPARAM>(item.listIndex));
                sendTimeout(m_control, LB_SETCARETINDEX, static_cast<WPARAM>(item.listIndex), FALSE);
            } else {
                sendTimeout(m_control, LB_SETCURSEL, static_cast<WPARAM>(item.listIndex), 0);
            }
            if (const HWND parent = ::GetParent(m_control)) {
                const int id = ::GetDlgCtrlID(m_control);
                sendTimeout(parent, WM_COMMAND, MAKEWPARAM(id, LBN_SELCHANGE), reinterpret_cast<LPARAM>(m_control));
            }
        } else {
            if (item.scroll)
                item.scroll->ScrollIntoView();
            bool selected = false;
            if (item.selection)
                selected = SUCCEEDED(item.selection->Select());
            if (!selected && item.legacy)
                item.legacy->Select(SELFLAG_TAKEFOCUS | SELFLAG_TAKESELECTION);
        }
    } else if (applySelection && item.scroll) {
        // Non-list element in Window mode: never click/toggle during preview, only ensure visible if needed.
    }

    const RECT bounds = freshElementBounds(item);
    if (!rectValid(bounds))
        return std::nullopt;
    return bounds;
}

ActionOutcome UiaSession::executeItem(std::uint64_t generation, std::size_t targetIndex, bool secondary)
{
    ActionOutcome outcome;
    if (generation != m_generation || targetIndex >= m_live.size())
        return outcome;
    if (!m_root || !::IsWindow(m_root) || ::IsHungAppWindow(m_root))
        return outcome;

    const LiveItem& item = m_live[targetIndex];
    const Action act = actionFor(item.kind, secondary);

    switch (act) {
    case Action::SelectAndClose: {
        previewItem(generation, targetIndex, true);
        if (item.element && !m_isListBox)
            item.element->SetFocus();
        outcome.ok = true;
        outcome.freshBounds = freshElementBounds(item);
        break;
    }
    case Action::ActivateItem: {
        previewItem(generation, targetIndex, true);
        if (m_isListBox && m_control && ::IsWindow(m_control)) {
            if (const HWND parent = ::GetParent(m_control)) {
                const int id = ::GetDlgCtrlID(m_control);
                ::PostMessageW(parent, WM_COMMAND, MAKEWPARAM(id, LBN_DBLCLK), reinterpret_cast<LPARAM>(m_control));
                outcome.ok = true;
            }
        } else if (item.invoke && SUCCEEDED(item.invoke->Invoke())) {
            outcome.ok = true;
        } else if (item.kind == Kind::TreeItem && item.expand) {
            ExpandCollapseState state = ExpandCollapseState_LeafNode;
            if (SUCCEEDED(item.expand->get_CurrentExpandCollapseState(&state))) {
                if (state == ExpandCollapseState_Collapsed)
                    outcome.ok = SUCCEEDED(item.expand->Expand());
                else if (state == ExpandCollapseState_Expanded)
                    outcome.ok = SUCCEEDED(item.expand->Collapse());
            }
        } else if (item.legacy && SUCCEEDED(item.legacy->DoDefaultAction())) {
            outcome.ok = true;
        } else {
            const RECT b = freshElementBounds(item);
            if (rectValid(b) && m_control && ::IsWindow(m_control)) {
                postDoubleClickAt(m_control, POINT {(b.left + b.right) / 2, (b.top + b.bottom) / 2});
                outcome.ok = true;
            }
        }
        outcome.freshBounds = freshElementBounds(item);
        break;
    }
    case Action::SelectTab: {
        if (item.selection && SUCCEEDED(item.selection->Select()))
            outcome.ok = true;
        else if (item.invoke && SUCCEEDED(item.invoke->Invoke()))
            outcome.ok = true;
        else if (item.legacy && SUCCEEDED(item.legacy->DoDefaultAction()))
            outcome.ok = true;
        outcome.freshBounds = freshElementBounds(item);
        break;
    }
    case Action::Invoke: {
        if (item.scroll)
            item.scroll->ScrollIntoView();
        if (item.invoke && SUCCEEDED(item.invoke->Invoke()))
            outcome.ok = true;
        else if (item.legacy && SUCCEEDED(item.legacy->DoDefaultAction()))
            outcome.ok = true;
        else if (item.selection && SUCCEEDED(item.selection->Select()))
            outcome.ok = true;
        outcome.freshBounds = freshElementBounds(item);
        break;
    }
    case Action::Toggle: {
        if (item.scroll)
            item.scroll->ScrollIntoView();
        if (item.toggle && SUCCEEDED(item.toggle->Toggle()))
            outcome.ok = true;
        else if (item.selection && SUCCEEDED(item.selection->Select()))
            outcome.ok = true;
        else if (item.invoke && SUCCEEDED(item.invoke->Invoke()))
            outcome.ok = true;
        else if (item.legacy && SUCCEEDED(item.legacy->DoDefaultAction()))
            outcome.ok = true;
        outcome.freshBounds = freshElementBounds(item);
        break;
    }
    case Action::FocusControl: {
        if (item.scroll)
            item.scroll->ScrollIntoView();
        if (item.element)
            outcome.ok = SUCCEEDED(item.element->SetFocus());
        if (!outcome.ok && item.legacy)
            outcome.ok = SUCCEEDED(item.legacy->Select(SELFLAG_TAKEFOCUS));
        if (item.expand)
            item.expand->Expand();
        outcome.freshBounds = freshElementBounds(item);
        break;
    }
    }
    return outcome;
}

// --- UiaWorker ---

UiaWorker::UiaWorker()
    : m_thread([this] { run(); })
{
}

UiaWorker::~UiaWorker()
{
    {
        const std::lock_guard lock(m_mutex);
        m_quit = true;
        m_stop.request_stop();
        m_tasks.clear();
    }
    m_cv.notify_all();
    if (m_thread.joinable())
        m_thread.join();
}

std::uint64_t UiaWorker::nextGeneration()
{
    const std::uint64_t gen = ++m_generation;
    {
        const std::lock_guard lock(m_mutex);
        m_stop.request_stop();
        m_stop = std::stop_source {};
    }
    return gen;
}

void UiaWorker::enqueue(std::function<void(UiaSession&, std::stop_token)> task)
{
    {
        const std::lock_guard lock(m_mutex);
        if (m_quit)
            return;
        m_tasks.push_back(std::move(task));
    }
    m_cv.notify_one();
}

void UiaWorker::scanControl(HWND root, HWND control, std::uint64_t generation, std::function<void(ScanResult)> done)
{
    enqueue([this, root, control, generation, done = std::move(done)](UiaSession& session, std::stop_token stop) {
        if (generation != m_generation.load())
            return;
        winfind::threadnote::doing("scanning focused list control");
        ScanResult r = session.scanControl(root, control, generation, stop);
        if (generation == m_generation.load() && done)
            done(std::move(r));
    });
}

void UiaWorker::scanWindow(HWND root, HWND focusedControl, std::uint64_t generation, std::function<void(ScanResult)> done)
{
    enqueue([this, root, focusedControl, generation, done = std::move(done)](UiaSession& session, std::stop_token stop) {
        if (generation != m_generation.load())
            return;
        winfind::threadnote::doing("scanning active window via UIA");
        ScanResult r = session.scanWindow(root, focusedControl, generation, stop);
        if (generation == m_generation.load() && done)
            done(std::move(r));
    });
}

void UiaWorker::previewItem(std::uint64_t generation, std::size_t targetIndex, bool applySelection,
    std::function<void(std::uint64_t, std::optional<RECT>)> done)
{
    enqueue([this, generation, targetIndex, applySelection, done = std::move(done)](UiaSession& session, std::stop_token) {
        if (generation != m_generation.load())
            return;
        winfind::threadnote::doing("previewing target item");
        const auto bounds = session.previewItem(generation, targetIndex, applySelection);
        if (generation == m_generation.load() && done)
            done(generation, bounds);
    });
}

void UiaWorker::executeItem(std::uint64_t generation, std::size_t targetIndex, bool secondary,
    std::function<void(std::uint64_t, ActionOutcome)> done)
{
    enqueue([this, generation, targetIndex, secondary, done = std::move(done)](UiaSession& session, std::stop_token) {
        if (generation != m_generation.load())
            return;
        winfind::threadnote::doing("executing target action");
        const ActionOutcome outcome = session.executeItem(generation, targetIndex, secondary);
        if (done)
            done(generation, outcome);
    });
}

void UiaWorker::clearSession()
{
    enqueue([](UiaSession& session, std::stop_token) { session.clear(); });
}

void UiaWorker::run()
{
    try {
        UiaSession session;
        for (;;) {
            std::function<void(UiaSession&, std::stop_token)> task;
            std::stop_token token;
            {
                std::unique_lock lock(m_mutex);
                m_cv.wait(lock, [this] { return m_quit || !m_tasks.empty(); });
                if (m_quit)
                    break;
                task = std::move(m_tasks.front());
                m_tasks.pop_front();
                token = m_stop.get_token();
            }
            try {
                task(session, token);
            } catch (...) {
                // Keep worker alive even if a hostile COM proxy misbehaves.
            }
            winfind::threadnote::doing("uia worker idle");
        }
    } catch (...) {
    }
}

} // namespace winfind
