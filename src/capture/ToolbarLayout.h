#pragma once

#include <QString>
#include <QStringList>

#include <algorithm>
#include <array>

// The capture toolbar's buttons: which there are, and the rows and the order
// they stand in until the settings say otherwise (GitHub #579). The toolbar
// (AnnotateToolbar.qml) and the settings' 工具条 tab (CaptureToolbarEditor.qml)
// draw them by these ids; the grip and 选择 stay where they are, before the
// first of them.
namespace ws::capture::toolbar {

inline constexpr int kRows = 2; // the row next to the selection, then the one beyond it
inline constexpr QChar kRowSeparator = u'|'; // no meaning in an INI file, typed there by hand or not

struct Button {
    QLatin1StringView id;
    int row;
    // For a button added after people had arranged theirs: an order that does
    // not name it has it after this one, in whichever row that one is.
    QLatin1StringView after {};
};

// The tools by their kind's name (annot::Kind), then the actions.
inline constexpr std::array kButtons {
    Button {QLatin1StringView("rect"), 0}, Button {QLatin1StringView("ellipse"), 0}, Button {QLatin1StringView("arrow"), 0},
    Button {QLatin1StringView("pen"), 0}, Button {QLatin1StringView("text"), 0}, Button {QLatin1StringView("number"), 0},
    Button {QLatin1StringView("mosaic"), 0}, Button {QLatin1StringView("eraser"), 0, QLatin1StringView("mosaic")},
    Button {QLatin1StringView("undo"), 0}, Button {QLatin1StringView("redo"), 0},
    Button {QLatin1StringView("round"), 0, QLatin1StringView("redo")},
    Button {QLatin1StringView("pin"), 0}, Button {QLatin1StringView("hang"), 0}, Button {QLatin1StringView("save"), 0},
    Button {QLatin1StringView("cancel"), 0}, Button {QLatin1StringView("copy"), 0},
    Button {QLatin1StringView("line"), 1}, Button {QLatin1StringView("marker"), 1}, Button {QLatin1StringView("spotlight"), 1},
    Button {QLatin1StringView("ocr"), 1}, Button {QLatin1StringView("table"), 1, QLatin1StringView("ocr")},
    Button {QLatin1StringView("formula"), 1}, Button {QLatin1StringView("translate"), 1},
    Button {QLatin1StringView("qr"), 1}, Button {QLatin1StringView("long"), 1}, Button {QLatin1StringView("record"), 1},
    Button {QLatin1StringView("delay"), 1}, Button {QLatin1StringView("cursor"), 1, QLatin1StringView("delay")},
    // 加入拼图 (#802): in the second row, the first one being full enough at a small window.
    Button {QLatin1StringView("collage"), 1, QLatin1StringView("cursor")},
    Button {QLatin1StringView("help"), 1},
};

using Rows = std::array<QStringList, kRows>;

inline Rows defaultRows()
{
    Rows rows;
    for (const Button& button : kButtons)
        rows[button.row].append(button.id);
    return rows;
}

inline QString joined(const Rows& rows)
{
    QStringList parts;
    for (const QStringList& row : rows)
        parts.append(row.join(u','));
    return parts.join(kRowSeparator);
}

// "pen,rect|ocr": the buttons of each row in their order. Read from the
// settings, which a hand may have written: ids it does not know and ones
// named twice are dropped, rows past the second go into the second, and a
// button it does not name (one added since it was written) goes after the one
// it belongs with (Button::after), else to the end of the row it stands in by
// default.
inline Rows rowsFrom(const QString& text)
{
    Rows rows;
    QStringList seen;
    const QStringList parts = text.split(kRowSeparator);
    for (qsizetype part = 0; part < parts.size(); ++part) {
        QStringList& row = rows[std::min<qsizetype>(part, kRows - 1)];
        for (const QString& word : parts[part].split(u',', Qt::SkipEmptyParts)) {
            const QString id = word.trimmed().toLower();
            const bool known = std::ranges::any_of(kButtons, [&](const Button& button) { return button.id == id; });
            if (known && !seen.contains(id)) {
                seen.append(id);
                row.append(id);
            }
        }
    }
    // In kButtons' order, so the one a button belongs with is in a row by then.
    for (const Button& button : kButtons) {
        if (seen.contains(button.id))
            continue;
        const auto row = std::ranges::find_if(rows, [&](const QStringList& ids) {
            return !button.after.isEmpty() && ids.contains(button.after);
        });
        if (row != rows.end())
            row->insert(row->indexOf(button.after) + 1, button.id);
        else
            rows[button.row].append(button.id);
    }
    return rows;
}

// Buttons that do much the same: one place on the toolbar for each family
// while 同类按钮合在一起 is on (GitHub #790).
inline constexpr QChar kFamilySeparator = u'+';
inline constexpr std::array<std::array<QLatin1StringView, 4>, 4> kFamilies {{
    {QLatin1StringView("rect"), QLatin1StringView("ellipse")},
    {QLatin1StringView("arrow"), QLatin1StringView("line")},
    {QLatin1StringView("pen"), QLatin1StringView("marker")},
    {QLatin1StringView("ocr"), QLatin1StringView("table"), QLatin1StringView("formula"), QLatin1StringView("qr")},
}};

// The rows with each family as one entry, "rect+ellipse", where the first of
// it stands, its buttons in the order the rows have them. One left off the
// toolbar is none of it; a family with one button left is that button.
inline Rows inFamilies(const Rows& rows, const QStringList& hidden)
{
    Rows out;
    QStringList placed;
    for (int row = 0; row < kRows; ++row) {
        for (const QString& id : rows[row]) {
            if (placed.contains(id))
                continue;
            const auto family = std::ranges::find_if(
                kFamilies, [&](const auto& members) { return std::ranges::find(members, id) != members.end(); });
            QStringList together;
            if (family != kFamilies.end() && !hidden.contains(id)) {
                for (const QStringList& each : rows) {
                    for (const QString& other : each) {
                        if (std::ranges::find(*family, other) != family->end() && !hidden.contains(other))
                            together.append(other);
                    }
                }
            }
            placed += together;
            out[row].append(together.isEmpty() ? id : together.join(kFamilySeparator));
        }
    }
    return out;
}

// As the settings keep it: empty for the order the toolbar has by itself, so
// that one changed in a later version reaches whoever never moved a button.
inline QString normalizedOrder(const QString& text)
{
    const Rows rows = rowsFrom(text);
    return rows == defaultRows() ? QString() : joined(rows);
}

// The buttons left off the toolbar, "redo,help": those it knows, in its own order.
inline QString normalizedHidden(const QString& text)
{
    QStringList asked;
    for (const QString& part : text.split(u',', Qt::SkipEmptyParts))
        asked.append(part.trimmed().toLower());
    QStringList kept;
    for (const Button& button : kButtons) {
        if (asked.contains(button.id))
            kept.append(button.id);
    }
    return kept.join(u',');
}

} // namespace ws::capture::toolbar
