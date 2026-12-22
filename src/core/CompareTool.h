#pragma once

#include <QString>
#include <QStringList>

#include <optional>

// The program that compares two texts, for two entries of the clipboard
// history (GitHub #803): the user's own, never one of ours.
namespace ws::comparetool {

struct Tool {
    QString name; // as its maker calls it: "Beyond Compare"
    QString program;
    QString options; // before the two files on its command line
};

// The one installed, the more special first: Beyond Compare, WinMerge, VS
// Code. None: not offered. A few registry values and files, on this PC only.
std::optional<Tool> installed();

// What follows the program on its command line to compare two files.
QString arguments(const Tool& tool, const QString& left, const QString& right);

// The two texts as files in a folder of their own below `folder`, named
// `leftName` and `rightName`: UTF-8 with its mark, which all of the programs
// read right. Folders of comparisons made more than an hour ago go: a program
// still open has read its own long since. Empty when they cannot be written.
QStringList writePair(const QString& folder, const QString& leftName, const QString& left, const QString& rightName,
    const QString& right);

} // namespace ws::comparetool
