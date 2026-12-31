// Launcher's scopes: the folder typed in, the folders searched, left out and offered, the file types.
#include "Launcher.h"
#include "LauncherParts.h"
#include "Settings.h"
#include "CommandLaunch.h"
#include "Crawler.h"
#include "FilePreview.h"
#include "KeyChord.h"
#include "PathText.h"
#include "Query.h"
#include "SearchEngine.h"
#include "RunLine.h"
#include "TrayPrograms.h"
#include "Unc.h"
#include "Win32Util.h"
#include "platform/FileManagers.h"
#include "platform/IniStore.h"
#include "platform/Shell.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QVarLengthArray>

#include <windows.h>

#include <algorithm>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace launcherparts;

namespace {

constexpr qsizetype kShownExtensions = 3; // named in the search box and the status line

} // namespace

void Launcher::setScope(Scope scope)
{
    m_keywordFrom.reset(); // chosen: the box stays there, a command typed or not
    const bool hadPrefix = clearQueryPrefix();
    if (scope == Content && !m_contentEnabled)
        scope = All; // a plugin's row may still ask for it
    if (scope == Apps && !appsTab())
        scope = All;
    m_appsLeft = false; // chosen: nothing to come back to
    // Back in 文件: as it was left (文件夹, or the kind chosen kept meanwhile).
    if (scope == Files && m_scope != Folders && m_foldersChosen)
        scope = Folders;
    if (scope == m_scope) {
        if (hadPrefix)
            search();
        return;
    }
    // A different search scope must not carry a preview of its
    // old results over the new controls (#186).
    const bool intoDetails = m_panel && scope == Content && m_contentPane && m_contentPane->opened();
    if ((m_panelPreviewOpen || (m_preview && m_preview->isOpen())) && !intoDetails) {
        closePreview();
        m_previewResume = false;
        m_previewHandedOver = false;
    }
    m_scope = scope;
    if ((scope == Files || scope == Folders) && m_foldersChosen != (scope == Folders)) {
        m_foldersChosen = scope == Folders;
        emit fileChoiceChanged();
    }
    emit scopeChanged();
    m_results.setSelection({});
    m_held.reset();
    m_chosenPath.clear(); // another list: its first row, as typing gives (GitHub #361)
    m_results.setStartPath({});
    m_tabHeld = false;
    refreshKeyHints(); // Tab: through the kinds in 文件
    if (scope == Content && m_autoPanelForContent && !m_panel && !m_folderSearch && !m_inTaskbarBox
        && m_window && m_window->isVisible())
        emit panelToggleRequested();
    // Keep the old rows until the new results replace them: clearing first
    // collapses the window and then grows it back (flicker).
    search();
}

void Launcher::chooseScope(Scope scope)
{
    setScope(scope);
    rememberScope();
}

void Launcher::rememberScope() const
{
    if (m_stateFile.isEmpty())
        return;
    // By its tab: 文件夹 is under 文件 (which of the two, the strip's choice keeps: Search/FileType).
    const QString tab = m_scope == Content ? u"content"_s : m_scope == Apps ? u"apps"_s : m_scope == All ? u"all"_s : u"files"_s;
    ini::Store::of(m_stateFile).setValue(u"Search/Scope"_s, tab);
}

void Launcher::restoreScope()
{
    if (m_stateFile.isEmpty())
        return;
    const QString tab = ini::Store::of(m_stateFile).value(u"Search/Scope"_s).toString();
    m_keywordFrom.reset();
    Scope scope = All;
    if (tab == u"content" && m_contentEnabled)
        scope = Content;
    else if (tab == u"apps" && appsTab())
        scope = Apps;
    else if (tab == u"files" && !(m_mergeFileScope && m_fileType < 0 && !m_foldersChosen)) // as setMergeFileScope has it
        scope = m_foldersChosen ? Folders : Files;
    if (scope == m_scope)
        return;
    // Not through setScope: nothing is searched before the first showing,
    // which searches itself (handleShown), as after startOver.
    m_scope = scope;
    emit scopeChanged();
    refreshKeyHints();
}

void Launcher::setChosenFolders(bool only, const QStringList& folders, bool noteDismissed)
{
    const bool changed = only != m_foldersOnly || folders != m_chosenFolders || noteDismissed != m_folderNoteDismissed;
    m_foldersOnly = only;
    m_chosenFolders = folders;
    m_folderNoteDismissed = noteDismissed;
    m_outsideKnown = false;
    if (changed && m_window && m_window->isVisible())
        refreshStatus(); // a folder just added is indexed: its note goes
}

