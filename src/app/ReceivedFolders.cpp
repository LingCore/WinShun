#include "ReceivedFolders.h"

#include <QCoreApplication>
#include <QDir>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace ws::receivedfolders {

namespace {

struct Place {
    const char* name;
    const char16_t* program; // in the documents folder; a folder for each account in it
    const char16_t* files; // in an account's
};

constexpr Place kPlaces[] {
    {QT_TRANSLATE_NOOP("ReceivedFolders", "微信收到的文件"), u"xwechat_files", u"msg/file"}, // 4.0 on
    {QT_TRANSLATE_NOOP("ReceivedFolders", "微信收到的文件"), u"WeChat Files", u"FileStorage/File"},
    {QT_TRANSLATE_NOOP("ReceivedFolders", "企业微信收到的文件"), u"WXWork", u"Cache/File"},
    {QT_TRANSLATE_NOOP("ReceivedFolders", "QQ 收到的文件"), u"Tencent Files", u"FileRecv"},
};

} // namespace

std::vector<Found> in(const QString& documents)
{
    std::vector<Found> found;
    if (documents.isEmpty())
        return found;
    for (const Place& place : kPlaces) {
        const QDir program(documents + u'/' + QString(place.program));
        for (const QString& account : program.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name)) {
            const QString files = program.filePath(account + u'/' + QString(place.files));
            if (!QDir(files).exists())
                continue;
            const QString name = QCoreApplication::translate("ReceivedFolders", place.name);
            auto known = std::ranges::find(found, name, &Found::name);
            if (known == found.end())
                known = found.insert(found.end(), {name, {}});
            known->paths.append(QDir::toNativeSeparators(files));
        }
    }
    return found;
}

} // namespace ws::receivedfolders
