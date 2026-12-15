#include "Dictionary.h"

#include "Http.h"
#include "Translate.h"

#include <miniz.h>
#include <winsqlite/winsqlite3.h>
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <vector>

namespace wsplugin::dict {
namespace {

using winshun::Item;
using winshun::Items;
using winshun::Json;
constexpr const char* kIcon = "glyph:U+E8C1";
const Source kEnglish {"ECDICT",
    "https://raw.githubusercontent.com/skywind3000/ECDICT/39cfb9672c0906b63569e0453c2e6abfb9ab182a/ecdict.csv", 66009548};
const Source kJapanese {"JMdict",
    "https://github.com/scriptin/jmdict-simplified/releases/download/3.6.2%2B20261208010459/jmdict-eng-3.6.2%2B20261208010459.json.zip", 11589109};
// MDBG, where CC-CEDICT is published: the current file under one address, so
// no size to expect; the ZIP's CRC and a floor on its contents check it.
const Source kChinese {"CC-CEDICT", "https://www.mdbg.net/chinese/export/cedict/cedict_1_0_ts_utf-8_mdbg.zip", 0};
constexpr std::uintmax_t kLeastCedictBytes = 5'000'000; // 9.9 MB in 2026

using Database = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

Database open(const std::filesystem::path& path, bool write)
{
    sqlite3* raw = nullptr;
    const auto utf8 = winshun::utf8(path.wstring());
    const int result = sqlite3_open_v2(utf8.c_str(), &raw,
        write ? SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE : SQLITE_OPEN_READONLY, nullptr);
    Database db(raw, sqlite3_close);
    if (result != SQLITE_OK)
        throw std::runtime_error(raw ? sqlite3_errmsg(raw) : "Cannot open the dictionary database");
    return db;
}

void execute(sqlite3* db, const char* sql)
{
    if (sqlite3_exec(db, sql, nullptr, nullptr, nullptr) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(db));
}

Statement prepare(sqlite3* db, const char* sql)
{
    sqlite3_stmt* raw = nullptr;
    const int result = sqlite3_prepare_v2(db, sql, -1, &raw, nullptr);
    Statement statement(raw, sqlite3_finalize);
    if (result != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(db));
    return statement;
}

void bind(sqlite3_stmt* statement, int index, const std::string& value)
{
    if (const int result = sqlite3_bind_text(statement, index, value.data(), static_cast<int>(value.size()), SQLITE_TRANSIENT); result != SQLITE_OK)
        throw std::runtime_error("Cannot bind dictionary text: " + std::to_string(result));
}

void insert(sqlite3_stmt* statement)
{
    if (sqlite3_step(statement) != SQLITE_DONE)
        throw std::runtime_error(sqlite3_errmsg(sqlite3_db_handle(statement)));
    (void)sqlite3_reset(statement);
    (void)sqlite3_clear_bindings(statement);
}

std::string column(sqlite3_stmt* statement, int index)
{
    const auto* value = sqlite3_column_text(statement, index);
    return value ? reinterpret_cast<const char*>(value) : "";
}

void checkCanceled(const std::atomic_bool& canceled)
{
    if (canceled)
        throw std::runtime_error("Dictionary installation canceled");
}

// Frames one JSON value at a time; the SDK parses each entry, rather than
// allocating the entire uncompressed dictionary as a tree.
std::string jsonValue(std::istream& input)
{
    input >> std::ws;
    std::string value;
    int depth = 0;
    bool quoted = false;
    bool escaped = false;
    while (input.good()) {
        const int next = input.peek();
        if (next == EOF || (!quoted && depth == 0 && !value.empty()
                && (next == ',' || next == '}' || next == ']' || next == ':' || next <= ' ')))
            break;
        const char c = static_cast<char>(input.get());
        value += c;
        if (quoted) {
            if (escaped)
                escaped = false;
            else if (c == '\\')
                escaped = true;
            else if (c == '"')
                quoted = false;
        } else if (c == '"') {
            quoted = true;
        } else if (c == '{' || c == '[') {
            ++depth;
        } else if (c == '}' || c == ']') {
            --depth;
        }
        if (!quoted && depth == 0 && (c == '}' || c == ']' || c == '"'))
            break;
    }
    return value;
}

void expect(std::istream& input, char expected)
{
    input >> std::ws;
    if (input.get() != expected)
        throw std::runtime_error("Invalid dictionary JSON structure");
}

bool csvRow(std::istream& input, std::vector<std::string>& fields)
{
    fields.clear();
    std::string field;
    bool quoted = false;
    bool any = false;
    char c;
    while (input.get(c)) {
        any = true;
        if (c == '"') {
            if (quoted && input.peek() == '"') {
                input.get();
                field += '"';
            } else {
                quoted = !quoted;
            }
        } else if (!quoted && (c == ',' || c == '\n' || c == '\r')) {
            fields.push_back(std::move(field));
            field.clear();
            if (c != ',') {
                if (c == '\r' && input.peek() == '\n')
                    input.get();
                return true;
            }
        } else {
            field += c;
        }
    }
    if (quoted)
        throw std::runtime_error("Incomplete dictionary CSV row");
    if (any)
        fields.push_back(std::move(field));
    return any;
}

class Importer {
public:
    explicit Importer(sqlite3* db, const Progress& progress, const std::atomic_bool& canceled)
        : m_db(db), m_progress(progress), m_canceled(canceled), m_entry(prepare(db, "INSERT INTO entries(payload) VALUES(?1)")),
          m_term(prepare(db, "INSERT INTO terms(term,entry) VALUES(?1,?2)")) {}

    void add(const Json& entry, const std::set<std::string>& terms)
    {
        if (terms.empty())
            throw std::runtime_error("Dictionary entry has no spelling");
        const std::string payload = entry.dump();
        if (payload.empty())
            throw std::runtime_error("Dictionary entry serialized as empty text");
        bind(m_entry.get(), 1, payload);
        insert(m_entry.get());
        const auto id = sqlite3_last_insert_rowid(m_db);
        for (const auto& term : terms) {
            bind(m_term.get(), 1, term);
            sqlite3_bind_int64(m_term.get(), 2, id);
            insert(m_term.get());
        }
        ++count;
        if (count % 10000 == 0) {
            checkCanceled(m_canceled);
            m_progress(0, true, count);
        }
    }

