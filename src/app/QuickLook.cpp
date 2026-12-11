#include "QuickLook.h"

#include "FilePreview.h"
#include "platform/ComWorker.h"
#include "platform/ExplorerSelection.h"
#include "platform/FolderViewHit.h"
#include "platform/IniStore.h"
#include "platform/KeyRouter.h" // kOwnInput

#include <QClipboard>
#include <QCursor>
#include <QFileInfo>
#include <QGuiApplication>
#include <QScreen>

#include <windows.h>

#include <chrono>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

namespace {

// While a preview is up: how often to look whether another file was clicked,
// or another window came to the front.
constexpr auto kWatchEvery = 150ms;
// An arrow typed: Explorer has moved its selection by then.
constexpr auto kAfterKey = 30ms;
// A video or a document let go of the file before Delete reaches Explorer.
constexpr auto kLetGo = 250ms;
constexpr int kHintTimes = 3;

QScreen* screenOfWindow(HWND window)
{
    const HMONITOR monitor = ::MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    for (QScreen* screen : QGuiApplication::screens())
        if (const auto* native = screen->nativeInterface<QNativeInterface::QWindowsScreen>();
            native && native->handle() == monitor)
            return screen;
    return QGuiApplication::primaryScreen();
}

} // namespace

QuickLook::QuickLook(QString stateFile, QObject* parent)
    : QObject(parent)
    , m_stateFile(std::move(stateFile))
    , m_preview(std::make_unique<FilePreview>(u"quicklook"_s, false))
    , m_reader(std::make_shared<explorerselection::Reader>())
    , m_worker(std::make_unique<ComWorker>(ComWorker::Apartment::SingleThreaded, [reader = m_reader] { reader->clear(); }))
{
    m_preview->setStandalone(nullptr);
    m_preview->setEnlarged(ini::Store::of(m_stateFile).value(u"QuickLook/Enlarged"_s).toBool());
    connect(m_preview.get(), &FilePreview::enlargedChanged, this, [this] {
        ini::Store::of(m_stateFile).setValue(u"QuickLook/Enlarged"_s, m_preview->enlarged());
    });
    connect(m_preview.get(), &FilePreview::contentChanged, this, &QuickLook::stateChanged);
    connect(m_preview.get(), &FilePreview::selectionChanged, this, &QuickLook::stateChanged);
    connect(m_preview.get(), &FilePreview::closedByUser, this, &QuickLook::close);
    connect(m_preview.get(), &FilePreview::openRequested, this, [this](const QString& path) {
        close();
        emit openRequested(path);
    });
    m_watch.setInterval(kWatchEvery);
    connect(&m_watch, &QTimer::timeout, this, &QuickLook::watch);
}

QuickLook::~QuickLook() = default;

bool QuickLook::isShowing() const
{
    return m_waiting || m_preview->isOpen();
}

bool QuickLook::hasTextPicked() const
{
    return m_preview->isOpen() && m_preview->hasSelection();
}

bool QuickLook::holdsFile() const
{
    return m_preview->isOpen() && (m_preview->kind() == FilePreview::Video || m_preview->kind() == FilePreview::Handler);
}

void QuickLook::key(spacepreview::Act act, HWND root, HWND tab, unsigned vk)
{
    switch (act) {
    case spacepreview::Act::Show:
        open(root, tab);
        break;
    case spacepreview::Act::Close:
        close();
        break;
    case spacepreview::Act::Follow:
        if (isShowing())
            QTimer::singleShot(kAfterKey, this, &QuickLook::look);
        break;
    case spacepreview::Act::Copy:
        if (const QString text = m_preview->selectedText(); !text.isEmpty())
            QGuiApplication::clipboard()->setText(text);
        break;
    case spacepreview::Act::Release:
        typeAfterClosing(vk);
        break;
    case spacepreview::Act::None:
        break;
    }
}

void QuickLook::open(HWND root, HWND tab)
{
    ++m_session;
    m_root = root;
    m_tab = tab;
    m_waiting = true;
    m_lookAgain = false;
    m_buttonWasDown = false;
    // The desktop spans every monitor: the one the pointer is on.
    QScreen* screen = tab ? screenOfWindow(root) : QGuiApplication::screenAt(QCursor::pos());
    m_preview->setStandalone(screen ? screen : QGuiApplication::primaryScreen());
    emit stateChanged();
    look();
}

void QuickLook::close()
{
    const bool was = isShowing();
    ++m_session;
    m_waiting = false;
    m_lookAgain = false;
    m_root = m_tab = nullptr;
    m_watch.stop();
    m_preview->close();
    if (was)
        emit stateChanged();
}

void QuickLook::look()
{
    if (!isShowing())
        return;
    if (m_looking) { // one question at a time; this one once that is answered
        m_lookAgain = true;
        return;
    }
    m_looking = true;
    m_worker->post([this, reader = m_reader, tab = m_tab, session = m_session] {
        std::optional<explorerselection::Item> item = reader->read(tab);
        QMetaObject::invokeMethod(this, [this, session, item = std::move(item)] { looked(session, item); }, Qt::QueuedConnection);
    });
}

