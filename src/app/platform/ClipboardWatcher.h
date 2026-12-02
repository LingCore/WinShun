#pragma once

#include "ClipImage.h"
#include "ClipStore.h"

#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <windows.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>

namespace ws {

// What a paste puts on the clipboard.
struct ClipWrite {
    QString text; // CF_UNICODETEXT
    QByteArray html; // "HTML Format", as it was copied
    QByteArray rtf; // "Rich Text Format"
    QStringList files; // CF_HDROP, always as a copy (never moving files that were cut)
    QString imagePath; // original encoded image, plus PNG/DIB compatibility formats
    // ... or the image itself, for a picture with no file yet (a screen capture:
    // the history writes its file later).
    QByteArray imageData;
    // imageData's pixels, when whoever asks has them already (a screenshot
    // just taken): written as they are, not decoded from imageData again.
    QImage image;
    QString imageOrigin; // opaque identity written with these pixels, even without history
    // An equation's or an embedded object's own formats (packClipFormats()),
    // put first, in the order the program that copied it put them: Word and
    // WPS paste from these what was copied, the picture is for the rest.
    QByteArray formats;
    // The history entry this is: when it reaches the clipboard, that entry
    // moves to the top instead of a new one being added. 0 for several
    // entries joined, which are not recorded at all.
    qint64 id = 0;

    bool empty() const
    {
        return text.isEmpty() && files.isEmpty() && imagePath.isEmpty() && imageData.isEmpty() && formats.isEmpty();
    }
};

// Watches the clipboard for the history, and writes it for pastes.
//
// Runs on a thread of its own with a message-only window that listens for
// clipboard changes (AddClipboardFormatListener). Reading what another
// program copied can make that program render it first (Excel draws a
// picture of the cells, Word converts to RTF); that, and turning pictures
// into PNG, never holds up the GUI.
//
// Skipped: what password managers and Windows mark as not for clipboard
// history or monitoring (ExcludeClipboardContentFromMonitorProcessing,
// CanIncludeInClipboardHistory = 0, Clipboard Viewer Ignore), copies from
// the excluded programs, what this class wrote itself (see
// ClipWrite::id), and text a remote-desktop sync garbled into the ANSI bytes
// read as UTF-16 right after a copy (ClipMisread.h, GitHub #181).
//
// Also skipped: a copy another program made in the one in front and then
// undid. 有道词典's selection translation (划词) presses Ctrl+C in the
// program in front; with no text among what that copied (files in Directory
// Opus, a picture in 微信), it waits about a second for text that never
// comes, then puts back what was on the clipboard before, as its own write.
// The copy is the program's, so excluding 有道词典 cannot stop it. A copy with
// no text is therefore held back for a moment (kHoldMs) before it goes into
// the history, and dropped if a program other than the one that made it, and
// not the one in front, changes the clipboard meanwhile. Text is never held:
// 有道 reads it as soon as it is there and puts the old back at once, before
// the read here (kSettleMs).
//
// A picture copied alone (no text, no files) is read only a moment after
// the copy (GitHub #538). Programs often draw what they copied when it is
// first asked for, a big picture taking a second or more, and while that
// is drawn for a reader no other program can open the clipboard: read at
// once, a paste right after the copy found it held and pasted nothing. So
// the paste goes first, and the picture is mostly there already when it is
// read. Opening the history, or a paste from it, reads it at once.
//
// An equation (Word offers MathML for one copied alone) or an embedded
// object (Equation 3.0, MathType, WPS's 公式编辑器) is recorded as a
// picture, drawn from its metafile if there is no other, together with the
// formats that paste it back as one (ClipCapture::formats; GitHub #58) and
// its text, if it has some, which the search finds it by.
class ClipboardWatcher {
public:
    struct Options {
        bool record = false; // off: nothing is read (writing still works)
        bool images = true;
        QStringList excludedApps; // program file names, "KeePass.exe"
    };
    // Both run on the watcher's thread; post to the GUI thread from them.
    struct Callbacks {
        std::function<void(ClipCapture)> captured;
        std::function<void(qint64 id)> reused; // our write of history entry `id` is on the clipboard
        std::function<void(qint64 bytes)> skippedTooBig; // a copy too big to keep
    };

    ClipboardWatcher(Options options, Callbacks callbacks);
    ~ClipboardWatcher();

    ClipboardWatcher(const ClipboardWatcher&) = delete;
    ClipboardWatcher& operator=(const ClipboardWatcher&) = delete;

    void setOptions(Options options); // any thread
    bool running() const noexcept { return m_running.load(); }
    bool listening() const noexcept { return m_listening.load(); }
    // Bounded in-memory metadata, copied into an explicitly exported diagnostic
    // bundle. No clipboard payload, content hash, paths or arbitrary format names.
    QJsonObject diagnosticStatus() const; // any thread, never opens the clipboard
    // Puts `data` on the clipboard, on the watcher's thread; `done` runs
    // there with the sequence that identifies this write. A failed write has
    // no sequence.
    void write(ClipWrite data, std::function<void(std::optional<DWORD>)> done);
    // The history is about to be looked at: a copy held back (see above)
    // goes into it now, a picture waiting to be read is read. Any thread.
    void recordHeldNow();

private:
    struct WriteJob;
    // A copy held back, and the process that made it.
    struct Held {
        ClipCapture capture;
        DWORD writer = 0;
    };
    // A picture copied alone, waiting to be read (see above).
    struct PictureWait {
        DWORD sequence = 0; // 0: none
        bool due = false; // its wait is over: read it
        DWORD pid = 0; // whose copy it was, then
        std::chrono::steady_clock::time_point since;
    };
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void read();
    void readWaitingPicture(); // its wait over, or wanted now
    void releaseHeld(bool record); // the held copy into the history, or dropped
    std::optional<DWORD> writeNow(const ClipWrite& data);
    bool openClipboard(DWORD* lastError = nullptr, int* attempts = nullptr);
    void startWorker(bool captureInitial); // m_lifecycleMutex held
    void configureWatching(HWND window); // on the worker
    bool recordingEnabled();
    QString programName(const std::wstring& path); // its description, "微信"

    Callbacks m_callbacks;
    std::mutex m_mutex;
    Options m_options; // guarded by m_mutex
    mutable std::mutex m_diagnosticsMutex;
    QJsonArray m_recentReads; // guarded by m_diagnosticsMutex
    qint64 m_readAttempts = 0; // guarded by m_diagnosticsMutex
    std::mutex m_lifecycleMutex; // starting, posting writes, and retiring an idle writer
    std::atomic<HWND> m_window {nullptr};
    std::atomic<bool> m_running {false};
    std::atomic<bool> m_listening {false};
    std::atomic<unsigned> m_pendingWrites {0};
    std::thread m_thread;
    // Only touched on the watcher's thread:
    DWORD m_lastSequence = 0;
    DWORD m_startSequence = 0; // the clipboard's when watching began: what was there already
    int m_readRetries = 0;
    QString m_lastText; // the last text seen or written (empty if long), to tell a garbled copy of it
    std::chrono::steady_clock::time_point m_lastTextAt;
    std::unordered_map<std::wstring, QString> m_programNames;
    std::optional<Held> m_held;
    PictureWait m_picture;
    bool m_pictureReplaced = false; // for the next read's diagnostic record
};

} // namespace ws
