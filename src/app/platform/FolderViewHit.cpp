#include "FolderViewHit.h"

#include "../../core/SearchTyping.h"

#include <ole2.h> // before oleacc.h and uiautomation.h: WIN32_LEAN_AND_MEAN keeps it out of windows.h

#include <oleacc.h>
#include <uiautomation.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwchar>
#include <format>
#include <iterator>

using Microsoft::WRL::ComPtr;

namespace ws::folderview {

namespace {

bool hasClass(HWND window, const wchar_t* name)
{
    wchar_t className[64] {};
    ::GetClassNameW(window, className, static_cast<int>(std::size(className)));
    return std::wcscmp(className, name) == 0;
}

std::wstring classOf(HWND window)
{
    wchar_t className[64] {};
    ::GetClassNameW(window, className, static_cast<int>(std::size(className)));
    return className;
}

bool desktopClass(HWND window)
{
    return hasClass(window, L"Progman") || hasClass(window, L"WorkerW");
}

bool shellOwned(HWND window)
{
    DWORD shell = 0, process = 0;
    ::GetWindowThreadProcessId(::GetShellWindow(), &shell);
    ::GetWindowThreadProcessId(window, &process);
    return shell && process == shell;
}

bool isShellDesktopRoot(HWND root)
{
    if (!root || !desktopClass(root))
        return false;
    if (::FindWindowExW(root, nullptr, L"SHELLDLL_DefView", nullptr) || root == ::GetShellWindow())
        return true;
    RECT bounds {};
    MONITORINFO monitor {sizeof monitor};
    return shellOwned(root) && ::GetWindowRect(root, &bounds)
        && ::GetMonitorInfoW(::MonitorFromWindow(root, MONITOR_DEFAULTTONEAREST), &monitor)
        && bounds.left <= monitor.rcMonitor.left && bounds.top <= monitor.rcMonitor.top
        && bounds.right >= monitor.rcMonitor.right && bounds.bottom >= monitor.rcMonitor.bottom;
}

bool desktopCanvas(HWND window)
{
    const HWND root = ::GetAncestor(window, GA_ROOT);
    if (!isShellDesktopRoot(root))
        return false;
    // Only the host itself or its folder-view background, never an icon,
    // rename field, gadget or another child. A wallpaper WorkerW may have
    // no DefView of its own; it must then belong to the actual shell.
    return window == root || (hasClass(window, L"SHELLDLL_DefView") && ::GetParent(window) == root);
}

bool excludedDesktopPopupClass(std::wstring_view name)
{
    return name == L"#32770" || name == L"#32768" || name == L"ComboLBox" || name == L"tooltips_class32"
        || name == L"Shell_TrayWnd" || name == L"Shell_SecondaryTrayWnd"
        || searchtyping::isTextInputClass(name);
}

bool isShellDesktopViewControl(HWND window)
{
    if (hasClass(window, L"SHELLDLL_DefView"))
        return true;
    if (hasClass(window, L"SysListView32")) {
        const HWND parent = ::GetParent(window);
        return parent && hasClass(parent, L"SHELLDLL_DefView");
    }
    return false;
}

bool excludedThirdPartyDesktopWindow(HWND window)
{
    if (!window || shellOwned(window) || isShellDesktopViewControl(window))
        return true;
    const std::wstring name = classOf(window);
    if (excludedDesktopPopupClass(name))
        return true;
    const LONG_PTR style = ::GetWindowLongPtrW(window, GWL_STYLE);
    const LONG_PTR exStyle = ::GetWindowLongPtrW(window, GWL_EXSTYLE);
    if ((exStyle & (WS_EX_TOPMOST | WS_EX_APPWINDOW | WS_EX_DLGMODALFRAME)) != 0)
        return true;
    // Normal titled windows with a system menu (settings, properties, regular
    // apps) are never desktop layers or fences unless they are child/tool windows.
    if ((style & WS_CHILD) == 0 && (style & WS_CAPTION) == WS_CAPTION && (style & WS_SYSMENU) != 0
        && (exStyle & WS_EX_TOOLWINDOW) == 0)
        return true;
    return false;
}

bool guiThreadBusyForTyping(const GUITHREADINFO& info)
{
    return (info.flags & (GUI_INMENUMODE | GUI_SYSTEMMENUMODE | GUI_POPUPMENUMODE)) != 0
        || info.hwndCaret != nullptr || info.hwndCapture != nullptr;
}

long roleOf(IAccessible* object, LONG child)
{
    VARIANT id {};
    id.vt = VT_I4;
    id.lVal = child;
    VARIANT role {};
    if (FAILED(object->get_accRole(id, &role)))
        return 0;
    const long value = role.vt == VT_I4 ? role.lVal : 0;
    ::VariantClear(&role);
    return value;
}

// "LIST(33)": the roles the walk meets by name, any other by number.
std::wstring roleText(long role)
{
    const wchar_t* name = L"";
    switch (role) {
    case ROLE_SYSTEM_WINDOW:
        name = L"WINDOW";
        break;
    case ROLE_SYSTEM_CLIENT:
        name = L"CLIENT";
        break;
    case ROLE_SYSTEM_PANE:
        name = L"PANE";
        break;
    case ROLE_SYSTEM_SCROLLBAR:
        name = L"SCROLLBAR";
        break;
    case ROLE_SYSTEM_GROUPING:
        name = L"GROUPING";
        break;
    case ROLE_SYSTEM_LIST:
        name = L"LIST";
        break;
    case ROLE_SYSTEM_LISTITEM:
        name = L"LISTITEM";
        break;
    case ROLE_SYSTEM_TEXT:
        name = L"TEXT";
        break;
    case ROLE_SYSTEM_PUSHBUTTON:
        name = L"PUSHBUTTON";
        break;
    case ROLE_SYSTEM_SPLITBUTTON:
        name = L"SPLITBUTTON";
        break;
    default:
        break;
    }
    return std::format(L"{}({})", name, role);
}

std::wstring resultText(HRESULT hr)
{
    return std::format(L"0x{:08X}", static_cast<unsigned long>(hr));
}

void note(std::wstring* steps, const std::wstring& step)
{
    if (!steps)
        return;
    if (!steps->empty())
        *steps += L" | ";
    *steps += step;
}

// The first child of a group: a group again for the whole group (its
// header), a button (collapse) for the header itself. Both are groups to
// accessibility, and their class names (UIGroupItem, UIGroupHeader) cannot be
// had: UI Automation will not take these objects (docs/pitfalls.md).
long firstChildRole(IAccessible* object)
{
    VARIANT child {};
    LONG got = 0;
    if (FAILED(::AccessibleChildren(object, 0, 1, &child, &got)) || got != 1)
        return 0;
    long role = 0;
    if (child.vt == VT_DISPATCH && child.pdispVal) {
        ComPtr<IAccessible> accessible;
        if (SUCCEEDED(child.pdispVal->QueryInterface(IID_PPV_ARGS(&accessible))))
            role = roleOf(accessible.Get(), CHILDID_SELF);
    } else if (child.vt == VT_I4) {
        role = roleOf(object, child.lVal);
    }
    ::VariantClear(&child);
    return role;
}

// Through Microsoft Active Accessibility, down through what the point is on
// to the innermost part. The desktop's list (SysListView32, oleacc's own
// proxy): the list itself on empty space, an item (a simple child) on an
// icon. File Explorer's items view (DirectUI) measured on Windows 11
// (2026-10-13): the list itself in the gaps of a view without groups and
// below its last row; a group where a view with groups has gaps; an item, a
// cell (text), a header button or a scroll bar's parts elsewhere. Windows 10
// builds its tree differently (the list inside a "Shell Folder View" pane);
// UI Automation (below) decides there. `steps`: what it met, for the journal.
bool accessibleBlank(const Hit& hit, std::wstring* steps)
{
    ComPtr<IAccessible> object;
    const HRESULT got = ::AccessibleObjectFromWindow(hit.view, static_cast<DWORD>(OBJID_CLIENT), IID_PPV_ARGS(&object));
    if (FAILED(got) || !object) {
        note(steps, L"no object " + resultText(got));
        return false;
    }
    if (steps)
        note(steps, roleText(roleOf(object.Get(), CHILDID_SELF)));
    for (int depth = 0; depth < 6; ++depth) {
        VARIANT at {};
        const HRESULT hr = object->accHitTest(hit.pt.x, hit.pt.y, &at);
        if (hr != S_OK) {
            note(steps, std::format(L"hit {} vt {}", resultText(hr), at.vt));
            ::VariantClear(&at);
            return false;
        }
        if (at.vt == VT_DISPATCH && at.pdispVal) {
            ComPtr<IAccessible> inner;
            const HRESULT asked = at.pdispVal->QueryInterface(IID_PPV_ARGS(&inner));
            ::VariantClear(&at);
            if (FAILED(asked) || !inner) {
                note(steps, L"DISP no IAccessible");
                return false;
            }
            const long role = roleOf(inner.Get(), CHILDID_SELF);
            if (steps) {
                HWND own = nullptr;
                ::WindowFromAccessibleObject(inner.Get(), &own);
                note(steps, L"DISP " + roleText(role) + (own == hit.view ? L"" : L" " + classOf(own)));
            }
            // A window of its own inside (the scroll bars' hosts): not blank.
            if (role == ROLE_SYSTEM_WINDOW || role == ROLE_SYSTEM_CLIENT || role == ROLE_SYSTEM_SCROLLBAR)
                return false;
            object = std::move(inner);
            continue;
        }
        if (at.vt != VT_I4) {
            note(steps, std::format(L"vt {}", at.vt));
            return false; // outside
        }
        if (at.lVal != CHILDID_SELF) {
            note(steps, std::format(L"child {} {}", at.lVal, roleText(roleOf(object.Get(), at.lVal))));
            return false; // a simple child: an icon on the desktop
        }
        const long role = roleOf(object.Get(), CHILDID_SELF);
        note(steps, L"SELF " + roleText(role));
        switch (role) {
        case ROLE_SYSTEM_LIST:
            return true;
        case ROLE_SYSTEM_GROUPING: {
            const long first = firstChildRole(object.Get());
            note(steps, L"first " + roleText(first));
            return first == ROLE_SYSTEM_GROUPING; // the group, not its header
        }
        default:
            return false;
        }
    }
    note(steps, L"too deep");
    return false;
}

// Made for each use, as the file dialogs' (FileDialog.cpp), and given up on
// soon should Explorer hang.
ComPtr<IUIAutomation> automationClient(DWORD timeoutMs = 1000)
{
    ComPtr<IUIAutomation> automation;
    if (FAILED(::CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation)))
        && FAILED(
            ::CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation))))
        return nullptr;
    ComPtr<IUIAutomation2> timed;
    if (SUCCEEDED(automation.As(&timed))) {
        timed->put_ConnectionTimeout(timeoutMs);
        timed->put_TransactionTimeout(timeoutMs);
    }
    return automation;
}

