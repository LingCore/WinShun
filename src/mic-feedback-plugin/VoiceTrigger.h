// Ergonomic zero-hook global voice trigger for winshun.mic-feedback.
//
// Uses Windows Raw Input (RIDEV_INPUTSINK) rather than a permanent
// WH_KEYBOARD_LL hook so normal typing and games pay zero keystroke latency.
// Supports:
//   - Hold-to-Talk (Right Alt, Right Ctrl, CapsLock, F2, F9, Pause)
//   - Double-Tap Lock (Wispr Flow style hands-free mode)
//   - Combo-key guard (Alt+Tab, Alt+C, Ctrl+C never trigger recording)
//   - Active-only Esc cancellation via transient RegisterHotKey (unregistered
//     the moment recording/processing ends)
#pragma once

#include "Meter.h"

#include <cstdint>
#include <functional>
#include <memory>

namespace micfeedback {

enum class TriggerAction {
    None,
    StartHold,            // hold-to-talk dictation started
    StartLocked,          // hands-free locked dictation started (double-tap or custom hotkey)
    StartCommandHold,     // hold-to-talk voice command started (dedicated command key)
    StartCommandLocked,   // locked/custom-hotkey voice command started
    StopAndSubmit,        // finish recording and transcribe / run command
    Cancel,               // abort recording / processing immediately
    WrongAltHint,         // user held Left Alt while Right Alt is configured (or vice versa)
    ElevatedWindowBlocked,// non-elevated single-key trigger cannot hear keys in an elevated foreground app
};

// Pure C++ deterministic state machine (unit-tested in tst_micfeedback.cpp).
class TriggerStateMachine {
public:
    static constexpr std::uint64_t kHoldThresholdMs = 170;
    static constexpr std::uint64_t kCapsHoldThresholdMs = 230;
    static constexpr std::uint64_t kDoubleTapWindowMs = 360;
    static constexpr std::uint64_t kMaxShortTapMs = 260;

    void configure(TriggerKey key, bool doubleTapLock) noexcept;
    void reset() noexcept;

    // External notification that a recording/transcription pipeline ended
    // (e.g. error or timeout), returning trigger to idle.
    void setBusy(bool busy) noexcept { m_busy = busy; }
    bool isRecording() const noexcept { return m_state == State::RecordingHold || m_state == State::RecordingLocked; }
    bool isLocked() const noexcept { return m_state == State::RecordingLocked; }

    TriggerAction onTriggerDown(std::uint64_t nowMs) noexcept;
    TriggerAction onTriggerUp(std::uint64_t nowMs) noexcept;
    TriggerAction onOtherKeyDown(std::uint64_t nowMs) noexcept;
    TriggerAction onTick(std::uint64_t nowMs) noexcept;
    TriggerAction onEscape() noexcept;
    TriggerAction onCustomHotkey(std::uint64_t nowMs) noexcept;

private:
    enum class State {
        Idle,
        PendingHold,
        RecordingHold,
        RecordingLocked,
    };

    std::uint64_t holdThreshold() const noexcept
    {
        return m_key == TriggerKey::CapsLock ? kCapsHoldThresholdMs : kHoldThresholdMs;
    }

    TriggerKey m_key = TriggerKey::RightAlt;
    bool m_doubleTapLock = true;
    State m_state = State::Idle;
    bool m_keyDown = false;
    bool m_tainted = false; // another key pressed during current hold
    bool m_busy = false;
    std::uint64_t m_downMs = 0;
    std::uint64_t m_lastCleanTapUpMs = 0;
};

// Returns true if this plugin process itself is running with High+ integrity
// (i.e. elevated alongside an elevated WinShun host).
bool isSelfElevated() noexcept;

class VoiceTrigger {
public:
    using Callback = std::function<void(TriggerAction)>;

    explicit VoiceTrigger(Callback onAction);
    ~VoiceTrigger();
    VoiceTrigger(const VoiceTrigger&) = delete;
    VoiceTrigger& operator=(const VoiceTrigger&) = delete;

    // Enables or disables the Raw Input listener (disabled in pure Detect mode).
    void setEnabled(bool enabled, TriggerKey key, bool doubleTapLock, TriggerKey commandKey = TriggerKey::None);

    // Tells the trigger whether recording or transcription is active so it
    // registers/unregisters the transient Esc cancel hotkey accordingly.
    void setActiveSession(bool active);

    // Forwards custom combination hotkeys pressed via WinShun host.
    void triggerCustomHotkey();
    void triggerCustomCommandHotkey();

    // Resets internal trigger state back to Idle (e.g. when VAD auto-stop finishes
    // a hands-free locked session).
    void resetState();

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace micfeedback
