#include "SessionMonitor.h"

#include <appmodel.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <cwctype>
#include <map>
#include <mutex>
#include <unordered_set>

namespace micfeedback {

namespace {

template <class T>
void releaseCom(T*& p) noexcept
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}

std::wstring lowerOf(const std::wstring& s)
{
    std::wstring out = s;
    for (wchar_t& c : out)
        c = static_cast<wchar_t>(std::towlower(c));
    return out;
}

std::wstring baseNameOf(const std::wstring& path)
{
    if (path.empty())
        return {};
    const std::size_t slash = path.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    const std::size_t dot = name.rfind(L'.');
    if (dot != std::wstring::npos && dot > 0 && lowerOf(name.substr(dot)) == L".exe")
        name.resize(dot);
    return name;
}

// Parses an executable name out of a Core Audio session identifier when
// OpenProcess was blocked (e.g. "...|\Device\HarddiskVolume3\...\app.exe%b{...}").
std::wstring nameFromSessionId(const std::wstring& sid)
{
    const std::size_t bar = sid.find(L'|');
    if (bar == std::wstring::npos)
        return {};
    const std::size_t end = sid.find(L"%b", bar + 1);
    const std::wstring path = end == std::wstring::npos ? sid.substr(bar + 1) : sid.substr(bar + 1, end - (bar + 1));
    if (path.empty() || path == L"#")
        return {};
    return baseNameOf(path);
}

bool isGenericHostExe(const std::wstring& exePath, const std::wstring& aumid)
{
    if (!aumid.empty())
        return false;
    const std::wstring base = lowerOf(baseNameOf(exePath));
    return base == L"rundll32" || base == L"svchost" || base == L"dllhost" || base == L"conhost" || base == L"backgroundtaskhost";
}

// Extracts premultiplied 32-bit BGRA pixels from an HBITMAP returned by
// IShellItemImageFactory::GetImage.
IconBitmap bitmapToBgra(HBITMAP hbm)
{
    if (!hbm)
        return {};
    BITMAP bm {};
    if (::GetObjectW(hbm, sizeof bm, &bm) == 0 || bm.bmWidth <= 0 || bm.bmHeight <= 0)
        return {};
    const int w = bm.bmWidth;
    const int h = std::abs(bm.bmHeight);

    BITMAPINFO bi {};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    IconBitmap out;
    out.width = w;
    out.height = h;
    out.bgra.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);

    HDC dc = ::CreateCompatibleDC(nullptr);
    const int lines = dc ? ::GetDIBits(dc, hbm, 0, static_cast<UINT>(h), out.bgra.data(), &bi, DIB_RGB_COLORS) : 0;
    if (dc)
        ::DeleteDC(dc);
    if (lines != h)
        return {};

    // Check if the icon has any non-zero alpha; if all alpha bytes are 0 while
    // RGB has visible pixels (legacy opaque bitmap), force alpha to 255.
    bool anyAlpha = false;
    bool anyRgb = false;
    for (std::size_t i = 0; i < out.bgra.size(); i += 4) {
        if (out.bgra[i + 3] != 0)
            anyAlpha = true;
        if (out.bgra[i] != 0 || out.bgra[i + 1] != 0 || out.bgra[i + 2] != 0)
            anyRgb = true;
    }
    if (!anyAlpha && !anyRgb)
        return {};

    if (!anyAlpha) {
        for (std::size_t i = 0; i < out.bgra.size(); i += 4)
            out.bgra[i + 3] = 255;
    } else {
        // Ensure premultiplied alpha for Direct2D (D2D1_ALPHA_MODE_PREMULTIPLIED).
        // If any channel exceeds alpha, the DIB is straight alpha and must be
        // premultiplied; IShellItemImageFactory commonly returns straight ARGB.
        bool needsPremul = false;
        for (std::size_t i = 0; i < out.bgra.size(); i += 4) {
            const std::uint8_t a = out.bgra[i + 3];
            if (out.bgra[i] > a || out.bgra[i + 1] > a || out.bgra[i + 2] > a) {
                needsPremul = true;
                break;
            }
        }
        if (needsPremul) {
            for (std::size_t i = 0; i < out.bgra.size(); i += 4) {
                const unsigned int a = out.bgra[i + 3];
                out.bgra[i + 0] = static_cast<std::uint8_t>((out.bgra[i + 0] * a + 127u) / 255u);
                out.bgra[i + 1] = static_cast<std::uint8_t>((out.bgra[i + 1] * a + 127u) / 255u);
                out.bgra[i + 2] = static_cast<std::uint8_t>((out.bgra[i + 2] * a + 127u) / 255u);
            }
        }
    }
    return out;
}