void Launcher::setExcludedFolders(const QStringList& paths, const QStringList& names, bool everythingCompat,
    const std::optional<QStringList>& selectedDrives, const OwnFolders& own)
{
    if (paths == m_excludedPathsRaw && names == m_excludedNamesRaw && everythingCompat == m_everythingCompat
        && selectedDrives == m_selectedDrives && own == m_ownFolders)
        return;
    const bool compatChanged = everythingCompat != m_everythingCompat;
    m_excludedPathsRaw = paths;
    m_excludedNamesRaw = names;
    m_everythingCompat = everythingCompat;
    m_selectedDrives = selectedDrives;
    m_ownFolders = own;
    m_outsideKnown = false;

    CrawlRules rules;
    for (const QString& p : paths) {
        if (p.trimmed().isEmpty())
            continue;
        if (std::wstring key = Settings::excludedCompareKey(p); !key.empty())
            rules.excludedPaths.push_back(std::move(key));
    }
    for (const QString& n : names) {
        const QString trimmed = n.trimmed();
        if (!trimmed.isEmpty())
            rules.excludedNames.push_back(QDir::toNativeSeparators(trimmed).toStdWString());
    }
    m_excludedCrawler = !rules.excludedPaths.empty() || !rules.excludedNames.empty()
        ? std::make_unique<Crawler>(rules)
        : nullptr;

    const auto atOrUnder = [](std::wstring_view path, std::wstring_view dir) {
        return !dir.empty() && path.size() >= dir.size() && (path.size() == dir.size() || path[dir.size()] == L'\\')
            && win32::equalsIgnoreCase(path.substr(0, dir.size()), dir);
    };
    const std::wstring windir = Settings::excludedCompareKey(u"%WINDIR%"_s);
    const std::wstring winSxs = Settings::excludedCompareKey(u"%WINDIR%\\WinSxS"_s);
    const std::wstring winRe = Settings::excludedCompareKey(u"%SystemDrive%\\$WinREAgent"_s);

    struct Candidate {
        ExcludedFolder entry;
        std::wstring wide;
    };
    std::vector<Candidate> candidates;
    candidates.reserve(static_cast<std::size_t>(paths.size()) + 1);
    // Only a folder of a local disk can be walked (`ownPriority`: 0 means by
    // where it lies).
    const auto consider = [&](const QString& trimmed, std::wstring norm, int ownPriority) {
        if (norm.size() < 3 || norm[1] != L':' || norm[2] != L'\\' || norm.find(L'%') != std::wstring::npos
            || unc::isUnc(norm))
            return;
        const int priority = ownPriority                                        ? ownPriority
                           : atOrUnder(norm, winSxs)                             ? 2
                           : (atOrUnder(norm, windir) || atOrUnder(norm, winRe)) ? 1
                                                                                 : 0;
        const QString qpath = QString::fromStdWString(norm);
        const bool bareEnvVar = trimmed.size() >= 3 && trimmed.front() == u'%' && trimmed.back() == u'%'
            && trimmed.indexOf(u'%', 1) == trimmed.size() - 1;
        const QString label = bareEnvVar ? trimmed : folderLabel(qpath);
        candidates.push_back({ExcludedFolder {trimmed, qpath, label, priority}, std::move(norm)});
    };
    for (const QString& raw : paths) {
        if (const QString trimmed = raw.trimmed(); !trimmed.isEmpty())
            consider(trimmed, Settings::excludedCompareKey(trimmed), 0);
    }
    // Win顺's data folder is left out as much as those: offered with them.
    consider(QString::fromStdWString(own.data), own.data, ExcludedFolder::kOwnPriority);
    m_excludedFolders.clear();
    m_excludedFolders.reserve(candidates.size());
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const std::wstring& path = candidates[i].wide;
        const bool duplicate = std::any_of(candidates.begin(), candidates.begin() + static_cast<std::ptrdiff_t>(i),
            [&](const Candidate& prev) { return win32::equalsIgnoreCase(prev.wide, path); });
        const bool nested = std::ranges::any_of(candidates, [&](const Candidate& other) {
            return other.wide.size() < path.size() && atOrUnder(path, other.wide);
        });
        if (!duplicate && !nested)
            m_excludedFolders.push_back(std::move(candidates[i].entry));
    }
    std::ranges::stable_sort(m_excludedFolders, {}, &ExcludedFolder::priority);

    if (m_window && m_window->isVisible()) {
        if (compatChanged)
            search();
        else
            refreshStatus();
    }
}

void Launcher::noteSearchHere(const QString& folder)
{
    m_hereFolder = folder;
    m_hereSeen = false;
}

void Launcher::setTypingFolder(const QString& prefix)
{
    const QString folder = pathtext::pathFromText(prefix);
    if (prefix.isEmpty() || folder.isEmpty()) {
        if (m_typingPrefix.isEmpty())
            return;
        m_typingPrefix.clear();
        m_typingFolder.clear();
        emit typingFolderChanged();
        return;
    }
    m_typingPrefix = prefix;
    m_typingFolder = folder;
    m_typingOnly = m_typingOnlyDefault; // as set, each time; switched, for this time only
    m_typingLevel = m_typingOnly && m_typingLevelDefault;
    emit typingFolderChanged();
    // The words after it, if any are typed already, are looked for anew.
    if (!typingWords().isEmpty() && m_window && m_window->isVisible())
        search();
}

void Launcher::awaitTyping(const QString& text)
{
    m_awaitedText = text.trimmed();
    setTypingAwaited(true);
}

void Launcher::setTypingAwaited(bool awaited)
{
    if (m_typingAwaited == awaited)
        return;
    m_typingAwaited = awaited;
    emit typingAwaitedChanged();
}

void Launcher::setFolderSearch(bool enabled)
{
    if (m_folderSearch == enabled)
        return;
    m_folderSearch = enabled;
    if (!m_window || !m_window->isVisible())
        m_shownStale = true;
    emit folderSearchChanged();
    appsTabMoved();
}

void Launcher::setFolderTyping(const QString& how)
{
    m_typingLevelDefault = how == u"level";
    m_typingOnlyDefault = m_typingLevelDefault || how == u"only";
}

QString Launcher::typingFolder() const
{
    return m_typingPrefix.isEmpty() ? QString() : folderLabel(m_typingFolder);
}

const QString& Launcher::typedWithoutKind() const
{
    return m_filePrefix ? m_prefixWords : typedQuick().filters.isEmpty() ? m_query : typedQuick().words;
}

bool Launcher::typedInFolder() const
{
    // A kind of file or quick filter named after the folder ("D:\work\ doc: 报告",
    // "D:\work\ doc: ", "D:\work\ :nobin ") is taken out of the box's text; what
    // is left still starts with the folder (or equals it once trailing space is
    // trimmed), and its words are looked for there first, then elsewhere (GitHub #366,
    // website feedback 557c2fe5).
    if (m_typingPrefix.isEmpty() || m_scope == Content || m_panel)
        return false;
    const QString& text = typedWithoutKind();
    if (text.startsWith(m_typingPrefix, Qt::CaseInsensitive))
        return true;
    const QStringView prefix = QStringView(m_typingPrefix).trimmed();
    return !prefix.isEmpty() && text.compare(prefix, Qt::CaseInsensitive) == 0;
}

QString Launcher::terminalTypedIn(const SearchResult& r) const
{
    if (!typedInFolder() || !QFileInfo(m_typingFolder).isAbsolute())
        return {};
    if (r.app == AppKind::None) // a file's row: the program itself
        return r.isDir ? QString() : commandlaunch::terminalOfApp({}, r.path);
    const bool program = r.app == AppKind::Desktop || r.isPackagedApp();
    return program && !r.hosted ? commandlaunch::terminalOfApp(r.path, r.target) : QString();
}