    std::size_t count = 0;

private:
    sqlite3* m_db;
    const Progress& m_progress;
    const std::atomic_bool& m_canceled;
    Statement m_entry;
    Statement m_term;
};

constexpr const char* kKept[] = {"word", "phonetic", "definition", "translation", "pos"};

void importEnglish(std::istream& input, Importer& importer, const std::atomic_bool& canceled)
{
    std::vector<std::string> header;
    if (!csvRow(input, header))
        throw std::runtime_error("Empty dictionary CSV");
    if (!header.empty() && header.front().starts_with("\xEF\xBB\xBF"))
        header.front().erase(0, 3);
    for (const char* required : {"word", "phonetic", "definition", "translation", "pos"})
        if (std::find(header.begin(), header.end(), required) == header.end())
            throw std::runtime_error("Dictionary CSV is missing a required column");
    std::vector<std::string> fields;
    while (csvRow(input, fields)) {
        checkCanceled(canceled);
        if (fields.size() == 1 && fields.front().empty())
            continue;
        if (fields.size() != header.size())
            throw std::runtime_error("Incomplete dictionary CSV record");
        // Only what a lookup shows is kept, and only entries with a meaning: the
        // other columns (frequency, word forms, audio…) more than doubled the index.
        Json::Object entry;
        for (std::size_t i = 0; i < fields.size(); ++i)
            if (!fields[i].empty() && std::find(std::begin(kKept), std::end(kKept), header[i]) != std::end(kKept))
                entry[header[i]] = fields[i];
        const auto word = entry.contains("word") ? entry.at("word").toString() : std::string();
        if (!word.empty() && (entry.contains("translation") || entry.contains("definition")))
            importer.add(Json(std::move(entry)), {word});
    }
}

void importJapanese(std::istream& input, Importer& importer, sqlite3* db, const std::atomic_bool& canceled)
{
    expect(input, '{');
    Json tags;
    bool words = false;
    for (;;) {
        checkCanceled(canceled);
        const auto key = Json::parse(jsonValue(input));
        if (!key || !key->isString())
            throw std::runtime_error("Invalid dictionary JSON key");
        expect(input, ':');
        if (key->toString() == "words") {
            words = true;
            expect(input, '[');
            input >> std::ws;
            while (input.peek() != ']') {
                checkCanceled(canceled);
                const auto entry = Json::parse(jsonValue(input));
                if (!entry || !entry->isObject() || !(*entry)["sense"].isArray())
                    throw std::runtime_error("Invalid JMdict entry");
                std::set<std::string> terms;
                for (const char* field : {"kanji", "kana"})
                    for (const auto& spelling : (*entry)[field].toArray())
                        if (const auto term = spelling["text"].toString(); !term.empty())
                            terms.insert(term);
                importer.add(*entry, terms);
                input >> std::ws;
                if (input.peek() == ']')
                    break;
                expect(input, ',');
            }
            expect(input, ']');
        } else {
            const auto value = Json::parse(jsonValue(input));
            if (!value)
                throw std::runtime_error("Invalid dictionary JSON metadata");
            if (key->toString() == "tags")
                tags = *value;
        }
        input >> std::ws;
        if (input.peek() == '}')
            break;
        expect(input, ',');
    }
    expect(input, '}');
    input >> std::ws;
    if (!words || !tags.isObject() || input.peek() != EOF)
        throw std::runtime_error("Incomplete JMdict file");
    auto statement = prepare(db, "INSERT INTO metadata(key,value) VALUES('tags',?1)");
    const std::string serializedTags = tags.dump();
    bind(statement.get(), 1, serializedTags);
    insert(statement.get());
}

// A line: "traditional simplified [pin1 yin1] /sense/sense/".
void importChinese(std::istream& input, Importer& importer, const std::atomic_bool& canceled)
{
    std::string line;
    while (std::getline(input, line)) {
        checkCanceled(canceled);
        if (line.empty() || line.front() == '#')
            continue;
        const auto first = line.find(' ');
        const auto open = line.find(" [", first == std::string::npos ? 0 : first + 1);
        const auto close = open == std::string::npos ? open : line.find("] /", open);
        const auto last = line.rfind('/');
        if (close == std::string::npos || last == std::string::npos || last <= close + 2)
            throw std::runtime_error("Unreadable CC-CEDICT line");
        const std::string traditional = line.substr(0, first);
        const std::string simplified = line.substr(first + 1, open - first - 1);
        Json::Array senses;
        for (std::size_t at = close + 3; at < last;) {
            const auto end = line.find('/', at);
            if (end > at)
                senses.push_back(line.substr(at, end - at));
            at = end + 1;
        }
        importer.add(Json::Object {{"t", traditional}, {"s", simplified}, {"p", line.substr(open + 2, close - open - 2)},
                         {"d", Json(std::move(senses))}},
            {traditional, simplified});
    }
}

struct TemporaryFiles {
    std::vector<std::filesystem::path> paths;
    ~TemporaryFiles()
    {
        for (const auto& path : paths) {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    }
};

bool applies(const Json& values, const std::string& term)
{
    const auto array = values.toArray();
    return std::any_of(array.begin(), array.end(), [&](const Json& value) { return value.toString() == "*" || value.toString() == term; });
}

std::string joined(const Json& values, const Json& tags = {})
{
    std::string result;
    for (const auto& value : values.toArray()) {
        const std::string key = value.toString();
        const auto expanded = tags[key].toString();
        if (!result.empty())
            result += "; ";
        result += expanded.empty() ? key : expanded;
    }
    return result;
}

std::string speechLabel(const std::string& value)
{
    if (value.find(':') != std::string::npos) {
        std::string result;
        std::size_t start = 0;
        while (start < value.size()) {
            const auto end = value.find('/', start);
            const auto label = value.substr(start, end == std::string::npos ? end : end - start);
            if (!result.empty())
                result += " / ";
            result += speechLabel(label.substr(0, label.find(':')));
            if (end == std::string::npos)
                break;
            start = end + 1;
        }
        return result;
    }
    static const std::map<std::string, std::string> labels {
        {"noun", "n."}, {"verb", "v."}, {"pronoun", "pron."}, {"adjective", "adj."},
        {"adverb", "adv."}, {"preposition", "prep."}, {"conjunction", "conj."},
        {"interjection", "int."}, {"interj.", "int."}, {"determiner", "det."}, {"article", "art."},
        {"n", "n."}, {"v", "v."}, {"a", "adj."}, {"adj", "adj."},
        {"r", "adv."}, {"adv", "adv."}, {"pron", "pron."}, {"prep", "prep."},
        {"conj", "conj."}, {"int", "int."}, {"interj", "int."}, {"det", "det."}, {"art", "art."}
    };
    const auto found = labels.find(value);
    return found == labels.end() ? value : found->second;
}

void definition(Items& rows, const std::string& text, const std::string& partOfSpeech, const std::string& subtitle = {})
{
    if (!text.empty()) {
        Item row("definition" + std::to_string(rows.size()), tr::cut(text, 240), subtitle);
        row.partOfSpeech = speechLabel(partOfSpeech);
        row.presentation = "definition";
        row.withIcon(kIcon).withCopy(text).withPreview(text);
        rows.push_back(std::move(row));
    }
}

std::string phoneticText(std::string phonetic)
{
    phonetic = winshun::trim(phonetic);
    if (phonetic.empty())
        return {};
    if ((phonetic.front() == '/' && phonetic.back() == '/') || (phonetic.front() == '[' && phonetic.back() == ']'))
        return phonetic;
    return "/" + phonetic + "/";
}

std::vector<std::string> splitMeanings(const std::string& raw)
{
    std::vector<std::string> meanings;
    std::size_t at = 0;
    for (;;) {
        const auto escaped = raw.find("\\n", at);
        const auto actual = raw.find('\n', at);
        const auto end = std::min(escaped, actual);
        const std::string meaning = winshun::trim(raw.substr(at, end == std::string::npos ? end : end - at));
        if (!meaning.empty())
            meanings.push_back(meaning);
        if (end == std::string::npos)
            break;
        at = end + (end == escaped ? 2 : 1);
    }
    return meanings;
}

std::string percentEncodedPath(const std::string& value)
{
    constexpr char hex[] = "0123456789ABCDEF";
    std::string encoded;
    for (const unsigned char c : value) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
            || c == '-' || c == '_' || c == '.' || c == '~') {
            encoded += static_cast<char>(c);
        } else {
            encoded += '%';
            encoded += hex[c >> 4];
            encoded += hex[c & 0x0f];
        }
    }
    return encoded;
}

std::string jsonString(const Json& value)
{
    return value.isString() ? value.toString() : std::string();
}

bool hasUtf8Range(const std::string& text, std::uint32_t first, std::uint32_t last)
{
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::uint32_t codepoint = lead;
        std::size_t length = 1;
        if ((lead & 0xe0) == 0xc0) {
            codepoint = lead & 0x1f;
            length = 2;
        } else if ((lead & 0xf0) == 0xe0) {
            codepoint = lead & 0x0f;
            length = 3;
        } else if ((lead & 0xf8) == 0xf0) {
            codepoint = lead & 0x07;
            length = 4;
        }
        if (i + length > text.size())
            break;
        for (std::size_t j = 1; j < length; ++j)
            codepoint = (codepoint << 6) | (static_cast<unsigned char>(text[i + j]) & 0x3f);
        if (codepoint >= first && codepoint <= last)
            return true;
        i += length;
    }
    return false;
}

