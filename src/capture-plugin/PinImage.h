#pragma once

#include "SmartRedact.h"

#include <QColor>
#include <QImage>
#include <QList>
#include <QPoint>
#include <QRect>
#include <QString>

#include <functional>
#include <optional>

namespace ws::captureplugin::pinimage {

struct Placement {
    QPoint cursor;
    QRect work;
    int dpi = 96; // the monitor's: copied words are drawn at its size (renderText)
};

struct Prepared {
    QImage image;
    QPoint origin; // the whole picture's top left, its middle at the cursor
    QPoint anchor; // the cursor: the pin starts on its monitor (PinManager::pinFitted)
};

struct LastCapture {
    QString id;
    quint32 clipboardSequence = 0;
};

// Text: no picture, but words (GitHub #388), pinned as renderText draws them.
enum class ClipboardStatus { Image, LastCapture, Text, Empty, Busy, Unreadable };

struct ClipboardPicture {
    ClipboardStatus status = ClipboardStatus::Empty;
    QImage image;
    QString text; // Text: what was copied, at most kPinTextChars
    QString sourcePath; // Image from CF_HDROP: original file path (#427)
    bool downscaled = false; // true when a >60 MP source file was shrunk while decoding
    quint32 clipboardSequence = 0; // GetClipboardSequenceNumber() observed under the lock (#446)
};

// The most of copied words a pin keeps to copy again (UTF-16 units); the
// card shows fewer (renderText).
inline constexpr qsizetype kPinTextChars = 256 * 1024;

// How copied words look pinned: the 界面风格's floating panel.
struct TextLook {
    QColor background; // made opaque over a grey of the theme's
    QColor text;
    QColor subtext; // the … where the words go on past the card
    bool dark = false;
    QString font; // the family of Win顺's words; empty: the application's
};

// Copied words as a picture to pin (GitHub #388): on a card of the panel's
// colour, wrapped at a reading width, in pixels of a monitor of `dpi` (so
// they are sharp at 100% there). Lines keep their breaks and indents; text
// indented as code is drawn in a monospaced font. The card shows the first
// 2,000 characters and 50 lines, an … below when there is more. Null for
// words that are only spaces.
struct RenderedText {
    QImage image;
    QList<capture::RedactLine> lines;
};

QImage renderText(const QString& text, int dpi, const TextLook& look);
RenderedText renderTextWithLines(const QString& text, int dpi, const TextLook& look);

// Snapshot on invocation; decoding must not move a pin to wherever the mouse
// happens to be when a large picture finishes loading. Coordinates are physical.
std::optional<Placement> cursorPlacement();
// Where the `slot`-th of several pictures pinned at once goes (0: the
// first, at the cursor): each kCascadeStep logical pixels on from the one
// before, down and right, or up or left where the work area has more room
// that way, so an edge of each shows from under the next. Kept within the
// work area (on the same monitor).
inline constexpr int kCascadeStep = 32;
Placement cascaded(Placement placement, int slot);
// Its own pixels, the whole picture's middle at the cursor: the pin fits a
// picture larger than the screen (PinManager::pinFitted), it is not stored
// fitted.
Prepared prepare(QImage image, const Placement& placement);

// Worker-thread operations: copy clipboard bytes/paths under a short lock,
// release it before decoding, then use the same WIC reader as file pinning.
ClipboardPicture readClipboard(const LastCapture& last);
QImage readFile(const QString& path, bool* downscaled = nullptr);

// A copy of Win顺's (from the clipboard history, or a screenshot's own) does
// not reach the clipboard when the copy is made: its file is written, then
// encoded, then put there. A pin that comes meanwhile would read the picture
// before it — or its own capture — and pin that instead. Waits while
// `writing()` says one is on its way, at most `limitMs` (a host gone quiet
// holds no pin up). Returns whether it waited.
inline constexpr int kClipboardWriteWaitMs = 2000;
bool awaitClipboardWrite(const std::function<bool()>& writing, int limitMs = kClipboardWriteWaitMs);

} // namespace ws::captureplugin::pinimage
