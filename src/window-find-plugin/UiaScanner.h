#pragma once

#include "Matcher.h"

#include <ole2.h> // before uiautomation.h under WIN32_LEAN_AND_MEAN
#include <uiautomation.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace winfind {

// Snapshot of a scanned control or window, holding live UIA element references
// on the COM/MTA worker thread so selection, bounds refresh, and activation stay fast.
struct ScanResult {
    std::uint64_t generation = 0;
    Mode mode = Mode::Window;
    HWND root = nullptr;
    HWND control = nullptr; // non-null in Mode::Control (or focused list if also known)
    RECT anchorBounds {};   // target control bounds (screen px)
    RECT windowBounds {};   // target top-level window bounds (screen px)
    std::wstring windowTitle;
    std::vector<Target> targets;
    bool truncated = false; // stopped at item/time cap
    bool skippedHuge = false;
    bool elevatedBlocked = false; // target runs at higher integrity level (UIPI)
    bool failed = false;
};

struct ActionOutcome {
    bool ok = false;
    bool restoreFocus = true; // whether caller should bring target root back to front
    RECT freshBounds {};
};

// Direct COM/UIA worker engine. All COM work runs in MTA (`COINIT_MULTITHREADED`)
// with bounded transaction timeouts so a hung third-party window never freezes
// the plugin UI or keyboard hook thread.
class UiaSession {
public:
    UiaSession();
    ~UiaSession();

    UiaSession(const UiaSession&) = delete;
    UiaSession& operator=(const UiaSession&) = delete;

    // Must be called on an initialized MTA thread (or via UiaWorker).
    bool ensureReady();

    // Synchronous scan of a single list/tree control (ListBox fast path or UIA).
    ScanResult scanControl(HWND root, HWND control, std::uint64_t generation, std::stop_token stop = {});

    // Synchronous bounded BFS scan of all interactive elements in `root`.
    ScanResult scanWindow(HWND root, HWND focusedControl, std::uint64_t generation, std::stop_token stop = {});

    // Live selection / hover preview on the latest scanned session.
    // Returns fresh clipped screen bounds of the item for HighlightMark.
    // When `applySelection` is true and the item is a list/tree item, selects and
    // scrolls it into view in the target window.
    std::optional<RECT> previewItem(std::uint64_t generation, std::size_t targetIndex, bool applySelection);

    // Execute the semantic action for `targetIndex` (select, activate, invoke, toggle, switch tab).
    ActionOutcome executeItem(std::uint64_t generation, std::size_t targetIndex, bool secondary);

    void clear();

private:
    struct LiveItem {
        Kind kind = Kind::Other;
        int listIndex = -1;
        RECT lastBounds {};
        Microsoft::WRL::ComPtr<IUIAutomationElement> element;
        Microsoft::WRL::ComPtr<IUIAutomationSelectionItemPattern> selection;
        Microsoft::WRL::ComPtr<IUIAutomationScrollItemPattern> scroll;
        Microsoft::WRL::ComPtr<IUIAutomationInvokePattern> invoke;
        Microsoft::WRL::ComPtr<IUIAutomationTogglePattern> toggle;
        Microsoft::WRL::ComPtr<IUIAutomationExpandCollapsePattern> expand;
        Microsoft::WRL::ComPtr<IUIAutomationLegacyIAccessiblePattern> legacy;
    };

    Microsoft::WRL::ComPtr<IUIAutomationCacheRequest> makeCacheRequest(bool includeChildren) const;
    RECT clipRectFor(HWND window, HWND control) const;
    RECT freshElementBounds(const LiveItem& item) const;

    Microsoft::WRL::ComPtr<IUIAutomation> m_uia;
    bool m_comOwned = false;

    // Active snapshot state (only accessed on the session's thread).
    std::uint64_t m_generation = 0;
    Mode m_mode = Mode::Window;
    HWND m_root = nullptr;
    HWND m_control = nullptr;
    bool m_isListBox = false;
    RECT m_uiaClip {}; // container bounds in UIA's own coordinate space
    std::vector<LiveItem> m_live;
};

// Dedicated MTA background thread wrapping UiaSession with generation cancellation.
class UiaWorker {
public:
    UiaWorker();
    ~UiaWorker();

    UiaWorker(const UiaWorker&) = delete;
    UiaWorker& operator=(const UiaWorker&) = delete;

    // Bump generation and cancel any pending scan.
    std::uint64_t nextGeneration();

    void scanControl(HWND root, HWND control, std::uint64_t generation, std::function<void(ScanResult)> done);
    void scanWindow(HWND root, HWND focusedControl, std::uint64_t generation, std::function<void(ScanResult)> done);
    void previewItem(std::uint64_t generation, std::size_t targetIndex, bool applySelection,
        std::function<void(std::uint64_t, std::optional<RECT>)> done);
    void executeItem(std::uint64_t generation, std::size_t targetIndex, bool secondary,
        std::function<void(std::uint64_t, ActionOutcome)> done);
    void clearSession();

private:
    void enqueue(std::function<void(UiaSession&, std::stop_token)> task);
    void run();

    std::atomic<std::uint64_t> m_generation {0};
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<std::function<void(UiaSession&, std::stop_token)>> m_tasks;
    std::stop_source m_stop;
    bool m_quit = false;
    std::thread m_thread;
};

} // namespace winfind
