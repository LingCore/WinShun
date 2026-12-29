#include "ShellBridge.h"

#include "DesktopLayer.h"
#include "ExplorerLaunch.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <commoncontrols.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <chrono>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace deskbox {
namespace {

std::atomic<std::uint64_t> g_nextIconId {1};

int bucketIconSize(int pixelSize) noexcept
{
    if (pixelSize <= 20) return 20;
    if (pixelSize <= 28) return 28;
    if (pixelSize <= 36) return 36;
    if (pixelSize <= 52) return 52;
    if (pixelSize <= 64) return 64;
    return 96;
}

std::int64_t fileTimeToUnixSec(const FILETIME& ft) noexcept
{
    const std::uint64_t ticks = (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    constexpr std::uint64_t kEpochDiff = 116'444'736'000'000'000ULL;
    if (ticks < kEpochDiff)
        return 0;
    return static_cast<std::int64_t>((ticks - kEpochDiff) / 10'000'000ULL);
}

std::wstring lowerExtOf(const std::wstring& name, bool isFolder)
{
    if (isFolder)
        return {};
    const std::size_t dot = name.rfind(L'.');
    if (dot == std::wstring::npos || dot == 0 || dot + 1 >= name.size())
        return {};
    std::wstring ext = name.substr(dot + 1);
    ::CharLowerBuffW(ext.data(), static_cast<DWORD>(ext.size()));
    return ext;
}

std::shared_ptr<IconBitmap> hbitmapToPremultiplied(HBITMAP hbmp)
{
    if (!hbmp)
        return nullptr;
    BITMAP bm {};
    if (!::GetObjectW(hbmp, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0)
        return nullptr;

    const int w = bm.bmWidth;
    const int h = bm.bmHeight;
    BITMAPINFO bi {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    auto out = std::make_shared<IconBitmap>();
    out->id = g_nextIconId.fetch_add(1, std::memory_order_relaxed);
    out->width = w;
    out->height = h;
    out->pixels.resize(static_cast<std::size_t>(w) * h * 4);

    HDC hdc = ::GetDC(nullptr);
    const int got = ::GetDIBits(hdc, hbmp, 0, static_cast<UINT>(h), out->pixels.data(), &bi, DIB_RGB_COLORS);
    ::ReleaseDC(nullptr, hdc);
    if (got == 0)
        return nullptr;

    // Check if bitmap has non-zero alpha; older non-alpha bitmaps need alpha=255.
    bool anyAlpha = false;
    bool alreadyPremul = true;
    for (std::size_t i = 0; i < out->pixels.size(); i += 4) {
        const std::uint8_t a = out->pixels[i + 3];
        if (a != 0)
            anyAlpha = true;
        if (out->pixels[i] > a || out->pixels[i + 1] > a || out->pixels[i + 2] > a)
            alreadyPremul = false;
    }
    if (!anyAlpha) {
        for (std::size_t i = 0; i < out->pixels.size(); i += 4)
            out->pixels[i + 3] = 255;
    } else if (!alreadyPremul) {
        for (std::size_t i = 0; i < out->pixels.size(); i += 4) {
            const std::uint32_t a = out->pixels[i + 3];
            out->pixels[i + 0] = static_cast<std::uint8_t>((out->pixels[i + 0] * a + 127u) / 255u);
            out->pixels[i + 1] = static_cast<std::uint8_t>((out->pixels[i + 1] * a + 127u) / 255u);
            out->pixels[i + 2] = static_cast<std::uint8_t>((out->pixels[i + 2] * a + 127u) / 255u);
        }
    }
    return out;
}

std::shared_ptr<IconBitmap> hiconToBitmap(HICON hicon, int pixelSize)
{
    if (!hicon || pixelSize <= 0)
        return nullptr;
    BITMAPINFO bi {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = pixelSize;
    bi.bmiHeader.biHeight = -pixelSize;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC memDC = ::CreateCompatibleDC(nullptr);
    HBITMAP dib = memDC ? ::CreateDIBSection(memDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!dib || !bits) {
        if (memDC) ::DeleteDC(memDC);
        return nullptr;
    }
    std::memset(bits, 0, static_cast<std::size_t>(pixelSize) * pixelSize * 4);
    HGDIOBJ old = ::SelectObject(memDC, dib);
    ::DrawIconEx(memDC, 0, 0, hicon, pixelSize, pixelSize, 0, nullptr, DI_NORMAL);
    ::SelectObject(memDC, old);
    ::DeleteDC(memDC);

    auto out = hbitmapToPremultiplied(dib);
    ::DeleteObject(dib);
    return out;
}

class SimpleDropSource final : public IDropSource {
public:
    explicit SimpleDropSource(std::function<bool(POINT)> hit) : m_desktopHit(std::move(hit)) {}
    std::optional<POINT> desktopPoint;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
    {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropSource) {
            *ppv = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG n = --m_ref;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL fEscapePressed, DWORD grfKeyState) override
    {
        if (fEscapePressed || (grfKeyState & MK_RBUTTON))
            return DRAGDROP_S_CANCEL;
        if (grfKeyState & MK_LBUTTON)
            return S_OK;
        if (const auto pt = desktopUnderCursor()) {
            desktopPoint = pt;
            return DRAGDROP_S_CANCEL;
        }
        return DRAGDROP_S_DROP;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override
    {
        if (!desktopUnderCursor())
            return DRAGDROP_S_USEDEFAULTCURSORS;
        ::SetCursor(::LoadCursorW(nullptr, IDC_ARROW));
        return S_OK;
    }

private:
    std::optional<POINT> desktopUnderCursor() const
    {
        POINT pt {};
        if (m_desktopHit && ::GetCursorPos(&pt) && m_desktopHit(pt))
            return pt;
        return std::nullopt;
    }

    std::function<bool(POINT)> m_desktopHit;
    std::atomic<ULONG> m_ref {1};
};

} // namespace

std::vector<FileEntry> enumerateFolder(const std::wstring& folderPath, bool* exists)
{
    std::vector<FileEntry> out;
    if (exists) *exists = false;
    if (folderPath.empty())
        return out;

    const DWORD attrs = ::GetFileAttributesW(folderPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0)
        return out;
    if (exists) *exists = true;

    std::wstring base = folderPath;
    while (base.size() > 3 && (base.back() == L'\\' || base.back() == L'/'))
        base.pop_back();
    const std::wstring pattern = (base.back() == L'\\') ? (base + L"*") : (base + L"\\*");

    WIN32_FIND_DATAW fd {};
    HANDLE h = ::FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE)
        return out;

    do {
        const std::wstring name(fd.cFileName);
        if (name == L"." || name == L"..")
            continue;
        if ((fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0)
            continue;

        FileEntry e;
        e.name = name;
        e.isFolder = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        e.fullPath = (base.back() == L'\\') ? (base + name) : (base + L"\\" + name);
        e.ext = lowerExtOf(name, e.isFolder);
        e.sizeBytes = e.isFolder ? 0 : ((static_cast<std::uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow);
        e.modifiedSec = fileTimeToUnixSec(fd.ftLastWriteTime);
        out.push_back(std::move(e));
    } while (::FindNextFileW(h, &fd));
    ::FindClose(h);
    return out;
}

bool shellOpenRecycleBin()
{
    SHELLEXECUTEINFOW sei {};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"open";
    sei.lpFile = L"explorer.exe";
    sei.lpParameters = L"shell:RecycleBinFolder";
    sei.nShow = SW_SHOWNORMAL;
    return ::ShellExecuteExW(&sei) != FALSE;
}

std::optional<std::wstring> createUniqueSubfolder(const std::wstring& parentDir, bool chinese)
{
    if (parentDir.empty())
        return std::nullopt;
    const std::filesystem::path base(parentDir);
    const std::wstring baseName = chinese ? L"\u65b0\u5efa\u6587\u4ef6\u5939" : L"New folder";
    std::error_code ec;
    for (int i = 1; i < 1000; ++i) {
        const std::wstring name = i == 1 ? baseName : (baseName + L" (" + std::to_wstring(i) + L")");
        const std::filesystem::path target = base / name;
        if (!std::filesystem::exists(target, ec) && std::filesystem::create_directory(target, ec))
            return target.wstring();
    }
    return std::nullopt;
}

std::optional<std::wstring> createUniqueTextFile(const std::wstring& parentDir, bool chinese)
{
    if (parentDir.empty())
        return std::nullopt;
    const std::filesystem::path base(parentDir);
    const std::wstring baseStem = chinese ? L"\u65b0\u5efa\u6587\u672c\u6587\u6863" : L"New Text Document";
    std::error_code ec;
    for (int i = 1; i < 1000; ++i) {
        const std::wstring name = i == 1 ? (baseStem + L".txt") : (baseStem + L" (" + std::to_wstring(i) + L").txt");
        const std::filesystem::path target = base / name;
        if (std::filesystem::exists(target, ec))
            continue;
        HANDLE h = ::CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            ::CloseHandle(h);
            return target.wstring();
        }
    }
    return std::nullopt;
}

std::optional<std::wstring> createUniqueMarkdownFile(const std::wstring& parentDir, bool chinese)
{
    if (parentDir.empty())
        return std::nullopt;
    const std::filesystem::path base(parentDir);
    const std::wstring baseStem = chinese ? L"\u65b0\u5efa\u7b14\u8bb0" : L"New Note";
    std::error_code ec;
    for (int i = 1; i < 1000; ++i) {
        const std::wstring name = i == 1 ? (baseStem + L".md") : (baseStem + L" (" + std::to_wstring(i) + L").md");
        const std::filesystem::path target = base / name;
        if (std::filesystem::exists(target, ec))
            continue;
        HANDLE h = ::CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            ::CloseHandle(h);
            return target.wstring();
        }
    }
    return std::nullopt;
}

HRESULT openTerminalAt(const std::wstring& dir)
{
    if (dir.empty())
        return E_INVALIDARG;
    // Start both terminals outside the plugin job, including the fallback.
    wchar_t wt[MAX_PATH] {};
    const DWORD length = ::SearchPathW(nullptr, L"wt.exe", nullptr, MAX_PATH, wt, nullptr);
    if (length && length < MAX_PATH) {
        const auto args = L"-d \"" + dir + (dir.ends_with(L'\\') ? L"\\\"" : L"\"");
        if (SUCCEEDED(ws::explorer::execute(wt, args, {})))
            return S_OK;
    }
    wchar_t system[MAX_PATH] {};
    const UINT size = ::GetSystemDirectoryW(system, MAX_PATH);
    if (!size || size >= MAX_PATH)
        return HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
    return ws::explorer::execute(std::wstring(system) + L"\\WindowsPowerShell\\v1.0\\powershell.exe", {}, dir);
}

bool showFileProperties(const std::wstring& path, HWND owner)
{
    if (path.empty())
        return false;
    SHELLEXECUTEINFOW sei {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_INVOKEIDLIST;
    sei.hwnd = detachedPopupOwner(owner);
    sei.lpVerb = L"properties";
    sei.lpFile = path.c_str();
    sei.nShow = SW_SHOW;
    return ::ShellExecuteExW(&sei) != FALSE;
}

static HGLOBAL fileDropBlock(const FilePaths& paths)
{
    if (paths.empty())
        return nullptr;
    std::size_t chars = 1; // trailing double-null
    for (const std::wstring& p : paths)
        chars += p.size() + 1;
    const std::size_t totalBytes = sizeof(DROPFILES) + chars * sizeof(wchar_t);

    HGLOBAL hDrop = ::GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, totalBytes);
    if (!hDrop)
        return nullptr;
    if (void* mem = ::GlobalLock(hDrop)) {
        auto* df = static_cast<DROPFILES*>(mem);
        df->pFiles = sizeof(DROPFILES);
        df->fWide = TRUE;
        wchar_t* dst = reinterpret_cast<wchar_t*>(static_cast<std::uint8_t*>(mem) + sizeof(DROPFILES));
        for (const std::wstring& p : paths) {
            std::memcpy(dst, p.c_str(), (p.size() + 1) * sizeof(wchar_t));
            dst += p.size() + 1;
        }
        *dst = L'\0';
        ::GlobalUnlock(hDrop);
    } else {
        ::GlobalFree(hDrop);
        return nullptr;
    }

    return hDrop;
}

bool copyFilesToClipboard(const FilePaths& paths)
{
    HGLOBAL hDrop = fileDropBlock(paths);
    if (!hDrop)
        return false;
    if (!::OpenClipboard(nullptr)) {
        ::GlobalFree(hDrop);
        return false;
    }
    ::EmptyClipboard();
    if (!::SetClipboardData(CF_HDROP, hDrop)) {
        ::GlobalFree(hDrop);
        ::CloseClipboard();
        return false;
    }
    const UINT cfEffect = ::RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    if (HGLOBAL hEff = ::GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD))) {
        if (DWORD* p = static_cast<DWORD*>(::GlobalLock(hEff))) {
            *p = DROPEFFECT_COPY;
            ::GlobalUnlock(hEff);
            if (!::SetClipboardData(cfEffect, hEff))
                ::GlobalFree(hEff);
        } else {
            ::GlobalFree(hEff);
        }
    }
    ::CloseClipboard();
    return true;
}

bool clipboardHasFiles()
{
    return ::IsClipboardFormatAvailable(CF_HDROP) != FALSE;
}

bool pasteFilesFromClipboard(const std::wstring& targetDir, HWND owner)
{
    if (targetDir.empty() || !clipboardHasFiles())
        return false;
    std::vector<std::wstring> files;
    bool cutMode = false;
    if (!::OpenClipboard(owner))
        return false;
    if (HANDLE hDrop = ::GetClipboardData(CF_HDROP)) {
        if (auto drop = static_cast<HDROP>(::GlobalLock(hDrop))) {
            const UINT count = ::DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0);
            files.reserve(count);
            for (UINT i = 0; i < count; ++i) {
                const UINT len = ::DragQueryFileW(drop, i, nullptr, 0);
                if (len > 0) {
                    std::wstring p(len, L'\0');
                    ::DragQueryFileW(drop, i, p.data(), len + 1);
                    files.push_back(std::move(p));
                }
            }
            ::GlobalUnlock(hDrop);
        }
    }
    const UINT cfEffect = ::RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    if (HANDLE hEff = ::GetClipboardData(cfEffect)) {
        if (const auto* eff = static_cast<const DWORD*>(::GlobalLock(hEff))) {
            cutMode = (*eff & DROPEFFECT_MOVE) != 0 && (*eff & DROPEFFECT_COPY) == 0;
            ::GlobalUnlock(hEff);
        }
    }
    ::CloseClipboard();
    if (files.empty())
        return false;
    return shellTransferFiles(files, targetDir, !cutMode, owner);
}

bool renameFileOrFolder(const std::wstring& fullPath, const std::wstring& newLeafName, std::wstring* errorOut)
{
    if (fullPath.empty() || newLeafName.empty())
        return false;
    if (newLeafName == L"." || newLeafName == L".." || newLeafName.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos) {
        if (errorOut) *errorOut = L"invalid filename characters";
        return false;
    }
    const std::filesystem::path src(fullPath);
    const std::filesystem::path dst = src.parent_path() / newLeafName;
    if (src == dst)
        return true;
    std::error_code ec;
    // Allow case-only rename on Windows; refuse overwriting a different existing file.
    const bool sameCaseInsensitive = ::CompareStringOrdinal(src.c_str(), -1, dst.c_str(), -1, TRUE) == CSTR_EQUAL;
    if (!sameCaseInsensitive && std::filesystem::exists(dst, ec)) {
        if (errorOut) *errorOut = L"target already exists";
        return false;
    }
    if (::MoveFileExW(src.c_str(), dst.c_str(), 0))
        return true;
    if (errorOut) *errorOut = L"MoveFileExW failed (" + std::to_wstring(::GetLastError()) + L")";
    return false;
}

std::wstring openTarget(const std::wstring& path)
{
    // Only inspect a shortcut on activation, on the request STA. The host
    // selects the user's file manager for directories, not for .lnk files.
    // Keep programs, arguments and special Shell objects intact.
    if (_wcsicmp(::PathFindExtensionW(path.c_str()), L".lnk") != 0)
        return path;
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> persist;
    wchar_t target[MAX_PATH] {};
    wchar_t args[MAX_PATH] {};
    if (FAILED(::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))
        || FAILED(link.As(&persist)) || FAILED(persist->Load(path.c_str(), STGM_READ))
        || FAILED(link->GetArguments(args, MAX_PATH)) || args[0]
        || link->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH) != S_OK
        || ::PathIsRelativeW(target) || ::PathIsNetworkPathW(target) || !::PathIsDirectoryW(target))
        return path;
    return target;
}

