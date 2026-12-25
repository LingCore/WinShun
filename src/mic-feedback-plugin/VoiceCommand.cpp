#include "VoiceCommand.h"

#include "TextInjector.h"

#include <windows.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace micfeedback {

namespace {

std::string toLowerAscii(std::string_view s)
{
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::wstring toLowerWide(std::wstring_view s)
{
    std::wstring out(s);
    for (wchar_t& c : out)
        c = static_cast<wchar_t>(::towlower(c));
    return out;
}

bool startsWith(std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

bool endsWith(std::string_view text, std::string_view suffix)
{
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool containsAny(std::string_view text, std::initializer_list<const char*> needles)
{
    for (const char* n : needles) {
        if (n && *n && text.find(n) != std::string_view::npos)
            return true;
    }
    return false;
}

std::string trimEdgePunctAndSpace(std::string_view in)
{
    std::string s(in);
    static constexpr const char* kEdgeTokens[] = {
        " ", "\t", "\r", "\n",
        ",", ".", "!", "?", ":", ";", "\"", "'",
        "，", "。", "！", "？", "：", "；", "、", "“", "”", "‘", "’",
    };
    bool changed = true;
    while (changed && !s.empty()) {
        changed = false;
        for (const char* tok : kEdgeTokens) {
            const std::string_view tv(tok);
            if (startsWith(s, tv)) {
                s.erase(0, tv.size());
                changed = true;
            }
            if (endsWith(s, tv)) {
                s.erase(s.size() - tv.size());
                changed = true;
            }
        }
    }
    return s;
}

std::string stripLeadingPolite(std::string s)
{
    static constexpr const char* kPrefixes[] = {
        "请你", "请帮我", "请给我", "麻烦你", "麻烦帮我", "麻烦给我", "麻烦",
        "帮我", "给我", "请", "能不能帮我", "能不能", "可以帮我", "可以",
        "我想", "我要", "去", "快", "马上", "立刻", "立即",
        "please ", "could you ", "can you ", "help me ",
    };
    bool changed = true;
    while (changed) {
        changed = false;
        s = trimEdgePunctAndSpace(s);
        const std::string low = toLowerAscii(s);
        for (const char* p : kPrefixes) {
            const std::string_view pv(p);
            if (startsWith(low, pv) && s.size() > pv.size()) {
                s.erase(0, pv.size());
                changed = true;
                break;
            }
        }
    }
    return trimEdgePunctAndSpace(s);
}

std::string stripTrailingPolite(std::string s)
{
    static constexpr const char* kSuffixes[] = {
        "好吗", "好不好", "可以吗", "行吗", "谢谢", "一下吧", "一下", "吧", "呗", "呀", "啊", "哦", "呢", "了",
        " please", " thanks", " thank you",
    };
    bool changed = true;
    while (changed) {
        changed = false;
        s = trimEdgePunctAndSpace(s);
        const std::string low = toLowerAscii(s);
        for (const char* suf : kSuffixes) {
            const std::string_view sv(suf);
            if (endsWith(low, sv) && s.size() > sv.size()) {
                s.erase(s.size() - sv.size());
                changed = true;
                break;
            }
        }
    }
    return trimEdgePunctAndSpace(s);
}

// Strips a matched prefix (case-insensitive for ASCII) and trims polite edges.
bool stripPrefix(const std::string& raw, const std::string& low, std::initializer_list<const char*> prefixes, std::string& outRest)
{
    for (const char* p : prefixes) {
        const std::string_view pv(p);
        if (startsWith(low, pv)) {
            std::string rest = trimEdgePunctAndSpace(std::string_view(raw).substr(pv.size()));
            rest = stripTrailingPolite(std::move(rest));
            if (!rest.empty()) {
                outRest = std::move(rest);
                return true;
            }
        }
    }
    return false;
}

// Parses natural site-targeted web search phrases such as:
//   "B站搜索原神", "B 站搜索原神", "用知乎搜一下笔记本", "在 GitHub 搜索 WinShun",
//   "去小红书搜成都美食", "打开B站搜黑神话", "github search WinShun",
//   "search github for WinShun".
// Rejects local/system subjects ("文件", "桌面", "内容", "本地", ...) so file
// searches never get misrouted to the browser.
bool tryParseSiteWebSearch(const std::string& raw, const std::string& low, std::string& outSite, std::string& outQuery)
{
    auto cleanSite = [](std::string s) {
        s = trimEdgePunctAndSpace(s);
        // Strip leading prepositions ("用", "在", "到", "打开", "上").
        static constexpr const char* kLead[] = {"打开", "用", "在", "到", "上", "去"};
        bool changed = true;
        while (changed) {
            changed = false;
            for (const char* p : kLead) {
                const std::string_view pv(p);
                if (startsWith(s, pv) && s.size() > pv.size()) {
                    s.erase(0, pv.size());
                    s = trimEdgePunctAndSpace(s);
                    changed = true;
                    break;
                }
            }
        }
        // Strip trailing locatives ("上面", "里面", "网站", "网页", "上", "里", "中").
        static constexpr const char* kTrail[] = {"上面", "里面", "网站", "网页", "上", "里", "中"};
        changed = true;
        while (changed) {
            changed = false;
            for (const char* suf : kTrail) {
                const std::string_view sv(suf);
                if (endsWith(s, sv) && s.size() > sv.size()) {
                    s.erase(s.size() - sv.size());
                    s = trimEdgePunctAndSpace(s);
                    changed = true;
                    break;
                }
            }
        }
        return s;
    };

    auto isBlockedSite = [](const std::string& site) {
        if (site.empty() || site.size() > 30)
            return true;
        const std::string sl = toLowerAscii(site);
        if (startsWith(sl, "把") || containsAny(sl, {
                "的", "，", "。", "、",
                "文件", "文件夹", "文档", "桌面", "下载", "电脑", "本地", "本机", "硬盘", "磁盘", "c盘", "d盘", "e盘", "f盘",
                "内容", "全文", "图片", "照片", "截图", "语音", "历史", "记录", "剪贴板",
                "设置", "选项", "配置", "插件", "软件", "程序", "应用", "进程", "窗口",
                "网页", "网上", "上网", "网络", "帮我", "给我", "一下", "什么", "哪里", "怎么",
                "file", "folder", "local", "content", "desktop", "download", "web", "internet", "settings", "plugin",
            })) {
            return true;
        }
        return false;
    };

    // 1. English forms: "search <site> for <query>" and "<site> search <query>".
    if (startsWith(low, "search ")) {
        const std::size_t forPos = low.find(" for ", 7);
        if (forPos != std::string::npos && forPos > 7) {
            const std::string site = cleanSite(raw.substr(7, forPos - 7));
            const std::string query = stripTrailingPolite(trimEdgePunctAndSpace(raw.substr(forPos + 5)));
            if (!isBlockedSite(site) && !query.empty()) {
                outSite = site;
                outQuery = query;
                return true;
            }
        }
    }
    if (const std::size_t sp = low.find(" search "); sp != std::string::npos && sp > 0) {
        const std::string site = cleanSite(raw.substr(0, sp));
        const std::string query = stripTrailingPolite(trimEdgePunctAndSpace(raw.substr(sp + 8)));
        if (!isBlockedSite(site) && !query.empty()) {
            outSite = site;
            outQuery = query;
            return true;
        }
    }

    // 2. Chinese forms: "[用/在/去/到/打开]<site>[上/里]<搜索动词><query>".
    static constexpr const char* kVerbs[] = {
        "搜索一下", "搜一下", "搜索", "搜下", "搜", "查一下", "查找",
    };
    std::size_t bestPos = std::string::npos;
    std::size_t bestLen = 0;
    for (const char* v : kVerbs) {
        const std::string_view vv(v);
        const std::size_t pos = raw.find(vv);
        if (pos != std::string::npos && pos > 0) {
            if (pos < bestPos || (pos == bestPos && vv.size() > bestLen)) {
                bestPos = pos;
                bestLen = vv.size();
            }
        }
    }
    if (bestPos != std::string::npos) {
        const std::string site = cleanSite(raw.substr(0, bestPos));
        const std::string query = stripTrailingPolite(trimEdgePunctAndSpace(raw.substr(bestPos + bestLen)));
        if (!isBlockedSite(site) && !query.empty()) {
            outSite = site;
            outQuery = query;
            return true;
        }
    }
    return false;
}

// Parses spoken Chinese integer 0..100 ("零".."一百", "五十", "三十五", "十五", "八").
std::optional<int> parseChineseNumber0To100(std::string_view text)
{
    if (text.find("一百") != std::string_view::npos || text.find("100") != std::string_view::npos)
        return 100;

    static constexpr std::pair<const char*, int> kDigits[] = {
        {"零", 0}, {"〇", 0}, {"一", 1}, {"二", 2}, {"两", 2}, {"三", 3},
        {"四", 4}, {"五", 5}, {"六", 6}, {"七", 7}, {"八", 8}, {"九", 9},
    };
    const auto digitAt = [](std::string_view sv, std::size_t& pos) -> int {
        for (const auto& [ch, val] : kDigits) {
            const std::string_view cv(ch);
            if (sv.size() >= pos + cv.size() && sv.compare(pos, cv.size(), cv) == 0) {
                pos += cv.size();
                return val;
            }
        }
        return -1;
    };

    const std::string_view ten("十");
    for (std::size_t i = 0; i < text.size(); ++i) {
        std::size_t p = i;
        if (text.size() >= p + ten.size() && text.compare(p, ten.size(), ten) == 0) {
            p += ten.size();
            const int ones = digitAt(text, p);
            return ones >= 0 ? (10 + ones) : 10;
        }
        const int first = digitAt(text, p);
        if (first >= 0) {
            if (text.size() >= p + ten.size() && text.compare(p, ten.size(), ten) == 0) {
                p += ten.size();
                const int ones = digitAt(text, p);
                return first * 10 + (ones >= 0 ? ones : 0);
            }
            // Spoken "五零" -> 50 or single digit "五" -> 5.
            const int second = digitAt(text, p);
            if (second >= 0)
                return first * 10 + second;
            return first;
        }
    }
    return std::nullopt;
}

// ---- Direct Windows system executors (< 5 ms) -------------------------------

struct ComInitGuard {
    HRESULT hr = E_FAIL;
    ComInitGuard() noexcept { hr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED); }
    ~ComInitGuard() noexcept
    {
        if (hr == S_OK || hr == S_FALSE)
            ::CoUninitialize();
    }
};

bool withEndpointVolume(const std::function<bool(IAudioEndpointVolume*)>& fn)
{
    ComInitGuard com;
    if (FAILED(com.hr) && com.hr != RPC_E_CHANGED_MODE)
        return false;
    IMMDeviceEnumerator* enumerator = nullptr;
    if (FAILED(::CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
            __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator)))
        || !enumerator)
        return false;
    IMMDevice* device = nullptr;
    const HRESULT hrDev = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    enumerator->Release();
    if (FAILED(hrDev) || !device)
        return false;
    IAudioEndpointVolume* vol = nullptr;
    const HRESULT hrVol = device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&vol));
    device->Release();
    if (FAILED(hrVol) || !vol)
        return false;
    const bool ok = fn(vol);
    vol->Release();
    return ok;
}

