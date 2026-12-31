#include "ExplorerSelection.h"

#include "ComCallLimit.h"
#include "FileDialog.h"
#include "FileManagers.h"
#include "FolderViewHit.h"
#include "JumpTargets.h"

#include <ole2.h> // before exdisp.h: WIN32_LEAN_AND_MEAN keeps it out of windows.h

#include <exdisp.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <QFileInfo>
#include <QtLogging>

#include <chrono>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace ws::explorerselection {

namespace {

// Explorer answers in a few milliseconds; one that is busy (a network folder,
// a slow extension) is not waited for.
constexpr auto kAnswerLimit = std::chrono::milliseconds(500);

// GetFileAttributesW of a path a file manager names: a drive letter this
// process does not have (run as administrator, without the user's network
// drives) is asked by its share (GitHub #702).
DWORD attributesOf(const std::wstring& path)
{
    return ::GetFileAttributesW(jumptargets::destination(path, false).c_str());
}

ComPtr<IShellBrowser> browserIn(IDispatch* window)
{
    ComPtr<IServiceProvider> services;
    ComPtr<IShellBrowser> browser;
    if (FAILED(window->QueryInterface(IID_PPV_ARGS(&services)))
        || FAILED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))))
        return nullptr;
    return browser;
}

// The shell's browser of the Explorer tab, or of the desktop (no tab).
ComPtr<IShellBrowser> browserOf(HWND tab, const ComCallLimit& limit)
{
    ComPtr<IShellWindows> windows;
    if (FAILED(::CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows))))
        return nullptr;
    if (!tab) {
        VARIANT desktop {};
        desktop.vt = VT_I4;
        desktop.lVal = CSIDL_DESKTOP;
        VARIANT none {};
        long hwnd = 0;
        ComPtr<IDispatch> found;
        if (windows->FindWindowSW(&desktop, &none, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &found) != S_OK || !found)
            return nullptr;
        return browserIn(found.Get());
    }
    long count = 0;
    if (FAILED(windows->get_Count(&count)))
        return nullptr;
    for (long i = 0; i < count && !limit.passed(); ++i) {
        VARIANT index {};
        index.vt = VT_I4;
        index.lVal = i;
        ComPtr<IDispatch> window;
        if (windows->Item(index, &window) != S_OK || !window)
            continue;
        ComPtr<IShellBrowser> browser = browserIn(window.Get());
        HWND shown = nullptr;
        if (browser && SUCCEEDED(browser->GetWindow(&shown)) && shown == tab)
            return browser;
    }
    return nullptr;
}

std::wstring nameOf(IShellItem* item, SIGDN kind)
{
    PWSTR text = nullptr;
    if (FAILED(item->GetDisplayName(kind, &text)) || !text)
        return {};
    std::wstring name = text;
    ::CoTaskMemFree(text);
    return name;
}

ComPtr<IShellItemArray> selectedItems(IFolderView2* view)
{
    ComPtr<IShellItemArray> selected;
    if (FAILED(view->Items(SVGIO_SELECTION, IID_PPV_ARGS(&selected))))
        return nullptr;
    return selected;
}

} // namespace

// The count first, then Items, not GetSelection: the same thing in Windows' own
// view, but 酷呆桌面 2 draws the desktop's icons itself and answers only these
// two with what is picked there, the rest with the file last opened from it
// (Items too while nothing is picked).
ComPtr<IShellItemArray> selectionOf(IFolderView2* view)
{
    int count = 0;
    if (FAILED(view->ItemCount(SVGIO_SELECTION, &count)) || count <= 0)
        return nullptr;
    return selectedItems(view);
}

ComPtr<IShellItem> chosenIn(IFolderView2* view)
{
    // A desktop organizer can leave Explorer's focus and selection state
    // on an older icon (#898). Only a multi-selection needs a tie-breaker.
    int count = 0;
    if (FAILED(view->ItemCount(SVGIO_SELECTION, &count)) || count <= 0)
        return nullptr;
    ComPtr<IShellItem> item;
    int focused = -1;
    if (count > 1 && SUCCEEDED(view->GetFocusedItem(&focused)) && focused >= 0) {
        PITEMID_CHILD child = nullptr;
        if (SUCCEEDED(view->Item(focused, &child)) && child) {
            DWORD state = 0;
            if (SUCCEEDED(view->GetSelectionState(child, &state)) && (state & SVSI_SELECT))
                view->GetItem(focused, IID_PPV_ARGS(&item));
            ::CoTaskMemFree(child);
        }
    }
    if (!item) {
        if (const ComPtr<IShellItemArray> selected = selectedItems(view))
            selected->GetItemAt(0, &item);
    }
    return item;
}

