// WinShunGestures.exe: the winshun.gestures plugin in the plugin library
// (package/, "鼠标手势"; not in the setup). A resident C++ plugin on the
// single-header SDK (src/plugins-sdk/winshun.h), started with Win顺 and
// kept running: hold the right button and draw, push the pointer into a
// corner of the screen or rub it along an edge, and its rule does what it
// says (Gesture.h holds the rules, Engine.cpp hooks the mouse and draws).
// The keyword 手势 / gestures lists them and
// pauses them.

#include "winshun.h"

#include "EditorHost.h"
#include "EditorStub.h"
#include "Engine.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>

using winshun::Item;
using winshun::Items;
using winshun::Json;
using winshun::Query;

namespace {

constexpr const char* kIcon = "ph:mouse-right-click";
constexpr const char* kPauseIcon = "ph:pause";
constexpr const char* kPlayIcon = "ph:play";

constexpr wchar_t kMessageWindow[] = L"WinShun.MessageWindow";

std::optional<std::uint32_t> argb(const Json& value)
{
    const std::string s = value.toString();
    if (s.size() != 9 || s[0] != '#')
        return std::nullopt;
    try {
        return static_cast<std::uint32_t>(std::stoul(s.substr(1), nullptr, 16));
    } catch (...) {
        return std::nullopt;
    }
}

// `top` laid over the opaque `under`: what it looks like there.
std::uint32_t over(std::uint32_t top, std::uint32_t under)
{
    const std::uint32_t a = top >> 24;
    if (a == 0xff)
        return top;
    std::uint32_t out = 0xff000000;
    for (const int shift : {0, 8, 16}) {
        const std::uint32_t t = (top >> shift) & 0xff;
        const std::uint32_t u = (under >> shift) & 0xff;
        out |= ((t * a + u * (255 - a) + 127) / 255) << shift;
    }
    return out;
}

bool light(std::uint32_t c)
{
    const double r = (c >> 16) & 0xff;
    const double g = (c >> 8) & 0xff;
    const double b = c & 0xff;
    return 0.299 * r + 0.587 * g + 0.114 * b > 150;
}

// 1.0's seven gesture settings, by their keys.
std::vector<std::pair<std::string, std::wstring>> oldSlots(const Json& s)
{
    std::vector<std::pair<std::string, std::wstring>> slots;
    for (const gestures::Slot& slot : gestures::legacySlots()) {
        if (s[slot.key].isString())
            slots.emplace_back(slot.key, winshun::wide(s[slot.key].toString()));
    }
    return slots;
}

// The rules and groups: the setting "rules" once written; before that 1.0's seven
// slots and "more" when they were changed (main() keeps them as rules once,
// Gestures::keepOldSettings); else the defaults.
gestures::RulesData rulesDataFrom(const Json& s)
{
    if (const std::string text = s["rules"].toString(); !text.empty()) {
        if (auto data = gestures::parseRulesData(text))
            return std::move(*data);
    }
    if (auto rules = gestures::migrate(oldSlots(s), winshun::wide(s["more"].toString())))
        return {std::move(*rules), {}};
    return {gestures::defaultRules(), {}};
}

gestures::Settings settingsFrom(const Json& s)
{
    gestures::Settings out;
    gestures::RulesData data = rulesDataFrom(s);
    out.rules = std::move(data.rules);
    out.groups = std::move(data.groups);
    out.excluded = gestures::programList(winshun::wide(s["exclude"].toString()));
    out.buttons = gestures::parseTriggerButtons(s["buttons"].toString());
    if (s["trail"].isBool())
        out.trail = s["trail"].toBool();
    // The words had no switch of their own before #747: the trail's held both (keepOldSettings writes it).
    out.hints = s["hints"].toBool(out.trail);
    if (s["fullScreen"].isBool())
        out.fullScreen = s["fullScreen"].toBool();
    if (s["cornersInExcluded"].isBool())
        out.cornersInExcluded = s["cornersInExcluded"].toBool();
    if (s["cornerDelay"].isNumber())
        out.cornerDwellMs = gestures::clampCornerDwell(static_cast<int>(s["cornerDelay"].toInt()));
    if (s["brightnessStep"].isNumber())
        out.brightnessStep = gestures::clampBrightnessStep(static_cast<int>(s["brightnessStep"].toInt()));
    out.altDrag = s["altDrag"].toBool();
    out.dragCombo = gestures::parseDragComboOr(s["dragCombo"].toString(), gestures::kDefaultMoveCombo);
    out.altResize = s["altResize"].toBool();
    out.resizeCombo = gestures::parseDragComboOr(s["resizeCombo"].toString(), gestures::kDefaultResizeCombo);
    out.barOnly = s["barOnly"].toBool();
    out.bar = out.barOnly || s["bar"].toBool();
    return out;
}

std::string triggerButtonNames(const std::vector<gestures::MouseButton>& buttons, bool zh)
{
    std::wstring joined;
    for (std::size_t i = 0; i < buttons.size(); ++i) {
        if (i > 0)
            joined += zh ? L"、" : L", ";
        joined += gestures::buttonTitle(buttons[i], zh);
    }
    return winshun::utf8(joined);
}

class Gestures : public winshun::Plugin {
public:
    ~Gestures() override
    {
        // Stop the editor and engine first so no new gesture callbacks start,
        // cancel in-flight host calls, and wait for all worker threads before destruction.
        {
            const std::lock_guard lock(m_editorMutex);
            m_ending = true;
        }
        {
            const std::lock_guard lock(m_workersMutex);
            m_stopping = true;
        }
        m_editor.reset();
        m_engine.reset();
        std::unique_lock lock(m_workersMutex);
        m_workersDone.wait(lock, [this] { return m_activeWorkers == 0; });
    }

protected:
    std::string name() const override { return "winshun.gestures"; }