HRESULT shellOpenPath(const std::wstring& path)
{
    return path.empty() ? E_INVALIDARG : ws::explorer::execute(path, {}, {});
}

HRESULT shellRevealPath(const std::wstring& path)
{
    if (path.empty())
        return E_INVALIDARG;
    PIDLIST_ABSOLUTE pidl = nullptr;
    const HRESULT parsed = ::SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr);
    if (FAILED(parsed) || !pidl)
        return FAILED(parsed) ? parsed : E_FAIL;
    const HRESULT hr = ::SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
    ::CoTaskMemFree(pidl);
    return hr;
}

namespace {
class RecycleSink : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                     IFileOperationProgressSink> {
public:
    HRESULT result = E_ABORT;

    IFACEMETHODIMP PreDeleteItem(DWORD flags, IShellItem*) override
    {
        // Veto any permanent-delete step, including a retry without recycling.
        return (flags & TSF_DELETE_RECYCLE_IF_POSSIBLE) ? S_OK : E_ABORT;
    }
    IFACEMETHODIMP PostDeleteItem(DWORD, IShellItem*, HRESULT hr, IShellItem* recycled) override
    {
        result = FAILED(hr) ? hr : recycled ? S_OK : E_ABORT;
        return S_OK;
    }
    IFACEMETHODIMP PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP StartOperations() override { return S_OK; }
    IFACEMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
    IFACEMETHODIMP PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP UpdateProgress(UINT, UINT) override { return S_OK; }
    IFACEMETHODIMP ResetTimer() override { return S_OK; }
    IFACEMETHODIMP PauseTimer() override { return S_OK; }
    IFACEMETHODIMP ResumeTimer() override { return S_OK; }
};
} // namespace

