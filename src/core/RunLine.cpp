#include "RunLine.h"

#include "Favorites.h"
#include "PathText.h"
#include "SystemCatalog.h"

#include <QDir>
#include <QFileInfo>

using namespace Qt::StringLiterals;

namespace ws::runline {

namespace {

constexpr QStringView kPathPrefix = u"winshun-command:run:";
constexpr QStringView kShellPrefix = u"shell:";

constexpr bool isSign(QChar c) noexcept
{
    return c == u'>' || c == u'＞' || c == u'》';
}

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

bool hasSign(QStringView text) noexcept
{
    const QStringView t = text.trimmed();
    return !t.isEmpty() && isSign(t[0]);
}

std::optional<QString> typed(QStringView text)
{
    const QStringView t = text.trimmed();
    if (t.isEmpty())
        return std::nullopt;
    if (isSign(t[0]))
        return t.sliced(1).trimmed().toString();
    if (t.size() > kShellPrefix.size() && t.startsWith(kShellPrefix, Qt::CaseInsensitive))
        return t.toString();
    return std::nullopt;
}

std::optional<TypedInFolder> typedInFolder(QStringView text)
{
    const QStringView t = text.trimmed();
    qsizetype sign = -1;
    for (qsizetype i = 0; i < t.size(); ++i) {
        if (isSign(t[i])) {
            sign = i;
            break;
        }
    }
    if (sign <= 0)
        return std::nullopt;
    const QStringView prefix = t.first(sign).trimmed();
    if (prefix.isEmpty() || (prefix.back() != u'\\' && prefix.back() != u'/'))
        return std::nullopt;
    const QString folder = pathtext::pathFromText(prefix.toString());
    if (folder.isEmpty())
        return std::nullopt;
    return TypedInFolder {t.sliced(sign + 1).trimmed().toString(), folder};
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

SearchResult row(const QString& line, const QString& workingDirectory)
{
    SearchResult r;
    r.name = line;
    r.path = pathOf(line);
    r.app = AppKind::Tool;
    r.target = line;
    r.workingDirectory = workingDirectory;
    r.elevatable = true;
    return r;
}

Plan plan(const QString& line, const commandlaunch::Tools& tools, const QString& workingDirectory, bool keepOpen)
{
    const QString whole = line.trimmed();
    const auto [file, arguments] = splitCommand(whole); // environment variables expanded
    if (file.isEmpty())
        return {};
    const QString base = workingDirectory.isEmpty() ? QDir::homePath() : QDir::toNativeSeparators(workingDirectory.trimmed());
    const auto inPrompt = [&] {
        // /s: exactly the outer pair of quotes is taken off, whatever the line holds.
        const QString mode = keepOpen ? u"/s /k \""_s : u"/s /c \""_s;
        if (base.startsWith(u"\\\\"_s)) {
            QString target = base;
            while (target.endsWith(u'\\'))
                target.chop(1);
            return Plan {tools.cmd, mode + u"pushd \""_s + target + u"\" & "_s + whole + u'"', true};
        }
        return Plan {tools.cmd, mode + whole + u'"', true};
    };
    if (hasScheme(file))
        return {file, {}, false};
    QString program;
    if (const QFileInfo info(file); info.isAbsolute() && info.isDir())
        return {QDir::toNativeSeparators(info.absoluteFilePath()), {}, false};
    else if (info.isAbsolute() && info.isFile())
        program = QDir::toNativeSeparators(info.absoluteFilePath());
    else
        program = commandlaunch::resolveProgram(file, base);
    if (program.isEmpty())
        return file.startsWith(u"\\\\") ? Plan {file, arguments, false} // a share: the shell's to reach
                                         : inPrompt();
    switch (commandlaunch::kindOf(program)) {
    case commandlaunch::Kind::Console:
    case commandlaunch::Kind::Batch:
        return inPrompt();
    case commandlaunch::Kind::PowerShell:
        return {tools.powershell,
            (keepOpen ? u"-NoExit"_s : u"-NoProfile -NonInteractive"_s) + u" -ExecutionPolicy Bypass -File \""_s + program + u'"'
                + (arguments.isEmpty() ? QString() : u' ' + arguments),
            true};
    case commandlaunch::Kind::Gui:
    case commandlaunch::Kind::Other:
        break;
    }
    return {program, arguments, false};
}

bool putWords(Plan& plan, const QString& words, const commandlaunch::Tools& tools)
{
    const bool wanted = plan.file.contains(u"{query}") || plan.arguments.contains(u"{query}");
    if (!wanted)
        return true;
    if (plan.file.compare(tools.cmd, Qt::CaseInsensitive) == 0 && !commandlaunch::safeForCmd(words))
        return false;
    plan.arguments = commandArguments(plan.arguments, words);
    plan.file.replace(u"{query}"_s, words);
    return true;
}

} // namespace ws::runline
