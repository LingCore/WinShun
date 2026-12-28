#include "winshun.h"
#include "Http.h"

#include <algorithm>
#include <future>
#include <random>
#include <sstream>

namespace {
using namespace winshun;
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

class Yiyan final : public Plugin {
    std::string name() const override { return "winshun.yiyan"; }

    void initialized() override { reportSource(); }

    void reportSource()
    {
        if (settings()["source"].toString() == "online")
            status("Hitokoto · hitokoto.cn");
        else
            status(locale() == "ru" ? "Локально" : locale() == "zh_TW" ? "本機短句" : chinese() ? "本地短句" : "Local quotes");
    }

    void settingsChanged(const Json&) override
    {
        m_cancel = true;
        m_current.clear();
        m_cached.clear();
        m_period = -1;
        m_line.clear();
        reportSource();
    }

    void shuttingDown() override { m_cancel = true; }

    std::string local(const std::string& lang)
    {
        std::istringstream lines(settings()["lines"].toString());
        std::vector<std::string> choices;
        for (std::string line; std::getline(lines, line);) {
            if (auto clean = trim(line); !clean.empty())
                choices.push_back(std::move(clean));
        }
        if (choices.empty()) {
            if (lang == "en")
                choices = {"One thing at a time.", "Start small.", "Make time for a pause."};
            else if (lang == "ru")
                choices = {"Всё по порядку.", "Начни с малого.", "Время для паузы."};
            else if (lang == "zh_TW")
                choices = {"一次做好一件事", "從一小步開始", "別忘了抬頭看看遠處"};
            else
                choices = {"一次做好一件事", "从一小步开始", "别忘了抬头看看远处"};
        }
        const auto other = std::remove(choices.begin(), choices.end(), m_line);
        const auto count = other == choices.begin() ? choices.size() : static_cast<size_t>(other - choices.begin());
        return choices[std::uniform_int_distribution<size_t>(0, count - 1)(m_rng)];
    }

    bool online(bool rotate, const std::string& lang)
    {
        std::string categories;
        for (char c : std::string_view("ikdlabch")) {
            if (settings()[std::string(1, c).c_str()].toBool(c == 'i' || c == 'k'))
                categories += c;
        }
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
        if (!m_job.valid() && (rotate || m_cached.empty()) && Clock::now() >= m_retry) {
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
        const bool quote = has("{quote}") || has("{一言}");
        const auto& frequency = settings()["frequency"].toString();
        const bool hour = frequency == "hour";
        const bool onOpen = !hour && frequency != "day";
        const int day = (now.wYear * 100 + now.wMonth) * 100 + now.wDay;
        const int period = hour ? day * 24 + now.wHour : day;
        const bool rotate = period != m_period || (onOpen && params["opened"].toBool()) || lang != m_lang;
        m_period = period;
        m_lang = lang;
        if (quote && rotate)
            m_line = local(lang);
        const bool fetching = quote && settings()["source"].toString() == "online" && online(rotate, lang);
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

    std::mt19937 m_rng{std::random_device{}()};
    int m_period = -1;
    std::string m_lang, m_line, m_current, m_cached;
    Clock::time_point m_retry;
    std::atomic_bool m_cancel = false;
    std::future<Answer> m_job;
};
} // namespace

int main()
{
    return Yiyan().serve();
}
