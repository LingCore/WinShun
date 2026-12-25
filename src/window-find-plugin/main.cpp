// WinShunWindowFind.exe: the winshun.window-find plugin in the plugin library
// (package/, "窗内定位"; not in the setup). A resident C++ plugin on the
// single-header SDK (src/plugins-sdk/winshun.h):
//   1. Blind type-to-locate with Chinese pinyin, Cyrillic, diacritic folding, and
//      fuzzy matching in standard Windows list/tree controls (SysListView32,
//      SysTreeView32, ListBox), using an on-demand keyboard hook installed ONLY
//      while such a control holds focus.
//   2. Global hotkey (default Win+Alt+F) or launcher command (窗内 / 定位 / wf / окно)
//      to search all interactive UI Automation elements across ANY active window
//      (tabs, list/tree items, buttons, checkboxes/switches, inputs, menus, links).
//   3. Real-time hollow accent highlight ring (HighlightMark) over the matched
//      control and safe semantic confirmation (never accidentally closing #32770
//      dialogs on Enter).
// No Qt, static CRT, Direct2D software rendering (~3 MB idle + IdleTrim).

#include "winshun.h"

#include "FocusWatch.h"
#include "IdleTrim.h"
#include "Matcher.h"
#include "PopupWindow.h"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

using winshun::Item;
using winshun::Items;
using winshun::Json;
using winshun::Query;

namespace {

constexpr const char* kIcon = "ph:crosshair-simple";
constexpr const char* kPausedIcon = "ph:pause-circle";
constexpr const char* kInfoIcon = "ph:info";

std::string defaultExcluded()
{
    return "Everything.exe;TOTALCMD.EXE;TOTALCMD64.EXE;dopus.exe;Ditto.exe";
}

constexpr const char* tr(winfind::Lang lang, const char* zh, const char* en, const char* ru) noexcept
{
    switch (lang) {
    case winfind::Lang::Zh:
        return zh;
    case winfind::Lang::Ru:
        return ru;
    case winfind::Lang::En:
    default:
        return en;
    }
}

class WindowFind : public winshun::Plugin {
protected:
    std::string name() const override { return "winshun.window-find"; }

    void initialized() override
    {
        wsplugin::trimWhenIdle();
        winfind::PopupController::Callbacks cb;
        cb.popupStateChanged = [this](bool open) {
            if (m_watch)
                m_watch->setPopupOpen(open);
        };
        cb.giveBackKeys = [this](HWND root, HWND control, const std::vector<winfind::KeyStroke>& keys) {
            if (m_watch)
                m_watch->giveBack(root, control, keys);
        };
        cb.log = [this](std::string level, std::string msg) {
            log(level, msg);
        };
        m_popup = std::make_unique<winfind::PopupController>(std::move(cb));
        m_watch = std::make_unique<winfind::FocusWatch>(
            [this](winfind::TypedTrigger trig) {
                if (m_popup)
                    m_popup->openForList(std::move(trig));
            },
            [this](std::uint64_t reqId, std::wstring text, winfind::KeyStroke key) {
                if (m_popup)
                    m_popup->appendBufferedKey(reqId, std::move(text), key);
            });
        applyLook();
        applyConfig();
        applyHotkey();
    }

    void settingsChanged(const Json&) override
    {
        applyLook();
        applyConfig();
        applyHotkey();
    }

    void appearanceChanged() override { applyLook(); }

    void shuttingDown() override
    {
        m_watch.reset();
        if (m_popup) {
            m_popup->dismiss();
            m_popup.reset();
        }
    }

    void hotkey(const std::string&) override
    {
        wsplugin::Working busy;
        if (!m_watch || !m_popup)
            return;
        const winfind::LastWindow target = m_watch->currentTarget();
        if (!target.root) {
            log("info", "hotkey: no active external window to search");
            return;
        }
        m_popup->openForWindow(target.root, target.focus);
    }