HRESULT recycleBackup(const std::filesystem::path& path)
{
    const auto root = path.root_path().wstring();
    if (root.empty() || ::GetDriveTypeW(root.c_str()) != DRIVE_FIXED)
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    SHQUERYRBINFO bin {sizeof(bin)};
    HRESULT hr = ::SHQueryRecycleBinW(root.c_str(), &bin);
    if (FAILED(hr))
        return hr;
    const auto sink = Microsoft::WRL::Make<RecycleSink>();
    if (!sink)
        return E_OUTOFMEMORY;
    ComPtr<IFileOperation> op;
    ComPtr<IShellItem> item;
    BOOL aborted = FALSE;
    if (FAILED(hr = ::CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op)))
        || FAILED(hr = ::SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item)))
        || FAILED(hr = op->SetOperationFlags(FOFX_RECYCLEONDELETE | FOF_ALLOWUNDO | FOF_NO_UI | FOFX_EARLYFAILURE))
        || FAILED(hr = op->DeleteItem(item.Get(), sink.Get()))
        || FAILED(hr = op->PerformOperations())
        || FAILED(hr = op->GetAnyOperationsAborted(&aborted)))
        return hr;
    return aborted ? E_ABORT : sink->result;
}

bool shellTrashFiles(const std::vector<std::wstring>& files, HWND owner)
{
    if (files.empty())
        return false;
    ComPtr<IFileOperation> op;
    if (FAILED(::CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op))))
        return false;
    op->SetOwnerWindow(detachedPopupOwner(owner));
    op->SetOperationFlags(FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE | FOF_WANTNUKEWARNING);
    for (const auto& file : files) {
        ComPtr<IShellItem> item;
        if (FAILED(::SHCreateItemFromParsingName(file.c_str(), nullptr, IID_PPV_ARGS(&item)))
            || FAILED(op->DeleteItem(item.Get(), nullptr)))
            return false;
    }
    BOOL aborted = TRUE;
    return SUCCEEDED(op->PerformOperations()) && SUCCEEDED(op->GetAnyOperationsAborted(&aborted)) && !aborted;
}

