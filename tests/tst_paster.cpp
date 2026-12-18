#include "platform/Paster.h"

#include <QtTest>
#include <commctrl.h>

using namespace ws;

class PasterTest : public QObject {
    Q_OBJECT
    HWND m_root = nullptr;
    HWND m_edit = nullptr;
    HWND m_previous = nullptr;
    int m_pastes = 0;
    int m_keys = 0;
    int m_deactivated = 0;
    int m_activated = 0;
    HWND m_frontInstead = nullptr; // what took the front as the root lost it

    static LRESULT CALLBACK rootProc(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR context)
    {
        auto* self = reinterpret_cast<PasterTest*>(context);
        if (message == WM_ACTIVATE) {
            ++(LOWORD(w) == WA_INACTIVE ? self->m_deactivated : self->m_activated);
            if (LOWORD(w) == WA_INACTIVE)
                self->m_frontInstead = reinterpret_cast<HWND>(l);
        }
        return ::DefSubclassProc(hwnd, message, w, l);
    }

    static LRESULT CALLBACK editProc(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR context)
    {
        auto* self = reinterpret_cast<PasterTest*>(context);
        if (message == WM_KEYDOWN && w == 'V' && (::GetKeyState(VK_CONTROL) & 0x8000)) {
            ++self->m_keys;
            return 0; // don't read or change the user's clipboard
        }
        if (message == WM_PASTE) {
            ++self->m_pastes;
            // Exercise the real Edit's selection/replacement, without touching
            // the desktop clipboard. Only the source bytes are a fixture.
            ::SendMessageW(hwnd, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L"pasted"));
            return 0;
        }
        return ::DefSubclassProc(hwnd, message, w, l);
    }
    static UINT WINAPI refused(UINT, LPINPUT, int) { ::SetLastError(ERROR_ACCESS_DENIED); return 0; }
    static UINT WINAPI partial(UINT, LPINPUT, int) { return 1; }