Items onlineRows(const Json& entries, const std::string& term, bool chinese)
{
    if (!entries.isArray() || entries.toArray().empty())
        return {Item("online-empty", chinese ? "在线词典没有这个词" : "No online entry for this word", term).withIcon(kIcon).invalid()};

    const auto& entry = entries.toArray().front();
    const std::string word = jsonString(entry["word"]).empty() ? term : jsonString(entry["word"]);
    std::string phonetic = jsonString(entry["phonetic"]);
    if (phonetic.empty()) {
        for (const auto& pronunciation : entry["phonetics"].toArray()) {
            phonetic = jsonString(pronunciation["text"]);
            if (!phonetic.empty())
                break;
        }
    }
    const std::string licenseUrl = jsonString(entry["license"]["url"]);
    const std::string licenseName = jsonString(entry["license"]["name"]);
    const std::string attribution = "Free Dictionary API · Wiktionary"
        + (licenseName.empty() ? "" : " · " + licenseName);
    Items rows {Item("online-word", word + (phonetic.empty() ? "" : "  " + phoneticText(phonetic)))
            .withIcon(kIcon).withCopy(word)};
    rows.back().presentation = "word";
    std::string license = licenseName;
    if (!licenseUrl.empty())
        license += (license.empty() ? "" : " · ") + licenseUrl;
    rows.push_back(Item("online-source", attribution, license).withIcon(kIcon).invalid());
    rows.back().presentation = "heading";
    rows.back().withPreview(licenseUrl);
    const std::string origin = jsonString(entry["origin"]);
    if (!origin.empty())
        rows.push_back(Item("online-origin", chinese ? "词源：" + origin : "Origin: " + origin).withIcon(kIcon));
    std::size_t exampleIndex = 0;
    std::size_t definitionCount = 0;
    const std::size_t maxRows = 7;
    for (const auto& meaning : entry["meanings"].toArray()) {
        const std::string partOfSpeech = jsonString(meaning["partOfSpeech"]);
        for (const auto& sense : meaning["definitions"].toArray()) {
            const std::string text = jsonString(sense["definition"]);
            if (!text.empty() && rows.size() < maxRows) {
                const std::string speech = speechLabel(partOfSpeech);
                definition(rows, (speech.empty() ? "" : "[" + speech + "] ") + text, {});
                ++definitionCount;
            }
            const std::string example = jsonString(sense["example"]);
            if (!example.empty() && rows.size() < maxRows) {
                Item exampleRow("online-example" + std::to_string(exampleIndex++), example);
                exampleRow.partOfSpeech = chinese ? "例句" : "Example";
                exampleRow.presentation = "example";
                exampleRow.withIcon(kIcon).withCopy(example).withPreview(example);
                rows.push_back(std::move(exampleRow));
            }
            if (rows.size() >= maxRows)
                break;
        }
        if (rows.size() >= maxRows)
            break;
    }
    for (const auto& source : entry["sourceUrls"].toArray()) {
        const std::string url = jsonString(source);
        if (!url.empty()) {
            rows[1].withUrl(url);
            rows[1].withPreview(url);
            break;
        }
    }
    if (definitionCount == 0)
        return {Item("online-empty", chinese ? "在线词典没有可显示的释义" : "The online entry has no definitions", word).withIcon(kIcon).invalid()};
    return rows;
}

// JMdict's part-of-speech codes (n, n-adv, v1, v5k, vt, adj-i, adj-na, prt…) as the
// short labels the English side uses.
std::string japaneseSpeech(const std::string& code)
{
    static const std::map<std::string, std::string> exact {
        {"pn", "pron."}, {"int", "int."}, {"prt", "part."}, {"exp", "exp."}, {"ctr", "ctr."}, {"cop", "cop."},
        {"num", "num."}, {"unc", ""}, {"conj", "conj."}, {"n", "n."}};
    if (const auto found = exact.find(code); found != exact.end())
        return found->second;
    static const std::pair<const char*, const char*> prefixes[] {
        {"adj", "adj."}, {"adv", "adv."}, {"aux", "aux."}, {"pref", "pref."}, {"suf", "suf."}, {"n-", "n."}, {"v", "v."}};
    for (const auto& [prefix, label] : prefixes)
        if (code.starts_with(prefix))
            return label;
    return code;
}

