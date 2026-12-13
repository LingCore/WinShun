#pragma once

#include <QString>

namespace ws::modelview {

// The model file types (.fbx, .obj): this viewer as their default and
// 预览模型 in their menu. Nothing is written to Windows until the user turns
// on the switch in the window, and the same switch takes it all back. (.obj
// is a compiler's object file too: not one to take without being asked.)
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
    // What starting does, only where the switch was turned on: written again
    // when this program has moved, is started with other folders, or takes a
    // type it did not then. Never from nothing, never taken from another copy
    // that is still there.
    void refresh(const QString& arguments) const;

private:
    QString command(const QString& progId) const; // what an extension runs, as registered
    QString commandFor(const QString& arguments) const;

    QString m_exe;
    QString m_classes;
    QString m_fileExts;
};

} // namespace ws::modelview
