#pragma once

#include "JournalBudget.h"
#include "platform/WindowEffects.h"

#include <QString>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

namespace ws {

enum class TriggerSource : std::uint8_t { DoubleTap, Hotkey, WinV, ClipboardHotkey, Tray, Command };
enum class TriggerWindow : std::uint8_t { Launcher, Clipboard };

// What each press that opens or closes a window of Win顺's came to, in the
// diagnostics journal as "trigger" (GitHub #111: "double Ctrl sometimes does
// nothing, or comes seconds late"). From the press to the window seen: how
// long the press waited for the GUI thread (queue_ms), what it did, whether
// Windows let the window to the front and how (front, front_ms), when it was
// on the screen (seen_ms), whether the memory had been handed back
// (IdleTrim) and how many pages came back meanwhile (faults; of a window
// that took a second or more, how many of them from the disk: hard_faults,
// which tells a wait for the disk from one for the graphics), whether the
// service's key helper is in use and the keyboard's Raw Input registration
// is in place. Nothing typed. For an ignored tap, the program's base name
// only, as in GameGuard's warning. Written once the window is seen, or
// the press is done with: never between the press and the window coming.
// The slow, refused and ignored ones are all kept, up to a limit an hour;
// the ordinary ones a few (JournalBudget). On the GUI thread.
class TriggerJournal {
public:
    using Source = TriggerSource;
    using Window = TriggerWindow;

    // A double tap's listener: own (this process's Raw Input), helper (the
    // service's), own-backup (this process's, the helper's word late); and
    // from the press until that listener told of it.
    struct Told {
        const char* from = "own";
        std::int64_t listenerMs = 0;
        // Its first press seemed this long, held up by a program's slow
        // hook (DoubleTapDetector::queuedMs, GitHub #111); else 0.
        std::int64_t queuedMs = 0;
        // The last keys seen as it was told (KeyListener::Tap::keys):
        // modifiers by name, any other only as "key".
        std::string keys;
        // The input clock from the first press to the second release.
        // Older helpers may only report the release (#893).
        std::optional<std::uint32_t> spanMs;
    };
    struct Context {
        bool helper = false; // the service's key helper tells of double taps
        bool trimmed = false; // IdleTrim handed the memory back since the last opening
        int hotMb = -1; // the pages read back ahead for it (HotPages), MB; 0: none recorded yet
        std::int64_t idleSec = -1; // seconds since this window was last used; -1 on the first opening
        const char* rawInput = "off"; // ok, none, other, unknown; off without double tap
        // The process's hard page faults at the press (memory::hardFaults),
        // once another thread has read them: -1 until then. Null: not asked.
        std::shared_ptr<std::atomic<std::int64_t>> hardFaultsAtPress;
        std::optional<Told> told; // double taps only
    };

    // A press got to the GUI thread; `pressedAt` on the 64-bit tick clock.
    // One whose window is still coming waits on for it (a press queued
    // behind it, decided before that window is up); any other still open,
    // and one that waited since the press before, are written first.
    void begin(Source source, std::uint64_t pressedAt, const Context& context);
    // What it came to: show, hide, panel, raise, dialog-bar, clipboard-back,
    // clipboard-stays (ignored: below). With `coming`, written once that
    // window is seen (or after the next press but one, or end()).
    void decided(const char* action, std::optional<Window> coming = {});
    // GameGuard's reason, and the facts it went by (k... below): written now.
    static constexpr std::uint8_t kCovers = 1, kExclusive = 2, kHidden = 4, kConfined = 8, kCaptured = 16, kTyping = 32;
    void ignored(const char* reason, std::uint8_t facts, const QString& program);
    void front(win::Front how, double ms);
    // Synchronous GUI show setup finished (showLauncher / showClipboard).
    void showDone();
    // FrameReveal::arm() invoked for `window` (results/layout ready, waiting on render thread).
    void armed(Window window);
    void seen(Window window, bool timedOut = false);
    void end(); // written now, if still open
    bool open() const noexcept { return m_entry.has_value(); }

private:
    struct Entry;
    void write(const Entry& entry);

    struct Entry {
        Source source = Source::DoubleTap;
        std::uint64_t pressedAt = 0;
        std::uint64_t receivedAt = 0;
        Context context;
        const char* action = nullptr;
        const char* ignored = nullptr;
        QString ignoredOver;
        std::uint8_t facts = 0;
        std::optional<Window> coming;
        std::optional<win::Front> front;
        double frontMs = 0;
        std::optional<std::uint64_t> showDoneAt;
        std::optional<std::uint64_t> armedAt;
        std::optional<std::uint64_t> seenAt;
        bool timedOut = false;
        std::uint32_t faults = 0; // the process's count at the press
        std::size_t privateBytes = 0; // private working set at the press (0 if unavailable)
        std::size_t workingBytes = 0; // total working set at the press (shared DLLs + private)
    };
    std::optional<Entry> m_entry;
    std::optional<Entry> m_waiting; // decided, its window still coming, a later press begun
    diagnostics::JournalBudget m_budget;
};

} // namespace ws