IconBitmap loadShellImage(const std::wstring& parsingName, int sizePx)
{
    if (parsingName.empty() || sizePx <= 0)
        return {};
    IShellItemImageFactory* factory = nullptr;
    if (FAILED(::SHCreateItemFromParsingName(parsingName.c_str(), nullptr, IID_PPV_ARGS(&factory))) || !factory)
        return {};
    HBITMAP hbm = nullptr;
    const SIZE sz {sizePx, sizePx};
    const HRESULT hr = factory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbm);
    factory->Release();
    if (FAILED(hr) || !hbm)
        return {};
    IconBitmap out = bitmapToBgra(hbm);
    ::DeleteObject(hbm);
    return out;
}

struct IconCacheEntry {
    IconBitmap bmp;
};

std::mutex g_iconCacheMutex;
std::map<std::pair<std::wstring, int>, IconCacheEntry> g_iconCache;

IconBitmap cachedExtract(const ConsumerApp& app, int sizePx)
{
    const std::pair<std::wstring, int> cacheKey {app.key, sizePx};
    {
        const std::lock_guard lock(g_iconCacheMutex);
        if (const auto it = g_iconCache.find(cacheKey); it != g_iconCache.end())
            return it->second.bmp;
    }
    IconBitmap bmp = extractAppIcon(app.aumid, app.exePath, app.hasOwnIcon, sizePx);
    {
        const std::lock_guard lock(g_iconCacheMutex);
        if (g_iconCache.size() >= 32)
            g_iconCache.clear();
        g_iconCache.emplace(cacheKey, IconCacheEntry {bmp});
    }
    return bmp;
}

void populateProcessDetails(DWORD pid, RawCaptureSession& out)
{
    if (pid == 0) {
        out.accessDenied = true;
        return;
    }
    HANDLE h = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) {
        out.accessDenied = (::GetLastError() == ERROR_ACCESS_DENIED);
        return;
    }

    // Check packaged app AUMID first (handles Store / MSIX apps such as
    // OpenAI.Codex -> Skydive whose helper exe has 0 embedded icons).
    UINT32 aumidLen = 0;
    if (::GetApplicationUserModelId(h, &aumidLen, nullptr) == ERROR_INSUFFICIENT_BUFFER && aumidLen > 1 && aumidLen <= 512) {
        std::wstring aumid(aumidLen, L'\0');
        if (::GetApplicationUserModelId(h, &aumidLen, aumid.data()) == ERROR_SUCCESS && aumidLen > 1) {
            aumid.resize(aumidLen - 1);
            out.aumid = std::move(aumid);
        }
    }

    wchar_t pathBuf[MAX_PATH * 4] {};
    DWORD pathLen = static_cast<DWORD>(std::size(pathBuf));
    if (::QueryFullProcessImageNameW(h, 0, pathBuf, &pathLen) && pathLen > 0) {
        out.exePath.assign(pathBuf, pathLen);
        out.hasOwnIcon = (::ExtractIconExW(out.exePath.c_str(), -1, nullptr, nullptr, 0) > 0);
    }
    ::CloseHandle(h);
}

} // namespace

bool ConsumerSummary::sameMetadata(const ConsumerSummary& other) const noexcept
{
    if (kind != other.kind || totalCount != other.totalCount || queryFailed != other.queryFailed
        || queryError != other.queryError || primaryKey != other.primaryKey || apps.size() != other.apps.size())
        return false;
    for (std::size_t i = 0; i < apps.size(); ++i) {
        if (apps[i].key != other.apps[i].key || apps[i].displayName != other.apps[i].displayName
            || apps[i].accessDenied != other.apps[i].accessDenied)
            return false;
    }
    return true;
}

