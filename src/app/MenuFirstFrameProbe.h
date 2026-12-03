#pragma once

class QQmlEngine;
class QDir;

namespace ws::preview {
// --preview-results <dir> --menu-first-frame: how long a right-click on a row
// takes to show its menu, drawn: the first time, again, and the first time
// after the launcher was hidden and shown again; with the memory the menu
// window keeps.
bool checkMenuFirstFrame(QQmlEngine* engine, const QDir& output);
}
