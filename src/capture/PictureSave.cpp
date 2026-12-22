#include "PictureSave.h"

#include "Geometry.h"
#include "platform/Shell.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>

#include <algorithm>
#include <vector>

using namespace Qt::StringLiterals;

namespace ws::capture {

QString choosePictureSavePath(HWND owner, const QString& title, SaveFormat defaultFormat, const QString& suggestedBaseName,
    const QString& nameFormat, QSize imageSize, const QString& sourceApp)
{
    const std::vector<shell::SaveFileFilter> filters {
        {QCoreApplication::translate("ws::capture::PictureWrite", "PNG 图片"), u"*.png"_s, u"png"_s},
        {QCoreApplication::translate("ws::capture::PictureWrite", "PDF 文档"), u"*.pdf"_s, u"pdf"_s},
        {QCoreApplication::translate("ws::capture::PictureWrite", "JPEG 图片"), u"*.jpg;*.jpeg"_s, u"jpg"_s},
        {QCoreApplication::translate("ws::capture::PictureWrite", "WebP 图片（文件小）"), u"*.webp"_s, u"webp"_s},
        {QCoreApplication::translate("ws::capture::PictureWrite", "BMP 图片"), u"*.bmp"_s, u"bmp"_s},
        {QCoreApplication::translate("ws::capture::PictureWrite", "TIFF 图片"), u"*.tif;*.tiff"_s, u"tiff"_s},
    };
    const int index = static_cast<int>(fittingFormat(defaultFormat, imageSize));
    const int clamped = std::clamp(index, 0, static_cast<int>(filters.size()) - 1);
    const QString base = suggestedBaseName.isEmpty()
        ? QFileInfo(screenshotFileName(QDateTime::currentDateTime(), {}, nameFormat, imageSize, sourceApp)).completeBaseName()
        : suggestedBaseName;
    const QString fileName = base + u'.' + filters[static_cast<std::size_t>(clamped)].extension;
    return shell::pickSaveFile(owner, title, fileName, filters, clamped);
}

} // namespace ws::capture
