#pragma once

#include <QString>

namespace ws::modelview {

// Whether a double-click on a .fbx may open this viewer. Nothing is written
// to Windows until the user asks for it in the window, and the same switch
// takes it all back.
class Association {
public:
    // `exe`: the viewer's program; `classes`: the key under HKEY_CURRENT_USER
    // that holds the file types (a test gives one of its own).
    explicit Association(QString exe, QString classes = QStringLiteral("Software\\Classes"));

    bool isSet() const; // .fbx offers this program
    // `arguments` come between the program and the file.
    bool set(const QString& arguments) const;
    void clear() const;
    // Set before and since moved (a portable folder copied elsewhere), or
    // started with other folders now: written again. Never set from nothing,
    // never taken from another copy that is still there.
    void refresh(const QString& arguments) const;

private:
    QString command() const; // what .fbx runs, as registered
    QString commandFor(const QString& arguments) const;

    QString m_exe;
    QString m_classes;
};

} // namespace ws::modelview