enum class Verdict { Blank, NotBlank, Unknown };

// File Explorer's items view through UI Automation: the element at the
// point, by its class name. The view itself (UIItemsView: its gaps, below
// the last row) and a group's gaps (UIGroupItem) are blank; an item and its
// parts (UIItem, UIProperty, UIImage), a group's header (UIGroupHeader), the
// column headers (UIViewHeader, UIColumnHeader) and the scroll bars are not.
// QTTabBar has gone by the same two names since Windows 7
// (ExtendedItemsView::PointIsBackground); the accessibility tree around the
// list is not alike from one Windows to the next (GitHub #45). Made for this
// use, as the file dialogs' (FileDialog.cpp), and given up on soon should
// Explorer hang. Unknown: no answer; the walk above decides then.
Verdict automationVerdict(const Hit& hit, BlankTrace* trace)
{
    const ComPtr<IUIAutomation> automation = automationClient();
    ComPtr<IUIAutomationCacheRequest> cache;
    if (!automation || FAILED(automation->CreateCacheRequest(&cache)) || !cache)
        return Verdict::Unknown;
    cache->AddProperty(UIA_ClassNamePropertyId); // never the Name: an item's is a file's
    cache->AddProperty(UIA_ControlTypePropertyId);
    cache->AddProperty(UIA_ProcessIdPropertyId);
    ComPtr<IUIAutomationElement> element;
    const HRESULT hr = automation->ElementFromPointBuildCache(hit.pt, cache.Get(), &element);
    if (trace)
        trace->uiaResult = hr;
    if (FAILED(hr) || !element)
        return Verdict::Unknown;
    BSTR name = nullptr;
    element->get_CachedClassName(&name);
    const std::wstring className = name ? name : L"";
    ::SysFreeString(name);
    int process = 0;
    element->get_CachedProcessId(&process);
    DWORD viewProcess = 0;
    ::GetWindowThreadProcessId(hit.view, &viewProcess);
    const bool other = static_cast<DWORD>(process) != viewProcess;
    if (trace) {
        CONTROLTYPEID type = 0;
        element->get_CachedControlType(&type);
        trace->uiaClass = className;
        trace->uiaControlType = type;
        trace->uiaOtherProcess = other;
    }
    if (other)
        return Verdict::NotBlank; // something else is there by now
    return className == L"UIItemsView" || className == L"UIGroupItem" ? Verdict::Blank : Verdict::NotBlank;
}

