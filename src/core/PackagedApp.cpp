#include "PackagedApp.h"

#include <QDir>
#include <QFile>
#include <QXmlStreamReader>

#include <windows.h>

#include <appmodel.h>

#include <algorithm>
#include <array>
#include <string>

using namespace Qt::StringLiterals;

namespace ws {

namespace {

// "Microsoft.WindowsTerminal_8wekyb3d8bbwe"; empty when Windows finds the names wrong.
QString familyName(const PackageManifest& manifest)
{
    std::wstring name = manifest.name.toStdWString();
    std::wstring publisher = manifest.publisher.toStdWString();
    PACKAGE_ID id {};
    id.name = name.data();
    id.publisher = publisher.data();
    std::array<wchar_t, PACKAGE_FAMILY_NAME_MAX_LENGTH + 1> family {};
    UINT32 length = static_cast<UINT32>(family.size());
    if (name.empty() || publisher.empty() || ::PackageFamilyNameFromId(&id, &length, family.data()) != ERROR_SUCCESS)
        return {};
    return QString::fromWCharArray(family.data());
}

// The folder of the package a file is in: the one right below a folder that
// holds packages, on any drive. Settings alone has its own in the Windows folder.
QString packageFolder(const QString& file)
{
    for (const QString& holder : {u"\\WindowsApps\\"_s, u"\\SystemApps\\"_s}) {
        const qsizetype at = file.indexOf(holder, 0, Qt::CaseInsensitive);
        if (at < 0)
            continue;
        const qsizetype end = file.indexOf(u'\\', at + holder.size());
        return end < 0 ? QString() : file.first(end); // %LOCALAPPDATA%\Microsoft\WindowsApps\wt.exe: in none
    }
    const QString settings = u"\\ImmersiveControlPanel\\"_s;
    const qsizetype at = file.indexOf(settings, 0, Qt::CaseInsensitive);
    return at < 0 ? QString() : file.first(at + settings.size() - 1);
}

} // namespace

PackageManifest readPackageManifest(const QString& packageFolder)
{
    PackageManifest manifest;
    QFile file(packageFolder + u"\\AppxManifest.xml"_s);
    if (packageFolder.isEmpty() || !file.open(QIODevice::ReadOnly))
        return manifest;
    QXmlStreamReader xml(&file);
    while (!xml.atEnd()) {
        if (xml.readNext() != QXmlStreamReader::StartElement)
            continue;
        if (xml.name() == u"Identity" && manifest.name.isEmpty()) {
            manifest.name = xml.attributes().value(u"Name").toString();
            manifest.publisher = xml.attributes().value(u"Publisher").toString();
        } else if (xml.name() == u"Application") {
            manifest.applications.append({xml.attributes().value(u"Id").toString(),
                QDir::toNativeSeparators(xml.attributes().value(u"Executable").toString())});
        }
    }
    return manifest;
}

QString packagedProgramName(const PackageManifest& manifest, const QString& appId)
{
    const QString id = appId.mid(appId.indexOf(u'!') + 1);
    const auto app = std::ranges::find(manifest.applications, id, &PackageManifest::Application::id);
    if (app == manifest.applications.end() || !app->executable.endsWith(u".exe"_s, Qt::CaseInsensitive))
        return {};
    const QString name = app->executable.mid(app->executable.lastIndexOf(u'\\') + 1).chopped(4);
    return name.contains(u'.') ? QString() : name;
}

QStringList packagedAppIds(const QString& program)
{
    const QString file = QDir::toNativeSeparators(program);
    if (!file.endsWith(u".exe"_s, Qt::CaseInsensitive))
        return {};
    const QString folder = packageFolder(file);
    if (folder.isEmpty())
        return {};
    const PackageManifest manifest = readPackageManifest(folder);
    const QString family = familyName(manifest);
    if (family.isEmpty())
        return {};
    const QStringView relative = QStringView(file).sliced(folder.size() + 1);
    QStringList ids;
    for (const PackageManifest::Application& app : manifest.applications) {
        if (!app.id.isEmpty() && relative.compare(app.executable, Qt::CaseInsensitive) == 0)
            ids.append(family + u'!' + app.id);
    }
    return ids;
}

} // namespace ws
