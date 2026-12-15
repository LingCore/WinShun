#pragma once

#include "winshun.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>

namespace wsplugin::dict {

struct Options {
    bool showChinese = true;
    bool showEnglish = true;
    bool autoOnline = false;
    int rowsPerSource = 5;
};

// Each offline dictionary has its own database file, downloaded on its own.
enum class Book { English, Japanese };

struct Source {
    const char* name;
    const char* url;
    std::size_t bytes;
};

const Source& source(Book book);
std::filesystem::path databasePath(const std::string& root, Book book);
bool ready(const std::string& root, Book book);
bool japaneseQuery(const std::string& text);
bool englishQuery(const std::string& text);
winshun::Items lookup(const winshun::Query& query, const std::string& root, bool chinese, const Options& options = {});
std::string onlineTerm(const winshun::Query& query);
winshun::Items parseOnlineResponse(const std::string& body, const std::string& term, bool chinese);
winshun::Items lookupOnline(const winshun::Query& query, bool chinese, const std::atomic_bool* canceled = nullptr);
winshun::Items withOnline(const winshun::Items& local, const winshun::Items& online, int rowsPerSource);

// The source file is ECDICT CSV or jmdict-simplified JSON. Imports are built
// beside the live database and published only after a complete transaction.
bool importFile(Book book, const std::filesystem::path& input, const std::string& root,
    const std::atomic_bool& canceled, std::string& error);
// Takes the one JSON file out of the JMdict release ZIP, whatever its name.
bool extractJson(const std::filesystem::path& archive, const std::filesystem::path& json,
    const std::atomic_bool& canceled, std::string& error);
using Progress = std::function<void(std::size_t bytes, bool importing, std::size_t rows)>;
bool download(Book book, const std::string& root, const std::atomic_bool& canceled,
    std::string& error, const Progress& progress);
bool importFile(Book book, const std::filesystem::path& input, const std::string& root,
    const std::atomic_bool& canceled, std::string& error, const Progress& progress);

} // namespace wsplugin::dict