void japaneseRows(Items& rows, const Json& entry, const std::string& term, const Json& tags)
{
    const auto& kanji = entry["kanji"].toArray();
    const bool isKanji = std::any_of(kanji.begin(), kanji.end(), [&](const Json& value) { return value["text"].toString() == term; });
    std::vector<std::string> readings;
    for (const auto& kana : entry["kana"].toArray())
        if ((isKanji && applies(kana["appliesToKanji"], term)) || (!isKanji && kana["text"].toString() == term))
            readings.push_back(kana["text"].toString());
    std::string reading;
    for (const auto& value : readings) {
        if (!reading.empty())
            reading += " / ";
        reading += value;
    }
    for (const auto& sense : entry["sense"].toArray()) {
        if (rows.size() >= 8)
            break;
        if (!applies(sense[isKanji ? "appliesToKanji" : "appliesToKana"], term))
            continue;
        if (isKanji && !std::any_of(readings.begin(), readings.end(), [&](const auto& value) { return applies(sense["appliesToKana"], value); }))
            continue;
        std::string meaning;
        for (const auto& gloss : sense["gloss"].toArray()) {
            if (gloss["lang"].toString() != "eng")
                continue;
            if (!meaning.empty())
                meaning += "; ";
            meaning += gloss["text"].toString();
        }
        // The tag is a short label (the column is narrow); a verb's or adjective's
        // class and transitivity ("Ichidan verb; transitive verb") go under it.
        const auto codes = sense["partOfSpeech"].toArray();
        const std::string partOfSpeech = codes.empty() ? std::string() : japaneseSpeech(codes.front().toString());
        std::string detail = reading;
        if (!codes.empty() && (partOfSpeech == "v." || partOfSpeech == "adj.")) {
            if (const auto kinds = joined(sense["partOfSpeech"], tags); !kinds.empty())
                detail += (detail.empty() ? "" : " · ") + kinds;
        }
        for (const char* field : {"field", "misc", "dialect", "info"}) {
            const auto info = joined(sense[field], tags);
            if (!info.empty())
                detail += " · " + info;
        }
        definition(rows, meaning, partOfSpeech, detail);
    }
}

// "trad|simp[pin1]" inside a sense, as CC-CEDICT refers to a word: "simp (pīn)".
std::string readableSense(const std::string& sense)
{
    std::string out;
    std::size_t at = 0;
    for (;;) {
        const auto open = sense.find('[', at);
        const auto close = open == std::string::npos ? open : sense.find(']', open);
        if (close == std::string::npos)
            break;
        const std::string inside = sense.substr(open + 1, close - open - 1);
        out += sense.substr(at, open - at);
        at = close + 1;
        if (inside.empty() || !englishQuery(inside)) {
            out += '[' + inside + ']';
            continue;
        }
        if (!out.empty() && out.back() != ' ' && out.back() != '(')
            out += ' ';
        out += '(' + pinyin(inside) + ')';
    }
    out += sense.substr(at);
    // The traditional form of a pair is left out.
    for (auto bar = out.find('|'); bar != std::string::npos; bar = out.find('|')) {
        std::size_t start = bar;
        while (start > 0 && static_cast<unsigned char>(out[start - 1]) >= 0x80)
            --start;
        out.erase(start, bar - start + 1);
    }
    return out;
}

// "CL:家[jia1],個|个[ge4]": the measure words, "家 jiā、个 gè".
std::string measureWords(const std::string& list, bool chinese)
{
    std::string out;
    for (std::size_t at = 0; at < list.size();) {
        const auto comma = list.find(',', at);
        std::string one = list.substr(at, comma == std::string::npos ? comma : comma - at);
        at = comma == std::string::npos ? list.size() : comma + 1;
        std::string reading;
        if (const auto open = one.find('['); open != std::string::npos) {
            reading = pinyin(one.substr(open + 1, one.find(']', open) - open - 1));
            one.erase(open);
        }
        if (const auto bar = one.find('|'); bar != std::string::npos)
            one.erase(0, bar + 1);
        out += (out.empty() ? "" : chinese ? "、" : ", ") + one + (reading.empty() ? "" : " " + reading);
    }
    return out;
}

struct Reading {
    std::string numbered; // pinyin as CC-CEDICT writes it
    std::vector<std::string> senses;
    std::vector<std::string> measures;
};

// The word as CC-CEDICT has it, simplified or traditional: none when it has not.
Items chineseRows(const std::string& root, const std::string& term, bool chinese, const Options& options)
{
    auto db = open(databasePath(root, Book::Chinese), false);
    auto statement = prepare(db.get(), "SELECT DISTINCT entries.id,payload FROM terms JOIN entries ON entries.id=terms.entry WHERE term=?1 ORDER BY entries.id LIMIT 32");
    bind(statement.get(), 1, term);
    std::vector<Reading> readings;
    std::vector<std::string> traditional, simplified;
    const auto note = [&term](std::vector<std::string>& forms, const std::string& form) {
        if (form != term && std::find(forms.begin(), forms.end(), form) == forms.end())
            forms.push_back(form);
    };
    int result;
    while ((result = sqlite3_step(statement.get())) == SQLITE_ROW) {
        const auto entry = Json::parse(column(statement.get(), 1));
        if (!entry)
            throw std::runtime_error("Unreadable dictionary entry");
        note(traditional, (*entry)["t"].toString());
        note(simplified, (*entry)["s"].toString());
        const std::string numbered = (*entry)["p"].toString();
        auto found = std::find_if(readings.begin(), readings.end(), [&](const Reading& r) { return r.numbered == numbered; });
        if (found == readings.end())
            found = readings.insert(readings.end(), Reading {numbered});
        for (const auto& value : (*entry)["d"].toArray()) {
            const std::string sense = value.toString();
            if (sense.starts_with("CL:"))
                found->measures.push_back(measureWords(sense.substr(3), chinese));
            else
                found->senses.push_back(readableSense(sense));
        }
    }
    if (result != SQLITE_DONE)
        throw std::runtime_error(sqlite3_errmsg(db.get()));
    if (readings.empty())
        return {};
    // "variant of" the word itself (a second traditional form of it) goes
    // when the word has senses of its own.
    for (Reading& reading : readings) {
        const auto itself = [&](const std::string& sense) {
            const auto of = sense.find("variant of ");
            return of != std::string::npos && of <= 4 && sense.substr(of + 11).starts_with(term + " (");
        };
        if (!std::all_of(reading.senses.begin(), reading.senses.end(), itself))
            std::erase_if(reading.senses, itself);
    }
    // The file sorts readings by their letters and tones, rare ones often
    // first (打: dá, a dozen, before dǎ): the one with the most senses leads,
    // a name's (capitalized) comes after the words'.
    const auto rank = [](const Reading& r) {
        const bool name = !r.numbered.empty() && r.numbered.front() >= 'A' && r.numbered.front() <= 'Z';
        return std::pair(name, -static_cast<std::ptrdiff_t>(r.senses.size()));
    };
    std::stable_sort(readings.begin(), readings.end(), [&](const Reading& a, const Reading& b) { return rank(a) < rank(b); });
    const auto list = [](const std::vector<std::string>& forms) {
        std::string out;
        for (const auto& form : forms)
            out += (out.empty() ? "" : " / ") + form;
        return out;
    };
    std::string about = "CC-CEDICT · CC BY-SA 4.0";
    if (!traditional.empty())
        about += (chinese ? " · 繁 " : " · Traditional ") + list(traditional);
    else if (!simplified.empty())
        about += (chinese ? " · 简 " : " · Simplified ") + list(simplified);
    const bool sections = readings.size() > 1;
    Items rows {Item("word", term + (sections ? "" : "  " + pinyin(readings.front().numbered)), about)
                    .withIcon(kIcon).withCopy(term)
                    .withActions({{"copy", chinese ? "复制单词" : "Copy word", "Enter"}})};
    rows.back().presentation = "word";
    constexpr std::size_t kLine = 90; // about what two lines of a row show
    for (std::size_t i = 0; i < readings.size() && i < 6; ++i) {
        const Reading& reading = readings[i];
        if (sections) {
            rows.push_back(Item("reading" + std::to_string(i), pinyin(reading.numbered)).withIcon(kIcon).invalid());
            rows.back().presentation = "heading";
        }
        std::string line;
        int lines = 0;
        for (const auto& sense : reading.senses) {
            if (!line.empty() && line.size() + sense.size() > kLine) {
                definition(rows, line, {});
                line.clear();
                if (++lines >= options.rowsPerSource)
                    break;
            }
            line += (line.empty() ? "" : "; ") + sense;
        }
        definition(rows, line, {});
        for (const auto& measure : reading.measures)
            definition(rows, measure, chinese ? "量词" : "CL");
    }
    return rows;
}