bool Launcher::openTerminalTypedIn(const SearchResult& r, bool asAdministrator)
{
    const QString terminal = terminalTypedIn(r);
    if (terminal.isEmpty())
        return false;
    const QString program = r.app == AppKind::None ? r.path : r.target;
    if (m_terminalOpener && m_terminalOpener({terminal, program, m_typingFolder, asAdministrator}))
        return true;
    if (!shell::openTerminalProgram(terminal, program, m_typingFolder, reportFailure(r.name), asAdministrator))
        return false;
    qInfo().noquote() << u"Opening the terminal %1 in the folder typed in"_s.arg(terminal);
    return true;
}

QString Launcher::typingWords() const
{
    if (!typedInFolder())
        return {};
    const QString& text = typedWithoutKind();
    return text.size() > m_typingPrefix.size() ? text.mid(m_typingPrefix.size()).trimmed() : QString();
}

QString Launcher::nameText() const
{
    if (typedInFolder()) {
        const QString words = typingWords();
        if (!words.isEmpty() || m_filePrefix || !typedQuick().filters.isEmpty())
            return words;
    }
    if (const auto files = commandFiles())
        return files->words;
    return searchText();
}

std::optional<Launcher::CommandFiles> Launcher::commandFiles() const
{
    if (!m_favorites || m_keyword || m_filePrefix || (m_scope != All && m_scope != Files) || typedInFolder())
        return std::nullopt;
    const QString text = searchText();
    const qsizetype at = typedCommandKeyword(m_favorites->items(), text);
    if (at < 0)
        return std::nullopt;
    const Favorite& f = m_favorites->items()[at];
    if (!f.searchFiles || !f.command.contains(u"{query}"))
        return std::nullopt;
    const QString words = commandWords(f, text);
    if (words.isEmpty())
        return std::nullopt;
    return CommandFiles {f, words};
}

std::optional<Launcher::FavoriteFolderKeyword> Launcher::favoriteFolderKeyword() const
{
    if (!m_favorites || m_keyword || m_filePrefix || m_folderSearch
        || (m_scope != All && m_scope != Files && m_scope != Folders)
        || typedInFolder() || typedKeyword(m_web, m_query) || runLine()
        || (m_panel && !m_folderFilter.isEmpty()))
        return std::nullopt;
    const QString& raw = typedQuick().filters.isEmpty() ? m_query : typedQuick().words;
    if (typedCommandKeyword(m_favorites->items(), raw) >= 0)
        return std::nullopt;
    const qsizetype at = typedFolderKeyword(m_favorites->items(), raw);
    if (at < 0)
        return std::nullopt;
    const Favorite& f = m_favorites->items()[at];
    return FavoriteFolderKeyword {f, folderKeywordWords(f, raw)};
}

QString Launcher::favoriteFolderKeywordKey() const
{
    const auto fk = favoriteFolderKeyword();
    return fk ? fk->favorite.path : QString();
}

bool Launcher::fileRow(const SearchResult& r)
{
    return !r.isApp() && !r.isCommand() && r.line == 0 && !r.missing && !r.path.isEmpty();
}

QString Launcher::typingKey() const
{
    if (typingWords().isEmpty())
        return {};
    return (m_typingLevel ? u"level:"_s : m_typingOnly ? u"only:"_s : u"first:"_s) + m_typingFolder;
}

bool Launcher::switchTypingFolder()
{
    // Its rows first, then only the folder and below, then only its own level.
    return setTypingScope(m_typingLevel ? TypingScope::Everywhere
                                        : m_typingOnly ? TypingScope::Level : TypingScope::Folder);
}

bool Launcher::setTypingScope(TypingScope scope)
{
    if (!typedInFolder())
        return false;
    m_typingOnly = scope != TypingScope::Everywhere;
    m_typingLevel = scope == TypingScope::Level;
    emit typingFolderChanged();
    if (!typingWords().isEmpty())
        search(); // a list of its own (typingKey): the first row is current again
    else
        refreshStatus();
    return true;
}

Launcher::OutsideTarget Launcher::outsideTarget() const
{
    if (m_scope == Content || m_keyword || regexTerms())
        return {};
    const QString text = searchText();
    const QString panelFolder = m_panel ? m_folderFilter : QString();
    const QString fkKey = panelFolder.isEmpty() ? favoriteFolderKeywordKey() : QString();
    const QString cacheKey = panelFolder.isEmpty() && fkKey.isEmpty()
        ? text : text + u'\0' + panelFolder + u'\0' + fkKey;
    if (m_outsideKnown && m_outsideQuery == cacheKey)
        return m_outside;
    m_outsideKnown = true;
    m_outsideQuery = cacheKey;
    m_outside = {};
    const pathtext::TypedPath typed = pathtext::splitTyped(text);
    const QString target = !typed.folder.isEmpty() ? typed.folder : !panelFolder.isEmpty() ? panelFolder : fkKey;
    if (target.size() < 2 || !target[0].isLetter() || target[1] != u':')
        return m_outside;

    OutsideTarget::Kind kind = OutsideTarget::Kind::None;
    const std::wstring key = Settings::excludedCompareKey(target);
    const bool excluded = !key.empty() && m_excludedCrawler
        && (!m_everythingCompat
                ? m_excludedCrawler->isExcludedPath(key)
                : m_excludedCrawler->isExcludedDir(key.substr(0, 2), key.substr(0, 2)));
    if (excluded)
        kind = OutsideTarget::Kind::Excluded;
    else if (!key.empty() && m_ownFolders.holds(key)) // left out whatever the lists say
        kind = OutsideTarget::Kind::OwnFolder;
    else if (m_foldersOnly && !pathtext::inChosenFolders(m_chosenFolders, target))
        kind = OutsideTarget::Kind::NotChosen;
    else if (!m_foldersOnly && m_selectedDrives && !m_selectedDrives->contains(target.left(2), Qt::CaseInsensitive))
        kind = OutsideTarget::Kind::UnselectedDrive;
    if (kind == OutsideTarget::Kind::None)
        return m_outside;

    // A fixed disk of this PC, and the folder there: a removable drive has its
    // own hint, a share its own list, and a folder that is not there holds nothing.
    const std::wstring root = (target.left(2) + u'\\').toStdWString(); // "D:\"
    if (::GetDriveTypeW(root.c_str()) == DRIVE_FIXED && QFileInfo(target).isDir())
        m_outside = {kind, target};
    return m_outside;
}

