#include "ArchiveList.h"

#include "ArchiveProtocol.h"
#include "Lister.h"

#include <algorithm>
#include <chrono>

namespace ws::extract {

namespace {

static_assert(static_cast<int>(wsarchive::Cut::Time) == static_cast<int>(archiveproto::Cut::Time)
    && static_cast<int>(wsarchive::Cut::Count) == static_cast<int>(archiveproto::Cut::Count)
    && static_cast<int>(wsarchive::Cut::Damaged) == static_cast<int>(archiveproto::Cut::Damaged));

} // namespace

extractproto::Status listArchive(HANDLE file, std::uint32_t codePage, std::uint64_t budgetMs, std::string& payload)
{
    wsarchive::Limits limits;
    limits.maxMembers = archiveproto::kMaxMembers;
    limits.maxNameBytes = archiveproto::kMaxNameBytes;
    limits.time = std::chrono::milliseconds(std::clamp<std::uint64_t>(budgetMs, 1, 30'000));
    limits.codePage = codePage;

    std::string body;
    std::uint32_t members = 0;
    const wsarchive::Listing listing = wsarchive::list(file, limits, [&](wsarchive::Member&& member) {
        archiveproto::Member out;
        out.path = std::move(member.path);
        out.size = member.size;
        out.modified = member.modified;
        out.folder = member.folder;
        out.locked = member.locked;
        archiveproto::append(body, out);
        ++members;
    });
    switch (listing.outcome) {
    case wsarchive::Outcome::Listed:
    case wsarchive::Outcome::Partial:
        payload = archiveproto::finish(std::move(body), members, static_cast<archiveproto::Cut>(listing.cut));
        return extractproto::Status::Ok;
    case wsarchive::Outcome::Locked:
        return extractproto::Status::Encrypted;
    case wsarchive::Outcome::NotArchive:
        return extractproto::Status::Unsupported;
    case wsarchive::Outcome::Away:
    case wsarchive::Outcome::Unreadable:
        break;
    }
    return extractproto::Status::Broken;
}

} // namespace ws::extract