bool setSystemVolume(int percent, int& outApplied)
{
    const int clamped = std::clamp(percent, 0, 100);
    return withEndpointVolume([&](IAudioEndpointVolume* vol) {
        if (clamped > 0)
            vol->SetMute(FALSE, nullptr);
        if (FAILED(vol->SetMasterVolumeLevelScalar(static_cast<float>(clamped) / 100.f, nullptr)))
            return false;
        outApplied = clamped;
        return true;
    });
}

bool stepSystemVolume(int delta, int& outApplied)
{
    return withEndpointVolume([&](IAudioEndpointVolume* vol) {
        float cur = 0.f;
        if (FAILED(vol->GetMasterVolumeLevelScalar(&cur)))
            return false;
        const int curPct = static_cast<int>(std::lround(cur * 100.f));
        const int target = std::clamp(curPct + delta, 0, 100);
        if (delta > 0 && target > 0)
            vol->SetMute(FALSE, nullptr);
        if (FAILED(vol->SetMasterVolumeLevelScalar(static_cast<float>(target) / 100.f, nullptr)))
            return false;
        outApplied = target;
        return true;
    });
}

bool setSystemMute(bool mute)
{
    return withEndpointVolume([&](IAudioEndpointVolume* vol) {
        return SUCCEEDED(vol->SetMute(mute ? TRUE : FALSE, nullptr));
    });
}

bool setMicMute(bool mute)
{
    const HRESULT initHr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool needUninit = SUCCEEDED(initHr);
    bool ok = false;
    IMMDeviceEnumerator* en = nullptr;
    if (SUCCEEDED(::CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
            __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&en)))
        && en) {
        for (const ERole role : {eConsole, eCommunications}) {
            IMMDevice* dev = nullptr;
            if (SUCCEEDED(en->GetDefaultAudioEndpoint(eCapture, role, &dev)) && dev) {
                IAudioEndpointVolume* vol = nullptr;
                if (SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                        reinterpret_cast<void**>(&vol)))
                    && vol) {
                    if (SUCCEEDED(vol->SetMute(mute ? TRUE : FALSE, nullptr)))
                        ok = true;
                    vol->Release();
                }
                dev->Release();
            }
        }
        en->Release();
    }
    if (needUninit)
        ::CoUninitialize();
    return ok;
}

void sendMediaVirtualKey(WORD vk)
{
    INPUT in[2] {};
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = vk;
    in[1].type = INPUT_KEYBOARD;
    in[1].ki.wVk = vk;
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    ::SendInput(2, in, sizeof(INPUT));
}

bool setWindowsDarkTheme(bool dark)
{
    const DWORD lightVal = dark ? 0u : 1u;
    const wchar_t* subKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
    const LONG r1 = ::RegSetKeyValueW(HKEY_CURRENT_USER, subKey, L"AppsUseLightTheme", REG_DWORD, &lightVal, sizeof lightVal);
    const LONG r2 = ::RegSetKeyValueW(HKEY_CURRENT_USER, subKey, L"SystemUsesLightTheme", REG_DWORD, &lightVal, sizeof lightVal);
    if (r1 != ERROR_SUCCESS && r2 != ERROR_SUCCESS)
        return false;
    DWORD_PTR ignored = 0;
    ::SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
        reinterpret_cast<LPARAM>(L"ImmersiveColorSet"), SMTO_ABORTIFHUNG, 400, &ignored);
    return true;
}

bool setExplorerAdvancedDword(const wchar_t* valueName, DWORD val)
{
    const wchar_t* subKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
    if (::RegSetKeyValueW(HKEY_CURRENT_USER, subKey, valueName, REG_DWORD, &val, sizeof val) != ERROR_SUCCESS)
        return false;
    ::SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    DWORD_PTR ignored = 0;
    ::SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
        reinterpret_cast<LPARAM>(L"ShellState"), SMTO_ABORTIFHUNG, 400, &ignored);
    return true;
}

bool shellOpenTarget(const std::wstring& target, const std::wstring& args = {})
{
    const HINSTANCE res = ::ShellExecuteW(nullptr, L"open", target.c_str(),
        args.empty() ? nullptr : args.c_str(), nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<std::intptr_t>(res) > 32;
}

std::wstring knownFolderPath(REFKNOWNFOLDERID id)
{
    PWSTR raw = nullptr;
    if (FAILED(::SHGetKnownFolderPath(id, 0, nullptr, &raw)) || !raw)
        return {};
    std::wstring out(raw);
    ::CoTaskMemFree(raw);
    return out;
}

// Fast built-in app/folder map + Start Menu .lnk scan (< 3 ms).
bool launchKnownOrStartMenuApp(const std::string& utf8Target, std::string& outLaunchedName)
{
    const std::string low = toLowerAscii(trimEdgePunctAndSpace(utf8Target));
    if (low.empty())
        return false;

    struct BuiltinTarget {
        const char* alias;
        const wchar_t* target;
        const char* display;
    };
    static constexpr BuiltinTarget kBuiltins[] = {
        {"记事本", L"notepad.exe", "记事本"},
        {"notepad", L"notepad.exe", "Notepad"},
        {"计算器", L"calc.exe", "计算器"},
        {"calculator", L"calc.exe", "Calculator"},
        {"calc", L"calc.exe", "Calculator"},
        {"画图", L"mspaint.exe", "画图"},
        {"paint", L"mspaint.exe", "Paint"},
        {"任务管理器", L"taskmgr.exe", "任务管理器"},
        {"task manager", L"taskmgr.exe", "Task Manager"},
        {"taskmgr", L"taskmgr.exe", "Task Manager"},
        {"控制面板", L"control.exe", "控制面板"},
        {"control panel", L"control.exe", "Control Panel"},
        {"终端", L"wt.exe", "Windows 终端"},
        {"windows终端", L"wt.exe", "Windows 终端"},
        {"terminal", L"wt.exe", "Terminal"},
        {"命令行", L"cmd.exe", "命令提示符"},
        {"命令提示符", L"cmd.exe", "命令提示符"},
        {"cmd", L"cmd.exe", "CMD"},
        {"powershell", L"powershell.exe", "PowerShell"},
        {"资源管理器", L"explorer.exe", "文件资源管理器"},
        {"文件资源管理器", L"explorer.exe", "文件资源管理器"},
        {"我的电脑", L"shell:MyComputerFolder", "此电脑"},
        {"此电脑", L"shell:MyComputerFolder", "此电脑"},
        {"回收站", L"shell:RecycleBinFolder", "回收站"},
        {"recycle bin", L"shell:RecycleBinFolder", "Recycle Bin"},
        {"edge", L"msedge.exe", "Microsoft Edge"},
    };
    for (const auto& b : kBuiltins) {
        if (low == b.alias) {
            if (shellOpenTarget(b.target)) {
                outLaunchedName = b.display;
                return true;
            }
        }
    }

    if (low == "浏览器" || low == "默认浏览器" || low == "网页浏览器"
        || low == "browser" || low == "web browser" || low == "default browser") {
        const DefaultBrowserInfo browser = resolveWindowsDefaultBrowser();
        if (!browser.executable.empty() && shellOpenTarget(browser.executable)) {
            outLaunchedName = browser.displayName.empty() ? utf8Target : browser.displayName;
            return true;
        }
        if (shellOpenTarget(L"msedge.exe")) {
            outLaunchedName = "Microsoft Edge";
            return true;
        }
        return false;
    }

    if (low == "桌面" || low == "desktop") {
        const std::wstring p = knownFolderPath(FOLDERID_Desktop);
        if (!p.empty() && shellOpenTarget(p)) {
            outLaunchedName = utf8Target;
            return true;
        }
    } else if (low == "下载" || low == "下载文件夹" || low == "downloads") {
        const std::wstring p = knownFolderPath(FOLDERID_Downloads);
        if (!p.empty() && shellOpenTarget(p)) {
            outLaunchedName = utf8Target;
            return true;
        }
    } else if (low == "文档" || low == "我的文档" || low == "documents") {
        const std::wstring p = knownFolderPath(FOLDERID_Documents);
        if (!p.empty() && shellOpenTarget(p)) {
            outLaunchedName = utf8Target;
            return true;
        }
    }

    // Friendly Chinese -> common shortcut aliases so "打开微信" matches WeChat.lnk too.
    std::vector<std::wstring> queries;
    queries.push_back(toLowerWide(winshun::wide(utf8Target)));
    static constexpr std::pair<const char*, const wchar_t*> kAliases[] = {
        {"微信", L"wechat"},
        {"微信", L"weixin"},
        {"企业微信", L"wxwork"},
        {"网易云", L"cloudmusic"},
        {"网易云音乐", L"cloudmusic"},
        {"谷歌浏览器", L"chrome"},
        {"谷歌", L"chrome"},
        {"百分浏览器", L"cent browser"},
        {"火狐", L"firefox"},
        {"飞书", L"feishu"},
        {"钉钉", L"dingtalk"},
        {"剪映", L"jianying"},
        {"代码编辑器", L"visual studio code"},
        {"vscode", L"visual studio code"},
        {"vs code", L"visual studio code"},
        {"word", L"word"},
        {"excel", L"excel"},
        {"ppt", L"powerpoint"},
    };
    for (const auto& [zhAlias, enAlias] : kAliases) {
        if (low == zhAlias)
            queries.push_back(enAlias);
    }

    // Scan Start Menu Programs folders (fast: typically 50-180 .lnk files, < 3 ms).
    std::vector<std::filesystem::path> roots;
    if (const std::wstring common = knownFolderPath(FOLDERID_CommonPrograms); !common.empty())
        roots.emplace_back(common);
    if (const std::wstring user = knownFolderPath(FOLDERID_Programs); !user.empty())
        roots.emplace_back(user);

    std::filesystem::path bestPath;
    std::wstring bestName;
    int bestRank = 0; // 3=exact, 2=prefix, 1=substring

    for (const auto& root : roots) {
        std::error_code ec;
        for (std::filesystem::recursive_directory_iterator it(root,
                 std::filesystem::directory_options::skip_permission_denied, ec),
             end;
             it != end && !ec; it.increment(ec)) {
            if (!it->is_regular_file(ec))
                continue;
            const auto ext = toLowerWide(it->path().extension().wstring());
            if (ext != L".lnk")
                continue;
            const std::wstring stem = it->path().stem().wstring();
            const std::wstring stemLow = toLowerWide(stem);
            if (stemLow.find(L"uninstall") != std::wstring::npos || stemLow.find(L"卸载") != std::wstring::npos)
                continue;
            for (const auto& q : queries) {
                if (q.empty())
                    continue;
                int rank = 0;
                if (stemLow == q)
                    rank = 3;
                else if (stemLow.rfind(q, 0) == 0)
                    rank = 2;
                else if (q.size() >= 2 && stemLow.find(q) != std::wstring::npos)
                    rank = 1;
                if (rank > bestRank || (rank == bestRank && rank > 0 && stem.size() < bestName.size())) {
                    bestRank = rank;
                    bestPath = it->path();
                    bestName = stem;
                }
            }
        }
    }

    if (bestRank > 0 && !bestPath.empty()) {
        if (shellOpenTarget(bestPath.wstring())) {
            outLaunchedName = winshun::utf8(bestName);
            return true;
        }
    }
    return false;
}

bool sendWinShunUriCopyData(const std::wstring& uri)
{
    constexpr wchar_t kMessageWindowClass[] = L"WinShun.SearchHere";
    constexpr ULONG_PTR kUriTag = 0x57535552; // "WSUR" (src/app/platform/MessageWindow.cpp)
    HWND target = ::FindWindowExW(HWND_MESSAGE, nullptr, kMessageWindowClass, nullptr);
    if (!target)
        return false;
    DWORD pid = 0;
    ::GetWindowThreadProcessId(target, &pid);
    if (pid)
        ::AllowSetForegroundWindow(pid);
    COPYDATASTRUCT cds {};
    cds.dwData = kUriTag;
    cds.cbData = static_cast<DWORD>((uri.size() + 1) * sizeof(wchar_t));
    cds.lpData = const_cast<wchar_t*>(uri.c_str());
    DWORD_PTR result = 0;
    return ::SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
               SMTO_ABORTIFHUNG, 2000, &result) != 0 && result != 0;
}