std::optional<std::vector<std::wstring>> selectedFiles(HWND front)
{
    if (!front)
        return std::nullopt;
    const auto onDisk = [](const QStringList& paths) {
        std::vector<std::wstring> files;
        for (const QString& path : paths) {
            std::wstring one = path.toStdWString();
            if (attributesOf(one) != INVALID_FILE_ATTRIBUTES)
                files.push_back(std::move(one));
        }
        return files;
    };
    if (folderview::isOpusLister(front)) {
        const HWND view = folderview::opusTypingView(front);
        const auto selected = view ? filemanager::opusSelection(view) : std::nullopt;
        if (!selected)
            return std::nullopt;
        QStringList paths;
        for (const pathtext::OpusItem& item : *selected)
            paths.append(item.path);
        return onDisk(paths);
    }
    if (filemanager::kindOf(front) == filemanager::Kind::Arke) {
        const std::optional<QStringList> selected = filemanager::arkeSelection(front);
        return selected ? std::optional(onDisk(*selected)) : std::nullopt;
    }
    HWND tab = nullptr; // the desktop
    if (folderview::desktopHostOf(front) != folderview::DesktopHost::Shell) {
        wchar_t name[32] {};
        ::GetClassNameW(front, name, static_cast<int>(std::size(name)));
        if (std::wstring_view(name) != L"CabinetWClass")
            return std::nullopt;
        tab = ::FindWindowExW(front, nullptr, L"ShellTabWindowClass", nullptr);
        if (!tab)
            return std::nullopt;
    }
    const ComCallLimit limit(std::chrono::seconds(3)); // once, at a key press: many files may be selected
    const ComPtr<IShellBrowser> browser = browserOf(tab, limit);
    ComPtr<IShellView> shellView;
    ComPtr<IFolderView2> view;
    if (!browser || FAILED(browser->QueryActiveShellView(&shellView)) || !shellView || FAILED(shellView.As(&view)))
        return std::nullopt;
    std::vector<std::wstring> files;
    DWORD count = 0;
    if (const ComPtr<IShellItemArray> selected = selectionOf(view.Get()); selected && SUCCEEDED(selected->GetCount(&count))) {
        for (DWORD i = 0; i < count && !limit.passed(); ++i) {
            ComPtr<IShellItem> item;
            if (FAILED(selected->GetItemAt(i, &item)))
                continue;
            if (std::wstring path = nameOf(item.Get(), SIGDN_FILESYSPATH); !path.empty())
                files.push_back(std::move(path));
        }
    }
    return files;
}

struct Reader::Found {
    HWND tab = nullptr;
    ComPtr<IShellBrowser> browser;
    // Opus and Arke: what was selected the last time it was asked, and the one shown.
    QSet<QString> opusSelected;
    QString opusShown;
    Item arkeItem; // ... as it was read, while it stays the one
    filedialog::SelectionReader dialog; // standard Open/Save dialog's Shell view (#845)
};

Reader::Reader() : m_found(std::make_unique<Found>()) {}

Reader::~Reader() = default;

void Reader::clear()
{
    m_found->tab = nullptr;
    m_found->browser.Reset();
    m_found->opusSelected.clear();
    m_found->opusShown.clear();
    m_found->arkeItem = {};
    m_found->dialog.clear();
}

std::optional<Item> Reader::readOpus(HWND view)
{
    const auto selected = filemanager::opusSelection(view);
    if (!selected)
        return std::nullopt;
    const qsizetype at = pathtext::opusPick(*selected, m_found->opusSelected, m_found->opusShown);
    m_found->opusSelected.clear();
    for (const pathtext::OpusItem& one : *selected)
        m_found->opusSelected.insert(one.path);
    if (at < 0)
        return std::nullopt;
    m_found->opusShown = selected->at(at).path;
    Item item;
    item.name = selected->at(at).name.toStdWString();
    // Inside a zip, on a phone, on an FTP site Opus names what the disk does
    // not have. A zip file itself is a file, as it is on the disk.
    const std::wstring path = m_found->opusShown.toStdWString();
    if (const DWORD attributes = attributesOf(path); attributes != INVALID_FILE_ATTRIBUTES) {
        item.path = path;
        item.folder = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }
    wchar_t cls[32] {};
    if (::GetClassNameW(view, cls, int(std::size(cls))) > 0)
        item.singleColumn = std::wstring_view(cls) == L"dopus.filedisplay";
    return item;
}

void Reader::startAt(const std::wstring& path)
{
    m_found->opusSelected.clear();
    m_found->opusShown = QString::fromStdWString(path);
}