ConsumerSummary classifySessions(const std::vector<RawCaptureSession>& raw, DWORD selfPid, bool queryFailed, HRESULT queryError)
{
    ConsumerSummary out;
    out.queryFailed = queryFailed;
    out.queryError = queryError;
    if (queryFailed) {
        out.kind = ConsumerKind::Unknown;
        return out;
    }

    std::unordered_set<std::wstring> seenKeys;
    for (const RawCaptureSession& s : raw) {
        if (!s.active || s.systemSounds)
            continue;
        if (s.pid != 0 && s.pid == selfPid)
            continue;

        ConsumerApp app;
        app.pid = s.pid;
        app.exePath = s.exePath;
        app.aumid = s.aumid;
        app.accessDenied = s.accessDenied;
        app.hasOwnIcon = s.hasOwnIcon || !s.aumid.empty();
        app.isGenericHost = isGenericHostExe(s.exePath, s.aumid);

        if (!s.aumid.empty()) {
            app.key = L"aumid:" + lowerOf(s.aumid);
        } else if (!s.exePath.empty()) {
            app.key = L"exe:" + lowerOf(s.exePath);
        } else if (!s.sessionId.empty()) {
            app.key = L"sid:" + lowerOf(s.sessionId);
        } else {
            app.key = L"pid:" + std::to_wstring(s.pid);
        }

        if (!seenKeys.insert(app.key).second)
            continue;

        if (!s.displayName.empty() && s.displayName[0] != L'@') {
            app.displayName = s.displayName;
        } else if (!s.exePath.empty()) {
            app.displayName = baseNameOf(s.exePath);
        } else if (!s.sessionId.empty()) {
            app.displayName = nameFromSessionId(s.sessionId);
        }
        out.apps.push_back(std::move(app));
    }

    out.totalCount = static_cast<int>(out.apps.size());
    if (out.totalCount == 0) {
        out.kind = ConsumerKind::None;
        return out;
    }

    // Prefer a real desktop/packaged app with its own icon ahead of generic
    // Windows host processes (such as rundll32 for Sound Control Panel) for
    // display ordering, while still preserving the exact totalCount.
    std::stable_sort(out.apps.begin(), out.apps.end(), [](const ConsumerApp& a, const ConsumerApp& b) {
        const auto rank = [](const ConsumerApp& c) {
            if (!c.accessDenied && c.hasOwnIcon && !c.isGenericHost)
                return 0;
            if (!c.accessDenied && c.hasOwnIcon)
                return 1;
            if (!c.accessDenied && !c.exePath.empty())
                return 2;
            return 3;
        };
        return rank(a) < rank(b);
    });

    out.primaryKey = out.apps.front().key;
    if (out.totalCount >= 2) {
        out.kind = ConsumerKind::Multiple;
    } else if (!out.apps.front().accessDenied && out.apps.front().hasOwnIcon) {
        out.kind = ConsumerKind::Single;
    } else {
        out.kind = ConsumerKind::Unknown;
    }
    return out;
}

IconBitmap extractAppIcon(const std::wstring& aumid, const std::wstring& exePath, bool hasOwnIcon, int sizePx)
{
    if (!aumid.empty()) {
        IconBitmap bmp = loadShellImage(L"shell:AppsFolder\\" + aumid, sizePx);
        if (!bmp.empty())
            return bmp;
        // Fallback: if AUMID is an auxiliary entrypoint (e.g. PackageFamily!Helper),
        // try the package's main !App entrypoint before giving up.
        const std::size_t bang = aumid.rfind(L'!');
        if (bang != std::wstring::npos && aumid.substr(bang) != L"!App") {
            bmp = loadShellImage(L"shell:AppsFolder\\" + aumid.substr(0, bang) + L"!App", sizePx);
            if (!bmp.empty())
                return bmp;
        }
    }
    if (!exePath.empty() && hasOwnIcon) {
        IconBitmap bmp = loadShellImage(exePath, sizePx);
        if (!bmp.empty())
            return bmp;
    }
    return {};
}

