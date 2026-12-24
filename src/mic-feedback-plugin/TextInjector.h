// Non-intrusive system-wide text injection for voice dictation:
// - SmartPaste: saves existing clipboard text, writes UTF-16 text tagged with
//   ExcludeClipboardContentFromMonitorProcessing & CanIncludeInClipboardHistory=0
//   (so neither WinShun clipboard history nor Windows Win+V is polluted),
//   sends Ctrl+V cleanly, and restores original clipboard text afterward.
// - UnicodeType: sends UTF-16 characters directly via SendInput (Shift+Enter
//   for newlines so chat apps do not send prematurely).
// - Detects elevated foreground windows (UIPI) and falls back cleanly to
//   clipboard copy with an explicit status result.
#pragma once

#include "Meter.h"

#include <string>

namespace micfeedback {

enum class InjectOutcome {
    Injected,       // text injected cleanly into foreground window
    CopiedElevated, // foreground window runs elevated: copied to clipboard for manual Ctrl+V
    Failed,         // empty or clipboard/SendInput failure
};

// Injects `utf8Text` into the current foreground window using `method`.
InjectOutcome injectDictatedText(const std::string& utf8Text, InjectMethod method);

// Returns the executable base name (UTF-8, e.g. "WeChat.exe") of the current
// foreground window for app-aware formatting, or empty if inaccessible.
std::string foregroundProcessName();

// Copies `utf8Text` onto the Windows clipboard (normal user copy, visible in
// clipboard history when user explicitly copies from voice history).
bool copyTextToClipboard(const std::string& utf8Text);

} // namespace micfeedback
