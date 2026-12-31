#pragma once

#include "SpacePreview.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include <memory>
#include <optional>

using HWND = struct HWND__*;

namespace ws {

class ComWorker;
class FilePreview;
namespace explorerselection {
class Reader;
struct Item;
}

// 空格预览 (GitHub #637): Space on a file in File Explorer, Directory Opus or
// on the desktop shows it in a preview window of its own, as macOS's Quick
// Look does. The keyboard hook decides which keys are its (TypeToSearch,
// spacepreview::Keys); this asks the file manager what is selected (on a
// thread of its own) and shows that (FilePreview, centred on the folder's
// screen). The window never takes the focus, so the arrows go on moving
// through the files, and the preview follows the selection; it closes when
// another window comes to the front.
//
// Pinned (固定 in its header, GitHub #691) it is a preview pane: beside the
// folder window, kept over other programs, and following whichever folder
// window is used; closed by its ×, Space or Esc.
//
// Another program's preview (previewFile; GitHub #669) is the same window.
// Its Space is that program's own, which calls again: only Esc, and what a
// file held open needs, are taken from it, as hotkeys.
class QuickLook : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")
    // A line under the first few previews: how to close it, and a way to turn
    // 空格预览 off for whoever did not want it.
    Q_PROPERTY(bool hint READ hint NOTIFY hintChanged FINAL)
    Q_PROPERTY(bool pinned READ pinned NOTIFY pinnedChanged FINAL)
    // Only external owners whose selection we can follow (Arke) have a pane.
    Q_PROPERTY(bool canPin READ canPin NOTIFY stateChanged FINAL)

public:
    // `stateFile`: state.ini, where 放大 and the hint are kept.
    explicit QuickLook(QString stateFile, QObject* parent = nullptr);
    ~QuickLook() override;

    FilePreview* preview() const { return m_preview.get(); }

    // A key of the preview's, from the hook, on the GUI thread. `root`: the
    // Explorer window, the Opus lister or the desktop it was typed in; `tab`:
    // the Explorer tab or the Opus file display (null on the desktop).
    void key(spacepreview::Act act, HWND root, HWND tab, unsigned vk);
    // The files of `root` shown: as Space there would.
    void open(HWND root, HWND tab);
    void close();

    // `path` as another program asks (WinShunSearch.exe --preview: Arke's
    // 空格键用的预览程序, a button in Total Commander), for its window `owner`
    // in front then. The same file again closes it; in Arke, where Space is a
    // switch, any file does, and the preview follows what is selected there.
    void previewFile(HWND owner, const QString& path);
    // What Space leaves alone (GitHub #691; spacepreview::skipped). Only
    // opening asks: an open preview follows the selection onto anything.
    void setSkipped(bool folders, const QStringList& types);
    bool external() const { return m_external; } // ... and such a preview is what is up
    // The keys to hold as hotkeys while it is up (no hook looks at that
    // program's), and one of them pressed.
    enum HeldKeys : unsigned {
        HoldEscape = 1,
        HoldFileKeys = 2, // Delete, F2: the file is let go of first
        HoldCopy = 4, // Ctrl+C: text is picked in the preview
        HoldSelectAll = 8, // Ctrl+A: text or Markdown is shown in the preview (GitHub #755)
        HoldScroll = 16, // Ctrl+J/K/N/P/U/D, Ctrl+arrows/PgUp/PgDn/Home/End: scroll/page preview (#795)
        HoldZoom = 32, // Ctrl++ / Ctrl+= / Ctrl+- / Ctrl+0: zoom picture preview (#795)
    };
    void heldKey(unsigned vk);
    void holdKeys(); // on foreground changes too: never hold another program's keys

    bool isShowing() const; // up, or about to be
    bool hasText() const; // showing selectable text or Markdown
    bool hasTextPicked() const;
    bool holdsFile() const; // a video, a sound or a document: the file is still open
    bool singleColumn() const; // the list shown is single-column (Details / Content; #762)
    bool canScroll() const; // scrollable/pageable preview content (#795)
    bool canZoom() const; // zoomable picture preview (#795)

    bool hint() const { return m_hint; }
    Q_INVOKABLE void dismissHint();
    Q_INVOKABLE void turnOff();

    bool pinned() const { return m_pinned; }
    bool canPin() const { return !m_external || m_follows; }
    Q_INVOKABLE void togglePin();

    // Privacy-safe snapshot for WinShun-diagnostics.zip summary.json (#831).
    QJsonObject diagnosticStatus() const;
    // Records why a Space press over Explorer/Opus/Desktop was not taken (#831).
    void recordIgnored(const QString& why, QJsonObject details = {});

signals:
    void pinnedChanged();
    void stateChanged(); // isShowing, hasTextPicked, holdsFile or canPin
    void heldKeysChanged(unsigned keys); // HeldKeys; none unless external()
    void hintChanged();
    void turnOffRequested();
    void openRequested(const QString& path); // 打开 in the window

private:
    void look(); // asks what is selected now
    void looked(quint64 session, std::optional<explorerselection::Item> item, int tookMs = 0, bool unanswered = false);
    void watch(); // while open: what is in front, what is selected
    void watchOpus(); // ... in Directory Opus
    bool externalInFront() const;
    void stepSelection(unsigned vk);
    void typeAfterClosing(unsigned vk);
    bool giveSpaceBack();
    void countForHint();
    void journal(const QString& step, QJsonObject details = {});
    void closeWithReason(const char* why);

    const QString m_stateFile;
    std::unique_ptr<FilePreview> m_preview;
    QTimer m_watch;
    HWND m_root = nullptr;
    HWND m_tab = nullptr;
    quint64 m_session = 0; // an answer for a preview closed meanwhile goes unused
    bool m_waiting = false; // opened, not yet told what is selected
    bool m_looking = false; // asked, no answer yet
    bool m_lookAgain = false;
    int m_afterSpace = 0; // giveSpaceBack: how often it was asked since
    bool m_buttonWasDown = false; // watchOpus: a click, once the button is up
    bool m_hint = false;
    bool m_pinned = false; // togglePin, until closed
    bool m_rootInFront = true; // the folder window was in front before the preview was
    bool m_singleColumn = false; // Explorer Details/Content or Opus Details/Power
    bool m_external = false; // another program's (previewFile)
    bool m_follows = false; // ... whose selection it follows (Arke)
    QString m_asked; // ... the file it last named
    bool m_folders = true; // setSkipped
    QStringList m_skipTypes;
    unsigned m_held = 0; // HeldKeys, as last told
    QHash<QString, QElapsedTimer> m_journaled;
    QJsonObject m_lastIgnored;
    QElapsedTimer m_ignoredAt;
    QElapsedTimer m_openedAt; // since open() ran (for early closed-by-watch diagnostics)
    QJsonObject m_lastClosed; // display state before hiding, without the file or its location
    QElapsedTimer m_closedAt; // since close() ran (for stale-showing recovery guard)
    // Used and let go on the worker's thread. The worker last: its thread is
    // joined before anything it reports to goes.
    std::shared_ptr<explorerselection::Reader> m_reader;
    std::unique_ptr<ComWorker> m_worker;
};

} // namespace ws