// Arke's accessibility tree (GPUI; measured on 0.12.3): the file list is a
// List right under the window, each file a ListItem in it, and the sidebar,
// the toolbar, the header and the status bar are of other types. Blank space
// is where the List itself is at the point. The first question after Arke
// starts may find only the window, its tree not yet built: asked again a
// moment later.
bool arkeBlank(const Hit& hit, BlankTrace* trace)
{
    const ComPtr<IUIAutomation> automation = automationClient();
    ComPtr<IUIAutomationElement> root;
    ComPtr<IUIAutomationTreeWalker> walker;
    if (!automation || FAILED(automation->ElementFromHandle(hit.root, &root)) || !root
        || FAILED(automation->get_ControlViewWalker(&walker)) || !walker)
        return false;
    for (int attempt = 0; attempt < 2; ++attempt) {
        ComPtr<IUIAutomationElement> element;
        const HRESULT hr = automation->ElementFromPoint(hit.pt, &element);
        CONTROLTYPEID type = 0;
        const bool told = SUCCEEDED(hr) && element && SUCCEEDED(element->get_CurrentControlType(&type));
        if (trace) {
            trace->uiaResult = hr;
            trace->uiaControlType = type;
        }
        if (!told)
            return false;
        if (type == UIA_WindowControlTypeId) {
            ::Sleep(150);
            continue;
        }
        ComPtr<IUIAutomationElement> parent;
        BOOL same = FALSE;
        return type == UIA_ListControlTypeId && SUCCEEDED(walker->GetParentElement(element.Get(), &parent)) && parent
            && SUCCEEDED(automation->CompareElements(parent.Get(), root.Get(), &same)) && same;
    }
    return false;
}

} // namespace

