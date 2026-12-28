// Launcher's preview of the current row.
#include "Launcher.h"
#include "LauncherParts.h"
#include "PreviewShortcut.h"
#include "CommandLaunch.h"
#include "Details.h"
#include "FilePreview.h"
#include "Host.h"
#include "KeyChord.h"
#include "Merge.h"
#include "ZeroCode.h"
#include "Query.h"
#include "RunLine.h"
#include "ToastPolicy.h"
#include "Unc.h"
#include "WebDav.h"
#include "platform/FileManagers.h"
#include "platform/IniStore.h"
#include "platform/Shell.h"

#include <QCursor>
#include <QJsonDocument>
#include <QPointer>
#include <QTimer>

#include <windows.h>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

using namespace launcherparts;

void Launcher::setPreviewHotkey(const QString& shortcut)
{
    const QString value = shortcut.isEmpty() ? QString() : previewkeys::normalized(shortcut);
    if ((!shortcut.isEmpty() && value.isEmpty()) || m_previewHotkey == value)
        return;
    m_previewHotkey = value;
    m_previewSequence = QKeySequence::fromString(value, QKeySequence::PortableText);
    emit resultOptionsChanged();
}

bool Launcher::isPreviewKey(int key, int modifiers) const
{
    return previewkeys::matches(m_previewSequence, key, modifiers);
}

// What a row shows in the preview: a file or folder of its own (not an app,
// a place or a web page; not one gone or out of reach); a plugin's row, the
// plain file it opens, or what the plugin tells of it (GitHub #202).
std::optional<FilePreview::Item> Launcher::previewItem(const SearchResult* r, bool ask)
{
    // With the words searched for, marked in a text file's lines (GitHub
    // #291): those typed (a plugin's list: after its keyword), and in 内容
    // the words looked for in the files. Not a regular expression's text.
    const auto item = [this](FilePreview::Item item) {
        if (!regexTerms()) {
            item.words = ws::parseQuery(m_keyword ? m_keyword->words : searchText()).highlights;
            const QString needle = m_scope == Content || m_withContent ? contentNeedle() : QString();
            for (const QString& word : needle.split(u' ', Qt::SkipEmptyParts)) {
                if (!item.words.contains(word, Qt::CaseInsensitive))
                    item.words.append(word);
            }
        }
        return item;
    };
    if (r && r->clipId > 0 && !r->target.isEmpty()) // a screenshot: its picture
        return FilePreview::Item {r->target, r->name, false};
    if (r && r->isPlugin()) {
        if (const auto details = pluginDetails(*r, ask)) {
            if (!details->file.isEmpty())
                return item({details->file, r->name, false});
            return item({r->path, r->name, false, details->text, details->message});
        }
        const QString file = plugin::rowFile(*r->plugin);
        if (file.isEmpty())
            return std::nullopt;
        return item({file, file.mid(file.lastIndexOf(u'\\') + 1), false});
    }
    if (!r || r->isApp() || r->missing || r->offline || r->path.isEmpty())
        return std::nullopt;
    return item({r->path, r->name, r->isDir});
}

// The words a plugin's row is about, for its actions and details: those
// after the keyword in a command's own list, none for the rows of an instant
// command whose keyword was typed alone, else the text typed.
QString Launcher::pluginWords(const SearchResult& row) const
{
    if (row.favorite)
        return {}; // a favorite does what it did when kept, whatever is typed (its keyword)
    if (m_keyword)
        return m_keyword->words;
    return m_merge && m_merge->keywordAlone(row) ? QString() : searchText();
}

QString Launcher::detailsKey(const SearchResult& row) const
{
    const QString words = pluginWords(row); // as an action's
    return row.plugin->pluginId + u'\n' + QString::fromUtf8(QJsonDocument(row.plugin->item).toJson(QJsonDocument::Compact))
        + u'\n' + words;
}