bool shellTransferFiles(const std::vector<std::wstring>& files, const std::wstring& targetDir, bool copy, HWND owner)
{
    if (files.empty() || targetDir.empty())
        return false;
    // Explorer's desktop combines the current user's files and all-users
    // shortcuts. Never move a public shortcut out from under other accounts.
    if (!copy) {
        const auto shared = publicDesktopFolder();
        for (const auto& file : files) {
            const auto parent = std::filesystem::path(file).lexically_normal().parent_path();
            if (!shared.empty() && ::CompareStringOrdinal(parent.c_str(), -1, shared.c_str(), -1, TRUE) == CSTR_EQUAL)
                return false;
        }
    }
    ComPtr<IFileOperation> op;
    if (FAILED(::CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op))))
        return false;
    op->SetOwnerWindow(detachedPopupOwner(owner));
    op->SetOperationFlags(FOF_ALLOWUNDO | FOF_NOCONFIRMMKDIR | FOF_RENAMEONCOLLISION);
    ComPtr<IShellItem> dstFolder;
    if (FAILED(::SHCreateItemFromParsingName(targetDir.c_str(), nullptr, IID_PPV_ARGS(&dstFolder))))
        return false;
    // Queue the whole selection before doing anything. A missing source
    // must not turn a failed batch into a successful move of the other files.
    for (const auto& file : files) {
        ComPtr<IShellItem> item;
        if (FAILED(::SHCreateItemFromParsingName(file.c_str(), nullptr, IID_PPV_ARGS(&item))))
            return false;
        const HRESULT hr = copy ? op->CopyItem(item.Get(), dstFolder.Get(), nullptr, nullptr)
                                : op->MoveItem(item.Get(), dstFolder.Get(), nullptr, nullptr);
        if (FAILED(hr))
            return false;
    }
    BOOL aborted = TRUE;
    return SUCCEEDED(op->PerformOperations()) && SUCCEEDED(op->GetAnyOperationsAborted(&aborted)) && !aborted;
}

namespace {

constexpr UINT kIdFirst = 1;
constexpr UINT kIdLast = 0x7FFF;

bool buildShellMenu(HWND owner, const std::wstring& path, UINT flags, ComPtr<IContextMenu>& cm, HMENU& menu)
{
    if (!owner || path.empty())
        return false;
    PIDLIST_ABSOLUTE fullPidl = nullptr;
    if (FAILED(::SHParseDisplayName(path.c_str(), nullptr, &fullPidl, 0, nullptr)) || !fullPidl)
        return false;

    ComPtr<IShellFolder> folder;
    PCUITEMID_CHILD child = nullptr;
    HRESULT hr = ::SHBindToParent(fullPidl, IID_PPV_ARGS(&folder), &child);
    if (FAILED(hr) || !folder || !child) {
        ::CoTaskMemFree(fullPidl);
        return false;
    }

    hr = folder->GetUIObjectOf(owner, 1, &child, IID_IContextMenu, nullptr, reinterpret_cast<void**>(cm.GetAddressOf()));
    ::CoTaskMemFree(fullPidl);
    if (FAILED(hr) || !cm)
        return false;

    menu = ::CreatePopupMenu();
    if (!menu)
        return false;
    if (FAILED(cm->QueryContextMenu(menu, 0, kIdFirst, kIdLast, flags)) || ::GetMenuItemCount(menu) <= 0) {
        ::DestroyMenu(menu);
        return false;
    }

    return true;
}

struct MenuHandler {
    ComPtr<IContextMenu2> menu2;
    ComPtr<IContextMenu3> menu3;
};

LRESULT CALLBACK desktopMenuProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto* handler = reinterpret_cast<MenuHandler*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (handler && (msg == WM_INITMENUPOPUP || msg == WM_DRAWITEM || msg == WM_MEASUREITEM || msg == WM_MENUCHAR)) {
        if (handler->menu3) {
            LRESULT result = 0;
            if (SUCCEEDED(handler->menu3->HandleMenuMsg2(msg, wp, lp, &result)))
                return result;
        } else if (handler->menu2 && SUCCEEDED(handler->menu2->HandleMenuMsg(msg, wp, lp))) {
            return 0;
        }
    }
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}

using MenuState = DesktopMenu::State;

// Only the plain Open command belongs to the host. Keep Open With,
// Run as administrator and other extension commands with the Shell.
std::optional<MenuState> localCommand(IContextMenu* cm, UINT offset)
{
    wchar_t wide[128] {};
    if (SUCCEEDED(cm->GetCommandString(offset, GCS_VERBW, nullptr, reinterpret_cast<char*>(wide), 127))) {
        if (::lstrcmpiW(wide, L"open") == 0)
            return MenuState::Open;
        if (::lstrcmpiW(wide, L"rename") == 0)
            return MenuState::Rename;
    }
    // Some extensions only supply the ANSI canonical verb.
    char verb[128] {};
    if (SUCCEEDED(cm->GetCommandString(offset, GCS_VERBA, nullptr, verb, 127))) {
        if (::_stricmp(verb, "open") == 0)
            return MenuState::Open;
        if (::_stricmp(verb, "rename") == 0)
            return MenuState::Rename;
    }
    return std::nullopt;
}

MenuState trackDesktopMenu(DesktopMenu& request, HWND popup, bool extended)
{
    ComPtr<IContextMenu> cm;
    HMENU native = nullptr;
    const UINT flags = CMF_ITEMMENU | CMF_CANRENAME | (extended ? CMF_EXTENDEDVERBS : 0);
    if (!buildShellMenu(popup, request.path, flags, cm, native))
        return MenuState::Unavailable;
    const std::unique_ptr<std::remove_pointer_t<HMENU>, decltype(&::DestroyMenu)> menu(native, ::DestroyMenu);
    MenuHandler handler;
    if (FAILED(cm.As(&handler.menu3)))
        cm.As(&handler.menu2);
    request.loadMs = ::GetTickCount64() - request.started;
    if (!::IsWindowVisible(request.owner) || ::GetForegroundWindow() != request.foreground || !request.startTracking())
        return MenuState::Canceled;

    // A menu needs a window on its own thread to receive dynamic submenu
    // messages. Do not attach this thread's input queue to the desktop.
    ::SetWindowLongPtrW(popup, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&handler));
    ::SetLayeredWindowAttributes(popup, 0, 0, LWA_ALPHA);
    ::ShowWindow(popup, SW_SHOW);
    ::SetForegroundWindow(popup);
    const POINT pt = request.point;
    const UINT cmd = ::TrackPopupMenuEx(native, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, popup, nullptr);
    ::SetWindowLongPtrW(popup, GWLP_USERDATA, 0);
    if (cmd < kIdFirst || cmd > kIdLast || request.state != MenuState::Tracking)
        return MenuState::Canceled;

    DWORD mask = CMIC_MASK_NOASYNC;
    if (::GetKeyState(VK_SHIFT) < 0)
        mask |= CMIC_MASK_SHIFT_DOWN;
    if (::GetKeyState(VK_CONTROL) < 0)
        mask |= CMIC_MASK_CONTROL_DOWN;
    const auto result = request.invoke(cm.Get(), cmd - kIdFirst, mask);
    // Cut/copy may use delayed rendering. Keep the clipboard valid after this STA exits.
    if (::GetWindowThreadProcessId(::GetClipboardOwner(), nullptr) == ::GetCurrentThreadId())
        ::OleFlushClipboard();
    return result;
}