bool Launcher::searchesOneFolder() const
{
    if (m_panel && !m_folderFilter.isEmpty())
        return true;
    return !regexTerms() && !pathtext::splitTyped(searchText()).folder.isEmpty();
}

std::vector<const Launcher::ExcludedFolder*> Launcher::applicableExcludedFolders() const
{
    std::vector<const ExcludedFolder*> result;
    if (m_excludedFolders.empty())
        return result;
    const QString text = searchText();
    const pathtext::TypedPath typed = regexTerms() ? pathtext::TypedPath() : pathtext::splitTyped(text);
    const QString scopeFolder = !typed.folder.isEmpty() ? typed.folder
                              : (m_panel && !m_folderFilter.isEmpty()) ? m_folderFilter
                                                                       : QString();
    for (const ExcludedFolder& entry : m_excludedFolders) {
        if (m_everythingCompat && !entry.own())
            continue; // indexed all the same: 排除目录里有 N 项 shows them
        if (m_foldersOnly) {
            if (!pathtext::inChosenFolders(m_chosenFolders, entry.path))
                continue;
        } else if (m_selectedDrives && !m_selectedDrives->contains(entry.path.left(2), Qt::CaseInsensitive)) {
            continue;
        }
        if (!scopeFolder.isEmpty() && !pathtext::inChosenFolders({scopeFolder}, entry.path))
            continue;
        result.push_back(&entry);
    }
    return result;
}

// "Search here" named a folder that is not indexed: what is typed after it is
// looked for in it all the same, the user having picked that folder. Once the
// names are listed, and when there is something to look for.
void Launcher::walkHereSoon()
{
    if (m_hereFolder.isEmpty())
        return;
    const OutsideTarget outside = outsideTarget();
    if (outside.folder.isEmpty() || !pathtext::sameFolder(outside.folder, m_hereFolder)) {
        if (m_hereSeen || (!searchText().isEmpty() && !pathtext::sameFolder(pathtext::splitTyped(searchText()).folder, m_hereFolder)))
            m_hereFolder.clear(); // typed on elsewhere
        return;
    }
    m_hereSeen = true;
    const QString kind = kFolderHint + outside.folder;
    if (!m_hintRunning.isEmpty() || m_hintsTaken.contains(kind) || pathtext::splitTyped(searchText()).name.trimmed().isEmpty()
        || !hintsSettled())
        return;
    QTimer::singleShot(0, this, [this, kind] { searchLeftOut(kind); }); // not from within the status it follows
}

// The first few content extensions, ".txt / .md / .log": the full default
// list would overflow the search box.
QString Launcher::shownExtensions() const
{
    QStringList parts;
    for (const QString& ext : m_contentExtensions.first(std::min(kShownExtensions, m_contentExtensions.size())))
        parts.append(u'.' + ext);
    return parts.join(u" / "_s);
}

QString Launcher::contentFilesLabel() const
{
    if (m_contentExtensions.isEmpty())
        return m_contentDocuments ? tr("文档") : QString();
    if (m_contentDocuments)
        return tr("文档和 %1 等文件").arg(u'.' + m_contentExtensions.first());
    return m_contentExtensions.size() > kShownExtensions ? tr("%1 等文件").arg(shownExtensions())
                                                         : tr("%1 文件").arg(shownExtensions());
}

void Launcher::cycleScope(int delta)
{
    // As the tabs show them (文件夹 within 文件): 全部, 文件, 内容, 程序.
    QVarLengthArray<Scope, 4> order {All};
    if (!m_mergeFileScope)
        order.append(Files);
    if (m_contentEnabled)
        order.append(Content);
    if (appsTab())
        order.append(Apps);
    const int scopes = static_cast<int>(order.size());
    if (scopes < 2)
        return;
    const Scope tab = m_scope == Folders || (m_mergeFileScope && m_scope == Files) ? (m_mergeFileScope ? All : Files) : m_scope;
    const int at = std::max(0, static_cast<int>(order.indexOf(tab)));
    chooseScope(order[((at + delta) % scopes + scopes) % scopes]);
}

QVariantList Launcher::fileTypes() const
{
    QVariantList types;
    for (const FileType& type : m_fileTypes)
        types.append(QVariantMap {{u"name"_s, type.name}, {u"extensions"_s, type.extensions.join(u' ')}, {u"keyword"_s, type.keyword},
            {u"folder"_s, type.folder}});
    return types;
}

void Launcher::setFileTypes(const FileTypes& types, int folderChipAt)
{
    folderChipAt = std::clamp(folderChipAt, 0, static_cast<int>(types.size()));
    if (types == m_fileTypes) {
        if (folderChipAt != m_folderChipAt) { // 文件夹 alone moved: the strip and Ctrl+Tab
            m_folderChipAt = folderChipAt;
            emit fileTypesChanged();
        }
        return;
    }
    m_folderChipAt = folderChipAt;
    // Only put in another order (a chip dragged): the same files, nothing to list again.
    const bool reordered = types.size() == m_fileTypes.size()
        && std::ranges::all_of(types, [&](const FileType& type) { return m_fileTypes.contains(type); });
    // The numbers on the chips go with their kinds; a kind new or edited has none until counted again.
    const QVariantList counts = countsInOrder(m_fileTypeCounts, m_fileTypes, types);
    const bool recount = m_countRequestId != 0 && counts.contains(QVariant(qint64 {-1}));
    // The kind chosen stays chosen where it went (moved up, renamed: by its
    // id or name); gone, any kind.
    QStringList chosen;
    const auto oldTypes = selectedFileTypes();
    for (int type : oldTypes)
        chosen.append(fileTypeKey(m_fileTypes[type]));
    QStringList contentChosen;
    for (int type : m_contentTypes)
        contentChosen.append(fileTypeKey(m_fileTypes[type]));
    m_fileTypes = types;
    setFileTypeCounts(counts);
    QList<int> contentTypes;
    for (const QString& key : contentChosen) {
        if (const int type = fileTypeIndex(key); type >= 0)
            contentTypes.append(type);
    }
    const bool contentMoved = contentTypes != m_contentTypes;
    m_contentTypes = std::move(contentTypes);
    QList<int> selected;
    for (const QString& key : chosen) {
        const int type = fileTypeIndex(key);
        if (type >= 0)
            selected.append(type);
    }
    if (selected != oldTypes) {
        m_fileType = selected.isEmpty() ? -1 : selected.takeFirst();
        m_extraFileTypes = selected;
        emit fileTypeChanged();
        emit fileChoiceChanged();
    } else if (contentMoved) {
        emit fileTypeChanged();
    }
    emit fileTypesChanged();
    emit folderChipsChanged(); // 内容's strip names its kinds
    updateQueryPrefix();
    emit scopeChanged(); // the placeholder names the kind
    // Its extensions changed: listed again (a refresh when they did not); counted again for a kind without its number.
    if (!reordered && (m_fileType >= 0 || recount || (m_scope == Content && (contentMoved || !m_contentTypes.isEmpty())))
        && m_window && m_window->isVisible())
        search();
}

