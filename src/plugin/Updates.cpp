#include "Updates.h"

#include "DiagnosticLog.h"
#include "Host.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDeadlineTimer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QUrl>

#include <windows.h>

using namespace Qt::StringLiterals;

namespace ws::plugin::updates {

namespace {

bool isLink(const QString& path)
{
    const QFileInfo info(path);
    return info.isJunction() || info.isSymLink();
}

bool containsNoCase(const QStringList& list, const QString& item) { return list.contains(item, Qt::CaseInsensitive); }

// The first of `have` that `allowed` does not have, or empty.
QString firstNotIn(const QStringList& have, const QStringList& allowed)
{
    for (const QString& item : have) {
        if (!containsNoCase(allowed, item))
            return item;
    }
    return {};
}

QStringList moreThan(const QStringList& names, const QStringList& known)
{
    QStringList out;
    for (const QString& name : names) {
        if (!containsNoCase(known, name) && !containsNoCase(out, name))
            out.push_back(name);
    }
    return out;
}

bool isWebSource(const QString& source)
{
    const QString scheme = QUrl(source).scheme();
    return scheme == u"https" || scheme == u"http";
}

bool fetchedOk(const gallery::Fetched& f, qint64 maxBytes) { return f.status == 200 && f.error == 0 && f.body.size() <= maxBytes; }

QString key(const char* what, const QString& id) { return u"PluginUpdates/"_s + QLatin1StringView(what) + u'/' + id; }

void removeStage(QSettings& state, const QString& id)
{
    for (const char* what : {"Staged", "StagedFrom", "StagedDir", "StagedTries"})
        state.remove(key(what, id));
}

// A folder of ours to remove. Never a link: that would reach what it points to.
void removeFolder(const QString& dir)
{
    if (!dir.isEmpty() && QFileInfo::exists(dir) && !isLink(dir))
        QDir(dir).removeRecursively();
}

// What an interrupted install::place() left: <userDir>\.winshun-update-XXXXXX\plugin
// is the old version put aside. If the plugin's own folder is missing (or
// half there), the old one goes back; else it is the leftover of a swap that
// finished, and goes.
void repairInterruptedSwaps(const QString& userDir)
{
    const QDir user(userDir);
    // What install::remove() could not delete after moving it out of the way
    // (a file held open then): its program has had a restart to let go.
    for (const QString& name : user.entryList({u".winshun-remove-*"_s}, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot))
        removeFolder(user.filePath(name));
    for (const QString& name : user.entryList({u".winshun-update-*"_s}, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot)) {
        const QString holder = user.filePath(name);
        const QString aside = holder + u"/plugin"_s;
        if (!QFileInfo::exists(aside)) {
            removeFolder(holder); // nothing aside: an empty holder
            continue;
        }
        if (isLink(aside)) {
            qWarning().noquote() << "Plugin updates: leaving" << aside << "alone, it is a link";
            continue;
        }
        QString error;
        const std::optional<Manifest> old = Manifest::load(aside + u"/plugin.json"_s, &error);
        if (!old) {
            removeFolder(holder);
            continue;
        }
        const QString target = user.filePath(old->id);
        if (QFileInfo::exists(target + u"/plugin.json"_s)) {
            removeFolder(holder); // the new one is whole: the old is the leftover
            continue;
        }
        if (isLink(target)) {
            qWarning().noquote() << "Plugin updates: leaving" << target << "alone, it is a link";
            continue;
        }
        removeFolder(target); // half of the new one
        if (QDir().rename(aside, target)) {
            qInfo().noquote() << "Plugin updates: put back" << old->id << old->version << "after an interrupted update";
            removeFolder(holder);
        } else
            qWarning().noquote() << "Plugin updates: could not put back" << aside;
    }
}

} // namespace

Decision decide(const gallery::Item& item, const Installed& installed, const Policy& policy, const History& history, const QDateTime& now)
{
    Decision d;
    if (!installed.local.userCopy) {
        d.why = u"not installed by the user"_s;
        return d;
    }
    if (item.bundled || installed.local.bundled) {
        d.why = u"comes with WinShun"_s;
        return d;
    }
    if (!installed.manifest) {
        d.action = Action::Ask;
        d.why = u"the installed manifest cannot be read"_s;
        return d;
    }
    if (compareVersions(installed.manifest->version, item.version) >= 0) {
        d.why = u"up to date"_s;
        return d;
    }
    if (!item.minWinShun.isEmpty() && compareVersions(item.minWinShun, policy.appVersion) > 0) {
        d.action = Action::NeedsNewerApp;
        d.why = u"needs WinShun %1"_s.arg(item.minWinShun);
        return d;
    }
    // An unreviewed native plugin was confirmed when it was installed: its
    // updates come as any other's. Win顺's own ask nothing, more or not.
    d.more = moreThan(item.permissions, installed.manifest->permissions.names());
    if (!d.more.isEmpty() && !officialPluginId(item.id)) {
        d.action = Action::Ask;
        d.needsConsent = installed.enabled && !moreThan(item.permissions, installed.confirmed).isEmpty();
        d.why = u"asks for more: %1"_s.arg(d.more.join(u", "_s));
        return d;
    }
    // Never silently turn a free plugin into a paid/freemium one behind the
    // user's back: stop and let them review before updating.
    if (item.pricing.isPaid() && !installed.paid && !officialPluginId(item.id)) {
        d.action = Action::Ask;
        d.pricingChanged = true;
        d.why = u"introduces paid features"_s;
        return d;
    }
    if (!policy.automatic || policy.developerMode || installed.developerCopy) {
        d.action = Action::Ask;
        d.why = !policy.automatic ? u"automatic updates are off"_s : policy.developerMode ? u"developer mode"_s : u"a copy in development"_s;
        return d;
    }
    if (!policy.trusted) {
        d.action = Action::Ask;
        d.why = u"the list is not signed"_s;
        return d;
    }
    if (history.widened == item.version) {
        d.action = Action::Ask;
        d.why = u"its package asked for more than the list said"_s;
        return d;
    }
    if (history.failedVersion == item.version && history.failedAt.isValid() && history.failedAt.secsTo(now) < 24 * 3600) {
        d.action = Action::Ask;
        d.why = u"failed within 24 hours"_s;
        return d;
    }
    d.action = Action::Install;
    d.why = u"%1 -> %2"_s.arg(installed.manifest->version, item.version);
    return d;
}

QStringList permissionsToAllow(const Manifest& candidate, bool enabled, const QStringList& confirmed)
{
    if (!enabled || confirmed.isEmpty())
        return {};
    return install::unconfirmed(candidate, confirmed);
}

QStringList confirmedFor(const Manifest& manifest)
{
    QStringList names = manifest.permissions.names();
    if (names.isEmpty())
        names = {QStringLiteral("none")};
    return names;
}

QString widening(const Manifest& installed, const Manifest& candidate, const QStringList& confirmed, bool enabled)
{
    const Permissions& was = installed.permissions;
    const Permissions& now = candidate.permissions;
    if (const QStringList more = moreThan(now.names(), was.names()); !more.isEmpty() || (now.flags & ~was.flags) != 0)
        return u"要更多权限：%1"_s.arg(more.join(u"、"_s));
    if (const QString path = firstNotIn(now.readPaths, was.readPaths); !path.isEmpty())
        return u"要读更多的路径：%1"_s.arg(path);
    if (const QString port = firstNotIn(now.listens, was.listens); !port.isEmpty())
        return u"要开更多的端口：%1"_s.arg(port);
    if (candidate.runtime && !installed.runtime)
        return u"多了要运行的程序"_s;
    if (candidate.runtime && installed.runtime && installed.runtime->sandbox == SandboxLevel::Strict
        && candidate.runtime->sandbox == SandboxLevel::Normal)
        return u"沙箱放宽了"_s;
    if (enabled) {
        const QStringList before = install::unconfirmed(installed, confirmed);
        if (const QString name = firstNotIn(install::unconfirmed(candidate, confirmed), before); !name.isEmpty())
            return u"要你还没同意过的权限：%1"_s.arg(name);
    }
    return {};
}

QString review(const Manifest& installed, const Manifest& candidate, QStringView id, QStringView version, QStringView appVersion,
    const QStringList& confirmed, bool enabled)
{
    if (candidate.id != id)
        return u"包里的插件是 %1，不是 %2"_s.arg(candidate.id, id);
    if (candidate.version != version)
        return u"包里的版本是 %1，列表说是 %2"_s.arg(candidate.version, version);
    if (compareVersions(candidate.version, installed.version) <= 0)
        return u"包的版本 %1 不比已装的 %2 新"_s.arg(candidate.version, installed.version);
    if (!candidate.minWinShun.isEmpty() && compareVersions(candidate.minWinShun, appVersion) > 0)
        return u"要 Win顺 %1 或更新"_s.arg(candidate.minWinShun);
    if (officialPluginId(candidate.id)) // Win顺's own: whatever it asks for
        return {};
    return widening(installed, candidate, confirmed, enabled);
}

bool developerCopy(const QString& pluginDir)
{
    return isLink(pluginDir) || QFileInfo::exists(QDir(pluginDir).filePath(u".git"_s));
}

SignedList fetchSigned(const QString& source, const gallery::Fetcher& web, const QList<signing::PublicKey>& keys, bool originFirst)
{
    SignedList out;
    const QString sigSource = source + u".sig"_s;
    const auto isList = [&](const QByteArray& b) { return b.size() <= gallery::kMaxIndexBytes && gallery::parse(b, source, nullptr).has_value(); };
    const auto isSignature = [](const QByteArray& b) { return signing::parseFile(b, nullptr).has_value(); };

    if (!isWebSource(source)) {
        out.list = gallery::fetch(source, gallery::kMaxIndexBytes + 1, web, {}, isList);
        if (!fetchedOk(out.list, gallery::kMaxIndexBytes)) {
            out.list.body.clear();
            out.why = u"the list could not be fetched"_s;
            return out;
        }
        const gallery::Fetched sig = gallery::fetch(sigSource, signing::kMaxSignatureBytes + 1, web, {}, isSignature);
        if (sig.status != 200) {
            if (sig.error == ERROR_FILE_NOT_FOUND) {
                out.trusted = true;
                out.key = u"local"_s;
                out.why = u"unsigned local index trusted (WINSHUN_PLUGIN_INDEX)"_s;
            } else
                out.why = u"the signature file could not be read"_s;
            return out;
        }
        const signing::Verdict verdict = signing::verify(out.list.body, sig.body, keys);
        out.trusted = verdict.ok;
        out.key = verdict.key;
        out.why = verdict.why;
        return out;
    }

    // Fetch each source's list and signature together as a coherent pair so
    // an unreachable host is never queried twice and a stale mirror cache
    // cannot pair with another mirror's signature.
    QStringList listUrls = gallery::listSources(source);
    QStringList sigUrls = gallery::listSources(sigSource);
    if (!web || listUrls.isEmpty() || listUrls.size() != sigUrls.size()) {
        out.why = u"the list could not be fetched"_s;
        return out;
    }
    if (const qsizetype origin = listUrls.indexOf(source); originFirst && origin > 0 && sigUrls.value(origin) == sigSource) {
        listUrls.move(origin, 0);
        sigUrls.move(origin, 0);
    }

    const QString name = QUrl(source).fileName();
    QJsonArray failures;
    const auto noteFailure = [&](const QString& url, const QString& why, qint64 bytes, qint64 elapsedMs) {
        failures.append(QJsonObject {{u"from"_s, QUrl(url).host()}, {u"why"_s, why}, {u"bytes"_s, bytes}, {u"ms"_s, elapsedMs}});
    };
    const auto record = [&](qsizetype from, qint64 bytes, qint64 elapsedMs) {
        QJsonObject details {{u"file"_s, name}, {u"ok"_s, from >= 0}, {u"sources"_s, listUrls.size()}};
        if (from >= 0) {
            details.insert(u"from"_s, QUrl(listUrls[from]).host());
            details.insert(u"source"_s, from + 1);
            details.insert(u"bytes"_s, bytes);
            details.insert(u"ms"_s, elapsedMs);
        }
        if (!failures.isEmpty())
            details.insert(u"failed"_s, failures);
        diagnostics::record(u"download"_s, std::move(details));
    };

    gallery::Fetched firstValidList;
    signing::Verdict lastVerdict {false, {}, u"no signature file"_s};
    for (qsizetype i = 0; i < listUrls.size(); ++i) {
        QElapsedTimer timer;
        timer.start();
        const gallery::Fetched list = web(listUrls[i], gallery::kMaxIndexBytes + 1, {});
        if (!fetchedOk(list, gallery::kMaxIndexBytes)) {
            noteFailure(listUrls[i], u"failed: status %1, error %2"_s.arg(list.status).arg(list.error), list.body.size(), timer.elapsed());
            continue;
        }
        if (!isList(list.body)) {
            noteFailure(listUrls[i], u"gave something else (wrong size, digest or content)"_s, list.body.size(), timer.elapsed());
            continue;
        }
        if (firstValidList.body.isEmpty())
            firstValidList = list;
        const gallery::Fetched sig = web(sigUrls[i], signing::kMaxSignatureBytes + 1, {});
        if (!fetchedOk(sig, signing::kMaxSignatureBytes) || !isSignature(sig.body)) {
            noteFailure(sigUrls[i], u"signature missing or invalid (status %1, error %2)"_s.arg(sig.status).arg(sig.error),
                sig.body.size(), timer.elapsed());
            continue;
        }
        const signing::Verdict verdict = signing::verify(list.body, sig.body, keys);
        if (verdict.ok) {
            record(i, list.body.size(), timer.elapsed());
            out.list = list;
            out.trusted = true;
            out.key = verdict.key;
            return out;
        }
        lastVerdict = verdict;
        noteFailure(listUrls[i], u"signature mismatch"_s, list.body.size(), timer.elapsed());
    }
    record(-1, 0, 0);
    if (firstValidList.body.isEmpty()) {
        out.why = u"the list could not be fetched"_s;
        return out;
    }
    out.list = std::move(firstValidList);
    out.why = lastVerdict.why;
    return out;
}

void waitForExit(Host& host, const QString& id, int waitMs)
{
    const QDeadlineTimer deadline(waitMs);
    while (!deadline.hasExpired()) {
        const Host::State::Status status = host.state(id).status;
        if (status != Host::State::Status::Running && status != Host::State::Status::Starting)
            return;
        // Not the user's input: a click meanwhile would find the plugin half gone.
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 50);
    }
}

