// Multi-window STA UI thread managing desktop box HWNDs, direct manipulation
// (drag/resize/snap), OLE drag-in/drag-out, folder watchers, Peek topmost mode,
// Privacy shield, and inline Pinyin filtering for winshun.deskbox.
#pragma once

#include "BoxRenderer.h"
#include "DesktopLayer.h"
#include "Look.h"
#include "Model.h"
#include "PopupMenu.h"
#include "RenameEditor.h"
#include "ShellBridge.h"
#include "WallpaperBlur.h"

#include <windows.h>

#include <atomic>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace deskbox {

struct HostSettings {
    bool snapToGrid = true;
    bool showExtensions = false;
    bool defaultListView = false;
    bool doubleClickHide = true;
    bool desktopContextMenu = true;
    int boxOpacityPct = 72;
    int boxBlurPct = 60;
    int edgeExpandDelayMs = 0;
    int edgeCollapseDelayMs = 350;
};

enum class PathAction { Open, Reveal, Terminal };

struct HostCallbacks {
    std::function<void(const LayoutState&)> onLayoutChanged;
    std::function<void(const std::wstring& path, PathAction action)> onOpenPath;
    std::function<void(HWND owner, const std::wstring& path)> onPreview;
    std::function<void(const std::string& boxId, const std::string& tabId)> onEditNote;
    std::function<void(const std::string& boxId)> onOpenManager;
    std::function<void()> onAddNewBox;
    std::function<void()> onPreviewOrganize;
    std::function<void()> onOpenWelcome;
    std::function<void()> onAutoCategorizeDesktop;
    std::function<void()> onUndoOrganize;
    std::function<void(const std::string& boxId)> onRemoveBox;
    std::function<void(bool hide)> onToggleDesktopIcons;
    std::function<void(bool enabled)> onToggleDoubleClickHide;
    std::function<void(bool enabled)> onToggleDesktopContextMenu;
    std::function<void(const std::string& cmd)> onExternalCommand;
    RenameEditor::Rename renameFile;
    std::function<void(const std::string& fullPathUtf8, const std::string& currentLeafUtf8)> onRequestRenameFile;
    std::function<void(const std::string& boxId, const std::string& tabId, const std::string& currentTitle)> onRequestRenameTab;
    std::function<bool()> hasUndoHistory;
    std::function<void(const std::string& boxId, const std::string& tabId)> onRequestSmartRefresh;
    std::function<void(int opacityPct, int blurPct)> onPersistAppearance;
    std::function<void(const std::string& text)> onNotify;
    std::function<void(const std::string& level, const std::string& text)> onLog;
};

class BoxHost {
public:
    BoxHost(std::filesystem::path dataDir, HostCallbacks cb);
    ~BoxHost();

    BoxHost(const BoxHost&) = delete;
    BoxHost& operator=(const BoxHost&) = delete;

    void start(const LayoutState& initialLayout, const Look& look, const HostSettings& settings);
    void stop();

    void applyLayout(const LayoutState& layout);
    void applyLook(const Look& look);
    void applySettings(const HostSettings& settings);
    // Ultra-lightweight live update for opacity & frosted blur sliders: repaints
    // visible boxes immediately without rescanning folders or touching watchers.
    void applyAppearanceValues(int opacityPct, int blurPct, bool schedulePersist = false);
    void setSmartItems(const std::string& tabId, std::vector<FileEntry> items, std::wstring notice = {});
    void setNoteContent(const std::string& tabId, std::wstring text);

    void togglePeek(const std::string& focusBoxId = {});
    void setPeek(bool active, const std::string& focusBoxId = {});
    bool isPeekActive() const noexcept { return m_peekActive.load(); }

    void toggleHidden();
    void togglePrivacy();
    void refreshAllFolders();

private:
    struct BoxWindow;
    using FolderCache = std::map<std::wstring, std::pair<bool, std::vector<FileEntry>>>;

    void uiThreadMain();
    void processSync();
    void rebuildWindows();
    void requestDesktopView();
    void syncDesktopIcons(const LayoutState& layout, FolderCache& cache);
    void dragItems(BoxWindow& bw, const FilePaths& paths);
    bool sameDragView(const BoxWindow& bw) const;
    bool canInsertIcon(const BoxWindow& bw) const;
    void placeReturnedIcon(BoxWindow& bw, const FilePaths& paths, int slot);
    bool reorderItems(BoxWindow& bw, const FilePaths& paths, int slot);
    bool acceptsDrop(const BoxWindow& bw) const;
    void refreshBoxContent(BoxWindow& bw, bool reloadDisk, FolderCache* cache = nullptr);
    void rebuildWatchers();
    void paintBox(BoxWindow& bw);
    void presentBox(BoxWindow& bw);
    void trimIdleResources();
    void applyZOrderAll(bool activateFirst, const std::string& focusBoxId = {});
    void saveAndNotifyLayout(bool immediate = false);
    void flushPendingLayoutSave();
    void flushPendingAppearanceSave();
    void syncAnimationTimerResolution();
    void syncLayoutFromWindowsLocked();
    void watchDesktopParent();
    void reconcileDesktopLayer(HWND host = nullptr);
    void updateDesktopHook();
    void handleDesktopBlankDoubleClick();
    void startFadeIn(BoxWindow& bw);
    bool canEdgeTuck(const BoxWindow& bw) const;
    int edgeExpandDelayMs();
    int edgeCollapseDelayMs();
    void cancelEdgeExpand(BoxWindow& bw);
    void scheduleEdgeTuckIfOutside(BoxWindow& bw);
    void scheduleEdgeTuckForId(const std::string& boxId);
    void setEdgeCapsuleState(BoxWindow& bw, bool capsule);
    BoxWindow* findBoxWindowAtScreen(POINT pt, const std::string& excludeId = {});
    BoxWindow* findBoxHeaderAtScreen(POINT pt, const std::string& excludeId = {});
    std::vector<RectI> siblingRects(const BoxWindow& bw, UINT dpi) const;
    void clearTabDropHighlights();
    void switchActiveTab(BoxWindow& bw, int nextIndex);
    void showTabOverflowMenu(BoxWindow& bw, const RECT& anchorClientRect);