namespace {

bool explorerFrame(HWND window)
{
    return hasClass(window, L"CabinetWClass") || hasClass(window, L"ExploreWClass");
}

// 360文件夹's window: tabs of Windows' Explorer browser control
// (360ExplorerView > ExplorerBrowserControl > … > SHELLDLL_DefView), measured
// on 1.0.0.1220.
bool hostFrame(HWND window)
{
    return hasClass(window, L"360ExplorerFrame");
}

// The browser control of a 360文件夹 tab: from the folder view up.
HWND hostedControl(HWND view, HWND frame)
{
    for (HWND up = ::GetParent(view); up && up != frame; up = ::GetParent(up)) {
        if (hasClass(up, L"ExplorerBrowserControl"))
            return up;
    }
    return nullptr;
}

// The browser control of the tab 360文件夹 shows: its 360ExplorerView shown.
HWND shownHostedControl(HWND frame)
{
    for (HWND view = ::FindWindowExW(frame, nullptr, L"360ExplorerView", nullptr); view;
        view = ::FindWindowExW(frame, view, L"360ExplorerView", nullptr)) {
        if (::IsWindowVisible(view))
            return ::FindWindowExW(view, nullptr, L"ExplorerBrowserControl", nullptr);
    }
    return nullptr;
}

} // namespace

HWND frameOf(HWND window)
{
    for (int level = 0; window && level < 64; ++level) {
        if (!(::GetWindowLongPtrW(window, GWL_STYLE) & WS_CHILD))
            return window;
        const HWND parent = ::GetAncestor(window, GA_PARENT);
        if (!parent || parent == ::GetDesktopWindow())
            return window;
        window = parent;
    }
    return window;
}

Hit classify(HWND window, POINT pt, bool classicList)
{
    Hit hit;
    if (!window)
        return hit;
    const HWND parent = ::GetParent(window);
    const HWND root = frameOf(window);
    if (!parent || !root || !hasClass(parent, L"SHELLDLL_DefView"))
        return hit;
    const bool list = hasClass(window, L"SysListView32");
    if (hasClass(window, L"DirectUIHWND") && hostFrame(root)) {
        const HWND control = hostedControl(window, root);
        if (!control)
            return hit;
        hit.surface = Surface::Explorer;
        hit.hosted = true;
        hit.tab = control;
    } else if ((hasClass(window, L"DirectUIHWND") || (list && classicList)) && explorerFrame(root)) {
        // The items view; or the classic list view in its place, which
        // ExplorerPatcher ("Enable SysListView32 for Explorer views") and
        // Windhawk's syslistview32-enabler bring back (GitHub #45).
        hit.surface = Surface::Explorer;
        // Windows 11 has a window per tab; the one clicked is in front.
        hit.tab = root;
        for (HWND up = parent; up && up != root; up = ::GetParent(up)) {
            if (hasClass(up, L"ShellTabWindowClass")) {
                hit.tab = up;
                break;
            }
        }
    } else if (list && (hasClass(root, L"Progman") || hasClass(root, L"WorkerW"))) {
        hit.surface = Surface::Desktop;
    } else {
        return hit;
    }
    hit.view = window;
    hit.root = root;
    hit.pt = pt;
    return hit;
}

Hit classifyWindow(HWND root)
{
    Hit hit;
    if (!root || frameOf(root) != root)
        return hit;
    if (explorerFrame(root)) {
        hit.surface = Surface::Explorer;
        // A ShellTabWindowClass child per tab, the one on top first among
        // them (Windows 10 has one: the window's only tab).
        const HWND tab = ::FindWindowExW(root, nullptr, L"ShellTabWindowClass", nullptr);
        hit.tab = tab ? tab : root;
    } else if (hostFrame(root)) {
        const HWND control = shownHostedControl(root);
        if (!control)
            return hit;
        hit.surface = Surface::Explorer;
        hit.hosted = true;
        hit.tab = control;
    } else if (desktopHostOf(root) != DesktopHost::None) {
        hit.surface = Surface::Desktop;
    } else {
        return hit;
    }
    hit.root = root;
    return hit;
}

Hit classifyMenu(HWND window, POINT pt)
{
    Hit hit = classify(window, pt, true);
    if (hit.surface == Surface::None && desktopCanvas(window)) {
        hit.surface = Surface::Desktop;
        hit.view = window;
        hit.root = ::GetAncestor(window, GA_ROOT);
        hit.pt = pt;
    }
    // Arke draws its whole window itself (GitHub #669): where in it the point
    // is, isBlank asks. Its menus and popups are ArkeWindow.Popup.
    if (const HWND root = ::GetAncestor(window, GA_ROOT); hit.surface == Surface::None && root && hasClass(root, L"ArkeWindow")) {
        hit.surface = Surface::Arke;
        hit.view = root;
        hit.tab = root;
        hit.root = root;
        hit.pt = pt;
    }
    return hit;
}

bool sameDesktop(HWND first, HWND second)
{
    return first && second && desktopCanvas(first) && desktopCanvas(second) && shellOwned(first) && shellOwned(second);
}

