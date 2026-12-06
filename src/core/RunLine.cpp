#include "RunLine.h"

#include "SystemCatalog.h"

#include <QDir>
#include <QFileInfo>

using namespace Qt::StringLiterals;

namespace ws::runline {

namespace {

constexpr QStringView kPathPrefix = u"winshun-command:run:";
constexpr QStringView kShellPrefix = u"shell:";

// "ms-settings:display", "https://example.com", "shell:startup": a scheme of
// two letters or more (one letter is a drive).
bool hasScheme(QStringView text) noexcept
{
    const qsizetype colon = text.indexOf(u':');
    if (colon < 2 || !text[0].isLetter())
        return false;
    for (const QChar c : text.first(colon)) {
        if (!c.isLetterOrNumber() && c != u'+' && c != u'-' && c != u'.')
            return false;
    }
    return true;
}

} // namespace

std::optional<QString> typed(QStringView text)
{
    const QStringView t = text.trimmed();
    if (t.isEmpty())
        return std::nullopt;
    if (t[0] == u'>' || t[0] == u'＞' || t[0] == u'》')
        return t.sliced(1).trimmed().toString();
    if (t.size() > kShellPrefix.size() && t.startsWith(kShellPrefix, Qt::CaseInsensitive))
        return t.toString();
    return std::nullopt;
}

QString pathOf(const QString& line)
{
    return kPathPrefix + line;
}

bool isPath(QStringView path) noexcept
{
    return path.size() > kPathPrefix.size() && path.startsWith(kPathPrefix);
}

QString lineOf(QStringView path)
{
    return isPath(path) ? path.sliced(kPathPrefix.size()).toString() : QString();
}

SearchResult row(const QString& line)
{
    SearchResult r;
    r.name = line;
    r.path = pathOf(line);
    r.app = AppKind::Tool;
    r.target = line;
    r.elevatable = true;
    return r;
}

Plan plan(const QString& line, const commandlaunch::Tools& tools)
{
    const QString whole = line.trimmed();
    const auto [file, arguments] = splitCommand(whole); // environment variables expanded
    if (file.isEmpty())
        return {};
    const auto inPrompt = [&] {
        // /s: exactly the outer pair of quotes is taken off, whatever the line holds.
        return Plan {tools.cmd, u"/s /k \""_s + whole + u'"', true};
    };
    if (hasScheme(file))
        return {file, {}, false};
    QString program;
    if (const QFileInfo info(file); info.isAbsolute() && info.isDir())
        return {QDir::toNativeSeparators(info.absoluteFilePath()), {}, false};
    else if (info.isAbsolute() && info.isFile())
        program = QDir::toNativeSeparators(info.absoluteFilePath());
    else
        program = commandlaunch::resolveProgram(file, QDir::homePath());
    if (program.isEmpty())
        return file.startsWith(u"\\\\") ? Plan {file, arguments, false} // a share: the shell's to reach
                                         : inPrompt();
    switch (commandlaunch::kindOf(program)) {
    case commandlaunch::Kind::Console:
    case commandlaunch::Kind::Batch:
        return inPrompt();
    case commandlaunch::Kind::PowerShell:
        return {tools.powershell,
            u"-NoExit -ExecutionPolicy Bypass -File \""_s + program + u'"' + (arguments.isEmpty() ? QString() : u' ' + arguments), true};
    case commandlaunch::Kind::Gui:
    case commandlaunch::Kind::Other:
        break;
    }
    return {program, arguments, false};
}

} // namespace ws::runline