std::optional<Launcher::RowDetails> Launcher::pluginDetails(const SearchResult& row, bool ask)
{
    if (!row.isPlugin() || !plugin::asksDetails(*row.plugin))
        return std::nullopt;
    const QString key = detailsKey(row);
    if (const RowDetails* known = m_details.object(key))
        return *known;
    if (key == m_detailsFailed)
        return RowDetails {{}, {}, false, m_detailsFailedWhy, false};
    if (ask) {
        m_detailsFailed.clear(); // another row: the failed one is asked again when it comes back
        if (m_detailsWant.key != key && m_detailsAsking != key) {
            m_detailsWant = {key, row.plugin->pluginId, row.plugin->item, pluginWords(row)};
            if (m_detailsAsking.isEmpty())
                m_detailsTimer.start();
        }
    }
    return RowDetails {{}, {}, false, tr("正在向插件获取详情…"), true};
}

void Launcher::askDetails()
{
    if (m_detailsWant.key.isEmpty() || !m_detailsAsking.isEmpty())
        return;
    const DetailsWant want = std::exchange(m_detailsWant, {});
    // Off, or waiting for the user's word on more permissions: not asked.
    if (!m_plugins || !m_plugins->catalog().enabled(want.pluginId)) {
        detailsAnswered(want.key, false, {});
        return;
    }
    m_detailsAsking = want.key;
    // Its timeoutMs at most; not running (or a once plugin's): failed at once.
    m_plugins->request(want.pluginId, u"details"_s, {{u"item"_s, want.item}, {u"text"_s, want.text}},
        [self = QPointer<Launcher>(this), key = want.key, dataDir = m_plugins->dataDir(want.pluginId)](bool ok, const QJsonValue& result) {
            if (self)
                self->detailsAnswered(key, ok, ok ? plugin::parseDetails(result, dataDir) : plugin::DetailsAnswer {});
        });
}

void Launcher::detailsAnswered(const QString& key, bool ok, const plugin::DetailsAnswer& answer)
{
    if (m_detailsAsking == key)
        m_detailsAsking.clear();
    if (answer.kind == plugin::DetailsAnswer::Kind::None) {
        m_detailsFailed = key;
        m_detailsFailedWhy = ok ? tr("插件没有给出可显示的详情") : tr("无法获取详情：插件没有回答");
    } else {
        auto* kept = new RowDetails;
        kept->file = answer.file;
        if (answer.kind == plugin::DetailsAnswer::Kind::Text)
            kept->text = std::make_shared<const QString>(answer.text);
        kept->cut = answer.cut;
        m_details.insert(key, kept, static_cast<int>(answer.text.size() / 512 + 1));
    }
    // What shows it (the row may be another by now: then that one's turn).
    syncContentPane();
    followPreview();
    if (!m_detailsWant.key.isEmpty())
        m_detailsTimer.start();
}

// The app giving memory back, or the launcher in the background for a while:
// the rows' details and the files read for the panel go; shown again, they
// are asked for and read anew. What is on show keeps its own copy.
void Launcher::releaseCaches()
{
    m_detailsTimer.stop();
    m_detailsWant = {};
    m_details.clear();
    m_detailsFailed.clear();
    if (m_contentPane)
        m_contentPane->releaseMemory();
}

void Launcher::setPreview(FilePreview* preview)
{
    m_preview = preview;
    // New rows: the current one (the first, as QML selects it) is shown, once
    // QML has said which it is.
    connect(this, &Launcher::resultsReplaced, this, [this] {
        QMetaObject::invokeMethod(this, &Launcher::followPreview, Qt::QueuedConnection);
    });
    // 打开 in the preview's header: as Enter on that file's row.
    connect(preview, &FilePreview::closedByUser, this, [this] { setPreviewWanted(false); });
    // Enlarged or not, as it was left (state.ini): a screen its own size is
    // too small on stays so.
    if (!m_stateFile.isEmpty())
        preview->setEnlarged(ini::Store::of(m_stateFile).value(u"Launcher/PreviewEnlarged"_s).toBool());
    connect(preview, &FilePreview::enlargedChanged, this, [this, preview] {
        if (!m_stateFile.isEmpty())
            ini::Store::of(m_stateFile).setValue(u"Launcher/PreviewEnlarged"_s, preview->enlarged());
    });
    const auto openPreviewedFile = [this](const QString& path) {
        for (int row = 0; row < m_results.count(); ++row) {
            const SearchResult* r = m_results.at(row);
            const std::optional<FilePreview::Item> shown
                = r && (!r->isApp() || (r->isPlugin() && r->clipId == 0)) ? previewItem(r, false) : std::nullopt;
            if (shown && shown->path.compare(path, Qt::CaseInsensitive) == 0) {
                trigger(row, Open);
                return;
            }
        }
    };
    connect(preview, &FilePreview::openRequested, this, openPreviewedFile);
    connect(m_contentPane->filePreview(), &FilePreview::openRequested, this, openPreviewedFile);
}