bool isWinShunSettingsVisible()
{
    for (const wchar_t* title : {L"设置 - Win顺", L"Settings - WinShun"}) {
        if (HWND hwnd = ::FindWindowW(nullptr, title); hwnd && ::IsWindowVisible(hwnd))
            return true;
    }
    return false;
}

bool callShowLauncher(const VoiceHostBridge& host, const std::string& text, bool contentScope = false)
{
    if (!host.callTool)
        return false;
    winshun::Json::Object args;
    if (!text.empty())
        args["text"] = text;
    if (contentScope)
        args["scope"] = "content";
    const winshun::Json ans = host.callTool("show_launcher", winshun::Json(std::move(args)));
    return !ans.has("error");
}

bool openWinShunSettingsLink(const std::string& target, const VoiceHostBridge& host, const std::string& rowTitle = {})
{
    if (startsWith(target, "search:")) {
        const std::string kw = trimEdgePunctAndSpace(target.substr(7));
        if (!kw.empty() && host.callTool) {
            winshun::Json::Object args {{"row", kw}};
            const winshun::Json ans = host.callTool("open_settings", winshun::Json(std::move(args)));
            if (!ans.has("error"))
                return true;
        }
        // Fallback for WinShun 0.99.24: open launcher directly with "<kw> 设置" so
        // the exact matching WinShun option row is highlighted at #1 (press Enter).
        return !kw.empty() && callShowLauncher(host, kw + " 设置");
    }

    if (host.callTool) {
        winshun::Json::Object args;
        if (!target.empty())
            args["page"] = target;
        if (!rowTitle.empty())
            args["row"] = rowTitle;
        const winshun::Json ans = host.callTool("open_settings", winshun::Json(std::move(args)));
        if (!ans.has("error"))
            return true;
    }
    const std::wstring uri = target.empty() ? L"winshun://settings" : (L"winshun://settings/" + winshun::wide(target));
    const bool wasOpen = isWinShunSettingsVisible();
    // Fast direct IPC to the running WinShun instance (< 1 ms, works even when
    // winshun:// URL protocol is unregistered and without spawning WinShunSearch.exe).
    if (sendWinShunUriCopyData(uri)) {
        // WinShun 0.99.24's SettingsWindow.showSetting() didn't set scrollAfterFrame
        // on first open, so the initial scroll ran before page layout settled.
        // Re-sending the exact option URI once after the window finishes laying out
        // scrolls & flashes the exact option row reliably even on 0.99.24.
        if (!wasOpen && startsWith(target, "option/")) {
            ::Sleep(380);
            sendWinShunUriCopyData(uri);
        }
        return true;
    }
    if (!host.appDir.empty()) {
        const auto stub = host.appDir / L"WinShunSearch.exe";
        std::error_code ec;
        if (std::filesystem::exists(stub, ec)) {
            if (shellOpenTarget(stub.wstring(), L"--uri \"" + uri + L"\""))
                return true;
        }
    }
    return shellOpenTarget(uri);
}

} // namespace

DefaultBrowserInfo resolveWindowsDefaultBrowser()
{
    for (const wchar_t* scheme : {L"https", L"http"}) {
        DWORD exeLen = 0;
        if (::AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_EXECUTABLE, scheme, L"open", nullptr, &exeLen) != S_FALSE
            || exeLen <= 1)
            continue;
        std::wstring exe(exeLen, L'\0');
        if (::AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_EXECUTABLE, scheme, L"open", exe.data(), &exeLen) != S_OK)
            continue;
        while (!exe.empty() && exe.back() == L'\0')
            exe.pop_back();
        if (exe.empty() || ::GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES)
            continue;

        std::string display;
        DWORD nameLen = 0;
        if (::AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_FRIENDLYAPPNAME, scheme, L"open", nullptr, &nameLen) == S_FALSE
            && nameLen > 1) {
            std::wstring friendly(nameLen, L'\0');
            if (::AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_FRIENDLYAPPNAME, scheme, L"open", friendly.data(), &nameLen) == S_OK) {
                while (!friendly.empty() && friendly.back() == L'\0')
                    friendly.pop_back();
                if (!friendly.empty())
                    display = winshun::utf8(friendly);
            }
        }
        if (display.empty())
            display = winshun::utf8(std::filesystem::path(exe).stem().wstring());
        return {std::move(exe), std::move(display)};
    }
    return {};
}

std::vector<std::string> parseWakeWordList(const std::string& rawList)
{
    std::vector<std::string> out;
    auto pushToken = [&](std::string_view tok) {
        std::string cleaned = trimEdgePunctAndSpace(tok);
        if (cleaned.empty())
            return;
        const std::string low = toLowerAscii(cleaned);
        for (const auto& existing : out) {
            if (toLowerAscii(existing) == low)
                return;
        }
        out.push_back(std::move(cleaned));
    };

    std::size_t start = 0;
    for (std::size_t i = 0; i < rawList.size();) {
        const std::string_view rest(rawList.data() + i, rawList.size() - i);
        std::size_t sepLen = 0;
        if (rawList[i] == ',' || rawList[i] == ';' || rawList[i] == '|' || rawList[i] == '/'
            || rawList[i] == '\r' || rawList[i] == '\n') {
            sepLen = 1;
        } else if (startsWith(rest, "，") || startsWith(rest, "、") || startsWith(rest, "；")) {
            sepLen = 3;
        }
        if (sepLen > 0) {
            pushToken(std::string_view(rawList.data() + start, i - start));
            i += sepLen;
            start = i;
        } else {
            ++i;
        }
    }
    if (start < rawList.size())
        pushToken(std::string_view(rawList.data() + start, rawList.size() - start));

    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        return a.size() > b.size();
    });
    return out;
}

bool stripWakeWord(const std::string& utf8Text, std::string& outCommand, const std::string& wakeWordsCsv)
{
    std::string s = trimEdgePunctAndSpace(utf8Text);
    if (s.empty())
        return false;
    const auto wakeWords = parseWakeWordList(wakeWordsCsv);
    if (wakeWords.empty())
        return false;

    const std::string low = toLowerAscii(s);
    // Match longer prefixes first, allowing casual greeting prefixes before any
    // user-defined wake word (e.g. "嘿小助手", "嗨贾维斯", "Hey Jarvis").
    std::vector<std::string> candidates;
    candidates.reserve(wakeWords.size() * 6);
    for (const auto& w : wakeWords) {
        const std::string wl = toLowerAscii(w);
        candidates.push_back(wl);
        if (!startsWith(wl, "嘿") && !startsWith(wl, "嗨") && !startsWith(wl, "喂")
            && !startsWith(wl, "hey ") && !startsWith(wl, "hi ")) {
            candidates.push_back("嘿" + wl);
            candidates.push_back("嗨" + wl);
            candidates.push_back("喂" + wl);
            candidates.push_back("hey " + wl);
            candidates.push_back("hi " + wl);
        }
    }
    std::sort(candidates.begin(), candidates.end(), [](const std::string& a, const std::string& b) {
        return a.size() > b.size();
    });

    for (const auto& wv : candidates) {
        if (startsWith(low, wv)) {
            std::string rest = trimEdgePunctAndSpace(std::string_view(s).substr(wv.size()));
            if (!rest.empty()) {
                outCommand = std::move(rest);
                return true;
            }
            return false;
        }
    }
    return false;
}

std::optional<int> parseSpokenPercent(const std::string& utf8Text)
{
    const std::string low = toLowerAscii(utf8Text);
    if (containsAny(low, {"拉满", "最大", "调满", "满格", "100%", "max"}))
        return 100;
    if (containsAny(low, {"一半", "half"}))
        return 50;
    if (containsAny(low, {"最小", "最低"}))
        return 5;

    // 1. Arabic digits first (e.g. "50", "百分之 65", "volume 30%").
    for (std::size_t i = 0; i < utf8Text.size(); ++i) {
        if (std::isdigit(static_cast<unsigned char>(utf8Text[i]))) {
            int val = 0;
            while (i < utf8Text.size() && std::isdigit(static_cast<unsigned char>(utf8Text[i]))) {
                val = val * 10 + (utf8Text[i] - '0');
                ++i;
            }
            return std::clamp(val, 0, 100);
        }
    }

    // 2. Spoken Chinese numerals ("五十", "百分之八十", "三十五").
    // Ignore colloquial intensifiers ("一点"/"一些"/"一下") so "声音大一点" does not parse as 1.
    std::string cleaned = utf8Text;
    for (const char* phrase : {"一点儿", "一点", "一些", "一下"}) {
        const std::string_view pv(phrase);
        for (std::size_t pos = cleaned.find(pv); pos != std::string::npos; pos = cleaned.find(pv))
            cleaned.erase(pos, pv.size());
    }
    if (const auto cn = parseChineseNumber0To100(cleaned))
        return std::clamp(*cn, 0, 100);
    return std::nullopt;
}