QStringList Launcher::fileExtensions() const
{
    QStringList extensions;
    if (m_scope == Files) {
        for (int type : selectedFileTypes())
            extensions.append(m_fileTypes[type].extensions);
    }
    if (listsEveryFile(extensions))
        return {QString::fromLatin1(kEveryFileExtension)}; // with others chosen too: every file all the same
    extensions.removeDuplicates();
    return extensions;
}

QStringList Launcher::fileTypeFolders() const
{
    QStringList folders;
    if (m_scope == Files) {
        for (int type : selectedFileTypes()) {
            const QString& folder = m_fileTypes[type].folder;
            // 多选的类型和范围分别合并；有不限范围的类型时使用整个索引。
            if (folder.isEmpty())
                return {};
            folders.append(folder);
        }
    }
    folders.removeDuplicates();
    return folders;
}

QStringList Launcher::contentTypeExtensions() const
{
    QStringList extensions;
    for (int type : m_contentTypes)
        extensions.append(m_fileTypes[type].extensions);
    if (listsEveryFile(extensions))
        return {}; // every file: any the content search reads
    extensions.removeDuplicates();
    return extensions;
}

QStringList Launcher::contentTypeFolders() const
{
    QStringList folders;
    for (int type : m_contentTypes) {
        const QString& folder = m_fileTypes[type].folder;
        if (folder.isEmpty())
            return {}; // one kind is anywhere: so is the search (as fileTypeFolders)
        folders.append(folder);
    }
    folders.removeDuplicates();
    return folders;
}

void Launcher::setContentTypes(QList<int> types)
{
    types.removeIf([&](int type) { return type < 0 || type >= m_fileTypes.size(); });
    if (types == m_contentTypes)
        return;
    m_contentTypes = std::move(types);
    emit fileTypeChanged();
    emit folderChipsChanged(); // the strip shows them
    emit scopeChanged(); // the placeholder names them
    if (m_scope != Content)
        return; // kept for when 内容 comes back
    m_results.setSelection({});
    m_held.reset();
    refreshKeyHints();
    search(); // the rows stay until the new ones come (see setScope)
}

QList<int> Launcher::selectedFileTypes() const
{
    QList<int> types = m_extraFileTypes;
    if (m_fileType >= 0)
        types.prepend(m_fileType);
    return types;
}

void Launcher::toggleFileType(int type)
{
    if (type < 0 || type >= m_fileTypes.size()) {
        chooseFileType(type);
        return;
    }
    if (m_scope == Content) { // the words in that kind of file too, or no longer (GitHub #447)
        QList<int> types = m_contentTypes;
        if (types.contains(type))
            types.removeAll(type);
        else
            types.append(type);
        setContentTypes(std::move(types));
        return;
    }
    clearQueryPrefix();
    m_keywordFrom.reset(); // as chooseFileType
    auto types = m_scope == Files ? selectedFileTypes() : QList<int>();
    if (types.contains(type))
        types.removeAll(type);
    else
        types.append(type);
    m_scope = m_mergeFileScope && types.isEmpty() ? All : Files;
    m_foldersChosen = false;
    m_fileType = types.isEmpty() ? -1 : types.takeFirst();
    m_extraFileTypes = types;
    emit fileTypeChanged();
    emit fileChoiceChanged();
    emit scopeChanged();
    m_results.setSelection({});
    m_held.reset();
    refreshKeyHints();
    rememberScope(); // a chip of the strip: the user's own (chooseScope)
    search();
}

void Launcher::pickFileType(int type, bool add)
{
    if (type < 0 || type >= m_fileTypes.size()) {
        chooseFileType(type); // 不限, 文件夹: never one of several
        return;
    }
    if (add) {
        toggleFileType(type);
        return;
    }
    const QList<int> chosen = m_scope == Content ? m_contentTypes : m_scope == Files ? selectedFileTypes() : QList<int>();
    chooseFileType(chosen == QList<int> {type} ? -1 : type);
}

void Launcher::chooseFileType(int type)
{
    m_keywordFrom.reset(); // a chip: the user's choice, as setScope
    // In 内容 a kind narrows the words' search; 文件夹 (no words in a folder) is 文件夹's scope.
    if (m_scope == Content && type != kFoldersChip) {
        setContentTypes(type >= 0 && type < m_fileTypes.size() ? QList<int> {type} : QList<int> {});
        return;
    }
    const bool hadMultiple = !m_extraFileTypes.isEmpty();
    m_extraFileTypes.clear();
    const bool hadPrefix = clearQueryPrefix();
    const Scope scope = type == kFoldersChip ? Folders : m_mergeFileScope && type == -1 ? All : Files;
    if (type < -1 || type >= m_fileTypes.size())
        type = -1;
    if (scope == m_scope && type == m_fileType && !hadMultiple) {
        if (hadPrefix) {
            // The chip the prefix already showed, clicked: the user's own
            // choice from here on (kept by clearQueryPrefix), its scope too.
            rememberScope();
            search();
        }
        return;
    }
    m_scope = scope;
    if (type != m_fileType || m_foldersChosen != (scope == Folders) || hadMultiple) {
        m_fileType = type;
        m_foldersChosen = scope == Folders;
        emit fileTypeChanged();
        emit fileChoiceChanged();
    }
    emit scopeChanged();
    m_results.setSelection({});
    m_held.reset();
    refreshKeyHints();
    rememberScope(); // a chip, or Ctrl+Tab through them: the user's own (chooseScope)
    search(); // the rows stay until the new ones come (see setScope)
}