QString replace(Host& host, install::Candidate& candidate, const QString& userDir, int waitMs, const QString& asideForeignTo)
{
    if (!candidate.manifest)
        return candidate.error.isEmpty() ? u"不是可用的插件"_s : candidate.error;
    const QString id = candidate.manifest->id;
    host.stop(id); // its program, if running, lets go of its folder
    // A moment for the process to leave (shutdown is asked for, then the job ends it).
    waitForExit(host, id, waitMs);
    QString error;
    const QString placed = install::place(candidate, userDir, &error, asideForeignTo);
    install::discard(candidate);
    if (!placed.isEmpty())
        host.reload(id); // clear any crash-disabled state and restart an enabled resident plugin
    return placed.isEmpty() ? error : QString();
}

QString stageKey(const char* what, const QString& id)
{
    return key(what, id);
}

QString stageProblem(const install::Candidate& candidate)
{
    return !candidate.manifest || !candidate.archive || candidate.dir.isEmpty() ? u"没有可暂存的插件"_s : QString();
}

void removeEarlierStage(const QString& earlierDir, const QString& candidateDir)
{
    if (!earlierDir.isEmpty() && QDir::cleanPath(earlierDir).compare(QDir::cleanPath(candidateDir), Qt::CaseInsensitive) != 0)
        removeFolder(earlierDir);
}

