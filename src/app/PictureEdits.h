#pragma once

#include <QImage>
#include <QJsonObject>
#include <QString>

#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

// picture_edit: a plugin lends a picture of its own data folder to the
// plugin that edits pictures (the screenshot plugin's annotation editor),
// and gets the finished picture and its project back as files, with a
// `pictureEdited` notification. Nothing passes through the clipboard or its
// history. Here: what a call may ask for, the edits under way, and the
// writing of what comes back; App wires them to the two plugins.
namespace ws::pictureedit {

// What one call asks for, every path absolute and inside the caller's data folder.
struct Request {
    QString file; // the picture as it is now (read, never changed unless it is `result` too)
    QString project; // its annotations (.wsedit) to go on from; empty: none
    QString result; // where the finished picture is written (png, jpg, jpeg or bmp); `file` unless said
    QString resultProject; // where its project is written; `project` unless said; empty: not written
};
// The call's arguments read and checked; nullopt with `error` (English, for
// the plugin's author) when they will not do.
std::optional<Request> plan(const QJsonObject& arguments, const QString& dataDir, QString* error);

// An edit under way.
struct Session {
    QString owner; // the plugin that lent the picture
    QString editor; // the plugin that edits it
    QString result;
    QString resultProject;
};
class Sessions {
public:
    // A new edit's id, told to both plugins.
    QString begin(Session session);
    // The edit `id`, if `editor` is the plugin it was given to; it is over then.
    std::optional<Session> take(const QString& id, const QString& editor);
    // The edits a plugin that ended had a part in (lent or edited), over now.
    std::vector<std::pair<QString, Session>> takeOf(const QString& plugin);
    bool empty() const { return m_sessions.empty(); }

private:
    std::unordered_map<QString, Session> m_sessions;
    quint64 m_next = 1;
};

// The finished picture written to `path` in the format its extension says
// (jpg and bmp on white: they have no transparency), the file whole or as
// it was. False with `error` when it cannot be written.
bool savePicture(const QImage& image, const QString& path, QString* error);
bool saveBytes(const QByteArray& bytes, const QString& path, QString* error);

} // namespace ws::pictureedit
