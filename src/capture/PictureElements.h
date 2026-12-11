#pragma once

#include <QImage>
#include <QPoint>
#include <QRect>

#include <functional>
#include <memory>
#include <vector>

class QObject;

namespace ws::capture {

// What a frozen picture shows as things of their own: buttons, bubbles,
// pictures, cards, panes, blocks of text. Read from the pixels, so it works in
// every program and asks none of them anything. That is the only way into a
// Chromium window (browsers, VS Code, Electron, many chat programs): one UI
// Automation question switches its whole accessibility mode on (UiaProbe).
//
// Three kinds of thing are looked for, all from the places where neighbouring
// pixels differ:
//  - shapes: edges that hang together (a filled button, an avatar, a picture);
//  - blocks of text: small shapes in a row, and rows close under each other;
//  - areas closed in by straight lines on all four sides (a side bar between
//    two rules, a table cell, a card whose border touches others), worked out
//    for the point asked about.
class PictureElements {
public:
    // Reads `area` of `picture` (its pixels); `dpr` is the monitor's scale,
    // which the sizes go by. Takes some tens of milliseconds for a whole screen.
    static PictureElements read(const QImage& picture, const QRect& area, double dpr);

    // The elements holding `p` (picture pixels), the innermost first, each
    // inside the next. The area read is not one of them.
    std::vector<QRect> at(QPoint p) const;

private:
    // A straight edge: at row (or column) `at`, from `from` up to `to`.
    struct Line {
        int at = 0;
        int from = 0;
        int to = 0;
    };

    int px(int logical) const;
    std::vector<QRect> linedAround(QPoint p) const;

    QRect m_area;
    double m_dpr = 1;
    std::vector<QRect> m_shapes; // all in the area's own pixels
    std::vector<QRect> m_texts;
    std::vector<Line> m_across; // level edges, by row
    std::vector<Line> m_down; // upright edges, by column
};

// `chain` (what is under the pointer, the smallest first: the window's
// controls, the window, the screen) with what the picture shows inside its
// smallest in front of it. A smallest that is a control already (a button, a
// field) stays the pick: what is drawn in it is not worth one.
std::vector<QRect> withElements(std::vector<QRect> chain, const std::vector<QRect>& elements, double dpr);

// PictureElements read in the background, each picture area once.
class ElementReader {
public:
    // `ready` is called on `context`'s thread when an area has been read.
    ElementReader(QObject* context, std::function<void()> ready);
    ~ElementReader();
    ElementReader(const ElementReader&) = delete;
    ElementReader& operator=(const ElementReader&) = delete;

    // PictureElements::at for `area` of `picture`; nothing until it has been
    // read, which the first question starts.
    std::vector<QRect> at(const QImage& picture, const QRect& area, double dpr, QPoint p);
    // The capture ended: what was read goes, and what is being read is dropped.
    void forget();

private:
    struct Shared; // with the reading threads
    std::shared_ptr<Shared> m_shared;
};

} // namespace ws::capture
