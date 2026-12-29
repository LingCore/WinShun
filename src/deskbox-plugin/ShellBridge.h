// Windows Shell bridge for winshun.deskbox:
//   - Fast folder listing (FindFirstFileExW)
//   - Debounced real-time folder watchers (ReadDirectoryChangesW)
//   - Bounded-LRU async icon & thumbnail cache (IShellItemImageFactory / SHGetFileInfoW)
//   - Native file open, Explorer reveal, Shell context menu (IContextMenu)
//   - Native OLE drag-in (IDropTarget + IFileOperation) and drag-out (SHDoDragDrop)
#pragma once

#include "Matcher.h"

#include <ole2.h>
#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

struct IContextMenu;

namespace deskbox {

// Premultiplied 32-bit BGRA icon/thumbnail bitmap (CPU memory, no GDI handle held).
struct IconBitmap {
    std::uint64_t id = 0;
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> pixels; // BGRA premultiplied, size == width * height * 4

    bool valid() const noexcept { return width > 0 && height > 0 && pixels.size() == static_cast<std::size_t>(width) * height * 4; }
};

// Enumerates visible top-level files and folders in `folderPath`.
std::vector<FileEntry> enumerateFolder(const std::wstring& folderPath, bool* exists = nullptr);

// Opens Windows Recycle Bin in File Explorer.
bool shellOpenRecycleBin();
// Creates a new uniquely-named folder ("新建文件夹" / "New folder") inside `parentDir`.
std::optional<std::wstring> createUniqueSubfolder(const std::wstring& parentDir, bool chinese);
// Creates a new uniquely-named empty text file inside `parentDir`.
std::optional<std::wstring> createUniqueTextFile(const std::wstring& parentDir, bool chinese);
// Creates a new uniquely-named Markdown note (.md) inside `parentDir`.
std::optional<std::wstring> createUniqueMarkdownFile(const std::wstring& parentDir, bool chinese);
// Safely renames `fullPath` to `newLeafName` in the same folder (refuses invalid chars or overwrite).
bool renameFileOrFolder(const std::wstring& fullPath, const std::wstring& newLeafName, std::wstring* errorOut = nullptr);
// Opens Windows Terminal (or PowerShell fallback) at `dir`.
HRESULT openTerminalAt(const std::wstring& dir);
// Opens native Windows File Properties dialog for `path`.
bool showFileProperties(const std::wstring& path, HWND owner = nullptr);
// Copies `paths` as CF_HDROP onto the Windows clipboard (compatible with Explorer, WeChat, browsers).
bool copyFilesToClipboard(const std::vector<std::wstring>& paths);
// Returns true if the Windows clipboard currently contains CF_HDROP files.
bool clipboardHasFiles();
// Pastes CF_HDROP files from the Windows clipboard into `targetDir` via IFileOperation (Explorer Ctrl+Z friendly).
bool pasteFilesFromClipboard(const std::wstring& targetDir, HWND owner = nullptr);

std::wstring openTarget(const std::wstring& path);
// Opens a file/folder with default Windows handler (unelevated user rights).
HRESULT shellOpenPath(const std::wstring& path);
// Opens Explorer and selects `path`.
HRESULT shellRevealPath(const std::wstring& path);
// Moves `files` to Recycle Bin via IFileOperation.
bool shellTrashFiles(const std::vector<std::wstring>& files, HWND owner = nullptr);
HRESULT recycleBackup(const std::filesystem::path& path);
// Copies or moves `files` into `targetDir` via IFileOperation (Explorer Ctrl+Z friendly).
bool shellTransferFiles(const std::vector<std::wstring>& files, const std::wstring& targetDir, bool copy, HWND owner = nullptr);
// A loose icon asks for its menu on a separate STA. All Shell interfaces and
// menu handles stay on that thread. The desktop thread only observes the result.
struct DesktopMenu {
    enum class State { Loading, Tracking, Canceled, Unavailable, Rename, Open, Invoked, InvokeFailed };
    HWND owner = nullptr;
    HWND foreground = nullptr;
    std::wstring path;
    POINT point {};
    ULONGLONG started = 0;
    std::atomic<State> state {State::Loading};
    std::atomic<HWND> popup {nullptr};
    std::atomic<ULONGLONG> loadMs {0};
    HRESULT invocation = S_OK;
    State invoke(IContextMenu* menu, UINT offset, DWORD flags);
    bool startTracking();
    bool failWhileLoading();
    void cancel();
};
DesktopMenu::State showNativeContextMenu(HWND owner, POINT screenPt, const std::wstring& path);
std::shared_ptr<DesktopMenu> openDesktopMenu(HWND owner, POINT screenPt, const std::wstring& path, bool extended, UINT readyMessage);

// A desktop layout drop cancels the Shell operation before it can touch a real file.
struct FileDragResult {
    HRESULT status = E_FAIL;
    std::optional<POINT> desktopPoint;
};
// Non-owning view of one transparent, square, premultiplied BGRA surface.
struct FileDragImage {
    int side = 0;
    POINT hotspot {};
    std::span<const std::uint32_t> pixels;
};
HRESULT createFileDragData(const FilePaths& paths, IDataObject** result, const FileDragImage& image = {});
FileDragResult startShellFileDrag(const FilePaths& paths, std::function<bool(POINT)> desktopHit, const FileDragImage& image);

// Bounded-LRU async icon & thumbnail cache (on-demand STA worker thread with
// 10s idle auto-exit). Displayed icons are shared with the renderer.
class IconCache {
public:
    explicit IconCache(std::function<void()> onIconReady);
    ~IconCache();