// Arke: asked by a message, answered at once; no window of its own to hold.
std::optional<Item> Reader::readArke(HWND window)
{
    const std::optional<QStringList> selected = filemanager::arkeSelection(window);
    if (!selected)
        return std::nullopt;
    const qsizetype at = pathtext::pickSelected(*selected, m_found->opusSelected, m_found->opusShown);
    m_found->opusSelected = QSet<QString>(selected->begin(), selected->end());
    if (at < 0)
        return std::nullopt;
    m_found->opusShown = selected->at(at);
    const std::wstring path = m_found->opusShown.toStdWString();
    if (m_found->arkeItem.path != path) { // the disk asked only for another one
        const DWORD attributes = attributesOf(path);
        m_found->arkeItem = {path, QFileInfo(m_found->opusShown).fileName().toStdWString(),
            attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0};
    }
    return m_found->arkeItem;
}

std::optional<Item> Reader::readDialog(HWND dialog, HWND view)
{
    const std::optional<filedialog::SelectedItem> selected = m_found->dialog.read(dialog, view);
    m_unanswered = m_found->dialog.unanswered();
    if (!selected)
        return std::nullopt;
    return Item {
        .path = selected->path,
        .name = selected->name,
        .folder = selected->folder,
        .singleColumn = selected->singleColumn,
    };
}

Item describe(IShellItem* chosen)
{
    Item item;
    item.path = nameOf(chosen, SIGDN_FILESYSPATH);
    item.name = nameOf(chosen, SIGDN_NORMALDISPLAY);
    SFGAOF attributes = 0;
    if (SUCCEEDED(chosen->GetAttributes(SFGAO_FOLDER | SFGAO_STREAM | SFGAO_FILESYSTEM, &attributes)))
        item.folder = (attributes & SFGAO_FOLDER) && !(attributes & SFGAO_STREAM);
    if (item.folder || (!item.path.empty() && (attributes & SFGAO_FILESYSTEM)))
        return item;

    // Windows compressed folders expose virtual children. Walk up to the
    // physical archive instead of guessing from a displayed (possibly hidden)
    // extension. A regular folder named *.zip is not an archive.
    ComPtr<IShellItem> current = chosen;
    std::wstring relative;
    for (int depth = 0; depth < 64; ++depth) {
        const auto part = nameOf(current.Get(), SIGDN_PARENTRELATIVEPARSING);
        if (part.empty() || part == L"." || part == L".." || part.find_first_of(L"\\/:") != std::wstring::npos)
            break;
        relative = relative.empty() ? part : part + L'\\' + relative;
        ComPtr<IShellItem> parent;
        if (FAILED(current->GetParent(&parent)) || !parent)
            break;
        const auto path = nameOf(parent.Get(), SIGDN_FILESYSPATH);
        if (!path.empty()) {
            const DWORD flags = attributesOf(path);
            if (flags != INVALID_FILE_ATTRIBUTES && !(flags & FILE_ATTRIBUTE_DIRECTORY)) {
                item.path = path;
                item.archiveMember = std::move(relative);
            }
            break;
        }
        current = std::move(parent);
    }
    return item;
}

std::optional<Item> Reader::read(HWND tab)
{
    if (tab && folderview::isOpusFileDisplay(::GetAncestor(tab, GA_ROOT), tab))
        return readOpus(tab);
    if (tab && filemanager::kindOf(tab) == filemanager::Kind::Arke)
        return readArke(tab);
    if (tab && folderview::inShellView(tab)) {
        if (const HWND root = ::GetAncestor(tab, GA_ROOT); folderview::isShellFileDialog(root))
            return readDialog(root, tab);
    }
    const ComCallLimit limit(kAnswerLimit);
    if (!m_found->browser || m_found->tab != tab) {
        m_found->tab = tab;
        m_found->browser = browserOf(tab, limit);
        m_found->opusSelected.clear();
        m_found->opusShown.clear();
    }
    ComPtr<IShellView> shellView;
    ComPtr<IFolderView2> view;
    if (!m_found->browser || FAILED(m_found->browser->QueryActiveShellView(&shellView)) || !shellView
        || FAILED(shellView.As(&view))) {
        // For whoever finds Space dead there: said once, until it answers again.
        if (!std::exchange(m_unanswered, true))
            qInfo("ExplorerSelection: Explorer did not hand out the view of %s (%s): nothing to preview",
                tab ? "a folder window" : "the desktop", m_found->browser ? "no active view" : "not found among its windows");
        clear(); // Explorer started again, the tab closed: found anew next time
        return std::nullopt;
    }
    m_unanswered = false;
    const ComPtr<IShellItem> chosen = chosenIn(view.Get());
    if (!chosen)
        return std::nullopt;
    Item item = describe(chosen.Get());
    if (tab) {
        UINT mode = 0;
        if (SUCCEEDED(view->GetCurrentViewMode(&mode)))
            item.singleColumn = mode == FVM_DETAILS || mode == FVM_CONTENT;
    }
    return item;
}

} // namespace ws::explorerselection