void followSystemMenuTheme()
{
    // Like WindowEffects::setMenuTheme, but leave light/dark selection to
    // Windows. Ordinal 135 expects TRUE on 1809 and AllowDark (1) thereafter.
    static std::once_flag once;
    std::call_once(once, [] {
        using SetMode = int(WINAPI*)(int);
        using Flush = void(WINAPI*)();
        const auto theme = ::LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!theme)
            return;
        if (const auto set = reinterpret_cast<SetMode>(::GetProcAddress(theme, MAKEINTRESOURCEA(135)))) {
            set(1);
            if (const auto flush = reinterpret_cast<Flush>(::GetProcAddress(theme, MAKEINTRESOURCEA(136))))
                flush();
        }
    });
}

void runDesktopMenu(DesktopMenu& request, bool extended)
{
    if (FAILED(::OleInitialize(nullptr))) {
        request.failWhileLoading();
        return;
    }
    followSystemMenuTheme();
    WNDCLASSW wc {};
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = L"WinShunDeskBoxShellMenu";
    wc.lpfnWndProc = desktopMenuProc;
    ::RegisterClassW(&wc);
    HWND popup = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED, wc.lpszClassName, L"", WS_POPUP,
        request.point.x, request.point.y, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
    MenuState result = MenuState::Unavailable;
    if (popup) {
        request.popup = popup;
        try {
            result = trackDesktopMenu(request, popup, extended);
        } catch (...) {
            ::SetWindowLongPtrW(popup, GWLP_USERDATA, 0);
            if (request.state == MenuState::Tracking)
                result = MenuState::Canceled;
        }
        request.popup = nullptr;
        ::DestroyWindow(popup);
    }
    if (result == MenuState::Unavailable)
        request.failWhileLoading();
    else if (result == MenuState::Canceled)
        request.cancel();
    else {
        auto expected = MenuState::Tracking;
        request.state.compare_exchange_strong(expected, result);
    }
    ::OleUninitialize();
}

} // namespace

DesktopMenu::State DesktopMenu::invoke(IContextMenu* menu, UINT offset, DWORD flags)
{
    if (const auto command = localCommand(menu, offset))
        return *command;

    CMINVOKECOMMANDINFOEX info {};
    info.cbSize = sizeof(info);
    info.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE | flags;
    info.hwnd = detachedPopupOwner(owner);
    info.lpVerb = MAKEINTRESOURCEA(offset);
    info.lpVerbW = MAKEINTRESOURCEW(offset);
    info.nShow = SW_SHOWNORMAL;
    info.ptInvoke = point;
    invocation = menu->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&info));
    if (invocation == E_ABORT || invocation == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        return State::Canceled;
    return FAILED(invocation) ? State::InvokeFailed : State::Invoked;
}

bool DesktopMenu::startTracking()
{
    auto expected = State::Loading;
    return state.compare_exchange_strong(expected, State::Tracking);
}

bool DesktopMenu::failWhileLoading()
{
    auto expected = State::Loading;
    return state.compare_exchange_strong(expected, State::Unavailable);
}

void DesktopMenu::cancel()
{
    auto expected = State::Loading;
    if (state.compare_exchange_strong(expected, State::Canceled))
        return;
    expected = State::Tracking;
    if (state.compare_exchange_strong(expected, State::Canceled)) {
        if (HWND hwnd = popup.load())
            ::PostMessageW(hwnd, WM_CANCELMODE, 0, 0);
    }
}

std::shared_ptr<DesktopMenu> openDesktopMenu(HWND owner, POINT screenPt, const std::wstring& path, bool extended, UINT readyMessage)
{
    auto request = std::make_shared<DesktopMenu>();
    request->owner = owner;
    request->path = path;
    request->point = screenPt;
    request->foreground = ::GetForegroundWindow();
    request->started = ::GetTickCount64();
    // A hung shell extension must not create an unbounded queue of workers.
    static std::atomic<int> workers {0};
    if (workers.fetch_add(1) < 2) {
        try {
            std::thread([request, extended, readyMessage] {
                runDesktopMenu(*request, extended);
                --workers;
                DWORD process = 0;
                if (::GetWindowThreadProcessId(request->owner, &process) && process == ::GetCurrentProcessId())
                    ::PostMessageW(request->owner, readyMessage, 0, 0);
            }).detach();
            return request;
        } catch (const std::system_error&) {
        }
    }
    --workers;
    request->failWhileLoading();
    ::PostMessageW(owner, readyMessage, 0, 0);
    return request;
}

DesktopMenu::State showNativeContextMenu(HWND owner, POINT screenPt, const std::wstring& path)
{
    followSystemMenuTheme();
    WNDCLASSW wc {};
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = L"WinShunDeskBoxShellMenu";
    wc.lpfnWndProc = desktopMenuProc;
    ::RegisterClassW(&wc);
    const HWND popupOwner = detachedPopupOwner(owner);
    HWND popup = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED, wc.lpszClassName, L"", WS_POPUP,
        screenPt.x, screenPt.y, 1, 1, popupOwner, nullptr, wc.hInstance, nullptr);
    if (!popup)
        return MenuState::Unavailable;
    struct PopupGuard {
        HWND hwnd;
        ~PopupGuard() { ::DestroyWindow(hwnd); }
    } popupGuard {popup};

    ComPtr<IContextMenu> cm;
    HMENU menu = nullptr;
    if (!buildShellMenu(popup, path, CMF_NORMAL | CMF_EXPLORE, cm, menu))
        return MenuState::Unavailable;
    MenuHandler handler;
    if (FAILED(cm.As(&handler.menu3)))
        cm.As(&handler.menu2);
    ::SetWindowLongPtrW(popup, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&handler));
    ::SetLayeredWindowAttributes(popup, 0, 0, LWA_ALPHA);
    ::ShowWindow(popup, SW_SHOW);
    ::SetForegroundWindow(popup);
    const UINT cmd = ::TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, screenPt.x, screenPt.y, popup, nullptr);
    ::SetWindowLongPtrW(popup, GWLP_USERDATA, 0);
    DesktopMenu request;
    request.owner = popupOwner;
    request.point = screenPt;
    const auto result = cmd >= kIdFirst && cmd <= kIdLast
        ? request.invoke(cm.Get(), cmd - kIdFirst, 0) : MenuState::Canceled;
    ::DestroyMenu(menu);
    return result;
}