VoiceIntent parseLocalVoiceCommand(const std::string& utf8Text, const std::string& wakeWordsCsv)
{
    std::string work = utf8Text;
    std::string wakeRest;
    if (stripWakeWord(work, wakeRest, wakeWordsCsv))
        work = std::move(wakeRest);
    work = stripTrailingPolite(stripLeadingPolite(std::move(work)));
    if (work.empty())
        return {};

    const std::string low = toLowerAscii(work);

    // 1. Bug report / export diagnostics zip (high-priority troubleshooting helper).
    const bool hasDiagNoun = containsAny(low, {"日志", "诊断", "诊断包", "诊断日志", "log", "diagnostics", "zip"});
    const bool hasDiagAction = containsAny(low, {"导出", "生成", "打包", "导一下", "导下", "export", "bug", "卡死", "卡住", "崩溃", "报错", "出问题", "异常"});
    if ((hasDiagNoun && hasDiagAction) || containsAny(low, {"导出日志", "导日志", "导出诊断", "诊断包", "export diagnostics", "export logs"})) {
        return {VoiceIntentKind::ExportDiagnostics, {}, 0, false, false};
    }

    // 2. Microphone mute + Speaker volume & mute.
    if (containsAny(low, {"取消麦克风静音", "解除麦克风静音", "打开麦克风", "开启麦克风", "开麦", "unmute mic", "unmute microphone"}))
        return {VoiceIntentKind::MicMute, {}, 0, false, true};
    if (containsAny(low, {"麦克风静音", "静音麦克风", "关闭麦克风", "关掉麦克风", "闭麦", "关麦", "mute mic", "mute microphone"}))
        return {VoiceIntentKind::MicMute, {}, 0, true, true};
    if (containsAny(low, {"取消静音", "解除静音", "关闭静音", "打开声音", "恢复声音", "unmute"}))
        return {VoiceIntentKind::VolumeMute, {}, 0, false, true};
    if (containsAny(low, {"静音", "关闭声音", "关掉声音", "声音关", "把声音关", "mute"}))
        return {VoiceIntentKind::VolumeMute, {}, 0, true, true};

    if (containsAny(low, {"音量", "声音", "volume"})) {
        const bool wantUp = containsAny(low, {"大一点", "大点", "调大", "调高", "增大", "加大", "提高", "升高", "加", "+", "up", "louder", "increase"});
        const bool wantDown = containsAny(low, {"小一点", "小点", "调小", "调低", "减小", "降低", "轻一点", "减", "-", "down", "quieter", "lower", "decrease"});
        const auto num = parseSpokenPercent(work);
        if (wantUp) {
            const int step = (num && *num > 0 && *num <= 50) ? *num : 10;
            return {VoiceIntentKind::VolumeStep, {}, step, false, false};
        }
        if (wantDown) {
            const int step = (num && *num > 0 && *num <= 50) ? *num : 10;
            return {VoiceIntentKind::VolumeStep, {}, -step, false, false};
        }
        if (num)
            return {VoiceIntentKind::VolumeSet, {}, *num, false, false};
    }

    // 3. Media playback.
    if (containsAny(low, {"下一首", "切歌", "换一首歌", "下一曲", "next track", "next song"}))
        return {VoiceIntentKind::MediaControl, "next", 0, false, false};
    if (containsAny(low, {"上一首", "上一曲", "previous track", "prev song"}))
        return {VoiceIntentKind::MediaControl, "prev", 0, false, false};
    if (containsAny(low, {"暂停播放", "暂停音乐", "继续播放", "播放音乐", "恢复播放", "停止播放", "play music", "pause music", "play pause"}))
        return {VoiceIntentKind::MediaControl, "play_pause", 0, false, false};

    // 4. Windows theme & Explorer switches (skip when explicitly targeting WinShun's own theme).
    const bool targetsWinShunApp = containsAny(low, {"win顺", "软件"});
    if (!targetsWinShunApp && containsAny(low, {"深色模式", "暗黑模式", "夜间模式", "深色主题", "暗色模式", "dark mode", "dark theme"})) {
        const bool off = containsAny(low, {"关闭", "退出", "取消", "off", "disable"});
        return {VoiceIntentKind::ThemeDark, {}, 0, !off, true};
    }
    if (!targetsWinShunApp && containsAny(low, {"浅色模式", "亮色模式", "日间模式", "浅色主题", "白色主题", "light mode", "light theme"})) {
        const bool off = containsAny(low, {"关闭", "退出", "off", "disable"});
        return {VoiceIntentKind::ThemeDark, {}, 0, off, true};
    }
    if (containsAny(low, {"隐藏文件", "hidden files"})) {
        const bool hide = containsAny(low, {"不显示", "隐藏掉", "关闭显示", "关掉显示", "hide hidden"});
        return {VoiceIntentKind::HiddenFiles, {}, 0, !hide, true};
    }
    if (containsAny(low, {"扩展名", "后缀名", "file extensions"})) {
        const bool hide = containsAny(low, {"隐藏", "不显示", "关闭", "关掉", "hide"});
        return {VoiceIntentKind::FileExtensions, {}, 0, !hide, true};
    }

    // 5. WinShun exact plugin cards, exact option rows, settings pages, and Windows ms-settings.
    // Check explicit Windows system settings first only when clearly referring to Windows OS.
    if (containsAny(low, {"蓝牙设置", "bluetooth settings"}))
        return {VoiceIntentKind::OpenSettings, "ms-settings:bluetooth", 0, false, false};
    if (containsAny(low, {"网络设置", "wifi设置", "wi-fi设置", "无线设置", "network settings"}))
        return {VoiceIntentKind::OpenSettings, "ms-settings:network-wifi", 0, false, false};
    if (containsAny(low, {"windows声音设置", "系统声音设置", "音量设置", "音频设置", "sound settings"}))
        return {VoiceIntentKind::OpenSettings, "ms-settings:sound", 0, false, false};
    if (containsAny(low, {"麦克风权限", "隐私设置", "microphone privacy"}))
        return {VoiceIntentKind::OpenSettings, "ms-settings:privacy-microphone", 0, false, false};
    if (containsAny(low, {"显示设置", "屏幕设置", "分辨率设置", "display settings"}))
        return {VoiceIntentKind::OpenSettings, "ms-settings:display", 0, false, false};
    if (containsAny(low, {"windows设置", "windows 设置", "系统设置", "电脑设置"}))
        return {VoiceIntentKind::OpenSettings, "ms-settings:", 0, false, false};

    // 5a. Direct WinShun feature & plugin ON/OFF toggles (when user asks to turn a
    // feature/plugin on or off rather than open its settings row).
    const bool mentionsSettings = containsAny(low, {"设置", "选项", "配置", "settings", "config"});
    if (!mentionsSettings) {
        // Explicit WinShun look / style / theme choices.
        if (containsAny(low, {"液态玻璃"}))
            return {VoiceIntentKind::ToggleSetting, "Appearance/UiStyle=liquid", 0, true, true};
        if (containsAny(low, {"精修原生"}))
            return {VoiceIntentKind::ToggleSetting, "Appearance/UiStyle=fluent", 0, true, true};
        if (containsAny(low, {"品牌色彩"}))
            return {VoiceIntentKind::ToggleSetting, "Appearance/UiStyle=brand", 0, true, true};
        if (containsAny(low, {"轻拟物"}))
            return {VoiceIntentKind::ToggleSetting, "Appearance/UiStyle=tactile", 0, true, true};
        if (containsAny(low, {"跟随系统主题", "主题跟随系统", "win顺跟随系统"}))
            return {VoiceIntentKind::ToggleSetting, "Appearance/Theme=system", 0, true, true};
        if (containsAny(low, {"win顺深色", "win顺暗黑", "软件深色"}))
            return {VoiceIntentKind::ToggleSetting, "Appearance/Theme=dark", 0, true, true};
        if (containsAny(low, {"win顺浅色", "软件浅色"}))
            return {VoiceIntentKind::ToggleSetting, "Appearance/Theme=light", 0, true, true};
        if (containsAny(low, {"切换直角", "关闭圆角", "关掉圆角", "取消圆角"}))
            return {VoiceIntentKind::ToggleSetting, "Appearance/Corners=square", 0, false, true};
        if (containsAny(low, {"切换圆角", "开启圆角", "打开圆角"}))
            return {VoiceIntentKind::ToggleSetting, "Appearance/Corners=round", 0, true, true};

        const bool wantOff = containsAny(low, {"关闭", "关掉", "停用", "禁用", "取消", "隐藏", "不显示", "不要", "disable", "turn off"});
        const bool wantOn = !wantOff && containsAny(low, {"开启", "启用", "打开", "显示", "恢复", "enable", "turn on"});
        const bool wantStrongOn = !wantOff && containsAny(low, {"开启", "启用", "恢复", "enable", "turn on"});

        if (wantOn || wantOff) {
            struct FeatureToggleRule {
                std::initializer_list<const char*> keywords;
                const char* key;
                const char* onValue;  // nullptr -> bool true
                const char* offValue; // nullptr -> bool false
                bool requireStrongOn; // true -> "打开剪贴板历史" opens panel, only "开启/关闭" toggles recording
            };
            static const FeatureToggleRule kWinShunFeatureToggles[] = {
                {{"开机启动", "开机自启", "自动启动", "自启动", "autostart"}, "Launcher/Autostart", nullptr, nullptr, false},
                {{"插件自动更新", "自动更新插件"}, "Update/Plugins", nullptr, nullptr, false},
                {{"自动更新", "自动检查更新"}, "Update/Automatic", nullptr, nullptr, false},
                {{"双击ctrl", "双击 ctrl", "双击alt", "双击 alt", "双击shift", "双击 shift", "双击打开", "双击呼出"}, "Launcher/DoubleCtrl", nullptr, nullptr, false},
                {{"任务栏搜索框", "任务栏win顺", "任务栏上的win顺"}, "Taskbar/SearchBox", nullptr, nullptr, false},
                {{"空格预览", "按空格预览"}, "Launcher/SpacePreview", nullptr, nullptr, false},
                {{"文件夹菜单", "双击空白"}, "Launcher/FolderMenu", nullptr, nullptr, false},
                {{"对话框搜索框", "对话框集成"}, "Launcher/DialogBar", nullptr, nullptr, false},
                {{"资源管理器右键", "右键搜索此处"}, "Launcher/ExplorerMenu", nullptr, nullptr, false},
                {{"资源管理器打字", "直接打字搜索"}, "Launcher/ExplorerTyping", nullptr, nullptr, false},
                {{"桌面打字"}, "Launcher/DesktopTyping", nullptr, nullptr, false},
                {{"模糊匹配", "fzf"}, "Results/FuzzyMode", "on", "off", false},
                {{"正则模式", "正则搜索"}, "Results/RegexMode", nullptr, nullptr, false},
                {{"字母直达"}, "Results/LetterJump", nullptr, nullptr, false},
                {{"数字键打开", "数字快捷键"}, "Results/NumberKeys", nullptr, nullptr, false},
                {{"图片缩略图", "缩略图"}, "Results/Thumbnails", nullptr, nullptr, false},
                {{"悬停提示"}, "Appearance/HoverTips", nullptr, nullptr, false},
                {{"弹出动画"}, "Appearance/OpenAnimation", nullptr, nullptr, false},
                {{"节日装饰", "节日主题"}, "Appearance/SeasonalTheme", nullptr, nullptr, false},
                {{"透明效果", "毛玻璃", "云母"}, "Appearance/Transparency", "on", "off", false},
                {{"文件内容搜索", "内容搜索", "全文搜索"}, "Content/Enabled", nullptr, nullptr, true},
                {{"收藏圆盘", "拖放圆盘"}, "Favorites/DropPie", nullptr, nullptr, false},
                {{"剪贴板记录", "记录剪贴板"}, "Clipboard/Enabled", nullptr, nullptr, false},
                {{"剪贴板历史"}, "Clipboard/Enabled", nullptr, nullptr, true},
                {{"纯文本粘贴", "默认纯文本"}, "Clipboard/PlainByDefault", nullptr, nullptr, false},
                {{"粘贴为文件"}, "PasteFile/Enabled", nullptr, nullptr, false},
                {{"自动切换英文", "英文输入"}, "Launcher/EnglishOnOpen", nullptr, nullptr, false},
                {{"搜索历史", "使用记录"}, "Launcher/History", nullptr, nullptr, false},
                {{"密码遮罩", "遮住密钥"}, "Clipboard/MaskSecrets", nullptr, nullptr, false},
            };
            for (const auto& f : kWinShunFeatureToggles) {
                if (!containsAny(low, f.keywords))
                    continue;
                if (wantOn && f.requireStrongOn && !wantStrongOn)
                    continue;
                const char* valStr = wantOff ? f.offValue : f.onValue;
                std::string arg = f.key;
                if (valStr)
                    arg += std::string("=") + valStr;
                return {VoiceIntentKind::ToggleSetting, std::move(arg), 0, !wantOff, true};
            }

            // Official WinShun plugins ON/OFF.
            struct PluginToggleRule {
                std::initializer_list<const char*> keywords;
                const char* pluginId;
                bool requireStrongOn;
            };
            static const PluginToggleRule kWinShunPluginToggles[] = {
                {{"鼠标手势", "手势插件"}, "winshun.gestures", false},
                {{"休息提醒", "休息插件"}, "winshun.break", false},
                {{"窗口置顶", "置顶插件"}, "winshun.topmost", false},
                {{"文本扩展", "快捷短语"}, "winshun.expander", false},
                {{"压缩包搜索", "压缩包插件"}, "winshun.archive", false},
                {{"云备份", "云备份插件"}, "winshun.cloudbackup", false},
                {{"局域网传输", "localsend"}, "winshun.localsend", false},
                {{"语义搜索", "按意思找"}, "winshun.semantic", false},
                {{"图片文字搜索", "ocr搜索"}, "winshun.ocr-search", false},
                {{"截图插件", "录屏插件"}, "winshun.capture", false},
                {{"翻译插件"}, "winshun.translate", false},
                {{"本地模型插件"}, "winshun.localmodel", false},
                {{"系统开关插件"}, "winshun.switches", false},
                {{"网页搜索插件"}, "winshun.web", false},
                {{"同步插件", "剪贴板同步"}, "winshun.sync", false},
                {{"语音插件", "麦克风插件"}, "winshun.mic-feedback", false},
            };
            for (const auto& p : kWinShunPluginToggles) {
                if (!containsAny(low, p.keywords))
                    continue;
                if (wantOn && p.requireStrongOn && !wantStrongOn)
                    continue;
                return {VoiceIntentKind::TogglePlugin, p.pluginId, 0, !wantOff, true};
            }
        }
    }

    // WinShun plugin cards (winshun://settings/plugin/<id> -> opens Plugins page & expands exact card).
    struct SettingsRule {
        std::initializer_list<const char*> keywords;
        const char* target;
    };
    static const SettingsRule kWinShunPluginCards[] = {
        {{"语音设置", "语音插件", "麦克风插件", "语音与麦克风", "麦克风设置", "voice settings", "mic settings"}, "plugin/winshun.mic-feedback"},
        {{"截图设置", "截图插件", "录屏设置", "录屏插件", "screenshot settings"}, "plugin/winshun.capture"},
        {{"本地模型设置", "本地模型插件", "local model settings"}, "plugin/winshun.localmodel"},
        {{"翻译设置", "翻译插件", "translate settings"}, "plugin/winshun.translate"},
        {{"系统开关设置", "系统开关插件"}, "plugin/winshun.switches"},
        {{"网页搜索设置", "搜索引擎设置", "网页插件"}, "plugin/winshun.web"},
        {{"同步设置", "多台电脑同步", "剪贴板同步"}, "plugin/winshun.sync"},
        {{"云备份设置", "云备份插件"}, "plugin/winshun.cloudbackup"},
        {{"局域网传输设置", "localsend设置"}, "plugin/winshun.localsend"},
        {{"鼠标手势设置", "手势设置", "手势插件"}, "plugin/winshun.gestures"},
        {{"休息提醒设置", "休息插件"}, "plugin/winshun.break"},
        {{"窗口置顶设置", "置顶插件"}, "plugin/winshun.topmost"},
        {{"文本扩展设置", "快捷短语设置"}, "plugin/winshun.expander"},
        {{"压缩包搜索设置", "压缩包插件"}, "plugin/winshun.archive"},
        {{"按意思找设置", "语义搜索设置"}, "plugin/winshun.semantic"},
        {{"图片文字搜索设置", "ocr搜索设置"}, "plugin/winshun.ocr-search"},
    };
    for (const auto& r : kWinShunPluginCards) {
        if (containsAny(low, r.keywords))
            return {VoiceIntentKind::OpenSettings, r.target, 0, false, false};
    }

    // WinShun exact option rows (winshun://settings/option/<Section>/<Key> -> scrolls to & flashes row).
    static const SettingsRule kWinShunOptionRows[] = {
        {{"开机启动", "开机自启", "自动启动", "自启动", "autostart"}, "option/Launcher/Autostart"},
        {{"自动更新插件", "插件自动更新"}, "option/Update/Plugins"},
        {{"自动更新", "检查更新", "更新设置", "升级设置", "update settings"}, "option/Update/Automatic"},
        {{"界面绘制", "渲染方式", "绘制方式", "renderer"}, "option/Launcher/Renderer"},
        {{"双击设置", "双击ctrl", "双击 ctrl", "双击alt", "双击 alt", "双击shift", "双击 shift", "双击按键", "double tap"}, "option/Launcher/DoubleCtrl"},
        {{"搜索面板快捷键", "面板快捷键"}, "option/Launcher/PanelHotkey"},
        {{"打开设置快捷键", "设置快捷键"}, "option/Launcher/SettingsHotkey"},
        {{"呼出快捷键", "快捷键设置", "热键设置", "shortcut settings"}, "option/Launcher/Hotkey"},
        {{"英文输入", "自动切换英文"}, "option/Launcher/EnglishOnOpen"},
        {{"默认打开形态", "搜索面板模式"}, "option/Launcher/OpenMode"},
        {{"界面风格", "风格设置", "液态玻璃", "ui style"}, "option/Appearance/UiStyle"},
        {{"圆角设置", "直角设置", "圆角"}, "option/Appearance/Corners"},
        {{"透明效果", "透明程度", "毛玻璃", "透明度"}, "option/Appearance/Transparency"},
        {{"界面大小", "界面缩放", "缩放设置"}, "option/Appearance/UiSize"},
        {{"界面语言", "语言设置", "切换语言", "language settings"}, "option/Appearance/Language"},
        {{"悬停提示"}, "option/Appearance/HoverTips"},
        {{"节日装饰", "节日主题"}, "option/Appearance/SeasonalTheme"},
        {{"显示行数", "结果行数"}, "option/Appearance/MaxRows"},
        {{"软件主题", "win顺主题", "主题设置", "theme settings"}, "option/Appearance/Theme"},
        {{"任务栏搜索框", "任务栏设置", "taskbar settings"}, "option/Taskbar/SearchBox"},
        {{"win+s", "win s"}, "option/Taskbar/WinS"},
        {{"文件管理器设置", "默认文件管理器"}, "option/Launcher/FileManager"},
        {{"右键菜单", "资源管理器右键"}, "option/Launcher/ExplorerMenu"},
        {{"资源管理器打字", "直接打字搜索"}, "option/Launcher/ExplorerTyping"},
        {{"空格预览", "按空格预览"}, "option/Launcher/SpacePreview"},
        {{"文件夹菜单", "双击空白"}, "option/Launcher/FolderMenu"},
        {{"对话框设置", "对话框搜索框", "打开另存为"}, "option/Launcher/DialogBar"},
        {{"everything"}, "option/Launcher/EverythingCompat"},
        {{"排除文件夹", "不搜索的文件夹", "忽略文件夹", "黑名单目录"}, "option/Index/ExcludedPaths"},
        {{"排除文件类型", "跳过文件类型", "忽略文件类型"}, "option/Index/ExcludedTypes"},
        {{"u盘索引", "移动硬盘索引"}, "option/Index/IncludeRemovableDrives"},
        {{"索引方式", "索引权限", "管理员索引", "索引服务"}, "option/Index/Access"},
        {{"索引文件夹", "索引范围", "索引设置", "搜索范围设置", "搜索范围"}, "option/Index/Scope"},
        {{"文件内容搜索", "内容索引", "全文搜索设置", "全文搜索"}, "option/Content/Enabled"},
        {{"模糊匹配", "fzf"}, "option/Results/FuzzyMode"},
        {{"正则模式", "正则设置"}, "option/Results/RegexMode"},
        {{"字母直达"}, "option/Results/LetterJump"},
        {{"缩略图设置", "图片缩略图"}, "option/Results/Thumbnails"},
        {{"数字键打开", "数字快捷键"}, "option/Results/NumberKeys"},
        {{"搜索历史设置", "使用记录设置"}, "option/Launcher/History"},
        {{"收藏圆盘", "拖放圆盘"}, "option/Favorites/DropPie"},
        {{"纯文本快捷键", "粘贴为纯文本"}, "option/Clipboard/PastePlainHotkey"},
        {{"默认纯文本"}, "option/Clipboard/PlainByDefault"},
        {{"剪贴板数量", "剪贴板条数", "最多保留"}, "option/Clipboard/MaxItems"},
        {{"剪贴板保留时间", "剪贴板保留天数"}, "option/Clipboard/MaxDays"},
        {{"遮住密钥", "密码遮罩"}, "option/Clipboard/MaskSecrets"},
        {{"剪贴板记录", "记录剪贴板"}, "option/Clipboard/Enabled"},
        {{"剪贴板快捷键"}, "option/Clipboard/Hotkey"},
        {{"win+v", "win v"}, "option/Clipboard/WinV"},
        {{"粘贴为文件"}, "option/PasteFile/Enabled"},
    };
    const bool asksSettings = mentionsSettings || containsAny(low, {"打开", "改", "调", "open"});
    if (asksSettings) {
        for (const auto& r : kWinShunOptionRows) {
            if (containsAny(low, r.keywords))
                return {VoiceIntentKind::OpenSettings, r.target, 0, false, false};
        }
    }

    // WinShun top-level settings pages (winshun://settings/<page>).
    static const SettingsRule kWinShunPages[] = {
        {{"插件设置", "插件管理", "插件库", "plugin settings", "plugins"}, "plugins"},
        {{"外观设置", "appearance settings"}, "appearance"},
        {{"结果列表设置", "搜索结果设置"}, "results"},
        {{"收藏夹设置", "收藏管理"}, "favorites"},
        {{"剪贴板设置", "clipboard settings"}, "clipboard"},
        {{"ai助手设置", "ai 助手设置", "mcp设置", "mcp 设置", "命令行设置", "ai settings"}, "ai"},
        {{"功能一览", "使用说明", "帮助文档"}, "guide"},
        {{"运行状况", "内存占用", "性能状况", "health"}, "health"},
        {{"常规设置", "win顺设置", "软件设置"}, "general"},
    };
    for (const auto& r : kWinShunPages) {
        if (containsAny(low, r.keywords))
            return {VoiceIntentKind::OpenSettings, r.target, 0, false, false};
    }
    if (low == "设置" || low == "打开设置" || low == "open settings")
        return {VoiceIntentKind::OpenSettings, "general", 0, false, false};

    // Generic catch-all for any other WinShun setting ("打开数据备份设置", "打开代理选项", etc.):
    // searches WinShun's full 200+ settings catalog dynamically instead of dropping at top of General.
    {
        std::string subject = work;
        std::string tail;
        for (const char* suf : {"的设置", "设置", "选项", "配置"}) {
            const std::string_view sv(suf);
            if (subject.size() > sv.size() && subject.compare(subject.size() - sv.size(), sv.size(), sv) == 0) {
                tail = std::string(sv);
                subject.resize(subject.size() - sv.size());
                break;
            }
        }
        if (!tail.empty()) {
            std::string trimmed;
            const std::string subLow = toLowerAscii(subject);
            if (stripPrefix(subject, subLow,
                    {"打开win顺", "打开", "进入", "查看", "修改", "调整", "改一下", "调一下", "改", "调"}, trimmed)) {
                subject = std::move(trimmed);
            }
            subject = trimEdgePunctAndSpace(subject);
            if (!subject.empty() && subject.size() <= 48)
                return {VoiceIntentKind::OpenSettings, "search:" + subject, 0, false, false};
        }
    }

    // 5b. WinShun Clipboard History panel (after "剪贴板设置" so settings stays distinct).
    if (containsAny(low, {"剪贴板历史", "打开剪贴板", "查看剪贴板", "呼出剪贴板", "复制历史", "clipboard history", "open clipboard"}))
        return {VoiceIntentKind::ShowClipboard, {}, 0, false, false};

    // 6. Radio & keep-awake switches.
    if (containsAny(low, {"蓝牙", "bluetooth"})) {
        const bool wantOff = containsAny(low, {"关闭", "关掉", "断开", "off", "disable"});
        const bool wantOn = containsAny(low, {"打开", "开启", "连上", "on", "enable"});
        return {VoiceIntentKind::SystemSwitch, "bluetooth", 0, !wantOff, wantOn || wantOff};
    }
    if (containsAny(low, {"wi-fi", "wifi", "wlan", "无线网", "无线网络"})) {
        const bool wantOff = containsAny(low, {"关闭", "关掉", "断开", "off", "disable"});
        const bool wantOn = containsAny(low, {"打开", "开启", "连上", "on", "enable"});
        return {VoiceIntentKind::SystemSwitch, "wlan", 0, !wantOff, wantOn || wantOff};
    }
    if (containsAny(low, {"保持唤醒", "不要息屏", "别息屏", "屏幕常亮", "防止休眠", "keep awake"})) {
        const bool wantOff = containsAny(low, {"关闭", "取消", "停止", "退出", "off", "stop"});
        return {VoiceIntentKind::SystemSwitch, "keep-awake", 0, !wantOff, true};
    }

    // 7. Lock screen & safe power confirmation rows.
    if (containsAny(low, {"锁屏", "锁定屏幕", "锁定电脑", "lock screen", "lock pc"}))
        return {VoiceIntentKind::LockScreen, {}, 0, false, false};
    if (low == "关机" || low == "关闭电脑" || low == "shut down" || low == "shutdown")
        return {VoiceIntentKind::SearchLauncher, "关机", 0, false, false};
    if (low == "重启" || low == "重启电脑" || low == "重新启动" || low == "restart")
        return {VoiceIntentKind::SearchLauncher, "重启", 0, false, false};
    if (low == "睡眠" || low == "电脑睡眠" || low == "休眠" || low == "sleep" || low == "hibernate")
        return {VoiceIntentKind::SearchLauncher, low == "休眠" || low == "hibernate" ? "休眠" : "睡眠", 0, false, false};
    if (containsAny(low, {"清空回收站", "清理回收站", "empty recycle bin"}))
        return {VoiceIntentKind::SearchLauncher, "清空回收站", 0, false, false};

    // 8. Screenshot / OCR / Pin.
    if (containsAny(low, {"识别屏幕文字", "屏幕文字", "屏幕ocr", "屏幕 ocr", "提取文字", "提取屏幕文字", "文字识别", "screen ocr"}))
        return {VoiceIntentKind::Screenshot, "ocr", 0, false, false};
    if (containsAny(low, {"贴图", "贴到屏幕", "pin screenshot"}))
        return {VoiceIntentKind::Screenshot, "last", 0, false, false};
    if (containsAny(low, {"截图", "截个图", "截屏", "截个屏", "开始截图", "take screenshot", "screenshot"}))
        return {VoiceIntentKind::Screenshot, "start", 0, false, false};

    // 9. Translate.
    std::string rest;
    if (stripPrefix(work, low, {"翻译一下", "翻译", "translate "}, rest))
        return {VoiceIntentKind::Translate, rest, 0, false, false};

    // 10. Web search (default engine OR site-targeted such as "B站搜索xxx", "谷歌搜索xxx", "用知乎搜xxx").
    if (stripPrefix(work, low,
            {"网页搜索", "网上搜索", "网上搜", "上网搜", "搜一下网页", "搜索网页", "搜网页", "web search ", "search web "},
            rest)) {
        return {VoiceIntentKind::WebSearch, rest, 0, false, false, {}};
    }
    if (stripPrefix(work, low, {"百度一下", "百度搜索", "百度搜", "百度 ", "baidu "}, rest))
        return {VoiceIntentKind::WebSearch, rest, 0, false, false, "百度"};
    if (stripPrefix(work, low, {"谷歌一下", "谷歌搜索", "谷歌搜", "谷歌 ", "google "}, rest))
        return {VoiceIntentKind::WebSearch, rest, 0, false, false, "谷歌"};
    if (stripPrefix(work, low, {"必应一下", "必应搜索", "必应搜", "必应 ", "bing "}, rest))
        return {VoiceIntentKind::WebSearch, rest, 0, false, false, "必应"};
    {
        std::string site;
        std::string query;
        if (tryParseSiteWebSearch(work, low, site, query))
            return {VoiceIntentKind::WebSearch, std::move(query), 0, false, false, std::move(site)};
    }
    // Bare prefix fallback for "百度xxx" / "谷歌xxx" without a space (e.g. "百度今天天气").
    if (stripPrefix(work, low, {"百度"}, rest))
        return {VoiceIntentKind::WebSearch, rest, 0, false, false, "百度"};
    if (stripPrefix(work, low, {"谷歌"}, rest))
        return {VoiceIntentKind::WebSearch, rest, 0, false, false, "谷歌"};

    // 11. Launcher open / Voice history.
    if (containsAny(low, {"语音历史", "语音记录", "听写历史"}))
        return {VoiceIntentKind::SearchLauncher, "mic ", 0, false, false};
    if (containsAny(low, {"打开搜索框", "呼出搜索框", "呼出win顺", "打开win顺", "open launcher"}))
        return {VoiceIntentKind::SearchLauncher, {}, 0, false, false};

    // 12. Close / Kill app (safe via WinShun `kill <name>`).
    if (stripPrefix(work, low, {"强制关闭", "强制结束", "关闭程序", "结束进程", "结束", "关闭", "关掉", "杀掉", "退出", "close ", "kill "}, rest))
        return {VoiceIntentKind::CloseApp, rest, 0, false, false};

    // 13. Search files / content in WinShun.
    if (stripPrefix(work, low,
            {"搜文件里的字", "找文件里的字", "搜索文件内容", "搜文件内容", "全文搜索", "全文搜", "搜索内容", "搜内容", "search content "},
            rest)) {
        return {VoiceIntentKind::SearchLauncher, rest, 0, true, true};
    }
    if (stripPrefix(work, low,
            {"搜索文件", "搜一下文件", "找一下文件", "找文件", "搜索一下", "搜索", "搜一下", "搜下", "搜", "查找", "找一下", "找下", "找",
             "查一下", "search for ", "search ", "find "},
            rest)) {
        return {VoiceIntentKind::SearchLauncher, rest, 0, false, false};
    }

    // 14. Open app / folder.
    if (stripPrefix(work, low, {"打开软件", "打开程序", "打开应用", "打开", "启动", "运行", "开一下", "open ", "launch ", "start "}, rest))
        return {VoiceIntentKind::OpenApp, rest, 0, false, false};

    return {};
}

