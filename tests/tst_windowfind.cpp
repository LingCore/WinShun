// Tests for winshun.window-find (src/window-find-plugin):
//   - Manifest trilingual (zh / en / ru) parsing and Text::pick fallback.
//   - Matcher: Chinese pinyin, Russian Cyrillic (case + ё/е folding + distinct й),
//     European diacritics with exact UTF-16 highlight spans, category filters,
//     semantic actions, international keyboard rules, and popup placement geometry.
//   - Cross-process Win32 + UI Automation scanning & live selection/activation
//     against real off-screen SysListView32, ListBox, SysTreeView32,
//     SysTabControl32, Button, CheckBox, and Edit controls (ZH + RU).
//   - Popup Direct2D/DirectWrite layout invariants and offscreen visual snapshots
//     across ZH/EN/RU, Light/Dark, 100%/150% DPI.
//   - HighlightMark overlay lifecycle and end-to-end JSON-RPC behavior of
//     WinShunWindowFind.exe across zh / en / ru locales.

#include "Gallery.h"
#include "HighlightMark.h"
#include "Manifest.h"
#include "Matcher.h"
#include "PopupWindow.h"
#include "UiaScanner.h"

#include <commctrl.h>

#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTest>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace Qt::StringLiterals;
using namespace winfind;

namespace {

// --- Off-screen cross-process Win32 control fixture ("--window-fixture") ---

struct FixtureState {
    HWND lv = nullptr;
    HWND lb = nullptr;
    HWND tv = nullptr;
    HWND tab = nullptr;
    HWND btn = nullptr;
    HWND chk = nullptr;
    HWND edit = nullptr;
    int lvChanges = 0;
    int lbChanges = 0;
    int tvChanges = 0;
    int tabChanges = 0;
    int btnClicks = 0;
    int lastLvSelected = -1;
};

constexpr int kIdLv = 201;
constexpr int kIdLb = 202;
constexpr int kIdTv = 203;
constexpr int kIdTab = 204;
constexpr int kIdBtn = 205;
constexpr int kIdChk = 206;
constexpr int kIdEditLbl = 207;
constexpr int kIdEdit = 208;

LRESULT CALLBACK fixtureProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto* st = reinterpret_cast<FixtureState*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    if (!st)
        return ::DefWindowProcW(hwnd, msg, wp, lp);

    if (msg == WM_COMMAND) {
        const int id = LOWORD(wp);
        const int code = HIWORD(wp);
        if (id == kIdLb && code == LBN_SELCHANGE)
            ++st->lbChanges;
        else if (id == kIdBtn && code == BN_CLICKED)
            ++st->btnClicks;
    } else if (msg == WM_NOTIFY) {
        const auto* nm = reinterpret_cast<const NMHDR*>(lp);
        if (nm->idFrom == kIdLv && nm->code == LVN_ITEMCHANGED) {
            const auto* nmlv = reinterpret_cast<const NMLISTVIEW*>(lp);
            if ((nmlv->uNewState & LVIS_SELECTED) && !(nmlv->uOldState & LVIS_SELECTED)) {
                ++st->lvChanges;
                st->lastLvSelected = nmlv->iItem;
            }
        } else if (nm->idFrom == kIdTv && nm->code == TVN_SELCHANGEDW) {
            ++st->tvChanges;
        } else if (nm->idFrom == kIdTab && nm->code == TCN_SELCHANGE) {
            ++st->tabChanges;
        }
    }
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}

int runWindowFixture()
{
    ::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    INITCOMMONCONTROLSEX icc {sizeof icc, ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_TAB_CLASSES};
    ::InitCommonControlsEx(&icc);

    const HINSTANCE inst = ::GetModuleHandleW(nullptr);
    WNDCLASSEXW wc {sizeof wc};
    wc.lpfnWndProc = &fixtureProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"WinShunWindowFindFixture";
    ::RegisterClassExW(&wc);

    FixtureState st;
    // Keep strictly off-screen so automated tests never flash on the user's desktop.
    const HWND root = ::CreateWindowExW(0, L"WinShunWindowFindFixture", L"Internet 属性测试窗口",
        WS_OVERLAPPEDWINDOW, -12000, -12000, 640, 480, nullptr, nullptr, inst, &st);
    if (!root)
        return 2;

    // 1. Report-view SysListView32 (ZH + RU rows).
    st.lv = ::CreateWindowExW(0, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SINGLESEL,
        10, 10, 280, 140, root, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdLv)), inst, nullptr);
    LVCOLUMNW col {};
    col.mask = LVCF_TEXT | LVCF_WIDTH;
    col.cx = 130;
    col.pszText = const_cast<LPWSTR>(L"触摸操作");
    ListView_InsertColumn(st.lv, 0, &col);
    col.pszText = const_cast<LPWSTR>(L"相应的鼠标操作");
    ListView_InsertColumn(st.lv, 1, &col);

    const auto addLvRow = [&](int i, const wchar_t* c0, const wchar_t* c1) {
        LVITEMW item {};
        item.mask = LVIF_TEXT;
        item.iItem = i;
        item.pszText = const_cast<LPWSTR>(c0);
        ListView_InsertItem(st.lv, &item);
        ListView_SetItemText(st.lv, i, 1, const_cast<LPWSTR>(c1));
    };
    addLvRow(0, L"双击", L"双击");
    addLvRow(1, L"长按", L"右键单击");
    addLvRow(2, L"轻扫", L"滚动视图");
    addLvRow(3, L"Журнал событий", L"Ёмкость диска");
    ListView_SetItemState(st.lv, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);

    // 2. Classic Win32 ListBox (ZH + EN + RU items).
    st.lb = ::CreateWindowExW(0, L"LISTBOX", L"",
        WS_CHILD | WS_VISIBLE | LBS_NOTIFY | WS_VSCROLL,
        310, 10, 260, 140, root, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdLb)), inst, nullptr);
    ::SendMessageW(st.lb, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Internet"));
    ::SendMessageW(st.lb, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"本地 Intranet"));
    ::SendMessageW(st.lb, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"受信任的站点"));
    ::SendMessageW(st.lb, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"受限制的站点"));
    ::SendMessageW(st.lb, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Локальная сеть"));
    ::SendMessageW(st.lb, LB_SETCURSEL, 0, 0);

    // 3. Classic Win32 SysTreeView32.
    st.tv = ::CreateWindowExW(0, WC_TREEVIEWW, L"",
        WS_CHILD | WS_VISIBLE | TVS_HASLINES | TVS_HASBUTTONS | TVS_SHOWSELALWAYS,
        10, 170, 280, 140, root, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdTv)), inst, nullptr);
    const auto addTv = [&](HTREEITEM parent, const wchar_t* text) -> HTREEITEM {
        TVINSERTSTRUCTW ins {};
        ins.hParent = parent;
        ins.hInsertAfter = TVI_LAST;
        ins.item.mask = TVIF_TEXT;
        ins.item.pszText = const_cast<LPWSTR>(text);
        return TreeView_InsertItem(st.tv, &ins);
    };
    const HTREEITEM tvRoot = addTv(TVI_ROOT, L"计算机");
    addTv(tvRoot, L"系统设置");
    addTv(tvRoot, L"网络和共享");
    TreeView_Expand(st.tv, tvRoot, TVE_EXPAND);
    TreeView_SelectItem(st.tv, tvRoot);

    // 4. SysTabControl32, Button, CheckBox, and labeled Edit input.
    st.tab = ::CreateWindowExW(0, WC_TABCONTROLW, L"",
        WS_CHILD | WS_VISIBLE,
        310, 170, 260, 40, root, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdTab)), inst, nullptr);
    const auto addTab = [&](int i, const wchar_t* text) {
        TCITEMW ti {};
        ti.mask = TCIF_TEXT;
        ti.pszText = const_cast<LPWSTR>(text);
        TabCtrl_InsertItem(st.tab, i, &ti);
    };
    addTab(0, L"常规");
    addTab(1, L"安全");
    addTab(2, L"高级");

    st.btn = ::CreateWindowExW(0, L"BUTTON", L"自定义级别",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        310, 230, 120, 32, root, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtn)), inst, nullptr);
    st.chk = ::CreateWindowExW(0, L"BUTTON", L"启用保护模式",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        310, 275, 180, 28, root, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChk)), inst, nullptr);

    // Preceding STATIC control supplies the standard Win32 accessible Name for the Edit box.
    ::CreateWindowExW(0, L"STATIC", L"Адрес прокси:",
        WS_CHILD | WS_VISIBLE,
        310, 315, 120, 22, root, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdEditLbl)), inst, nullptr);
    st.edit = ::CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        310, 340, 220, 26, root, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdEdit)), inst, nullptr);

    ::ShowWindow(root, SW_SHOWNOACTIVATE);
    ::UpdateWindow(root);

    // Pump initial messages, reset counters after initial setup.
    MSG msg;
    while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }
    st.lvChanges = st.lbChanges = st.tvChanges = st.tabChanges = st.btnClicks = 0;

    // Emit handles as one JSON line.
    const auto hnum = [](HWND h) { return static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(h)); };
    std::printf("{\"root\":%llu,\"lv\":%llu,\"lb\":%llu,\"tv\":%llu,\"tab\":%llu,\"btn\":%llu,\"chk\":%llu,\"edit\":%llu}\n",
        hnum(root), hnum(st.lv), hnum(st.lb), hnum(st.tv), hnum(st.tab), hnum(st.btn), hnum(st.chk), hnum(st.edit));
    std::fflush(stdout);

    // Stdin reader thread posts queries/quit to the Win32 message thread.
    const DWORD uiTid = ::GetCurrentThreadId();
    std::atomic<bool> wantStatus {false};
    std::thread reader([&] {
        std::string line;
        while (std::getline(std::cin, line)) {
            if (line == "status") {
                wantStatus.store(true);
                ::PostThreadMessageW(uiTid, WM_NULL, 0, 0);
            } else if (line == "quit") {
                break;
            }
        }
        ::PostThreadMessageW(uiTid, WM_QUIT, 0, 0);
    });

    while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
        if (wantStatus.exchange(false)) {
            const int lbSel = static_cast<int>(::SendMessageW(st.lb, LB_GETCURSEL, 0, 0));
            const int lvSel = ListView_GetNextItem(st.lv, -1, LVNI_SELECTED);
            const int tabSel = TabCtrl_GetCurSel(st.tab);
            const bool chkOn = ::SendMessageW(st.chk, BM_GETCHECK, 0, 0) == BST_CHECKED;
            wchar_t tvText[128] {};
            if (const HTREEITEM sel = TreeView_GetSelection(st.tv)) {
                TVITEMW tvi {};
                tvi.mask = TVIF_TEXT;
                tvi.hItem = sel;
                tvi.pszText = tvText;
                tvi.cchTextMax = static_cast<int>(std::size(tvText));
                TreeView_GetItem(st.tv, &tvi);
            }
            const QString tvQ = QString::fromWCharArray(tvText);
            const QJsonObject obj {
                {u"lvSel"_s, lvSel}, {u"lvChanges"_s, st.lvChanges},
                {u"lbSel"_s, lbSel}, {u"lbChanges"_s, st.lbChanges},
                {u"tvText"_s, tvQ}, {u"tvChanges"_s, st.tvChanges},
                {u"tabSel"_s, tabSel}, {u"tabChanges"_s, st.tabChanges},
                {u"btnClicks"_s, st.btnClicks},
                {u"chkOn"_s, chkOn},
            };
            const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
            std::fwrite(bytes.constData(), 1, static_cast<std::size_t>(bytes.size()), stdout);
            std::fputc('\n', stdout);
            std::fflush(stdout);
        }
    }

    ::DestroyWindow(root);
    if (reader.joinable())
        reader.join();
    return 0;
}

