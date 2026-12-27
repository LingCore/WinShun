#pragma once

// 空格预览 (GitHub #637): which keys typed over the files of File Explorer,
// Directory Opus or the desktop are the preview's. No Win32 calls, so that the
// rules are tested on their own (tst_spacepreview); the keyboard hook
// (TypeToSearch) asks.
//
// A space is also an ordinary key, so it is taken only where it does nothing
// else: with the file list having the keyboard (never a name being renamed,
// the address bar, the search box or a menu), alone (Ctrl+Space and
// Shift+Space select), not in the middle of a name typed to jump to a file
// ("my report"), and not while QuickLook or Seer runs, which take it
// themselves.

#include "SearchTyping.h"

#include <QStringList>
#include <QStringView>

#include <array>
#include <bitset>
#include <cstdint>
#include <optional>
#include <vector>

namespace ws::spacepreview {

// A name typed to jump to it goes on this long after its last character
// (Explorer starts afresh after about a second): a space meanwhile is part of it.
inline constexpr std::uint32_t kTypingMs = 1000;
// Space held at least this long to look, and let go: closed again.
inline constexpr std::uint32_t kPeekMs = 600;
// A key held down repeats after a second at most, then many times a second. A
// press longer after the last one is a new press: the release between them
// went to another window, where the hook did not see it.
inline constexpr std::uint32_t kRepeatMs = 1500;

inline constexpr unsigned kVkBack = 0x08, kVkReturn = 0x0D, kVkEscape = 0x1B, kVkSpace = 0x20, kVkPrior = 0x21,
                          kVkNext = 0x22, kVkEnd = 0x23, kVkHome = 0x24, kVkLeft = 0x25, kVkUp = 0x26,
                          kVkRight = 0x27, kVkDown = 0x28, kVkDelete = 0x2E, kVkNumpad0 = 0x60, kVkAdd = 0x6B,
                          kVkSubtract = 0x6D, kVkF2 = 0x71, kVkOemPlus = 0xBB, kVkOemMinus = 0xBD;

// The keys that move Explorer's selection: Page Up, Page Down, End, Home and the arrows.
inline constexpr bool moves(unsigned vk) noexcept
{
    return vk >= kVkPrior && vk <= kVkDown;
}

// Left / Right in a single-column list (Details, Content): Explorer scrolls or
// does nothing instead of switching files, so the preview steps Up / Down (#762).
inline constexpr bool steps(unsigned vk) noexcept
{
    return vk == kVkLeft || vk == kVkRight;
}

// Ctrl+J/N/K/P/U/D (matching WinShun's Ctrl navigation keys) and
// Ctrl+arrows/PageUp/PageDown/Home/End scroll or page the preview (#795).
inline constexpr bool scrollKey(unsigned vk) noexcept
{
    return vk == 'J' || vk == 'N' || vk == 'K' || vk == 'P' || vk == 'U' || vk == 'D' || moves(vk);
}

inline constexpr bool zoomInKey(unsigned vk) noexcept
{
    return vk == kVkOemPlus || vk == kVkAdd;
}

inline constexpr bool zoomOutKey(unsigned vk) noexcept
{
    return vk == kVkOemMinus || vk == kVkSubtract;
}

inline constexpr bool zoomResetKey(unsigned vk) noexcept
{
    return vk == '0' || vk == kVkNumpad0;
}

inline constexpr bool zoomKey(unsigned vk) noexcept
{
    return zoomInKey(vk) || zoomOutKey(vk) || zoomResetKey(vk);
}

// Whether the key is looked at at all (the rest cost the hook nothing).
inline constexpr bool concerns(unsigned vk) noexcept
{
    return vk == kVkSpace || vk == kVkEscape || vk == kVkReturn || vk == kVkBack || vk == kVkDelete || vk == kVkF2 || moves(vk)
        || zoomKey(vk) || searchtyping::startsTyping(vk);
}

enum class Act : unsigned char {
    None,      // nothing to do
    Show,      // the selected file's preview
    Close,
    Follow,    // the key goes on and may move the selection: looked at again
    Copy,      // the text picked in the preview, not the file
    SelectAll, // select all text in the preview, not Explorer's files (GitHub #755)
    Release,   // the preview has the file open (a video, a document): closed, then the key typed again
    Step,      // Left / Right in a single-column list: taken and stepped to the previous / next item (#762)
    Scroll,    // Ctrl+J/K/N/P/U/D or Ctrl+arrows/PageUp/PageDown/Home/End: scroll/page preview content (#795)
    Zoom,      // Ctrl++ / Ctrl+= / Ctrl+- / Ctrl+0: zoom previewed picture (#795)
};

struct Decision {
    Act act = Act::None;
    bool take = false; // the key goes to nobody else
    bool operator==(const Decision&) const = default;
};

// Why a Space press returned Act::None (for space-preview diagnostics, #831).
enum class IgnoreReason : unsigned char {
    None,
    AlreadyTaken,   // m_taken[VK_SPACE] was still set (repeat or unseen release)
    NotFiles,       // file list did not have the keyboard focus
    Modifiers,      // Ctrl / Shift / Alt / Win / CapsLock held
    Dragging,       // mouse button held down
    OthersRunning,  // QuickLook or Seer is running
    TypingCooldown, // within kTypingMs of typing letters in the folder
};

// What holds as the key goes down.
struct Context {
    bool files = false; // the file list of an Explorer tab or the desktop has the keyboard
    bool ctrl = false;
    bool shift = false;
    bool altOrWin = false;
    bool dragging = false; // a mouse button down
    bool others = false; // QuickLook or Seer runs
    bool showing = false; // our preview is up (or about to be)
    bool textPicked = false; // ... with text picked in it
    bool hasText = false; // ... showing selectable text or Markdown (GitHub #755)
    bool holdsFile = false; // ... and the file still open
    bool singleColumn = false; // ... over a single-column list (Details, Content) where Left/Right do not switch files
    bool canScroll = false; // ... showing scrollable/pageable content (PDF/document, text, archive, picture; #795)
    bool canZoom = false; // ... showing zoomable content (picture; #795)
};

class Keys {
public:
    // `ticks`: milliseconds, as GetTickCount has them (it wraps). A release
    // asks nothing of the context but `showing`.
    Decision key(unsigned vk, bool press, const Context& now, std::uint32_t ticks) noexcept
    {
        vk &= 0xFF;
        if (press && vk == kVkSpace)
            m_lastIgnore = IgnoreReason::None;
        if (!press) {
            if (!m_taken[vk])
                return {};
            m_taken[vk] = false;
            if (vk == kVkSpace && m_openedBySpace && now.showing && ticks - m_spaceAt >= kPeekMs)
                return {Act::Close, true}; // held to look, let go
            return {Act::None, true};
        }
        if (m_taken[vk]) {
            if (ticks - m_downAt[vk] < kRepeatMs) {
                m_downAt[vk] = ticks;
                const bool plain = !now.ctrl && !now.shift && !now.altOrWin;
                if (steps(vk) && now.files && now.showing && now.singleColumn && plain && !now.dragging)
                    return {Act::Step, true}; // held Left / Right keeps stepping through files
                if (now.files && now.showing && matchesScroll(vk, now) && vk != kVkHome && vk != kVkEnd)
                    return {Act::Scroll, true}; // held Ctrl+scroll key keeps scrolling/paging (#795)
                if (now.files && now.showing && matchesZoom(vk, now) && !zoomResetKey(vk))
                    return {Act::Zoom, true}; // held Ctrl++ / Ctrl+- keeps zooming (#795)
                if (vk == kVkSpace)
                    m_lastIgnore = IgnoreReason::AlreadyTaken;
                return {Act::None, true}; // held down: once for one press
            }
            m_taken[vk] = false; // let go unseen
        }
        if (!now.files) {
            if (vk == kVkSpace)
                m_lastIgnore = IgnoreReason::NotFiles;
            return {};
        }
        const bool plain = !now.ctrl && !now.shift && !now.altOrWin;
        if (vk == kVkSpace)
            return space(now, plain, ticks);
        if (!now.ctrl && !now.altOrWin && searchtyping::startsTyping(vk)) {
            m_typing = true;
            m_typedAt = ticks;
            return {now.showing ? Act::Follow : Act::None, false};
        }
        if (moves(vk) || vk == kVkBack || vk == kVkReturn || vk == kVkEscape)
            m_typing = false; // the name being typed is done with
        if (!now.showing)
            return {};
        if (vk == kVkEscape && plain)
            return took(vk, Act::Close, ticks);
        if (vk == kVkReturn)
            return {Act::Close, false}; // Explorer opens the file
        if (vk == 'C' && now.ctrl && !now.shift && !now.altOrWin && now.textPicked)
            return took(vk, Act::Copy, ticks);
        if (vk == 'A' && now.ctrl && !now.shift && !now.altOrWin && now.hasText)
            return took(vk, Act::SelectAll, ticks);
        if (matchesScroll(vk, now))
            return took(vk, Act::Scroll, ticks);
        if (matchesZoom(vk, now))
            return took(vk, Act::Zoom, ticks);
        if ((vk == kVkDelete || vk == kVkF2) && now.holdsFile && !now.ctrl && !now.altOrWin)
            return took(vk, Act::Release, ticks);
        if (steps(vk) && plain && !now.dragging && now.singleColumn)
            return took(vk, Act::Step, ticks);
        if (moves(vk) || vk == kVkBack || vk == kVkDelete)
            return {Act::Follow, false};
        return {};
    }