    void initialized() override
    {
        keepOldSettings(settings());
        keepWordsSwitch(settings());
        gestures::EngineOptions o;
        o.log = [this](const std::string& text) { log("info", text); };
        o.showSearch = [this] { showSearch(); };
        o.screenshot = [this](const std::string& item) { screenshot(item); };
        o.open = [this](const std::wstring& target) { open(target); };
        o.run = [this](const std::wstring& line, const std::wstring& words, bool hidden, bool admin) {
            spawnWorker([this, line = winshun::utf8(line), words = winshun::utf8(words), hidden, admin] {
                runLine(line, words, hidden, admin);
            });
        };
        o.findInWinShun = [this](const std::wstring& words) { askHost("show_launcher", Json::Object {{"text", winshun::utf8(words)}}); };
        o.webSearch = [this](const std::wstring& words) { askHost("web_search", Json::Object {{"text", winshun::utf8(words)}}); };
        o.translate = [this](const std::wstring& words, std::function<void(gestures::Translation)> done) {
            spawnWorker([this, text = winshun::utf8(words), done = std::move(done)] {
                if (!m_stopping)
                    done(translate(text));
            });
        };
        o.translateSetup = [this] { askHost("translate_text", Json::Object {{"setup", true}}); };
        o.copy = [this](const std::wstring& words) {
            spawnWorker([this, text = winshun::utf8(words)] {
                const Json answer = tool("clipboard_copy", Json::Object {{"text", text}}, &m_stopping);
                if (answer.has("error"))
                    log("warning", "clipboard_copy: " + answer["error"]["message"].toString());
            });
        };
        o.selectedText = [this](HWND root, bool copy) -> gestures::Selected {
            Json arguments = Json::Object {{"window", static_cast<double>(reinterpret_cast<std::uintptr_t>(root))}};
            if (copy)
                arguments.set("copy", true); // a Win顺 before 0.42.0 does not know it: UI Automation only
            const Json answer = tool("selected_text", std::move(arguments), &m_stopping);
            if (answer.has("error")) {
                log("warning", "selected_text: " + answer["error"]["message"].toString());
                return {};
            }
            return {winshun::wide(answer["text"].toString()), !answer["readable"].isBool() || answer["readable"].toBool()};
        };
        // Which of the rules' shortcuts another program holds (the engine's window thread): the
        // settings window says so on their rows, the one open now and one opened later.
        o.shortcutsRegistered = [this](const std::vector<std::string>& taken) {
            Json list = Json::Array {};
            for (const std::string& on : taken)
                list.push(on);
            const std::lock_guard lock(m_editorMutex);
            m_taken = list;
            if (m_editor && !m_ending)
                m_editor->shortcutsTaken(std::move(list));
        };
        // 这个程序里不用手势: kept like what the settings window changes; it comes back through settingsChanged().
        o.saveExcluded = [this](const std::wstring& text) { updateSettings(Json::Object {{"exclude", winshun::utf8(text)}}); };
        o.power = [this](const std::string& what) -> std::wstring {
            const Json answer = tool("power", Json::Object {{"action", what}}, &m_stopping);
            if (!answer.has("error"))
                return {};
            const std::string message = answer["error"]["message"].toString();
            log("warning", "power " + what + ": " + message);
            return winshun::wide(message.empty() ? "?" : message);
        };
        m_engine = std::make_unique<gestures::Engine>(std::move(o));
        m_engine->configure(settingsFrom(settings()), look());
        if (!dataDir().empty()) {
            ::CreateDirectoryW(winshun::wide(dataDir()).c_str(), nullptr);
            m_pauseFile = winshun::wide(dataDir()) + L"\\paused";
            if (::GetFileAttributesW(m_pauseFile.c_str()) != INVALID_FILE_ATTRIBUTES)
                m_engine->setPaused(true);
        }
        m_engine->start();

        // The settings window (设置 on the card): its own process, started when wanted (EditorHost.h).
        gestures::EditorHost::Hooks hooks;
        hooks.log = [this](const std::string& text) { log("info", text); };
        // What it changed (on its reader thread): kept by Win顺, which sends the merged settings back.
        hooks.save = [this](Json values) { updateSettings(std::move(values)); };
        hooks.pause = [this](bool paused) { setPaused(paused); };
        // The engine leaves its windows alone: a right drag there is for drawing the gesture it records.
        hooks.own = [this](DWORD pid) {
            if (m_engine)
                m_engine->setOwnWindowsOf(pid);
        };
        // A key being recorded there: the shortcuts let go, so it reaches the window (and again when the window ends).
        hooks.recording = [this](bool recording) {
            if (m_engine)
                m_engine->setRecording(recording);
        };
        auto editor = std::make_unique<gestures::EditorHost>(std::move(hooks));
        const std::lock_guard lock(m_editorMutex); // the engine's thread may tell it of the shortcuts already
        m_editor = std::move(editor);
    }