DesktopHost desktopHostOf(HWND window)
{
    if (!window)
        return DesktopHost::None;
    if (isShellDesktopRoot(window))
        return DesktopHost::Shell;
    if (excludedThirdPartyDesktopWindow(window))
        return DesktopHost::None;
    const HWND desktopWnd = ::GetDesktopWindow();
    // 1. Embedded inside Progman/WorkerW (SetParent, with or without WS_CHILD).
    HWND prev = window;
    for (int depth = 0; depth < 8; ++depth) {
        const HWND up = ::GetAncestor(prev, GA_PARENT);
        if (!up || up == desktopWnd || up == prev)
            break;
        if (isShellDesktopRoot(up))
            return DesktopHost::Attached;
        prev = up;
    }
    // 2. Directly owned by Progman/WorkerW (or its SHELLDLL_DefView child), so
    // Win+D keeps the window on the desktop. Direct owner only: a dialog owned
    // by a desktop box is never matched.
    if (const HWND owner = ::GetWindow(window, GW_OWNER)) {
        const HWND ownerRoot = ::GetAncestor(owner, GA_ROOT);
        if (isShellDesktopRoot(ownerRoot))
            return DesktopHost::Attached;
    }
    return DesktopHost::None;
}

DesktopFocus desktopFocusKind(HWND desktop, DesktopHost host, HWND focus)
{
    if (!desktop || host == DesktopHost::None)
        return DesktopFocus::None;
    if (host == DesktopHost::Shell) {
        if (!focus || focus == desktop)
            return DesktopFocus::Shell;
        if ((hasClass(focus, L"SHELLDLL_DefView") && ::GetParent(focus) == desktop)
            || (classify(focus, {}).surface == Surface::Desktop && classify(focus, {}).root == desktop))
            return DesktopFocus::Shell;
        // Explorer's own non-canvas children inside Progman/WorkerW (icon
        // rename Edit, Win11 XAML context menu, toolbars) stay Explorer's.
        if (shellOwned(focus))
            return DesktopFocus::None;
        // A third-party child mounted into Progman/WorkerW (SetParent, e.g.
        // desktop organizer canvas/fence) must actually live under desktop and
        // not be a text input or popup class.
        if (!::IsChild(desktop, focus) && ::GetAncestor(focus, GA_ROOT) != desktop)
            return DesktopFocus::None;
        if (excludedDesktopPopupClass(classOf(focus)))
            return DesktopFocus::None;
        return DesktopFocus::Attached;
    }
    if (!focus || focus == desktop)
        return DesktopFocus::Attached;
    if (excludedDesktopPopupClass(classOf(focus)))
        return DesktopFocus::None;
    return DesktopFocus::Attached;
}

DesktopFocus desktopTypingFocus(HWND desktop, HWND* focusWindow)
{
    if (focusWindow)
        *focusWindow = nullptr;
    const DesktopHost host = desktopHostOf(desktop);
    if (host == DesktopHost::None)
        return DesktopFocus::None;
    const DWORD thread = ::GetWindowThreadProcessId(desktop, nullptr);
    GUITHREADINFO info {sizeof info};
    if (!thread || !::GetGUIThreadInfo(thread, &info) || guiThreadBusyForTyping(info))
        return DesktopFocus::None;
    const DesktopFocus kind = desktopFocusKind(desktop, host, info.hwndFocus);
    if (kind == DesktopFocus::None)
        return DesktopFocus::None;
    const HWND focus = info.hwndFocus ? info.hwndFocus : desktop;
    // Cross-process SetParent child inside Progman/WorkerW: check the child's
    // own thread GUI state too for menus, caret, or mouse capture.
    if (focus != desktop) {
        const DWORD focusThread = ::GetWindowThreadProcessId(focus, nullptr);
        GUITHREADINFO focusInfo {sizeof focusInfo};
        if (focusThread && focusThread != thread && ::GetGUIThreadInfo(focusThread, &focusInfo)
            && guiThreadBusyForTyping(focusInfo))
            return DesktopFocus::None;
    }
    if (focusWindow)
        *focusWindow = focus;
    return kind;
}

namespace {

// The element with the keyboard, what searchtyping asks about it read into
// `info`; null when UI Automation does not say. `more`: properties the
// caller reads from it too.
ComPtr<IUIAutomationElement> focusedElement(
    IUIAutomation* automation, searchtyping::DesktopElement& info, std::initializer_list<PROPERTYID> more = {})
{
    ComPtr<IUIAutomationCacheRequest> cache;
    if (!automation || FAILED(automation->CreateCacheRequest(&cache)) || !cache)
        return nullptr;
    for (const PROPERTYID id : {UIA_ControlTypePropertyId, UIA_ClassNamePropertyId, UIA_IsValuePatternAvailablePropertyId,
             UIA_ValueIsReadOnlyPropertyId, UIA_IsTextEditPatternAvailablePropertyId})
        cache->AddProperty(id);
    for (const PROPERTYID id : more)
        cache->AddProperty(id);
    ComPtr<IUIAutomationElement> element;
    if (FAILED(automation->GetFocusedElementBuildCache(cache.Get(), &element)) || !element)
        return nullptr;
    CONTROLTYPEID controlType = 0;
    if (SUCCEEDED(element->get_CachedControlType(&controlType)))
        info.controlType = controlType;
    BSTR className = nullptr;
    if (SUCCEEDED(element->get_CachedClassName(&className)) && className) {
        info.textInputClass = searchtyping::isTextInputClass(className);
        ::SysFreeString(className);
    }
    const auto boolProp = [&](PROPERTYID prop, bool fallback) {
        VARIANT v {};
        const bool value = SUCCEEDED(element->GetCachedPropertyValue(prop, &v)) && v.vt == VT_BOOL
            ? (v.boolVal == VARIANT_TRUE)
            : fallback;
        ::VariantClear(&v);
        return value;
    };
    info.valuePattern = boolProp(UIA_IsValuePatternAvailablePropertyId, false);
    info.valueReadOnly = boolProp(UIA_ValueIsReadOnlyPropertyId, true);
    info.textEditPattern = boolProp(UIA_IsTextEditPatternAvailablePropertyId, false);
    return element;
}

} // namespace

