#pragma once

#include <QColor>
#include <QImage>
#include <QRect>
#include <QSize>

#include <span>
#include <vector>

// 拼图 (GitHub #802): pictures one after another, down or across, on one
// background, made into a single picture to send or keep. Pure logic, no
// window (tst_collage); the window is CollagePanel.qml (CaptureCollage).
namespace ws::capture::collage {

enum class Direction { Down, Across };
// Across the direction: going down, left / middle / right; across, top / middle / bottom.
enum class Align { Start, Middle, End };
enum class Background { White, Grey, Black, Clear };

// In the pictures' own pixels: a screenshot is not made larger or smaller.
struct Layout {
    Direction direction = Direction::Down;
    Align align = Align::Start;
    int gap = 16; // between two
    int margin = 16; // round them all
    Background background = Background::White;
    bool operator==(const Layout&) const = default;
};

inline constexpr int kMaxSpace = 200; // the most a gap or the margin is
// The longest side a whole may have (the annotation document's, as a long screenshot's).
inline constexpr int kMaxSide = 1 << 20;

// Where each picture goes in the whole, in their order, and the whole's
// size. Empty for no pictures, or a whole longer than kMaxSide.
struct Placement {
    QSize size;
    std::vector<QRect> rects;
};
Placement place(std::span<const QSize> sizes, const Layout& layout);

QColor color(Background background);

// The whole, `scale` times its size (the window's preview is smaller), the
// first picture's device pixel ratio on it. Null for no pictures, or a whole
// too large to be made (kMaxSide, or the memory for it).
QImage compose(std::span<const QImage> pictures, const Layout& layout, double scale = 1.0);

} // namespace ws::capture::collage