    Items query(const Query& q) override
    {
        wsplugin::Working busy;
        const winfind::Lang lang = winfind::langFromLocale(locale());
        const std::string text = winshun::trim(q.text);
        const bool listOn = settingBool("listTyping", true);
        const bool paused = m_paused.load();
        const std::string hk = settingString("hotkey", "Win+Alt+F");
        const winfind::LastWindow target = m_watch ? m_watch->lastExternal() : winfind::LastWindow {};

        Items items;
        if (target.root) {
            wchar_t titleBuf[160] {};
            ::InternalGetWindowText(target.root, titleBuf, static_cast<int>(std::size(titleBuf)));
            std::string title = winshun::utf8(titleBuf);
            if (title.empty())
                title = tr(lang, "上一个窗口", "Previous window", "Предыдущее окно");

            std::string itemTitle;
            switch (lang) {
            case winfind::Lang::Zh:
                itemTitle = "搜索窗口「" + title + "」";
                break;
            case winfind::Lang::Ru:
                itemTitle = "Поиск в окне «" + title + "»";
                break;
            case winfind::Lang::En:
            default:
                itemTitle = "Search window \"" + title + "\"";
                break;
            }

            const bool targetElevated = winfind::FocusWatch::isHigherIntegrity(target.pid);
            std::string sub;
            if (targetElevated) {
                sub = tr(lang,
                    "此窗口以管理员身份运行 · 需以管理员身份运行 Win顺",
                    "This window runs as administrator · Run WinShun as administrator",
                    "Окно запущено от имени администратора · Запустите WinShun от имени администратора");
            } else {
                sub = tr(lang,
                    "扫描按钮、标签页、列表项、开关与输入框",
                    "Scan buttons, tabs, list items, toggles & inputs",
                    "Кнопки, вкладки, списки, переключатели и поля");
                if (!hk.empty()) {
                    sub += lang == winfind::Lang::Zh ? (" · 快捷键 " + hk) : (" · " + hk);
                }
            }

            Item search("search", std::move(itemTitle), std::move(sub));
            search.icon = kIcon;
            search.data = Json::Object {
                {"root", std::to_string(reinterpret_cast<std::uintptr_t>(target.root))},
                {"focus", std::to_string(reinterpret_cast<std::uintptr_t>(target.focus))},
                {"pid", static_cast<unsigned long long>(target.pid)},
            };
            items.push_back(std::move(search));
        }

        if (listOn) {
            Item toggle("toggle-pause",
                paused ? tr(lang, "恢复列表直接打字定位", "Resume list type-to-locate", "Возобновить быстрый ввод в списках")
                       : tr(lang, "暂停列表直接打字定位", "Pause list type-to-locate", "Приостановить быстрый ввод в списках"),
                paused ? tr(lang, "已暂停 · Enter 恢复", "Paused · Enter to resume", "На паузе · Enter — возобновить")
                       : tr(lang, "已开启 · 焦点在经典列表/树控件时打字即定位",
                             "Active · Type directly in classic list/tree controls",
                             "Активно · ввод прямо в списках и деревьях"));
            toggle.icon = paused ? kPausedIcon : kIcon;
            items.push_back(std::move(toggle));
        }

        if (text.empty()) {
            const bool elevated = winfind::FocusWatch::ownProcessElevated();
            std::string infoTitle = elevated
                ? tr(lang, "已启用管理员权限（支持服务、注册表、设备管理器）",
                      "Running elevated (covers Services, Regedit, Device Manager)",
                      "Права администратора (Службы, Реестр, Диспетчер устройств)")
                : tr(lang, "当前为普通权限（管理员窗口需以管理员运行 Win顺）",
                      "Standard rights (run WinShun as administrator for elevated windows)",
                      "Обычные права (для окон администратора запустите WinShun от имени администратора)");
            std::string infoSub;
            if (hk.empty()) {
                infoSub = tr(lang, "可在插件设置里配置全局快捷键",
                    "Configure a shortcut in plugin settings",
                    "Назначьте горячую клавишу в настройках плагина");
            } else {
                switch (lang) {
                case winfind::Lang::Zh:
                    infoSub = "任意窗口按 " + hk + " 搜窗内控件";
                    break;
                case winfind::Lang::Ru:
                    infoSub = "Нажмите " + hk + " в любом окне для поиска элементов";
                    break;
                case winfind::Lang::En:
                default:
                    infoSub = "Press " + hk + " in any window to search controls";
                    break;
                }
            }
            Item info("info", std::move(infoTitle), std::move(infoSub));
            info.icon = kInfoIcon;
            info.valid = false;
            items.push_back(std::move(info));
        }

        return items;
    }