Item downloadRow(Book book, const std::string& term, bool chinese)
{
    // Downloaded size, and what the index takes on disk once built (measured on the real files).
    const std::string down = book == Book::English ? "66" : book == Book::Japanese ? "12" : "4";
    const std::string disk = book == Book::English ? "120" : book == Book::Japanese ? "150" : "22";
    // Short enough to be read whole on one line: the sizes are what the choice
    // turns on. Sources and licenses are in the plugin's README and the rows.
    const std::string install = chinese
        ? "Enter 下载（约 " + down + " MB，占用约 " + disk + " MB），之后查词不联网"
        : "Enter downloads " + down + " MB (" + disk + " MB on disk); then works offline";
    Item download("download", chinese ? std::string("下载") + source(book).name + "离线词库"
                                      : std::string("Download the offline ") + source(book).name + " dictionary", install);
    download.withIcon(kIcon).withCopy(term).withData(Json::Object {{"book", bookId(book)}, {"onlineTerm", term}})
        .withActions({{"download", chinese ? "下载词库" : "Download dictionary", "Enter"}});
    if (book == Book::English)
        download.actions.push_back({"online", chinese ? "在线查词" : "Look up online", "Ctrl+Enter"});
    return download;
}

} // namespace

const char* bookId(Book book)
{
    return book == Book::English ? "en" : book == Book::Japanese ? "ja" : "zh";
}

Book bookFromId(std::string_view id)
{
    return id == "ja" ? Book::Japanese : id == "zh" ? Book::Chinese : Book::English;
}

std::string pinyin(const std::string& numbered)
{
    static const char* const vowels[][6] = {
        {"a", "ā", "á", "ǎ", "à", "a"}, {"A", "Ā", "Á", "Ǎ", "À", "A"}, {"e", "ē", "é", "ě", "è", "e"},
        {"E", "Ē", "É", "Ě", "È", "E"}, {"i", "ī", "í", "ǐ", "ì", "i"}, {"I", "Ī", "Í", "Ǐ", "Ì", "I"},
        {"o", "ō", "ó", "ǒ", "ò", "o"}, {"O", "Ō", "Ó", "Ǒ", "Ò", "O"}, {"u", "ū", "ú", "ǔ", "ù", "u"},
        {"U", "Ū", "Ú", "Ǔ", "Ù", "U"}, {"ü", "ǖ", "ǘ", "ǚ", "ǜ", "ü"}, {"Ü", "Ǖ", "Ǘ", "Ǚ", "Ǜ", "Ü"}};
    static const char* const combining[] = {"", "Ì", "Ì", "Ì", "Ì", ""}; // tones 1-4
    std::string out;
    std::size_t at = 0;
    while (at <= numbered.size()) {
        const auto space = numbered.find(' ', at);
        std::string syllable = numbered.substr(at, space == std::string::npos ? space : space - at);
        at = space == std::string::npos ? numbered.size() + 1 : space + 1;
        for (const auto& [from, to] : {std::pair {"u:", "ü"}, std::pair {"U:", "Ü"}})
            for (auto found = syllable.find(from); found != std::string::npos; found = syllable.find(from))
                syllable.replace(found, 2, to);
        const int tone = syllable.size() > 1 && syllable.back() >= '1' && syllable.back() <= '5' ? syllable.back() - '0' : 0;
        if (tone)
            syllable.pop_back();
        if (tone >= 1 && tone <= 4) {
            // On a or e; else the o of ou; else the last vowel.
            std::size_t where = std::string::npos;
            const char* const* marked = nullptr;
            const auto take = [&](std::size_t found, const char* const* row) {
                where = found;
                marked = row;
            };
            for (int i = 0; i < 4 && !marked; ++i)
                if (const auto found = syllable.find(vowels[i][0]); found != std::string::npos)
                    take(found, vowels[i]);
            for (const char* ou : {"ou", "Ou"})
                if (const auto found = syllable.find(ou); !marked && found != std::string::npos)
                    take(found, vowels[*ou == 'o' ? 6 : 7]);
            if (!marked)
                for (const auto& row : vowels)
                    if (const auto found = syllable.rfind(row[0]); found != std::string::npos
                        && (where == std::string::npos || found > where))
                        take(found, row);
            if (marked)
                syllable.replace(where, std::string_view(marked[0]).size(), marked[tone]);
            else if (const auto nasal = syllable.find_first_of("nmNM"); nasal != std::string::npos)
                syllable.insert(nasal + 1, combining[tone]); // "ng2", "m4"
        }
        out += (out.empty() ? "" : " ") + syllable;
    }
    return out;
}

const Source& source(Book book) { return book == Book::Japanese ? kJapanese : book == Book::Chinese ? kChinese : kEnglish; }

std::filesystem::path databasePath(const std::string& root, Book book)
{
    return std::filesystem::path(winshun::wide(root))
        / (book == Book::Japanese ? L"jmdict.sqlite" : book == Book::Chinese ? L"cedict.sqlite" : L"ecdict.sqlite");
}

bool ready(const std::string& root, Book book)
{
    try {
        auto db = open(databasePath(root, book), false);
        auto statement = prepare(db.get(), "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name IN ('entries','terms','metadata')");
        return sqlite3_step(statement.get()) == SQLITE_ROW && sqlite3_column_int(statement.get(), 0) == 3;
    } catch (const std::exception&) {
        return false;
    }
}

bool japaneseQuery(const std::string& text)
{
    return hasUtf8Range(text, 0x3040, 0x30ff);
}

bool englishQuery(const std::string& text)
{
    return std::none_of(text.begin(), text.end(), [](unsigned char c) { return c >= 0x80; });
}