QList<Applied> prepare(const QString& stagingRoot, const QString& userDir, QSettings& state, QStringView appVersion,
    const std::function<std::pair<bool, QStringList>(const QString& id)>& switchOf)
{
    QList<Applied> applied;
    repairInterruptedSwaps(userDir);

    state.beginGroup(u"PluginUpdates/Staged"_s);
    const QStringList ids = state.childKeys();
    state.endGroup();
    for (const QString& id : ids) {
        Applied a;
        a.id = id;
        a.version = state.value(key("Staged", id)).toString();
        a.from = state.value(key("StagedFrom", id)).toString();
        const QString dir = state.value(key("StagedDir", id)).toString();
        const auto drop = [&](const QString& why) {
            qInfo().noquote() << "Plugin updates: dropped the staged" << id << a.version << "-" << why;
            removeFolder(dir);
            removeStage(state, id);
            a.error = why;
            a.dropped = true;
        };
        QString error;
        const std::optional<Manifest> installed = Manifest::load(QDir(userDir).filePath(id + u"/plugin.json"_s), &error);
        std::optional<install::Candidate> candidate;
        if (!validPluginId(id) || dir.isEmpty())
            drop(u"the record is no good"_s);
        else if (!installed)
            drop(u"the plugin is no longer there"_s);
        else if (isLink(QDir(userDir).filePath(id)))
            drop(u"the plugin is a link"_s);
        else if (compareVersions(installed->version, a.from) != 0)
            drop(u"the installed version is %1, not %2"_s.arg(installed->version, a.from));
        else if (!(candidate = install::adopt(dir)) || !candidate->manifest)
            drop(candidate ? candidate->error : u"the staged folder is gone"_s);
        else {
            const auto [enabled, confirmed] = switchOf(id);
            if (const QString why = review(*installed, *candidate->manifest, id, a.version, appVersion, confirmed, enabled); !why.isEmpty()) {
                drop(why);
            } else if (QString placeError; install::place(*candidate, userDir, &placeError).isEmpty()) {
                // Locked (its program still running?): once more at the next start.
                const int tries = state.value(key("StagedTries", id), 0).toInt() + 1;
                if (tries >= 2)
                    drop(placeError);
                else {
                    state.setValue(key("StagedTries", id), tries);
                    a.error = placeError;
                    qWarning().noquote() << "Plugin updates: could not apply the staged" << id << a.version << "-" << placeError;
                }
            } else {
                install::discard(*candidate);
                removeStage(state, id);
                state.setValue(key("Updated", id), a.version);
                state.setValue(key("UpdatedFrom", id), a.from);
                state.setValue(key("UpdatedAt", id), QDateTime::currentDateTime());
                qInfo().noquote() << "Plugin updates: applied the staged" << id << a.from << "->" << a.version;
            }
        }
        applied.push_back(a);
    }
    state.sync();

    // Whatever the records do not name goes.
    QSet<QString> kept;
    state.beginGroup(u"PluginUpdates/StagedDir"_s);
    for (const QString& id : state.childKeys())
        kept.insert(QDir::cleanPath(state.value(id).toString()).toLower());
    state.endGroup();
    const QDir root(stagingRoot);
    for (const QString& idDir : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QDir inner(root.filePath(idDir));
        for (const QString& name : inner.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            if (!kept.contains(QDir::cleanPath(inner.filePath(name)).toLower()))
                removeFolder(inner.filePath(name));
        }
        for (const QString& file : inner.entryList(QDir::Files))
            QFile::remove(inner.filePath(file));
        if (inner.isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot))
            QDir().rmdir(inner.path());
    }
    return applied;
}

} // namespace ws::plugin::updates
