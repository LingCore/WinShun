#pragma once

// The members of an archive, for the reader's answer to a kListMagic request
// (Protocol.h, ArchiveProtocol.h): zip, 7z, rar, tar and its compressed kinds,
// cab, iso, read by libarchive (src/archive-reader). Built into the reader's
// program only (the parsers of documents are tested without libarchive).

#include "Protocol.h"

#include <windows.h>

#include <cstdint>
#include <string>

namespace ws::extract {

// The list of the archive in `file` (open for reading, seekable) into
// `payload` (an ArchiveProtocol.h list), in `budgetMs` at the most; what
// became of it as Protocol.h's kListMagic says. `codePage` is for the names of
// old zip files that do not say theirs (0: the system's).
extractproto::Status listArchive(HANDLE file, std::uint32_t codePage, std::uint64_t budgetMs, std::string& payload);

} // namespace ws::extract
