#pragma once

#include <QString>
#include <QStringList>

#include <vector>

// Where chat programs keep the files somebody sent: deep in the documents
// folder, behind the account's number, so hard to find by hand. Offered for
// 最近修改 (Settings::newestFolders).
namespace ws::receivedfolders {

struct Found {
    QString name; // translated: "微信收到的文件"
    QStringList paths; // native separators, one for each account
};

// Those that are in `documents` now: each program's usual place, not one its
// user moved elsewhere. Reads the disk.
std::vector<Found> in(const QString& documents);

} // namespace ws::receivedfolders
