#pragma once

#include <cstdint>

// WinShunExtract.exe --thumbnails <pipe>: makes the thumbnails of files by
// the handlers installed for their types, for WinShun (src/app/ThumbnailHost).
// Those handlers are other programs' code (a CAD program's, a slicer's), and
// one that crashes ends the process it runs in (GitHub #551: Siemens NX's
// ugshext.dll took WinShun down): this one, not WinShun. Thumbnails Windows
// keeps already are read in WinShun itself; nothing runs a handler there.
//
// Over one duplex pipe, overlapped at both ends: requests one after another,
// answers in any order (three made at once), by the request's id. A handler
// that crashes is answered for, if the process can still say so (Crashed,
// with where it crashed), before the process ends.
namespace ws::thumbproto {

inline constexpr std::uint32_t kRequestMagic = 0x52485457; // "WTHR"
inline constexpr std::uint32_t kAnswerMagic = 0x41485457; // "WTHA"
inline constexpr std::uint32_t kLargest = 1024; // pixels asked for, at most
inline constexpr std::uint32_t kMaxPathChars = 32767;
inline constexpr std::uint32_t kMaxSide = 8192; // what a handler gives larger than asked (BIGGERSIZEOK), at most
inline constexpr std::uint32_t kMaxModuleChars = 260;

struct Request {
    std::uint32_t magic = kRequestMagic;
    std::uint32_t id = 0; // not 0
    std::uint32_t size = 0; // its longer side, pixels: 1 to kLargest
    std::uint32_t pathChars = 0; // the path follows, UTF-16, without a terminating zero
};

enum class Status : std::uint32_t {
    None = 0, // no thumbnail: the type has no handler, or it made none
    Ok = 1, // width * height 32-bit pixels follow, the rows of the bitmap the shell gave, top first
    Crashed = 2, // the handler crashed: moduleChars UTF-16 of the module's file name follow; the process ends
};

struct Answer {
    std::uint32_t magic = kAnswerMagic;
    std::uint32_t id = 0;
    Status status = Status::None;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t code = 0; // Crashed: the exception's code
    std::uint64_t offset = 0; // Crashed: where in its module
    std::uint32_t moduleChars = 0;
    std::uint32_t reserved = 0;
};

} // namespace ws::thumbproto