void QuickLook::looked(quint64 session, std::optional<explorerselection::Item> item)
{
    m_looking = false;
    const bool again = std::exchange(m_lookAgain, false);
    if (session != m_session) {
        if (again)
            look();
        return;
    }
    if (item) {
        FilePreview::Item shown;
        shown.path = QString::fromStdWString(item->path);
        shown.name = QFileInfo(shown.path).fileName();
        if (shown.name.isEmpty()) // a drive, or nothing on disk
            shown.name = QString::fromStdWString(item->name);
        shown.isDir = item->folder;
        if (shown.path.isEmpty())
            shown.message = tr("“%1”不是电脑上的文件，没法预览").arg(shown.name);
        if (m_waiting) {
            m_waiting = false;
            countForHint();
            m_preview->show(shown);
            m_watch.start();
            emit stateChanged();
        } else {
            m_preview->follow(shown);
        }
    } else if (m_waiting) {
        close(); // nothing selected: nothing to show
        return;
    }
    // Nothing selected while open (a click on blank space): what is shown stays.
    if (again)
        look();
}

void QuickLook::watch()
{
    if (!m_preview->isOpen() || !::IsWindow(m_root) || ::IsIconic(m_root) || !::IsWindowVisible(m_root)) {
        close();
        return;
    }
    if (const HWND front = ::GetForegroundWindow(); front && front != m_root) {
        if (m_preview->owns(front)) {
            // A click into a document: the keys go back to the files, once the
            // button is up (taken during a drag, the drag would end).
            if (!((::GetAsyncKeyState(VK_LBUTTON) | ::GetAsyncKeyState(VK_RBUTTON)) & 0x8000))
                ::SetForegroundWindow(m_root);
        } else if (m_tab || folderview::desktopHostOf(front) != folderview::DesktopHost::Shell) {
            close();
            return;
        }
    }
    if (folderview::isOpusLister(m_root)) {
        watchOpus();
        return;
    }
    if (m_tab) // another tab of the window brought up: its selection from now on
        if (const HWND active = ::FindWindowExW(m_root, nullptr, L"ShellTabWindowClass", nullptr))
            m_tab = active;
    look();
}

// Opus is asked by starting its dopusrt.exe, so not at every tick as Explorer
// is: when the other pane or another tab has the keyboard, and after a click
// (a key that moves the selection comes from the hook).
void QuickLook::watchOpus()
{
    const bool down = ((::GetAsyncKeyState(VK_LBUTTON) | ::GetAsyncKeyState(VK_RBUTTON)) & 0x8001) != 0; // or since asked last
    const bool clicked = std::exchange(m_buttonWasDown, down) && !down;
    const HWND view = folderview::opusTypingView(m_root); // none during a menu or a drag
    const bool moved = view && view != m_tab;
    if (moved)
        m_tab = view;
    if (moved || clicked)
        look();
}

// Delete or F2 with a video or a document open: Explorer would say the file
// is in use. Closed first, the key typed again a moment later (as Win顺's
// own, which no hook of ours takes).
void QuickLook::typeAfterClosing(unsigned vk)
{
    const HWND root = m_root;
    close();
    QTimer::singleShot(kLetGo, this, [root, vk] {
        if (::GetForegroundWindow() != root)
            return;
        INPUT keys[2] {};
        keys[0].type = INPUT_KEYBOARD;
        keys[0].ki.wVk = static_cast<WORD>(vk);
        keys[0].ki.wScan = static_cast<WORD>(::MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
        keys[0].ki.dwFlags = vk == VK_DELETE ? KEYEVENTF_EXTENDEDKEY : 0;
        keys[0].ki.dwExtraInfo = kOwnInput;
        keys[1] = keys[0];
        keys[1].ki.dwFlags |= KEYEVENTF_KEYUP;
        ::SendInput(2, keys, sizeof(INPUT));
    });
}

void QuickLook::countForHint()
{
    ini::Store& state = ini::Store::of(m_stateFile);
    const int shown = state.value(u"QuickLook/Previews"_s).toInt();
    const bool hint = shown < kHintTimes && !state.value(u"QuickLook/HintDone"_s).toBool();
    if (hint)
        state.setValue(u"QuickLook/Previews"_s, shown + 1);
    if (std::exchange(m_hint, hint) != hint)
        emit hintChanged();
}

void QuickLook::dismissHint()
{
    ini::Store::of(m_stateFile).setValue(u"QuickLook/HintDone"_s, true);
    if (std::exchange(m_hint, false))
        emit hintChanged();
}

void QuickLook::turnOff()
{
    dismissHint();
    close();
    emit turnOffRequested();
}

} // namespace ws