namespace {

// One book's rows for the word: none when it has not got it.
Items bookRows(Book book, const std::string& term, const std::string& root, bool chinese, const Options& options)
{
    const bool japanese = book == Book::Japanese;
    auto db = open(databasePath(root, book), false);
    Json tags;
    if (japanese) {
        auto metadata = prepare(db.get(), "SELECT value FROM metadata WHERE key='tags'");
        if (sqlite3_step(metadata.get()) != SQLITE_ROW)
            throw std::runtime_error("JMdict index is missing tag metadata");
        const auto parsedTags = Json::parse(column(metadata.get(), 0));
        if (!parsedTags || !parsedTags->isObject())
            throw std::runtime_error("JMdict tag metadata is invalid");
        tags = *parsedTags;
    }
    auto statement = prepare(db.get(), "SELECT DISTINCT entries.id,payload,terms.term=?1 COLLATE BINARY AS exact FROM terms JOIN entries ON entries.id=terms.entry WHERE term=?1 COLLATE NOCASE ORDER BY exact DESC,entries.id LIMIT 8");
    if (const int bound = sqlite3_bind_text(statement.get(), 1, term.c_str(), static_cast<int>(term.size()), SQLITE_TRANSIENT);
        bound != SQLITE_OK)
        throw std::runtime_error("Cannot bind dictionary lookup term: " + std::to_string(bound));
    Items rows {Item("word", term, japanese ? "JMdict · EDRDG" : "")
                    .withIcon(kIcon).withCopy(term)};
    rows.back().presentation = "word";
    bool firstEnglishEntry = true;
    bool exactEnglishMatch = false;
    std::string matchedEnglishWord;
    int result;
    while ((result = sqlite3_step(statement.get())) == SQLITE_ROW) {
        const auto entry = Json::parse(column(statement.get(), 1));
        if (!entry)
            throw std::runtime_error("Unreadable dictionary entry");
        const bool exact = japanese || sqlite3_column_int(statement.get(), 2) != 0;
        if (!japanese) {
            if (firstEnglishEntry) {
                exactEnglishMatch = exact;
                matchedEnglishWord = (*entry)["word"].toString();
                firstEnglishEntry = false;
            }
            if (exactEnglishMatch && !exact)
                continue;
            if (!exactEnglishMatch && (*entry)["word"].toString() != matchedEnglishWord)
                continue;
        }
        if (japanese) {
            japaneseRows(rows, *entry, term, tags);
        } else {
            rows[0].title = (*entry)["word"].toString();
            const std::string phonetic = phoneticText((*entry)["phonetic"].toString());
            if (!phonetic.empty())
                rows[0].title += "  " + phonetic;
            rows[0].copy = (*entry)["word"].toString();
            auto appendMeanings = [&](const std::string& raw, const std::string& label, bool enabled) {
                if (!enabled || raw.empty())
                    return;
                const std::string heading = label == "zh" ? "ECDICT · 英汉 · MIT" : "ECDICT · 英英 · MIT";
                rows.push_back(Item("source-" + label, heading).withIcon(kIcon).invalid());
                rows.back().presentation = "heading";
                rows.back().withPreview("ECDICT · MIT");
                const auto meanings = splitMeanings(raw);
                const auto displayMeaning = [&](const std::string& text, const std::string& partOfSpeech) {
                    const std::string speech = speechLabel(partOfSpeech);
                    if (speech.empty())
                        return text;
                    const std::string brackets = label == "zh" ? "【" + speech + "】 " : "[" + speech + "] ";
                    return brackets + text;
                };
                std::vector<std::string> groups;
                std::map<std::string, std::vector<std::string>> grouped;
                std::map<std::string, std::string> domains;
                for (const std::string& meaning : meanings) {
                    std::string partOfSpeech;
                    std::string text = meaning;
                    const auto space = meaning.find(' ');
                    if (space != std::string::npos && space > 0 && space <= 8 && meaning[space - 1] == '.') {
                        partOfSpeech = meaning.substr(0, space);
                        text = winshun::trim(meaning.substr(space + 1));
                    } else if (meaning.front() == '[') {
                        const auto close = meaning.find(']');
                        if (close != std::string::npos && close <= 10
                            && (close + 1 == meaning.size() || meaning[close + 1] == ' ')) {
                            partOfSpeech = speechLabel((*entry)["pos"].toString());
                            if (!domains[partOfSpeech].empty())
                                domains[partOfSpeech] += " · ";
                            domains[partOfSpeech] += meaning.substr(0, close + 1);
                            text = winshun::trim(meaning.substr(close + 1));
                        }
                    }
                    if (partOfSpeech.empty())
                        partOfSpeech = (*entry)["pos"].toString();
                    partOfSpeech = speechLabel(partOfSpeech);
                    if (!grouped.contains(partOfSpeech))
                        groups.push_back(partOfSpeech);
                    grouped[partOfSpeech].push_back(std::move(text));
                }
                std::size_t emitted = 0;
                for (const auto& partOfSpeech : groups) {
                    if (emitted >= static_cast<std::size_t>(options.rowsPerSource))
                        break;
                    const auto& senses = grouped[partOfSpeech];
                    if (label == "en") {
                        for (const auto& sense : senses) {
                            if (emitted >= static_cast<std::size_t>(options.rowsPerSource))
                                break;
                            definition(rows, displayMeaning(sense, partOfSpeech), {});
                            ++emitted;
                        }
                    } else {
                        std::string combined;
                        for (const auto& sense : senses) {
                            if (!combined.empty())
                                combined += "；";
                            combined += sense;
                        }
                        definition(rows, displayMeaning(combined, partOfSpeech), {}, domains[partOfSpeech]);
                        ++emitted;
                    }
                }
            };
            appendMeanings((*entry)["translation"].toString(), "zh", options.showChinese);
            appendMeanings((*entry)["definition"].toString(), "en", options.showEnglish);
        }
    }
    if (result != SQLITE_DONE)
        throw std::runtime_error(sqlite3_errmsg(db.get()));
    if (rows.size() == 1)
        return {};
    if (!japanese)
        rows[0].withData(Json::Object {{"onlineTerm", term}})
            .withActions({{"copy", chinese ? "复制单词" : "Copy word", "Enter"},
                {"online", chinese ? "在线查词" : "Look up online", "Ctrl+Enter"}});
    return rows;
}

} // namespace