VoiceIntent parseAiVoiceCommandJson(const std::string& rawJsonText)
{
    std::string body = stripReasoningBlocks(rawJsonText);
    const std::size_t lbrace = body.find('{');
    const std::size_t rbrace = body.rfind('}');
    if (lbrace == std::string::npos || rbrace == std::string::npos || rbrace <= lbrace)
        return {};
    const auto parsed = winshun::Json::parse(body.substr(lbrace, rbrace - lbrace + 1));
    if (!parsed || !parsed->isObject())
        return {};

    const std::string action = toLowerAscii((*parsed)["action"].toString());
    const std::string arg = trimEdgePunctAndSpace((*parsed)["arg"].toString());
    const std::string site = trimEdgePunctAndSpace((*parsed)["site"].toString());
    const int value = (*parsed)["value"].isNumber() ? static_cast<int>((*parsed)["value"].toInt()) : 0;
    const bool hasOn = (*parsed)["on"].isBool();
    const bool on = (*parsed)["on"].toBool();

    if (action == "volume_set")
        return {VoiceIntentKind::VolumeSet, {}, std::clamp(value, 0, 100), false, false};
    if (action == "volume_step")
        return {VoiceIntentKind::VolumeStep, {}, std::clamp(value == 0 ? 10 : value, -50, 50), false, false};
    if (action == "volume_mute")
        return {VoiceIntentKind::VolumeMute, {}, 0, hasOn ? on : true, true};
    if (action == "mic_mute")
        return {VoiceIntentKind::MicMute, {}, 0, hasOn ? on : true, true};
    if (action == "media" && (arg == "play_pause" || arg == "next" || arg == "prev"))
        return {VoiceIntentKind::MediaControl, arg, 0, false, false};
    if (action == "theme_dark")
        return {VoiceIntentKind::ThemeDark, {}, 0, hasOn ? on : true, true};
    if (action == "hidden_files")
        return {VoiceIntentKind::HiddenFiles, {}, 0, hasOn ? on : true, true};
    if (action == "file_extensions")
        return {VoiceIntentKind::FileExtensions, {}, 0, hasOn ? on : true, true};
    if (action == "system_switch" && (arg == "bluetooth" || arg == "wlan" || arg == "keep-awake"))
        return {VoiceIntentKind::SystemSwitch, arg, 0, on, hasOn};
    if (action == "toggle_setting" && !arg.empty() && arg.find('/') != std::string::npos)
        return {VoiceIntentKind::ToggleSetting, arg, 0, hasOn ? on : true, true};
    if (action == "toggle_plugin" && !arg.empty() && startsWith(arg, "winshun."))
        return {VoiceIntentKind::TogglePlugin, arg, 0, hasOn ? on : true, true};
    if (action == "lock_screen")
        return {VoiceIntentKind::LockScreen, {}, 0, false, false};
    if (action == "export_diagnostics")
        return {VoiceIntentKind::ExportDiagnostics, {}, 0, false, false};
    if (action == "open_settings")
        return {VoiceIntentKind::OpenSettings, arg, 0, false, false};
    if (action == "show_clipboard")
        return {VoiceIntentKind::ShowClipboard, {}, 0, false, false};
    if (action == "screenshot") {
        const std::string item = (arg == "ocr" || arg == "last") ? arg : "start";
        return {VoiceIntentKind::Screenshot, item, 0, false, false};
    }
    if (action == "translate" && !arg.empty())
        return {VoiceIntentKind::Translate, arg, 0, false, false};
    if (action == "web_search" && !arg.empty())
        return {VoiceIntentKind::WebSearch, arg, 0, false, false, site};
    if (action == "search_content")
        return {VoiceIntentKind::SearchLauncher, arg, 0, true, true};
    if (action == "search")
        return {VoiceIntentKind::SearchLauncher, arg, 0, false, false};
    if (action == "open_app" && !arg.empty())
        return {VoiceIntentKind::OpenApp, arg, 0, false, false};
    if (action == "close_app" && !arg.empty())
        return {VoiceIntentKind::CloseApp, arg, 0, false, false};
    return {};
}

