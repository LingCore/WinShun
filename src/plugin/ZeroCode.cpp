#include "ZeroCode.h"

#include "WebShortcut.h"
#include "Win32Util.h"

#include <QDir>

#include <algorithm>
#include <utility>

#include <shlobj.h>

using namespace Qt::StringLiterals;

namespace ws::plugin {

QString zeroCodeUrl(const Run& run, const QString& words)
{
    WebShortcut shortcut;
    shortcut.url = run.url;
    shortcut.home = run.home;
    if (words.isEmpty() || !shortcut.searches())
        return shortcut.homeUrl();
    return shortcut.searchUrl(words);
}

QString zeroCodePathArgument(const Run& run, const QString& path)
{
    const QString native = QDir::toNativeSeparators(path);
    if (!native.contains(u' ') || run.args.contains(u"\"%s\""_s))
        return native;
    return u'"' + native + u'"';
}

namespace {

QString expanded(const QString& path)
{
    if (!path.contains(u'%'))
        return path;
    // Older zero-code manifests name these folders below %USERPROFILE%.
    // Resolve the symbolic prefix before expanding the environment so moved
    // and OneDrive-managed folders follow the user's current Windows settings.
    const QString native = QDir::toNativeSeparators(path);
    struct KnownFolder {
        QString prefix;
        const KNOWNFOLDERID* id;
    };
    static const KnownFolder folders[] {
        {u"%USERPROFILE%\\Desktop"_s, &FOLDERID_Desktop},
        {u"%USERPROFILE%\\Documents"_s, &FOLDERID_Documents},
        {u"%USERPROFILE%\\Downloads"_s, &FOLDERID_Downloads},
        {u"%USERPROFILE%\\Pictures"_s, &FOLDERID_Pictures},
        {u"%USERPROFILE%\\Music"_s, &FOLDERID_Music},
        {u"%USERPROFILE%\\Videos"_s, &FOLDERID_Videos},
        {u"%APPDATA%\\Microsoft\\Windows\\Start Menu\\Programs\\Startup"_s, &FOLDERID_Startup},
    };
    for (const KnownFolder& folder : folders) {
        if (!native.startsWith(folder.prefix, Qt::CaseInsensitive)
            || (native.size() > folder.prefix.size() && native[folder.prefix.size()] != u'\\'))
            continue;
        // Avoid checking redirected network folders or creating missing ones.
        const QString target = QString::fromStdWString(win32::knownFolder(*folder.id));
        if (!target.isEmpty()) {
            const QString suffix = QString::fromStdWString(win32::expandEnvironment(native.mid(folder.prefix.size()).toStdWString()));
            return QDir::toNativeSeparators(QDir::cleanPath(target + suffix));
        }
        break;
    }
    return QString::fromStdWString(win32::expandEnvironment(path.toStdWString()));
}

Item base(const Command& command, const QString& locale)
{
    Item item;
    item.id = command.id;
    item.title = command.title.pick(locale);
    item.icon = parseIcon(command.icon);
    return item;
}

} // namespace

Items runZeroCode(const Command& command, const QString& text, const QString& locale)
{
    const QString words = text.trimmed();
    Items items;
    switch (command.run.kind) {
    case Run::Kind::None:
        break;
    case Run::Kind::Url: {
        Item item = base(command, locale);
        item.open.kind = Open::Kind::Url;
        item.open.target = zeroCodeUrl(command.run, words);
        if (item.title.isEmpty())
            item.title = words.isEmpty() ? displayWebUrl(item.open.target) : words;
        item.subtitle = displayWebUrl(item.open.target);
        item.copy = item.open.target;
        items.push_back(std::move(item));
        break;
    }
    case Run::Kind::Program: {
        Item item = base(command, locale);
        item.open.kind = Open::Kind::Path;
        item.open.target = QDir::toNativeSeparators(expanded(command.run.program));
        item.open.args = QString(command.run.args).replace(u"%s"_s, words);
        item.open.cwd = QDir::toNativeSeparators(expanded(command.run.cwd));
        if (item.title.isEmpty())
            item.title = QFileInfo(item.open.target).completeBaseName();
        item.subtitle = item.open.args.isEmpty() ? item.open.target : item.open.target + u' ' + item.open.args;
        items.push_back(std::move(item));
        break;
    }
    case Run::Kind::Folder: {
        Item item = base(command, locale);
        item.open.kind = Open::Kind::Path;
        item.open.target = QDir::toNativeSeparators(expanded(command.run.folder));
        if (item.title.isEmpty())
            item.title = QFileInfo(item.open.target).fileName();
        item.subtitle = item.open.target;
        item.copy = item.open.target;
        items.push_back(std::move(item));
        break;
    }
    case Run::Kind::Search: {
        Item item = base(command, locale);
        item.searchQuery = QString(command.run.query).replace(u"%s"_s, words).trimmed();
        item.searchScope = command.run.scope;
        if (item.title.isEmpty())
            item.title = item.searchQuery;
        item.subtitle = item.searchQuery;
        items.push_back(std::move(item));
        break;
    }
    case Run::Kind::Items: {
        const auto terms = words.split(u' ', Qt::SkipEmptyParts);
        const auto fallbackIcon = parseIcon(command.icon);
        for (const QJsonValue& v : command.run.items) {
            const QJsonObject row = v.toObject();
            // Avoid decoding actions, previews and icons for discarded rows.
            if (!terms.isEmpty()) {
                QString haystack = row.value(u"match"_s).toString();
                if (haystack.isEmpty())
                    haystack = row.value(u"title"_s).toString() + u'\n' + row.value(u"subtitle"_s).toString();
                if (!std::ranges::all_of(terms, [&](const QString& word) {
                        return haystack.contains(word, Qt::CaseInsensitive);
                    }))
                    continue;
            }
            Item item = parseItem(row);
            if (item.title.isEmpty())
                continue;
            if (item.icon.kind == IconSpec::Kind::None)
                item.icon = fallbackIcon;
            // A manifest is written once for every machine: %USERPROFILE%
            // and the like in a path are expanded here.
            const bool showTarget = item.open.kind == Open::Kind::Path && item.subtitle.contains(u'%')
                && item.subtitle == item.open.target;
            if (item.open.kind == Open::Kind::Path) {
                item.open.target = QDir::toNativeSeparators(expanded(item.open.target));
                item.open.cwd = QDir::toNativeSeparators(expanded(item.open.cwd));
            }
            if (showTarget)
                item.subtitle = item.open.target;
            else if (item.subtitle.contains(u'%'))
                item.subtitle = QDir::toNativeSeparators(expanded(item.subtitle));
            items.push_back(std::move(item));
            if (items.size() >= kMaxItems)
                break;
        }
        break;
    }
    }
    return items;
}

} // namespace ws::plugin