static void attachDragImage(IDataObject* data, const FileDragImage& image)
{
    const int side = image.side;
    if (side <= 0 || image.pixels.size() != static_cast<std::size_t>(side) * side)
        return;
    ComPtr<IDragSourceHelper> helper;
    if (FAILED(::CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&helper))))
        return;

    BITMAPINFO info {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = side;
    info.bmiHeader.biHeight = -side;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = ::CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap)
        return;

    // InitializeFromBitmap premultiplies once itself. Passing D2D pixels
    // directly would darken antialiased edges and translucent shortcuts.
    auto* out = static_cast<std::uint32_t*>(bits);
    for (const auto pixel : image.pixels) {
        const unsigned a = pixel >> 24;
        if (a == 0 || a == 255) {
            *out++ = a ? pixel : 0;
            continue;
        }
        const auto channel = [a](unsigned v) { return std::min(255u, ((v & 255u) * 255u + a / 2) / a); };
        *out++ = (a << 24) | (channel(pixel >> 16) << 16) | (channel(pixel >> 8) << 8) | channel(pixel);
    }

    SHDRAGIMAGE drag {{side, side}, image.hotspot, bitmap, CLR_NONE};
    if (FAILED(helper->InitializeFromBitmap(&drag, data)))
        ::DeleteObject(bitmap);
}

HRESULT createFileDragData(const FilePaths& paths, IDataObject** result, const FileDragImage& image)
{
    if (!result)
        return E_POINTER;
    *result = nullptr;
    if (paths.empty())
        return E_INVALIDARG;

    // Like platform/DragOut, use desktop-relative PIDLs. Public and personal
    // shortcuts, or search results, can have completely different parents.
    struct Pidls {
        std::vector<PIDLIST_ABSOLUTE> items;
        ~Pidls()
        {
            for (auto item : items)
                ::CoTaskMemFree(item);
        }
    } owned;
    owned.items.reserve(paths.size());
    std::vector<PCUITEMID_CHILD> children;
    FilePaths native;
    for (auto path : paths) {
        std::ranges::replace(path, L'/', L'\\');
        PIDLIST_ABSOLUTE pidl = nullptr;
        const HRESULT hr = ::SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr);
        if (FAILED(hr) || !pidl)
            return FAILED(hr) ? hr : E_FAIL;
        owned.items.push_back(pidl);
        children.push_back(reinterpret_cast<PCUITEMID_CHILD>(pidl));
        native.push_back(std::move(path));
    }
    PIDLIST_ABSOLUTE root = nullptr;
    HRESULT hr = ::SHGetKnownFolderIDList(FOLDERID_Desktop, 0, nullptr, &root);
    if (FAILED(hr))
        return hr;
    ComPtr<IDataObject> data;
    hr = ::SHCreateDataObject(root, static_cast<UINT>(children.size()), children.data(), nullptr, IID_PPV_ARGS(&data));
    ::CoTaskMemFree(root);
    if (FAILED(hr))
        return hr;
    FORMATETC format {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium {};
    medium.tymed = TYMED_HGLOBAL;
    medium.hGlobal = fileDropBlock(native);
    if (!medium.hGlobal)
        return E_OUTOFMEMORY;
    hr = data->SetData(&format, &medium, TRUE);
    if (FAILED(hr)) {
        ::ReleaseStgMedium(&medium);
        return hr;
    }
    if (paths.size() == 1)
        attachDragImage(data.Get(), image);
    *result = data.Detach();
    return S_OK;
}

FileDragResult startShellFileDrag(const FilePaths& paths, std::function<bool(POINT)> desktopHit, const FileDragImage& image)
{
    ComPtr<IDataObject> data;
    HRESULT hr = createFileDragData(paths, data.GetAddressOf(), image);
    if (FAILED(hr))
        return {hr};

    ComPtr<SimpleDropSource> source;
    source.Attach(new SimpleDropSource(std::move(desktopHit)));
    DWORD effect = DROPEFFECT_NONE;
    hr = ::SHDoDragDrop(nullptr, data.Get(), source.Get(), DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK, &effect);
    return {hr, source->desktopPoint};
}

// ---- IconCache ----------------------------------------------------------------

IconCache::IconCache(std::function<void()> onIconReady)
    : m_onReady(std::move(onIconReady))
{
}

IconCache::~IconCache()
{
    {
        const std::lock_guard lock(m_mutex);
        m_stop = true;
    }
    m_cv.notify_all();
    if (m_worker.joinable())
        m_worker.join();
}

std::shared_ptr<const IconBitmap> IconCache::getOrRequest(const FileEntry& entry, int pixelSize, bool desktop)
{
    const int clampedSize = desktop ? std::clamp(pixelSize, 16, 256) : bucketIconSize(pixelSize);
    // A changed file at the same path must not inherit a pinned thumbnail.
    std::wstring key = entry.fullPath + (desktop ? L"|desktop|" : L"|") + std::to_wstring(clampedSize);
    if (!entry.isFolder)
        key += L"|" + std::to_wstring(entry.modifiedSec) + L"|" + std::to_wstring(entry.sizeBytes);
    std::thread oldFinished;
    {
        const std::lock_guard lock(m_mutex);
        if (auto it = m_cache.find(key); it != m_cache.end()) {
            m_lru.splice(m_lru.begin(), m_lru, it->second.second);
            return it->second.first;
        }
        if (!m_pending.contains(key) && !m_stop) {
            m_pending[key] = true;
            m_queue.push_back(Request {key, entry.fullPath, entry.isFolder, clampedSize, desktop});
            if (!m_workerRunning) {
                oldFinished = std::move(m_worker);
                m_workerRunning = true;
                m_worker = std::thread([this] { workerLoop(); });
            } else {
                m_cv.notify_one();
            }
        }
    }
    if (oldFinished.joinable())
        oldFinished.join();
    return nullptr;
}

void IconCache::trimLocked(std::size_t keepRecent)
{
    // Leave room for new arrivals between paints even when more than a
    // cacheful of older icons is still on screen.
    auto tail = m_lru.end();
    for (auto remaining = m_lru.size(); remaining > keepRecent; --remaining) {
        const auto it = m_cache.find(*--tail);
        if (it->second.first.use_count() == 1) {
            m_cache.erase(it);
            tail = m_lru.erase(tail);
        }
    }
}

void IconCache::trimIdle(std::size_t maxKeep)
{
    const std::lock_guard lock(m_mutex);
    trimLocked(maxKeep);
    if (m_queue.empty())
        m_queue.shrink_to_fit();
}

void IconCache::clear()
{
    const std::lock_guard lock(m_mutex);
    m_cache.clear();
    m_lru.clear();
    m_pending.clear();
    m_queue.clear();
    m_queue.shrink_to_fit();
}