void Launcher::showPanelPreview(const FilePreview::Item& item)
{
    m_preview->close();
    m_previewResume = false;
    const bool opened = std::exchange(m_panelPreviewOpen, true);
    m_contentPane->setResultPreview(true, item);
    setPreviewWanted(true);
    if (!opened)
        emit panelPreviewChanged();
}

void Launcher::hidePanelPreview()
{
    if (!std::exchange(m_panelPreviewOpen, false))
        return;
    m_contentPane->setResultPreview(false);
    emit panelPreviewChanged();
}

void Launcher::closePanelPreview()
{
    hidePanelPreview();
    setPreviewWanted(false);
}

void Launcher::togglePreview(int row)
{
    dropServerWait(); // a server still being waited for no longer matters (Space, Alt+P: not through trigger)
    if (!m_preview)
        return;
    const SearchResult* r = m_results.at(row);
    const std::optional<FilePreview::Item> item = previewItem(r);
    m_preview->forgetClosedExternal(); // QuickLook or Seer closed on its own meanwhile
    // The panel's details: their 预览 tab, and back to the tab it came from.
    if (detailsShown()) {
        if (m_contentPane->tab() == ContentPane::PreviewTab) {
            m_contentPane->setTab(m_tabBeforePreview);
        } else {
            m_tabBeforePreview = m_contentPane->tab();
            m_contentPane->setTab(ContentPane::PreviewTab);
        }
        return;
    }
    if (m_panelPreviewOpen || (item && m_panel && m_scope != Content && !m_preview->showsElsewhere())) {
        if (!item || m_contentPane->isPreviewingResult(item->path))
            closePanelPreview();
        else
            showPanelPreview(*item);
        return;
    }
    // Open: the same key closes it, unless it was pressed for another file
    // (the row under the pointer), which it then shows.
    if (m_preview->isOpen()) {
        if (!item || m_preview->isShowing(item->path)) {
            m_preview->close();
            setPreviewWanted(false);
        } else {
            m_preview->show(*item);
        }
        return;
    }
    if (!item) {
        flash(r ? tr("这一行没有可预览的文件") : tr("没有选中的结果"));
        return;
    }
    m_preview->show(*item);
    setPreviewWanted(true);
}

void Launcher::previewRow(int row)
{
    if (!m_preview)
        return;
    if (detailsShown()) { // the panel's details: their 预览 tab
        if (m_contentPane->tab() != ContentPane::PreviewTab)
            togglePreview(row);
        return;
    }
    const std::optional<FilePreview::Item> item = previewItem(m_results.at(row));
    if (!item)
        return;
    if (m_panelPreviewOpen || (m_panel && m_scope != Content && !m_preview->showsElsewhere())) {
        showPanelPreview(*item);
        return;
    }
    m_preview->forgetClosedExternal(); // QuickLook or Seer closed on its own meanwhile
    if (m_preview->isOpen() && m_preview->isShowing(item->path))
        return;
    togglePreview(row); // opens it, or (open on another file) shows this one
}

void Launcher::previewHover(int row)
{
    if (m_previewFollowsPointer && m_panelPreviewOpen && row >= 0 && row < m_results.count())
        m_contentPane->setResultPreview(true, previewItem(m_results.at(row)));
    else if (m_previewFollowsPointer && m_preview && m_preview->isOpen() && row >= 0 && row < m_results.count())
        m_preview->follow(previewItem(m_results.at(row)));
}