bool desktopFocusAllowsTyping(HWND desktop, HWND focus)
{
    if (!desktop || !::IsWindow(desktop) || ::GetForegroundWindow() != desktop || ::IsHungAppWindow(desktop))
        return false;
    if (focus && focus != desktop && (!::IsWindow(focus) || ::IsHungAppWindow(focus)))
        return false;
    const ComPtr<IUIAutomation> automation = automationClient(250);
    searchtyping::DesktopElement info;
    const ComPtr<IUIAutomationElement> element = focusedElement(automation.Get(), info);
    if (!element)
        return true; // raw GDI/DirectUI host with no UIA; Win32 fast-path already checked Edit/caret/menu/capture
    ComPtr<IUIAutomationTreeWalker> walker;
    ComPtr<IUIAutomationElement> parent;
    if (SUCCEEDED(automation->get_ControlViewWalker(&walker)) && walker
        && SUCCEEDED(walker->GetParentElement(element.Get(), &parent)) && parent) {
        CONTROLTYPEID parentType = 0;
        if (SUCCEEDED(parent->get_CurrentControlType(&parentType)))
            info.parentControlType = parentType;
    }
    return !searchtyping::blocksDesktopTyping(info);
}

DWORD startMenuTextFocus()
{
    const ComPtr<IUIAutomation> automation = automationClient(250);
    searchtyping::DesktopElement info;
    const ComPtr<IUIAutomationElement> element
        = focusedElement(automation.Get(), info, {UIA_AutomationIdPropertyId, UIA_ProcessIdPropertyId});
    if (!element)
        return 0;
    BSTR id = nullptr;
    const bool keeps = SUCCEEDED(element->get_CachedAutomationId(&id))
        && searchtyping::startMenuKeepsTyping(info, id ? std::wstring_view(id) : std::wstring_view());
    ::SysFreeString(id);
    int process = 0;
    return keeps && SUCCEEDED(element->get_CachedProcessId(&process)) ? static_cast<DWORD>(process) : 0;
}

bool isOpusLister(HWND root)
{
    return root && ::GetAncestor(root, GA_ROOT) == root && hasClass(root, L"dopus.lister");
}

namespace {

// One of a tab's two windows for its files (isOpusFilesClass), in its tab.
bool opusFilesWindow(HWND window)
{
    wchar_t name[64] {};
    const int length = ::GetClassNameW(window, name, static_cast<int>(std::size(name)));
    return length > 0 && isOpusFilesClass({name, static_cast<std::size_t>(length)})
        && hasClass(::GetParent(window), L"dopus.filedisplaycontainer");
}

} // namespace

bool isOpusFileDisplay(HWND root, HWND focus)
{
    return isOpusLister(root) && focus && ::GetAncestor(focus, GA_ROOT) == root && opusFilesWindow(focus);
}

HWND opusTypingView(HWND root)
{
    const DWORD thread = root ? ::GetWindowThreadProcessId(root, nullptr) : 0;
    GUITHREADINFO info {sizeof info};
    if (!thread || !::GetGUIThreadInfo(thread, &info) || !isOpusFileDisplay(root, info.hwndFocus))
        return nullptr;
    // A menu of Windows' (the title bar's) puts the thread in menu mode; one
    // of Opus's own (a file's context menu, a toolbar's drop-down) captures
    // the mouse for as long as it is open, its submenus too. The same goes
    // for a drag started in the files: none of these keys is a search.
    if ((info.flags & (GUI_INMENUMODE | GUI_SYSTEMMENUMODE | GUI_POPUPMENUMODE)) != 0 || info.hwndCapture)
        return nullptr;
    // Opus's menu takes the mouse only once it has faded in (0.2 s measured
    // on 13.25): shown already counts, for a key pressed the moment it shows.
    bool menuShown = false;
    ::EnumThreadWindows(
        thread,
        [](HWND window, LPARAM shown) -> BOOL {
            if (!::IsWindowVisible(window) || !hasClass(window, L"dopus.button.display.popup"))
                return TRUE;
            *reinterpret_cast<bool*>(shown) = true;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&menuShown));
    return menuShown ? nullptr : info.hwndFocus;
}

