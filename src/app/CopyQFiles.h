#pragma once

#include <QByteArray>
#include <QMap>
#include <QString>
#include <QStringList>

#include <functional>
#include <vector>

// CopyQ's items as it keeps them on disk, read for the clipboard's import
// (ClipImport.h); nothing of CopyQ's is changed, and it may be running.
// A tab is one file, "copyq_tab_<the name in Base64>.dat": how many items,
// then each as a list of MIME types and their bytes (large ones in files of
// their own under items\). CopyQ's 导出 (*.cpq) holds several tabs in one.
// Its source: src/item/serialize.cpp, src/item/itemstore.cpp, the export in
// src/gui/mainwindow.cpp. Version 17.0.0 moved the tab files from
// %APPDATA%\copyq to %LOCALAPPDATA%\copyq\copyq; a portable copy keeps them
// in config\ beside the program.
namespace ws::copyq {

// Where CopyQ keeps its tabs on this computer; "" when there is no CopyQ's.
QString dataFolder();
// The first of `folders` that holds tab files.
QString dataFolderIn(const QStringList& folders);

// A folder with tab files, one tab file, or a file CopyQ exported.
bool isCopyQ(const QString& path);

// The program of a CopyQ now running whose tabs are in `folder`; "" when
// none is. A running CopyQ writes a new item to its file only minutes later
// (save_delay_ms_on_item_added, 5 minutes), so it is asked for what it has.
QString runningFor(const QString& folder);
// `program` told to export all it has now into `file` (its command
// exportData). Waits up to a minute; false when it did not.
bool exportAll(const QString& program, const QString& file);

struct Tab {
    QString name; // as CopyQ has it: "&clipboard", "工作/代码"
    int items = 0;
    qint64 changed = 0; // when its file was written, ms since the epoch; 0: not known
    bool locked = false; // encrypted with a password
    QString file; // a tab file, or
    QByteArray data; // the tab's bytes from an exported file
};

enum class Open { Ok, NotCopyQ, Password };
// The tabs at `path`, in CopyQ's own order.
Open tabs(const QString& path, std::vector<Tab>& out);

using Item = QMap<QString, QByteArray>; // MIME type -> bytes
// The tab's items, the top of its list first, each given to `take` until it
// says false. `locked` counts those encrypted by themselves, which are not
// given. False when the tab cannot be read to its end.
bool read(const Tab& tab, const std::function<bool(Item&&)>& take, int* locked = nullptr);

// A tab's name as CopyQ shows it, without the marks of its keyboard
// shortcut: "&clipboard" is clipboard, "剪贴板(&C)" is 剪贴板.
QString shownName(const QString& name);

} // namespace ws::copyq