    // Another window came to the front: the name being typed there is over.
    // Keys taken stay so until they are let go.
    void frontChanged() noexcept { m_typing = false; }
    IgnoreReason lastIgnore() const noexcept { return m_lastIgnore; }

private:
    static constexpr bool matchesScroll(unsigned vk, const Context& now) noexcept
    {
        return now.canScroll && now.ctrl && !now.shift && !now.altOrWin && !now.dragging && scrollKey(vk);
    }

    static constexpr bool matchesZoom(unsigned vk, const Context& now) noexcept
    {
        return now.canZoom && now.ctrl && !now.altOrWin && !now.dragging
            && (zoomInKey(vk) || (!now.shift && (zoomOutKey(vk) || zoomResetKey(vk))));
    }
    Decision took(unsigned vk, Act act, std::uint32_t ticks) noexcept
    {
        m_taken[vk] = true;
        m_downAt[vk] = ticks;
        return {act, true};
    }

    Decision space(const Context& now, bool plain, std::uint32_t ticks) noexcept
    {
        if (!plain) {
            m_lastIgnore = IgnoreReason::Modifiers;
            return {};
        }
        if (now.dragging) {
            m_lastIgnore = IgnoreReason::Dragging;
            return {};
        }
        if (now.others && !now.showing) {
            m_lastIgnore = IgnoreReason::OthersRunning;
            return {};
        }
        if (m_typing && ticks - m_typedAt < kTypingMs) {
            m_typedAt = ticks; // "my report": the name goes on
            m_lastIgnore = IgnoreReason::TypingCooldown;
            return {};
        }
        m_typing = false;
        m_openedBySpace = !now.showing;
        m_spaceAt = ticks;
        return took(kVkSpace, now.showing ? Act::Close : Act::Show, ticks);
    }

