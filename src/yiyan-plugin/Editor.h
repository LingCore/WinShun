#pragma once

#include "QuoteBook.h"
#include "winshun.h"

#include <charconv>

namespace yiyan {
using winshun::Json;
using Obj = Json::Object;
using Arr = Json::Array;

struct Words {
    std::string lang;
    std::string operator()(const char* zh, const char* tw, const char* en, const char* ru) const
    {
        return lang == "zh_TW" ? tw : lang == "zh" ? zh : lang == "ru" ? ru : en;
    }
};

inline bool usesQuote(const std::string& format)
{
    return format.find("{quote}") != std::string::npos || format.find("{一言}") != std::string::npos;
}

inline std::string source(const Json& values)
{
    const auto& key = values["source"].toString();
    if (key == "local" || key.empty()) // 1.0: an empty personal list meant built-in.
        return winshun::trim(values["lines"].toString()).empty() ? "builtin" : "mine";
    return key;
}

inline std::vector<std::string> phrases(const Json& values, const std::string& lang)
{
    if (source(values) != "builtin") {
        auto personal = lines(values["lines"].toString());
        if (!personal.empty())
            return personal;
    }
    if (lang == "en")
        return {"One thing at a time.", "Start small.", "Make time for a pause."};
    if (lang == "ru")
        return {"Всё по порядку.", "Начни с малого.", "Время для паузы."};
    if (lang == "zh_TW")
        return {"一次做好一件事", "從一小步開始", "別忘了抬頭看看遠處"};
    return {"一次做好一件事", "从一小步开始", "别忘了抬头看看远处"};
}

inline std::string categories(const Json& values)
{
    std::string result;
    for (char c : std::string_view("ikdlabch")) {
        if (values[std::string(1, c)].toBool(c == 'i' || c == 'k'))
            result += c;
    }
    return result;
}

inline int interval(const Json& values)
{
    const auto& field = values["interval"];
    if (field.isNumber())
        return static_cast<int>(std::clamp(field.toInt(), 1LL, 1440LL));
    const auto value = winshun::trim(field.toString());
    int amount = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), amount);
    return error == std::errc{} && end == value.data() + value.size() && amount > 0 && amount <= 1440 ? amount : 0;
}

inline Json option(const std::string& value, const std::string& title)
{
    return Obj{{"value", value}, {"title", title}};
}

inline Json choice(const std::string& id, const std::string& label, const std::string& current, Arr options, bool fill = true)
{
    Obj node{{"type", "choice"}, {"id", id}, {"label", label},
        {"value", current}, {"options", std::move(options)}};
    if (fill)
        node["fill"] = true;
    return node;
}

inline Json button(const std::string& id, const std::string& label)
{
    return Obj{{"type", "button"}, {"id", id}, {"text", label}};
}

inline Json row(Arr children)
{
    return Obj{{"type", "row"}, {"spacing", 10}, {"children", std::move(children)}};
}

inline Json token(const std::string& label, const std::string& key)
{
    return Obj{{"type", "button"}, {"text", label}, {"insertInto", "format"}, {"insertText", "{" + key + "}"}};
}

struct View {
    Words t;
    bool quote;
    bool personal;
    bool online;
    bool custom;
    std::string preview;
    std::string count;
    std::string problem;

    View(const Json& v, Words words, const std::string& example)
        : t(std::move(words)), quote(usesQuote(v["format"].toString())), personal(source(v) == "mine"),
          online(source(v) == "online"), custom(v["frequency"].toString() == "interval"), preview(example)
    {
        const auto entries = lines(v["lines"].toString());
        count = t("我的句库", "我的句庫", "My lines", "Мои фразы") + " · " + std::to_string(entries.size());
        if (quote && personal && entries.empty())
            preview = t("在下方添加第一句", "在下方新增第一句", "Add your first line below", "Добавьте первую фразу ниже");
        if (preview.empty())
            preview = t("搜点什么...", "搜尋什麼...", "Search…", "Поиск…");
        if (units(v["lines"].toString()) > static_cast<int>(kLimit))
            problem = t("句库最多 65536 个字符", "句庫最多 65536 個字元", "Limit: 65,536 characters", "Не более 65 536 символов");
        else if (units(example) > 512 || units(v["format"].toString()) > 512
            || (quote && personal && std::any_of(entries.begin(), entries.end(), [](const auto& item) { return units(item) > 512; })))
            problem = t("请缩短搜索框文字", "請縮短搜尋框文字", "Shorten the search box text", "Сократите текст");
        else if (quote && personal && entries.empty())
            problem = t("请先写一句话或导入 TXT", "請先寫一句話或匯入 TXT", "Add a line or import a TXT file", "Введите фразу или импортируйте TXT");
        else if (quote && online && categories(v).empty())
            problem = t("至少选一个分类", "至少選一個分類", "Choose a category", "Выберите категорию");
        else if (quote && custom && !interval(v))
            problem = t("间隔请输入 1 至 1440 的整数", "間隔請輸入 1 至 1440 的整數", "Enter a whole number from 1 to 1440", "Введите целое число от 1 до 1440");
    }

