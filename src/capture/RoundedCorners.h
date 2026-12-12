#pragma once

#include <QImage>

namespace ws::capture {

// The pixel sizes of the corner button's steps (after 直角, none): the same
// four as the rectangle tool's presets.
inline constexpr int kCornerRadii[] {6, 12, 20};
inline constexpr int kMaxCornerRadius = 64;

// The radius after `radius` when the button is pressed: 0 -> 6 -> 12 -> 20 -> 0;
// a radius in between (set by something else) goes to the next step above it.
int nextCornerRadius(int radius);

// `image` with its four corners rounded by `radius` pixels (of the picture's
// own pixels, whatever the screen's scale): what lies outside the arc becomes
// transparent, with a soft edge one pixel wide (straight alpha: the colour of
// those pixels stays as it was). Where it goes without transparency, the
// corners are laid on white (JPEG, BMP, the 24-bit clipboard bitmap). A radius
// too big for the picture is cut to half of its shorter side; 0 or less, or a
// null picture, comes back as it is.
QImage roundedCorners(const QImage& image, int radius);

} // namespace ws::capture
