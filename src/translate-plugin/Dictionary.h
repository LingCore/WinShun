#pragma once

#include "winshun.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string_view>

namespace wsplugin::dict {

struct Options {
    bool showChinese = true;
    bool showEnglish = true;
    bool autoOnline = false;
    int rowsPerSource = 5;
};

// Each offline dictionary has its own database file, downloaded on its own.
enum class Book { English, Japanese, Chinese };

struct Source {
    const char* name;
    const char* url;
    std::size_t bytes; // of the pinned download; 0: the file is updated in place (CC-CEDICT)
};

const Source& source(Book book);
// "en", "ja", "zh": the book a download row is for.
const char* bookId(Book book);
Book bookFromId(std::string_view id);
std::filesystem::path databasePath(const std::string& root, Book book);
bool ready(const std::string& root, Book book);
bool japaneseQuery(const std::string& text);
bool englishQuery(const std::string& text);
// CC-CEDICT's pinyin ("yin2 hang2", "lu:4") with its tones marked.
std::string pinyin(const std::string& numbered);
winshun::Items lookup(const winshun::Query& query, const std::string& root, bool chinese, const Options& options = {});
// The row under the translation of a single word: what the dictionary has of
// it, Enter looks it up there (action "dictionary", data.word). None for more
// than a word, or for one an installed dictionary does not have.
std::optional<winshun::Item> wordRow(const std::string& text, const std::string& root, bool chinese, const Options& options = {});
std::string onlineTerm(const winshun::Query& query);
winshun::Items parseOnlineResponse(const std::string& body, const std::string& term, bool chinese);
winshun::Items lookupOnline(const winshun::Query& query, bool chinese, const std::atomic_bool* canceled = nullptr);
winshun::Items withOnline(const winshun::Items& local, const winshun::Items& online, int rowsPerSource);

// The source file is ECDICT CSV, jmdict-simplified JSON or CC-CEDICT text.
// Imports are built beside the live database and published only after a
// complete transaction.
bool importFile(Book book, const std::filesystem::path& input, const std::string& root,
    const std::atomic_bool& canceled, std::string& error);
// Takes the file ending in `suffix` out of a dictionary's ZIP, whatever its
// name; the ZIP's CRC is checked on the way.
bool extractFile(const std::filesystem::path& archive, std::string_view suffix, const std::filesystem::path& output,
    const std::atomic_bool& canceled, std::string& error);
using Progress = std::function<void(std::size_t bytes, bool importing, std::size_t rows)>;
bool download(Book book, const std::string& root, const std::atomic_bool& canceled,
    std::string& error, const Progress& progress);
bool importFile(Book book, const std::filesystem::path& input, const std::string& root,
    const std::atomic_bool& canceled, std::string& error, const Progress& progress);

} // namespace wsplugin::dict
