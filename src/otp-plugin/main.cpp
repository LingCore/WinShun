// WinShunOtp.exe: the winshun.otp plugin in the plugin library (package/,
// "两步验证码", GitHub #812; not in the setup). A resident C++ plugin on the
// single-header SDK (src/plugins-sdk/winshun.h): `otp git` lists the matching
// accounts with the code of the moment, Enter copies it without a trace in the
// clipboard histories. A link or key on the clipboard, or typed, is offered to
// be added; the window (drawn by Win顺) manages, imports and exports.
// Codes never mix into ordinary results and never go to AI or ws.exe: a
// shared screen or a log would show them.

#include "winshun.h"

#include "Import.h"
#include "Store.h"

#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <thread>

using otp::Account;
using winshun::Action;
using winshun::Effects;
using winshun::Item;
using winshun::Items;
using winshun::Json;
using winshun::Query;
namespace effect = winshun::effect;

namespace {

constexpr const char* kIcon = "ph:password";
constexpr const char* kUnnamed = "?";
constexpr int kSoon = 6; // seconds: so little is left that the next code is shown as well
constexpr std::size_t kClipMost = 256 * 1024; // UTF-16 units of the clipboard read
constexpr std::size_t kFileMost = 32 * 1024 * 1024;
constexpr std::size_t kSearchFrom = 8; // accounts from which the window's list has a search box

std::int64_t now()
{
    return static_cast<std::int64_t>(std::time(nullptr));
}

std::string lowered(const std::string& text)
{
    std::wstring out = winshun::wide(text);
    if (!out.empty())
        ::CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
    return winshun::utf8(out);
}

std::string called(const Account& a, bool zh)
{
    if (a.name.empty())
        return a.issuer;
    return a.issuer + (zh ? "（" : " (") + a.name + (zh ? "）" : ")");
}

bool matches(const Account& a, const std::string& filter) // every word of `filter` in its names
{
    const std::string names = lowered(a.issuer + ' ' + a.name);
    std::size_t at = 0;
    while ((at = filter.find_first_not_of(' ', at)) != std::string::npos) {
        const std::size_t end = std::min(filter.size(), filter.find(' ', at));
        if (names.find(filter.substr(at, end - at)) == std::string::npos)
            return false;
        at = end;
    }
    return true;
}

bool holdsLink(const std::string& text)
{
    const std::string start = lowered(text.substr(0, 4096));
    return start.find("otpauth") != std::string::npos || start.starts_with("steam://");
}

// Windows' open or save dialog, on a thread of its own. S_OK: `file` chosen;
// S_FALSE: canceled; else what went wrong.
HRESULT chooseFile(bool save, const std::wstring& title, const std::wstring& kind, const std::wstring& name, std::filesystem::path& file)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileDialog> dialog;
    HRESULT hr = ::CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
    if (FAILED(hr))
        return hr;
    const COMDLG_FILTERSPEC types[] = {{kind.c_str(), save ? L"*.txt" : L"*.json;*.csv;*.txt;*.2fas"}, {L"*.*", L"*.*"}};
    dialog->SetFileTypes(save ? 1 : 2, types);
    dialog->SetTitle(title.c_str());
    if (save) {
        dialog->SetFileName(name.c_str());
        dialog->SetDefaultExtension(L"txt");
    }
    FILEOPENDIALOGOPTIONS options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_DONTADDTORECENT);
    hr = dialog->Show(nullptr);
    if (FAILED(hr))
        return hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) ? S_FALSE : hr;
    ComPtr<IShellItem> item;
    PWSTR path = nullptr;
    if (FAILED(hr = dialog->GetResult(&item)) || FAILED(hr = item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        return hr;
    file = path;
    ::CoTaskMemFree(path);
    return S_OK;
}

class OtpPlugin : public winshun::Plugin {
protected:
    std::string name() const override { return "winshun.otp"; }

    void initialized() override
    {
        const std::lock_guard lock(m_mutex);
        m_store.emplace(dataPath() / L"accounts.dat");
        m_store->load();
    }

    Items query(const Query& q) override
    {
        if (q.source == "command") {
            Item row("private", zh("验证码只在搜索框里显示，不给 AI 和命令行", "Codes show in the search box only, not to AI or the command line"));
            return {row.invalid().withIcon("ph:lock-key")};
        }
        const std::lock_guard lock(m_mutex);
        return rows(q.text);
    }

    Json queryResult(const Query& q) override { return Json::Object {{"items", winshun::itemsJson(query(q))}, {"rerun", 1}}; }

    Effects action(const winshun::ActionRequest& a) override
    {
        const std::string id = a.item["id"].toString();
        if (id == "import") {
            openWindow();
            importFile();
            return {effect::hide()};
        }
        if (id == "write") {
            openWindow(Panel::Add);
            return {effect::hide()};
        }
        if (id == "manage" || a.action == "manage") {
            openWindow();
            return {effect::hide()};
        }
        const std::lock_guard lock(m_mutex);
        if (id.starts_with("add-"))
            return addOffered(id, a.text);
        std::vector<Account> accounts = m_store->accounts();
        const auto found = std::ranges::find(accounts, a.item["data"]["account"].toString(), &Account::id);
        if (found == accounts.end())
            return {effect::notify(zh("这个账号已经删掉了", "That account has been deleted")), effect::keep()};
        const std::string code = otp::codeAt(*found, now());
        const std::string left = std::to_string(otp::secondsLeft(*found, now()));
        const std::string who = found->issuer;
        found->used = now();
        m_store->save(std::move(accounts)); // only the order hangs on it
        return {effect::copySecret(code), effect::notify(zh("已复制 " + who + " 的验证码，" + left + " 秒内有效", "Copied the code for " + who + ", good for " + left + " s")),
            effect::hide()};
    }

    void showSettings() override { openWindow(); }

    void uiEvent(const Json& event) override
    {
        const std::string type = event["type"].toString();
        const std::string id = event["id"].toString();
        const Json& values = event["values"];
        if (type == "close") {
            const std::lock_guard lock(m_mutex);
            m_panel = Panel::None;
            m_note = Json();
            return;
        }
        if (type == "change") {
            if (id == m_wrong)
                wrong({}, {}); // being put right
            if (id == "key")
                fillFromLink(values);
            return;
        }
        if (type == "itemAction" || type == "activate") {
            const std::string account = event["item"]["id"].toString();
            setPanel(event["action"].toString() == "delete" ? Panel::Delete : Panel::Rename, account);
            return;
        }
        if (type != "click" && type != "submit")
            return;
        if (id == "add")
            setPanel(Panel::Add);
        else if (id == "import")
            importFile();
        else if (id == "export")
            exportFile();
        else if (id == "cancel")
            setPanel(Panel::None);
        else if (id == "noted")
            say(Json());
        else if (id == "delete")
            deleteChosen();
        else // the panel's 保存, or Enter in one of its boxes
            savePanel(values);
    }

private:
    enum class Panel { None, Add, Rename, Delete };

    std::string zh(const std::string& chineseText, const std::string& english) const { return chinese() ? chineseText : english; }

    // ---- the rows (m_mutex held) ----------------------------------------------

    bool kept(const Account& a) const
    {
        return std::ranges::any_of(m_store->accounts(), [&](const Account& other) { return other.secret == a.secret; });
    }

    std::vector<Account> notKept(const otp::Import& from) const
    {
        std::vector<Account> out;
        std::ranges::copy_if(from.accounts, std::back_inserter(out), [this](const Account& a) { return !kept(a); });
        return out;
    }

    // What the clipboard holds of use here; read again only when it changed.
    void readClipboard()
    {
        const DWORD sequence = ::GetClipboardSequenceNumber();
        if (sequence == m_clipSequence || !::OpenClipboard(nullptr)) // busy: at the next query
            return;
        std::wstring text;
        if (const HANDLE handle = ::IsClipboardFormatAvailable(CF_UNICODETEXT) ? ::GetClipboardData(CF_UNICODETEXT) : nullptr) {
            if (const auto* units = static_cast<const wchar_t*>(::GlobalLock(handle))) {
                text.assign(units, ::wcsnlen(units, std::min(kClipMost, ::GlobalSize(handle) / sizeof(wchar_t))));
                ::GlobalUnlock(handle);
            }
        }
        ::CloseClipboard();
        m_clipSequence = sequence;
        m_clip = {};
        m_clipKey.clear();
        const std::string words = otp::trimmed(winshun::utf8(text));
        if (holdsLink(words))
            m_clip = otp::readAccounts(words);
        else if (otp::looksLikeSecret(words) && !kept(Account {.secret = *otp::base32Decode(words)}))
            m_clipKey = words;
    }

    Item accountRow(const Account& a) const
    {
        const std::int64_t at = now();
        const int left = otp::secondsLeft(a, at);
        const std::string code = otp::codeAt(a, at);
        std::string when = zh("还有 " + std::to_string(left) + " 秒", std::to_string(left) + " s left");
        if (left <= kSoon) {
            const std::string next = otp::spaced(otp::codeAt(a, at + left));
            when += zh("，下一个是 " + next, ", then " + next);
        }
        Item row("account-" + a.id, otp::spaced(code) + " · " + a.issuer, a.name.empty() ? when : when + " · " + a.name);
        return row.withIcon(kIcon).withCopy(code).withSecret().withData(Json::Object {{"account", a.id}});
    }

    // `id`: add-clip or add-typed, for addOffered.
    void offer(Items& items, const std::string& id, const otp::Import& from, bool clip) const
    {
        const std::vector<Account> fresh = notKept(from);
        const std::string where = clip ? zh("剪贴板里的验证码链接", "The link on the clipboard") : zh("输入的验证码链接", "The link typed");
        Item row(id, "", where);
        row.withIcon("ph:plus").withActions({{"add", zh("添加", "Add"), "Enter"}});
        if (fresh.size() == 1) {
            row.title = zh("添加：", "Add ") + called(fresh.front(), chinese());
        } else if (!fresh.empty()) {
            row.title = zh("导入 " + std::to_string(fresh.size()) + " 个账号", "Import " + std::to_string(fresh.size()) + " accounts");
            std::string names;
            for (std::size_t i = 0; i < std::min<std::size_t>(fresh.size(), 4); ++i)
                names += (i ? zh("、", ", ") : "") + fresh[i].issuer;
            row.subtitle = names + (fresh.size() > 4 ? zh(" 等", " …") : "") + part(from);
        } else if (from.accounts.empty() && from.counters > 0) {
            row.title = zh("这种验证码还不支持", "This kind of code is not supported");
            row.subtitle = zh("它按用过的次数变，不按时间变（HOTP）", "It changes with every use, not with the time (HOTP)");
            row.invalid().withIcon("ph:warning");
        } else if (clip) { // there already, or nothing: not worth a row nobody asked for
            return;
        } else {
            row.title = from.accounts.empty() ? zh("这条链接里没有能用的密钥", "No usable key in this link")
                                              : zh("已经有了：", "Already here: ") + called(from.accounts.front(), chinese());
            row.invalid().withIcon(from.accounts.empty() ? "ph:warning" : kIcon);
        }
        items.push_back(std::move(row));
    }

    std::string part(const otp::Import& from) const
    {
        if (from.parts < 2)
            return {};
        const std::string at = std::to_string(from.part + 1);
        const std::string all = std::to_string(from.parts);
        return zh(" · 第 " + at + " 张二维码，共 " + all + " 张", " · code " + at + " of " + all);
    }

    Item keyRow(const std::string& id, const std::string& name, bool clip) const
    {
        Item row(id, zh("添加：", "Add ") + name, clip ? zh("用剪贴板里的密钥", "With the key on the clipboard") : zh("用输入的密钥", "With the key typed"));
        return row.withIcon("ph:plus").withActions({{"add", zh("添加", "Add"), "Enter"}});
    }

    Items rows(const std::string& text)
    {
        if (m_store->state() == otp::Store::State::Unreadable)
            m_store->load();
        readClipboard();
        Items items;
        const std::string typed = otp::trimmed(text);
        if (holdsLink(typed)) {
            offer(items, "add-typed", otp::readAccounts(typed), false);
            return items;
        }
        if (const std::optional<otp::TypedKey> key = otp::typedKey(typed)) {
            if (key->name.empty())
                items.push_back(Item("name", zh("再写上是哪个网站的", "Say which site it is for"), zh("写在密钥前面，例如 GitHub 密钥", "Before the key, such as GitHub KEY")).withIcon("ph:key").invalid());
            else
                items.push_back(keyRow("add-typed", key->name, false));
            return items;
        }
        const std::string filter = lowered(typed);
        if (filter.empty()) {
            offer(items, "add-clip", m_clip, true);
            if (!m_clipKey.empty())
                items.push_back(Item("name", zh("剪贴板里有一个密钥", "There is a key on the clipboard"), zh("接着输入网站或应用的名字，就能添加", "Type the name of its site or app to add it")).withIcon("ph:key").invalid());
        }
        problem(items);

        std::vector<const Account*> found;
        for (const Account& a : m_store->accounts()) {
            if (matches(a, filter))
                found.push_back(&a);
        }
        std::ranges::stable_sort(found, [](const Account* a, const Account* b) {
            return a->used != b->used ? a->used > b->used : lowered(a->issuer) < lowered(b->issuer);
        });
        for (const Account* a : found)
            items.push_back(accountRow(*a));
        if (!filter.empty() && !m_clipKey.empty())
            items.push_back(keyRow("add-clip", typed, true));

        if (m_store->accounts().empty()) {
            waysToAdd(items);
        } else if (filter.empty() || found.empty()) {
            const std::string count = std::to_string(m_store->accounts().size());
            Item manage("manage", zh("管理账号、导入和导出", "Manage, import and export"),
                found.empty() ? zh("没有名字里带这几个字的账号", "No account with these words in its name")
                              : zh(count + " 个账号，密钥加密存在这台电脑上", count + " accounts, their keys encrypted on this PC"));
            items.push_back(manage.withIcon("ph:gear").withActions({{"manage", zh("打开", "Open"), "Enter"}}));
        }
        return items;
    }

    void problem(Items& items) const
    {
        if (m_store->state() == otp::Store::State::Locked)
            items.push_back(Item("locked", zh("以前存的密钥解不开了", "The keys kept before cannot be read"), zh("它们只能由当时的 Windows 用户解开。从导出的文件或手机重新导入，原来的文件会留着", "Only the Windows user of that time can. Import them again from an exported file or the phone; the old file is kept")).withIcon("ph:warning").invalid());
        else if (m_store->state() == otp::Store::State::Unreadable)
            items.push_back(Item("unreadable", zh("存密钥的文件打不开", "The file with the keys does not open"), zh("可能被别的程序占用，过一会儿再试：", "Another program may be using it, try again in a moment: ") + winshun::utf8((dataPath() / L"accounts.dat").wstring())).withIcon("ph:warning").invalid());
    }

    void waysToAdd(Items& items) const
    {
        Item code("scan", zh("网页上是二维码：截图识别", "A QR code on the page: capture it"), zh("框选二维码，点它上面的标记，复制认出的文字，再回到这里添加", "Frame the code, click its mark, copy what it says, then come back here"));
        code.withIcon("ph:qr-code").withActions({{"scan", zh("开始截图", "Capture"), "Enter"}});
        if (capabilities()["commandLinks"].toBool())
            code.withUrl("winshun:plugin/winshun.capture/capture/start");
        else
            code.invalid();
        items.push_back(code);
        items.push_back(Item("write", zh("网页上是一串密钥：填进来", "A key on the page: type it in"), zh("网站通常把它叫作“手动输入”或“无法扫码？”", "Sites call it “enter manually” or “can’t scan?”")).withIcon("ph:pencil-simple").withActions({{"write", zh("打开", "Open"), "Enter"}}));
        items.push_back(Item("import", zh("从其他程序导入", "Import from another program"), zh("Bitwarden、2FAS、Aegis、Ente、KeePassXC 等导出的文件", "Files exported by Bitwarden, 2FAS, Aegis, Ente, KeePassXC and others")).withIcon("ph:download-simple").withActions({{"import", zh("选择文件", "Choose a file"), "Enter"}}));
    }

    // Enter on an “add” row; `text`: the box as it was then. (m_mutex held)
    Effects addOffered(const std::string& id, const std::string& text)
    {
        const std::string typed = otp::trimmed(text);
        const bool clip = id == "add-clip";
        otp::Import from;
        if (clip && m_clipKey.empty()) {
            from = m_clip;
        } else if (!clip && holdsLink(typed)) {
            from = otp::readAccounts(typed);
        } else {
            const otp::TypedKey key = clip ? otp::TypedKey {typed, m_clipKey} : otp::typedKey(typed).value_or(otp::TypedKey {});
            if (const std::optional<std::string> secret = otp::base32Decode(key.key))
                from.accounts.push_back(Account {.issuer = key.name, .secret = *secret});
        }
        const std::vector<Account> fresh = notKept(from);
        if (fresh.empty())
            return {effect::notify(zh("没有可添加的账号", "Nothing to add")), effect::keep()};
        if (!add(fresh))
            return {effect::notify(notWritten()), effect::keep()};
        m_clipKey.clear();
        std::string said = fresh.size() == 1 ? zh("已添加 ", "Added ") + fresh.front().issuer // the footer has room for one line
                                             : zh("已导入 " + std::to_string(fresh.size()) + " 个账号", "Imported " + std::to_string(fresh.size()) + " accounts");
        if (from.parts > 1)
            said += part(from);
        else if (clip)
            said += zh("。密钥还在剪贴板历史里，可以删掉", ". Its key is still in the clipboard history");
        return {effect::notify(said), effect::setQuery("otp "), effect::keep()};
    }

    bool add(const std::vector<Account>& fresh)
    {
        std::vector<Account> accounts = m_store->accounts();
        for (Account a : fresh) {
            a.id = otp::newId();
            if (a.issuer.empty())
                a.issuer = kUnnamed;
            a.used = fresh.size() == 1 ? now() : a.used; // on top of the list: the site asks for its code next
            accounts.push_back(std::move(a));
        }
        return m_store->save(std::move(accounts));
    }

    std::string notWritten() const
    {
        return zh("没存下来：写不进 ", "Not kept: cannot write to ") + winshun::utf8(dataPath().wstring());
    }

    // ---- the window ------------------------------------------------------------

    void openWindow(Panel panel = Panel::None)
    {
        if (!hasHostUi()) {
            notifyUser(zh("管理账号要用新一点的 Win顺", "Managing accounts needs a newer WinShun"));
            return;
        }
        Json spec;
        {
            const std::lock_guard lock(m_mutex);
            readClipboard();
            m_panel = panel;
            m_chosen.clear();
            m_wrong.clear();
            m_note = Json();
            spec = window();
        }
        openUi(spec);
    }

    void refreshWindow()
    {
        Json spec;
        {
            const std::lock_guard lock(m_mutex);
            spec = window();
        }
        updateUi(spec);
    }

    void setPanel(Panel panel, const std::string& account = {})
    {
        {
            const std::lock_guard lock(m_mutex);
            if (panel == Panel::Add)
                readClipboard();
            m_panel = panel;
            m_chosen = account;
            m_wrong.clear();
        }
        refreshWindow();
    }

    void say(Json note) // the banner above the list; null: none
    {
        {
            const std::lock_guard lock(m_mutex);
            m_note = std::move(note);
        }
        refreshWindow();
    }

    Json banner(const std::string& tone, const std::string& title, const std::string& text) const
    {
        return Json::Object {{"type", "banner"}, {"id", "note"}, {"tone", tone}, {"title", title}, {"text", text},
            {"action", Json::Object {{"type", "button"}, {"id", "noted"}, {"text", zh("知道了", "OK")}}}};
    }

    static Json button(const std::string& id, const std::string& text, const std::string& icon = {}, const std::string& variant = "default")
    {
        return Json::Object {{"type", "button"}, {"id", id}, {"text", text}, {"icon", icon}, {"variant", variant}};
    }

    static Json input(const std::string& id, const std::string& label, const std::string& hint)
    {
        return Json::Object {{"type", "input"}, {"id", id}, {"label", label}, {"placeholder", hint}, {"live", id == "key"}, {"clearable", true}};
    }

    Json buttons(const std::string& id, const std::string& text, const std::string& variant) const
    {
        return Json::Object {{"type", "row"},
            {"children", Json::Array {Json(Json::Object {{"type", "spacer"}, {"fill", true}}), button("cancel", zh("取消", "Cancel")), button(id, text, {}, variant)}}};
    }

    // The whole window as it stands, for openUi and updateUi. (m_mutex held)
    Json window() const
    {
        const std::vector<Account>& accounts = m_store->accounts();
        const auto chosen = std::ranges::find(accounts, m_chosen, &Account::id);
        Json::Array body;
        Json::Object values;
        std::string focus;
        if (m_note.isObject())
            body.push_back(m_note);
        else if (Items trouble; problem(trouble), !trouble.empty())
            body.push_back(Json::Object {{"type", "banner"}, {"tone", "error"}, {"title", trouble.front().title}, {"text", trouble.front().subtitle}});

        if (m_panel == Panel::Add || (m_panel == Panel::Rename && chosen != accounts.end())) {
            const bool adding = m_panel == Panel::Add;
            Json::Array boxes;
            if (adding)
                boxes.push_back(input("key", zh("密钥或链接", "Key or link"), zh("网站上“手动输入”给的那串字母和数字，或 otpauth:// 开头的链接", "The key the site shows, or its link")));
            boxes.push_back(input("issuer", zh("网站或应用", "Site or app"), zh("例如 GitHub", "Such as GitHub")));
            boxes.push_back(input("name", zh("账号", "Account"), zh("可以不填。同一个网站有几个账号时用来区分", "Optional, to tell accounts of one site apart")));
            boxes.push_back(buttons("save", adding ? zh("添加", "Add") : zh("保存", "Save"), "primary"));
            body.push_back(Json::Object {{"type", "card"}, {"title", adding ? zh("添加账号", "Add an account") : zh("改名", "Rename")}, {"children", Json(std::move(boxes))}});
            const std::vector<Account> clip = notKept(m_clip);
            const Account from = !adding ? *chosen : clip.size() == 1 ? clip.front() : Account {};
            values = {{"key", !adding ? "" : clip.size() == 1 ? otp::toUri(from) : m_clipKey}, {"issuer", from.issuer}, {"name", from.name}};
            focus = !adding || !m_clipKey.empty() || clip.size() == 1 ? "issuer" : "key";
        } else if (m_panel == Panel::Delete && chosen != accounts.end()) {
            body.push_back(Json::Object {{"type", "card"}, {"title", zh("删除 ", "Delete ") + called(*chosen, chinese()) + zh("？", "?")},
                {"children", Json::Array {Json(Json::Object {{"type", "text"}, {"tone", "muted"}, {"text", zh("删掉以后这里不再有它的验证码，也找不回来。先在网站上关掉两步验证，或者确认手机上还有一份，不然可能登录不进去。", "Its codes are gone from here for good. First turn two-step sign-in off on the site, or make sure the phone still has it, or you may not get in.")}}),
                    buttons("delete", zh("删除", "Delete"), "danger")}}});
        }

        Json::Array list;
        std::vector<const Account*> order;
        for (const Account& a : accounts)
            order.push_back(&a);
        std::ranges::stable_sort(order, {}, [](const Account* a) { return lowered(a->issuer); });
        for (const Account* a : order) {
            list.push_back(Json::Object {{"id", a->id}, {"title", a->issuer}, {"subtitle", a->name},
                {"actions", Json::Array {Json(Json::Object {{"id", "rename"}, {"icon", "ph:pencil-simple"}, {"tooltip", zh("改名", "Rename")}}),
                    Json(Json::Object {{"id", "delete"}, {"icon", "ph:trash"}, {"tooltip", zh("删除", "Delete")}})}}});
        }
        if (m_panel == Panel::Add || m_panel == Panel::Rename) {
            // Its boxes alone, at the top: below them the list had room for one row.
            body.push_back(Json::Object {{"type", "spacer"}, {"fill", true}});
        } else if (accounts.empty()) {
            body.push_back(Json::Object {{"type", "empty"}, {"icon", kIcon}, {"title", zh("还没有账号", "No accounts yet")},
                {"text", zh("点“添加”填写网站给的密钥，或者导入手机验证器、密码管理器导出的文件", "Add the key a site gives, or import the file an authenticator or password manager exported")}});
        } else {
            body.push_back(Json::Object {{"type", "list"}, {"id", "accounts"}, {"fill", true}, {"items", Json(std::move(list))}, {"selected", m_chosen},
                {"searchable", accounts.size() >= kSearchFrom}, {"searchPlaceholder", zh("搜索账号", "Search the accounts")}});
        }

        Json out = Json::Object {{"id", "main"}, {"title", zh("两步验证码", "Two-step codes")}, {"icon", kIcon}, {"width", 560}, {"height", 540}, {"minWidth", 460},
            {"minHeight", 520}, {"scrollable", false}, {"body", Json(std::move(body))}, {"values", Json(std::move(values))}, {"focus", focus}};
        Json exporting = button("export", zh("导出…", "Export…"), "ph:export");
        exporting.set("disabled", accounts.empty());
        out.set("toolbar", Json::Array {button("add", zh("添加", "Add"), "ph:plus"), button("import", zh("从文件导入…", "Import a file…"), "ph:download-simple"), exporting});
        const std::string count = std::to_string(accounts.size());
        out.set("footer", Json::Object {{"text", accounts.empty() ? zh("密钥会加密存在这台电脑上", "Keys are kept encrypted on this PC")
                                                                  : zh(count + " 个账号 · 换电脑或重装系统前先导出", count + " accounts · Export them before a new PC or a reinstall")}});
        return out;
    }

    // A link put into the key's box says whose it is.
    void fillFromLink(const Json& values)
    {
        const std::string text = values["key"].toString();
        if (!holdsLink(text))
            return;
        const otp::Import from = otp::readAccounts(text);
        if (from.accounts.size() != 1)
            return;
        const Account& a = from.accounts.front();
        Json::Object patch;
        if (values["issuer"].toString().empty() && !a.issuer.empty())
            patch["issuer"] = a.issuer;
        if (values["name"].toString().empty() && !a.name.empty())
            patch["name"] = a.name;
        if (!patch.empty())
            updateUi(Json::Object {{"id", "main"}, {"values", Json(std::move(patch))}});
    }

    void wrong(const std::string& box, const std::string& why) // said under that box, and no other; none: all is well
    {
        Json::Object patch;
        for (const std::string& id : {box, m_wrong}) {
            if (!id.empty())
                patch[id] = Json::Object {{"error", id == box}, {"errorText", id == box ? why : std::string()}};
        }
        m_wrong = box;
        updateUi(Json::Object {{"id", "main"}, {"patch", Json(std::move(patch))}, {"focus", box}});
    }

    void savePanel(const Json& values)
    {
        const std::string issuer = otp::trimmed(values["issuer"].toString());
        const std::string who = otp::trimmed(values["name"].toString());
        const std::string key = otp::trimmed(values["key"].toString());
        std::unique_lock lock(m_mutex);
        if (m_panel == Panel::Rename) {
            if (issuer.empty()) {
                lock.unlock();
                wrong("issuer", zh("写上是哪个网站或应用的", "Say which site or app it is for"));
                return;
            }
            std::vector<Account> accounts = m_store->accounts();
            if (const auto found = std::ranges::find(accounts, m_chosen, &Account::id); found != accounts.end()) {
                found->issuer = issuer;
                found->name = who;
            }
            finish(m_store->save(std::move(accounts)), Json(), lock);
            return;
        }
        if (m_panel != Panel::Add)
            return;
        otp::Import from;
        if (holdsLink(key)) {
            from = otp::readAccounts(key);
        } else if (const std::optional<std::string> secret = otp::base32Decode(key)) {
            from.accounts.push_back(Account {.secret = *secret});
        }
        if (from.accounts.empty()) {
            lock.unlock();
            wrong("key", key.empty()          ? zh("把网站给的密钥或链接粘贴到这里", "Paste the key or link the site gives here")
                    : from.counters > 0       ? zh("这个验证码按用过的次数变，不按时间变（HOTP），还不支持", "This code changes with every use, not with the time (HOTP): not supported")
                                              : zh("这不是两步验证的密钥：它只有字母 A–Z 和数字 2–7", "Not a key: those have only the letters A–Z and digits 2–7"));
            return;
        }
        if (from.accounts.size() == 1) {
            Account& a = from.accounts.front();
            a.issuer = issuer.empty() ? a.issuer : issuer;
            a.name = who.empty() ? a.name : who;
            if (a.issuer.empty()) {
                lock.unlock();
                wrong("issuer", zh("写上是哪个网站或应用的", "Say which site or app it is for"));
                return;
            }
        }
        const std::vector<Account> fresh = notKept(from);
        if (fresh.empty()) {
            const std::string kept = from.accounts.front().issuer;
            lock.unlock();
            wrong("key", zh("这个密钥已经添加过了", "This key is here already"));
            return;
        }
        const bool ok = add(fresh);
        m_clipKey.clear();
        finish(ok, Json(), lock);
    }

    void deleteChosen()
    {
        std::unique_lock lock(m_mutex);
        if (m_panel != Panel::Delete)
            return;
        std::vector<Account> accounts = m_store->accounts();
        std::erase_if(accounts, [this](const Account& a) { return a.id == m_chosen; });
        finish(m_store->save(std::move(accounts)), Json(), lock);
    }

    void finish(bool ok, Json note, std::unique_lock<std::mutex>& lock)
    {
        m_panel = Panel::None;
        m_chosen.clear();
        m_note = ok ? std::move(note) : banner("error", zh("没存下来", "Not kept"), notWritten());
        lock.unlock();
        refreshWindow();
    }

    // ---- files -----------------------------------------------------------------

    // Windows' dialogs run a message loop until the user is done: not on the
    // thread that answers Win顺. One at a time.
    void withDialog(std::function<void()> body)
    {
        if (m_dialogOpen.exchange(true))
            return;
        std::thread([this, body = std::move(body)] {
            const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            body();
            if (SUCCEEDED(com))
                ::CoUninitialize();
            m_dialogOpen = false;
        }).detach();
    }

    bool chosen(HRESULT hr) // a file, or the reason there is no dialog said
    {
        if (FAILED(hr)) {
            char code[16];
            std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(hr));
            log("warning", std::string("file dialog: ") + code);
            say(banner("error", zh("Windows 的文件窗口打不开", "Windows’ file dialog does not open"),
                zh("重新打开这个窗口再试一次；还是不行就重启电脑。错误码 ", "Open this window again and retry; if it still fails, restart the PC. Error ") + code));
        }
        return hr == S_OK;
    }

    void importFile()
    {
        withDialog([this] {
            std::filesystem::path file;
            if (!chosen(chooseFile(false, winshun::wide(zh("导入验证码", "Import two-step codes")), winshun::wide(zh("导出的文件", "Exported files")), {}, file)))
                return;
            std::ifstream in(file, std::ios::binary);
            std::string text;
            if (std::error_code error; in && std::filesystem::file_size(file, error) <= kFileMost && !error)
                text.assign(std::istreambuf_iterator<char>(in), {});
            if (text.empty()) {
                say(banner("error", zh("读不了这个文件", "This file cannot be read"), winshun::utf8(file.wstring())));
                return;
            }
            say(imported(otp::readAccounts(text)));
        });
    }

    Json imported(const otp::Import& from)
    {
        if (from.encrypted)
            return banner("error", zh("这个文件设了密码，里面的内容读不出来", "This file is under a password and cannot be read"),
                zh("在原来的程序里重新导出一次，选不加密的格式（不设密码），导入后把那个文件删掉。", "Export it again from that program without a password, and delete the file once it is imported."));
        if (from.accounts.empty() && from.counters == 0 && from.broken == 0)
            return banner("error", zh("这个文件里没有找到验证码", "No two-step codes in this file"),
                zh("能读 Bitwarden、2FAS、Aegis、Proton、Ente、andOTP、Stratum、FreeOTP+ 和 KeePassXC 导出的文件，以及每行一条 otpauth:// 链接的文本。", "Files from Bitwarden, 2FAS, Aegis, Proton, Ente, andOTP, Stratum, FreeOTP+ and KeePassXC are read, and texts with an otpauth:// link a line."));
        const std::lock_guard lock(m_mutex);
        const std::vector<Account> fresh = notKept(from);
        if (!fresh.empty() && !add(fresh))
            return banner("error", zh("没存下来", "Not kept"), notWritten());
        std::string left;
        const auto also = [&](std::size_t count, const char* chineseText, const char* english) {
            if (count > 0)
                left += (left.empty() ? "" : zh("，", ", ")) + std::to_string(count) + zh(chineseText, english);
        };
        also(from.accounts.size() - fresh.size(), " 个已经有了", " here already");
        also(static_cast<std::size_t>(from.counters), " 个按次数变（HOTP），还不支持", " not supported (they change with every use, HOTP)");
        also(static_cast<std::size_t>(from.broken), " 个的密钥读不出来", " without a readable key");
        const std::string count = std::to_string(fresh.size());
        const std::string file = zh("那个文件没有加密，用不着了就删掉。", "That file is not encrypted: delete it when it is no longer needed.");
        return banner(fresh.empty() || from.counters + from.broken > 0 ? "warn" : "ok", zh("导入了 " + count + " 个账号", "Imported " + count + " accounts"),
            left.empty() ? file : (chinese() ? "另有 " + left + "。" : "Also " + left + ". ") + file);
    }

    void exportFile()
    {
        withDialog([this] {
            const std::time_t at = std::time(nullptr);
            std::tm day {};
            ::localtime_s(&day, &at);
            wchar_t date[16];
            std::wcsftime(date, std::size(date), L"-%Y-%m-%d", &day);
            std::filesystem::path file;
            if (!chosen(chooseFile(true, winshun::wide(zh("导出验证码（文件不加密）", "Export two-step codes (not encrypted)")),
                    winshun::wide(zh("文本文件", "Text file")), winshun::wide(zh("两步验证码", "Two-step codes")) + date, file)))
                return;
            std::string text;
            {
                const std::lock_guard lock(m_mutex);
                for (const Account& a : m_store->accounts())
                    text += otp::toUri(a) + "\r\n";
            }
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out << text;
            out.close();
            const std::string where = winshun::utf8(file.wstring());
            say(out ? banner("warn", zh("已导出，这个文件没有加密", "Exported, and not encrypted"),
                          zh("拿到它的人都能算出你的验证码。在新电脑上导入以后就删掉，不要放网盘或发给别人。\n", "Whoever has it can make your codes. Delete it once it is imported on the new PC; keep it off cloud drives and out of messages.\n") + where)
                    : banner("error", zh("没导出来，写不进这个位置", "Not exported: cannot write there"), where));
        });
    }

    std::mutex m_mutex; // all below; never held while Win顺 is asked (tool() waits for the serve thread, which may want it)
    std::optional<otp::Store> m_store;
    DWORD m_clipSequence = 0;
    otp::Import m_clip; // of the links on the clipboard
    std::string m_clipKey; // or the bare key there, not kept yet
    Panel m_panel = Panel::None;
    std::string m_chosen; // the account 改名 and 删除 are about
    std::string m_wrong; // the box with something said under it; the serve thread's alone
    Json m_note; // the window's banner
    std::atomic_bool m_dialogOpen = false;
};

} // namespace

int main()
{
    ::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // Never destroyed: a file dialog's thread may still be using it when Win顺 ends the plugin.
    return (new OtpPlugin)->serve();
}