    void settingsChanged(const Json& s) override
    {
        if (m_engine)
            m_engine->configure(settingsFrom(s), look());
        if (m_editor)
            m_editor->update(editorState(s));
    }

    void appearanceChanged() override
    {
        if (m_engine)
            m_engine->configure(settingsFrom(settings()), look());
        if (m_editor)
            m_editor->appearance(appearance());
    }

    void showSettings() override
    {
        if (m_editor && !m_editor->show(editorState(settings())))
            notifyUser(chinese() ? "没能打开鼠标手势的设置窗口" : "The mouse gestures settings window could not be opened");
    }

    void shuttingDown() override
    {
        m_stopping = true;
        if (m_editor)
            m_editor->close(); // before the engine goes: it is told to leave the window's process alone
        if (m_engine)
            m_engine->stop();
    }

    Items query(const Query& q) override
    {
        (void)q;
        const bool zh = chinese();
        const bool paused = m_engine && m_engine->paused();
        const gestures::Settings s = gestures::activeSettings(settingsFrom(settings()));
        Items items;
        Item status("status", "");
        if (paused) {
            status.title = zh ? "鼠标手势已暂停" : "Mouse gestures paused";
            status.subtitle = zh ? "Enter 恢复" : "Enter to resume";
            status.icon = kPlayIcon;
        } else if (s.barOnly) {
            status.title = zh ? "仅使用划词工具条" : "Selection toolbar only";
            status.subtitle = zh ? "选中文字后使用 · Enter 暂停" : "Select text to use the toolbar · Enter to pause";
            status.icon = kPauseIcon;
        } else {
            const std::string btns = triggerButtonNames(s.buttons, zh);
            status.title = zh ? "按住" + btns + "画出手势" : "Hold " + btns + " and draw";
            const std::string count = std::to_string(m_engine ? m_engine->performed() : 0);
            status.subtitle = zh ? "Win顺 启动后用了 " + count + " 次 · 按住停一下再拖，就是平常的拖动 · Enter 暂停"
                                 : "Used " + count + " time(s) since WinShun started · hold still, then drag, for a plain drag · Enter to pause";
            status.icon = kPauseIcon;
        }
        items.push_back(status);
        int n = 0;
        for (const gestures::Rule& rule : s.rules) {
            if (rule.action.kind != gestures::Action::Kind::Nothing)
                items.push_back(row(rule, s.groups, n++, zh));
        }
        return items;
    }