RECT opusFileLists(HWND root)
{
    // dopus.lister > dopus.filedisplaycontainer > its files' window, one per
    // side of a dual display (each tab its own; the hidden ones left out).
    RECT all {};
    if (!isOpusLister(root))
        return all;
    const auto add = [](HWND window, LPARAM param) -> BOOL {
        RECT bounds {};
        if (opusFilesWindow(window) && ::IsWindowVisible(window) && ::GetWindowRect(window, &bounds)) {
            RECT& all = *reinterpret_cast<RECT*>(param);
            ::UnionRect(&all, &all, &bounds);
        }
        return TRUE;
    };
    ::EnumChildWindows(root, add, reinterpret_cast<LPARAM>(&all));
    return all;
}

namespace {

// Where a folder view shows its items: `view`'s bounds less the scroll bars
// shown along its edges. Explorer's are windows of their own in the view
// (DirectUIHWND > CtrlNotifySink > ScrollBar), hidden while all fits.
RECT itemsArea(HWND view, RECT bounds)
{
    struct Search {
        RECT view;
        RECT items;
    } search {bounds, bounds};
    const auto trim = [](HWND window, LPARAM param) -> BOOL {
        auto& search = *reinterpret_cast<Search*>(param);
        RECT bar {}, overlap {};
        if (!hasClass(window, L"ScrollBar") || !::IsWindowVisible(window) || !::GetWindowRect(window, &bar)
            || !::IntersectRect(&overlap, &bar, &search.view))
            return TRUE;
        RECT& items = search.items;
        if (bar.bottom - bar.top > bar.right - bar.left) { // vertical: on the right, or on the left (right to left)
            if (bar.left + bar.right > search.view.left + search.view.right)
                items.right = std::min(items.right, bar.left);
            else
                items.left = std::max(items.left, bar.right);
        } else if (bar.top + bar.bottom > search.view.top + search.view.bottom) {
            items.bottom = std::min(items.bottom, bar.top);
        }
        return TRUE;
    };
    ::EnumChildWindows(view, trim, reinterpret_cast<LPARAM>(&search));
    return ::IsRectEmpty(&search.items) ? bounds : search.items;
}

// The folder view shown in `within`: the largest, should two be there.
struct ShownView {
    HWND view = nullptr;
    RECT bounds {};
};

ShownView shownFolderView(HWND within)
{
    ShownView largest;
    const auto find = [](HWND window, LPARAM param) -> BOOL {
        RECT bounds {};
        auto& largest = *reinterpret_cast<ShownView*>(param);
        const auto area = [](const RECT& r) { return static_cast<long long>(r.right - r.left) * (r.bottom - r.top); };
        if (hasClass(window, L"SHELLDLL_DefView") && ::IsWindowVisible(window) && ::GetWindowRect(window, &bounds)
            && !::IsRectEmpty(&bounds) && area(bounds) > area(largest.bounds))
            largest = {window, bounds};
        return TRUE;
    };
    ::EnumChildWindows(within, find, reinterpret_cast<LPARAM>(&largest));
    return largest;
}

ComPtr<IUIAutomationCondition> propertyIs(IUIAutomation* automation, PROPERTYID property, VARIANT value)
{
    ComPtr<IUIAutomationCondition> condition;
    automation->CreatePropertyCondition(property, value, &condition);
    return condition;
}

} // namespace

RECT explorerFileList(HWND root, HWND tab)
{
    RECT list {};
    if (!root || !::IsWindow(root))
        return list;
    const HWND within = tab && ::IsWindow(tab) ? tab : root;
    if (const ShownView largest = shownFolderView(within); largest.view)
        return itemsArea(largest.view, largest.bounds);
    if (within != root && ::IsWindowVisible(within) && ::GetWindowRect(within, &list) && !::IsRectEmpty(&list))
        return list;
    list = {};
    if (::GetClientRect(root, &list)) {
        ::MapWindowPoints(root, nullptr, reinterpret_cast<POINT*>(&list), 2);
        if (!::IsRectEmpty(&list))
            return list;
    }
    ::GetWindowRect(root, &list);
    return list;
}