void Launcher::cycleFileType(int delta)
{
    QList<int> chips {-1};
    for (int i = 0; i < m_fileTypes.size(); ++i)
        chips.append(i);
    chips.insert(1 + m_folderChipAt, kFoldersChip);
    const int at = std::max(0, static_cast<int>(chips.indexOf(m_scope == Folders ? kFoldersChip : m_scope == All ? -1 : m_fileType)));
    const int count = static_cast<int>(chips.size());
    chooseFileType(chips[((at + delta) % count + count) % count]);
}

void Launcher::editFileTypes()
{
    emit fileTypeSettingsRequested();
}

QString Launcher::fileTypeKey(const FileType& type)
{
    return type.id.isEmpty() ? u"name:"_s + type.name : type.id;
}

int Launcher::fileTypeIndex(const QString& key) const
{
    for (int i = 0; i < m_fileTypes.size(); ++i) {
        if (fileTypeKey(m_fileTypes[i]) == key)
            return i;
    }
    return -1;
}

QString Launcher::fileChoice() const
{
    // While a prefix is typed the strip shows the prefix's kinds, and those
    // only pass: what is kept between runs is what the strip goes back to
    // once the prefix is gone (m_filePrefix). Kept as shown, a quit with the
    // prefix still typed left the strip on the prefix's kind at the next start.
    if (m_filePrefix) {
        const QStringList& keys = m_filePrefix->typeKeys;
        if (m_filePrefix->folders)
            return u"folders"_s;
        if (keys.size() > 1)
            return QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(keys)).toJson(QJsonDocument::Compact));
        return keys.value(0);
    }
    if (!m_foldersChosen && !m_extraFileTypes.isEmpty()) {
        QStringList keys;
        for (int type : selectedFileTypes())
            keys.append(fileTypeKey(m_fileTypes[type]));
        return QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(keys)).toJson(QJsonDocument::Compact));
    }
    return m_foldersChosen ? u"folders"_s : m_fileType >= 0 ? fileTypeKey(m_fileTypes[m_fileType]) : QString();
}

void Launcher::setFileChoice(const QString& choice)
{
    const auto array = QJsonDocument::fromJson(choice.toUtf8()).array();
    if (!array.isEmpty()) {
        QList<int> types;
        for (const QJsonValue& value : array) {
            const int type = fileTypeIndex(value.toString());
            if (type >= 0 && !types.contains(type))
                types.append(type);
        }
        m_fileType = types.isEmpty() ? -1 : types.takeFirst();
        m_extraFileTypes = types;
        m_foldersChosen = false;
        emit fileTypeChanged();
        emit fileChoiceChanged();
        if (m_scope == Files || m_scope == Folders) {
            m_scope = Files;
            emit scopeChanged();
            search();
        }
        return;
    }
    const int type = choice == u"folders" || choice.isEmpty() ? -1 : fileTypeIndex(choice);
    if (m_scope == Files || m_scope == Folders) {
        chooseFileType(choice == u"folders" ? kFoldersChip : type);
        return;
    }
    m_foldersChosen = choice == u"folders";
    if (type != m_fileType || !m_extraFileTypes.isEmpty()) {
        m_fileType = type;
        m_extraFileTypes.clear();
        emit fileTypeChanged();
    }
}

namespace {

constexpr QStringView kAllChip = u"all"; // every folder the name typed stands for
constexpr QStringView kPinPrefix = u"pin:"; // a folder chosen: m_contentFolder
constexpr QStringView kPickPrefix = u"pick:"; // one of those the name typed stands for: m_contentPick
constexpr QStringView kMissingChip = u"missing"; // a place not in the index: nothing to choose
constexpr QStringView kTypedChip = u"typed"; // a folder typed, not made out yet
constexpr QStringView kTypePrefix = u"type:"; // a kind of file 内容 is narrowed to (m_contentTypes): taken off when clicked
constexpr QStringView kFilesChip = u"files"; // the files named among the words ("*.py"): those words go when clicked
constexpr QStringView kFolderDot = u"#E8B84A"; // as the strip's 文件夹 in 文件

// The last few names of each path, as many as tell them apart (up to
// three): "项目\abc", "备份\abc".
QStringList shortLabels(const QStringList& paths)
{
    QList<QStringList> parts;
    for (const QString& path : paths)
        parts.append(path.split(u'\\', Qt::SkipEmptyParts));
    const auto label = [&](qsizetype i, qsizetype names) {
        const QStringList& p = parts[i];
        if (p.isEmpty())
            return paths[i];
        const qsizetype n = std::min(names, p.size());
        QString text = p.sliced(p.size() - n).join(u'\\');
        return n == 1 && p.size() == 1 ? text + u'\\' : text; // "D:\"
    };
    QStringList labels;
    for (qsizetype i = 0; i < paths.size(); ++i) {
        qsizetype names = 1;
        for (; names < 3; ++names) {
            const QString mine = label(i, names);
            bool same = false;
            for (qsizetype j = 0; j < paths.size() && !same; ++j)
                same = j != i && label(j, names).compare(mine, Qt::CaseInsensitive) == 0;
            if (!same)
                break;
        }
        labels.append(label(i, names));
    }
    return labels;
}

} // namespace

QString Launcher::folderLabel(const QString& path)
{
    return shortLabels({path}).value(0, path);
}

QString Launcher::pickKey(const SearchEngine::Request::ContentPick& pick)
{
    return pick.folder.isEmpty() ? QString() : pick.typed + u'\n' + pick.folder;
}