    winshun::Effects action(const winshun::ActionRequest& a) override
    {
        winshun::Effects effects;
        if (a.item["id"].toString() == "status" && a.action == "default" && m_engine) {
            const bool zh = chinese();
            const bool pause = !m_engine->paused();
            setPaused(pause);
            effects.push_back(winshun::effect::notify(pause ? (zh ? "鼠标手势已暂停，鼠标按键照常" : "Mouse gestures paused: mouse buttons are plain again")
                                                            : (zh ? "鼠标手势已恢复" : "Mouse gestures resumed")));
        }
        effects.push_back(winshun::effect::hide());
        return effects;
    }

private:
    // 暂停鼠标手势 on or off, from the launcher's row or the settings window (its reader thread):
    // the engine, the file that keeps it across a restart, and the window that shows it.
    void setPaused(bool pause)
    {
        if (!m_engine)
            return;
        m_engine->setPaused(pause);
        if (!m_pauseFile.empty()) {
            if (pause) {
                if (const HANDLE f = ::CreateFileW(m_pauseFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                    f != INVALID_HANDLE_VALUE)
                    ::CloseHandle(f);
            } else {
                ::DeleteFileW(m_pauseFile.c_str());
            }
        }
        if (m_editor)
            m_editor->pausedChanged(pause);
    }

    // What the settings window is given: the rules that hold (the setting's, or 1.0's, or the
    // defaults), the other options and the look. Read on the serve thread.
    Json editorState(const Json& s) const
    {
        const gestures::Settings g = settingsFrom(s);
        Json state = Json::Object {};
        state.set("rules", gestures::rulesJson(g.rules, g.groups));
        state.set("buttons", gestures::formatTriggerButtons(g.buttons));
        state.set("exclude", s["exclude"].toString());
        state.set("trail", g.trail);
        state.set("hints", g.hints);
        state.set("fullScreen", g.fullScreen);
        state.set("cornersInExcluded", g.cornersInExcluded);
        state.set("altDrag", g.altDrag);
        state.set("dragCombo", gestures::formatDragCombo(g.dragCombo));
        state.set("altResize", g.altResize);
        state.set("resizeCombo", gestures::formatDragCombo(g.resizeCombo));
        state.set("cornerDelay", g.cornerDwellMs);
        state.set("brightnessStep", g.brightnessStep);
        state.set("bar", g.bar);
        state.set("barOnly", g.barOnly);
        state.set("paused", m_engine && m_engine->paused());
        state.set("appearance", appearance());
        {
            const std::lock_guard lock(m_editorMutex);
            state.set("taken", m_taken);
        }
        return state;
    }

    // 1.0's gestures, changed from what they came as: kept as the rules
    // once (2.0 reads only those), the old settings put back as they came so
    // that nothing reads them again.
    void keepOldSettings(const Json& s)
    {
        if (!s["rules"].toString().empty())
            return;
        const auto rules = gestures::migrate(oldSlots(s), winshun::wide(s["more"].toString()));
        if (!rules)
            return;
        Json values = Json::Object {{"rules", gestures::rulesJson(*rules)}, {"more", ""}};
        for (const gestures::Slot& slot : gestures::legacySlots())
            values.set(slot.key, winshun::utf8(slot.fallback));
        updateSettings(std::move(values));
        log("info", "1.0's gestures kept as rules");
    }

    // #747: the words got a switch of their own. Whoever had the trail off had the words off with it:
    // written once from the old switch, so that turning the trail on or off later moves nothing else.
    void keepWordsSwitch(const Json& s)
    {
        if (!s["hints"].isBool())
            updateSettings(Json::Object {{"hints", s["trail"].toBool(true)}});
    }

    gestures::Look look() const
    {
        gestures::Look l;
        l.chinese = chinese();
        const Json& native = appearance()["nativeLook"];
        if (!native.isObject())
            return l;
        if (native["dark"].isBool())
            l.dark = native["dark"].toBool();
        else
            l.dark = theme() == "dark";
        if (native["rounded"].isBool())
            l.rounded = native["rounded"].toBool();
        const auto pick = [&](const char* key, std::uint32_t& into) {
            if (const auto c = argb(native[key]))
                into = *c;
        };
        pick("background", l.background);
        l.background |= 0xff000000; // a card is opaque: nothing behind it to blur
        pick("accent", l.accent);
        pick("accentFill", l.accentFill);
        l.accentFill = over(l.accentFill, l.background);
        pick("accentText", l.onAccent);
        pick("text", l.text);
        pick("subtext", l.subtext);
        if (!argb(native["windowEdge"]))
            pick("menuEdge", l.edge);
        else
            pick("windowEdge", l.edge);
        pick("control", l.control);
        l.control = over(l.control, l.background);
        pick("controlHover", l.controlHover);
        l.controlHover = over(l.controlHover, l.background);
        pick("controlBorder", l.controlBorder);
        // The hint of a gesture that does nothing: grey, the words as on the accent.
        l.muted = light(l.onAccent) ? 0xf0505050 : 0xf0b4b4b4;
        if (native["cardRadius"].isNumber())
            l.cardRadius = static_cast<int>(native["cardRadius"].toInt());
        if (native["controlRadius"].isNumber())
            l.controlRadius = static_cast<int>(native["controlRadius"].toInt());
        return l;
    }

    Item row(const gestures::Rule& rule, const std::vector<gestures::AppGroup>& groups, int n, bool zh) const
    {
        std::wstring title = gestures::triggerTitle(rule.on, zh);
        std::wstring when;
        const auto add = [&](const std::wstring& part) { when += (when.empty() ? L"" : L" · ") + part; };
        if (rule.where != gestures::Zone::Anywhere)
            add(std::wstring(zh ? L"从" : L"started in the ") + gestures::zoneTitle(rule.where, zh) + (zh ? L"画" : L""));
        if (rule.selection)
            add(zh ? L"选中文字时" : L"with words selected");
        if (!rule.group.empty()) {
            const auto it = std::ranges::find_if(groups, [&](const gestures::AppGroup& g) { return g.id == rule.group; });
            const std::wstring name = it != groups.end() ? it->name : winshun::wide(rule.group);
            add(zh ? L"在「" + name + L"」分组里" : L"in group “" + name + L"”");
        } else if (!rule.apps.empty()) {
            std::wstring apps;
            for (const std::wstring& app : rule.apps)
                apps += (apps.empty() ? L"" : L", ") + app;
            add((zh ? L"在 " : L"in ") + apps + (zh ? L" 里" : L""));
        }
        Item item("r" + std::to_string(n), winshun::utf8(title + L"  " + gestures::ruleTitle(rule, zh)));
        item.subtitle = winshun::utf8(when);
        if (rule.action.kind == gestures::Action::Kind::Invalid)
            item.subtitle = zh ? "这项设置看不懂，请在设置里重新选一个动作" : "This rule is not understood: choose its action again in the settings";
        item.icon = kIcon;
        item.valid = false;
        return item;
    }

    template <typename Fn>
    void spawnWorker(Fn&& fn)
    {
        {
            const std::lock_guard lock(m_workersMutex);
            if (m_stopping)
                return;
            ++m_activeWorkers;
        }
        try {
            std::thread([this, task = std::forward<Fn>(fn)]() mutable {
                struct Guard {
                    Gestures* self;
                    ~Guard()
                    {
                        {
                            const std::lock_guard lock(self->m_workersMutex);
                            --self->m_activeWorkers;
                        }
                        self->m_workersDone.notify_all();
                    }
                } guard {this};
                try {
                    task();
                } catch (...) {
                }
            }).detach();
        } catch (...) {
            {
                const std::lock_guard lock(m_workersMutex);
                --m_activeWorkers;
            }
            m_workersDone.notify_all();
        }
    }

    // A tool of Win顺's that answers at once; on a thread of its own so the
    // engine's window thread does not wait for it.
    void askHost(std::string name, Json arguments)
    {
        spawnWorker([this, name = std::move(name), arguments = std::move(arguments)]() mutable {
            letWinShunToTheFront();
            const Json answer = tool(name, std::move(arguments), &m_stopping);
            if (answer.has("error"))
                log("warning", name + ": " + answer["error"]["message"].toString());
        });
    }

    gestures::Translation translate(const std::string& text)
    {
        gestures::Translation t;
        Json::Object arguments {{"text", text}};
        // A word or a phrase: the dictionary's lines come with the translation
        // (Win顺 0.97.0; one before it does not know the argument and leaves them out).
        if (gestures::worthLookingUp(winshun::wide(text)))
            arguments["dictionary"] = true;
        const Json answer = tool("translate_text", std::move(arguments), &m_stopping);
        if (answer.has("error")) {
            t.text = winshun::wide(answer["error"]["message"].toString());
            return t;
        }
        const std::string state = answer["state"].toString();
        if (state == "ok") {
            t.state = gestures::Translation::State::Ok;
            t.text = winshun::wide(answer["text"].toString());
            if (answer["dictionary"].isArray()) {
                for (const Json& line : answer["dictionary"].toArray()) {
                    if (!t.dictionary.empty())
                        t.dictionary += L'\n';
                    t.dictionary += winshun::wide(line.toString());
                }
            }
        } else if (state == "service") {
            t.state = gestures::Translation::State::NoService;
            t.text = winshun::wide(answer["message"].toString()); // what to set, from a newer Win顺 (GitHub #444)
        } else if (state == "plugin") {
            t.state = gestures::Translation::State::NoPlugin;
        } else {
            t.text = winshun::wide(answer["message"].toString());
        }
        return t;
    }

    // Win顺's search box, shown or hidden as its shortcut does it: where the
    // user has it, as it looks then (`toggle`, Win顺 0.74.0; one from before
    // shows it and does not hide it). Not by the taskbar button's event, as
    // before 2.4.5: that one opens it over the taskbar, with the taskbar's
    // row of apps (GitHub #605). The gesture's own click may let this
    // process bring a window to the front: Win顺 is given that.
    void showSearch()
    {
        askHost("show_launcher", Json::Object {{"text", ""}, {"toggle", true}});
    }

    void letWinShunToTheFront()
    {
        DWORD pid = 0;
        if (const HWND window = ::FindWindowW(kMessageWindow, nullptr))
            ::GetWindowThreadProcessId(window, &pid);
        if (!pid)
            log("warning", "foreground: WinShun message window not found");
        else if (!gestures::allowForeground(pid))
            log("warning", "foreground: Windows refused the handoff to WinShun, error " + std::to_string(::GetLastError()));
    }

    // 截图, 贴图, 识别文字: the screenshot plugin's, started by Win顺 (which
    // hands it the front). Without that plugin, or with it off, Win顺 opens
    // its card, and why is said.
    void screenshot(const std::string& item)
    {
        spawnWorker([this, item] {
            letWinShunToTheFront();
            const Json answer = tool("screenshot", Json::Object {{"item", item}}, &m_stopping);
            const bool zh = chinese();
            if (answer.has("error")) {
                const std::string message = answer["error"]["message"].toString();
                log("warning", "screenshot " + item + ": " + message);
                notifyUser(message.rfind("Unknown tool", 0) == 0 ? needsNewerWinShun(zh)
                        : zh ? std::string("鼠标手势没能打开截图")
                             : std::string("The gesture could not start the screenshot"));
            } else if (answer["state"].toString() == "missing") {
                notifyUser(zh ? "这个动作要用“截图与录屏”插件，在这里装上" : "This action needs the Screenshot plugin: install it here");
            } else if (answer["state"].toString() == "off") {
                notifyUser(zh ? "“截图与录屏”插件没有打开" : "The Screenshot plugin is off");
            }
        });
    }

    static std::string needsNewerWinShun(bool zh)
    {
        return zh ? "这个手势动作需要 Win顺 0.85.0 或更新版本" : "This gesture action needs WinShun 0.85.0 or later";
    }

    // A program, shortcut, file, folder or web address, opened by Win顺 (with
    // the user's rights, outside this plugin's job). A full path or a web
    // address by Win顺's tools for them; anything else ("shell:Downloads",
    // "notepad.exe", "ms-settings:display") as the Run box opens it, which a
    // Win顺 before 0.85.0 cannot.
    void open(const std::wstring& target)
    {
        spawnWorker([this, t = winshun::utf8(target)] {
            const bool web = gestures::isWebAddress(winshun::wide(t));
            const bool fullPath = (t.size() >= 3 && t[1] == ':' && (t[2] == '\\' || t[2] == '/')) || t.rfind("\\\\", 0) == 0;
            if (!web && !fullPath) {
                runLine(t.find(' ') == std::string::npos ? t : '"' + t + '"', {}, false, false);
                return;
            }
            letWinShunToTheFront();
            const Json answer = web ? tool("open_url", Json::Object {{"url", t}}, &m_stopping)
                                    : tool("open_item", Json::Object {{"path", t}}, &m_stopping);
            if (answer.has("error")) {
                log("warning", "open " + t + ": " + answer["error"]["message"].toString());
                notifyUser((chinese() ? "鼠标手势没能打开 " : "The gesture could not open ") + t);
            }
        });
    }

    // A command line run by Win顺 (run_line); waits for its answer, so on a
    // thread of the caller's. What did not run is said.
    void runLine(const std::string& line, const std::string& words, bool hidden, bool admin)
    {
        Json arguments = Json::Object {{"line", line}};
        if (!words.empty())
            arguments.set("query", words);
        if (hidden)
            arguments.set("hidden", true);
        if (admin)
            arguments.set("admin", true);
        if (!hidden)
            letWinShunToTheFront();
        const Json answer = tool("run_line", std::move(arguments), &m_stopping);
        const bool zh = chinese();
        if (answer.has("error")) {
            const std::string message = answer["error"]["message"].toString();
            log("warning", "run_line: " + message);
            if (message.rfind("Unknown tool", 0) == 0)
                notifyUser(needsNewerWinShun(zh));
            else
                notifyUser((zh ? "鼠标手势没能运行 " : "The gesture could not run ") + line);
        } else if (answer["state"].toString() == "words") {
            notifyUser(zh ? "没有运行：选中的文字里有 & | < > % 这样的符号，命令提示符会把它们当成命令"
                          : "Not run: the selected text has & | < > % and the like, which the command prompt would obey");
        } else if (answer["state"].toString() != "ok") {
            notifyUser((zh ? "鼠标手势没能运行 " : "The gesture could not run ") + line);
        }
    }

    std::unique_ptr<gestures::Engine> m_engine;
    std::unique_ptr<gestures::EditorHost> m_editor; // after the engine: gone before it
    // The engine's window thread tells m_editor of the shortcuts taken: these keep that safe.
    mutable std::mutex m_editorMutex;
    Json m_taken = Json::Array {}; // the rules' shortcuts another program holds ("key:Ctrl+Alt+T")
    bool m_ending = false;
    std::wstring m_pauseFile; // <dataDir>\paused: there while paused (survives a restart)
    std::atomic_bool m_stopping {false};
    std::mutex m_workersMutex;
    std::condition_variable m_workersDone;
    int m_activeWorkers = 0;
};

} // namespace

int main()
{
    // The settings window's start (EditorStub.cpp), none of the plugin's: before anything is set up here.
    if (gestures::editorRequested())
        return gestures::runEditor();
    ::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Gestures plugin;
    return plugin.serve();
}