QRectF Launcher::previewWindowArea() const
{
    const QQuickWindow* window = m_preview && m_preview->isOpen() ? m_preview->window() : nullptr;
    return window && window->isVisible() ? QRectF(window->geometry()) : QRectF();
}

void Launcher::previewPointerMoved()
{
    if (m_previewFollowsPointer && m_panelPreviewOpen)
        m_contentPane->filePreview()->postponeHandler();
    else if (m_previewFollowsPointer && m_preview)
        m_preview->postponeHandler();
}

bool Launcher::copyPreviewSelection()
{
    const QString text = m_preview && m_preview->isOpen() ? m_preview->selectedText()
        : (m_panelPreviewOpen || (detailsShown() && m_contentPane->tab() == ContentPane::PreviewTab))
            ? m_contentPane->filePreview()->selectedText() : QString();
    if (text.isEmpty())
        return false;
    copyText(text);
    return true;
}

bool Launcher::previewTakesSelectAll() const
{
    if (m_preview && m_preview->isOpen() && m_preview->hasText()) {
        if (m_preview->textInteracted())
            return true;
        if (const QQuickWindow* window = m_preview->window(); window && window->isVisible()
            && window->geometry().contains(QCursor::pos()))
            return true;
        return false;
    }
    if ((m_panelPreviewOpen || (detailsShown() && m_contentPane->tab() == ContentPane::PreviewTab))
        && m_contentPane->filePreview()->hasText())
        return m_contentPane->filePreview()->textInteracted();
    return false;
}

bool Launcher::selectAllPreviewText()
{
    if (m_preview && m_preview->isOpen() && m_preview->hasText())
        return m_preview->selectAll();
    if ((m_panelPreviewOpen || (detailsShown() && m_contentPane->tab() == ContentPane::PreviewTab))
        && m_contentPane->filePreview()->hasText())
        return m_contentPane->filePreview()->selectAll();
    return false;
}

bool Launcher::scrollPreview(int action)
{
    const auto scrollAction = static_cast<FilePreview::ScrollAction>(action);
    if (m_preview && m_preview->isOpen() && m_preview->canScroll())
        return m_preview->scroll(scrollAction);
    if ((m_panelPreviewOpen || (detailsShown() && m_contentPane->tab() == ContentPane::PreviewTab))
        && m_contentPane->filePreview()->canScroll())
        return m_contentPane->filePreview()->scroll(scrollAction);
    return false;
}

bool Launcher::previewTakesZoom() const
{
    if (m_preview && m_preview->isOpen() && m_preview->canZoom()) {
        if (const QQuickWindow* window = m_preview->window(); window && window->isVisible()
            && window->geometry().contains(QCursor::pos()))
            return true;
    }
    return false;
}

bool Launcher::zoomPreview(int action)
{
    const auto zoomAction = static_cast<FilePreview::ZoomAction>(action);
    if (m_preview && m_preview->isOpen() && m_preview->canZoom())
        return m_preview->zoom(zoomAction);
    if ((m_panelPreviewOpen || (detailsShown() && m_contentPane->tab() == ContentPane::PreviewTab))
        && m_contentPane->filePreview()->canZoom())
        return m_contentPane->filePreview()->zoom(zoomAction);
    return false;
}

void Launcher::clearPreviewTextInteracted()
{
    if (m_preview)
        m_preview->clearTextInteracted();
    if (m_contentPane)
        m_contentPane->filePreview()->clearTextInteracted();
}

void Launcher::setPreviewWanted(bool on)
{
    if (m_previewWanted == on)
        return;
    m_previewWanted = on;
    if (!m_stateFile.isEmpty())
        ini::Store::of(m_stateFile).setValue(u"Launcher/PreviewOpen"_s, on);
}

