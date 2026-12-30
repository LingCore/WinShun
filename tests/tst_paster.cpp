#include "platform/Paster.h"

#include <QtTest>
#include <chrono>
#include <commctrl.h>
#include <thread>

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

        // #917: the clipboard's actual defaults. A target which can process
        // one character at a time must not receive a burst, even for a short
        // entry. Both halves of a supplementary character still go together.
        static std::vector<UINT> batchSizes;
        batchSizes.clear();
        const auto fakeSend = [](UINT count, LPINPUT, int) -> UINT {
            batchSizes.push_back(count);
            return count;
        };
        std::atomic<bool> cancel {false};
        const paste::TypeResult res = paste::sendTypedText(nullptr, sample, cancel, fakeSend);
        QCOMPARE(res.outcome, paste::TypeResult::Outcome::Done);
        QCOMPARE(res.charsTyped, std::size_t(6));
        QCOMPARE(res.charsTotal, std::size_t(6));
        QCOMPARE(batchSizes, (std::vector<UINT> {2, 2, 2, 2, 4}));

        // Cancellation stops before sending any keystrokes.
        cancel.store(true);
        batchSizes.clear();
        const paste::TypeResult stopped = paste::sendTypedText(nullptr, L"hello", cancel, fakeSend);
        QCOMPARE(stopped.outcome, paste::TypeResult::Outcome::Cancelled);
        QCOMPARE(stopped.charsTyped, std::size_t(0));
        QVERIFY(batchSizes.empty());
    }

    void slowReceiverKeepsRepeatedKeys()
    {
        // Model an input bridge that accepts the whole SendInput call but
        // forwards at most one key press every 10 ms. No clipboard involved.
        using namespace std::chrono_literals;
        using Clock = std::chrono::steady_clock;
        static Clock::time_point ready;
        static std::wstring received;
        const auto bridge = [](UINT count, LPINPUT events, int) -> UINT {
            const auto now = Clock::now();
            for (UINT i = 0; i < count; ++i) {
                const auto& key = events[i].ki;
                if (!(key.dwFlags & KEYEVENTF_KEYUP) && key.wVk != VK_SHIFT && now >= ready) {
                    received.push_back(key.wVk ? key.wVk : key.wScan);
                    ready = now + 10ms;
                }
            }
            return count;
        };
        const std::wstring digits = L"11223344556677889900";
        const std::atomic<bool> cancel {false};
        for (const bool password : {false, true}) {
            ::SendMessageW(m_edit, EM_SETPASSWORDCHAR, password ? L'*' : 0, 0);
            ready = {};
            received.clear();
            const auto start = Clock::now();
            const auto result = paste::sendTypedText(m_root, digits, cancel, bridge);
            QVERIFY(result);
            QCOMPARE(result.usedVirtualKeys, password);
            qInfo("slow receiver (%s): %zu/%zu in %lld ms", password ? "password" : "plain", received.size(),
                digits.size(), std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
            QCOMPARE(received, digits);
        }
    }

    void cancelAfterShiftDoesNotTypeIntoAnotherWindow()
    {
        // During the pause after pressing Shift, the user can cancel or
        // switch windows. Release Shift without sending the pending letter.
        static std::atomic<bool> cancel;
        static std::vector<WORD> keys;
        cancel = false;
        keys.clear();
        const auto stop = [](UINT count, LPINPUT inputs, int) -> UINT {
            for (UINT i = 0; i < count; ++i)
                keys.push_back(inputs[i].ki.wVk);
            cancel = true;
            return count;
        };
        const auto* letters = (::GetKeyState(VK_CAPITAL) & 1) ? L"aA" : L"Aa";
        const auto result = paste::sendTypedText(nullptr, letters, cancel, stop, paste::TypeMode::VirtualKeys);
        QCOMPARE(result.outcome, paste::TypeResult::Outcome::Cancelled);
        QCOMPARE(result.charsTyped, std::size_t(0));
        QCOMPARE(keys, (std::vector<WORD> {VK_SHIFT, VK_SHIFT}));
    }

    // GitHub #864: safe password controls like QQ's TSSafeEdit subclass an
    // ES_PASSWORD Edit and ignore/drop VK_PACKET (KEYEVENTF_UNICODE).
    // Simulated typing into a password field must deliver real virtual-key
    // strokes instead of VK_PACKET so the full password arrives intact, while
    // ordinary edits stay on KEYEVENTF_UNICODE to bypass Chinese IMEs.
    void passwordFieldDetectionAndVirtualKeyStrokes()
    {
        // Ordinary Edit is not a password field.
        QVERIFY(!paste::focusedControlIsPassword(m_root));
        QVERIFY(!paste::focusedControlIsPassword(nullptr));

        // Edit with EM_SETPASSWORDCHAR set dynamically is detected.
        ::SendMessageW(m_edit, EM_SETPASSWORDCHAR, L'*', 0);
        QVERIFY(paste::focusedControlIsPassword(m_root));
        ::SendMessageW(m_edit, EM_SETPASSWORDCHAR, 0, 0);
        QVERIFY(!paste::focusedControlIsPassword(m_root));

        // Virtual-key stroke building on current layout: letters, digits, Caps Lock inversion,
        // CRLF/Tab, and non-ASCII/emoji fallback to KEYEVENTF_UNICODE (vk == 0).
        const HKL layout = ::GetKeyboardLayout(0);
        const auto off = paste::buildVirtualKeyStrokes(L"Aa1!\r\n\t中\U0001F600", layout, false);
        QCOMPARE(off.size(), std::size_t(9)); // A, a, 1, !, Return, Tab, 中, high, low
        QCOMPARE(off[0].vk, WORD('A'));
        QVERIFY(off[0].shift);
        QVERIFY(off[0].scan != 0);
        QCOMPARE(off[1].vk, WORD('A'));
        QVERIFY(!off[1].shift);
        QCOMPARE(off[2].vk, WORD('1'));
        QVERIFY(!off[2].shift);
        QVERIFY(off[3].vk != 0);
        QCOMPARE(off[4].vk, WORD(VK_RETURN));
        QCOMPARE(off[5].vk, WORD(VK_TAB));
        QCOMPARE(off[6].vk, WORD(0));
        QCOMPARE(off[6].scan, WORD(L'中'));
        QCOMPARE(off[7].vk, WORD(0));
        QCOMPARE(off[7].scan, WORD(0xD83D));
        QCOMPARE(off[8].vk, WORD(0));
        QCOMPARE(off[8].scan, WORD(0xDE00));

        // Caps Lock ON inverts Shift for ASCII letters only (digits/symbols keep their shift).
        const auto on = paste::buildVirtualKeyStrokes(L"Aa1!", layout, true);
        QCOMPARE(on.size(), std::size_t(4));
        QCOMPARE(on[0].vk, WORD('A'));
        QVERIFY(!on[0].shift);
        QCOMPARE(on[1].vk, WORD('A'));
        QVERIFY(on[1].shift);
        QCOMPARE(on[2].shift, off[2].shift);
        QCOMPARE(on[3].shift, off[3].shift);

        // VirtualKeys delivery holds Shift across consecutive shifted keys, releases it
        // cleanly before unshifted / Unicode fallback, keeps surrogate pairs atomic,
        // and always releases Shift when cancelled mid-sequence.
        static std::vector<INPUT> recorded;
        static std::vector<UINT> batches;
        static std::atomic<bool>* cancelPtr = nullptr;
        static int cancelAfterCalls = 0;
        static int calls = 0;
        recorded.clear();
        batches.clear();
        cancelPtr = nullptr;
        cancelAfterCalls = 0;
        calls = 0;
        const auto fakeSend = [](UINT count, LPINPUT inputs, int) -> UINT {
            ++calls;
            batches.push_back(count);
            for (UINT i = 0; i < count; ++i)
                recorded.push_back(inputs[i]);
            if (cancelPtr && cancelAfterCalls > 0 && calls >= cancelAfterCalls)
                cancelPtr->store(true, std::memory_order_relaxed);
            return count;
        };
        std::atomic<bool> cancel {false};
        const paste::TypeResult res = paste::sendTypedText(
            nullptr, L"ABa\U0001F600", cancel, fakeSend, paste::TypeMode::VirtualKeys);
        QCOMPARE(res.outcome, paste::TypeResult::Outcome::Done);
        QVERIFY(res.usedVirtualKeys);
        QCOMPARE(res.charsTyped, std::size_t(5)); // A, B, a, high, low
        // Last batch is the 4-INPUT surrogate pair.
        QCOMPARE(batches.back(), UINT(4));
        // Shift down count equals Shift up count (balanced, never left stuck).
        int shiftDowns = 0, shiftUps = 0;
        for (const INPUT& in : recorded) {
            if (in.ki.wVk == VK_SHIFT)
                (in.ki.dwFlags & KEYEVENTF_KEYUP) ? ++shiftUps : ++shiftDowns;
        }
        QCOMPARE(shiftDowns, shiftUps);
        QCOMPARE(shiftDowns, 1); // held across A and B, released once before 'a'

        // Cancelling right after Shift down + 'A' still releases Shift cleanly.
        recorded.clear();
        batches.clear();
        cancel.store(false);
        cancelPtr = &cancel;
        cancelAfterCalls = 2; // 1: Shift down, 2: 'A' down+up -> cancel before 'B'
        calls = 0;
        const paste::TypeResult cancelledRes = paste::sendTypedText(
            nullptr, L"ABC", cancel, fakeSend, paste::TypeMode::VirtualKeys);
        cancelPtr = nullptr;
        QCOMPARE(cancelledRes.outcome, paste::TypeResult::Outcome::Cancelled);
        shiftDowns = shiftUps = 0;
        for (const INPUT& in : recorded) {
            if (in.ki.wVk == VK_SHIFT)
                (in.ki.dwFlags & KEYEVENTF_KEYUP) ? ++shiftUps : ++shiftDowns;
        }
        QCOMPARE(shiftDowns, shiftUps);
        QVERIFY(shiftDowns >= 1);
    }

    void passwordFieldReceivesTypedTextWithoutVkPacket()
    {
        struct Filter {
            int packetDropped = 0;
            static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ctx)
            {
                auto* self = reinterpret_cast<Filter*>(ctx);
                if ((message == WM_KEYDOWN || message == WM_KEYUP) && w == VK_PACKET) {
                    ++self->packetDropped;
                    return 0; // simulate TSSafeEdit ignoring VK_PACKET
                }
                return ::DefSubclassProc(hwnd, message, w, l);
            }
        } filter;

        const HWND pwdEdit = ::CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL,
            12, 80, 320, 30, m_root, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        QVERIFY(pwdEdit);
        QVERIFY(::SetWindowSubclass(pwdEdit, Filter::proc, 3, reinterpret_cast<DWORD_PTR>(&filter)));
        ::SetFocus(pwdEdit);
        QTRY_VERIFY_WITH_TIMEOUT(::GetFocus() == pwdEdit, 1000);
        QVERIFY(paste::focusedControlIsPassword(m_root));

        const std::wstring password = L"Ab1!Cd2@";
        std::atomic<bool> cancel {false};
        paste::TypeResult res {};
        std::atomic<bool> finished {false};
        std::jthread worker([&] {
            res = paste::sendTypedText(m_root, password, cancel);
            finished.store(true, std::memory_order_release);
        });
        QTRY_VERIFY_WITH_TIMEOUT(finished.load(std::memory_order_acquire), 3000);
        worker.join();
        QCOMPARE(res.outcome, paste::TypeResult::Outcome::Done);
        QVERIFY(res.usedVirtualKeys);
        QCOMPARE(res.charsTyped, password.size());

        QTRY_VERIFY_WITH_TIMEOUT([&] {
            wchar_t buf[64] {};
            ::GetWindowTextW(pwdEdit, buf, 64);
            return std::wstring_view(buf) == password;
        }(), 1500);
        QCOMPARE(filter.packetDropped, 0);
        ::RemoveWindowSubclass(pwdEdit, Filter::proc, 3);
        ::DestroyWindow(pwdEdit);

        // Ordinary Edit keeps KEYEVENTF_UNICODE so active Chinese IMEs are bypassed.
        ::SetFocus(m_edit);
        QTRY_VERIFY_WITH_TIMEOUT(::GetFocus() == m_edit, 1000);
        ::SendMessageW(m_edit, EM_SETSEL, 0, -1);
        paste::TypeResult normalRes {};
        finished.store(false, std::memory_order_release);
        const std::wstring normal = L"ok123重复重复00Aa!!中\U0001F600";
        std::jthread worker2([&] {
            normalRes = paste::sendTypedText(m_root, normal, cancel);
            finished.store(true, std::memory_order_release);
        });
        QTRY_VERIFY_WITH_TIMEOUT(finished.load(std::memory_order_acquire), 3000);
        worker2.join();
        QCOMPARE(normalRes.outcome, paste::TypeResult::Outcome::Done);
        QVERIFY(!normalRes.usedVirtualKeys);
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            wchar_t buf[64] {};
            ::GetWindowTextW(m_edit, buf, 64);
            return std::wstring_view(buf) == normal;
        }(), 1500);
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