void Launcher::setContentPlace(SearchEngine::Request& request) const
{
    if (!m_contentFolder.isEmpty())
        request.contentFolders = {m_contentFolder}; // the strip's choice, before the panel's folder
    request.contentPick = m_contentPick;
    // The kinds chosen (GitHub #447), and where they are kept when each is
    // bound to a folder (as 文件's typeFolders), unless a folder is chosen.
    request.contentTypes = contentTypeExtensions();
    if (request.contentFolders.isEmpty())
        request.contentFolders = contentTypeFolders();
}

const ContentScope::Place* Launcher::typedPlace() const
{
    if (m_scope != Content)
        return nullptr;
    const ContentQuery typed = splitContentQuery(searchText(), m_regexMode);
    if (typed.folders.empty())
        return nullptr;
    for (const ContentScope::Place& place : m_contentScope.places) {
        if (place.typed == typed.folders.front().typed)
            return &place;
    }
    return nullptr;
}

void Launcher::onContentScope(quint64 id, const ContentScope& scope)
{
    if (id != m_requestId || scope == m_contentScope)
        return;
    m_contentScope = scope;
    // The name picked from is no longer typed: the pick goes with it.
    if (!m_contentPick.folder.isEmpty()
        && std::ranges::none_of(scope.places, [&](const ContentScope::Place& p) { return p.typed == m_contentPick.typed; }))
        m_contentPick = {};
    emit folderChipsChanged();
}

QVariantList Launcher::folderChips() const
{
    QVariantList chips;
    const auto chip = [&](QStringView key, const QString& name, const QString& tip, bool folder) {
        chips.append(QVariantMap {{u"type"_s, key.toString()}, {u"name"_s, name}, {u"tip"_s, tip},
            {u"dot"_s, folder ? kFolderDot.toString() : QString()}});
    };
    if (m_scope != Content)
        return chips;
    // The kinds of file it is narrowed to (GitHub #447), first and on; a
    // click takes one off. `kind` its index in fileTypes (its colour), with
    // its extensions (its icon), as 文件's chips.
    for (const int type : m_contentTypes) {
        const FileType& kind = m_fileTypes[type];
        chips.append(QVariantMap {{u"type"_s, kTypePrefix.toString() + fileTypeKey(kind)}, {u"name"_s, kind.name},
            {u"tip"_s, tr("只搜%1中的文字，点一下取消").arg(kind.name)}, {u"dot"_s, QString()}, {u"kind"_s, type},
            {u"extensions"_s, kind.extensions.join(u' ')}});
    }
    // The files named among the words ("ext:py", "*.md"): on as a kind is,
    // so that what was typed is seen to be understood; a click takes the
    // words out of the box.
    const ContentQuery typed = splitContentQuery(searchText(), m_regexMode);
    if (!typed.files.isEmpty()) {
        chips.append(QVariantMap {{u"type"_s, kFilesChip.toString()}, {u"name"_s, typed.files.join(u' ')},
            {u"tip"_s, tr("只搜名字符合 %1 的文件，点一下取消。要搜这几个字本身，给它加上引号").arg(typed.files.join(u' '))},
            {u"dot"_s, QString()}, {u"kind"_s, -1}, {u"glyph"_s, u"ph:funnel"_s}});
    }
    // A folder named among the words: that one, or the ones it stands for.
    if (!typed.folders.empty()) {
        const ContentFolderSpec& spec = typed.folders.front();
        const QString label = spec.path.isEmpty() ? spec.names.join(u'\\') : spec.path;
        const ContentScope::Place* place = typedPlace();
        if (!place) {
            chip(kTypedChip, label, spec.path.isEmpty() ? tr("名字是 %1 的文件夹").arg(label) : label, true);
            return chips;
        }
        using Status = ContentScope::Status;
        switch (place->status) {
        case Status::NotFound:
            chip(kMissingChip, tr("%1 不在索引里").arg(label), tr("这个文件夹不存在、被排除在索引之外，或在没有收录的磁盘上"), false);
            return chips;
        case Status::Words:
            break; // no folder so named: what was typed is among the words, the strip as without it
        case Status::Searched: {
            const QStringList labels = shortLabels(place->folders);
            if (place->count > 1) {
                const QString all = place->approximate ? tr("名字含 %1 的 %Ln 个文件夹", nullptr, place->count).arg(label)
                                                       : tr("所有 %1 · %Ln", nullptr, place->count).arg(label);
                const QString tip = place->approximate ? tr("没有名字正好是 %1 的文件夹，这些名字里含有它").arg(label)
                    : place->count > place->folders.size()
                    ? tr("在名字是 %1 的 %Ln 个文件夹里都搜（下面列出前 %2 个）", nullptr, place->count).arg(label).arg(place->folders.size())
                    : tr("在名字是 %1 的 %Ln 个文件夹里都搜", nullptr, place->count).arg(label);
                chip(kAllChip, all, tip, false);
            }
            for (qsizetype i = 0; i < place->folders.size(); ++i)
                chip(kPickPrefix.toString() + place->folders[i], labels[i], place->folders[i], true);
            return chips;
        }
        }
    }
    chip(QString(), tr("不限"), tr("在所有文件里搜"), false);
    const auto add = [&](const QString& path, const QString& name) {
        chip(kPinPrefix.toString() + path, name, path, true);
    };
    if (!m_contentFolder.isEmpty() && (!m_favorites || indexOfFavorite(m_favorites->items(), m_contentFolder) < 0))
        add(m_contentFolder, folderLabel(m_contentFolder)); // chosen from a row: first, after 不限
    if (m_favorites) {
        for (const Favorite& f : m_favorites->items()) {
            if (f.kind == Favorite::Kind::Folder)
                add(f.path, f.name.isEmpty() ? folderLabel(f.path) : f.name);
        }
    }
    return chips;
}