// --- Lightweight Win32 piped child process helper (avoids QProcess quirks on Windows) ---

class PipeChild {
public:
    ~PipeChild() { close(); }

    bool start(const std::wstring& exe, const std::wstring& args)
    {
        SECURITY_ATTRIBUTES sa {sizeof sa, nullptr, TRUE};
        HANDLE inRead = nullptr, inWrite = nullptr;
        HANDLE outRead = nullptr, outWrite = nullptr;
        if (!::CreatePipe(&inRead, &inWrite, &sa, 0) || !::CreatePipe(&outRead, &outWrite, &sa, 0))
            return false;
        ::SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);
        ::SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si {sizeof si};
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = inRead;
        si.hStdOutput = outWrite;
        si.hStdError = ::GetStdHandle(STD_ERROR_HANDLE);

        std::wstring cmd = L"\"" + exe + L"\"" + (args.empty() ? L"" : L" " + args);
        PROCESS_INFORMATION pi {};
        const BOOL ok = ::CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        ::CloseHandle(inRead);
        ::CloseHandle(outWrite);
        if (!ok) {
            ::CloseHandle(inWrite);
            ::CloseHandle(outRead);
            return false;
        }
        ::CloseHandle(pi.hThread);
        m_proc = pi.hProcess;
        m_in = inWrite;
        m_out = outRead;
        m_reader = std::thread([this] {
            std::string buf;
            char chunk[1024];
            DWORD got = 0;
            while (::ReadFile(m_out, chunk, sizeof chunk, &got, nullptr) && got > 0) {
                buf.append(chunk, got);
                for (;;) {
                    const std::size_t nl = buf.find('\n');
                    if (nl == std::string::npos)
                        break;
                    std::string line = buf.substr(0, nl);
                    if (!line.empty() && line.back() == '\r')
                        line.pop_back();
                    buf.erase(0, nl + 1);
                    const std::lock_guard lock(m_mu);
                    m_lines.push_back(std::move(line));
                }
            }
        });
        return true;
    }

    bool writeLine(const std::string& line)
    {
        if (!m_in)
            return false;
        const std::string data = line + "\n";
        DWORD put = 0;
        return ::WriteFile(m_in, data.data(), static_cast<DWORD>(data.size()), &put, nullptr) != 0;
    }

    std::optional<std::string> readLine(int timeoutMs = 4000)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline) {
            {
                const std::lock_guard lock(m_mu);
                if (!m_lines.empty()) {
                    std::string s = std::move(m_lines.front());
                    m_lines.pop_front();
                    return s;
                }
            }
            ::Sleep(10);
        }
        return std::nullopt;
    }

    DWORD waitExit(int timeoutMs = 4000)
    {
        if (!m_proc)
            return 0;
        if (m_in) {
            ::CloseHandle(m_in);
            m_in = nullptr;
        }
        if (::WaitForSingleObject(m_proc, static_cast<DWORD>(timeoutMs)) == WAIT_TIMEOUT)
            ::TerminateProcess(m_proc, 1);
        DWORD code = 0;
        ::GetExitCodeProcess(m_proc, &code);
        close();
        return code;
    }

    void close()
    {
        if (m_in) {
            ::CloseHandle(m_in);
            m_in = nullptr;
        }
        if (m_proc) {
            if (::WaitForSingleObject(m_proc, 500) == WAIT_TIMEOUT)
                ::TerminateProcess(m_proc, 1);
            ::CloseHandle(m_proc);
            m_proc = nullptr;
        }
        if (m_reader.joinable())
            m_reader.join();
        if (m_out) {
            ::CloseHandle(m_out);
            m_out = nullptr;
        }
    }