std::optional<RECT> explorerSelectedItem(HWND root, HWND tab)
{
    if (!root || !tab || !::IsWindow(tab) || ::IsIconic(root) || ::IsHungAppWindow(root))
        return std::nullopt;
    const ShownView shown = shownFolderView(tab);
    const HWND items = shown.view ? ::FindWindowExW(shown.view, nullptr, L"DirectUIHWND", nullptr) : nullptr;
    if (!items || !::IsWindowVisible(items))
        return std::nullopt; // the classic list (ExplorerPatcher, Windhawk) is not asked
    const ComPtr<IUIAutomation> automation = automationClient();
    ComPtr<IUIAutomationElement> host;
    if (!automation || FAILED(automation->ElementFromHandle(items, &host)) || !host)
        return std::nullopt;
    // UIItemsView: the items, under the view's window (its header and
    // groups among them).
    VARIANT name {};
    name.vt = VT_BSTR;
    name.bstrVal = ::SysAllocString(L"UIItemsView");
    const ComPtr<IUIAutomationCondition> isList = propertyIs(automation.Get(), UIA_ClassNamePropertyId, name);
    ::VariantClear(&name);
    ComPtr<IUIAutomationElement> list;
    ComPtr<IUIAutomationSelectionPattern> selection;
    ComPtr<IUIAutomationElementArray> chosen;
    ComPtr<IUIAutomationElement> item;
    int count = 0;
    RECT bounds {};
    if (!isList || FAILED(host->FindFirst(TreeScope_Subtree, isList.Get(), &list)) || !list
        || FAILED(list->GetCurrentPatternAs(UIA_SelectionPatternId, IID_PPV_ARGS(&selection))) || !selection
        || FAILED(selection->GetCurrentSelection(&chosen)) || !chosen || FAILED(chosen->get_Length(&count))
        || count != 1 || FAILED(chosen->GetElement(0, &item)) || !item
        || FAILED(item->get_CurrentBoundingRectangle(&bounds)) || ::IsRectEmpty(&bounds))
        return std::nullopt;
    // What of it is shown: within the list, below the column headers (the
    // details view's) when it is scrolled in part under them.
    RECT area = itemsArea(shown.view, shown.bounds);
    VARIANT header {};
    header.vt = VT_I4;
    header.lVal = UIA_HeaderControlTypeId;
    ComPtr<IUIAutomationElement> columns;
    RECT columnsBounds {};
    if (const ComPtr<IUIAutomationCondition> isHeader = propertyIs(automation.Get(), UIA_ControlTypePropertyId, header);
        isHeader && SUCCEEDED(list->FindFirst(TreeScope_Children, isHeader.Get(), &columns)) && columns
        && SUCCEEDED(columns->get_CurrentBoundingRectangle(&columnsBounds)) && !::IsRectEmpty(&columnsBounds)
        && columnsBounds.bottom > area.top && columnsBounds.bottom < area.bottom)
        area.top = columnsBounds.bottom;
    RECT visible {};
    if (!::IntersectRect(&visible, &bounds, &area))
        return std::nullopt;
    return visible;
}

RECT explorerTypingCorner(HWND root, HWND tab)
{
    RECT corner = explorerFileList(root, tab);
    RECT client {};
    if (!::IsRectEmpty(&corner) && ::GetClientRect(root, &client)) {
        ::MapWindowPoints(root, nullptr, reinterpret_cast<POINT*>(&client), 2);
        corner.bottom = std::max(corner.bottom, client.bottom);
    }
    return corner;
}

bool isBlank(const Hit& hit, BlankTrace* trace)
{
    if (hit.surface == Surface::None || !::IsWindow(hit.view) || ::IsHungAppWindow(hit.root))
        return false;
    if (hit.surface == Surface::Arke) {
        if (trace)
            trace->by = "uia-arke";
        return arkeBlank(hit, trace);
    }
    if (hit.surface == Surface::Desktop && desktopCanvas(hit.view)) {
        if (trace)
            trace->by = "desktop-background";
        // Recheck on the worker: icons or another window may have covered
        // the point since the click. A hidden canvas is not blank space.
        return ::IsWindowVisible(hit.view) && ::WindowFromPoint(hit.pt) == hit.view;
    }
    if (hasClass(hit.view, L"DirectUIHWND")) {
        const Verdict verdict = automationVerdict(hit, trace);
        if (verdict != Verdict::Unknown) {
            if (trace)
                trace->by = "uia";
            return verdict == Verdict::Blank;
        }
    }
    if (trace)
        trace->by = "msaa";
    return accessibleBlank(hit, trace ? &trace->msaa : nullptr);
}

std::wstring accessibleTrace(const Hit& hit)
{
    std::wstring steps;
    if (hit.view && ::IsWindow(hit.view) && !::IsHungAppWindow(hit.root))
        accessibleBlank(hit, &steps);
    return steps;
}

std::wstring classChain(HWND window)
{
    std::wstring chain;
    for (int level = 0; window && level < 12; ++level, window = ::GetParent(window)) {
        if (!chain.empty())
            chain += L'<';
        chain += classOf(window);
        if (::GetAncestor(window, GA_ROOT) == window)
            break;
    }
    return chain;
}

bool inShellView(HWND window)
{
    const HWND parent = window ? ::GetParent(window) : nullptr;
    return parent && hasClass(parent, L"SHELLDLL_DefView");
}

bool isShellFileDialog(HWND window)
{
    if (!window || !hasClass(window, L"#32770"))
        return false;
    return ::FindWindowExW(window, nullptr, L"DUIViewWndClassName", nullptr) != nullptr
        || ::FindWindowExW(window, nullptr, L"SHELLDLL_DefView", nullptr) != nullptr;
}

HWND dialogFileView(HWND dialog)
{
    if (!isShellFileDialog(dialog))
        return nullptr;
    HWND view = nullptr;
    ::EnumChildWindows(dialog, [](HWND child, LPARAM data) -> BOOL {
        if (!hasClass(child, L"SHELLDLL_DefView") || !::IsWindowVisible(child))
            return TRUE;
        HWND items = ::FindWindowExW(child, nullptr, L"DirectUIHWND", nullptr);
        if (!items)
            items = ::FindWindowExW(child, nullptr, L"SysListView32", nullptr);
        if (items && ::IsWindowVisible(items)) {
            *reinterpret_cast<HWND*>(data) = items;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&view));
    return view;
}

} // namespace ws::folderview