void IconCache::workerLoop()
{
    try {
        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        for (;;) {
            Request req;
            {
                std::unique_lock lock(m_mutex);
                m_cv.wait_for(lock, std::chrono::seconds(10), [this] { return m_stop || !m_queue.empty(); });
                if (m_stop || m_queue.empty()) {
                    m_workerRunning = false;
                    break;
                }
                req = std::move(m_queue.front());
                m_queue.pop_front();
            }
            auto bmp = extractIcon(req.path, req.isFolder, req.pixelSize, req.desktop);
            bool notify = false;
            {
                const std::lock_guard lock(m_mutex);
                m_pending.erase(req.key);
                if (bmp && bmp->valid()) {
                    if (auto it = m_cache.find(req.key); it != m_cache.end()) {
                        it->second.first = bmp;
                        m_lru.splice(m_lru.begin(), m_lru, it->second.second);
                    } else {
                        trimLocked(kRecentEntries - 1);
                        m_lru.push_front(req.key);
                        m_cache.emplace(req.key, std::make_pair(std::move(bmp), m_lru.begin()));
                    }
                    notify = true;
                }
            }
            if (notify && m_onReady)
                m_onReady();
        }
        if (SUCCEEDED(com))
            ::CoUninitialize();
    } catch (...) {
        const std::lock_guard lock(m_mutex);
        m_workerRunning = false;
    }
}

// Ask the Shell for the shortcut's own overlay, including any system customizations.
// IShellItemImageFactory by itself normally supplies just the target's artwork.
static std::shared_ptr<IconBitmap> desktopShortcut(const std::wstring& path, int pixelSize)
{
    SHFILEINFOW info {};
    if (!::SHGetFileInfoW(path.c_str(), 0, &info, sizeof(info),
            SHGFI_SYSICONINDEX | SHGFI_ICON | SHGFI_ADDOVERLAYS | SHGFI_OVERLAYINDEX))
        return {};
    if (info.hIcon)
        ::DestroyIcon(info.hIcon);
    const auto index = static_cast<unsigned>(info.iIcon);
    const UINT overlay = INDEXTOOVERLAYMASK((index >> 24));
    for (int size : {SHIL_LARGE, SHIL_EXTRALARGE, SHIL_JUMBO}) {
        ComPtr<IImageList> list;
        int width = 0, height = 0;
        if (FAILED(::SHGetImageList(size, IID_PPV_ARGS(&list))) || FAILED(list->GetIconSize(&width, &height))
            || width < pixelSize || height < pixelSize)
            continue;
        HICON icon = nullptr;
        if (SUCCEEDED(list->GetIcon(index & 0xffffff, ILD_TRANSPARENT | overlay, &icon)) && icon) {
            // Preserve the Shell bitmap's native pixels. Direct2D scales it once
            // with interpolation instead of DrawIconEx's jagged integer stretch.
            auto bitmap = hiconToBitmap(icon, width);
            ::DestroyIcon(icon);
            return bitmap;
        }
    }
    return {};
}

std::shared_ptr<IconBitmap> IconCache::extractIcon(const std::wstring& path, bool isFolder, int pixelSize, bool desktop)
{
    if (desktop && !isFolder && lowerExtOf(path, false) == L"lnk") {
        if (auto bitmap = desktopShortcut(path, pixelSize))
            return bitmap;
    }
    // Prefer IShellItemImageFactory for crisp DPI-scaled icons & thumbnails.
    ComPtr<IShellItemImageFactory> factory;
    if (SUCCEEDED(::SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&factory))) && factory) {
        HBITMAP hbmp = nullptr;
        const SIZE sz {pixelSize, pixelSize};
        // Keep only the requested resolution. BIGGERSIZEOK can give us a
        // 96 px thumbnail for every 52 px tile in a window.
        const SIIGBF flags = isFolder ? SIIGBF_ICONONLY : SIIGBF_RESIZETOFIT;
        if (SUCCEEDED(factory->GetImage(sz, flags, &hbmp)) && hbmp) {
            auto out = hbitmapToPremultiplied(hbmp);
            ::DeleteObject(hbmp);
            if (out && out->valid())
                return out;
        }
    }

    // Fallback: SHGetFileInfoW icon.
    SHFILEINFOW sfi {};
    const UINT flags = SHGFI_ICON | (pixelSize <= 24 ? SHGFI_SMALLICON : SHGFI_LARGEICON);
    if (::SHGetFileInfoW(path.c_str(), isFolder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi), flags) && sfi.hIcon) {
        auto out = hiconToBitmap(sfi.hIcon, pixelSize);
        ::DestroyIcon(sfi.hIcon);
        return out;
    }
    return nullptr;
}

// ---- MultiFolderWatcher -------------------------------------------------------

MultiFolderWatcher::MultiFolderWatcher(std::function<void(std::set<std::wstring>)> onChanged)
    : m_onChanged(std::move(onChanged))
    , m_wakeEvent(::CreateEventW(nullptr, FALSE, FALSE, nullptr))
{
}

MultiFolderWatcher::~MultiFolderWatcher()
{
    {
        const std::lock_guard lock(m_mutex);
        m_stop = true;
    }
    if (m_wakeEvent)
        ::SetEvent(m_wakeEvent);
    if (m_thread.joinable())
        m_thread.join();
    if (m_wakeEvent)
        ::CloseHandle(m_wakeEvent);
}

void MultiFolderWatcher::setFolders(std::set<std::wstring> folders)
{
    bool startThread = false;
    {
        const std::lock_guard lock(m_mutex);
        if (m_stop || folders == m_desired)
            return;
        m_desired = std::move(folders);
        m_dirty = true;
        if (!m_desired.empty() && !m_thread.joinable())
            startThread = true;
    }
    if (startThread)
        m_thread = std::thread([this] { run(); });
    else if (m_wakeEvent)
        ::SetEvent(m_wakeEvent);
}