bool Launcher::closePreview()
{
    if (m_panelPreviewOpen) {
        hidePanelPreview();
        return true;
    }
    if (m_preview)
        m_preview->forgetClosedExternal(); // Esc then goes on to the launcher
    if (!m_preview || !m_preview->isOpen())
        return false;
    m_preview->close();
    return true;
}

void Launcher::followPreview()
{
    if (!m_preview)
        return;
    if (m_panelPreviewOpen) {
        if (m_panel && m_scope != Content) {
            const auto item = previewItem(m_results.at(m_currentRow));
            if (!item && m_results.count() == 0 && m_query.trimmed().isEmpty()) {
                hidePanelPreview();
                m_previewResume = true;
            } else {
                m_contentPane->setResultPreview(true, item);
            }
        }
        return;
    }
    if (m_preview->isOpen()) {
        const std::optional<FilePreview::Item> item = previewItem(m_results.at(m_currentRow));
        // The box emptied, nothing listed to show: an empty window beside it
        // is only in the way (GitHub #492). Still wanted: back on the next
        // row with a file, as when the launcher opens. Not while words are
        // typed (a row without a file, or no match yet: it would flicker),
        // nor QuickLook's or Seer's window, which is theirs to close.
        if (!item && m_results.count() == 0 && m_query.trimmed().isEmpty() && !m_preview->showsElsewhere()) {
            m_preview->close();
            m_previewResume = true;
            return;
        }
        m_preview->follow(item);
        return;
    }
    // In the panel's details their 预览 tab is the preview: the window waits
    // until they go (handOverPreview).
    if (detailsShown()) {
        if (m_previewWanted && std::exchange(m_previewResume, false))
            m_previewHandedOver = true;
        return;
    }
    // Left open last time: back with the launcher, on the first row that
    // has a file to show. Ours only: QuickLook's or Seer's window popping up
    // while one types is in the way (GitHub #131); Alt+P brings it.
    if (m_previewWanted && m_previewResume) {
        if (m_preview->showsElsewhere())
            m_previewResume = false;
        else if (const std::optional<FilePreview::Item> item = previewItem(m_results.at(m_currentRow))) {
            m_previewResume = false;
            if (m_panel && m_scope != Content)
                showPanelPreview(*item);
            else
                m_preview->show(*item);
        }
    }
}

bool Launcher::detailsShown() const
{
    return m_panel && m_scope == Content && m_contentPane && m_contentPane->opened();
}

void Launcher::handOverPreview()
{
    if (!m_preview)
        return;
    const bool fromPanelPreview = m_panelPreviewOpen;
    if (fromPanelPreview) {
        if (m_panel && m_scope != Content)
            return;
        hidePanelPreview();
    }
    if (detailsShown()) {
        // In: the window goes, what it showed is on the 预览 tab now.
        m_preview->forgetClosedExternal();
        if (!fromPanelPreview && !m_preview->isOpen())
            return;
        m_preview->close(); // not by the user: still wanted (m_previewWanted)
        m_previewHandedOver = true;
        if (m_contentPane->tab() != ContentPane::PreviewTab) {
            m_tabBeforePreview = m_contentPane->tab();
            m_contentPane->setTab(ContentPane::PreviewTab);
        }
        return;
    }
    if (fromPanelPreview) {
        m_previewResume = m_previewWanted;
        followPreview();
        return;
    }
    // Out: the window again, on the current row, if the tab still showed
    // it (left for another tab, the preview was put away). Ours only, as when
    // the launcher opens (followPreview): QuickLook or Seer popping up is in the way.
    const bool leavingDetails = std::exchange(m_previewHandedOver, false)
        && m_contentPane->tab() == ContentPane::PreviewTab;
    if (!m_window || !m_window->isVisible() || m_preview->showsElsewhere())
        return;
    if (const std::optional<FilePreview::Item> item = previewItem(m_results.at(m_currentRow))) {
        if (m_panel && m_scope != Content && (leavingDetails || m_preview->isOpen()))
            showPanelPreview(*item);
        else if (leavingDetails)
            m_preview->show(*item);
    }
}

} // namespace ws