Items lookup(const winshun::Query& query, const std::string& root, bool chinese, const Options& options)
{
    const std::string term = winshun::trim(query.text);
    if (term.empty())
        return {Item("hint", chinese ? "输入英语、中文或日语词条" : "Type an English, Chinese or Japanese word").withIcon(kIcon).invalid()};
    const bool kana = japaneseQuery(term);
    const bool han = !kana && hasUtf8Range(term, 0x3400, 0x9fff);
    if (!kana && !han && !englishQuery(term))
        return {Item("unsupported-language", chinese ? "暂不支持该语言的本地词典" : "No local dictionary is available for this language", term).withIcon(kIcon).invalid()};
    const auto notFound = [&] {
        return Item("empty", chinese ? "词库中没有这个词" : "No entry in this dictionary", term).withIcon(kIcon).invalid();
    };
    try {
        if (han) {
            // Chinese first; a Japanese word written the same under it.
            const bool installed = ready(root, Book::Chinese);
            Items rows = installed ? chineseRows(root, term, chinese, options) : Items {};
            Items japanese = ready(root, Book::Japanese) ? bookRows(Book::Japanese, term, root, chinese, options) : Items {};
            if (rows.empty()) {
                rows = std::move(japanese);
            } else if (!japanese.empty()) {
                rows.push_back(Item("japanese", chinese ? "JMdict · 日语 · EDRDG" : "JMdict · Japanese · EDRDG").withIcon(kIcon).invalid());
                rows.back().presentation = "heading";
                for (std::size_t i = 1; i < japanese.size(); ++i) {
                    japanese[i].id = "japanese" + std::to_string(i); // its own, beside the Chinese rows'
                    rows.push_back(std::move(japanese[i]));
                }
            }
            if (!installed)
                rows.push_back(downloadRow(Book::Chinese, term, chinese));
            else if (rows.empty())
                rows.push_back(notFound());
            return rows;
        }
        const Book book = kana ? Book::Japanese : Book::English;
        if (!ready(root, book))
            return {downloadRow(book, term, chinese)};
        Items rows = bookRows(book, term, root, chinese, options);
        if (!rows.empty())
            return rows;
        if (book == Book::English)
            return {Item("online", chinese ? "在线查词" : "Look up online", term)
                    .withIcon(kIcon).withData(Json::Object {{"onlineTerm", term}})
                    .withActions({{"online", chinese ? "在线查词" : "Look up online", "Ctrl+Enter"}})};
        return {notFound()};
    } catch (const std::exception& error) {
        return {Item("error", std::string(chinese ? "离线词库无法读取：" : "Cannot read the offline dictionary: ") + error.what()).withIcon(kIcon).invalid()};
    }
}

std::optional<Item> wordRow(const std::string& text, const std::string& root, bool chinese, const Options& options)
{
    // One word: an English one, or up to eight Chinese or Japanese
    // characters, a full stop after it or not.
    std::string word = winshun::trim(text);
    for (bool cut = true; cut;) {
        cut = false;
        for (const char* mark : {".", "!", "?", ",", ";", ":", "。", "！", "？", "，", "；", "："})
            if (const std::string_view ending(mark); word.ends_with(ending)) {
                word.erase(word.size() - ending.size());
                cut = true;
            }
    }
    std::size_t letters = 0, wide = 0;
    bool cjk = false;
    for (const char c : word) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte >= 0xc0)
            ++wide;
        else if (byte < 0x80 && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '\''))
            ++letters;
        else if (byte < 0x80)
            return std::nullopt; // a space, a digit, a sign: more than a word
    }
    cjk = hasUtf8Range(word, 0x3040, 0x30ff) || hasUtf8Range(word, 0x3400, 0x9fff);
    if (word.empty() || (wide > 0 && !cjk) || (cjk ? wide + letters > 8 : letters > 40))
        return std::nullopt;
    winshun::Query query;
    query.text = word;
    const Items found = lookup(query, root, chinese, options);
    if (found.empty())
        return std::nullopt;
    std::string about;
    if (found.front().presentation == "word") {
        if (const auto gap = found.front().title.find("  "); gap != std::string::npos)
            about = found.front().title.substr(gap + 2); // the reading
        const auto meaning = std::find_if(found.begin(), found.end(), [](const Item& row) { return row.presentation == "definition"; });
        if (meaning != found.end())
            about += (about.empty() ? "" : " · ") + meaning->title;
    } else if (found.front().id == "download" && (!cjk || wide <= 4)) {
        about = chinese ? "离线词典：读音和释义；第一次要下载词库" : "Offline dictionary: pronunciation and meanings; downloaded the first time";
    } else {
        return std::nullopt;
    }
    Item row("dictionary", (chinese ? "查词典：" : "Look up: ") + word, tr::cut(about, 120));
    row.withIcon(kIcon).withData(Json::Object {{"word", word}})
        .withActions({{"dictionary", chinese ? "查词典" : "Look up in the dictionary", "Enter"}});
    return row;
}

std::string onlineTerm(const winshun::Query& query)
{
    return winshun::trim(query.text);
}

Items parseOnlineResponse(const std::string& body, const std::string& term, bool chinese)
{
    const auto entries = Json::parse(body);
    if (!entries)
        return {Item("online-error", chinese ? "在线词典返回了无法读取的结果" : "The online dictionary returned an unreadable response").withIcon(kIcon).invalid()};
    return onlineRows(*entries, term, chinese);
}

Items lookupOnline(const winshun::Query& query, bool chinese, const std::atomic_bool* canceled)
{
    const std::string term = onlineTerm(query);
    if (term.empty())
        return {Item("online-hint", chinese ? "输入英语单词或短语" : "Type an English word or phrase").withIcon(kIcon).invalid()};
    if (!englishQuery(term))
        return {Item("online-language", chinese ? "在线词典目前只支持英语" : "The online dictionary currently supports English only", term).withIcon(kIcon).invalid()};
    if (term.size() > 256)
        return {Item("online-error", chinese ? "在线查词只支持不超过 256 字节的词条" : "Online lookup supports terms up to 256 bytes").withIcon(kIcon).invalid()};

    const std::string url = "https://api.dictionaryapi.dev/api/v2/entries/en/" + percentEncodedPath(term);
    const tr::Response response = tr::get(url, 8000, canceled, {});
    if (canceled && canceled->load())
        return {};
    if (response.error)
        return {Item("online-error", chinese ? "在线词典暂时无法连接" : "The online dictionary could not be reached",
            tr::networkError(response, chinese)).withIcon(kIcon).invalid()};
    if (response.status == 404)
        return {Item("online-empty", chinese ? "在线词典没有这个词" : "No online entry for this word", term).withIcon(kIcon).invalid()};
    if (response.status < 200 || response.status > 299)
        return {Item("online-error", chinese ? "在线词典请求失败" : "Online dictionary request failed",
            "HTTP " + std::to_string(response.status)).withIcon(kIcon).invalid()};
    return parseOnlineResponse(response.body, term, chinese);
}

Items withOnline(const Items& local, const Items& online, int rowsPerSource)
{
    Items result = local;
    if (online.empty())
        return result;
    if (!online.front().valid) {
        result.emplace_back("source-online", "Free Dictionary API · Wiktionary").invalid();
        result.back().presentation = "heading";
        result.push_back(online.front());
        return result;
    }
    result.push_back(online[1]);
    const std::size_t limit = static_cast<std::size_t>(std::clamp(rowsPerSource, 1, 10));
    for (std::size_t i = 2; i < online.size() && i < limit + 2; ++i)
        result.push_back(online[i]);
    return result;
}