    IconCache(const IconCache&) = delete;
    IconCache& operator=(const IconCache&) = delete;

    // Returns cached icon if available; otherwise queues async extraction and returns nullptr.
    std::shared_ptr<const IconBitmap> getOrRequest(const FileEntry& entry, int pixelSize, bool desktop = false);
    void trimIdle(std::size_t maxKeep = 64);
    void clear();

private:
    struct Request {
        std::wstring key;
        std::wstring path;
        bool isFolder = false;
        int pixelSize = 48;
        bool desktop = false;
    };

    void workerLoop();
    static std::shared_ptr<IconBitmap> extractIcon(const std::wstring& path, bool isFolder, int pixelSize, bool desktop);

    void trimLocked(std::size_t keepRecent);
    static constexpr std::size_t kRecentEntries = 128;

    std::function<void()> m_onReady;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_stop = false;
    bool m_workerRunning = false;
    std::list<std::wstring> m_lru;
    std::unordered_map<std::wstring, std::pair<std::shared_ptr<const IconBitmap>, std::list<std::wstring>::iterator>> m_cache;
    std::unordered_map<std::wstring, bool> m_pending;
    std::deque<Request> m_queue;
    std::thread m_worker;
};

// Single-thread multiplexed debounced directory watcher backed by overlapped
// ReadDirectoryChangesW (1 OS thread for all watched folders; 0 threads when empty).
class MultiFolderWatcher {
public:
    explicit MultiFolderWatcher(std::function<void(std::set<std::wstring>)> onChanged);
    ~MultiFolderWatcher();

    MultiFolderWatcher(const MultiFolderWatcher&) = delete;
    MultiFolderWatcher& operator=(const MultiFolderWatcher&) = delete;

    void setFolders(std::set<std::wstring> folders);

private:
    void run();

    std::function<void(std::set<std::wstring>)> m_onChanged;
    std::mutex m_mutex;
    std::set<std::wstring> m_desired;
    bool m_stop = false;
    bool m_dirty = false;
    HANDLE m_wakeEvent = nullptr;
    std::thread m_thread;
};

// OLE IDropTarget for receiving files dragged into a Folder Box.
class BoxDropTarget final : public IDropTarget {
public:
    struct Callbacks {
        std::function<bool()> canAccept;
        std::function<void(bool active, bool copyMode, POINT screenPt)> onDragFeedback;
        std::function<bool(const FilePaths& files, bool copyMode, POINT screenPt)> onDropFiles;
    };

    explicit BoxDropTarget(Callbacks cb);

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    // IDropTarget
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override;
    HRESULT STDMETHODCALLTYPE DragOver(DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override;
    HRESULT STDMETHODCALLTYPE DragLeave() override;
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override;

private:
    static bool hasFiles(IDataObject* pDataObj);
    static std::vector<std::wstring> extractFiles(IDataObject* pDataObj);
    DWORD feedback(DWORD keys, DWORD allowed, POINTL pt);

    std::atomic<ULONG> m_ref {1};
    Callbacks m_cb;
    bool m_accepting = false;
};

} // namespace deskbox
