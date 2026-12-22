#pragma once

#include <QList>
#include <QString>
#include <QStringList>

namespace ws {

// What a package's AppxManifest.xml says of its programs.
struct PackageManifest {
    struct Application {
        QString id; // "App"
        QString executable; // from the package's folder, with backslashes: "Notepad\Notepad.exe"; may be empty
    };
    QString name; // "Microsoft.WindowsTerminal"
    QString publisher; // "CN=Microsoft Corporation, O=..."
    QList<Application> applications;
};

// Empty when the folder has no manifest that can be read.
PackageManifest readPackageManifest(const QString& packageFolder);

// The file name, without extension, of the program behind the app `appId` (an
// AppUserModelID) of a package: "WindowsTerminal" for Terminal. Empty for an app
// without one, and for a name with a dot in it ("Microsoft.Msn.Weather"), a
// namespace's and not one people type.
QString packagedProgramName(const PackageManifest& manifest, const QString& appId);

// The AppUserModelIDs of the apps `program` belongs to, a full path to an .exe in
// a package's folder; empty for any other file. Such a file may refuse to start
// as a file: only its app has the right to run it, and the folder of a version
// updated since is nobody's app any more (GitHub #818). The ids have no version
// in them, so they are the installed one's.
QStringList packagedAppIds(const QString& program);

} // namespace ws