    std::bitset<256> m_taken; // presses taken whose release is still to come
    bool m_typing = false;
    bool m_openedBySpace = false;
    std::uint32_t m_typedAt = 0;
    std::uint32_t m_spaceAt = 0;
    std::array<std::uint32_t, 256> m_downAt {}; // another key cannot renew a missed release (#875)
    IgnoreReason m_lastIgnore = IgnoreReason::None;
};

// What Space leaves alone (GitHub #691): folders unless they are previewed,
// and files whose extension (without the dot, any case) is in `types`.
inline bool skipped(QStringView path, bool folder, const QStringList& types, bool folders)
{
    if (folder)
        return !folders;
    const qsizetype dot = path.lastIndexOf(u'.');
    if (dot < 0 || path.lastIndexOf(u'\\') > dot || path.lastIndexOf(u'/') > dot)
        return false;
    return types.contains(path.mid(dot + 1), Qt::CaseInsensitive);
}

// One on-disk entry in a file dialog's folder that may correspond to the item
// selected in its Shell view (GitHub #845).
struct DialogCandidate {
    QString path;        // full path on disk
    QString fileName;    // actual leaf name on disk (including extension)
    QString displayName; // Shell display name (SHGFI_DISPLAYNAME)
    QString typeName;    // Shell type name (SHGFI_TYPENAME), optional
    bool folder = false;
};

// Picks the single on-disk entry matching what a file dialog's Shell view
// shows as selected. Resolves hidden extensions using the dialog's file-type
// filter (`filterExtensions`, lower-case without dots; empty for *.*) and
// Details view's type text (`itemType`). Refuses to guess when ambiguous.
inline std::optional<DialogCandidate> pickDialogCandidate(QStringView selectedName, QStringView itemType,
    const QStringList& filterExtensions, const std::vector<DialogCandidate>& candidates)
{
    if (selectedName.isEmpty() || candidates.empty())
        return std::nullopt;

    std::vector<const DialogCandidate*> matches;
    matches.reserve(candidates.size());
    for (const DialogCandidate& c : candidates) {
        if (c.displayName.compare(selectedName, Qt::CaseInsensitive) == 0)
            matches.push_back(&c);
    }
    if (matches.empty()) {
        for (const DialogCandidate& c : candidates) {
            if (c.fileName.compare(selectedName, Qt::CaseInsensitive) == 0)
                matches.push_back(&c);
        }
    }
    if (matches.empty())
        return std::nullopt;
    if (matches.size() == 1)
        return *matches.front();

    // Folders are always shown alongside filtered file types in file dialogs.
    if (!filterExtensions.isEmpty()) {
        std::vector<const DialogCandidate*> filtered;
        filtered.reserve(matches.size());
        for (const DialogCandidate* c : matches) {
            if (c->folder) {
                filtered.push_back(c);
                continue;
            }
            const qsizetype dot = c->fileName.lastIndexOf(u'.');
            if (dot >= 0 && filterExtensions.contains(c->fileName.mid(dot + 1), Qt::CaseInsensitive))
                filtered.push_back(c);
        }
        if (!filtered.empty())
            matches = std::move(filtered);
        if (matches.size() == 1)
            return *matches.front();
    }

    // Details view exposes System.ItemTypeText, matching SHGFI_TYPENAME.
    if (!itemType.isEmpty()) {
        std::vector<const DialogCandidate*> byType;
        byType.reserve(matches.size());
        for (const DialogCandidate* c : matches) {
            if (!c->typeName.isEmpty() && c->typeName.compare(itemType, Qt::CaseInsensitive) == 0)
                byType.push_back(c);
        }
        if (byType.size() == 1)
            return *byType.front();
    }

    return std::nullopt;
}

} // namespace ws::spacepreview
