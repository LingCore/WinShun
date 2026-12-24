#include "platform/FolderViewHit.h"
#include "../core/SearchTyping.h"

#include <QRect>
#include <QtTest>

#include <string_view>
#include <vector>

using namespace Qt::StringLiterals;
using namespace ws;

// File Explorer's windows as far as folderview:: looks at them (classes,
// parents, visibility, bounds): Windows 10 22H2's, the chain GitHub #203's
// diagnostics have (folder-menu-double-click), and the tabs of Windows 11.
// Classes of this module named as the real ones (its own come before another
// of the same name); far off the desktop, never activated.
class ExplorerViewTest : public QObject {
    Q_OBJECT

    static constexpr int kFar = -20000;
    std::vector<HWND> m_roots;

    static HWND make(const wchar_t* type, HWND parent, const QRect& at, bool shown = true)
    {
        return ::CreateWindowExW(parent ? 0 : WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, type, L"",
            (parent ? WS_CHILD : WS_POPUP) | (shown ? WS_VISIBLE : 0), parent ? at.x() : kFar + at.x(),
            parent ? at.y() : kFar + at.y(), at.width(), at.height(), parent, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    }
    HWND window(const QRect& at)
    {
        const HWND root = make(L"CabinetWClass", nullptr, at);
        if (root)
            m_roots.push_back(root);
        return root;
    }
    // A tab at `at` (in the window), its file list at `list` (in the tab):
    // its items view, and the folder view around it in `folderView`.
    static HWND tab(HWND root, const QRect& at, const QRect& list, bool shown, HWND* folderView)
    {
        const QRect all(QPoint(0, 0), at.size());
        const HWND host = make(L"DirectUIHWND", make(L"DUIViewWndClassName", make(L"ShellTabWindowClass", root, at, shown), all), all);
        *folderView = make(L"SHELLDLL_DefView", make(L"CtrlNotifySink", host, list), QRect(QPoint(0, 0), list.size()));
        return make(L"DirectUIHWND", *folderView, QRect(QPoint(0, 0), list.size()));
    }
    static QRect bounds(const RECT& r) { return QRect(r.left, r.top, r.right - r.left, r.bottom - r.top); }
    static QRect bounds(HWND window)
    {
        RECT r {};
        ::GetWindowRect(window, &r);
        return bounds(r);
    }
    static HWND tabOf(HWND items)
    {
        for (HWND up = items; up; up = ::GetParent(up)) {
            wchar_t name[64] {};
            ::GetClassNameW(up, name, 64);
            if (std::wstring_view(name) == L"ShellTabWindowClass")
                return up;
        }
        return nullptr;
    }

private slots:
    void initTestCase()
    {
        for (const wchar_t* name : {L"CabinetWClass", L"ShellTabWindowClass", L"DUIViewWndClassName", L"DirectUIHWND",
                 L"CtrlNotifySink", L"SHELLDLL_DefView", L"Progman", L"WorkerW", L"SysListView32",
                 L"FakeDesktopLayer", L"FakeFenceBox", L"FakeStickyNote", L"RichEdit50W"}) {
            WNDCLASSW windowClass {};
            windowClass.lpfnWndProc = ::DefWindowProcW;
            windowClass.hInstance = ::GetModuleHandleW(nullptr);
            windowClass.lpszClassName = name;
            ::RegisterClassW(&windowClass); // fails harmlessly once registered
        }
    }
    void cleanup()
    {
        for (const HWND root : m_roots)
            ::DestroyWindow(root); // and all in it
        m_roots.clear();
    }

    // One tab, under the ribbon and the address bar; the list right of the
    // navigation pane, above the status bar.
    void windows10()
    {
        const HWND root = window({0, 0, 1200, 800});
        HWND folderView = nullptr;
        const HWND items = tab(root, {0, 120, 1200, 680}, {260, 0, 940, 650}, true, &folderView);
        QVERIFY(root && items && folderView);
        QCOMPARE(QString::fromStdWString(folderview::classChain(items)),
            u"DirectUIHWND<SHELLDLL_DefView<CtrlNotifySink<DirectUIHWND<DUIViewWndClassName<ShellTabWindowClass<CabinetWClass"_s);
        const folderview::Hit hit = folderview::classify(items, {});
        QVERIFY(hit.surface == folderview::Surface::Explorer);
        QVERIFY(hit.view == items);
        QVERIFY(hit.root == root);
        QVERIFY(hit.tab == tabOf(items));
        QVERIFY(folderview::classifyWindow(root).tab == hit.tab); // the hotkey's, by the window alone
        QCOMPARE(bounds(folderview::explorerFileList(root, hit.tab)), QRect(kFar + 260, kFar + 120, 940, 650));
        QCOMPARE(bounds(folderview::explorerFileList(root, hit.tab)), bounds(folderView));
        // A name being edited there is not the items view.
        QVERIFY(folderview::classify(make(L"Edit", items, {10, 10, 200, 20}), {}).surface == folderview::Surface::None);
    }

    // A ShellTabWindowClass per tab, the ones not on top hidden: the list of
    // the tab typed in, never a hidden one's, even asked for the window.
    void windows11Tabs()
    {
        const HWND root = window({0, 0, 1400, 900});
        HWND hiddenView = nullptr, shownView = nullptr;
        const HWND hiddenItems = tab(root, {0, 100, 1400, 800}, {260, 0, 1140, 770}, false, &hiddenView);
        const HWND items = tab(root, {0, 100, 1400, 800}, {300, 0, 1100, 740}, true, &shownView);
        QVERIFY(root && hiddenItems && items);
        const folderview::Hit hit = folderview::classify(items, {});
        QVERIFY(hit.surface == folderview::Surface::Explorer);
        QVERIFY(hit.tab == tabOf(items) && hit.tab != tabOf(hiddenItems));
        QCOMPARE(bounds(folderview::explorerFileList(root, hit.tab)), bounds(shownView));
        QCOMPARE(bounds(folderview::explorerFileList(root, root)), bounds(shownView));
        QCOMPARE(bounds(folderview::explorerFileList(root, nullptr)), bounds(shownView));
    }

    // A list with more than fits: its scroll bars (each a ScrollBar window in
    // a CtrlNotifySink of the items view) are left out, so that the box put
    // in the list's corner keeps clear of them (GitHub #234); ones hidden
    // while all fits are not.
    void scrollBarsLeftOut()
    {
        const HWND root = window({0, 0, 1200, 800});
        HWND folderView = nullptr;
        const HWND items = tab(root, {0, 120, 1200, 680}, {260, 0, 940, 650}, true, &folderView);
        QVERIFY(root && items);
        const HWND vertical = make(L"ScrollBar", make(L"CtrlNotifySink", items, {923, 0, 17, 633}), {0, 0, 17, 633});
        const HWND horizontal = make(L"ScrollBar", make(L"CtrlNotifySink", items, {0, 633, 923, 17}), {0, 0, 923, 17});
        QVERIFY(vertical && horizontal);
        const HWND hit = folderview::classify(items, {}).tab;
        QCOMPARE(bounds(folderview::explorerFileList(root, hit)), QRect(kFar + 260, kFar + 120, 923, 633));
        ::ShowWindow(::GetParent(horizontal), SW_HIDE); // the columns fit again
        QCOMPARE(bounds(folderview::explorerFileList(root, hit)), QRect(kFar + 260, kFar + 120, 923, 650));
        ::ShowWindow(::GetParent(vertical), SW_HIDE);
        QCOMPARE(bounds(folderview::explorerFileList(root, hit)), bounds(folderView));
    }
    // No folder view (none yet, or a page of another kind): the tab; no tab
    // either, the window's client area; no window, nothing.
    void noFileList()
    {
        const HWND root = window({0, 0, 1000, 700});
        const HWND only = make(L"ShellTabWindowClass", root, {0, 100, 1000, 600});
        QVERIFY(root && only);
        QCOMPARE(bounds(folderview::explorerFileList(root, only)), bounds(only));
        const HWND bare = window({0, 0, 900, 600});
        QVERIFY(bare);
        QCOMPARE(bounds(folderview::explorerFileList(bare, nullptr)), QRect(kFar, kFar, 900, 600));
        QVERIFY(bounds(folderview::explorerFileList(nullptr, nullptr)).isEmpty());
    }

    // Native desktop (visible icons, hidden icons, bare canvas) and third-party
    // desktop organizers anchored via SetParent or GW_OWNER, without hardcoding
    // any organizer name or misclassifying dialogs, normal apps or text inputs.
    void desktopTopologyAndFocus()
    {
        const HINSTANCE instance = ::GetModuleHandleW(nullptr);
        const auto makeTop = [&](DWORD exStyle, const wchar_t* cls, DWORD style, HWND owner) {
            const HWND hwnd = ::CreateWindowExW(exStyle, cls, L"", style, kFar, kFar, 400, 300, owner, nullptr,
                instance, nullptr);
            if (hwnd)
                m_roots.push_back(hwnd);
            return hwnd;
        };

        // 1. Real system shell window is always recognized as a Shell desktop host.
        if (const HWND shell = ::GetShellWindow()) {
            QCOMPARE(folderview::desktopHostOf(shell), folderview::DesktopHost::Shell);
            QCOMPARE(folderview::classifyWindow(shell).surface, folderview::Surface::Desktop);
        }

        // 2. Native desktop hierarchy: Progman > SHELLDLL_DefView > SysListView32.
        const HWND progman = makeTop(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"Progman", WS_POPUP, nullptr);
        QVERIFY(progman);
        // Without SHELLDLL_DefView and not owned by explorer.exe, not a desktop host.
        QCOMPARE(folderview::desktopHostOf(progman), folderview::DesktopHost::None);

        const HWND defView = make(L"SHELLDLL_DefView", progman, {0, 0, 400, 300}, false);
        const HWND list = make(L"SysListView32", defView, {0, 0, 400, 300}, false);
        QVERIFY(defView && list);
        QCOMPARE(folderview::desktopHostOf(progman), folderview::DesktopHost::Shell);
        QCOMPARE(folderview::classifyWindow(progman).surface, folderview::Surface::Desktop);
        // Shell view child controls themselves are never classified as third-party Attached.
        QCOMPARE(folderview::desktopHostOf(defView), folderview::DesktopHost::None);
        QCOMPARE(folderview::desktopHostOf(list), folderview::DesktopHost::None);

        // Visible icons, hidden icons (SHELLDLL_DefView), bare host, or null focus (Win+D).
        QCOMPARE(folderview::desktopFocusKind(progman, folderview::DesktopHost::Shell, list),
            folderview::DesktopFocus::Shell);
        QCOMPARE(folderview::desktopFocusKind(progman, folderview::DesktopHost::Shell, defView),
            folderview::DesktopFocus::Shell);
        QCOMPARE(folderview::desktopFocusKind(progman, folderview::DesktopHost::Shell, progman),
            folderview::DesktopFocus::Shell);
        QCOMPARE(folderview::desktopFocusKind(progman, folderview::DesktopHost::Shell, nullptr),
            folderview::DesktopFocus::Shell);

        // Renaming an icon (Edit under SysListView32) or a RichEdit child never triggers typing.
        const HWND renameEdit = make(L"Edit", list, {10, 10, 120, 20}, false);
        const HWND richEdit = make(L"RichEdit50W", progman, {10, 40, 120, 40}, false);
        QVERIFY(renameEdit && richEdit);
        QCOMPARE(folderview::desktopFocusKind(progman, folderview::DesktopHost::Shell, renameEdit),
            folderview::DesktopFocus::None);
        QCOMPARE(folderview::desktopFocusKind(progman, folderview::DesktopHost::Shell, richEdit),
            folderview::DesktopFocus::None);

        // 3. Organizer canvas embedded inside Progman via SetParent (WS_CHILD, like TXMiniSkin).
        const HWND embeddedCanvas = make(L"FakeDesktopLayer", progman, {0, 0, 400, 300}, false);
        const HWND canvasEdit = make(L"Edit", embeddedCanvas, {10, 10, 120, 20}, false);
        QVERIFY(embeddedCanvas && canvasEdit);
        QCOMPARE(folderview::desktopHostOf(embeddedCanvas), folderview::DesktopHost::Attached);
        QCOMPARE(folderview::desktopFocusKind(progman, folderview::DesktopHost::Shell, embeddedCanvas),
            folderview::DesktopFocus::Attached);
        QCOMPARE(folderview::desktopFocusKind(progman, folderview::DesktopHost::Shell, canvasEdit),
            folderview::DesktopFocus::None);

        // 4. Organizer box embedded via SetParent without WS_CHILD (popup parented to Progman).
        const HWND parentedPopup = makeTop(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"FakeFenceBox", WS_POPUP, nullptr);
        QVERIFY(parentedPopup);
        ::SetParent(parentedPopup, progman);
        QCOMPARE(folderview::desktopHostOf(parentedPopup), folderview::DesktopHost::Attached);
        QCOMPARE(folderview::classifyWindow(parentedPopup).surface, folderview::Surface::Desktop);
        QCOMPARE(folderview::desktopFocusKind(parentedPopup, folderview::DesktopHost::Attached, parentedPopup),
            folderview::DesktopFocus::Attached);

        // 5. Organizer fence box owned directly by Progman or SHELLDLL_DefView (GW_OWNER).
        const HWND ownedFence = makeTop(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"FakeFenceBox", WS_POPUP, progman);
        const HWND defViewOwnedFence = makeTop(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"FakeFenceBox", WS_POPUP, defView);
        QVERIFY(ownedFence && defViewOwnedFence);
        QCOMPARE(folderview::desktopHostOf(ownedFence), folderview::DesktopHost::Attached);
        QCOMPARE(folderview::classifyWindow(ownedFence).surface, folderview::Surface::Desktop);
        QCOMPARE(folderview::desktopHostOf(defViewOwnedFence), folderview::DesktopHost::Attached);

        // 6. Negative guards: dialogs, normal apps, topmost notes, and indirect popups must be rejected.
        const HWND dialogOwned = makeTop(WS_EX_NOACTIVATE | WS_EX_DLGMODALFRAME, L"FakeFenceBox", WS_POPUP, progman);
        const HWND stdDialog = makeTop(WS_EX_NOACTIVATE, L"#32770", WS_POPUP, progman);
        const HWND appWindow = makeTop(WS_EX_NOACTIVATE | WS_EX_APPWINDOW, L"FakeFenceBox", WS_POPUP, progman);
        const HWND titledWindow = makeTop(WS_EX_NOACTIVATE, L"FakeFenceBox", WS_OVERLAPPEDWINDOW, progman);
        const HWND topmostNote = makeTop(WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"FakeStickyNote",
            WS_POPUP, progman);
        const HWND dialogOfFence = makeTop(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"FakeFenceBox", WS_POPUP, ownedFence);
        const HWND standaloneTool = makeTop(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"FakeFenceBox", WS_POPUP, nullptr);
        QVERIFY(dialogOwned && stdDialog && appWindow && titledWindow && topmostNote && dialogOfFence && standaloneTool);
        QCOMPARE(folderview::desktopHostOf(dialogOwned), folderview::DesktopHost::None);
        QCOMPARE(folderview::desktopHostOf(stdDialog), folderview::DesktopHost::None);
        QCOMPARE(folderview::desktopHostOf(appWindow), folderview::DesktopHost::None);
        QCOMPARE(folderview::desktopHostOf(titledWindow), folderview::DesktopHost::None);
        QCOMPARE(folderview::desktopHostOf(topmostNote), folderview::DesktopHost::None);
        QCOMPARE(folderview::desktopHostOf(dialogOfFence), folderview::DesktopHost::None);
        QCOMPARE(folderview::desktopHostOf(standaloneTool), folderview::DesktopHost::None);
    }

    void desktopInputGuardRules()
    {
        using namespace searchtyping;
        // Win32 fast-path class recognition (case-insensitive).
        QVERIFY(isTextInputClass(L"Edit"));
        QVERIFY(isTextInputClass(L"EDIT"));
        QVERIFY(isTextInputClass(L"ComboBox"));
        QVERIFY(isTextInputClass(L"RichEdit20W"));
        QVERIFY(isTextInputClass(L"RICHEDIT50W"));
        QVERIFY(isTextInputClass(L"RichEditD2DPT"));
        QVERIFY(isTextInputClass(L"Scintilla"));
        QVERIFY(isTextInputClass(L"TMemo"));
        QVERIFY(!isTextInputClass(L"SysListView32"));
        QVERIFY(!isTextInputClass(L"SHELLDLL_DefView"));
        QVERIFY(!isTextInputClass(L"TXMiniSkin"));
        QVERIFY(!isTextInputClass(L"HwndWrapper[Organizer;;1234]"));

        // UIA guard: blocks editors, editable documents, menus, comboboxes.
        QVERIFY(blocksDesktopTyping({.controlType = kUiaEditControl}));
        QVERIFY(blocksDesktopTyping({.controlType = kUiaComboBoxControl}));
        QVERIFY(blocksDesktopTyping({.controlType = kUiaMenuControl}));
        QVERIFY(blocksDesktopTyping({.controlType = kUiaMenuBarControl}));
        QVERIFY(blocksDesktopTyping({.controlType = kUiaMenuItemControl}));
        QVERIFY(blocksDesktopTyping({.controlType = 50007 /* ListItem */, .parentControlType = kUiaComboBoxControl}));
        QVERIFY(blocksDesktopTyping({.controlType = 50007 /* ListItem */, .parentControlType = kUiaMenuControl}));
        QVERIFY(blocksDesktopTyping({.controlType = 50033 /* Pane */, .textEditPattern = true}));
        QVERIFY(blocksDesktopTyping({.controlType = 50033 /* Pane */, .valuePattern = true, .valueReadOnly = false}));
        QVERIFY(blocksDesktopTyping({.controlType = 50033 /* Pane */, .textInputClass = true}));
        // RichTextBox / sticky note document (no read-only URL ValuePattern) -> blocked.
        QVERIFY(blocksDesktopTyping({.controlType = kUiaDocumentControl}));
        QVERIFY(blocksDesktopTyping({.controlType = kUiaDocumentControl, .valuePattern = true, .valueReadOnly = false}));

        // UIA guard: allows organizer panes, icon lists, and non-editable WebView2/Electron canvases.
        QVERIFY(!blocksDesktopTyping({.controlType = 50033 /* Pane */}));
        QVERIFY(!blocksDesktopTyping({.controlType = 50008 /* List */}));
        QVERIFY(!blocksDesktopTyping({.controlType = 50007 /* ListItem */}));
        QVERIFY(!blocksDesktopTyping({.controlType = kUiaDocumentControl, .valuePattern = true, .valueReadOnly = true}));
    }

    // Typing in the Start menu is Win顺's, but for a text box of the menu's
    // own: a pinned folder's or a tile group's name being changed (reported
    // with a recording, Windows 11). Its search box is "SearchTextBox" on
    // Windows 10 1809 (SearchUI) and Windows 11 25H2 (SearchHost) alike.
    void startMenuTextBoxesKeepTheirKeys()
    {
        using namespace searchtyping;
        const DesktopElement box {.controlType = kUiaEditControl, .valuePattern = true, .valueReadOnly = false};
        QVERIFY(startMenuKeepsTyping(box, L"FolderNameTextBox"));
        QVERIFY(startMenuKeepsTyping(box, L"")); // a box with no id of its own
        QVERIFY(startMenuKeepsTyping({.controlType = 50033 /* Pane */, .textEditPattern = true}, L"GroupName"));
        QVERIFY(!startMenuKeepsTyping(box, L"SearchTextBox"));
        // Whatever else has the focus, typing searches.
        QVERIFY(!startMenuKeepsTyping({.controlType = 50007 /* ListItem */}, L""));
        QVERIFY(!startMenuKeepsTyping({.controlType = 50000 /* Button */}, L"SearchBoxToggleButton"));
        QVERIFY(!startMenuKeepsTyping({.controlType = 50008 /* List */, .valuePattern = true, .valueReadOnly = true}, L""));
        QVERIFY(!startMenuKeepsTyping({}, L"")); // no answer to the question
    }

    // GitHub #845: standard Windows Open/Save dialogs (#32770 with a Shell file
    // list) are recognized by window classes alone, without catching ordinary
    // message boxes or Explorer folder windows.
    void shellFileDialogViews()
    {
        // Vista+ Open/Save dialog: #32770 > DUIViewWndClassName > DirectUIHWND > CtrlNotifySink > SHELLDLL_DefView > DirectUIHWND.
        const HWND modern = make(L"#32770", nullptr, {0, 0, 800, 600});
        m_roots.push_back(modern);
        const HWND dui = make(L"DUIViewWndClassName", modern, {0, 0, 800, 500});
        const HWND host = make(L"DirectUIHWND", dui, {0, 0, 800, 500});
        const HWND sink = make(L"CtrlNotifySink", host, {200, 0, 600, 500});
        const HWND defView = make(L"SHELLDLL_DefView", sink, {0, 0, 600, 500});
        const HWND items = make(L"DirectUIHWND", defView, {0, 0, 600, 500});
        QVERIFY(modern && items);
        QVERIFY(folderview::isShellFileDialog(modern));
        QCOMPARE(folderview::dialogFileView(modern), items);

        // Legacy XP-style GetOpenFileName: #32770 > SHELLDLL_DefView > SysListView32.
        const HWND legacy = make(L"#32770", nullptr, {0, 0, 600, 400});
        m_roots.push_back(legacy);
        const HWND legacyDef = make(L"SHELLDLL_DefView", legacy, {10, 40, 580, 300});
        const HWND legacyList = make(L"SysListView32", legacyDef, {0, 0, 580, 300});
        QVERIFY(legacy && legacyList);
        QVERIFY(folderview::isShellFileDialog(legacy));
        QCOMPARE(folderview::dialogFileView(legacy), legacyList);

        // Plain #32770 (message box / confirmation) and Explorer CabinetWClass are not shell dialogs.
        const HWND plain = make(L"#32770", nullptr, {0, 0, 300, 150});
        m_roots.push_back(plain);
        QVERIFY(!folderview::isShellFileDialog(plain));
        QCOMPARE(folderview::dialogFileView(plain), HWND(nullptr));

        const HWND explorer = window({0, 0, 1000, 700});
        HWND explorerDef = nullptr;
        QVERIFY(tab(explorer, {0, 100, 1000, 600}, {200, 0, 800, 600}, true, &explorerDef));
        QVERIFY(!folderview::isShellFileDialog(explorer));
        QCOMPARE(folderview::dialogFileView(explorer), HWND(nullptr));
    }
};

QTEST_GUILESS_MAIN(ExplorerViewTest)
#include "tst_explorerview.moc"
