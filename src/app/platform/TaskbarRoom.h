#pragma once

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ws::taskbar {

// Where on the taskbar the user wants Win顺's search box (GitHub #271).
enum class Side {
    // Out of the icons' way as Windows lays them out: at the taskbar's left
    // end while they are centred, beside the tray while they are at the left.
    Auto,
    // Beside the tray whichever way the icons are: with centred icons too,
    // for a pointer that lives at that end of the screen.
    Tray,
};

// The stretch of a horizontal taskbar the box goes in, physical pixels, and
// the end of it the box sits at.
struct Stretch {
    bool leftOfIcons = false; // the box at the stretch's left end; else right of the icons, at its right end
    double from = 0;
    double to = 0;
};

// The stretch by what is on the taskbar `bar`: `icons` (Start, Windows'
// search, the apps; none read: the whole bar counts as free), whether they
// are `centred`, and the `obstacles` at its ends (the tray, the widgets'
// button; Start on a classic taskbar). Left of the icons only when they are
// centred and the user leaves the side to Win顺: from the taskbar's left end
// or what is there. Else right of them, up to what is there. Never between
// icons, and never the left of icons that begin at the taskbar's end. May be
// empty or inverted where there is no room: the caller fits a form into it.
constexpr Stretch stretchFor(const RECT& bar, const std::optional<RECT>& icons, bool centred, std::span<const RECT> obstacles,
    Side side) noexcept
{
    Stretch stretch {icons && centred && side == Side::Auto, static_cast<double>(bar.left), static_cast<double>(bar.right)};
    if (stretch.leftOfIcons) {
        stretch.to = icons->left;
        for (const RECT& o : obstacles) {
            if (o.right <= stretch.to)
                stretch.from = std::max<double>(stretch.from, o.right);
        }
    } else {
        stretch.from = icons ? icons->right : bar.left;
        for (const RECT& o : obstacles) {
            if (o.left >= stretch.from)
                stretch.to = std::min<double>(stretch.to, o.left);
        }
    }
    return stretch;
}

// The tray's icons by their UI Automation AutomationId: Windows' own (the ^,
// network, volume, the clock) and other programs'.
inline constexpr std::array<std::wstring_view, 2> kTrayIconIds {L"SystemTrayIcon", L"NotifyItemIcon"};

// Wider than this on the taskbar `bar` is a container across it, not an icon.
constexpr LONG widestOnBar(const RECT& bar) noexcept { return (bar.right - bar.left) * 3 / 5; }

// What Windows 11's taskbar frame (TaskbarFrame) holds, sorted one child at a
// time into what the box goes by. Which of them are the tray's differs between
// builds (26H2 puts its icons among them on some PCs), and a tray icon taken
// for one of the icons leaves no room beside them at all. So it goes by their
// names, and, whatever they are called, by where Windows' own window for the
// tray (TrayNotifyWnd) is.
class FrameContents {
public:
    // `trayWindow` is that window's rectangle on the screen, gone by only when
    // it makes sense: on the taskbar, and no wider than a container across it.
    FrameContents(const RECT& bar, const std::optional<RECT>& trayWindow)
        : m_widest(widestOnBar(bar))
    {
        if (!trayWindow)
            return;
        const LONG width = trayWindow->right - trayWindow->left;
        if (width <= 0 || width > m_widest || trayWindow->left >= bar.right || trayWindow->right <= bar.left
            || trayWindow->top >= bar.bottom || trayWindow->bottom <= bar.top)
            return;
        m_tray = trayWindow;
        m_obstacles.push_back(*m_tray); // all of it is kept off, read in it or not
    }

    // A child of the frame: its AutomationId, and where it is.
    void add(std::wstring_view id, const RECT& r)
    {
        const bool app = id.starts_with(L"Appid:"); // a program's button
        note(app ? std::wstring_view(L"app") : id, r);
        const bool trayIcon = std::ranges::find(kTrayIconIds, id) != kTrayIconIds.end();
        const LONG middle = r.left + (r.right - r.left) / 2;
        const bool inTray = m_tray && !app && middle >= m_tray->left && middle < m_tray->right;
        if (trayIcon || inTray || id == L"WidgetsButton") {
            m_obstacles.push_back(r);
            m_trayIcons += trayIcon;
        } else if (r.right - r.left <= m_widest) {
            if (!m_icons)
                m_icons = r;
            else
                m_icons = RECT {std::min(m_icons->left, r.left), std::min(m_icons->top, r.top),
                    std::max(m_icons->right, r.right), std::max(m_icons->bottom, r.bottom)};
        }
    }

    // Start, Windows' search, the apps.
    const std::optional<RECT>& icons() const noexcept { return m_icons; }
    // The widgets' button and the tray.
    const std::vector<RECT>& obstacles() const noexcept { return m_obstacles; }
    // How many of the tray's icons were among the children.
    std::size_t trayIcons() const noexcept { return m_trayIcons; }

    // For the log: the children as read, a run of one name as one entry with
    // the span it covers, and the tray's window. Programs' buttons are "app":
    // which programs they are is nobody's business.
    std::wstring text() const
    {
        const auto span = [](LONG left, LONG right) { return L' ' + std::to_wstring(left) + L'-' + std::to_wstring(right); };
        std::wstring text;
        for (const Run& run : m_runs) {
            text += text.empty() ? L"" : L", ";
            text += run.name;
            if (run.count > 1)
                text += L" x" + std::to_wstring(run.count);
            text += span(run.left, run.right);
        }
        return text + L"; tray window" + (m_tray ? span(m_tray->left, m_tray->right) : L" none");
    }

private:
    struct Run {
        std::wstring name;
        int count = 1;
        LONG left = 0;
        LONG right = 0;
    };

    void note(std::wstring_view name, const RECT& r)
    {
        if (name.empty())
            name = L"?";
        if (!m_runs.empty() && m_runs.back().name == name) {
            Run& run = m_runs.back();
            ++run.count;
            run.left = std::min(run.left, r.left);
            run.right = std::max(run.right, r.right);
        } else {
            m_runs.push_back({std::wstring(name), 1, r.left, r.right});
        }
    }

    LONG m_widest = 0;
    std::optional<RECT> m_tray;
    std::optional<RECT> m_icons;
    std::vector<RECT> m_obstacles;
    std::vector<Run> m_runs;
    std::size_t m_trayIcons = 0;
};

// The tray's icons as UI Automation gives them on a Windows 11 taskbar: among
// its frame's children, read every time, or (on some builds) outside the
// frame, found only by a slow search of the whole tree and gone by as last
// found in between. Says when that search is due, and whether a reading with
// what was found of the tray counts at all. Without it the box, kept off the
// tray by these icons alone, went over them at the taskbar's right end
// whenever one search came back empty, and stayed until the taskbar next
// moved something.
class TrayIcons {
public:
    // The search is due before reading the taskbar at `bar`: none made yet;
    // the last one failed; the taskbar moved or was resized since (the icons
    // found are where the old one had them, past a narrower one's end); or it
    // found other icons than the one before, and a second has to agree
    // before a reading settles by them.
    bool searchDue(const RECT& bar) const noexcept { return !m_searched || m_unconfirmed || !same(bar, m_bar); }

    void found(const RECT& bar, std::vector<RECT> outside)
    {
        m_unconfirmed = !m_searched || !same(bar, m_bar) || !std::ranges::equal(outside, m_outside, same);
        m_searched = true;
        m_bar = bar;
        m_outside = std::move(outside);
    }

    void failed() noexcept { m_searched = false; }

    // Those outside the frame, as last found.
    const std::vector<RECT>& outside() const noexcept { return m_outside; }

    // Whether a reading with `inFrame` of the tray's icons among the frame's
    // children counts. The tray is always there, so once any of it was read
    // on this taskbar, a reading with none caught the taskbar putting it
    // together again: not one to place the box by, and searched anew next
    // time. On a taskbar whose tray was never read, readings count as they
    // are: its icons may go by another name there.
    bool counts(std::size_t inFrame) noexcept
    {
        if (inFrame > 0 || !m_outside.empty()) {
            m_seen = true;
            return true;
        }
        if (!m_seen)
            return true;
        m_searched = false;
        return false;
    }

private:
    static constexpr bool same(const RECT& a, const RECT& b) noexcept
    {
        return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
    }

    std::vector<RECT> m_outside;
    RECT m_bar {};
    bool m_searched = false;
    bool m_unconfirmed = false;
    bool m_seen = false;
};

// The widest form the user lets the taskbar search box take, and the form it
// actually fits into. Narrower ones still where a wider one does not fit.
enum class Form { Box, Label, Icon };

struct Shape {
    Form form = Form::Box;
    double width = 0; // physical pixels
};

struct ShapeLimits {
    double fullBox = 0; // preferred box width, physical pixels
    double compactBox = 0; // narrower typing box before falling back to Label (0: none)
    double label = 0; // icon and short label (0: none)
    double button = 0; // icon-only taskbar button slot
    double buttonGap = 0; // gap reclaimed at each end by the icon-only slot
};

// The widest form a stretch `width` wide takes (no wider than the user's
// `style`, `widest`, or `maxBoxWidth` when > 0): the full box, else a compact
// typing box, else icon + label, else the icon alone.
constexpr std::optional<Shape> fitShape(double width, Form style, Form widest, const ShapeLimits& limits,
    double maxBoxWidth = 0) noexcept
{
    const auto may = [&](Form f) {
        return static_cast<int>(f) >= static_cast<int>(style) && static_cast<int>(f) >= static_cast<int>(widest);
    };
    if (may(Form::Box)) {
        const auto boxFits = [&](double w) { return w > 0 && width >= w && (maxBoxWidth <= 0 || w <= maxBoxWidth); };
        if (boxFits(limits.fullBox))
            return Shape {Form::Box, limits.fullBox};
        if (boxFits(limits.compactBox))
            return Shape {Form::Box, limits.compactBox};
    }
    if (may(Form::Label) && limits.label > 0 && width >= limits.label)
        return Shape {Form::Label, limits.label};
    if (limits.button > 0 && width + 2 * limits.buttonGap >= limits.button)
        return Shape {Form::Icon, limits.button};
    return std::nullopt;
}

// Height of the box / label pill, in physical pixels: 2/3 of the taskbar
// (32 DIPs on Windows 11's 48 DIP bar), capped at 32 DIPs so multi-row
// Windows 10 taskbars do not stretch it, and floored at 24 DIPs (within 3
// DIPs of the bar's edges) so 16 DIP icons and 14 DIP text still fit on
// Windows 10's 30 DIP small taskbar.
inline LONG boxHeight(LONG barHeight, double scale) noexcept
{
    const LONG maxH = std::lround(32.0 * scale);
    const LONG fitH = std::max<LONG>(1, barHeight - 2 * std::lround(3.0 * scale));
    const LONG minH = std::min(fitH, std::lround(24.0 * scale));
    return std::clamp<LONG>(std::lround(barHeight * 2.0 / 3.0), minH, std::min(maxH, fitH));
}

// The icon form's plate, in physical pixels: 4 DIPs off the taskbar's edges
// normally (40 DIPs on Windows 11, 32 on Windows 10's 40 DIP bar), or 2 DIPs
// on Windows 10's 30 DIP small taskbar so the plate stays 26 DIPs (16 DIP
// glyph, matching native small taskbar icons).
inline LONG buttonPlate(LONG barHeight, double scale) noexcept
{
    const double edgeDip = barHeight <= std::lround(34.0 * scale) ? 2.0 : 4.0;
    return std::max<LONG>(1, std::min<LONG>(std::lround(40.0 * scale), barHeight - 2 * std::lround(edgeDip * scale)));
}

// The icon form's glyph, in physical pixels: 24 DIPs as Windows' own, no
// more than 3/5 of a lower plate.
inline int buttonGlyph(LONG barHeight, double scale) noexcept
{
    const long full = std::lround(24.0 * scale);
    return static_cast<int>(barHeight > 0 ? std::min(full, std::lround(buttonPlate(barHeight, scale) * 0.6)) : full);
}

// Vertical position of the taskbar box's tooltip, in physical pixels: above a
// bottom taskbar, below a top taskbar (Windows 10 / classic taskbars), clamped
// onto its monitor.
constexpr LONG tooltipY(const RECT& bar, const RECT& monitor, LONG tipHeight, LONG gap) noexcept
{
    const bool atTop = bar.top + bar.bottom < monitor.top + monitor.bottom;
    const LONG y = atTop ? bar.bottom + gap : bar.top - gap - tipHeight;
    const LONG maxY = std::max(monitor.top, monitor.bottom - tipHeight);
    return std::clamp(y, monitor.top, maxY);
}

// Clamp a task button's horizontal extent to its list window when `span` has
// positive width, keeping off-screen/stale coordinates from bleeding over
// obstacles while preserving multi-page vertical overflow width.
constexpr std::optional<RECT> clampHorizontal(const RECT& item, const RECT& span) noexcept
{
    if (item.right <= item.left || item.bottom <= item.top)
        return std::nullopt;
    if (span.right <= span.left)
        return item;
    RECT clamped = item;
    clamped.left = std::max(clamped.left, span.left);
    clamped.right = std::min(clamped.right, span.right);
    if (clamped.right <= clamped.left)
        return std::nullopt;
    return clamped;
}

} // namespace ws::taskbar
