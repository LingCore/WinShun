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
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>

namespace ws {

// Asynchronous PNG payload for Win32 delayed clipboard rendering: CF_DIB and
// CF_DIBV5 land on the clipboard immediately, while PNG / image/png are
// advertised via SetClipboardData(format, nullptr) and supplied from this
// handle on WM_RENDERFORMAT / WM_RENDERALLFORMATS once background encoding
// finishes (often already ready before the user presses Ctrl+V).
class DelayedClipboardPng {
public:
    void fulfill(QByteArray png)
    {
        {
            const std::lock_guard lock(m_mutex);
            if (m_ready)
                return;
            m_png = std::move(png);
            m_ready = true;
        }
        m_cv.notify_all();
    }

    bool isReady() const
    {
        const std::lock_guard lock(m_mutex);
        return m_ready;
    }

    QByteArray wait()
    {
        std::unique_lock lock(m_mutex);
        m_cv.wait(lock, [this] { return m_ready; });
        return m_png;
    }

private:
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_ready = false;
    QByteArray m_png;
};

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
    // When set with `image` (and no eager `imageData`/`imagePath`), CF_DIB and
    // CF_DIBV5 are placed immediately while PNG / image/png use Win32 delayed
    // rendering backed by this handle.
    std::shared_ptr<DelayedClipboardPng> delayedPng;
    QString imageOrigin; // opaque identity written with these pixels, even without history
    // An equation's or an embedded object's own formats (packClipFormats()),
    // put first, in the order the program that copied it put them: Word and
    // WPS paste from these what was copied, the picture is for the rest.
    QByteArray formats;
    // The history entry this is: when it reaches the clipboard, that entry
    // moves to the top instead of a new one being added. 0 for several
    // entries joined, which are not recorded at all.
    qint64 id = 0;
    bool quiet = false; // its sound was made already (a screenshot's shutter): no 复制提示音

    bool empty() const
    {
        return text.isEmpty() && files.isEmpty() && imagePath.isEmpty() && imageData.isEmpty()
            && !(delayedPng && !image.isNull()) && formats.isEmpty();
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
// CanIncludeInClipboardHistory = 0 but for Remote Desktop's, which puts it on
// every copy (GitHub #788), and a browser's private window's when the user
// wants those (Options::privateWindows), Clipboard Viewer Ignore), copies from the
// excluded programs, what this class wrote itself on this computer (see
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
// A picture copied alone (no text, no files) by a program that copied
// through OLE (Qt's clipboard, which screenshot tools and 微信 are built on,
// WinRT's, .NET's, Office) is asked of that program, the clipboard closed
// (GitHub #538, OleClipboard.h). It draws what it copied only when asked,
// and asked through the clipboard it held it meanwhile: a paste right after
// the copy found it busy and pasted nothing (a big picture's PNG takes Qt a
// second). The bitmap is asked for first, drawn in a moment.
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
        // Programs that copy their words together with a picture of how they
        // looked (OneNote: a bitmap and a metafile, background and fonts as
        // they were). The picture is kept with a short copy and pasted back
        // with it, so a target that takes the picture (a pin, a chat) shows
        // what was copied, not the words drawn again from the HTML.
        QStringList copiesAsPicture {QStringLiteral("OneNote.exe")};
        // What is copied in a browser's private window too (GitHub #789), but
        // not what its own password manager copies (isFromPrivateWindow).
        bool privateWindows = false;
    };
    // Both run on the watcher's thread; post to the GUI thread from them.
    struct Callbacks {
        std::function<void(ClipCapture)> captured;
        std::function<void(qint64 id)> reused; // our write of history entry `id` is on the clipboard
        std::function<void(qint64 bytes)> skippedTooBig; // a copy too big to keep
        // What the Start menu calls the program at this path, empty if it
        // has none: asked for a program whose own description is garbled.
        std::function<QString(const QString& programPath)> startMenuName;
        // Whether a program file ("msedge.exe") is a browser: asked with
        // Options::privateWindows, for a copy marked as not for the history.
        std::function<bool(const QString& exe)> isBrowser;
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
    // Reads raw CF_UNICODETEXT on the watcher's thread (with OpenClipboard retry,
    // preserving \r\n). std::nullopt when the clipboard could not be opened.
    void readPlainText(std::function<void(std::optional<QString>)> done);
    // The history is about to be looked at: a copy held back (see above)
    // goes into it now. Any thread.
    void recordHeldNow();

private:
    struct WriteJob;
    struct ReadPlainTextJob;
    // A copy held back, and the process that made it.
    struct Held {
        ClipCapture capture;
        DWORD writer = 0;
    };
    struct DelayedPngOffer {
        std::shared_ptr<DelayedClipboardPng> source;
        bool pngPending = false;
        bool pngMimePending = false;
    };
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void read();
    // A copy was offered but its data not given: asked for again in a moment.
    void askAgain(std::chrono::steady_clock::duration took, QJsonObject& diagnostic);
    void releaseHeld(bool record); // the held copy into the history, or dropped
    void renderDelayedFormat(UINT format); // WM_RENDERFORMAT (caller holds clipboard open)
    void renderAllDelayedFormats(HWND hwnd); // WM_RENDERALLFORMATS (opens clipboard itself)
    std::optional<DWORD> writeNow(const ClipWrite& data);
    std::optional<QString> readPlainTextNow();
    bool openClipboard(DWORD* lastError = nullptr, int* attempts = nullptr, int maxWaitMs = 240, HWND owner = nullptr);
    void startWorker(bool captureInitial); // m_lifecycleMutex held
    void configureWatching(HWND window); // on the worker
    bool recordingEnabled();
    QString programName(const std::wstring& path); // its description, "微信"

    Callbacks m_callbacks;
    std::mutex m_mutex;
    Options m_options; // guarded by m_mutex
    mutable std::mutex m_diagnosticsMutex;
    QJsonArray m_recentReads; // guarded by m_diagnosticsMutex
    QJsonArray m_recentWrites; // guarded by m_diagnosticsMutex (failures & contention, #768)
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
    int m_asked = 0; // times the current copy's data was asked for again (askAgain)
    QString m_lastText; // the last text seen or written (empty if long), to tell a garbled copy of it
    std::chrono::steady_clock::time_point m_lastTextAt;
    std::unordered_map<std::wstring, QString> m_programNames;
    std::optional<Held> m_held;
    std::optional<DelayedPngOffer> m_delayedPng;
};

} // namespace ws
