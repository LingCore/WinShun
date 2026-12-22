#pragma once

#include <QImage>
#include <QRect>

namespace ws::capture::annot {

// splitmix64's finaliser: the noise must be the same on every computer and
// with every compiler, which std::*_distribution does not promise (3.10).
constexpr quint64 mix(quint64 z)
{
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

// A whole number in [-amplitude, amplitude] for the place (a, b).
constexpr int noise(quint64 seed, int a, int b, int amplitude)
{
    const quint64 h = mix(seed ^ mix((quint64(quint32(a)) << 32) | quint32(b)));
    return int(h % quint64(2 * amplitude + 1)) - amplitude;
}

struct PictureBlur {
    // How wide a point is spread, image px (a Gaussian's sigma), for a strength from the panel (image px) on
    // a screen of `dpr`. Even the weakest hides words of the usual sizes.
    static double sigmaOf(int strength, qreal dpr);

    double sigma = 15;
    quint64 seed = 0;
    QRgb ground = 0xff808080u; // where nothing near may be read
};

// Fills `patch` (RGB32; its offset is its place in `base`) with `base` (RGB32 or ARGB32) as through frosted
// glass: colours and large shapes show, words do not (#814).
// A plain blur can be undone by trying every digit and comparing: of digits 24 px high, 3 in 4 were named at a
// sigma of 16. So each place shows another one up to sigma away, chosen by the seed, before it is spread out:
// 1 in 10, as by guessing. Flat ground stays flat, which it would not under noise. The places go by the
// picture, so that a box being resized does not make it swim.
// Read are the patch's own pixels (no colour comes in from beside it) that are in `sample` and 0 in `closed`
// (Grayscale8 or Alpha8 from sample.topLeft(); null: all).
void blurPicture(QImage& patch, const QImage& base, const QRect& sample, const QImage& closed, const PictureBlur& how);

}
