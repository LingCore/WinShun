#pragma once

#include <QString>

namespace ws {

// The kind of file as Explorer names it ("Microsoft Word 文档", "文件夹"), by
// the name alone: the file is never touched. Any thread with COM.
QString fileTypeName(const QString& path, bool isDir);

} // namespace ws
