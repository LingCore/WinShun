#include "PictureEdits.h"

#include <QDir>
#include <QFileInfo>
#include <QPainter>
#include <QSaveFile>
#include <QUuid>

using namespace Qt::StringLiterals;

namespace ws::pictureedit {

namespace {

// `path` is absolute and inside `folder`.
bool inside(const QString& path, const QString& folder)
{
    if (path.isEmpty() || folder.isEmpty() || !QFileInfo(path).isAbsolute())
        return false;
    const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(path));
    const QString base = QDir::cleanPath(QDir::fromNativeSeparators(folder)) + u'/';
    return clean.startsWith(base, Qt::CaseInsensitive) && !clean.contains(u"/../"_s);
}

// The format a result's name asks for; empty: none this writes.
QByteArray formatOf(const QString& path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == u"png")
        return "png";
    if (suffix == u"jpg" || suffix == u"jpeg")
        return "jpg";
    if (suffix == u"bmp")
        return "bmp";
    return {};
}

bool fail(QString* error, const QString& text)
{
    if (error)
        *error = text;
    return false;
}

} // namespace

std::optional<Request> plan(const QJsonObject& arguments, const QString& dataDir, QString* error)
{
    const auto refuse = [error](const QString& text) {
        fail(error, text);
        return std::nullopt;
    };
    Request request;
    request.file = arguments.value(u"file"_s).toString();
    request.project = arguments.value(u"project"_s).toString();
    request.result = arguments.value(u"result"_s).toString();
    request.resultProject = arguments.value(u"resultProject"_s).toString();
    if (!inside(request.file, dataDir) || !QFileInfo(request.file).isFile())
        return refuse(u"file must be a picture file in the plugin's data folder"_s);
    if (!request.project.isEmpty() && (!inside(request.project, dataDir) || !QFileInfo(request.project).isFile()))
        return refuse(u"project must be a file in the plugin's data folder"_s);
    if (request.result.isEmpty())
        request.result = request.file;
    if (request.resultProject.isEmpty())
        request.resultProject = request.project;
    if (!inside(request.result, dataDir) || (!request.resultProject.isEmpty() && !inside(request.resultProject, dataDir)))
        return refuse(u"result and resultProject must be paths in the plugin's data folder"_s);
    if (formatOf(request.result).isEmpty())
        return refuse(u"result must end in .png, .jpg, .jpeg or .bmp (give result when file is another format)"_s);
    if (QDir::cleanPath(request.result).compare(QDir::cleanPath(request.resultProject), Qt::CaseInsensitive) == 0)
        return refuse(u"result and resultProject must be different files"_s);
    return request;
}

QString Sessions::begin(Session session)
{
    // Not guessable by another plugin: only the editor it was given to may finish it anyway (take).
    const QString id = u"%1-%2"_s.arg(m_next++).arg(QUuid::createUuid().toString(QUuid::Id128).left(12));
    m_sessions.emplace(id, std::move(session));
    return id;
}

std::optional<Session> Sessions::take(const QString& id, const QString& editor)
{
    const auto it = m_sessions.find(id);
    if (it == m_sessions.end() || it->second.editor != editor)
        return std::nullopt;
    Session session = std::move(it->second);
    m_sessions.erase(it);
    return session;
}

std::vector<std::pair<QString, Session>> Sessions::takeOf(const QString& plugin)
{
    std::vector<std::pair<QString, Session>> taken;
    for (auto it = m_sessions.begin(); it != m_sessions.end();) {
        if (it->second.owner == plugin || it->second.editor == plugin) {
            taken.emplace_back(it->first, std::move(it->second));
            it = m_sessions.erase(it);
        } else {
            ++it;
        }
    }
    return taken;
}

bool savePicture(const QImage& image, const QString& path, QString* error)
{
    const QByteArray format = formatOf(path);
    if (image.isNull() || format.isEmpty())
        return fail(error, u"nothing to write"_s);
    QImage out = image;
    if (format != "png" && image.hasAlphaChannel()) {
        out = QImage(image.size(), QImage::Format_RGB32);
        out.fill(Qt::white);
        QPainter painter(&out);
        painter.drawImage(0, 0, image);
    }
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return fail(error, u"the result's folder cannot be made"_s);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || !out.save(&file, format.constData(), format == "jpg" ? 92 : -1) || !file.commit())
        return fail(error, u"the result cannot be written: %1"_s.arg(file.errorString()));
    return true;
}

bool saveBytes(const QByteArray& bytes, const QString& path, QString* error)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return fail(error, u"the project's folder cannot be made"_s);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return fail(error, u"the project cannot be written: %1"_s.arg(file.errorString()));
    return true;
}

} // namespace ws::pictureedit
