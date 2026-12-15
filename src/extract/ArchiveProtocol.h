#pragma once

// What WinShunExtract.exe answers to a request to list an archive (Protocol.h,
// kListMagic: the preview of a zip, 7z, rar... shows what is in it). The
// payload of an Ok answer is a Header and `members` records, each a Record
// followed by that many bytes of its path (UTF-8, '\' between folders). The
// reader is sandboxed but the archive it reads is untrusted, so the app checks
// every length it gets back (parse). Qt-free; the app and the reader both
// include this.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ws::archiveproto {

// The most it reads: more members, or more name bytes in all, and the list
// stops there (Cut::Count). The archive search plugin has the same limits.
inline constexpr std::size_t kMaxMembers = 200'000;
inline constexpr std::size_t kMaxNameBytes = std::size_t {16} << 20;

// Why a list is not all of the archive's.
enum class Cut : std::uint8_t {
    None,
    Time, // the reader's time ran out (a large .tar.gz is read from its start)
    Count, // more members than kMaxMembers or names longer than kMaxNameBytes in all
    Damaged, // cut short or broken from there on
};

struct Member {
    std::string path; // UTF-8, '\' between folders, no leading or trailing separator
    std::uint64_t size = 0; // unpacked bytes; 0 for a folder or when the archive does not say
    std::int64_t modified = 0; // seconds since 1970, UTC; 0: unknown
    bool folder = false;
    bool locked = false; // its data needs a password
};

struct List {
    std::vector<Member> members; // in the archive's order
    Cut cut = Cut::None;
};

struct Header {
    std::uint32_t members = 0;
    std::uint32_t cut = 0; // Cut
};

struct Record {
    std::uint64_t size = 0;
    std::int64_t modified = 0;
    std::uint32_t pathBytes = 0;
    std::uint32_t flags = 0; // kFolder, kLocked
};

inline constexpr std::uint32_t kFolder = 1;
inline constexpr std::uint32_t kLocked = 2;

static_assert(sizeof(Header) == 8);
static_assert(sizeof(Record) == 24);

// The most a valid answer can be.
inline constexpr std::uint64_t kMaxPayload = sizeof(Header) + kMaxMembers * sizeof(Record) + kMaxNameBytes;

// A member at the end of `body` (what follows the Header).
inline void append(std::string& body, const Member& member)
{
    Record record;
    record.size = member.size;
    record.modified = member.modified;
    record.pathBytes = static_cast<std::uint32_t>(member.path.size());
    record.flags = (member.folder ? kFolder : 0) | (member.locked ? kLocked : 0);
    body.append(reinterpret_cast<const char*>(&record), sizeof record);
    body.append(member.path);
}

// The payload: the Header, then `body` (the appended members, `members` of them).
inline std::string finish(std::string body, std::uint32_t members, Cut cut)
{
    Header header;
    header.members = members;
    header.cut = static_cast<std::uint32_t>(cut);
    body.insert(0, reinterpret_cast<const char*>(&header), sizeof header);
    return body;
}

// The list in a payload; nothing when it is not one this program would send.
inline std::optional<List> parse(std::string_view payload)
{
    Header header;
    if (payload.size() < sizeof header)
        return std::nullopt;
    std::memcpy(&header, payload.data(), sizeof header);
    payload.remove_prefix(sizeof header);
    if (header.members > kMaxMembers || header.cut > static_cast<std::uint32_t>(Cut::Damaged))
        return std::nullopt;
    List list;
    list.cut = static_cast<Cut>(header.cut);
    list.members.reserve(header.members);
    std::size_t names = 0;
    for (std::uint32_t i = 0; i < header.members; ++i) {
        Record record;
        if (payload.size() < sizeof record)
            return std::nullopt;
        std::memcpy(&record, payload.data(), sizeof record);
        payload.remove_prefix(sizeof record);
        names += record.pathBytes;
        if (record.pathBytes > payload.size() || names > kMaxNameBytes || (record.flags & ~(kFolder | kLocked)) != 0)
            return std::nullopt;
        Member& member = list.members.emplace_back();
        member.path.assign(payload.substr(0, record.pathBytes));
        member.size = record.size;
        member.modified = record.modified;
        member.folder = (record.flags & kFolder) != 0;
        member.locked = (record.flags & kLocked) != 0;
        payload.remove_prefix(record.pathBytes);
    }
    if (!payload.empty())
        return std::nullopt;
    return list;
}

} // namespace ws::archiveproto