void MultiFolderWatcher::run()
{
    struct Slot {
        std::wstring path;
        HANDLE dir = INVALID_HANDLE_VALUE;
        HANDLE event = nullptr;
        OVERLAPPED ov {};
        alignas(DWORD) std::uint8_t buffer[4096] {};
        bool armed = false;

        ~Slot()
        {
            if (dir != INVALID_HANDLE_VALUE) {
                if (armed)
                    ::CancelIoEx(dir, &ov);
                ::CloseHandle(dir);
            }
            if (event)
                ::CloseHandle(event);
        }
    };

    auto arm = [](Slot& s) {
        s.ov = {};
        s.ov.hEvent = s.event;
        ::ResetEvent(s.event);
        s.armed = ::ReadDirectoryChangesW(s.dir, s.buffer, sizeof(s.buffer), FALSE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE,
            nullptr, &s.ov, nullptr) != FALSE;
        return s.armed;
    };

    try {
        std::vector<std::unique_ptr<Slot>> watchSlots;
        std::set<std::wstring> pendingChanged;
        auto lastChange = std::chrono::steady_clock::now();

        for (;;) {
            bool stopNow = false;
            bool syncSlots = false;
            std::set<std::wstring> desired;
            {
                const std::lock_guard lock(m_mutex);
                stopNow = m_stop;
                if (m_dirty) {
                    syncSlots = true;
                    m_dirty = false;
                    desired = m_desired;
                }
            }
            if (stopNow)
                break;

            if (syncSlots) {
                std::erase_if(watchSlots, [&](const std::unique_ptr<Slot>& s) { return !desired.contains(s->path); });
                for (const std::wstring& path : desired) {
                    if (watchSlots.size() >= MAXIMUM_WAIT_OBJECTS - 1)
                        break;
                    const bool exists = std::ranges::any_of(watchSlots, [&](const auto& s) { return s->path == path; });
                    if (exists)
                        continue;
                    HANDLE dir = ::CreateFileW(path.c_str(), FILE_LIST_DIRECTORY,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
                    if (dir == INVALID_HANDLE_VALUE)
                        continue;
                    HANDLE ev = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
                    if (!ev) {
                        ::CloseHandle(dir);
                        continue;
                    }
                    auto s = std::make_unique<Slot>();
                    s->path = path;
                    s->dir = dir;
                    s->event = ev;
                    if (arm(*s))
                        watchSlots.push_back(std::move(s));
                }
            }

            std::vector<HANDLE> handles;
            handles.reserve(1 + watchSlots.size());
            handles.push_back(m_wakeEvent);
            for (const auto& s : watchSlots)
                handles.push_back(s->event);

            const DWORD timeout = pendingChanged.empty() ? INFINITE : 180u;
            const DWORD wait = ::WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), FALSE, timeout);
            if (wait == WAIT_OBJECT_0) {
                continue;
            }
            if (wait > WAIT_OBJECT_0 && wait < WAIT_OBJECT_0 + handles.size()) {
                const std::size_t idx = static_cast<std::size_t>(wait - WAIT_OBJECT_0 - 1);
                Slot& s = *watchSlots[idx];
                DWORD bytes = 0;
                if (::GetOverlappedResult(s.dir, &s.ov, &bytes, FALSE)) {
                    pendingChanged.insert(s.path);
                    lastChange = std::chrono::steady_clock::now();
                }
                if (!arm(s))
                    watchSlots.erase(watchSlots.begin() + static_cast<std::ptrdiff_t>(idx));
                continue;
            }
            if (wait == WAIT_TIMEOUT && !pendingChanged.empty()) {
                if (std::chrono::steady_clock::now() - lastChange >= std::chrono::milliseconds(160)) {
                    std::set<std::wstring> batch;
                    batch.swap(pendingChanged);
                    if (m_onChanged)
                        m_onChanged(std::move(batch));
                }
            }
        }
    } catch (...) {
    }
}

// ---- BoxDropTarget ------------------------------------------------------------

BoxDropTarget::BoxDropTarget(Callbacks cb) : m_cb(std::move(cb)) {}

HRESULT STDMETHODCALLTYPE BoxDropTarget::QueryInterface(REFIID riid, void** ppv)
{
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IDropTarget) {
        *ppv = static_cast<IDropTarget*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE BoxDropTarget::AddRef() { return ++m_ref; }

ULONG STDMETHODCALLTYPE BoxDropTarget::Release()
{
    const ULONG n = --m_ref;
    if (n == 0) delete this;
    return n;
}

bool BoxDropTarget::hasFiles(IDataObject* pDataObj)
{
    if (!pDataObj)
        return false;
    FORMATETC fmt {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    return pDataObj->QueryGetData(&fmt) == S_OK;
}

std::vector<std::wstring> BoxDropTarget::extractFiles(IDataObject* pDataObj)
{
    std::vector<std::wstring> out;
    if (!pDataObj)
        return out;
    FORMATETC fmt {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM stg {};
    if (FAILED(pDataObj->GetData(&fmt, &stg)))
        return out;
    if (HDROP hdrop = static_cast<HDROP>(::GlobalLock(stg.hGlobal))) {
        const UINT count = ::DragQueryFileW(hdrop, 0xFFFFFFFFu, nullptr, 0);
        out.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            const UINT len = ::DragQueryFileW(hdrop, i, nullptr, 0);
            if (len > 0) {
                std::wstring path(len, L'\0');
                ::DragQueryFileW(hdrop, i, path.data(), len + 1);
                out.push_back(std::move(path));
            }
        }
        ::GlobalUnlock(stg.hGlobal);
    }
    ::ReleaseStgMedium(&stg);
    return out;
}

namespace {

DWORD dropEffect(DWORD keys, DWORD allowed)
{
    if ((keys & MK_CONTROL) || !(allowed & DROPEFFECT_MOVE))
        return allowed & DROPEFFECT_COPY;
    return DROPEFFECT_MOVE;
}

} // namespace

DWORD BoxDropTarget::feedback(DWORD keys, DWORD allowed, POINTL pt)
{
    const DWORD effect = m_accepting ? dropEffect(keys, allowed) : DROPEFFECT_NONE;
    // Give hover-switching a chance even on a read-only tab, then check the current tab.
    if (m_cb.onDragFeedback)
        m_cb.onDragFeedback(effect != DROPEFFECT_NONE, effect == DROPEFFECT_COPY, POINT {pt.x, pt.y});
    return effect && (!m_cb.canAccept || m_cb.canAccept()) ? effect : DROPEFFECT_NONE;
}

HRESULT STDMETHODCALLTYPE BoxDropTarget::DragEnter(IDataObject* data, DWORD keys, POINTL pt, DWORD* effect)
{
    m_accepting = hasFiles(data);
    *effect = feedback(keys, *effect, pt);
    return S_OK;
}

HRESULT STDMETHODCALLTYPE BoxDropTarget::DragOver(DWORD keys, POINTL pt, DWORD* effect)
{
    *effect = feedback(keys, *effect, pt);
    return S_OK;
}

HRESULT STDMETHODCALLTYPE BoxDropTarget::DragLeave()
{
    m_accepting = false;
    if (m_cb.onDragFeedback)
        m_cb.onDragFeedback(false, false, POINT {0, 0});
    return S_OK;
}

HRESULT STDMETHODCALLTYPE BoxDropTarget::Drop(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect)
{
    const DWORD effect = m_accepting && (!m_cb.canAccept || m_cb.canAccept())
        ? dropEffect(grfKeyState, *pdwEffect) : DROPEFFECT_NONE;
    DragLeave();
    // IFileOperation handles the move itself. Never ask the source to delete its copy.
    *pdwEffect = DROPEFFECT_NONE;
    if (effect && m_cb.onDropFiles) {
        const auto files = extractFiles(pDataObj);
        if (!files.empty() && m_cb.onDropFiles(files, effect == DROPEFFECT_COPY, {pt.x, pt.y}) && effect == DROPEFFECT_COPY)
            *pdwEffect = DROPEFFECT_COPY;
    }
    return S_OK;
}

} // namespace deskbox