IconBitmap extractSelfAppLogo(int sizePx, const std::wstring& fallbackExePath)
{
    if (sizePx <= 0)
        return {};
    // 1. Fast zero-COM path: read embedded IDI_ICON1 directly from this exe.
    if (HICON hIcon = static_cast<HICON>(::LoadImageW(::GetModuleHandleW(nullptr), L"IDI_ICON1", IMAGE_ICON,
            sizePx, sizePx, LR_DEFAULTCOLOR))) {
        ICONINFO ii {};
        IconBitmap out;
        if (::GetIconInfo(hIcon, &ii)) {
            if (ii.hbmColor)
                out = bitmapToBgra(ii.hbmColor);
            if (ii.hbmColor)
                ::DeleteObject(ii.hbmColor);
            if (ii.hbmMask)
                ::DeleteObject(ii.hbmMask);
        }
        ::DestroyIcon(hIcon);
        if (!out.empty())
            return out;
    }
    // 2. Fallback via Shell image factory on this exe or WinShun.exe.
    wchar_t selfBuf[MAX_PATH * 4] {};
    const DWORD len = ::GetModuleFileNameW(nullptr, selfBuf, static_cast<DWORD>(std::size(selfBuf)));
    const std::wstring selfPath = (len > 0 && len < std::size(selfBuf)) ? std::wstring(selfBuf, len) : std::wstring {};
    const HRESULT comHr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool comInit = SUCCEEDED(comHr);
    IconBitmap out;
    if (!selfPath.empty() && ::ExtractIconExW(selfPath.c_str(), -1, nullptr, nullptr, 0) > 0)
        out = loadShellImage(selfPath, sizePx);
    if (out.empty() && !fallbackExePath.empty())
        out = loadShellImage(fallbackExePath, sizePx);
    if (comInit)
        ::CoUninitialize();
    return out;
}

ConsumerSummary inspectDeviceConsumers(IMMDevice* device, DWORD selfPid, int iconSizePx)
{
    if (!device)
        return {};
    IAudioSessionManager2* mgr = nullptr;
    HRESULT hr = device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void**>(&mgr));
    if (FAILED(hr) || !mgr)
        return classifySessions({}, selfPid, true, hr);

    IAudioSessionEnumerator* enumerator = nullptr;
    hr = mgr->GetSessionEnumerator(&enumerator);
    if (FAILED(hr) || !enumerator) {
        mgr->Release();
        return classifySessions({}, selfPid, true, hr);
    }

    int count = 0;
    hr = enumerator->GetCount(&count);
    if (FAILED(hr)) {
        enumerator->Release();
        mgr->Release();
        return classifySessions({}, selfPid, true, hr);
    }

    std::vector<RawCaptureSession> raw;
    raw.reserve(static_cast<std::size_t>(std::max(count, 0)));
    for (int i = 0; i < count; ++i) {
        IAudioSessionControl* ctrl = nullptr;
        if (FAILED(enumerator->GetSession(i, &ctrl)) || !ctrl)
            continue;
        AudioSessionState st = AudioSessionStateInactive;
        const bool active = SUCCEEDED(ctrl->GetState(&st)) && st == AudioSessionStateActive;
        if (active) {
            RawCaptureSession s;
            s.active = true;
            IAudioSessionControl2* ctrl2 = nullptr;
            if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                s.systemSounds = (ctrl2->IsSystemSoundsSession() == S_OK);
                ctrl2->GetProcessId(&s.pid);
                LPWSTR w = nullptr;
                if (SUCCEEDED(ctrl2->GetSessionIdentifier(&w)) && w) {
                    s.sessionId.assign(w);
                    ::CoTaskMemFree(w);
                }
                w = nullptr;
                if (SUCCEEDED(ctrl2->GetDisplayName(&w)) && w) {
                    s.displayName.assign(w);
                    ::CoTaskMemFree(w);
                }
                ctrl2->Release();
            }
            if (!s.systemSounds && (s.pid == 0 || s.pid != selfPid))
                populateProcessDetails(s.pid, s);
            raw.push_back(std::move(s));
        }
        ctrl->Release();
    }
    enumerator->Release();
    mgr->Release();

    ConsumerSummary summary = classifySessions(raw, selfPid);
    if (!summary.apps.empty()) {
        for (const ConsumerApp& app : summary.apps) {
            if (app.accessDenied || !app.hasOwnIcon)
                continue;
            IconBitmap bmp = cachedExtract(app, iconSizePx);
            if (!bmp.empty()) {
                summary.primaryIcon = std::move(bmp);
                summary.primaryKey = app.key;
                break;
            }
        }
        // If there was 1 active app but its icon could not actually be loaded,
        // downgrade cleanly to Unknown rather than showing a blank slot.
        if (summary.kind == ConsumerKind::Single && summary.primaryIcon.empty())
            summary.kind = ConsumerKind::Unknown;
    }
    return summary;
}

} // namespace micfeedback