VoiceIntent resolveVoiceCommandWithLlm(const std::string& utf8Text, const PolishRequest& llmConfig,
    const std::atomic_bool& cancel, bool chinese)
{
    if (llmConfig.mode == PolishMode::Off || utf8Text.empty())
        return {};
    PolishRequest req = llmConfig;
    req.style = PolishStyle::Custom;
    req.dictionary = {};
    req.customInstruction =
        "You are WinShun's Windows voice command router. Output ONLY ONE single-line JSON object with NO explanation or markdown.\n"
        "Allowed actions:\n"
        "- {\"action\":\"volume_set\",\"value\":0..100}\n"
        "- {\"action\":\"volume_step\",\"value\":-50..50}\n"
        "- {\"action\":\"volume_mute\",\"on\":true|false}\n"
        "- {\"action\":\"mic_mute\",\"on\":true|false}\n"
        "- {\"action\":\"media\",\"arg\":\"play_pause\"|\"next\"|\"prev\"}\n"
        "- {\"action\":\"theme_dark\",\"on\":true|false}\n"
        "- {\"action\":\"hidden_files\",\"on\":true|false}\n"
        "- {\"action\":\"file_extensions\",\"on\":true|false}\n"
        "- {\"action\":\"system_switch\",\"arg\":\"bluetooth\"|\"wlan\"|\"keep-awake\",\"on\":true|false}\n"
        "- {\"action\":\"toggle_setting\",\"arg\":\"Section/Key\"|\"Section/Key=choice\",\"on\":true|false} (toggle a WinShun feature on/off)\n"
        "- {\"action\":\"toggle_plugin\",\"arg\":\"winshun.<id>\",\"on\":true|false} (enable/disable a WinShun plugin)\n"
        "- {\"action\":\"lock_screen\"}\n"
        "- {\"action\":\"export_diagnostics\"} (when user reports a bug/crash/lag or asks to export logs/diagnostics)\n"
        "- {\"action\":\"open_settings\",\"arg\":\"general\"|\"plugins\"|\"appearance\"|\"shortcuts\"|\"plugin/winshun.<id>\"|\"search:<keyword>\"|\"ms-settings:sound\"|\"ms-settings:bluetooth\"|\"ms-settings:network-wifi\"}\n"
        "- {\"action\":\"show_clipboard\"} (open WinShun clipboard history panel)\n"
        "- {\"action\":\"screenshot\",\"arg\":\"start\"|\"ocr\"|\"last\"}\n"
        "- {\"action\":\"translate\",\"arg\":\"<text>\"}\n"
        "- {\"action\":\"web_search\",\"site\":\"<optional site name>\",\"arg\":\"<query>\"}\n"
        "- {\"action\":\"search_content\",\"arg\":\"<text inside files>\"}\n"
        "- {\"action\":\"search\",\"arg\":\"<file or query>\"} (also use for shutdown/restart/sleep/recycle-bin confirmation: arg=\"关机\"|\"重启\"|\"睡眠\"|\"清空回收站\")\n"
        "- {\"action\":\"open_app\",\"arg\":\"<app, favorite folder, or website name>\"}\n"
        "- {\"action\":\"close_app\",\"arg\":\"<app name>\"}\n"
        "- {\"action\":\"none\"} if unclear or unrelated.\n";

    const AsrResult res = polishTextWithLlm(utf8Text, req, cancel, chinese);
    if (!res.ok || res.text.empty())
        return {};
    return parseAiVoiceCommandJson(res.text);
}