    Json patch() const
    {
        return Obj{{"preview", Obj{{"text", preview}}}, {"rules", Obj{{"visible", quote}}},
            {"custom", Obj{{"visible", custom}}}, {"order", Obj{{"visible", !online}}},
            {"personal", Obj{{"visible", personal}}}, {"count", Obj{{"text", count}}},
            {"remote", Obj{{"visible", online}}}, {"problem", Obj{{"text", problem}, {"visible", !problem.empty()}}},
            {"save", Obj{{"disabled", !problem.empty()}}}};
    }

    Json window(const Json& v) const
    {
        const auto& freq = v["frequency"].toString();
        const auto& unit = v["unit"].toString();
        const auto& order = v["order"].toString();
        const bool zh = t.lang.starts_with("zh");
        Json tokens = row({
            token(t("日期", "日期", "Date", "Дата"), zh ? "日期" : "date"),
            token(t("星期", "星期", "Weekday", "День недели"), zh ? "星期" : "weekday"),
            token(t("时间", "時間", "Time", "Время"), t("时间", "時間", "time", "time")),
            token(t("一言", "一言", "Quote", "Фраза"), zh ? "一言" : "quote")});
        tokens.set("wrap", true);
        auto sources = choice("source", t("短句来源", "短句來源", "Source", "Источник"), source(v), {
            option("builtin", t("内置短句", "內建短句", "Built-in", "Встроенные")),
            option("mine", t("我的句库", "我的句庫", "My lines", "Мои фразы")),
            option("online", t("在线一言", "線上一言", "Hitokoto", "Hitokoto"))});
        auto frequency = choice("frequency", t("更换时机", "更換時機", "Change quote", "Менять фразу"), freq, {
            option("open", t("每次唤出", "每次喚出", "On open", "При открытии")),
            option("hour", t("每小时", "每小時", "Hourly", "Каждый час")),
            option("day", t("每天", "每天", "Daily", "Каждый день")),
            option("interval", t("自定义间隔", "自訂間隔", "Custom interval", "Свой интервал"))});
        auto timing = row({
            Obj{{"type", "input"}, {"id", "interval"}, {"label", t("每隔", "每隔", "Every", "Каждые")},
                {"maxLength", 4}, {"value", std::to_string(v["interval"].toInt(30))}, {"live", true}, {"fill", true}},
            choice("unit", t("单位", "單位", "Unit", "Единица"), unit, {
                option("minutes", t("分钟", "分鐘", "Minutes", "Минуты")), option("hours", t("小时", "小時", "Hours", "Часы"))})});
        timing.set("id", "custom").set("visible", custom);
        auto sequence = choice("order", t("展示顺序", "顯示順序", "Order", "Порядок"), order, {
            option("shuffle", t("随机，每轮不重复", "隨機，每輪不重複", "Shuffle without repeats", "Случайно без повторов")),
            option("sequence", t("按顺序循环", "依序循環", "In order, then repeat", "По порядку, по кругу"))}, false);
        sequence.set("visible", !online);

        Arr boxes;
        const auto add = [&](const char* key, const std::string& name) {
            boxes.push_back(Obj{{"type", "checkbox"}, {"id", key}, {"label", name}, {"value", v[key].toBool()}});
        };
        add("i", t("诗词", "詩詞", "Poetry", "Поэзия"));
        add("k", t("哲学", "哲學", "Philosophy", "Философия"));
        add("d", t("文学", "文學", "Literature", "Литература"));
        add("l", t("幽默", "幽默", "Humour", "Юмор"));
        add("a", t("动画", "動畫", "Anime", "Аниме"));
        add("b", t("漫画", "漫畫", "Comics", "Комиксы"));
        add("c", t("游戏", "遊戲", "Games", "Игры"));
        add("h", t("影视", "影視", "Film and TV", "Кино и ТВ"));
        Json remote = Obj{{"type", "column"}, {"id", "remote"}, {"visible", online}, {"children", Arr{
            Obj{{"type", "text"}, {"variant", "caption"}, {"tone", "muted"},
                {"text", t("从 hitokoto.cn 获取中文短句。预览使用示例，断网时使用缓存或本地短句。",
                    "從 hitokoto.cn 取得中文短句。預覽使用範例，離線時使用快取或本機短句。",
                    "Chinese quotes from hitokoto.cn. Sample preview. Offline uses cached or local lines.",
                    "Китайские фразы с hitokoto.cn. В просмотре — пример. Без сети — кэш или местные фразы.")}},
            Obj{{"type", "row"}, {"wrap", true}, {"spacing", 14}, {"children", std::move(boxes)}}}}};
        Json personalBox = Obj{{"type", "column"}, {"id", "personal"}, {"visible", personal}, {"spacing", 4}, {"children", Arr{
            row({Obj{{"type", "text"}, {"id", "count"}, {"text", count}, {"tone", "muted"}, {"fill", true}},
                button("import", t("追加 TXT…", "附加 TXT…", "Import TXT…", "Добавить TXT…")),
                button("export", t("导出 TXT…", "匯出 TXT…", "Export TXT…", "Экспорт TXT…"))}),
            Obj{{"type", "textarea"}, {"id", "lines"}, {"value", v["lines"]},
                {"minLines", 4}, {"maxLines", 4}, {"live", true},
                {"placeholder", t("每行一句，自动忽略空行和重复句", "每行一句，自動忽略空行和重複句",
                    "One line per quote. Blank lines and duplicates are ignored.", "По одной фразе в строке. Пустые строки и повторы пропускаются.")}}}}};
        Json rules = Obj{{"type", "column"}, {"spacing", 10}, {"id", "rules"}, {"visible", quote},
            {"children", Arr{row({sources, frequency}), timing, sequence, personalBox, remote}}};
        Json previewCard = Obj{{"type", "card"}, {"padding", 10}, {"children", Arr{row({
            Obj{{"type", "text"}, {"variant", "caption"}, {"tone", "muted"}, {"text", t("预览", "預覽", "Preview", "Просмотр")}},
            Obj{{"type", "text"}, {"id", "preview"}, {"variant", "title"}, {"text", preview}, {"fill", true}, {"maxLines", 1}}})}}};
        Json format = Obj{{"type", "input"}, {"id", "format"}, {"value", zh && v["format"].toString() == "{quote}" ? Json("{一言}") : v["format"]},
            {"label", t("搜索框文字", "搜尋框文字", "Search box text", "Текст в строке поиска")},
            {"live", true}, {"maxLength", 512}, {"clearable", true},
            {"placeholder", t("写一句话或点击下方变量", "寫一句話或點選下方變數", "Type text or insert a field below", "Напишите фразу или вставьте поле ниже")}};
        Json error = Obj{{"type", "text"}, {"id", "problem"}, {"text", problem}, {"tone", "warn"}, {"visible", !problem.empty()}};
        auto cancel = button("cancel", t("取消", "取消", "Cancel", "Отмена"));
        cancel.set("close", true);
        auto save = button("save", t("保存", "儲存", "Save", "Сохранить"));
        save.set("variant", "primary").set("disabled", !problem.empty());
        const int height = !quote ? 440 : personal ? (custom ? 690 : 620) : online ? (custom ? 600 : 540) : (custom ? 530 : 460);
        return Obj{{"id", "main"}, {"title", t("搜索框设置", "搜尋框設定", "Search box settings", "Настройки поиска")},
            {"icon", "ph:quotes"}, {"width", 560}, {"minWidth", 480}, {"height", height}, {"minHeight", 440},
            {"body", Arr{previewCard, error, format, tokens, rules}},
            {"footer", Obj{{"actions", Arr{cancel, save}}}}};
    }
};
} // namespace yiyan
