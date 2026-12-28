#include "winshun.h"
#include "Http.h"
#include "QuoteFiles.h"

#include <algorithm>
#include <fstream>
#include <future>
#include <thread>

namespace {
using namespace winshun;
using yiyan::Obj;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

std::string datePart(const SYSTEMTIME& now, const std::string& lang, bool weekday)
{
    const bool zh = lang.starts_with("zh");
    const wchar_t* locale = zh ? L"zh-CN" : lang == "ru" ? L"ru-RU" : L"en-US";
    wchar_t buf[80]{};
    // Leave room for the clock next to the scope buttons, even at 640 DIP.
    const wchar_t* pattern = weekday ? (zh ? L"dddd" : L"ddd")
                                     : zh ? L"M月d日" : lang == "ru" ? L"dd.MM" : L"MMM d";
    GetDateFormatEx(locale, 0, &now, pattern,
        buf, static_cast<int>(std::size(buf)), nullptr);
    return utf8(buf);
}

std::string render(const std::string& format, const SYSTEMTIME& now, const std::string& lang, const std::string& quote)
{
    std::string text;
    for (size_t i = 0; i < format.size();) {
        if (text.size() > 2048) // the host displays at most 512 UTF-16 units
            return {};
        const auto end = format[i] == '{' ? format.find('}', i) : std::string::npos;
        if (end == std::string::npos) {
            text += format[i++];
            continue;
        }
        const auto key = format.substr(i, end - i + 1);
        i = end + 1;
        if (key == "{date}" || key == "{日期}")
            text += datePart(now, lang, false);
        else if (key == "{weekday}" || key == "{星期}")
            text += datePart(now, lang, true);
        else if (key == "{time}" || key == "{时间}" || key == "{時間}") {
            char time[16];
            std::snprintf(time, sizeof time, "%02d:%02d", now.wHour, now.wMinute);
            text += time;
        } else if (key == "{quote}" || key == "{一言}")
            text += quote;
        else
            text += key;
    }
    return text.size() > 2048 ? std::string{} : trim(text);
}

struct Answer {
    std::string line;
    std::string error;
};

Answer fetch(const std::string& categories, bool zh, const std::atomic_bool* cancel)
{
    std::string url = "https://v1.hitokoto.cn/?max_length=22";
    for (char c : categories)
        url.append("&c=").push_back(c);
    std::string body;
    const auto response = tr::get(url, 4000, cancel, [&](std::string_view bytes) {
        if (body.size() + bytes.size() > 16384)
            return false;
        body += bytes;
        return true;
    });
    if (response.error)
        return {{}, tr::networkError(response, zh)};
    if (response.status != 200)
        return {{}, "HTTP " + std::to_string(response.status)};
    if (const auto data = Json::parse(body)) {
        const auto line = trim((*data)["hitokoto"].toString());
        const auto type = (*data)["type"].toString();
        if (type.size() == 1 && categories.find(type) != std::string::npos && !line.empty()
            && line.size() <= 88 && line.find_first_of("\r\n") == std::string::npos)
            return {line, {}};
    }
    return {{}, zh ? "返回的短句格式不正确" : "Invalid quote response"};
}

class Yiyan final : public Plugin, public std::enable_shared_from_this<Yiyan> {
    std::string name() const override { return "winshun.yiyan"; }

    void initialized() override { reportSource(); }

    void reportSource()
    {
        if (settings()["source"].toString() == "online" && yiyan::usesQuote(settings()["format"].toString()))
            status("Hitokoto · hitokoto.cn");
        else {
            const yiyan::Words t{locale()};
            if (!yiyan::usesQuote(settings()["format"].toString()))
                status(t("自定义文字", "自訂文字", "Custom text", "Свой текст"));
            else if (yiyan::source(settings()) == "mine")
                status(t("我的句库", "我的句庫", "My lines", "Мои фразы") + " · " + std::to_string(yiyan::lines(settings()["lines"].toString()).size()));
            else
                status(t("内置短句", "內建短句", "Built-in quotes", "Встроенные фразы"));
        }
    }

