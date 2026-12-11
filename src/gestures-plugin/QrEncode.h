// A QR code of some words, for 生成二维码: ISO/IEC 18004's byte mode only (the
// words' UTF-8, as phones read it), error correction M, or L where only that
// holds them. Plain C++, no windows: tests/tst_qrencode.cpp reads every size
// of it back with zxing. Not zxing's own writer, which brings tables for every
// character set with it and the dynamic C runtime this plugin does not link.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace gestures {

struct QrCode {
    int version = 0; // 1 … 40
    int size = 0; // modules a side, 17 + 4 * version
    std::vector<std::uint8_t> modules; // size * size, row by row; 1 is dark
    bool dark(int x, int y) const { return modules[static_cast<std::size_t>(y) * size + x] != 0; }
};

// The most bytes a code holds (version 40, error correction L).
inline constexpr std::size_t kQrMostBytes = 2953;

// Null for no bytes and for more than kQrMostBytes.
std::optional<QrCode> qrCode(std::string_view utf8);

// The white round a code that a reader needs, in modules.
inline constexpr int kQrQuiet = 4;

// A code as a picture, for the clipboard: black on white with its quiet zone,
// `module` pixels a module; `side` pixels square, row by row from the top,
// 0xAARRGGBB.
struct QrPicture {
    int side = 0;
    std::vector<std::uint32_t> pixels;
};
QrPicture qrPicture(const QrCode& code, int module);

} // namespace gestures