    Lang currentLanguage();
    bool prepareFolder(const BoxWindow& bw, const Tab& tab);
    std::wstring resolveTabFolder(const BoxWindow& bw, const Tab& tab) const;
    std::filesystem::path noteFileForTab(const Tab& tab) const;
    std::wstring loadNoteText(const Tab& tab) const;

    static LRESULT CALLBACK hostWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK boxWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK desktopMouseProc(int nCode, WPARAM wp, LPARAM lp);
    LRESULT handleBoxMessage(BoxWindow& bw, UINT msg, WPARAM wp, LPARAM lp);

    void showBoxHeaderMenu(BoxWindow& bw, POINT screenPt, const RECT* anchorRect = nullptr);
    void showTabContextMenu(BoxWindow& bw, int tabIndex, POINT screenPt);
    bool requestDesktopMenu(BoxWindow& bw, const FileEntry& entry, POINT screenPt);
    void cancelDesktopMenu();
    void checkDesktopMenu(BoxWindow& bw);
    void showItemContextMenu(BoxWindow& bw, const FileEntry& entry, POINT screenPt);
    void openItem(const std::wstring& path);
    void activateItem(BoxWindow& bw, const FileEntry& entry);
    void beginRename(BoxWindow& bw, const FileEntry& entry);
    void toggleRollUp(BoxWindow& bw);
    void openBoxSearch(BoxWindow& bw);
    void closeBoxSearch(BoxWindow& bw, bool clearQuery);
    void updateOtherTabSearchHint(BoxWindow& bw);

    std::filesystem::path m_dataDir;
    HostCallbacks m_cb;
    RenameEditor m_rename;

    std::mutex m_mutex;
    LayoutState m_layout;
    std::string m_storageParent; // UI thread: location used by the current set of windows
    Look m_look;
    HostSettings m_settings;
    std::map<std::string, std::vector<FileEntry>> m_smartCache;
    std::map<std::string, std::wstring> m_smartNotices;
    std::map<std::string, std::wstring> m_noteCache;
    std::set<std::string> m_dirtySmartTabs;
    std::set<std::wstring> m_changedFolders;
    std::string m_pendingFocusBox;
    bool m_dirtyLayout = false;
    bool m_dirtyLook = false;
    bool m_dirtyPaintOnly = false;
    bool m_dirtyRefresh = false;
    bool m_pendingLayoutSave = false;
    bool m_pendingAppearanceSave = false;
    bool m_highResTimerActive = false;

    std::atomic<bool> m_peekActive {false};
    std::atomic<bool> m_stopRequested {false};
    std::atomic<bool> m_iconsDirty {false};
    DWORD m_uiThreadId = 0;
    HWND m_hostHwnd = nullptr;
    UINT m_taskbarMsg = 0;
    HWINEVENTHOOK m_desktopParentHook = nullptr;
    HWINEVENTHOOK m_zOrderHook = nullptr;
    HHOOK m_mouseHook = nullptr;
    int m_reconcilingZOrder = 0;
    bool m_hidIconsForDesktopDblClick = false;
    bool m_menuOpen = false;
    std::shared_ptr<DesktopMenu> m_desktopMenu;
    bool m_dragActive = false;
    enum class FileOrigin { Other, DesktopBox, DesktopIcon };
    FileOrigin m_fileOrigin = FileOrigin::Other;
    struct IconReturn {
        std::string target;
        int slot;
    };
    std::optional<IconReturn> m_restoreIcon;
    BoxWindow* m_dragSource = nullptr;
    std::string m_dragTab;
    std::wstring m_dragFolder;
    int m_reorderSlot = -1;
    std::set<std::wstring> m_placedIcons;
    DesktopView m_desktopView;
    std::future<std::optional<DesktopView>> m_pendingView;

    std::unique_ptr<BoxRenderer> m_renderer;
    std::unique_ptr<IconCache> m_iconCache;
    std::map<std::string, std::unique_ptr<BoxWindow>> m_windows;
    std::unique_ptr<MultiFolderWatcher> m_folderWatcher;
    WallpaperBlurCache m_wallpaperBlur;
    HoverTooltip m_tooltip;
    std::thread m_thread;
};

} // namespace deskbox