    void settingsChanged(const Json&) override
    {
        m_cancel = true;
        m_current.clear();
        m_cached.clear();
        m_lang.clear();
        m_reset = true;
        m_line.clear();
        reportSource();
    }

    void shuttingDown() override { m_cancel = true; }

    static yiyan::View view(const Json& values, const yiyan::Words& t)
    {
        SYSTEMTIME now;
        GetLocalTime(&now);
        const auto sample = yiyan::phrases(values, t.lang).front();
        return {values, t, render(values["format"].toString(), now, t.lang, sample)};
    }

    void showSettings() override
    {
        ++m_editor;
        if (!hasHostUi())
            return;
        const auto result = openUi(view(settings(), {locale()}).window(settings()));
        if (result.has("error"))
            log("error", result["error"]["message"].toString());
    }

    void uiEvent(const Json& event) override
    {
        const auto& kind = event["type"].toString();
        const auto& id = event["id"].toString();
        if (kind == "close") {
            ++m_editor;
            return;
        }
        if (m_dialog)
            return;
        const auto& values = event["values"];
        const yiyan::Words t{locale()};
        if (kind == "change" || kind == "submit") {
            updateUi(Obj{{"id", "main"}, {"patch", view(values, t).patch()}});
        } else if (kind == "click" && id == "save") {
            if (!view(values, t).problem.empty())
                return;
            auto saved = values.toObject();
            saved["lines"] = yiyan::join(yiyan::lines(values["lines"].toString()));
            const int amount = yiyan::interval(values);
            saved["interval"] = amount ? amount : 30;
            updateSettings(std::move(saved));
            closeUi();
        } else if (kind == "click" && (id == "import" || id == "export")) {
            transfer(values, t, id == "export");
        }
    }

    static void lockForm(Json& patch, bool busy)
    {
        for (const char* key : {"lines", "format", "source", "frequency", "order", "interval", "unit", "import", "export"})
            patch.set(key, Obj{{"disabled", busy}});
        if (busy)
            patch.set("save", Obj{{"disabled", true}});
    }

    // A file picker and slow disk I/O run off the request thread. Keep
    // the draft stable and discard late replies after a close/reopen.
    void transfer(const Json& values, const yiyan::Words& t, bool save)
    {
        if (m_dialog.exchange(true))
            return;
        const auto ticket = m_editor.load();
        Json busy;
        lockForm(busy, true);
        updateUi(Obj{{"id", "main"}, {"patch", busy}});
        std::thread([self = shared_from_this(), ticket, values, t, save] {
            const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            std::filesystem::path path;
            DWORD error = FAILED(hr) ? static_cast<DWORD>(hr) : yiyan::chooseTextFile(save, t, path);
            if (SUCCEEDED(hr))
                CoUninitialize();
            auto draft = values.toObject();
            const auto& old = values["lines"].toString();
            std::string merged;
            if (!error)
                error = save ? yiyan::exportLines(path, old) : yiyan::importLines(path, old, merged);
            if (ticket != self->m_editor) {
                self->m_dialog = false;
                return;
            }
            Obj update{{"id", "main"}};
            if (!error && !save) {
                draft["lines"] = merged;
                update["values"] = Obj{{"lines", merged}};
            }
            if (error != ERROR_CANCELLED) {
                const auto text = error ? yiyan::fileError(t, error)
                    : save ? t("已导出", "已匯出", "Exported", "Экспортировано")
                           : t("已合并去重，保存后生效", "已合併去重，儲存後生效", "Merged. Save to apply.", "Список объединён. Нажмите «Сохранить».");
                if (error)
                    self->log("warning", std::string(save ? "TXT export " : "TXT import ") + std::to_string(error));
                update["notice"] = Obj{{"text", text}, {"tone", error ? "error" : "ok"}};
            }
            const auto form = view(draft, t);
            Json patch = form.patch();
            lockForm(patch, false);
            update["patch"] = patch;
            self->m_dialog = false;
            self->updateUi(std::move(update));
        }).detach();
    }

