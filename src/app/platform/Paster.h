#pragma once

#include "PasteKeys.h"

#include <windows.h>

#include <atomic>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Pasting into another program the way the user would: bring its window back
// to the front and press its paste keys there (SendInput). Elevated programs
// get them only while Win顺 is elevated too (integrity::higherThanOurs).
namespace ws::paste {

// Whether Shift, Ctrl, Alt or a Windows key is held down right now. A paste
// waits for them: with Shift still down, Ctrl+V would arrive as Ctrl+Shift+V.
bool modifiersDown();

// The top-level window of `window`, if it is still there, shown, and neither
// one of Win顺's nor the taskbar; else nullptr.
HWND usableTarget(HWND window);

// Makes `target` the foreground window. Works while Win顺 is in front.
void activate(HWND target);
bool isForeground(HWND target);

// Programs that read the clipboard only as they come to the front, and
// paste what they read then: a copy put on the clipboard while one stays
// in front (the clipboard opened over it, its keys routed) is not what its
// Ctrl+V pastes (Photoshop, measured: GitHub #432; Windows' own Win+V
// history has the same trouble there). Illustrator imports the same way.
// By the name of the program's file, in any case.
bool readsClipboardOnActivation(std::wstring_view program) noexcept;
bool readsClipboardOnActivation(HWND target);

// For those: `target`, in front, loses the front to a window of Win顺's own
// that is never seen (1×1, off every screen, no taskbar button) and is given
// it straight back, as a click elsewhere and back would, so that it reads
// the clipboard again. It is in front again a moment later (asynchronously):
// wait for that before its paste keys. False when the front could not be
// taken (nothing changed then): `target` not in front, or Windows refused.
bool reactivate(HWND target);
// The window `target` loses the front to in reactivate(): no window to keep
// out of the way of, nor to close a menu over.
bool isStandIn(HWND window);

// A low-level hook of Win顺's own that the paste keys pass, in order with the
// user's keys (HoldWatch, the paste a hold ends with): the modifiers stay as
// the hand has them whatever it presses meanwhile (pastekeys::Guard).
class Guard {
public:
    virtual ~Guard() = default;
    // Right before `keys` go (the GUI thread). False: no hook to pass now.
    virtual bool watch(std::span<const pastekeys::Key> keys) = 0;
    // As they went: only the first `count` of them.
    virtual void went(std::size_t count) = 0;
};

// Executable basename of the process owning `target` (empty if unreadable).
std::wstring programNameOf(HWND target);
// Presses the paste keys of `target`: Ctrl+V, or Shift+Insert in the
// terminals that do not take Ctrl+V (Git Bash's mintty, PuTTY); past `guard`,
// if there is one (pastekeys::sequence).
struct Result {
    enum class Method { None, Keys, EditMessage };
    Method method = Method::None;
    UINT sent = 0;
    UINT requested = 0;
    DWORD error = ERROR_SUCCESS;
    explicit operator bool() const noexcept { return method != Method::None; }
};
using InputSender = decltype(&::SendInput);
Result sendPasteKeys(HWND target, Guard* guard = nullptr, InputSender send = &::SendInput,
    std::optional<DWORD> expectedClipboard = std::nullopt,
    std::span<const std::wstring> shiftInsertApps = {});

// Hard cap on simulated keyboard typing so accidentally triggering it on a huge
// log or document never locks up input delivery.
inline constexpr std::size_t kMaxTypedChars = 2000;

// Whether the focused control inside `target` is a password input (a Win32
// Edit/RichEdit with ES_PASSWORD or a password character, or a UIA element
// with IsPassword). Password fields disable the IME and often sit behind
// safe-input controls (such as QQ's TSSafeEdit) that drop KEYEVENTF_UNICODE
// (VK_PACKET) events; typing into them uses physical virtual-key strokes (#864).
bool focusedControlIsPassword(HWND target);

enum class TypeMode { Auto, Unicode, VirtualKeys };

struct TypeKeyStroke {
    WORD vk = 0;        // 0 => KEYEVENTF_UNICODE (UTF-16 code unit in `scan`)
    WORD scan = 0;      // hardware scan code when vk != 0; UTF-16 code unit when vk == 0
    bool shift = false; // VK_SHIFT required (only when vk != 0)
};

// Converts UTF-16 text into Win32 SendInput KEYEVENTF_UNICODE / VK_RETURN / VK_TAB
// keystroke pairs (CRLF collapsed to one Return; other control characters skipped).
std::vector<INPUT> buildTypeInputs(std::wstring_view text);

// Converts UTF-16 text into virtual-key + hardware scan-code strokes for `layout`,
// compensating for Caps Lock on ASCII letters and falling back to KEYEVENTF_UNICODE
// (vk == 0) for unmapped, Ctrl/Alt-chord, dead-key, or non-ASCII characters (#864).
std::vector<TypeKeyStroke> buildVirtualKeyStrokes(std::wstring_view text, HKL layout, bool capsLockOn);

struct TypeResult {
    enum class Outcome { Done, Cancelled, FocusLost, Failed };
    Outcome outcome = Outcome::Done;
    std::size_t charsTyped = 0;
    std::size_t charsTotal = 0;
    DWORD error = ERROR_SUCCESS;
    bool usedVirtualKeys = false;
    explicit operator bool() const noexcept { return outcome == Outcome::Done; }
};

// Types `text` into `target` via SendInput in small batches so remote desktops,
// VMs, and paste-disabled fields accept the characters reliably. Automatically
// switches to physical virtual-key strokes on password controls (#864), while
// keeping KEYEVENTF_UNICODE on ordinary fields so Chinese IMEs stay bypassed.
// Stops at once if `cancelled` becomes true, Escape is pressed, or focus leaves `target`.
TypeResult sendTypedText(HWND target, std::wstring_view text, const std::atomic<bool>& cancelled,
    InputSender send = &::SendInput, int batchChars = 12, int batchDelayMs = 10,
    TypeMode mode = TypeMode::Auto);

} // namespace ws::paste