bool importFile(Book book, const std::filesystem::path& input, const std::string& root,
    const std::atomic_bool& canceled, std::string& error)
{
    return importFile(book, input, root, canceled, error, [](std::size_t, bool, std::size_t) {});
}

bool importFile(Book book, const std::filesystem::path& input, const std::string& root,
    const std::atomic_bool& canceled, std::string& error, const Progress& progress)
{
    const auto destination = databasePath(root, book);
    const std::filesystem::path temporary(destination.wstring() + L".importing");
    TemporaryFiles cleanup {{temporary, temporary.wstring() + L"-journal"}};
    try {
        checkCanceled(canceled);
        std::filesystem::create_directories(destination.parent_path());
        std::filesystem::remove(temporary);
        {
            auto db = open(temporary, true);
            sqlite3_progress_handler(db.get(), 1000, [](void* context) {
                return static_cast<const std::atomic_bool*>(context)->load() ? 1 : 0;
            }, const_cast<std::atomic_bool*>(&canceled));
            execute(db.get(), "PRAGMA synchronous=OFF; BEGIN; CREATE TABLE entries(id INTEGER PRIMARY KEY,payload TEXT NOT NULL);"
                              "CREATE TABLE terms(term TEXT COLLATE NOCASE NOT NULL,entry INTEGER NOT NULL);"
                              "CREATE TABLE metadata(key TEXT PRIMARY KEY,value TEXT NOT NULL);");
            std::ifstream stream(input, std::ios::binary);
            if (!stream)
                throw std::runtime_error("Cannot read the dictionary source");
            Importer importer(db.get(), progress, canceled);
            if (book == Book::Japanese)
                importJapanese(stream, importer, db.get(), canceled);
            else if (book == Book::Chinese)
                importChinese(stream, importer, canceled);
            else
                importEnglish(stream, importer, canceled);
            if (stream.bad() || importer.count == 0)
                throw std::runtime_error("Dictionary source is empty or incomplete");
            execute(db.get(), "CREATE INDEX terms_lookup ON terms(term); COMMIT;");
            progress(0, true, importer.count);
        }
        checkCanceled(canceled);
        if (!::MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("Cannot publish dictionary database: " + std::to_string(::GetLastError()));
        return true;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
}

bool extractFile(const std::filesystem::path& archive, std::string_view suffix, const std::filesystem::path& output,
    const std::atomic_bool& canceled, std::string& error)
{
    try {
        std::ifstream zip(archive, std::ios::binary | std::ios::ate);
        if (!zip)
            throw std::runtime_error("Cannot read the dictionary ZIP");
        const auto size = static_cast<mz_uint64>(zip.tellg());
        mz_zip_archive reader {};
        reader.m_pIO_opaque = &zip;
        reader.m_pRead = [](void* context, mz_uint64 offset, void* buffer, size_t count) -> size_t {
            auto& input = *static_cast<std::ifstream*>(context);
            input.clear();
            input.seekg(static_cast<std::streamoff>(offset));
            input.read(static_cast<char*>(buffer), static_cast<std::streamsize>(count));
            return static_cast<size_t>(input.gcount());
        };
        if (!mz_zip_reader_init(&reader, size, 0))
            throw std::runtime_error("Cannot read the dictionary ZIP");
        const auto endZip = [](mz_zip_archive* value) { mz_zip_reader_end(value); };
        const std::unique_ptr<mz_zip_archive, decltype(endZip)> guard(&reader, endZip);
        // JMdict's release names its file after the version (jmdict-eng-3.6.2.json),
        // not after the tag the URL carries: taken by its ending.
        int index = -1;
        for (mz_uint i = 0, count = mz_zip_reader_get_num_files(&reader); i < count && index < 0; ++i) {
            if (mz_zip_reader_is_file_a_directory(&reader, i))
                continue;
            char name[512] {};
            mz_zip_reader_get_filename(&reader, i, name, sizeof name);
            if (const std::string_view view(name); view.ends_with(suffix))
                index = static_cast<int>(i);
        }
        if (index < 0)
            throw std::runtime_error("The dictionary ZIP does not hold its data file");
        std::ofstream extracted(output, std::ios::binary | std::ios::trunc);
        struct Extract { std::ofstream& file; const std::atomic_bool& canceled; } context {extracted, canceled};
        const bool ok = mz_zip_reader_extract_to_callback(&reader, static_cast<mz_uint>(index),
            [](void* opaque, mz_uint64, const void* buffer, size_t count) -> size_t {
                auto& target = *static_cast<Extract*>(opaque);
                if (target.canceled)
                    return 0;
                target.file.write(static_cast<const char*>(buffer), static_cast<std::streamsize>(count));
                return target.file.good() ? count : 0;
            }, &context, 0);
        extracted.close();
        checkCanceled(canceled);
        if (!ok || extracted.fail())
            throw std::runtime_error("Cannot extract the dictionary data");
        return true;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
}

namespace {

std::string downloadUrl(Book book)
{
    // tst_translate serves the Chinese dictionary itself.
    wchar_t test[256] {};
    if (book == Book::Chinese) {
        if (const DWORD length = ::GetEnvironmentVariableW(L"WINSHUN_TEST_CEDICT_URL", test, 256); length > 0 && length < 256)
            return winshun::utf8(std::wstring(test, length));
    }
    return source(book).url;
}

} // namespace

bool download(Book book, const std::string& root, const std::atomic_bool& canceled,
    std::string& error, const Progress& progress)
{
    const auto destination = databasePath(root, book);
    const std::filesystem::path archive(destination.wstring() + L".download");
    const std::filesystem::path extracted(destination.wstring() + L".source");
    TemporaryFiles cleanup {{archive, extracted}};
    try {
        std::filesystem::create_directories(destination.parent_path());
        std::ofstream output(archive, std::ios::binary | std::ios::trunc);
        if (!output)
            throw std::runtime_error("Cannot create dictionary download file");
        std::size_t bytes = 0;
        const auto response = tr::get(downloadUrl(book), 1800000, &canceled, [&](std::string_view chunk) {
            output.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
            bytes += chunk.size();
            progress(bytes, false, 0);
            return output.good();
        });
        output.close();
        checkCanceled(canceled);
        if (response.error || response.status != 200 || (source(book).bytes && bytes != source(book).bytes) || output.fail())
            throw std::runtime_error("Dictionary download incomplete: HTTP " + std::to_string(response.status)
                + ", error " + std::to_string(response.error));
        progress(bytes, true, 0);
        const bool zipped = book != Book::English;
        if (zipped && !extractFile(archive, book == Book::Japanese ? ".json" : ".u8", extracted, canceled, error))
            throw std::runtime_error(error);
        if (book == Book::Chinese && std::filesystem::file_size(extracted) < kLeastCedictBytes)
            throw std::runtime_error("Dictionary download incomplete");
        const bool imported = importFile(book, zipped ? extracted : archive, root, canceled, error, progress);
        if (!imported)
            throw std::runtime_error(error);
        return true;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
}

} // namespace wsplugin::dict