private slots:
    void init()
    {
        m_previous = ::GetForegroundWindow();
        m_root = ::CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"WinShun paste regression",
            WS_OVERLAPPEDWINDOW, 80, 80, 360, 160, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(m_root);
        m_edit = ::CreateWindowExW(0, L"EDIT", L"before selected after", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            12, 12, 320, 60, m_root, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(m_edit);
        QVERIFY(::SetWindowSubclass(m_edit, editProc, 1, reinterpret_cast<DWORD_PTR>(this)));
        ::ShowWindow(m_root, SW_SHOWNORMAL);
        ::SetForegroundWindow(m_root);
        ::SetFocus(m_edit);
        if (!QTest::qWaitFor([this] { return paste::isForeground(m_root); }, 1000))
            QSKIP("Windows keeps the program the user works with in front");
        ::SendMessageW(m_edit, EM_SETSEL, 7, 15);
        m_pastes = m_keys = 0;
    }
    void cleanup()
    {
        if (m_root) ::DestroyWindow(m_root);
        if (::IsWindow(m_previous)) ::SetForegroundWindow(m_previous);
        m_root = m_edit = nullptr;
    }
    void refusedKeysUseEditPasteOnce()
    {
        const auto result = paste::sendPasteKeys(m_root, nullptr, refused);
        QCOMPARE(result.method, paste::Result::Method::EditMessage);
        QCOMPARE(result.sent, UINT(0));
        QCOMPARE(result.error, DWORD(ERROR_ACCESS_DENIED));
        QCOMPARE(m_pastes, 1);
        wchar_t text[80] {};
        ::GetWindowTextW(m_edit, text, 80);
        QCOMPARE(QString::fromWCharArray(text), QStringLiteral("before pasted after"));
    }
    void partialSendNeverRepeatsPaste()
    {
        const auto result = paste::sendPasteKeys(m_root, nullptr, partial);
        QVERIFY(!result);
        QCOMPARE(result.sent, UINT(1));
        QCOMPARE(m_pastes, 0);
    }
    void readonlyAndUnknownControlsDoNotReceiveFallback()
    {
        ::SendMessageW(m_edit, EM_SETREADONLY, TRUE, 0);
        QVERIFY(!paste::sendPasteKeys(m_root, nullptr, refused));
        QCOMPARE(m_pastes, 0);
        ::SetFocus(m_root);
        QVERIFY(!paste::sendPasteKeys(m_root, nullptr, refused));
        QVERIFY(!paste::sendPasteKeys(nullptr, nullptr, refused));
    }
    void realKeysReachFocusedEdit()
    {
        const auto result = paste::sendPasteKeys(m_root);
        QCOMPARE(result.method, paste::Result::Method::Keys);
        QTRY_COMPARE_WITH_TIMEOUT(m_keys, 1, 1000);
        QTRY_COMPARE_WITH_TIMEOUT(m_pastes, 1, 1000); // Edit translates Ctrl+V to WM_PASTE
    }
    // GitHub #432: by the program's file name, any case; nothing else.
    void programsThatReadTheClipboardOnActivation()
    {
        QVERIFY(paste::readsClipboardOnActivation(std::wstring_view(L"Photoshop.exe")));
        QVERIFY(paste::readsClipboardOnActivation(std::wstring_view(L"PHOTOSHOP.EXE")));
        QVERIFY(paste::readsClipboardOnActivation(std::wstring_view(L"Illustrator.exe")));
        QVERIFY(!paste::readsClipboardOnActivation(std::wstring_view(L"Photoshop")));
        QVERIFY(!paste::readsClipboardOnActivation(std::wstring_view(L"notepad.exe")));
        QVERIFY(!paste::readsClipboardOnActivation(std::wstring_view(L"")));
        QVERIFY(!paste::readsClipboardOnActivation(m_root)); // this test's own program
        QVERIFY(!paste::readsClipboardOnActivation(HWND(nullptr)));
    }
    // The window in front loses it and gets it back, once, and keeps its focus.
    // It loses it to the stand-in, which App knows is no other program in
    // front (the clipboard stays over it, GitHub #432).
    void reactivateGivesTheFrontBack()
    {
        QVERIFY(::SetWindowSubclass(m_root, rootProc, 2, reinterpret_cast<DWORD_PTR>(this)));
        m_deactivated = m_activated = 0;
        m_frontInstead = nullptr;
        QVERIFY(paste::reactivate(m_root));
        QTRY_VERIFY_WITH_TIMEOUT(paste::isForeground(m_root), 1000);
        QCOMPARE(m_deactivated, 1);
        QVERIFY(m_activated >= 1);
        QVERIFY(paste::isStandIn(m_frontInstead));
        QVERIFY(!paste::isStandIn(m_root));
        QVERIFY(!paste::isStandIn(nullptr));
        QVERIFY(::RemoveWindowSubclass(m_root, rootProc, 2));
        QVERIFY(!paste::reactivate(nullptr));
        // Its keys still reach it.
        ::SetFocus(m_edit);
        QCOMPARE(paste::sendPasteKeys(m_root).method, paste::Result::Method::Keys);
        QTRY_COMPARE_WITH_TIMEOUT(m_keys, 1, 1000);
    }

    // GitHub #624: simulated keyboard typing converts UTF-16 text into SendInput
    // keystroke pairs safely, preserves surrogate pairs across batch boundaries,
    // and respects cancellation.
    void buildAndSendTypedText()
    {
        // CRLF collapses to one VK_RETURN, Tab -> VK_TAB, control chars skipped, Unicode & emoji preserved.
        const std::wstring sample = L"A\r\n\t\x07中\U0001F600";
        const std::vector<INPUT> inputs = paste::buildTypeInputs(sample);
        // 'A' (1) + Return (1) + Tab (1) + '中' (1) + surrogate pair (2) = 6 code units -> 12 INPUTs
        QCOMPARE(inputs.size(), std::size_t(12));
        QCOMPARE(inputs[0].ki.dwFlags, DWORD(KEYEVENTF_UNICODE));
        QCOMPARE(inputs[0].ki.wScan, WORD(L'A'));
        QCOMPARE(inputs[1].ki.dwFlags, DWORD(KEYEVENTF_UNICODE | KEYEVENTF_KEYUP));
        QCOMPARE(inputs[2].ki.wVk, WORD(VK_RETURN));
        QCOMPARE(inputs[3].ki.wVk, WORD(VK_RETURN));
        QCOMPARE(inputs[3].ki.dwFlags, DWORD(KEYEVENTF_KEYUP));
        QCOMPARE(inputs[4].ki.wVk, WORD(VK_TAB));
        QCOMPARE(inputs[6].ki.wScan, WORD(L'中'));
        // Emoji U+1F600 -> UTF-16 surrogate pair 0xD83D 0xDE00
        QCOMPARE(inputs[8].ki.wScan, WORD(0xD83D));
        QCOMPARE(inputs[10].ki.wScan, WORD(0xDE00));

        // Batching keeps surrogate pair intact in the same SendInput batch.
        static std::vector<UINT> batchSizes;
        batchSizes.clear();
        const auto fakeSend = [](UINT count, LPINPUT, int) -> UINT {
            batchSizes.push_back(count);
            return count;
        };
        std::atomic<bool> cancel {false};
        // batchChars=1: 'A' (2), '\r\n' (2), '\t' (2), '中' (2), emoji pair stays together (4).
        const paste::TypeResult res = paste::sendTypedText(nullptr, sample, cancel, fakeSend, 1, 0);
        QCOMPARE(res.outcome, paste::TypeResult::Outcome::Done);
        QCOMPARE(res.charsTyped, std::size_t(6));
        QCOMPARE(res.charsTotal, std::size_t(6));
        QCOMPARE(batchSizes, (std::vector<UINT> {2, 2, 2, 2, 4}));

        // Cancellation stops before sending any keystrokes.
        cancel.store(true);
        batchSizes.clear();
        const paste::TypeResult stopped = paste::sendTypedText(nullptr, L"hello", cancel, fakeSend, 2, 0);
        QCOMPARE(stopped.outcome, paste::TypeResult::Outcome::Cancelled);
        QCOMPARE(stopped.charsTyped, std::size_t(0));
        QVERIFY(batchSizes.empty());
    }

    // Custom Shift+Insert list causes sendPasteKeys to emit Shift+Insert
    // for the current executable's window (GitHub #771).
    void customShiftInsertAppSendsShiftInsert()
    {
        static std::vector<WORD> sentVks;
        sentVks.clear();
        const auto record = [](UINT count, LPINPUT inputs, int) -> UINT {
            for (UINT i = 0; i < count; ++i)
                sentVks.push_back(inputs[i].ki.wVk);
            return count;
        };
        const std::vector<std::wstring> custom {L"tst_paster.exe"};
        const auto result = paste::sendPasteKeys(m_root, nullptr, record, std::nullopt, custom);
        QCOMPARE(result.method, paste::Result::Method::Keys);
        QVERIFY(std::ranges::find(sentVks, WORD(VK_INSERT)) != sentVks.end());
        QVERIFY(std::ranges::find(sentVks, WORD('V')) == sentVks.end());
    }
};

QTEST_GUILESS_MAIN(PasterTest)
#include "tst_paster.moc"