VoiceCommandOutcome executeVoiceCommand(const VoiceIntent& intent, const VoiceHostBridge& host, bool zh)
{
    VoiceCommandOutcome out;
    if (intent.kind == VoiceIntentKind::None)
        return out;
    out.handled = true;

    switch (intent.kind) {
    case VoiceIntentKind::VolumeSet: {
        int applied = intent.intValue;
        if (setSystemVolume(intent.intValue, applied)) {
            out.ok = true;
            out.summary = zh ? ("音量已设为 " + std::to_string(applied) + "%")
                             : ("Volume set to " + std::to_string(applied) + "%");
        } else {
            out.isError = true;
            out.summary = zh ? "无法调节系统音量" : "Could not adjust system volume";
        }
        return out;
    }
    case VoiceIntentKind::VolumeStep: {
        int applied = 0;
        if (stepSystemVolume(intent.intValue, applied)) {
            out.ok = true;
            out.summary = zh ? ("音量已调至 " + std::to_string(applied) + "%")
                             : ("Volume: " + std::to_string(applied) + "%");
        } else {
            out.isError = true;
            out.summary = zh ? "无法调节系统音量" : "Could not adjust system volume";
        }
        return out;
    }
    case VoiceIntentKind::VolumeMute: {
        if (setSystemMute(intent.boolValue)) {
            out.ok = true;
            out.summary = intent.boolValue
                ? (zh ? "系统已静音" : "System muted")
                : (zh ? "已取消静音" : "System unmuted");
        } else {
            out.isError = true;
            out.summary = zh ? "无法切换静音状态" : "Could not toggle mute";
        }
        return out;
    }
    case VoiceIntentKind::MicMute: {
        if (setMicMute(intent.boolValue)) {
            out.ok = true;
            out.summary = intent.boolValue
                ? (zh ? "麦克风已静音（闭麦）" : "Microphone muted")
                : (zh ? "麦克风已开启（开麦）" : "Microphone unmuted");
        } else {
            out.isError = true;
            out.summary = zh ? "无法切换麦克风静音状态" : "Could not toggle microphone mute";
        }
        return out;
    }
    case VoiceIntentKind::MediaControl: {
        if (intent.arg == "next") {
            sendMediaVirtualKey(VK_MEDIA_NEXT_TRACK);
            out.ok = true;
            out.summary = zh ? "已切换下一首" : "Next track";
        } else if (intent.arg == "prev") {
            sendMediaVirtualKey(VK_MEDIA_PREV_TRACK);
            out.ok = true;
            out.summary = zh ? "已切换上一首" : "Previous track";
        } else {
            sendMediaVirtualKey(VK_MEDIA_PLAY_PAUSE);
            out.ok = true;
            out.summary = zh ? "已切换播放 / 暂停" : "Toggled play / pause";
        }
        return out;
    }
    case VoiceIntentKind::ThemeDark: {
        if (setWindowsDarkTheme(intent.boolValue)) {
            out.ok = true;
            out.summary = intent.boolValue
                ? (zh ? "已切换为深色模式" : "Switched to Dark mode")
                : (zh ? "已切换为浅色模式" : "Switched to Light mode");
        } else {
            out.isError = true;
            out.summary = zh ? "切换系统主题失败" : "Could not change Windows theme";
        }
        return out;
    }
    case VoiceIntentKind::HiddenFiles: {
        if (setExplorerAdvancedDword(L"Hidden", intent.boolValue ? 1u : 2u)) {
            out.ok = true;
            out.summary = intent.boolValue
                ? (zh ? "已显示隐藏文件" : "Showing hidden files")
                : (zh ? "已隐藏隐藏文件" : "Hiding hidden files");
        } else {
            out.isError = true;
            out.summary = zh ? "修改隐藏文件设置失败" : "Could not update hidden files setting";
        }
        return out;
    }
    case VoiceIntentKind::FileExtensions: {
        if (setExplorerAdvancedDword(L"HideFileExt", intent.boolValue ? 0u : 1u)) {
            out.ok = true;
            out.summary = intent.boolValue
                ? (zh ? "已显示文件扩展名" : "Showing file extensions")
                : (zh ? "已隐藏文件扩展名" : "Hiding file extensions");
        } else {
            out.isError = true;
            out.summary = zh ? "修改文件扩展名设置失败" : "Could not update file extension setting";
        }
        return out;
    }
    case VoiceIntentKind::SystemSwitch: {
        // Try native WinShun system_switch host tool first (newer WinShun builds).
        if (host.callTool) {
            winshun::Json::Object args {{"id", intent.arg}, {"action", intent.hasBool ? (intent.boolValue ? "on" : "off") : "toggle"}};
            const winshun::Json ans = host.callTool("system_switch", winshun::Json(std::move(args)));
            if (!ans.has("error") && ans["ok"].toBool()) {
                out.ok = true;
                const std::string label = intent.arg == "bluetooth" ? (zh ? "蓝牙" : "Bluetooth")
                    : intent.arg == "wlan"                          ? "Wi-Fi"
                                                                    : (zh ? "保持唤醒" : "Keep awake");
                out.summary = intent.hasBool
                    ? (intent.boolValue ? (zh ? ("已开启 " + label) : ("Turned on " + label))
                                        : (zh ? ("已关闭 " + label) : ("Turned off " + label)))
                    : (zh ? ("已切换 " + label) : ("Toggled " + label));
                return out;
            }
        }
        // Seamless fallback for WinShun 0.99.24: open launcher directly at the switch row.
        const std::string q = intent.arg == "bluetooth" ? (zh ? "蓝牙" : "Bluetooth")
            : intent.arg == "wlan"                      ? "WLAN"
                                                        : (zh ? "保持唤醒" : "Keep awake");
        if (callShowLauncher(host, q)) {
            out.ok = true;
            out.summary = zh ? ("已定位到「" + q + "」开关，按 Enter 确认") : ("Opened " + q + " switch (press Enter)");
        } else {
            out.isError = true;
            out.summary = zh ? "无法打开系统开关" : "Could not open system switch";
        }
        return out;
    }
    case VoiceIntentKind::ToggleSetting: {
        std::string key = intent.arg;
        std::string choiceVal;
        if (const std::size_t eq = key.find('='); eq != std::string::npos) {
            choiceVal = key.substr(eq + 1);
            key.resize(eq);
        }
        if (host.callTool) {
            winshun::Json::Object args {{"key", key}};
            if (!choiceVal.empty())
                args["value"] = choiceVal;
            else
                args["value"] = intent.boolValue;
            const winshun::Json ans = host.callTool("set_setting", winshun::Json(std::move(args)));
            if (!ans.has("error")) {
                const std::string title = ans["title"].toString().empty() ? key : ans["title"].toString();
                if (ans["ok"].toBool()) {
                    out.ok = true;
                    const bool needExp = ans["explorerRestart"].toBool();
                    if (!choiceVal.empty()) {
                        out.summary = zh ? ("已切换「" + title + "」") : ("Updated " + title);
                    } else {
                        out.summary = intent.boolValue
                            ? (zh ? ("已开启「" + title + "」") : ("Enabled " + title))
                            : (zh ? ("已关闭「" + title + "」") : ("Disabled " + title));
                    }
                    if (needExp)
                        out.summary += zh ? "（重启资源管理器后生效）" : " (restart Explorer)";
                    return out;
                }
                if (ans["needsConfirm"].toBool()) {
                    out.ok = true;
                    out.summary = zh ? ("「" + title + "」需手动确认，已在设置中定位")
                                     : ("Opened " + title + " for confirmation");
                    return out;
                }
                out.isError = true;
                out.summary = ans["error"].toString().empty()
                    ? (zh ? ("修改「" + title + "」失败") : ("Could not update " + title))
                    : ans["error"].toString();
                return out;
            }
        }
        // Fallback for WinShun 0.99.24 (before set_setting host tool): jump straight to the exact row.
        if (openWinShunSettingsLink("option/" + key, host)) {
            out.ok = true;
            out.summary = zh ? "已定位到该开关（更新 Win顺 后可直接语音开关）"
                             : "Opened setting row (update WinShun for direct toggle)";
        } else {
            out.isError = true;
            out.summary = zh ? "无法修改该 Win顺 设置" : "Could not update WinShun setting";
        }
        return out;
    }
    case VoiceIntentKind::TogglePlugin: {
        if (host.callTool) {
            winshun::Json::Object args {{"id", intent.arg}, {"enabled", intent.boolValue}};
            const winshun::Json ans = host.callTool("toggle_plugin", winshun::Json(std::move(args)));
            if (!ans.has("error")) {
                const std::string name = ans["name"].toString().empty() ? intent.arg : ans["name"].toString();
                if (ans["ok"].toBool()) {
                    out.ok = true;
                    out.summary = intent.boolValue
                        ? (zh ? ("已启用插件「" + name + "」") : ("Enabled plugin " + name))
                        : (zh ? ("已停用插件「" + name + "」") : ("Disabled plugin " + name));
                    return out;
                }
                if (ans["missing"].toBool()) {
                    out.ok = true;
                    out.summary = zh ? "尚未安装该插件，已打开插件库" : "Plugin not installed; opened library";
                    return out;
                }
                if (ans["needsConfirm"].toBool()) {
                    out.ok = true;
                    out.summary = zh ? ("已打开「" + name + "」插件卡片，请点击确认")
                                     : ("Opened " + name + " card for confirmation");
                    return out;
                }
            }
        }
        // Fallback for WinShun 0.99.24: open & expand that exact plugin card.
        if (openWinShunSettingsLink("plugin/" + intent.arg, host)) {
            out.ok = true;
            out.summary = zh ? "已打开对应插件卡片（更新 Win顺 后可直接语音开关）"
                             : "Opened plugin card (update WinShun for direct toggle)";
        } else {
            out.isError = true;
            out.summary = zh ? "无法切换该插件状态" : "Could not toggle plugin";
        }
        return out;
    }
    case VoiceIntentKind::LockScreen: {
        if (::LockWorkStation()) {
            out.ok = true;
            out.summary = zh ? "已锁定屏幕" : "Screen locked";
        } else {
            out.isError = true;
            out.summary = zh ? "锁屏失败" : "Could not lock workstation";
        }
        return out;
    }
    case VoiceIntentKind::ExportDiagnostics: {
        // 1. Prefer direct WinShun export_diagnostics host tool (generates WinShun-diagnostics.zip & opens folder).
        if (host.callTool) {
            const winshun::Json ans = host.callTool("export_diagnostics", winshun::Json::Object {});
            if (!ans.has("error")) {
                out.ok = true;
                out.summary = zh ? "诊断日志 WinShun-diagnostics.zip 已导出" : "Exported WinShun-diagnostics.zip";
                return out;
            }
        }
        // 2. Fallback on WinShun 0.99.24: jump directly to Launcher/Renderer at the
        // very bottom of General (right above "诊断日志 / 导出诊断日志") so the export
        // button is immediately on screen without scrolling.
        if (openWinShunSettingsLink("option/Launcher/Renderer", host, "诊断日志")) {
            out.ok = true;
            out.summary = zh ? "已定位到底部「诊断日志」，点「导出诊断日志」即可生成 zip"
                             : "Scrolled to Diagnostics row: click Export diagnostics";
            out.toast = out.summary;
        } else {
            out.isError = true;
            out.summary = zh ? "请打开 Win顺 设置 › 常规 › 诊断日志" : "Open WinShun Settings › General › Diagnostics";
        }
        return out;
    }
    case VoiceIntentKind::OpenSettings: {
        if (startsWith(intent.arg, "ms-settings:")) {
            if (shellOpenTarget(winshun::wide(intent.arg))) {
                out.ok = true;
                out.summary = zh ? "已打开 Windows 系统设置" : "Opened Windows Settings";
            } else {
                out.isError = true;
                out.summary = zh ? "无法打开 Windows 设置" : "Could not open Windows Settings";
            }
            return out;
        }
        if (openWinShunSettingsLink(intent.arg, host)) {
            out.ok = true;
            out.summary = startsWith(intent.arg, "plugin/")
                ? (zh ? "已定位到对应插件设置" : "Opened plugin settings card")
                : startsWith(intent.arg, "option/")
                ? (zh ? "已定位到对应设置项" : "Opened exact WinShun setting")
                : startsWith(intent.arg, "search:")
                ? (zh ? ("已查找设置：" + intent.arg.substr(7)) : ("Located setting: " + intent.arg.substr(7)))
                : (zh ? "已打开对应 Win顺 设置页" : "Opened WinShun Settings page");
        } else {
            out.isError = true;
            out.summary = zh ? "无法打开 Win顺 设置" : "Could not open WinShun Settings";
        }
        return out;
    }
    case VoiceIntentKind::ShowClipboard: {
        if (host.callTool) {
            const winshun::Json ans = host.callTool("show_clipboard", winshun::Json::Object {});
            if (!ans.has("error")) {
                out.ok = true;
                out.summary = zh ? "已打开剪贴板历史" : "Opened clipboard history";
                return out;
            }
        }
        out.isError = true;
        out.summary = zh ? "当前 Win顺 版本暂不支持语音直开剪贴板（可按快捷键或更新 Win顺）"
                         : "Upgrade WinShun for direct voice clipboard open";
        return out;
    }
    case VoiceIntentKind::Screenshot: {
        if (host.callTool) {
            const winshun::Json ans = host.callTool("screenshot", winshun::Json::Object {{"item", intent.arg}});
            if (!ans.has("error")) {
                const std::string st = ans["state"].toString();
                if (st == "missing") {
                    out.ok = true;
                    out.summary = zh ? "尚未安装截图插件，已打开插件库" : "Screenshot plugin not installed; opened library";
                } else if (st == "off") {
                    out.ok = true;
                    out.summary = zh ? "截图插件未启用，已打开设置卡片" : "Screenshot plugin disabled; opened card";
                } else {
                    out.ok = true;
                    out.summary = intent.arg == "ocr" ? (zh ? "已启动屏幕文字识别" : "Started screen OCR")
                        : intent.arg == "last"        ? (zh ? "已贴出最近截图" : "Pinned last screenshot")
                                                      : (zh ? "已开始截图" : "Started screenshot");
                }
                return out;
            }
        }
        out.isError = true;
        out.summary = zh ? "无法启动截图（请确认插件有 winshun:open 权限）" : "Could not start screenshot";
        return out;
    }
    case VoiceIntentKind::Translate: {
        if (host.callTool) {
            const winshun::Json ans = host.callTool("translate_text", winshun::Json::Object {{"text", intent.arg}});
            if (!ans.has("error") && ans["state"].toString() == "ok" && !ans["text"].toString().empty()) {
                const std::string translated = ans["text"].toString();
                copyTextToClipboard(translated);
                out.ok = true;
                out.summary = zh ? ("译文（已复制）：" + translated) : ("Copied: " + translated);
                out.toast = translated;
                return out;
            }
        }
        if (callShowLauncher(host, "tr " + intent.arg)) {
            out.ok = true;
            out.summary = zh ? ("已在 Win顺 翻译：" + intent.arg) : ("Translating: " + intent.arg);
        } else {
            out.isError = true;
            out.summary = zh ? "翻译插件未启用，请先启用翻译插件" : "Translate plugin unavailable";
        }
        return out;
    }
    case VoiceIntentKind::WebSearch: {
        if (host.callTool) {
            winshun::Json::Object args {{"text", intent.arg}};
            if (!intent.site.empty())
                args["site"] = intent.site;
            const winshun::Json ans = host.callTool("web_search", winshun::Json(std::move(args)));
            if (!ans.has("error")) {
                if (ans["state"].toString() == "unknown_site") {
                    out.isError = true;
                    out.summary = zh
                        ? ("网页搜索未找到「" + intent.site + "」，可在网页搜索设置中添加")
                        : ("Site \"" + intent.site + "\" not in Web Search settings");
                    return out;
                }
                const std::string siteName = ans["siteName"].toString();
                out.ok = true;
                if (!siteName.empty()) {
                    out.summary = zh ? ("已用" + siteName + "搜索：" + intent.arg)
                                     : ("Searched " + siteName + ": " + intent.arg);
                } else {
                    out.summary = zh ? ("已网页搜索：" + intent.arg) : ("Web search: " + intent.arg);
                }
                return out;
            }
        }
        if (callShowLauncher(host, intent.arg)) {
            out.ok = true;
            out.summary = zh ? ("已在 Win顺 搜索：" + intent.arg) : ("Searching: " + intent.arg);
        } else {
            out.isError = true;
            out.summary = zh ? "网页搜索失败" : "Web search failed";
        }
        return out;
    }
    case VoiceIntentKind::SearchLauncher: {
        if (callShowLauncher(host, intent.arg, intent.boolValue)) {
            out.ok = true;
            out.summary = intent.arg.empty()
                ? (zh ? "已打开 Win顺 搜索框" : "Opened WinShun launcher")
                : intent.boolValue
                ? (zh ? ("已搜文件内容：" + intent.arg) : ("Searching file content: " + intent.arg))
                : (zh ? ("已搜索：" + intent.arg) : ("Searching: " + intent.arg));
        } else {
            out.isError = true;
            out.summary = zh ? "无法唤起 Win顺 搜索框" : "Could not open WinShun launcher";
        }
        return out;
    }
    case VoiceIntentKind::OpenApp: {
        // 1. Ask WinShun host first so portable software folders, user aliases,
        //    Store/MSIX apps, desktop shortcuts, favorites (folders/apps/URLs),
        //    and configured websites open directly with proper unelevated launch.
        if (host.callTool) {
            const winshun::Json ans = host.callTool("open_target", winshun::Json::Object {{"query", intent.arg}});
            if (!ans.has("error")) {
                const std::string state = ans["state"].toString();
                if (state == "opened") {
                    const std::string name = ans["name"].toString().empty() ? intent.arg : ans["name"].toString();
                    out.ok = true;
                    out.summary = zh ? ("已打开 " + name) : ("Opened " + name);
                    return out;
                }
                if (state == "ambiguous") {
                    if (callShowLauncher(host, intent.arg)) {
                        out.ok = true;
                        out.summary = zh ? ("找到多个「" + intent.arg + "」，请在 Win顺 按 Enter 选择")
                                         : ("Multiple matches for \"" + intent.arg + "\" (press Enter)");
                        return out;
                    }
                }
            }
        }
        // 2. Built-in Windows shell targets (Recycle Bin, This PC, Desktop, Downloads,
        //    Notepad, etc.) and fallback for older WinShun hosts without open_target.
        std::string launched;
        if (launchKnownOrStartMenuApp(intent.arg, launched)) {
            out.ok = true;
            out.summary = zh ? ("已打开 " + launched) : ("Opened " + launched);
            return out;
        }
        // 3. Fallback: hand straight to WinShun's instant launcher search.
        if (callShowLauncher(host, intent.arg)) {
            out.ok = true;
            out.summary = zh ? ("已在 Win顺 查找「" + intent.arg + "」，按 Enter 打开")
                             : ("Found in WinShun: " + intent.arg + " (press Enter)");
        } else {
            out.isError = true;
            out.summary = zh ? ("未找到程序：" + intent.arg) : ("App not found: " + intent.arg);
        }
        return out;
    }
    case VoiceIntentKind::CloseApp: {
        // Always route process termination through WinShun's `kill` list so the
        // user confirms the exact process before ending it (zero accidental data loss).
        if (callShowLauncher(host, "kill " + intent.arg)) {
            out.ok = true;
            out.summary = zh ? ("已定位进程「" + intent.arg + "」，按 Enter 确认结束")
                             : ("Located process \"" + intent.arg + "\" (Enter to end)");
        } else {
            out.isError = true;
            out.summary = zh ? "无法打开进程结束列表" : "Could not open process killer";
        }
        return out;
    }
    case VoiceIntentKind::None:
        break;
    }
    return out;
}

} // namespace micfeedback