private:
    HANDLE m_proc = nullptr;
    HANDLE m_in = nullptr;
    HANDLE m_out = nullptr;
    std::mutex m_mu;
    std::deque<std::string> m_lines;
    std::thread m_reader;
};

HWND hwndFromJson(const QJsonObject& obj, const QString& key)
{
    return reinterpret_cast<HWND>(static_cast<std::uintptr_t>(obj.value(key).toInteger()));
}

} // namespace

class WindowFindTest : public QObject {
    Q_OBJECT

private slots:
    void manifestAndTrilingualPick()
    {
        QFile f(QString::fromUtf8(WINSHUN_WINDOWFIND_MANIFEST));
        QVERIFY2(f.open(QIODevice::ReadOnly), "failed to open package/plugin.json");
        QString err;
        const auto parsed = ws::plugin::Manifest::parse(f.readAll(), &err);
        QVERIFY2(parsed.has_value(), qPrintable(err));

        const ws::plugin::Manifest& m = *parsed;
        QCOMPARE(m.id, u"winshun.window-find"_s);
        QCOMPARE(m.name.pick(u"zh"_s), u"窗内定位"_s);
        QCOMPARE(m.name.pick(u"en"_s), u"Find in window"_s);
        QCOMPARE(m.name.pick(u"ru"_s), u"Поиск в окне"_s);
        QCOMPARE(m.name.pick(u"ru_RU"_s), u"Поиск в окне"_s);
        QVERIFY(!m.description.pick(u"ru"_s).isEmpty());
        QVERIFY(!m.commands.isEmpty());
        QCOMPARE(m.commands[0].title.pick(u"ru"_s), u"Поиск в окне"_s);
        QVERIFY(m.commands[0].keywords.contains(u"окно"_s));
        QVERIFY(m.settings.size() >= 4);
        for (const auto& s : m.settings) {
            QVERIFY(!s.title.pick(u"zh"_s).isEmpty());
            QVERIFY(!s.title.pick(u"en"_s).isEmpty());
            QVERIFY(!s.title.pick(u"ru"_s).isEmpty());
            if (s.key == u"exclude"_s) {
                const auto defExcluded = parseExcludedPrograms(s.defaultValue.toString().toStdWString());
                QVERIFY(isExcludedProgram(L"Everything.exe", defExcluded));
                QVERIFY(isExcludedProgram(L"dopus.exe", defExcluded));
                QVERIFY(isExcludedProgram(L"Ditto.exe", defExcluded));
            }
        }

        // Backwards compatibility: a plugin without "ru" falls back to English for Russian locale.
        ws::plugin::Text enZh {u"中文名"_s, u"English Name"_s, {}};
        QCOMPARE(enZh.pick(u"ru"_s), u"English Name"_s);
        QCOMPARE(enZh.pick(u"en"_s), u"English Name"_s);
        QCOMPARE(enZh.pick(u"zh"_s), u"中文名"_s);

        // Plugin gallery index.json preserves optional "ru" text alongside zh/en.
        const QByteArray idxJson = QByteArrayLiteral(R"({
            "schema": 1,
            "generated": "2026-12-17T00:00:00Z",
            "plugins": [{
                "id": "winshun.window-find",
                "name": {"zh": "窗内定位", "en": "Find in window", "ru": "Поиск в окне"},
                "description": {"zh": "窗内搜索", "en": "Find in window", "ru": "Быстрый поиск элементов"},
                "version": "1.0.0",
                "url": "https://example.com/winshun.window-find.wsplugin",
                "size": 1234,
                "sha256": "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
            }]
        })");
        QString gErr;
        const auto idx = ws::plugin::gallery::parse(idxJson, u"https://example.com/index.json"_s, &gErr);
        QVERIFY2(idx.has_value(), qPrintable(gErr));
        const auto* gItem = idx->find(u"winshun.window-find"_s);
        QVERIFY(gItem != nullptr);
        QCOMPARE(gItem->name.pick(u"ru"_s), u"Поиск в окне"_s);
        QCOMPARE(gItem->description.pick(u"ru"_s), u"Быстрый поиск элементов"_s);
    }

    void sharedDetailsAndStableLimit()
    {
        std::vector<Target> targets(500, Target {.name = L"项目", .detail = L"工作资料"});
        targets[200].detail = L"存档";
        targets[499].name = L"计划";
        const auto rows = filterTargets(targets, L"项目 工作", Filter::All, 300);
        QCOMPARE(rows.size(), std::size_t(300));
        QCOMPARE(rows.back().targetIndex, std::size_t(300));
        QCOMPARE(rows.back().nameSpans.front(), (Span {0, 2}));
        QCOMPARE(rows.back().detailSpans.front(), (Span {0, 2}));
        const auto changed = filterTargets(targets, L"存档");
        QCOMPARE(changed.size(), std::size_t(1));
        QCOMPARE(changed.front().targetIndex, std::size_t(200));
    }
    void pinyinAndFuzzyMatching()
    {
        std::vector<Target> targets;
        targets.push_back(Target {.id = 0, .kind = Kind::ListItem, .name = L"双击", .detail = L"双击"});
        targets.push_back(Target {.id = 1, .kind = Kind::ListItem, .name = L"长按", .detail = L"右键单击"});
        targets.push_back(Target {.id = 2, .kind = Kind::ListItem, .name = L"本地 Intranet", .detail = L"安全"});
        targets.push_back(Target {.id = 3, .kind = Kind::ListItem, .name = L"受信任的站点", .detail = L"安全"});
        targets.push_back(Target {.id = 4, .kind = Kind::Tab, .name = L"高级", .detail = L""});
        targets.push_back(Target {.id = 5, .kind = Kind::Button, .name = L"自定义级别", .detail = L"安全"});
        targets.push_back(Target {.id = 6, .kind = Kind::CheckBox, .name = L"启用保护模式", .detail = L"安全"});
        targets.push_back(Target {.id = 7, .kind = Kind::Input, .name = L"代理服务器地址", .detail = L"连接"});

        // Pinyin initials: "sj" -> "双击" (screenshot 1)
        {
            const auto hits = filterTargets(targets, L"sj");
            QVERIFY(!hits.empty());
            QCOMPARE(hits[0].targetIndex, std::size_t {0});
            QVERIFY(!hits[0].nameSpans.empty());
            QCOMPARE(hits[0].nameSpans[0], (Span {0, 2}));
        }

        // Pinyin initials: "bd" -> "本地 Intranet" (screenshot 2)
        {
            const auto hits = filterTargets(targets, L"bd");
            QVERIFY(!hits.empty());
            QCOMPARE(hits[0].targetIndex, std::size_t {2});
            QCOMPARE(hits[0].nameSpans[0], (Span {0, 2}));
        }

        // Multi-term AND across Chinese pinyin + English substring ("bd intra")
        {
            const auto hits = filterTargets(targets, L"bd intra");
            QCOMPARE(hits.size(), std::size_t {1});
            QCOMPARE(hits[0].targetIndex, std::size_t {2});
            QCOMPARE(hits[0].nameSpans.size(), std::size_t {2});
        }

        // Sub-column detail match ("yjdj" -> "右键单击" on row 1 "长按")
        {
            const auto yjdj = filterTargets(targets, L"yjdj");
            QCOMPARE(yjdj.size(), std::size_t {1});
            QCOMPARE(yjdj[0].targetIndex, std::size_t {1});
            QVERIFY(!yjdj[0].detailSpans.empty());

            const auto yj = filterTargets(targets, L"yj");
            QVERIFY(std::ranges::any_of(yj, [](const Match& m) { return m.targetIndex == 1 && !m.detailSpans.empty(); }));
        }

        // Single-letter pinyin initial ("g" -> "高级")
        {
            const auto hits = filterTargets(targets, L"g");
            QVERIFY(std::ranges::any_of(hits, [](const Match& m) { return m.targetIndex == 4; }));
        }

        // Category filters (@tab, @btn, @开关, @输入)
        {
            const auto tabs = filterTargets(targets, L"@tab gj");
            QCOMPARE(tabs.size(), std::size_t {1});
            QCOMPARE(tabs[0].targetIndex, std::size_t {4});

            const auto btns = filterTargets(targets, L"@按钮 zdy");
            QCOMPARE(btns.size(), std::size_t {1});
            QCOMPARE(btns[0].targetIndex, std::size_t {5});

            const auto toggles = filterTargets(targets, L"@开关");
            QCOMPARE(toggles.size(), std::size_t {1});
            QCOMPARE(toggles[0].targetIndex, std::size_t {6});

            const auto inputs = filterTargets(targets, L"@输入 dl");
            QCOMPARE(inputs.size(), std::size_t {1});
            QCOMPARE(inputs[0].targetIndex, std::size_t {7});
        }

        // Fuzzy subsequence ("intnet" -> "本地 Intranet")
        {
            const auto hits = filterTargets(targets, L"intnet");
            QVERIFY(!hits.empty());
            QCOMPARE(hits[0].targetIndex, std::size_t {2});
        }
    }

    void russianAndEuropeanUnicodeMatching()
    {
        std::vector<Target> targets;
        targets.push_back(Target {.id = 0, .kind = Kind::Tab, .name = L"Безопасность", .detail = L"Свойства браузера"});
        targets.push_back(Target {.id = 1, .kind = Kind::ListItem, .name = L"Ёмкость диска", .detail = L"Система"});
        targets.push_back(Target {.id = 2, .kind = Kind::ListItem, .name = L"Приёмник сигнала", .detail = L"Устройства"});
        targets.push_back(Target {.id = 3, .kind = Kind::ListItem, .name = L"Файл журнала", .detail = L"Система"});
        targets.push_back(Target {.id = 4, .kind = Kind::CheckBox, .name = L"Безопасность сети", .detail = L"Брандмауэр"});
        targets.push_back(Target {.id = 5, .kind = Kind::Input, .name = L"Адрес прокси", .detail = L"Сеть"});
        targets.push_back(Target {.id = 6, .kind = Kind::Button, .name = L"Журнал событий", .detail = L"Диагностика"});
        // European diacritics & ligatures
        targets.push_back(Target {.id = 7, .kind = Kind::ListItem, .name = L"Übersicht", .detail = L"Einstellungen"});
        targets.push_back(Target {.id = 8, .kind = Kind::Button, .name = L"Préférences", .detail = L"Édition"});
        targets.push_back(Target {.id = 9, .kind = Kind::ListItem, .name = L"Español", .detail = L"Idioma"});
        targets.push_back(Target {.id = 10, .kind = Kind::ListItem, .name = L"Łódź", .detail = L"Polska"});
        targets.push_back(Target {.id = 11, .kind = Kind::ListItem, .name = L"Straße", .detail = L"Adresse"});

        // Cyrillic case-insensitive prefix ("безоп" and uppercase "БЕЗОП")
        {
            const auto hits = filterTargets(targets, L"безоп");
            QCOMPARE(hits.size(), std::size_t {2});
            QCOMPARE(hits[0].targetIndex, std::size_t {0});
            QCOMPARE(hits[0].nameSpans[0], (Span {0, 5}));

            const auto upper = filterTargets(targets, L"ЖУР");
            QVERIFY(!upper.empty());
            QCOMPARE(upper[0].targetIndex, std::size_t {6});
            QCOMPARE(upper[0].nameSpans[0], (Span {0, 3}));
        }

        // Russian ё <-> е equivalence in both directions
        {
            const auto eToYo = filterTargets(targets, L"емк");
            QVERIFY(!eToYo.empty());
            QCOMPARE(eToYo[0].targetIndex, std::size_t {1});
            QCOMPARE(eToYo[0].nameSpans[0], (Span {0, 3}));

            const auto midYo = filterTargets(targets, L"прием");
            QCOMPARE(midYo.size(), std::size_t {1});
            QCOMPARE(midYo[0].targetIndex, std::size_t {2});
            QCOMPARE(midYo[0].nameSpans[0], (Span {0, 5}));

            const auto yoQuery = filterTargets(targets, L"ёмк");
            QVERIFY(!yoQuery.empty());
            QCOMPARE(yoQuery[0].targetIndex, std::size_t {1});
        }

        // Cyrillic 'й' MUST remain distinct from 'и' (do NOT NFD-decompose Cyrillic!).
        {
            const auto wrongI = filterTargets(targets, L"фаи");
            QVERIFY(wrongI.empty());

            const auto rightShortI = filterTargets(targets, L"фай");
            QCOMPARE(rightShortI.size(), std::size_t {1});
            QCOMPARE(rightShortI[0].targetIndex, std::size_t {3});
            QCOMPARE(rightShortI[0].nameSpans[0], (Span {0, 3}));
        }

        // Cyrillic word-boundary fuzzy ("бс" -> "Безопасность сети")
        {
            const auto fuzzy = filterTargets(targets, L"бс");
            QVERIFY(!fuzzy.empty());
            QCOMPARE(fuzzy[0].targetIndex, std::size_t {4});
        }

        // Russian category filters (@вкладки, @перекл, @поля, @кнопки)
        {
            QCOMPARE(filterTargets(targets, L"@вкладки").size(), std::size_t {1});
            QCOMPARE(filterTargets(targets, L"@вкладки")[0].targetIndex, std::size_t {0});

            QCOMPARE(filterTargets(targets, L"@перекл").size(), std::size_t {1});
            QCOMPARE(filterTargets(targets, L"@перекл")[0].targetIndex, std::size_t {4});

            const auto fields = filterTargets(targets, L"@поля прокс");
            QCOMPARE(fields.size(), std::size_t {1});
            QCOMPARE(fields[0].targetIndex, std::size_t {5});

            const auto btns = filterTargets(targets, L"@кнопки журн");
            QCOMPARE(btns.size(), std::size_t {1});
            QCOMPARE(btns[0].targetIndex, std::size_t {6});
        }

        // European diacritics & ligature folding with exact original UTF-16 spans
        {
            const auto de = filterTargets(targets, L"uber");
            QCOMPARE(de.size(), std::size_t {1});
            QCOMPARE(de[0].targetIndex, std::size_t {7});
            QCOMPARE(de[0].nameSpans[0], (Span {0, 4}));

            const auto fr = filterTargets(targets, L"pref");
            QCOMPARE(fr.size(), std::size_t {1});
            QCOMPARE(fr[0].targetIndex, std::size_t {8});
            QCOMPARE(fr[0].nameSpans[0], (Span {0, 4}));

            const auto es = filterTargets(targets, L"espanol");
            QCOMPARE(es.size(), std::size_t {1});
            QCOMPARE(es[0].targetIndex, std::size_t {9});
            QCOMPARE(es[0].nameSpans[0], (Span {0, 7}));

            const auto pl = filterTargets(targets, L"lodz");
            QCOMPARE(pl.size(), std::size_t {1});
            QCOMPARE(pl[0].targetIndex, std::size_t {10});
            QCOMPARE(pl[0].nameSpans[0], (Span {0, 4}));

            // "strasse" (7 chars) maps back to "Straße" (6 UTF-16 code units!)
            const auto sz = filterTargets(targets, L"strasse");
            QCOMPARE(sz.size(), std::size_t {1});
            QCOMPARE(sz[0].targetIndex, std::size_t {11});
            QCOMPARE(sz[0].nameSpans[0], (Span {0, 6}));
        }
    }

    void rulesActionsAndPlacement()
    {
        // Safe action semantics: list/tree primary never sends Enter to close #32770 dialogs.
        QCOMPARE(actionFor(Kind::ListItem, false), Action::SelectAndClose);
        QCOMPARE(actionFor(Kind::ListItem, true), Action::ActivateItem);
        QCOMPARE(actionFor(Kind::TreeItem, false), Action::SelectAndClose);
        QCOMPARE(actionFor(Kind::TreeItem, true), Action::ActivateItem);
        QCOMPARE(actionFor(Kind::Tab, false), Action::SelectTab);
        QCOMPARE(actionFor(Kind::Button, false), Action::Invoke);
        QCOMPARE(actionFor(Kind::CheckBox, false), Action::Toggle);
        QCOMPARE(actionFor(Kind::Input, false), Action::FocusControl);

        // Localized kind labels & locale mapping.
        QCOMPARE(langFromLocale("zh_CN"), Lang::Zh);
        QCOMPARE(langFromLocale("en-US"), Lang::En);
        QCOMPARE(langFromLocale("ru"), Lang::Ru);
        QCOMPARE(langFromLocale("ru_RU"), Lang::Ru);
        QCOMPARE(std::wstring(kindLabel(Kind::Input, Lang::Zh)), std::wstring(L"输入框"));
        QCOMPARE(std::wstring(kindLabel(Kind::Input, Lang::En)), std::wstring(L"Input"));
        QCOMPARE(std::wstring(kindLabel(Kind::Input, Lang::Ru)), std::wstring(L"Поле"));

        // Classic list classes vs text inputs vs WinShun-core surfaces.
        QVERIFY(isClassicListClass(L"SysListView32"));
        QVERIFY(isClassicListClass(L"SysTreeView32"));
        QVERIFY(isClassicListClass(L"ListBox"));
        QVERIFY(!isClassicListClass(L"Edit"));
        QVERIFY(isTextInputClass(L"Edit"));
        QVERIFY(isTextInputClass(L"ComboLBox"));
        QVERIFY(isCoreManagedTopClass(L"CabinetWClass"));
        QVERIFY(isCoreManagedTopClass(L"Progman"));
        QVERIFY(isCoreManagedAncestorClass(L"SHELLDLL_DefView"));

        // Program exclusion list.
        const auto excluded = parseExcludedPrograms(L"Everything.exe; TOTALCMD64.EXE, dopus");
        QVERIFY(isExcludedProgram(L"C:\\Program Files\\Everything\\Everything.exe", excluded));
        QVERIFY(isExcludedProgram(L"dopus.exe", excluded));
        QVERIFY(!isExcludedProgram(L"rundll32.exe", excluded));

        // Integrity check never flags invalid PID or our own process as higher-integrity.
        QVERIFY(!FocusWatch::isHigherIntegrity(0));
        QVERIFY(!FocusWatch::isHigherIntegrity(::GetCurrentProcessId()));

        // International key triggers: OEM keys allowed into ToUnicodeEx, verified by isTypingText().
        QVERIFY(mayStartListTyping('S', true, false, false));
        QVERIFY(mayStartListTyping('1', true, false, false));
        QVERIFY(mayStartListTyping(VK_OEM_1, true, false, false));      // RU Ж / DE Ü / FR M
        QVERIFY(mayStartListTyping(VK_OEM_3, true, false, false));      // RU Ё / DE Ö
        QVERIFY(mayStartListTyping(VK_OEM_COMMA, true, false, false));  // RU Б
        QVERIFY(mayStartListTyping(VK_OEM_PERIOD, true, false, false)); // RU Ю
        QVERIFY(!mayStartListTyping('S', false, false, false));         // release
        QVERIFY(!mayStartListTyping('S', true, true, false));           // Ctrl/Alt/Win chord
        QVERIFY(!mayStartListTyping('S', true, false, true));           // mouse button down
        QVERIFY(!mayStartListTyping(VK_SPACE, true, false, false));
        QVERIFY(!mayStartListTyping(VK_RETURN, true, false, false));

        QVERIFY(isTypingText(L"s"));
        QVERIFY(isTypingText(L"5"));
        QVERIFY(isTypingText(L"ж"));
        QVERIFY(isTypingText(L"ё"));
        QVERIFY(isTypingText(L"ü"));
        QVERIFY(isTypingText(L"ł"));
        QVERIFY(!isTypingText(L";"));
        QVERIFY(!isTypingText(L","));
        QVERIFY(!isTypingText(L"."));
        QVERIFY(!isTypingText(L"-"));
        QVERIFY(!isTypingText(L" "));
        QVERIFY(!isTypingText(L""));

        // Popup placement clamping.
        const RECT work {0, 0, 1920, 1040};
        const RECT anchor {100, 200, 600, 500};
        const RECT win {80, 120, 640, 560};
        const RECT below = computePopupRect(Mode::Control, anchor, win, work, 436, 200);
        QVERIFY(below.top >= anchor.bottom);
        QVERIFY(below.right <= work.right && below.bottom <= work.bottom);

        // Anchor near bottom of screen flips inside/above anchor bottom, staying in work area.
        const RECT lowAnchor {100, 700, 600, 1020};
        const RECT flipped = computePopupRect(Mode::Control, lowAnchor, win, work, 436, 220);
        QVERIFY(flipped.bottom <= work.bottom);
        QVERIFY(flipped.top >= work.top);

        // Window mode centers horizontally over the target window.
        const RECT centered = computePopupRect(Mode::Window, anchor, win, work, 512, 260);
        QCOMPARE((centered.left + centered.right) / 2, (win.left + win.right) / 2);

        // Clip rect.
        const RECT clipped = clipTargetRect(RECT {10, 5, 100, 40}, RECT {0, 20, 200, 200});
        QCOMPARE(clipped.top, 20);
        QCOMPARE(clipped.bottom, 40);
        const RECT outOfView = clipTargetRect(RECT {10, 5, 100, 15}, RECT {0, 20, 200, 200});
        QCOMPARE(outOfView.right, 0);

        // ARGB color parsing.
        QCOMPARE(parseArgb("#0078D4"), std::uint32_t {0xFF0078D4});
        QCOMPARE(parseArgb("#80112233"), std::uint32_t {0x80112233});
        QCOMPARE(parseArgb("invalid"), std::uint32_t {0});
    }

    void popupLayoutAndVisualSnapshots()
    {
        const QString previewDir = qEnvironmentVariable("WINSHUN_RENDER_PREVIEW_DIR");
        if (!previewDir.isEmpty())
            QDir().mkpath(previewDir);

        struct LocaleCase {
            Lang lang;
            const char* tag;
            std::wstring winQuery;
            std::wstring ctrlQuery;
            std::vector<Target> winTargets;
            std::vector<Target> ctrlTargets;
        };

        const std::vector<LocaleCase> cases = {
            {
                Lang::Zh,
                "zh",
                L"安全",
                L"bd",
                {
                    Target {.id = 0, .kind = Kind::Tab, .name = L"安全", .detail = L"Internet 属性", .selected = true},
                    Target {.id = 1, .kind = Kind::ListItem, .name = L"本地 Intranet", .detail = L"安全区域"},
                    Target {.id = 2, .kind = Kind::Button, .name = L"自定义级别", .detail = L"安全", .shortcut = L"Alt+C"},
                    Target {.id = 3, .kind = Kind::CheckBox, .name = L"启用保护模式", .detail = L"安全", .checked = true, .hasToggle = true},
                    Target {.id = 4, .kind = Kind::CheckBox, .name = L"自动检测设置", .detail = L"连接", .checked = false, .hasToggle = true},
                    Target {.id = 5, .kind = Kind::Input, .name = L"代理服务器地址", .detail = L"局域网设置"},
                    Target {.id = 6, .kind = Kind::Tab, .name = L"高级", .detail = L"Internet 属性"},
                    Target {.id = 7, .kind = Kind::Button, .name = L"重置所有区域为默认级别", .detail = L"安全"},
                },
                {
                    Target {.id = 0, .kind = Kind::ListItem, .name = L"Internet", .selected = true},
                    Target {.id = 1, .kind = Kind::ListItem, .name = L"本地 Intranet"},
                    Target {.id = 2, .kind = Kind::ListItem, .name = L"受信任的站点"},
                    Target {.id = 3, .kind = Kind::ListItem, .name = L"受限制的站点"},
                },
            },
            {
                Lang::En,
                "en",
                L"sec",
                L"loc",
                {
                    Target {.id = 0, .kind = Kind::Tab, .name = L"Security", .detail = L"Internet Properties", .selected = true},
                    Target {.id = 1, .kind = Kind::ListItem, .name = L"Local Intranet", .detail = L"Security zones"},
                    Target {.id = 2, .kind = Kind::Button, .name = L"Custom level…", .detail = L"Security", .shortcut = L"Alt+C"},
                    Target {.id = 3, .kind = Kind::CheckBox, .name = L"Enable Protected Mode", .detail = L"Security", .checked = true, .hasToggle = true},
                    Target {.id = 4, .kind = Kind::CheckBox, .name = L"Automatically detect settings", .detail = L"Connections", .checked = false, .hasToggle = true},
                    Target {.id = 5, .kind = Kind::Input, .name = L"Proxy server address", .detail = L"LAN Settings"},
                    Target {.id = 6, .kind = Kind::Tab, .name = L"Advanced", .detail = L"Internet Properties"},
                    Target {.id = 7, .kind = Kind::Button, .name = L"Reset all zones to default level", .detail = L"Security"},
                },
                {
                    Target {.id = 0, .kind = Kind::ListItem, .name = L"Internet", .selected = true},
                    Target {.id = 1, .kind = Kind::ListItem, .name = L"Local Intranet"},
                    Target {.id = 2, .kind = Kind::ListItem, .name = L"Trusted sites"},
                    Target {.id = 3, .kind = Kind::ListItem, .name = L"Restricted sites"},
                },
            },
            {
                Lang::Ru,
                "ru",
                L"безоп",
                L"локал",
                {
                    Target {.id = 0, .kind = Kind::Tab, .name = L"Безопасность", .detail = L"Свойства браузера", .selected = true},
                    Target {.id = 1, .kind = Kind::ListItem, .name = L"Локальная интрасеть", .detail = L"Зоны безопасности"},
                    Target {.id = 2, .kind = Kind::Button, .name = L"Другой уровень…", .detail = L"Безопасность", .shortcut = L"Alt+Д"},
                    Target {.id = 3, .kind = Kind::CheckBox, .name = L"Включить защищённый режим", .detail = L"Безопасность", .checked = true, .hasToggle = true},
                    Target {.id = 4, .kind = Kind::CheckBox, .name = L"Автоматическое определение параметров", .detail = L"Подключения", .checked = false, .hasToggle = true},
                    Target {.id = 5, .kind = Kind::Input, .name = L"Адрес прокси-сервера", .detail = L"Настройка сети"},
                    Target {.id = 6, .kind = Kind::Tab, .name = L"Дополнительно", .detail = L"Свойства браузера"},
                    Target {.id = 7, .kind = Kind::Button, .name = L"Сбросить все зоны на уровень по умолчанию", .detail = L"Безопасность"},
                },
                {
                    Target {.id = 0, .kind = Kind::ListItem, .name = L"Интернет", .selected = true},
                    Target {.id = 1, .kind = Kind::ListItem, .name = L"Локальная интрасеть"},
                    Target {.id = 2, .kind = Kind::ListItem, .name = L"Надёжные сайты"},
                    Target {.id = 3, .kind = Kind::ListItem, .name = L"Опасные сайты"},
                },
            },
        };

        for (const LocaleCase& lc : cases) {
            for (const bool dark : {false, true}) {
                for (const UINT dpi : {UINT(96), UINT(144)}) {
                    // Window mode with all 6 filter categories (empty query shows all rows & all chips).
                    PopupSnapshot snap;
                    snap.look.dark = dark;
                    snap.look.lang = lc.lang;
                    snap.dpi = dpi;
                    snap.mode = Mode::Window;
                    snap.targets = lc.winTargets;
                    snap.matches = filterTargets(lc.winTargets, L"");
                    snap.selectedRow = 0;

                    const RenderedImage img = renderPopupSnapshot(snap);
                    QVERIFY(img.width > 300 && img.height > 150);
                    QCOMPARE(img.bgra.size(), static_cast<std::size_t>(img.width) * static_cast<std::size_t>(img.height) * 4u);
                    QVERIFY(img.modePillRect.right < img.editRect.left);
                    QVERIFY((img.editRect.right - img.editRect.left) >= static_cast<int>(120 * dpi / 96));

                    // All 6 filter chips (All + List + Tab + Button + Toggle + Input) MUST fit inside the popup!
                    QCOMPARE(img.chipRects.size(), std::size_t {6});
                    for (std::size_t i = 0; i < img.chipRects.size(); ++i) {
                        QVERIFY(img.chipRects[i].left >= 0);
                        QVERIFY2(img.chipRects[i].right <= img.width,
                            qPrintable(QStringLiteral("chip %1 overflowed in %2 @ %3 dpi").arg(i).arg(lc.tag).arg(dpi)));
                        if (i > 0)
                            QVERIFY(img.chipRects[i - 1].right < img.chipRects[i].left);
                    }

                    if (!previewDir.isEmpty()) {
                        const QImage qimg(img.bgra.data(), img.width, img.height, img.width * 4, QImage::Format_ARGB32);
                        const QString name = QStringLiteral("%1/window_%2_%3_%4.png")
                                                 .arg(previewDir, QString::fromLatin1(lc.tag), dark ? u"dark"_s : u"light"_s)
                                                 .arg(dpi == 144 ? 150 : 100);
                        QVERIFY(qimg.save(name));
                    }

                    // Filtered Window mode + Control mode previews at 150% DPI.
                    if (!previewDir.isEmpty() && dpi == 144) {
                        PopupSnapshot qSnap = snap;
                        qSnap.query = lc.winQuery;
                        qSnap.matches = filterTargets(lc.winTargets, lc.winQuery);
                        const RenderedImage qImg = renderPopupSnapshot(qSnap);
                        QVERIFY(qImg.width > 0);
                        const QImage qImgQt(qImg.bgra.data(), qImg.width, qImg.height, qImg.width * 4, QImage::Format_ARGB32);
                        QVERIFY(qImgQt.save(QStringLiteral("%1/query_%2_%3_150.png")
                                                .arg(previewDir, QString::fromLatin1(lc.tag), dark ? u"dark"_s : u"light"_s)));

                        PopupSnapshot cSnap;
                        cSnap.look.dark = dark;
                        cSnap.look.lang = lc.lang;
                        cSnap.dpi = dpi;
                        cSnap.mode = Mode::Control;
                        cSnap.query = lc.ctrlQuery;
                        cSnap.targets = lc.ctrlTargets;
                        cSnap.matches = filterTargets(lc.ctrlTargets, lc.ctrlQuery);
                        const RenderedImage cImg = renderPopupSnapshot(cSnap);
                        QVERIFY(cImg.width > 0);
                        const QImage cImgQt(cImg.bgra.data(), cImg.width, cImg.height, cImg.width * 4, QImage::Format_ARGB32);
                        QVERIFY(cImgQt.save(QStringLiteral("%1/control_%2_%3_150.png")
                                                .arg(previewDir, QString::fromLatin1(lc.tag), dark ? u"dark"_s : u"light"_s)));
                    }
                }

                // Elevated-window notice (UIPI degradation) must render distinctly with zero clipping/truncation
                // across all 3 languages, both themes, both popup widths, and 100% / 150% / 175% DPI.
                for (const UINT dpi : {UINT(96), UINT(144), UINT(168)}) {
                    for (const Mode mode : {Mode::Window, Mode::Control}) {
                        PopupSnapshot eSnap;
                        eSnap.look.dark = dark;
                        eSnap.look.lang = lc.lang;
                        eSnap.dpi = dpi;
                        eSnap.mode = mode;
                        eSnap.elevatedBlocked = true;

                        const RenderedImage eImg = renderPopupSnapshot(eSnap);
                        QVERIFY(eImg.width > 300 && eImg.height > 100);
                        QVERIFY2(!eImg.emptyTextClipped,
                            qPrintable(QStringLiteral("elevated notice clipped in %1 mode=%2 @ %3 dpi")
                                           .arg(lc.tag).arg(static_cast<int>(mode)).arg(dpi)));

                        PopupSnapshot plainEmpty = eSnap;
                        plainEmpty.elevatedBlocked = false;
                        const RenderedImage pImg = renderPopupSnapshot(plainEmpty);
                        QVERIFY2(!pImg.emptyTextClipped,
                            qPrintable(QStringLiteral("empty notice clipped in %1 mode=%2 @ %3 dpi")
                                           .arg(lc.tag).arg(static_cast<int>(mode)).arg(dpi)));
                        QVERIFY(eImg.bgra != pImg.bgra);

                        if (!previewDir.isEmpty() && mode == Mode::Window && (dpi == 96 || dpi == 144 || dpi == 168)) {
                            const QImage eImgQt(eImg.bgra.data(), eImg.width, eImg.height, eImg.width * 4, QImage::Format_ARGB32);
                            const int pct = dpi == 168 ? 175 : (dpi == 144 ? 150 : 100);
                            QVERIFY(eImgQt.save(QStringLiteral("%1/elevated_%2_%3_%4.png")
                                                    .arg(previewDir, QString::fromLatin1(lc.tag), dark ? u"dark"_s : u"light"_s)
                                                    .arg(pct)));
                        }
                        if (!previewDir.isEmpty() && mode == Mode::Control && dpi == 144) {
                            const QImage eImgQt(eImg.bgra.data(), eImg.width, eImg.height, eImg.width * 4, QImage::Format_ARGB32);
                            QVERIFY(eImgQt.save(QStringLiteral("%1/elevated_narrow_%2_%3_150.png")
                                                    .arg(previewDir, QString::fromLatin1(lc.tag), dark ? u"dark"_s : u"light"_s)));
                        }
                    }
                }
            }
        }
    }

    void crossProcessWin32AndUiaControls()
    {
        wchar_t selfPath[MAX_PATH * 4] {};
        ::GetModuleFileNameW(nullptr, selfPath, static_cast<DWORD>(std::size(selfPath)));

        PipeChild fixture;
        QVERIFY2(fixture.start(selfPath, L"--window-fixture"), "fixture child failed to start");
        auto stopFixture = qScopeGuard([&] {
            fixture.writeLine("quit");
            fixture.waitExit();
        });

        const auto headerLine = fixture.readLine(5000);
        QVERIFY2(headerLine.has_value(), "fixture did not report window handles");
        const QJsonObject handles = QJsonDocument::fromJson(QByteArray::fromStdString(*headerLine)).object();
        const HWND root = hwndFromJson(handles, u"root"_s);
        const HWND lv = hwndFromJson(handles, u"lv"_s);
        const HWND lb = hwndFromJson(handles, u"lb"_s);
        const HWND tv = hwndFromJson(handles, u"tv"_s);
        QVERIFY(root && ::IsWindow(root));
        QVERIFY(lv && lb && tv);

        const auto queryStatus = [&]() -> QJsonObject {
            fixture.writeLine("status");
            const auto line = fixture.readLine(3000);
            return line ? QJsonDocument::fromJson(QByteArray::fromStdString(*line)).object() : QJsonObject {};
        };

        // Run UIA client calls on a dedicated MTA thread (matching UiaWorker in production).
        bool testFailed = false;
        QByteArray failureMsg;
        std::thread uiaThread([&] {
            UiaSession session;
            if (!session.ensureReady()) {
                testFailed = true;
                failureMsg = "UiaSession::ensureReady failed";
                return;
            }

            // 1. Multi-column SysListView32 scan (ZH pinyin + RU Cyrillic & ё/е sub-column) + live select.
            {
                const ScanResult scan = session.scanControl(root, lv, 1);
                if (scan.failed || scan.targets.size() != 4) {
                    testFailed = true;
                    failureMsg = QByteArray("lv scan failed, count=") + QByteArray::number(static_cast<int>(scan.targets.size()));
                    return;
                }
                const auto sj = filterTargets(scan.targets, L"sj");
                if (sj.empty() || scan.targets[sj[0].targetIndex].name != L"双击") {
                    testFailed = true;
                    failureMsg = "lv sj mismatch";
                    return;
                }
                const auto yj = filterTargets(scan.targets, L"yj");
                if (yj.empty() || scan.targets[yj[0].targetIndex].name != L"长按") {
                    testFailed = true;
                    failureMsg = "lv yj sub-column mismatch";
                    return;
                }
                // Russian 'е' matches sub-column "Ёмкость диска" on row 3 ("Журнал событий").
                const auto ruSub = filterTargets(scan.targets, L"емк");
                if (ruSub.empty() || scan.targets[ruSub[0].targetIndex].name != L"Журнал событий") {
                    testFailed = true;
                    failureMsg = "lv Russian yo/e sub-column mismatch";
                    return;
                }

                session.previewItem(1, ruSub[0].targetIndex, true);
                const QJsonObject st = queryStatus();
                if (st.value(u"lvSel"_s).toInt() != 3 || st.value(u"lvChanges"_s).toInt() < 1) {
                    testFailed = true;
                    failureMsg = "lv select failed: " + QJsonDocument(st).toJson(QJsonDocument::Compact);
                    return;
                }
            }

            // 2. Classic ListBox scan: ZH pinyin "bd" + Russian "локал" -> "Локальная сеть" + LBN_SELCHANGE.
            {
                const ScanResult scan = session.scanControl(root, lb, 2);
                if (scan.failed || scan.targets.size() != 5) {
                    testFailed = true;
                    failureMsg = "lb scan failed";
                    return;
                }
                const auto bd = filterTargets(scan.targets, L"bd");
                if (bd.size() != 1 || scan.targets[bd[0].targetIndex].name != L"本地 Intranet") {
                    testFailed = true;
                    failureMsg = "lb bd mismatch";
                    return;
                }
                const auto ruLb = filterTargets(scan.targets, L"локал");
                if (ruLb.size() != 1 || scan.targets[ruLb[0].targetIndex].name != L"Локальная сеть") {
                    testFailed = true;
                    failureMsg = "lb Russian match failed";
                    return;
                }

                session.previewItem(2, ruLb[0].targetIndex, true);
                const QJsonObject st = queryStatus();
                if (st.value(u"lbSel"_s).toInt() != 4 || st.value(u"lbChanges"_s).toInt() < 1) {
                    testFailed = true;
                    failureMsg = "lb select failed: " + QJsonDocument(st).toJson(QJsonDocument::Compact);
                    return;
                }
            }

            // 3. Classic SysTreeView32 scan, pinyin "wl" -> "网络和共享", live select.
            {
                const ScanResult scan = session.scanControl(root, tv, 3);
                if (scan.failed || scan.targets.size() < 3) {
                    testFailed = true;
                    failureMsg = "tv scan failed";
                    return;
                }
                const auto wl = filterTargets(scan.targets, L"wl");
                if (wl.empty() || scan.targets[wl[0].targetIndex].name != L"网络和共享") {
                    testFailed = true;
                    failureMsg = "tv wl mismatch";
                    return;
                }

                session.previewItem(3, wl[0].targetIndex, true);
                const QJsonObject st = queryStatus();
                if (st.value(u"tvText"_s).toString() != u"网络和共享"_s) {
                    testFailed = true;
                    failureMsg = "tv select failed: " + QJsonDocument(st).toJson(QJsonDocument::Compact);
                    return;
                }
            }

            // 4. Full window scan: discover tabs, button, checkbox, AND Russian labeled Edit input.
            {
                const ScanResult scan = session.scanWindow(root, lv, 4);
                if (scan.failed || scan.targets.empty()) {
                    testFailed = true;
                    failureMsg = "window scan failed or empty";
                    return;
                }
                std::wstring dump;
                for (const Target& t : scan.targets)
                    dump += L"[" + std::to_wstring(static_cast<int>(t.kind)) + L":" + t.name + L"] ";
                const QByteArray dumpUtf8 = QString::fromStdWString(dump).toUtf8();

                // Button "自定义级别" -> Invoke increments click count.
                const auto btnHits = filterTargets(scan.targets, L"@btn zdy");
                if (btnHits.empty() || !session.executeItem(4, btnHits[0].targetIndex, false).ok) {
                    testFailed = true;
                    failureMsg = "button invoke failed; targets=" + dumpUtf8;
                    return;
                }

                // CheckBox "启用保护模式" -> Toggle flips check state to true.
                const auto chkHits = filterTargets(scan.targets, L"@toggle qybh");
                if (chkHits.empty() || !session.executeItem(4, chkHits[0].targetIndex, false).ok) {
                    testFailed = true;
                    failureMsg = "checkbox toggle failed; targets=" + dumpUtf8;
                    return;
                }

                // Tab "高级" -> SelectTab switches active tab index to 2.
                const auto tabHits = filterTargets(scan.targets, L"@tab gj");
                if (tabHits.empty() || !session.executeItem(4, tabHits[0].targetIndex, false).ok) {
                    testFailed = true;
                    failureMsg = "tab select failed; targets=" + dumpUtf8;
                    return;
                }

                // Russian labeled Edit ("Адрес прокси:") discovered as Kind::Input via @поля!
                const auto editHits = filterTargets(scan.targets, L"@поля прокс");
                if (editHits.empty() || scan.targets[editHits[0].targetIndex].kind != Kind::Input) {
                    testFailed = true;
                    failureMsg = "Russian Edit input not discovered; targets=" + dumpUtf8;
                    return;
                }

                const QJsonObject st = queryStatus();
                if (st.value(u"btnClicks"_s).toInt() != 1 || !st.value(u"chkOn"_s).toBool()
                    || st.value(u"tabSel"_s).toInt() != 2) {
                    testFailed = true;
                    failureMsg = "window action state mismatch: " + QJsonDocument(st).toJson(QJsonDocument::Compact);
                    return;
                }
            }
            session.clear();
        });
        uiaThread.join();
        QVERIFY2(!testFailed, failureMsg.constData());

        // 5. HighlightMark shows over off-screen bounds and hides cleanly.
        {
            HighlightMark mark;
            mark.show(RECT {-11900, -11900, -11700, -11860}, root, 0xFF0078D4, true);
            QVERIFY(mark.visible());
            QVERIFY(mark.hwnd() != nullptr);
            mark.hide();
            QVERIFY(!mark.visible());
        }
    }

    void pluginJsonRpcLifecycle()
    {
        const std::wstring exe = QString::fromUtf8(WINSHUN_WINDOWFIND_EXE).toStdWString();

        struct RpcLocaleCase {
            QString locale;
            QString expectPause;
            QString expectResume;
        };
        const std::vector<RpcLocaleCase> locales = {
            {u"zh"_s, u"暂停"_s, u"恢复"_s},
            {u"en"_s, u"Pause"_s, u"Resume"_s},
            {u"ru"_s, u"Приостановить"_s, u"Возобновить"_s},
        };

        for (const RpcLocaleCase& lc : locales) {
            PipeChild plugin;
            QVERIFY2(plugin.start(exe, L""), "WinShunWindowFind.exe failed to start");

            const auto rpc = [&](const QJsonObject& req) -> QJsonObject {
                plugin.writeLine(QJsonDocument(req).toJson(QJsonDocument::Compact).toStdString());
                for (int tries = 0; tries < 10; ++tries) {
                    const auto line = plugin.readLine(4000);
                    if (!line)
                        return {};
                    const QJsonObject msg = QJsonDocument::fromJson(QByteArray::fromStdString(*line)).object();
                    if (msg.contains(u"id"_s))
                        return msg;
                }
                return {};
            };

            const QJsonObject init = rpc({
                {u"jsonrpc"_s, u"2.0"_s}, {u"id"_s, 1}, {u"method"_s, u"initialize"_s},
                {u"params"_s, QJsonObject {
                    {u"locale"_s, lc.locale}, {u"theme"_s, u"dark"_s},
                    {u"settings"_s, QJsonObject {{u"listTyping"_s, true}, {u"highlight"_s, true}, {u"hotkey"_s, u""_s}}},
                    {u"capabilities"_s, QJsonObject {{u"hostHotkeys"_s, false}}},
                }},
            });
            QCOMPARE(init.value(u"result"_s).toObject().value(u"name"_s).toString(), u"winshun.window-find"_s);

            const QJsonObject q1 = rpc({
                {u"jsonrpc"_s, u"2.0"_s}, {u"id"_s, 2}, {u"method"_s, u"query"_s},
                {u"params"_s, QJsonObject {{u"text"_s, u""_s}, {u"command"_s, u"window-find"_s}}},
            });
            bool sawPause = false;
            for (const QJsonValue& v : q1.value(u"result"_s).toObject().value(u"items"_s).toArray()) {
                if (v.toObject().value(u"id"_s).toString() == u"toggle-pause"_s)
                    sawPause = v.toObject().value(u"title"_s).toString().contains(lc.expectPause);
            }
            QVERIFY2(sawPause, qPrintable(u"missing localized pause row for "_s + lc.locale));

            const QJsonObject act = rpc({
                {u"jsonrpc"_s, u"2.0"_s}, {u"id"_s, 3}, {u"method"_s, u"action"_s},
                {u"params"_s, QJsonObject {
                    {u"action"_s, u"default"_s},
                    {u"item"_s, QJsonObject {{u"id"_s, u"toggle-pause"_s}}},
                }},
            });
            QVERIFY(!act.value(u"result"_s).toObject().value(u"effects"_s).toArray().isEmpty());

            const QJsonObject q2 = rpc({
                {u"jsonrpc"_s, u"2.0"_s}, {u"id"_s, 4}, {u"method"_s, u"query"_s},
                {u"params"_s, QJsonObject {{u"text"_s, u""_s}, {u"command"_s, u"window-find"_s}}},
            });
            bool sawResume = false;
            for (const QJsonValue& v : q2.value(u"result"_s).toObject().value(u"items"_s).toArray()) {
                if (v.toObject().value(u"id"_s).toString() == u"toggle-pause"_s)
                    sawResume = v.toObject().value(u"title"_s).toString().contains(lc.expectResume);
            }
            QVERIFY2(sawResume, qPrintable(u"missing localized resume row for "_s + lc.locale));

            const QJsonObject sd = rpc({{u"jsonrpc"_s, u"2.0"_s}, {u"id"_s, 5}, {u"method"_s, u"shutdown"_s}, {u"params"_s, QJsonObject {}}});
            QVERIFY(sd.contains(u"result"_s));
            QCOMPARE(plugin.waitExit(4000), DWORD {0});
        }
    }
};

int main(int argc, char* argv[])
{
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--window-fixture") == 0)
            return runWindowFixture();
    }
    ::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    QCoreApplication app(argc, argv);
    WindowFindTest tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "tst_windowfind.moc"
