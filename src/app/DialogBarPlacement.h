#pragma once

#include <algorithm>
#include <initializer_list>
#include <optional>

namespace ws::dialogbar {

enum class Side { Auto, Below, Left, Right };

// Physical pixels throughout. Where the bar's top goes under a dialog whose
// visible frame ends at `frameBottom`: `gap` below it, as far down as the
// screen goes (`screenBottom`, past the work area's `workBottom`: over a
// taskbar at the bottom, as Listary does, #362). Where the screen ends sooner
// it may come up over the dialog's bottom edge by a quarter of its height, no
// more: nothing when not even that fits (a maximised dialog with the taskbar
// hidden or elsewhere). `ask`: the line that asks a question under the bar
// counts too, down to the screen's edge as the bar itself: it is not to cover
// the dialog's own bottom, the buttons there, so the bar comes up for it by
// that quarter at most, else nothing (the bar alone is then put without it).
inline std::optional<int> barTopUnder(int frameBottom, int workBottom, int screenBottom, int gap, int bar, int ask = 0)
{
    if (frameBottom + gap + bar + ask <= workBottom)
        return frameBottom + gap;
    const int top = std::min(frameBottom + gap, screenBottom - bar - ask);
    if (top < frameBottom - bar / 4)
        return std::nullopt;
    return top;
}

struct Box {
    int left, top, right, bottom;
};

struct Taken {
    int above = 0;
    int below = 0;
    bool operator==(const Taken&) const = default;
};

// Physical pixels throughout. How far another program's strip against a
// dialog's frame reaches past it, under it or over it: the room the bar leaves
// to it (Pulse's jump bar). One apart from the dialog, beside it or wholly
// inside it takes nothing.
inline Taken takenByStrip(const Box& frame, const Box& strip, int slack)
{
    Taken taken;
    const int across = std::min(frame.right, strip.right) - std::max(frame.left, strip.left);
    if (across * 2 < strip.right - strip.left)
        return taken;
    if (strip.bottom > frame.bottom && strip.top <= frame.bottom + slack && strip.top > frame.top)
        taken.below = strip.bottom - frame.bottom;
    if (strip.top < frame.top && strip.bottom >= frame.top - slack && strip.bottom < frame.bottom)
        taken.above = frame.top - strip.top;
    return taken;
}

// What is kept of the room taken as the strip is looked for again. The most
// seen on one side stays: the strip is taken down now and then, and lags behind
// a dialog being moved. Found on the other side, the first is free again.
inline void keepTaken(Taken& kept, const Taken& now)
{
    if (now.below > 0)
        kept = {0, std::max(kept.below, now.below)};
    else if (now.above > 0)
        kept = {std::max(kept.above, now.above), 0};
}

// Whether the bar counts as fitting under the dialog (chooseSide): over a
// taskbar too (barTopUnder), unless `preferBeside` (another program's strip is
// what sends it there, and its side is free to pick): beside the dialog then,
// rather than over the taskbar's icons.
inline bool fitsUnder(int frameBottom, int workBottom, int screenBottom, int gap, int bar, bool preferBeside)
{
    if (preferBeside && frameBottom + gap + bar > workBottom)
        return false;
    return barTopUnder(frameBottom, workBottom, screenBottom, gap, bar).has_value();
}

// Where the bar's top goes beside a dialog (physical pixels): level with the
// dialog's bottom edge, where its buttons and the file name are: the shortest
// way from them, as under it. Its list opens upward from there where it has
// more room.
inline int barTopBeside(int frameBottom, int workTop, int workBottom, int bar)
{
    return std::clamp(frameBottom - bar, workTop, std::max(workTop, workBottom - bar));
}

// Whether the line that asks goes above a bar ending at `barBottom`: no room
// for its `height` below in `bottom` (the work area's, or the screen's where
// it may go over the taskbar as the bar does, barTopUnder).
inline bool askGoesAbove(int barBottom, int height, int bottom)
{
    return barBottom + height > bottom;
}

// Physical pixels throughout. Below (Auto or set) while the bar itself fits
// under the dialog (barFitsBelow: fitsUnder), its list opening upward where
// it has no room under it: the bar stays put as the dialog moves and grows
// (#362). A side set: there where it fits (sideNeeded), else below by two
// rows (belowNeeded), keeping where it is while that still fits. Otherwise the
// first that fits of below, right and left; below if none does.
inline Side chooseSide(bool barFitsBelow, int below, int left, int right, int belowNeeded, int sideNeeded,
    Side preferred, Side current)
{
    using enum Side;
    const auto fits = [&](Side side) {
        return side == Below ? below >= belowNeeded : side == Left ? left >= sideNeeded
            : side == Right ? right >= sideNeeded : false;
    };
    if ((preferred == Auto || preferred == Below) && barFitsBelow)
        return Below;
    if (preferred != Auto && fits(preferred))
        return preferred;
    if (fits(current))
        return current;
    for (Side side : {Below, Right, Left}) {
        if (fits(side))
            return side;
    }
    return Below;
}

} // namespace ws::dialogbar