    bool rotate(const std::string& lang, bool opened, const SYSTEMTIME& now)
    {
        const auto& v = settings();
        const auto& mode = v["frequency"].toString();
        const bool timed = mode == "hour" || mode == "day" || mode == "interval";
        const bool remember = timed && !dataDir().empty() && yiyan::source(v) != "online";
        const bool shuffle = v["order"].toString() != "sequence";
        const int minutes = std::max(1, yiyan::interval(v)) * (v["unit"].toString() == "hours" ? 60 : 1);
        const int day = (now.wYear * 100 + now.wMonth) * 100 + now.wDay;
        const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        if (m_lang != lang) {
            m_lang = lang;
            m_schedule = {};
            m_deck.reset(yiyan::phrases(v, lang));
            if (remember && !m_reset) {
                std::ifstream in(dataPath() / L"rotation.txt");
                m_line = m_deck.restore(in, m_schedule, shuffle);
            }
            m_reset = false;
        }
        const bool due = m_schedule.advance(mode, minutes, seconds, day * 24 + now.wHour, opened);
        if (due) {
            m_line = m_deck.draw(shuffle);
            if (remember) {
                std::ofstream out(dataPath() / L"rotation.txt");
                m_deck.save(out, m_schedule);
                if (!out.flush())
                    log("warning", "Cannot save quote position in the plugin data folder");
            }
        }
        return due;
    }

    bool online(bool due, const std::string& lang)
    {
        const auto categories = yiyan::categories(settings());
        if (categories.empty())
            return false;
        if (m_job.valid() && m_job.wait_for(0ms) == std::future_status::ready) {
            const auto answer = m_job.get();
            if (!m_cancel) {
                if (!answer.line.empty()) {
                    m_cached = answer.line;
                    reportSource();
                } else {
                    const auto issue = "Hitokoto · " + answer.error;
                    log("warn", issue);
                    status(issue + (chinese() ? "，请检查网络或代理" : " · Check network or proxy"), -1, "warn");
                    m_retry = Clock::now() + 1min;
                }
            }
        }
        if (!m_cached.empty())
            m_line = m_cached;
        if (!m_job.valid() && (due || m_cached.empty()) && Clock::now() >= m_retry) {
            m_cancel = false;
            m_retry = Clock::now() + 10s;
            m_job = std::async(std::launch::async, fetch, categories, lang.starts_with("zh"), &m_cancel);
        }
        return m_job.valid();
    }

    Json placeholder(const Json& params) override
    {
        SYSTEMTIME now;
        GetLocalTime(&now);
        const auto& lang = params["locale"].toString();
        const auto& format = settings()["format"].toString();
        const auto has = [&](std::string_view key) { return format.find(key) != std::string::npos; };
        const bool quote = yiyan::usesQuote(format);
        const auto& frequency = settings()["frequency"].toString();
        const bool onOpen = frequency.empty() || frequency == "open";
        const bool due = quote && rotate(lang, params["opened"].toBool(), now);
        const bool fetching = quote && settings()["source"].toString() == "online" && online(due, lang);
        m_current = render(format, now, lang, m_line);
        const int untilMinute = (60 - now.wSecond) * 1000 - now.wMilliseconds;
        const bool refresh = has("{time}") || has("{时间}") || has("{時間}")
            || has("{date}") || has("{日期}") || has("{weekday}") || has("{星期}") || (quote && !onOpen);
        return Json::Object{{"text", m_current}, {"refreshMs", fetching ? 1000 : refresh ? untilMinute : 0}};
    }

    Items query(const Query&) override
    {
        if (m_current.empty())
            return {};
        return {Item("line", m_current).withCopy(m_current)};
    }

    std::atomic<int> m_editor = 0;
    std::atomic_bool m_dialog = false;
    yiyan::Schedule m_schedule;
    yiyan::Deck m_deck;
    bool m_reset = false;
    std::string m_lang, m_line, m_current, m_cached;
    Clock::time_point m_retry;
    std::atomic_bool m_cancel = false;
    std::future<Answer> m_job;
};
} // namespace

int main()
{
    return std::make_shared<Yiyan>()->serve();
}