    winshun::Effects action(const winshun::ActionRequest& a) override
    {
        wsplugin::Working busy;
        if (!a.action.empty() && a.action != "default")
            return {};
        const std::string id = a.item["id"].toString();
        if (id == "search" && m_popup) {
            const Json& data = a.item["data"];
            const HWND root = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(std::strtoull(data["root"].toString().c_str(), nullptr, 10)));
            const HWND focus = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(std::strtoull(data["focus"].toString().c_str(), nullptr, 10)));
            DWORD pid = 0;
            if (root && ::IsWindow(root))
                ::GetWindowThreadProcessId(root, &pid);
            if (root && pid == static_cast<DWORD>(data["pid"].toInt()))
                m_popup->openForWindow(root, focus && ::IsWindow(focus) ? focus : nullptr);
            return {winshun::effect::hide()};
        }
        if (id == "toggle-pause") {
            const bool nowPaused = !m_paused.load();
            m_paused.store(nowPaused);
            applyConfig();
            refresh();
            const winfind::Lang lang = winfind::langFromLocale(locale());
            return {winshun::effect::notify(nowPaused
                ? tr(lang, "列表直接打字定位已暂停", "List type-to-locate paused", "Быстрый ввод в списках приостановлен")
                : tr(lang, "列表直接打字定位已恢复", "List type-to-locate resumed", "Быстрый ввод в списках возобновлён"))};
        }
        return {};
    }

private:
    bool settingBool(const char* key, bool fallback) const
    {
        const Json& v = settings()[key];
        return v.isBool() ? v.toBool() : fallback;
    }

    std::string settingString(const char* key, const std::string& fallback) const
    {
        const Json& v = settings()[key];
        return v.isString() ? v.toString() : fallback;
    }

    void applyConfig()
    {
        if (!m_watch)
            return;
        winfind::WatchConfig cfg;
        cfg.listTyping = settingBool("listTyping", true);
        cfg.paused = m_paused.load();
        cfg.excluded = winfind::parseExcludedPrograms(winshun::wide(settingString("exclude", defaultExcluded())));
        m_watch->configure(std::move(cfg));
    }

    void applyHotkey()
    {
        if (!capabilities()["hostHotkeys"].toBool())
            return;
        const std::string hk = winshun::trim(settingString("hotkey", "Win+Alt+F"));
        std::vector<std::string> keys;
        if (!hk.empty())
            keys.push_back(hk);
        const auto errors = registerHotkeys(keys);
        if (!errors.empty()) {
            for (const auto& [k, err] : errors)
                log("warning", "could not register hotkey " + k + " (error " + std::to_string(err) + ")");
        }
    }

    void applyLook()
    {
        if (!m_popup)
            return;
        winfind::Look l;
        l.dark = theme() == "dark";
        l.lang = winfind::langFromLocale(locale());
        l.highlight = settingBool("highlight", true);
        l.rounded = appearance()["corners"].toString() != "square";

        const std::string sz = appearance()["uiSize"].toString();
        l.uiScale = sz == "compact" ? 0.92f : sz == "comfortable" ? 1.10f : 1.0f;

        const std::string font = appearance()["resolvedUiFont"].toString();
        if (!font.empty())
            l.fontFamily = winshun::wide(font);

        const Json& native = appearance()["nativeLook"];
        if (native.isObject()) {
            if (native["rounded"].isBool())
                l.rounded = native["rounded"].toBool();
            if (!native["dark"].isBool() || native["dark"].toBool() == l.dark) {
                l.background = winfind::parseArgb(native["background"].toString());
                l.layer = winfind::parseArgb(native["layer"].toString());
                l.windowEdge = winfind::parseArgb(native["windowEdge"].toString());
                l.divider = winfind::parseArgb(native["divider"].toString());
                l.text = winfind::parseArgb(native["text"].toString());
                l.subtext = winfind::parseArgb(native["subtext"].toString());
                l.faint = winfind::parseArgb(native["faint"].toString());
                l.hover = winfind::parseArgb(native["hover"].toString());
                l.tagFill = winfind::parseArgb(native["tagFill"].toString());
                l.accent = winfind::parseArgb(native["accent"].toString());
                l.accentFill = winfind::parseArgb(native["accentFill"].toString());
                l.accentText = winfind::parseArgb(native["accentText"].toString());
            }
        }
        m_popup->setLook(std::move(l));
    }

    std::atomic<bool> m_paused {false};
    std::unique_ptr<winfind::PopupController> m_popup;
    std::unique_ptr<winfind::FocusWatch> m_watch;
};

} // namespace

int main()
{
    WindowFind plugin;
    return plugin.serve();
}
