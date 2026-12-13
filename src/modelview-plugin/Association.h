#pragma once

#include <QString>

namespace ws::modelview {

// The model file types (.fbx, .obj): this viewer as their default and
// 预览模型 in their menu. Registered as the plugin starts, and taken back by
// the switch in the window if the user does not want it.
class Association {
public:
    // `exe`: the viewer's program; `classes`: the key under HKEY_CURRENT_USER
    // that holds the file types; `fileExts`: where Windows keeps a default
    // the user picked elsewhere, one key per extension (both are the test's
    // own when it gives them).
    explicit Association(QString exe, QString classes = QStringLiteral("Software\\Classes"),
        QString fileExts = QStringLiteral(
            "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts"));

    bool isSet() const; // every model extension offers this program
    // `arguments` come between the program and the file.
    bool set(const QString& arguments) const;
    void clear() const;
    // What starting does: registered and set unless another copy that is
    // still there holds it (starting never takes it from one).
    void ensure(const QString& arguments) const;

private:
    QString command(const QString& progId) const; // what an extension runs, as registered
    QString commandFor(const QString& arguments) const;

    QString m_exe;
    QString m_classes;
    QString m_fileExts;
};

} // namespace ws::modelview
