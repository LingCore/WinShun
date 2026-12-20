#pragma once

#include <QByteArray>
#include <QFile>
#include <QFontDatabase>
#include <QString>

#include <cstdint>
#include <cstring>
#include <span>

#include <windows.h>

namespace ws {

// A font file added to the application's fonts by its bytes: for a file
// FreeType cannot open by its path (it opens through the ANSI C runtime, so
// not in a Chinese-named folder, nor in the program's resources). The bytes
// are the file's own pages, mapped: in memory only where a glyph was read
// from, and Windows' to take back at no cost. Read into the heap instead, the
// interface font was 8.5 MB in a block of 16 for as long as the program ran.
// Returns QFontDatabase's id; -1 if the file cannot be read.
inline int addFontFromFile(const QString& path)
{
    auto* const file = new QFile(path);
    if (!file->open(QIODevice::ReadOnly)) {
        delete file;
        return -1;
    }
    if (const uchar* const mapped = file->map(0, file->size())) {
        // The file stays open and mapped as long as the font is: until the process ends.
        return QFontDatabase::addApplicationFontFromData(QByteArray::fromRawData(reinterpret_cast<const char*>(mapped), file->size()));
    }
    const QByteArray bytes = file->readAll(); // cannot be mapped (a compressed resource): a copy after all
    delete file;
    return QFontDatabase::addApplicationFontFromData(bytes);
}

// A TrueType font in memory made to say it is of another weight, for Qt's
// list of fonts only: by PANOSE's figure for it (6 medium, 7 semi-bold, 8
// bold), with no weight class. Qt lists the font under the PANOSE weight then,
// and, drawing, still sees that it is not bold and thickens it. Its style's
// name goes, or Qt would take it for the style listed before. False when it
// is no such font.
inline bool markFontWeight(std::span<uchar> font, uchar panoseWeight)
{
    const auto word = [font](std::size_t at) { return static_cast<std::uint32_t>(font[at] << 8 | font[at + 1]); };
    const auto table = [&](const char* tag, std::size_t least) -> std::span<uchar> {
        constexpr std::size_t kHeader = 12;
        constexpr std::size_t kEntry = 16;
        if (font.size() < kHeader)
            return {};
        for (std::size_t i = 0, count = word(4); i < count && kHeader + (i + 1) * kEntry <= font.size(); ++i) {
            const std::size_t entry = kHeader + i * kEntry;
            if (std::memcmp(&font[entry], tag, 4) != 0)
                continue;
            const std::size_t start = std::size_t {word(entry + 8)} << 16 | word(entry + 10);
            const std::size_t bytes = std::size_t {word(entry + 12)} << 16 | word(entry + 14);
            return bytes >= least && start <= font.size() && bytes <= font.size() - start ? font.subspan(start, bytes) : std::span<uchar> {};
        }
        return {};
    };
    const std::span<uchar> os2 = table("OS/2", 42);
    const std::span<uchar> names = table("name", 6);
    if (os2.empty() || names.empty())
        return false;
    os2[4] = os2[5] = 0; // usWeightClass
    os2[34] = panoseWeight; // panose.bWeight
    for (std::size_t i = 0, count = names[2] << 8 | names[3]; i < count && 6 + (i + 1) * 12 <= names.size(); ++i) {
        uchar* const id = &names[6 + i * 12 + 6];
        if (id[0] == 0 && (id[1] == 2 || id[1] == 17)) // the subfamily, the typographic one
            id[0] = 0x7F; // a number no name has
    }
    return true;
}

// The interface's font, of which there is one file, the regular weight: added
// as it is, and once more as medium, semi-bold and bold, which the interface
// draws from it. What is drawn is the same. But asked for a weight it has not
// listed, Qt takes the family for an alias, and to know every alias it opened
// the file of each installed font, on the GUI thread, at the first bold word of
// every start: 605 fonts, 0.5 s with all of them in memory, and 6 of the 12 s
// a start took as the computer came up (QFontDatabasePrivate::findFont,
// populateFamilyAliases). Each is the same pages of the file but for the two
// written to. `freeType`: Qt draws with FreeType; with GDI (the software
// renderer) it is the one, as GDI copies each font whole and lists them its
// own way. Returns QFontDatabase's id of the font as it is; -1 if the file
// cannot be read.
inline int addInterfaceFont(const QString& path, bool freeType)
{
    const int id = addFontFromFile(path);
    if (id < 0 || !freeType)
        return id;
    for (const uchar weight : {uchar {6}, uchar {7}, uchar {8}}) {
        auto* const file = new QFile(path);
        uchar* const mapped = file->open(QIODevice::ReadOnly) ? file->map(0, file->size(), QFileDevice::MapPrivateOption) : nullptr;
        const auto bytes = static_cast<std::size_t>(file->size());
        if (!mapped || !markFontWeight({mapped, bytes}, weight)) {
            delete file;
            break;
        }
        // Read-only from here: while it could be written to, all of it counts as memory of this program's.
        DWORD before = 0;
        ::VirtualProtect(mapped, bytes, PAGE_READONLY, &before);
        QFontDatabase::addApplicationFontFromData(QByteArray::fromRawData(reinterpret_cast<const char*>(mapped), file->size()));
    }
    return id;
}

} // namespace ws
