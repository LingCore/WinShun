#pragma once

#include <QJsonObject>
#include <QStringList>

namespace ws::uifont {

// Load the bundled face once; an empty preference always returns to it.
// `freeType`: the font engine QT_QPA_PLATFORM asked for (main.cpp).
QJsonObject initialize(bool freeType = true);
// Asked for a style it has not listed (an italic, a bold sign only a font
// without a bold has), Qt opens the file of every installed font, the first
// time (addInterfaceFont, FontFile.h). Done here, on the calling thread, at a
// time nobody waits for it: 0.5 s with 600 fonts. After initialize().
void listEveryFont();
// The installed fonts, by the names Windows lists them under for this user.
QStringList families();
// The name among families() of the font `family` names, in whichever of its
// languages ("霞鹜文楷" for "LXGW WenKai" on a Chinese system); empty when no
// such font is installed.
QString listedFamily(const QString& family);
bool available(const QString& family);
// The family and weight to give a QFont for it: listedFamily and Normal as a
// rule, another name and GDI's weight where Qt has the font under one of its
// own (a font that Qt's list of the installed ones leaves out is added from
// its file first); the bundled default's when no such font is installed.
QString resolvedFamily(const QString& family);
int resolvedWeight(const QString& family);
void apply(const QString& family);

} // namespace ws::uifont