QString Launcher::folderChip() const
{
    if (m_scope != Content)
        return {};
    if (const ContentScope::Place* place = typedPlace()) {
        using Status = ContentScope::Status;
        if (place->status == Status::NotFound)
            return kMissingChip.toString();
        if (place->status == Status::Searched) {
            if (!place->chosen.isEmpty())
                return kPickPrefix.toString() + place->chosen;
            return place->count > 1 || place->folders.isEmpty() ? kAllChip.toString() : kPickPrefix.toString() + place->folders.first();
        }
    } else if (!splitContentQuery(searchText(), m_regexMode).folders.empty()) {
        return kTypedChip.toString();
    }
    return m_contentFolder.isEmpty() ? QString() : kPinPrefix.toString() + m_contentFolder;
}

QString Launcher::folderHint() const
{
    if (m_scope != Content)
        return {};
    if (const ContentScope::Place* place = typedPlace()) {
        if (place->status == ContentScope::Status::Searched)
            return place->count > 1 ? tr("Ctrl+Tab 选其中一个") : QString();
        if (place->status == ContentScope::Status::Words) { // "/usr": searched for as it is
            QString name = place->typed;
            name.removeIf([](QChar c) { return c == u'/' || c == u'\\' || c == QChar(0xFF0F) || c == QChar(0xFF3C); });
            return tr("没有叫 %1 的文件夹，当作文字搜").arg(name);
        }
    }
    if (m_regexMode || !splitContentQuery(searchText(), m_regexMode).folders.empty())
        return {}; // in regex mode "abc/" is an expression: the folders below are the way
    if (!splitContentQuery(searchText(), m_regexMode).files.isEmpty())
        return tr("或在词后加“文件夹名/”");
    return tr("或在词后加“文件夹名/”、“*.docx”");
}

QString Launcher::contentWords() const
{
    if (typedPlace())
        return m_contentScope.words;
    return splitContentQuery(searchText(), m_regexMode).words;
}

QString Launcher::contentWhere() const
{
    // A name no folder has (Words): where the folder chosen, if any, says.
    if (const ContentScope::Place* place = typedPlace(); place && place->status != ContentScope::Status::Words) {
        if (place->status != ContentScope::Status::Searched)
            return {};
        if (!place->chosen.isEmpty())
            return folderLabel(place->chosen);
        if (place->count == 1 && !place->folders.isEmpty())
            return folderLabel(place->folders.first());
        return place->typed;
    }
    if (!whereMissing().isEmpty())
        return {};
    return m_contentFolder.isEmpty() ? QString() : folderLabel(m_contentFolder);
}

// The folder chosen (not typed), as the last scan made it out: gone since, say.
static const ContentScope::Place* givenPlace(const ContentScope& scope, const QString& folder)
{
    if (folder.isEmpty())
        return nullptr;
    for (const ContentScope::Place& place : scope.places) {
        if (place.typed.isEmpty())
            return &place;
    }
    return nullptr;
}

QString Launcher::whereMissing() const
{
    const ContentScope::Place* place = typedPlace();
    if (place && place->status == ContentScope::Status::Words)
        place = nullptr;
    if (!place && m_scope == Content
        && std::ranges::none_of(m_contentScope.places, [](const ContentScope::Place& p) {
               return !p.typed.isEmpty() && p.status != ContentScope::Status::Words;
           }))
        place = givenPlace(m_contentScope, m_contentFolder);
    if (!place || place->status != ContentScope::Status::NotFound)
        return {};
    return place->folders.value(0, place->typed);
}

void Launcher::chooseFolderChip(const QString& key)
{
    if (key.startsWith(kTypePrefix)) { // a kind it is narrowed to: off
        QList<int> types = m_contentTypes;
        types.removeAll(fileTypeIndex(key.sliced(kTypePrefix.size())));
        setContentTypes(std::move(types));
        return;
    }
    if (key == kFilesChip) { // the files typed: those words out of the box, the rest as it is
        setQuery(splitContentQuery(m_query, m_regexMode).withoutFiles);
        return;
    }
    if (key.isEmpty() && !m_contentTypes.isEmpty()) { // 不限: in all files, of any kind
        m_contentTypes.clear();
        emit fileTypeChanged();
    }
    if (key.isEmpty()) { // and of any name: the files typed go as well
        if (const ContentQuery typed = splitContentQuery(m_query, m_regexMode); !typed.files.isEmpty())
            setQuery(typed.withoutFiles);
    }
    chooseFolder(key);
}

void Launcher::chooseFolder(const QString& key)
{
    if (key == kAllChip) {
        m_contentPick = {};
    } else if (key.startsWith(kPickPrefix)) {
        const ContentQuery typed = splitContentQuery(searchText(), m_regexMode);
        if (typed.folders.empty())
            return;
        m_contentPick = {typed.folders.front().typed, key.mid(kPickPrefix.size())};
    } else if (key.isEmpty() || key.startsWith(kPinPrefix)) {
        m_contentFolder = key.mid(kPinPrefix.size());
    } else {
        return; // a place not there, one not made out yet: nothing to choose
    }
    emit folderChipsChanged();
    emit scopeChanged(); // the placeholder names the folder
    m_results.setSelection({});
    m_held.reset();
    if (m_scope != Content) {
        chooseScope(Content); // by a chip of 内容's strip: the user's own
        return;
    }
    refreshKeyHints();
    search(); // the rows stay until the new ones come (see setScope)
}

void Launcher::cycleFolderChip(int delta)
{
    QStringList keys;
    for (const QVariant& c : folderChips()) {
        const QString key = c.toMap()[u"type"_s].toString();
        if (key != kMissingChip && key != kTypedChip && key != kFilesChip && !key.startsWith(kTypePrefix)) // the folders, not the kinds
            keys.append(key);
    }
    if (keys.size() < 2)
        return; // no folder to go to
    const auto count = keys.size();
    const qsizetype at = std::max<qsizetype>(0, keys.indexOf(folderChip()));
    chooseFolder(keys[((at + delta) % count + count) % count]);
}

bool Launcher::clearContentWords()
{
    if (m_scope != Content || m_contentFolder.isEmpty() || searchText().isEmpty())
        return false;
    setQuery(QString());
    return true;
}

void Launcher::editFolderChips()
{
    emit favoriteSettingsRequested(QString());
}

void Launcher::openFavoritesSettings()
{
    emit favoriteSettingsRequested(QString());
}

} // namespace ws
