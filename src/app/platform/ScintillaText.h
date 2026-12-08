#pragma once

// The words selected in a Scintilla editing control (Notepad++, Notepad2 and
// its line: Notepad3, Notepad4; SciTE, and the many editors built on it), for
// SelectedText (GitHub #604). On Windows Scintilla tells UI Automation
// nothing of its text, so a selection there read as none: the gestures for
// selected words did nothing in those editors.
//
// Read with Scintilla's own messages. Whether anything is selected, how
// long it is and the document's encoding are plain numbers; the text comes
// into a buffer of the control's own process (SCI_GETSELTEXT takes a
// pointer), which is made there, read back and freed. Only that message:
// the ones that take a range (SCI_GETTEXTRANGE) read it from a structure
// whose layout is the build's own (a 64-bit Notepad++ has 8-byte positions,
// SCI_LARGE_FILE_SUPPORT, where Scintilla.h says long), and one laid out
// otherwise has the editor write where it must not: it closes. The
// control's program has our rights or less: one run as administrator takes
// none of these messages from a Win顺 with normal rights, and is answered
// as not readable.

#include <QByteArrayView>
#include <QString>

#include <windows.h>

#include <optional>

namespace ws::scintilla {

// Whether `window` is a Scintilla control, by its window class.
bool isControl(HWND window);

// The words selected in `control` (of several selections or a rectangular
// one, all of them, as it copies them), at most `mostCharacters` of them;
// empty when nothing is selected. None when it could not be asked (an
// administrator's window, a program that does not answer within `timeoutMs`
// a message) or more than 8 MB are selected. May take a few messages' time:
// not on the GUI thread.
std::optional<QString> selectedText(HWND control, int mostCharacters, DWORD timeoutMs);

// A document's bytes as text: `codePage` as SCI_GETCODEPAGE gives it (65001
// UTF-8; a double-byte code page; 0: one byte a character, in the PC's own
// code page). Bytes cut off inside a character at the end are left out.
QString decoded(QByteArrayView bytes, int codePage);

} // namespace ws::scintilla
