#include "Clipboard.h"

#include "SecretText.h"

#include "ClipFiles.h"
#include "ClipImage.h"
#include "QrCode.h"
#include "ColorText.h"
#include "Diagnostics.h"
#include "CompareTool.h"
#include "FileIconProvider.h"
#include "FileText.h"
#include "HotkeySteps.h"
#include "LinkPage.h"
#include "PictureFile.h"
#include "Query.h"
#include "TextField.h"
#include "platform/ComWorker.h"
#include "DragPicture.h"
#include "platform/DragOut.h"
#include "platform/FileDialog.h"
#include "platform/FileManagers.h"
#include "platform/Foreground.h"
#include "platform/Integrity.h"
#include "platform/PageRead.h"
#include "platform/Paster.h"
#include "platform/ServicePaste.h"
#include "platform/Shell.h"
#include "platform/WindowEffects.h"

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QCoreApplication>
#include <QImageReader>
#include <QClipboard>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QScreen>
#include <QStyleHints>
#include <QThreadPool>
#include <QUrl>

#include <algorithm>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace ws {

namespace {

// The picture being read when the program last ended (Clipboard::takeCrashedReading).
const QString kCrashedReading = QStringLiteral("crashedReading");
// The tab the window was left on (Clipboard::tabKey), for 上次看的 (GitHub #404).
const QString kLastTab = QStringLiteral("lastTab");

constexpr qint64 kModifierWaitMs = 1500; // held longer than that, the paste goes ahead anyway
constexpr qint64 kFocusWaitMs = 800;
// In front is not ready yet: the program still has to put its focus back
// (on its text field), or the paste keys go to its window and are lost.
constexpr qint64 kSettleMs = 60;
// Back in front after paste::reactivate: it reads the clipboard as it comes
// (Photoshop: its Ctrl+V went in with the old picture sent at once, the new
// one 150 ms after; GitHub #432).
constexpr qint64 kReactivatedSettleMs = 150;
constexpr qint64 kClipboardWaitMs = 1000; // held open longer than that (e.g. remote-control sync, #768), the paste goes ahead anyway
// The search box by a file dialog shows again only once the dialog is back
// in front.
constexpr qint64 kFieldWaitMs = 1000;
constexpr qsizetype kPreviewChars = 20000; // a preview shows no more; pasting takes all of it
constexpr int kPreviewFiles = 50;
constexpr std::size_t kFileHeadBytes = 64 * 1024; // of a copied text file, for its preview
constexpr std::size_t kFileHeads = 8;
const QStringList kSeparators {u"newline"_s, u"space"_s, u"comma"_s, u"tab"_s, u"none"_s};

qint64 now()
{
    return QDateTime::currentMSecsSinceEpoch();
}

bool isLocal(const QString& path)
{
    return path.size() >= 3 && path[1] == u':' && path[0].isLetter();
}

// Where compare() writes the two texts.
QString compareFolder(const ClipStore& store)
{
    return store.folder() + u"/compared"_s;
}

} // namespace

Clipboard::Clipboard(ClipStore* store, ClipboardWatcher* watcher, QObject* parent)
    : QObject(parent)
    , m_store(store)
    , m_watcher(watcher)
    , m_model(store)
    , m_filePreview(std::make_unique<FilePreview>(u"clippreview"_s, true))
    , m_dragFolder(store->folder() + u"/dragged"_s)
{
    QDir(m_dragFolder).removeRecursively();
    QDir(compareFolder(*store)).removeRecursively(); // the last run's comparisons
    loadHistoryState();
    m_store->setListener({
        .lost = [this] { historyChanged(); },
        .pictureSaved = [this](qint64 id) {
            if (!m_recording || m_paused || !m_store->isOpen())
                return;
            m_model.pictureSaved(id); // the preview follows (dataChanged)
            if (const auto words = m_wordsInHand.constFind(id); words != m_wordsInHand.constEnd()) {
                // Read already where it was taken: reading it again here was
                // the same work twice, and its memory (GitHub #467).
                m_store->setPictureText(id, *words);
                m_wordsInHand.erase(words);
                m_model.pictureRead(id);
                return;
            }
            if (const Clip* c = m_store->clip(id); c && c->kind == ClipKind::Image) // not a text's look
                m_recognizer.read(id, m_store->imagePath(id), true);
        },
    });
    // The words in pictures: kept with them, found by the search.
    connect(&m_recognizer, &TextRecognizer::idle, this, [this] {
        if (m_refreshRecognition)
            refreshRecognition();
    });
    connect(&m_recognizer, &TextRecognizer::done, this, [this](qint64 id, const QString& words, bool ok) {
        if (id == m_crashedReading && m_store->isOpen()) { // lived through it this time
            m_crashedReading = 0;
            m_store->setValue(kCrashedReading, {});
        }
        if (!m_recording || m_paused || !m_store->isOpen() || !ok)
            return; // no recognizer, or it failed: read when the app starts again
        m_store->setPictureText(id, words);
        m_model.pictureRead(id);
        if (m_rereading.remove(id) && m_rereading.isEmpty())
            m_store->setValue(u"recognizer"_s, m_recognizer.engine());
    });
    // Those copied before, or before there was this: a little after the start,
    // out of its way. All of them when they were read by another recognizer
    // (Windows' before 0.7.4), those not read yet first.
    m_backlogTimer.setSingleShot(true);
    m_backlogTimer.setInterval(20s);
    connect(&m_backlogTimer, &QTimer::timeout, this, [this] {
        if (!m_recording || m_paused || !m_store->isOpen())
            return;
        const bool again = m_store->value(u"recognizer"_s) != m_recognizer.engine();
        std::vector<qint64> ids = m_store->unreadPictures(again);
        if (m_crashedReading) { // last, so that the others are read should it end the program again
            if (const auto at = std::ranges::find(ids, m_crashedReading); at != ids.end())
                std::rotate(at, at + 1, ids.end());
            else { // gone meanwhile, or read
                m_crashedReading = 0;
                m_store->setValue(kCrashedReading, {});
            }
        }
        if (again && ids.empty())
            m_store->setValue(u"recognizer"_s, m_recognizer.engine());
        for (const qint64 id : ids) {
            if (again)
                m_rereading.insert(id);
            m_recognizer.read(id, m_store->imagePath(id));
        }
        // Read before QR codes were (until 0.27): those left without words
        // once more, for the code one of them may be (GitHub #305).
        if (!again && m_store->value(u"codes"_s) != u"1") {
            for (const qint64 id : m_store->wordlessPictures())
                m_recognizer.read(id, m_store->imagePath(id));
            m_store->setValue(u"codes"_s, u"1"_s);
        }
    });
    m_recognizer.setGuardFile(m_store->folder() + u"/reading-picture"_s);
    if (m_store->isOpen()) {
        takeCrashedReading();
        m_backlogTimer.start();
    }
    m_flashTimer.setSingleShot(true);
    m_flashTimer.setInterval(3s);
    connect(&m_flashTimer, &QTimer::timeout, this, [this] {
        m_flash.clear();
        emit statusChanged();
    });
    m_keysTimer.setInterval(10ms);
    connect(&m_keysTimer, &QTimer::timeout, this, [this] {
        if (m_into == Into::CurrentProgram) {
            if (!paste::isForeground(m_pasteWindow)) {
                failPaste(tr("已取消快捷粘贴：当前窗口已切换"));
                return;
            }
            if (paste::modifiersDown()) {
                if (m_pasteClock.elapsed() >= kModifierWaitMs)
                    failPaste(tr("已取消快捷粘贴，请松开修饰键后重试"));
                return;
            }
        }
        if (m_into == Into::Program && paste::modifiersDown() && m_pasteClock.elapsed() < kModifierWaitMs)
            return;
        beginWrite();
    });
    m_focusTimer.setInterval(10ms);
    connect(&m_focusTimer, &QTimer::timeout, this, [this] {
        const bool front = paste::isForeground(m_pasteWindow);
        if (m_into == Into::CurrentProgram) {
            if (!front) {
                if (m_reactivated && m_pasteClock.elapsed() < kFocusWaitMs)
                    return; // given the front back a moment ago: on its way
                failPaste(tr("内容已复制；窗口已切换，未自动粘贴"));
                return;
            }
            if (paste::modifiersDown()) {
                if (m_pasteClock.elapsed() >= kModifierWaitMs)
                    failPaste(tr("内容已复制，请松开修饰键后按 Ctrl+V 粘贴"));
                return;
            }
        }
        if (front && !m_frontClock.isValid())
            m_frontClock.start();
        if (m_into == Into::TypeProgram) {
            if (front && paste::modifiersDown()) {
                if (m_pasteClock.elapsed() >= kModifierWaitMs)
                    failPaste(tr("请松开修饰键后再逐字输入"));
                return;
            }
            if (front ? m_frontClock.elapsed() < kSettleMs : m_pasteClock.elapsed() < kFocusWaitMs)
                return;
            m_focusTimer.stop();
            const QString text = std::exchange(m_typeText, {});
            if (!front) {
                failPaste(tr("那个窗口没有回到前面，未能逐字输入"));
                return;
            }
            if (integrity::higherThanOurs(m_pasteWindow)) {
                failPaste(tr("那个程序以管理员身份运行，无法模拟键盘输入"));
                return;
            }
            const HWND target = m_pasteWindow;
            if (!m_typeWorker)
                m_typeWorker = std::make_unique<ComWorker>();
            m_typeCancel.store(false, std::memory_order_relaxed);
            m_typeWorker->post([this, target, wide = text.toStdWString()] {
                QElapsedTimer clock;
                clock.start();
                const paste::TypeResult result = paste::sendTypedText(target, wide, m_typeCancel);
                QMetaObject::invokeMethod(
                    this,
                    [this, result, elapsed = clock.elapsed()] {
                        m_pasting = false;
                        diagnostics::record(u"clipboard-type"_s,
                            {{u"elapsed_ms"_s, elapsed},
                             {u"chars_typed"_s, qint64(result.charsTyped)},
                             {u"chars_total"_s, qint64(result.charsTotal)},
                             {u"mode"_s, result.usedVirtualKeys ? u"virtual-keys"_s : u"unicode"_s},
                             {u"error"_s, qint64(result.error)},
                             {u"outcome"_s, result.outcome == paste::TypeResult::Outcome::Done ? u"done"_s
                                 : result.outcome == paste::TypeResult::Outcome::Cancelled     ? u"cancelled"_s
                                 : result.outcome == paste::TypeResult::Outcome::FocusLost     ? u"focus-lost"_s
                                                                                               : u"failed"_s}});
                        if (result.outcome == paste::TypeResult::Outcome::FocusLost)
                            flash(tr("窗口已切换，已停止逐字输入"));
                        else if (result.outcome == paste::TypeResult::Outcome::Failed)
                            flash(tr("模拟键盘输入失败"));
                    },
                    Qt::QueuedConnection);
            });
            return;
        }
        // In front: a moment more, and while some program has the clipboard
        // open (clipboard history, other managers read each new copy): the
        // target's Ctrl+V finds it held and pastes nothing (pitfalls.md).
        if (front ? m_frontClock.elapsed() < (m_reactivated ? kReactivatedSettleMs : kSettleMs)
                        || (::GetOpenClipboardWindow() && m_frontClock.elapsed() < kClipboardWaitMs)
                  : m_pasteClock.elapsed() < kFocusWaitMs)
            return;
        m_focusTimer.stop();
        const std::unique_ptr<paste::Guard> guard = std::move(m_pasteGuard); // done with either way
        const DWORD current = ::GetClipboardSequenceNumber();
        if (current != m_pasteSequence) {
            cancelOverwrittenPaste(current);
            return;
        }
        // File lists go into an upload dialog's name field, even if its folder
        // list held focus. Never send Ctrl+V there: it could copy files into
        // that folder. Leave Open to the user, as a normal paste would (#57).
        const auto dialogKind
            = front && !m_write.files.isEmpty() ? filedialog::kind(m_pasteWindow) : filedialog::Kind::None;
        // A program run as administrator: Windows drops the keys Win顺 would
        // press there, the index service's helper presses them (GitHub #277).
        // Not its file dialogs' name field, which only that program may fill.
        const bool elevated = front && integrity::higherThanOurs(m_pasteWindow);
        if (elevated && dialogKind != filedialog::Kind::None) {
            failPaste(elevatedHint());
            return;
        }
        if (elevated) {
            pasteThroughService(m_pasteWindow);
            return;
        }
        if (dialogKind == filedialog::Kind::Open || dialogKind == filedialog::Kind::Legacy) {
            const HWND target = m_pasteWindow;
            const DWORD expected = m_pasteSequence;
            const QString names = clipfiles::fileNames(m_write.files);
            if (!m_filePasteWorker)
                m_filePasteWorker = std::make_unique<ComWorker>();
            m_filePasteWorker->post([this, target, names, expected] {
                const DWORD current = ::GetClipboardSequenceNumber();
                const bool ok = current == expected && !names.isEmpty() && paste::isForeground(target)
                    && filedialog::setFileName(target, names.toStdWString());
                QMetaObject::invokeMethod(
                    this,
                    [this, ok, current, expected] {
                        if (current != expected) {
                            cancelOverwrittenPaste(current);
                            return;
                        }
                        m_pasting = false;
                        if (!ok)
                            flash(tr("已复制文件，但未能填写上传窗口的文件名，请重试"));
                    },
                    Qt::QueuedConnection);
            });
            return;
        }
        m_pasting = false;
        if (front) {
            const auto result = paste::sendPasteKeys(
                m_pasteWindow, guard.get(), &::SendInput, m_pasteSequence, m_shiftInsertApps);
            if (result.error == ERROR_REVISION_MISMATCH) {
                cancelOverwrittenPaste(::GetClipboardSequenceNumber());
                return;
            }
            diagnostics::record(u"clipboard-paste"_s,
                {{u"sent"_s, int(result.sent)}, {u"requested"_s, int(result.requested)},
                 {u"error"_s, qint64(result.error)}, {u"reactivated"_s, m_reactivated},
                 {u"sequence_written"_s, qint64(m_pasteSequence)}, {u"sequence_before_delivery"_s, qint64(current)},
                 // Photoshop and the like: whether the keys waited for its read (#432).
                 {u"route"_s, QString::fromLatin1(m_route)},
                 {u"reads_on_activation"_s, paste::readsClipboardOnActivation(m_pasteWindow)},
                 {u"front_ms"_s, m_frontClock.isValid() ? m_frontClock.elapsed() : qint64(-1)},
                 {u"method"_s, result.method == paste::Result::Method::EditMessage ? u"edit-message"_s
                     : result.method == paste::Result::Method::Keys ? u"keys"_s : u"failed"_s}});
            if (!result)
                failPaste(tr("内容已复制，自动粘贴失败，请按 Ctrl+V 粘贴"));
        } else {
            // Why, for the journal: which window has the front instead, by its
            // class alone, and whether the one wanted is an administrator's.
            wchar_t frontClass[64] {};
            ::GetClassNameW(::GetForegroundWindow(), frontClass, static_cast<int>(std::size(frontClass)));
            diagnostics::record(u"clipboard-paste"_s,
                {{u"method"_s, u"failed"_s}, {u"reason"_s, u"not-in-front"_s},
                 {u"front_class"_s, QString::fromWCharArray(frontClass)},
                 {u"elevated"_s, integrity::higherThanOurs(m_pasteWindow)}});
            failPaste(tr("已复制。那个窗口没有回到前面，请自己按 Ctrl+V 粘贴"));
        }
    });
    m_returnTimer.setInterval(10ms);
    connect(&m_returnTimer, &QTimer::timeout, this, [this] {
        if (m_returning.item && !m_returning.item->hasActiveFocus() && m_returnClock.elapsed() < kFieldWaitMs)
            return;
        fillField();
    });
    refresh();
    syncEntryHotkeys();
}

void Clipboard::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    if (active && m_watcher)
        m_watcher->recordHeldNow(); // a picture or files just copied: listed at the top, not a moment late
    emit activeChanged();
}

void Clipboard::setKeysRouted(bool routed)
{
    if (m_keysRouted == routed)
        return;
    m_keysRouted = routed;
    refreshStatus();
    emit keysRoutedChanged();
}

void Clipboard::setPinned(bool pinned)
{
    if (m_pinned == pinned)
        return;
    m_pinned = pinned;
    refreshStatus();
    emit pinnedChanged();
}

void Clipboard::setPreviewOpen(bool open)
{
    if (m_previewOpen == open)
        return;
    m_previewOpen = open;
    m_store->setValue(u"preview"_s, open ? u"open"_s : u"closed"_s);
    emit previewOpenChanged();
}

void Clipboard::setPreviewRestore(bool on)
{
    if (m_previewRestore == on)
        return;
    m_previewRestore = on;
    emit previewOpenChanged();
}

void Clipboard::setMaskSecrets(bool on)
{
    m_store->setMaskSecrets(on);
}

void Clipboard::setLinkTitles(bool on)
{
    if (m_store->linkTitles() == on)
        return;
    m_store->setLinkTitles(on);
    if (on)
        m_pagesAsked.removeIf([this](const auto& asked) { return !m_pagesReading.contains(asked.key()); }); // asked again
    if (m_store->isOpen())
        refresh(); // the rows go by the other now, and a search finds others
}

bool Clipboard::pageReading(const Clip& link) const
{
    if (!m_store->linkTitles() || link.kind != ClipKind::Link || link.masked || !link.title.isEmpty())
        return false;
    if (const auto asked = m_pagesAsked.constFind(link.id); asked != m_pagesAsked.constEnd() && *asked == link.hash)
        return m_pagesReading.contains(link.id);
    const QString address = linkpage::address(link.text);
    if (address.isEmpty())
        return false;
    m_pagesAsked.insert(link.id, link.hash);
    m_pagesReading.insert(link.id);
    std::thread([self = QPointer<Clipboard>(const_cast<Clipboard*>(this)), id = link.id, hash = link.hash, address,
                    reader = m_pageReader ? m_pageReader : PageReader([](const QString& page) { return linkpage::fetch(page, "Clipboard"); })] {
        const linkpage::Page page = reader(address);
        QMetaObject::invokeMethod(qApp, [self, id, hash, page] {
            if (self)
                self->pageArrived(id, hash, page);
        }, Qt::QueuedConnection);
    }).detach();
    return true;
}

void Clipboard::pageArrived(qint64 id, const QByteArray& hash, const linkpage::Page& page)
{
    m_pagesReading.remove(id);
    const Clip* link = m_store->clip(id);
    if (!link || link->hash != hash)
        return; // gone, or its words changed meanwhile: another address
    if (!page.empty())
        m_store->setPage(id, page.title, page.summary);
    m_model.pageRead(id); // also when nothing came: the preview no longer says it is being read
}

void Clipboard::setPreviewWidth(int width)
{
    width = std::max(0, width);
    if (m_previewWidth == width)
        return;
    m_previewWidth = width;
    m_store->setValue(u"previewWidth"_s, QString::number(width));
    emit previewWidthChanged();
}

void Clipboard::setPictureWords(bool shown)
{
    if (m_pictureWords == shown)
        return;
    m_pictureWords = shown;
    m_store->setValue(u"pictureWords"_s, shown ? u"shown"_s : u"folded"_s);
    emit pictureWordsChanged();
}

void Clipboard::setListWidth(int width)
{
    width = std::clamp(width, 360, 1600);
    if (m_listWidth == width)
        return;
    m_listWidth = width;
    m_store->setValue(u"listWidth"_s, QString::number(width));
    emit listWidthChanged();
}

void Clipboard::setWindowHeight(int height)
{
    height = std::clamp(height, 0, 4320);
    if (m_windowHeight == height)
        return;
    m_windowHeight = height;
    m_store->setValue(u"windowHeight"_s, QString::number(height));
    emit windowHeightChanged();
}

void Clipboard::setPinnedFirst(bool on)
{
    if (m_pinnedFirst == on)
        return;
    m_pinnedFirst = on;
    m_store->setValue(u"order"_s, on ? u"pinnedFirst"_s : u"newest"_s);
    emit pinnedFirstChanged();
    refresh(true);
    emit listChanged();
    flash(on ? tr("固定的内容始终排在最前") : tr("平时按时间排列，搜索时固定优先"));
}

void Clipboard::setField(QQuickItem* field, const QString& name)
{
    const bool had = m_field.item;
    m_field = {};
    if (field) {
        // Read through the input method queries, as a text field answers
        // them: block-relative positions, which is what textfield::select
        // takes back (the whole text, in a TextInput).
        m_field.item = field;
        m_field.name = name;
        m_field.cursor = field->inputMethodQuery(Qt::ImCursorPosition).toInt();
        m_field.anchor = field->inputMethodQuery(Qt::ImAnchorPosition).toInt();
        m_field.oneLine = textfield::isOneLine(field);
    }
    if (had || field)
        emit fieldChanged();
}

void Clipboard::setNumberKeys(const QString& keys)
{
    const QString held = keys == u"off" ? QString() : keys;
    if (held == m_numberKeys)
        return;
    m_numberKeys = held;
    emit numberKeysChanged();
}

QVariantMap Clipboard::actionKeys() const
{
    QVariantMap map;
    for (const clipkeys::ActionInfo& a : clipkeys::kActions) {
        const QKeyCombination k = m_keys.key(a.action);
        const bool set = k.key() != Qt::Key_unknown;
        map.insert(QString::fromLatin1(a.id), QVariantMap {
            {u"text"_s, set ? m_keys.text(a.action) : QString()},
            {u"key"_s, set ? int(k.key()) : 0},
            {u"modifiers"_s, set ? int(k.keyboardModifiers().toInt()) : 0},
        });
    }
    return map;
}

void Clipboard::setActionKeys(const ClipboardKeys& keys)
{
    if (m_keys == keys)
        return;
    m_keys = keys;
    emit actionKeysChanged();
}

void Clipboard::setRowOptions(const QString& clickAction, const QString& pictureSize, const QString& uiSize)
{
    if (clickAction == m_clickAction && pictureSize == m_pictureSize && uiSize == m_uiSize)
        return;
    m_clickAction = clickAction;
    m_pictureSize = pictureSize;
    m_uiSize = uiSize;
    emit rowOptionsChanged();
    refreshStatus(); // pinned, it says what a click does
}

void Clipboard::setPastePlain(bool plain)
{
    if (plain == m_pastePlain)
        return;
    m_pastePlain = plain;
    emit rowOptionsChanged();
    refreshStatus();
}

void Clipboard::setTypeTextPaste(bool on)
{
    m_typeTextPaste = on;
}

void Clipboard::setLayoutOptions(bool flipAbove, bool searchFar, bool searchBox)
{
    if (flipAbove == m_flipAbove && searchFar == m_searchFar && searchBox == m_searchBox)
        return;
    m_flipAbove = flipAbove;
    m_searchFar = searchFar;
    m_searchBox = searchBox;
    if (!searchBox)
        setQuery({}); // nothing left searched for with no box to see it in
    emit layoutOptionsChanged();
}

void Clipboard::setSimple(bool on)
{
    if (on == m_simple)
        return;
    m_simple = on;
    emit layoutOptionsChanged();
}

void Clipboard::setListOptions(bool hoverPreview, bool rowButtons)
{
    if (m_hoverPreview == hoverPreview && m_rowButtons == rowButtons)
        return;
    m_hoverPreview = hoverPreview;
    m_rowButtons = rowButtons;
    emit layoutOptionsChanged();
}

void Clipboard::setSearchLogo(bool on)
{
    if (on == m_searchLogo)
        return;
    m_searchLogo = on;
    emit layoutOptionsChanged();
}

void Clipboard::setHoldToStep(bool on)
{
    if (m_holdToStep == on)
        return;
    m_holdToStep = on;
    emit holdChanged();
}

void Clipboard::beginSteps(const QString& keys)
{
    m_holding = true;
    m_heldId = 0;
    m_holdHint = false;
    m_holdPicked = false;
    m_heldOther = false;
    m_holdKeys = keys;
    emit holdChanged();
}

void Clipboard::step()
{
    if (!m_holding)
        return;
    // One older than the entry it is on (the first as it opened, until a
    // step; the first row if the list was empty then).
    const int row = hotkeysteps::stepRow(m_heldId ? m_model.rowOf(m_heldId) : 0, m_model.count());
    if (row >= 0) {
        m_heldId = m_model.idAt(row);
        m_heldOther = false;
        emit stepped(row);
    }
    if (!m_holdHint) {
        m_holdHint = true;
        emit holdChanged();
    }
}

void Clipboard::holdFirst()
{
    if (!m_holding || m_holdHint)
        return;
    if (!m_heldId && m_model.count() > 0) {
        m_heldId = m_model.idAt(0);
        emit stepped(0);
    }
    m_holdHint = true;
    emit holdChanged();
}

void Clipboard::pickHeld(int row, bool other)
{
    if (!m_holding || row < 0 || row >= m_model.count())
        return;
    m_heldId = m_model.idAt(row);
    m_heldOther = other;
    m_holdPicked = true;
    if (!m_holdHint) {
        m_holdHint = true;
        emit holdChanged();
    }
    emit holdPicked();
}

std::vector<const Clip*> Clipboard::heldClips() const
{
    if (!m_holding)
        return {};
    // As Enter: the rows picked during the hold, if any are; else the entry
    // it is on. On no entry: the list was empty as it opened; the first row,
    // if one came in since.
    if (m_holdPicked && m_model.selectedCount() > 0)
        return m_model.selection();
    const int row = m_heldId ? m_model.rowOf(m_heldId) : (m_model.count() > 0 ? 0 : -1);
    if (const Clip* c = row >= 0 ? m_model.at(row) : nullptr)
        return {c};
    return {};
}

bool Clipboard::finishSteps(std::unique_ptr<paste::Guard> guard)
{
    if (!m_holding)
        return false;
    const std::vector<const Clip*> clips = heldClips();
    const bool gone = m_heldId != 0 && clips.empty();
    const bool other = m_heldOther;
    endSteps();
    if (clips.empty() || m_pasting) {
        if (gone) // nothing to say for an empty list
            flash(tr("那一条已不在列表里，没有粘贴"));
        return false;
    }
    m_nextGuard = std::move(guard);
    pasteClips(clips, other);
    m_nextGuard.reset(); // not taken: no paste keys (a field of Win顺's own, one in progress)
    return true;
}

void Clipboard::endSteps()
{
    if (!m_holding)
        return;
    m_holding = false;
    m_heldId = 0;
    m_holdHint = false;
    m_holdPicked = false;
    m_heldOther = false;
    emit holdChanged();
}

int Clipboard::heldRow() const
{
    return m_holding && m_heldId ? m_model.rowOf(m_heldId) : -1;
}

void Clipboard::setLetterJump(bool on, const QString& key, const QString& keys)
{
    if (m_letterJump == on && m_letterJumpKey == key && m_letterJumpKeys == keys)
        return;
    m_letterJump = on;
    m_letterJumpKey = key;
    m_letterJumpKeys = keys;
    emit numberKeysChanged();
}

void Clipboard::setLetterJumpOnOpen(bool on)
{
    if (on == m_letterJumpOnOpen)
        return;
    m_letterJumpOnOpen = on;
    emit numberKeysChanged();
}

void Clipboard::setLetterJumpOnOpenDelayMs(int delayMs)
{
    if (m_letterJumpOnOpenDelayMs == delayMs)
        return;
    m_letterJumpOnOpenDelayMs = delayMs;
    emit numberKeysChanged();
}

void Clipboard::setNumberHints(const QString& hints)
{
    if (m_numberHints == hints)
        return;
    m_numberHints = hints;
    emit numberKeysChanged();
}

void Clipboard::setNumberKeysLeft(unsigned digits)
{
    if (digits == m_numberKeysLeft)
        return;
    m_numberKeysLeft = digits;
    emit numberKeysChanged();
}

void Clipboard::setState(bool recording, bool paused, const QString& shortcut)
{
    if (m_recording == recording && m_paused == paused && m_shortcut == shortcut)
        return;
    m_recording = recording;
    m_paused = paused;
    m_shortcut = shortcut;
    if (recording && !paused && m_store->isOpen()) {
        m_backlogTimer.start();
    } else {
        m_backlogTimer.stop();
        m_recognizer.cancel();
        m_rereading.clear();
    }
    refreshStatus();
    emit stateChanged();
}

void Clipboard::setQuery(const QString& query)
{
    if (m_query == query)
        return;
    m_query = query;
    emit queryChanged();
    refresh(true);
    emit listChanged();
}

std::vector<Clipboard::Category> Clipboard::categoryList() const
{
    // 全部 first (the resting choice the style draws as 全部), then 固定 and
    // custom groups in their own order (m_tabOrder), then any groups added
    // since. Content-type filtering (文本/链接/图片/文件) lives orthogonally in
    // typeFilter so groups never compete with built-in type chips for width.
    std::vector<Category> list;
    const auto add = [&list](const Category& category) {
        for (const Category& had : list) {
            if (tabKey(had) == tabKey(category))
                return;
        }
        list.push_back(category);
    };
    add({ClipFilter::Category::All});
    for (const QString& key : m_tabOrder) {
        if (key == u"all"_s || m_tabHidden.contains(key))
            continue;
        if (const auto category = categoryForKey(key))
            add(*category);
    }
    // 固定 is a group in the store, a built-in tab in the row: put away like one.
    for (const ClipGroup& group : m_store->groups()) {
        if (group.id == ClipStore::kPinned && m_tabHidden.contains(u"pinned"_s))
            continue;
        add({ClipFilter::Category::Group, group.id});
    }
    return list;
}

std::optional<Clipboard::Category> Clipboard::categoryForKey(const QString& key) const
{
    using Kind = ClipFilter::Category;
    if (key == u"all"_s)
        return Category {Kind::All};
    if (key == u"pinned"_s)
        return Category {Kind::Group, ClipStore::kPinned};
    if (key.startsWith(u"group:"_s)) {
        bool ok = false;
        const qint64 id = key.mid(6).toLongLong(&ok);
        if (ok && m_store->group(id))
            return Category {Kind::Group, id};
    }
    return std::nullopt;
}

QString Clipboard::typeKey(ClipFilter::Category kind)
{
    switch (kind) {
    case ClipFilter::Category::Text:
        return u"text"_s;
    case ClipFilter::Category::Links:
        return u"links"_s;
    case ClipFilter::Category::Images:
        return u"images"_s;
    case ClipFilter::Category::Files:
        return u"files"_s;
    case ClipFilter::Category::All:
    case ClipFilter::Category::Group:
        break;
    }
    return u"all"_s;
}

std::optional<ClipFilter::Category> Clipboard::typeForKey(QStringView key)
{
    if (key == u"all")
        return ClipFilter::Category::All;
    if (key == u"text")
        return ClipFilter::Category::Text;
    if (key == u"links")
        return ClipFilter::Category::Links;
    if (key == u"images")
        return ClipFilter::Category::Images;
    if (key == u"files")
        return ClipFilter::Category::Files;
    return std::nullopt;
}

QString Clipboard::typeFilter() const
{
    return typeKey(m_typeFilter);
}

void Clipboard::setTypeFilter(const QString& type)
{
    const ClipFilter::Category next = typeForKey(type).value_or(ClipFilter::Category::All);
    if (next == m_typeFilter)
        return;
    m_typeFilter = next;
    emit typeFilterChanged();
    refresh(true);
    emit listChanged();
}

QString Clipboard::categoryTitle(const Category& c) const
{
    switch (c.kind) {
    case ClipFilter::Category::All:
        return tr("全部");
    case ClipFilter::Category::Text:
        return tr("文本");
    case ClipFilter::Category::Links:
        return tr("链接");
    case ClipFilter::Category::Images:
        return tr("图片");
    case ClipFilter::Category::Files:
        return tr("文件");
    case ClipFilter::Category::Group:
        break;
    }
    const ClipGroup* g = m_store->group(c.group);
    return c.group == ClipStore::kPinned ? tr("固定") : g ? g->name : QString();
}

QString Clipboard::tabKey(const Category& c)
{
    switch (c.kind) {
    case ClipFilter::Category::All:
        return u"all"_s;
    case ClipFilter::Category::Text:
        return u"text"_s;
    case ClipFilter::Category::Links:
        return u"links"_s;
    case ClipFilter::Category::Images:
        return u"images"_s;
    case ClipFilter::Category::Files:
        return u"files"_s;
    case ClipFilter::Category::Group:
        break;
    }
    return c.group == ClipStore::kPinned ? u"pinned"_s : u"group:"_s + QString::number(c.group);
}

int Clipboard::tabIndex(const QString& key) const
{
    const std::vector<Category> list = categoryList();
    const auto found = std::ranges::find(list, key, [](const Category& c) { return tabKey(c); });
    return found == list.end() ? -1 : static_cast<int>(found - list.begin());
}

void Clipboard::saveTabs() const
{
    m_store->setValue(u"tabs"_s,
        QString::fromUtf8(QJsonDocument(QJsonObject {
            {u"order"_s, QJsonArray::fromStringList(m_tabOrder)},
            {u"hidden"_s, QJsonArray::fromStringList(m_tabHidden)},
        }).toJson(QJsonDocument::Compact)));
}

void Clipboard::hideTab(const QString& key)
{
    const std::optional<Category> category = key == u"all"_s ? std::nullopt : categoryForKey(key);
    if (!category || m_tabHidden.contains(key))
        return;
    if (category->kind == ClipFilter::Category::Group && category->group != ClipStore::kPinned)
        return; // a group goes by 删除分组, which takes its entries too
    m_tabHidden.append(key);
    saveTabs();
    if (m_openTab == key) { // the tab the window opens on: 全部 again, in the settings too
        setOpenTab(u"all"_s);
        emit openTabChosen(m_openTab);
    }
    refresh(); // the tab shown, if it is this one, is 全部 now: the rows go too
    emit categoriesChanged();
}

void Clipboard::restoreTab(const QString& key)
{
    if (!m_tabHidden.removeOne(key))
        return;
    saveTabs();
    refresh(); // back where its order puts it; the tab shown stays the one it is
    emit categoriesChanged();
}

bool Clipboard::categoryIsGroup() const
{
    const std::vector<Category> list = categoryList();
    return list[static_cast<std::size_t>(std::clamp(m_category, 0, static_cast<int>(list.size()) - 1))].kind
        == ClipFilter::Category::Group;
}

void Clipboard::moveTab(int from, int to)
{
    const std::vector<Category> list = categoryList();
    if (from <= 0 || to <= 0 || from >= static_cast<int>(list.size()) || to >= static_cast<int>(list.size()) || from == to)
        return; // 全部 stays first
    const QString moved = tabKey(list[static_cast<std::size_t>(from)]);
    const QString over = tabKey(list[static_cast<std::size_t>(to)]);
    QStringList order = m_tabOrder;
    for (const Category& c : list) {
        if (!order.contains(tabKey(c)))
            order.append(tabKey(c));
    }
    order.removeAll(moved);
    int at = order.indexOf(over);
    if (at < 0)
        at = order.size();
    if (from < to)
        ++at; // past it, the way it went
    order.insert(at, moved);
    m_tabOrder = std::move(order);
    saveTabs();
    refresh(); // the tab shown stays the one it is
    emit categoriesChanged();
}

QVariantList Clipboard::categories() const
{
    QVariantList list;
    for (const Category& c : categoryList()) {
        list.append(QVariantMap {
            {u"title"_s, categoryTitle(c)},
            {u"group"_s, c.group},
            {u"pinned"_s, c.group == ClipStore::kPinned},
            {u"size"_s, c.group != 0 ? m_store->groupSize(c.group) : 0},
        });
    }
    return list;
}

QVariantList Clipboard::openTabChoices() const
{
    QVariantList list;
    const auto add = [&list](const QString& value, const QString& text) {
        list.append(QVariantMap {{u"value"_s, value}, {u"text"_s, text}});
    };
    const std::vector<Category> tabs = categoryList();
    add(tabKey(tabs.front()), categoryTitle(tabs.front()));
    add(u"last"_s, tr("上次看的"));
    for (auto c = std::next(tabs.begin()); c != tabs.end(); ++c)
        add(tabKey(*c), categoryTitle(*c));
    return list;
}

void Clipboard::setCategory(int category)
{
    const std::vector<Category> list = categoryList();
    category = std::clamp(category, 0, static_cast<int>(list.size()) - 1);
    if (category == m_category)
        return;
    m_category = category;
    m_categoryKey = tabKey(list[static_cast<std::size_t>(category)]);
    emit categoryChanged();
    refresh(true);
    emit listChanged();
}

void Clipboard::cycleCategory(int delta)
{
    const int n = static_cast<int>(categoryList().size());
    setCategory(((m_category + delta) % n + n) % n);
}

bool Clipboard::enterGroup(qint64 group)
{
    if (group <= 0 || !m_store->group(group))
        return false;
    const auto categories = categoryList();
    const auto found = std::ranges::find(categories, group, &Category::group);
    if (found == categories.end())
        return false;
    m_category = static_cast<int>(found - categories.begin());
    m_categoryKey = tabKey(*found);
    m_query.clear();
    m_model.clearSelection();
    emit queryChanged();
    emit categoryChanged();
    refresh(true);
    emit listChanged();
    return true;
}

void Clipboard::refresh(bool reset)
{
    // The tab shown stays the one it is when tabs come and go (a group made
    // or removed, another hidden, the row reordered): 全部 when it is gone.
    const std::vector<Category> list = categoryList();
    int index = -1;
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        if (tabKey(list[static_cast<std::size_t>(i)]) == m_categoryKey) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        m_categoryKey = u"all"_s;
        index = 0;
        reset = true;
    }
    if (index != m_category) {
        m_category = index;
        emit categoryChanged();
    }
    const Category& category = list[static_cast<std::size_t>(std::clamp(m_category, 0, static_cast<int>(list.size()) - 1))];
    const QString query = m_query.trimmed();
    // A group's own order is set by moving its rows, but not in a search or
    // type-filtered view: hidden rows sit in between.
    const bool group = category.kind == ClipFilter::Category::Group;
    const bool typeFiltered = m_typeFilter != ClipFilter::Category::All;
    int pinnedLeading = 0;
    const std::vector<int> found = m_store->find(
        {category.kind, category.group, query, m_pinnedFirst, false, m_typeFilter}, &pinnedLeading);
    m_model.setOrdering(pinnedLeading,
        !query.isEmpty() || typeFiltered ? ClipModel::Movable::None
            : group                      ? ClipModel::Movable::All
            : m_pinnedFirst              ? ClipModel::Movable::Pinned
                                         : ClipModel::Movable::None);
    m_model.setRows(found, query, reset);
    refreshSourceChoices(query);
    refreshStatus();
}

void Clipboard::syncEntryHotkeys()
{
    // The entries' own shortcuts, for App to register: given, taken away,
    // or gone with their entry (deleted, expired, put back by undo).
    std::vector<std::pair<qint64, QString>> hotkeys;
    QVariantMap letters;
    for (const Clip& c : m_store->clips()) {
        if (c.panelOnly())
            letters.insert(c.hotkeyText(), c.id);
        else if (!c.hotkey.isEmpty())
            hotkeys.emplace_back(c.id, c.hotkey);
    }
    if (hotkeys != m_entryHotkeys || letters != m_entryLetters) {
        m_entryLetters = std::move(letters);
        m_entryHotkeys = std::move(hotkeys);
        emit entryHotkeysChanged();
    }
}

void Clipboard::refreshSourceChoices(const QString& query)
{
    const ClipMatcher matcher(query);
    QVariantList choices;
    if (matcher.namesSource()) {
        // The one the search names in full ("@微信"), which a click takes away again.
        QStringList named;
        for (const QString& word : QString(query).replace(QChar(0x3000), u' ').split(u' ', Qt::SkipEmptyParts)) {
            if (word.startsWith(u'@'))
                named.append(word);
        }
        const std::vector<ClipSource> sources = clipSources(m_store->clips());
        // One named in full: all of them stay, to go to another by a click or Tab.
        const bool chosen = std::ranges::any_of(sources, [&](const ClipSource& source) {
            return named.contains(clipSourceWord(source.name), Qt::CaseInsensitive);
        });
        for (const ClipSource& source : sources) {
            if (!chosen && !matcher.matchesSource(source.name))
                continue;
            const QString word = clipSourceWord(source.name);
            choices.append(QVariantMap {
                {u"name"_s, source.name},
                {u"icon"_s, source.path.isEmpty() ? QString() : FileIconProvider::iconUrl(source.path, false)},
                {u"count"_s, source.count},
                {u"word"_s, word},
                {u"chosen"_s, named.contains(word, Qt::CaseInsensitive)},
            });
        }
    }
    if (matcher.namesSource() == m_namingSource && choices == m_sourceChoices)
        return;
    m_namingSource = matcher.namesSource();
    m_sourceChoices = std::move(choices);
    emit sourceChoicesChanged();
}

bool Clipboard::sourceNamed(const QString& word) const
{
    return std::ranges::any_of(m_sourceChoices, [&](const QVariant& choice) {
        const QVariantMap map = choice.toMap();
        return map.value(u"chosen"_s).toBool() && map.value(u"word"_s).toString().compare(word, Qt::CaseInsensitive) == 0;
    });
}

void Clipboard::chooseSource(const QString& word)
{
    // The words as they are, the program named before them: that one alone,
    // or none when it is the one named already.
    QStringList words;
    bool had = false;
    for (const QString& typed : QString(m_query).replace(QChar(0x3000), u' ').split(u' ', Qt::SkipEmptyParts)) {
        if (!typed.startsWith(u'@'))
            words.append(typed);
        else if (typed.compare(word, Qt::CaseInsensitive) == 0)
            had = true;
    }
    if (!had && word.size() > 1)
        words.prepend(word);
    setQuery(words.isEmpty() ? QString() : words.join(u' ') + u' '); // the next word typed is its own
}

void Clipboard::refreshRecognition()
{
    m_refreshRecognition = !m_recognizer.refreshEngine();
    if (!m_refreshRecognition)
        m_backlogTimer.start(0);
}

void Clipboard::historyChanged()
{
    refresh();
    syncEntryHotkeys();
    emit categoriesChanged(); // the sizes of the groups
}

void Clipboard::takeCrashedReading()
{
    const CrashedReading crashed = ws::takeCrashedReading(m_store->folder() + u"/reading-picture"_s, m_store->value(kCrashedReading));
    if (!crashed.id)
        return;
    if (!crashed.giveUp) {
        m_crashedReading = crashed.id; // once more, after the others
        m_store->setValue(kCrashedReading, QString::number(crashed.id));
        return;
    }
    // Twice: never again. Its size and kind for the diagnostics, not what it shows.
    const QString file = m_store->imagePath(crashed.id);
    QImageReader reader(file);
    const QSize size = reader.size();
    diagnostics::record(u"clipboard-picture-not-read"_s,
        {{u"width"_s, size.width()}, {u"height"_s, size.height()}, {u"format"_s, QString::fromLatin1(reader.format())},
            {u"kb"_s, QFileInfo(file).size() / 1024}});
    qWarning("Clipboard: a picture (%d x %d) ended the program twice while its words were read; it is left without them",
        size.width(), size.height());
    m_store->setValue(kCrashedReading, {});
    m_store->setPictureText(crashed.id, {});
    m_model.pictureRead(crashed.id);
}

void Clipboard::loadHistoryState()
{
    m_separator = m_store->value(u"separator"_s);
    if (!kSeparators.contains(m_separator))
        m_separator = kSeparators.constFirst();
    m_previewOpen = m_store->value(u"preview"_s) == u"open"_s;
    m_previewWidth = std::max(0, m_store->value(u"previewWidth"_s).toInt());
    m_pictureWords = m_store->value(u"pictureWords"_s) == u"shown"_s;
    const int savedWidth = m_store->value(u"listWidth"_s).toInt();
    m_listWidth = savedWidth >= 360 && savedWidth <= 1600 ? savedWidth : 480;
    m_windowHeight = std::clamp(m_store->value(u"windowHeight"_s).toInt(), 0, 4320);
    m_pinnedFirst = m_store->value(u"order"_s) == u"pinnedFirst"_s;
    m_lastTab = m_store->value(kLastTab);
    // The tabs' order and the built-in ones put away (moveTab, hideTab); what
    // is missing at either end is added as the row builds (categoryList).
    const QJsonObject tabs = QJsonDocument::fromJson(m_store->value(u"tabs"_s).toUtf8()).object();
    m_tabOrder.clear();
    for (const QJsonValue& key : tabs.value(u"order"_s).toArray()) {
        const QString text = key.toString();
        if (!text.isEmpty() && !m_tabOrder.contains(text))
            m_tabOrder.append(text);
    }
    m_tabHidden.clear();
    for (const QJsonValue& key : tabs.value(u"hidden"_s).toArray()) {
        const QString text = key.toString();
        if (text != u"all"_s && categoryForKey(text) && !m_tabHidden.contains(text))
            m_tabHidden.append(text);
    }
}

void Clipboard::resumeHistory()
{
    loadHistoryState();
    emit separatorChanged();
    emit previewOpenChanged();
    emit previewWidthChanged();
    emit pictureWordsChanged();
    emit listWidthChanged();
    emit windowHeightChanged();
    emit pinnedFirstChanged();
    historyChanged();
    if (m_recording && !m_paused)
        m_backlogTimer.start();
}

void Clipboard::suspendHistory()
{
    m_backlogTimer.stop();
    m_recognizer.cancel();
    m_rereading.clear();
    dropUndo();
    m_model.setRows({}, {}, true);
    m_model.clearSelection();
    syncEntryHotkeys();
    emit listChanged();
}

void Clipboard::refreshStatus()
{
    QString status;
    if (m_paused)
        status = tr("已暂停记录，在托盘菜单里可以继续");
    else if (!m_recording)
        status = tr("没有在记录剪贴板");
    else {
        status = !m_query.trimmed().isEmpty() || m_category != 0 || m_typeFilter != ClipFilter::Category::All
            ? tr("%Ln 条", nullptr, m_model.count()) : tr("共 %Ln 条", nullptr, total());
        // Pinned and the keys not coming here: the mouse is how an entry gets used.
        if (m_pinned && !m_keysRouted) {
            const QString how = m_clickAction == u"copy" ? tr("%1 · 单击复制")
                : m_clickAction == u"paste"              ? (m_pastePlain ? tr("%1 · 单击粘贴纯文本") : tr("%1 · 单击粘贴"))
                                                         : (m_pastePlain ? tr("%1 · 双击粘贴纯文本") : tr("%1 · 双击粘贴"));
            status = how.arg(status);
        }
    }
    if (status != m_status) {
        m_status = status;
        emit statusChanged();
    }
}

void Clipboard::flash(const QString& message)
{
    m_flash = message;
    m_flashTimer.start();
    emit statusChanged();
}

QString Clipboard::elevatedHint()
{
    return tr("已复制。那个程序以管理员身份运行，Win顺 没法替它粘贴：回到它那里按 Ctrl+V");
}

void Clipboard::pasteThroughService(HWND target)
{
    if (!m_elevatedPasteWorker)
        m_elevatedPasteWorker = std::make_unique<ComWorker>(ComWorker::Apartment::MultiThreaded);
    // Still pasting until it answers: the helper is started and waited for.
    const DWORD expected = m_pasteSequence;
    const bool shiftInsert = !m_shiftInsertApps.empty()
        && pastekeys::forTarget({}, paste::programNameOf(target), m_shiftInsertApps) == pastekeys::Keys::ShiftInsert;
    m_elevatedPasteWorker->post([this, target, expected, shiftInsert] {
        const servicepaste::Result result = servicepaste::paste(target, expected, shiftInsert);
        QMetaObject::invokeMethod(
            this,
            [this, result] {
                if (result.error == ERROR_REVISION_MISMATCH) {
                    cancelOverwrittenPaste(::GetClipboardSequenceNumber());
                    return;
                }
                m_pasting = false;
                diagnostics::record(u"clipboard-paste"_s,
                    {{u"method"_s, u"service"_s},
                     {u"outcome"_s, QString::fromLatin1(servicepaste::name(result.outcome))},
                     {u"error"_s, qint64(result.error)}, {u"sequence_written"_s, qint64(m_pasteSequence)}});
                switch (result.outcome) {
                case servicepaste::Outcome::Pasted:
                    break;
                case servicepaste::Outcome::NoService:
                    failPaste(tr("已复制。那个程序以管理员身份运行，装上索引服务后 Win顺 才能替它粘贴；这次请按 Ctrl+V"));
                    break;
                case servicepaste::Outcome::NotOffered:
                    failPaste(tr("已复制。那个程序以管理员身份运行，现在的索引服务还不能替这份 Win顺 粘贴；这次请按 Ctrl+V"));
                    break;
                case servicepaste::Outcome::Failed:
                    failPaste(tr("内容已复制，自动粘贴失败，请按 Ctrl+V 粘贴"));
                    break;
                }
            },
            Qt::QueuedConnection);
    });
}

void Clipboard::cancelOverwrittenPaste(DWORD current)
{
    diagnostics::record(u"clipboard-paste"_s,
        {{u"method"_s, u"cancelled"_s}, {u"reason"_s, u"clipboard-changed"_s},
         {u"route"_s, QString::fromLatin1(m_route)}, {u"sequence_written"_s, qint64(m_pasteSequence)},
         {u"sequence_before_delivery"_s, qint64(current)}});
    failPaste(tr("剪贴板已有新内容，已取消自动粘贴"));
}

void Clipboard::setPasteElevated(bool on)
{
    m_pasteElevated = on;
}

void Clipboard::setShiftInsertApps(const QStringList& apps)
{
    m_shiftInsertApps.clear();
    m_shiftInsertApps.reserve(static_cast<std::size_t>(apps.size()));
    for (const QString& app : apps) {
        const QString trimmed = app.trimmed();
        if (!trimmed.isEmpty())
            m_shiftInsertApps.push_back(trimmed.toStdWString());
    }
}

void Clipboard::failPaste(const QString& message)
{
    qInfo().noquote() << "Clipboard: paste not done:" << message; // what the user is told, nothing of what was copied
    m_keysTimer.stop();
    m_focusTimer.stop();
    m_typeCancel.store(true, std::memory_order_relaxed);
    m_typeText.clear();
    m_pasteGuard.reset();
    m_pasting = false;
    if (std::exchange(m_writeAnnounced, false))
        emit clipboardWritten(0);
    flash(message);
    if (m_into == Into::CurrentProgram || !m_active)
        emit quickPasteFailed(message);
}

void Clipboard::handleShown()
{
    offerSpot(false);
    m_flash.clear();
    m_flashTimer.stop();
    dropUndo();
    m_model.clearSelection();
    if (!m_query.isEmpty()) {
        m_query.clear();
        emit queryChanged();
    }
    // The tab it opens on (GitHub #404): 全部, the one it was left on, or the
    // one chosen; 全部 when that group is gone. A legacy type openTab ("images"
    // etc.) opens 全部 with that type filter active; otherwise the type filter
    // starts fresh on each opening.
    const QString wanted = m_openTab == u"last" ? m_lastTab : m_openTab;
    const ClipFilter::Category wantedType = wanted != u"all"
        ? typeForKey(wanted).value_or(ClipFilter::Category::All) : ClipFilter::Category::All;
    if (wantedType != m_typeFilter) {
        m_typeFilter = wantedType;
        emit typeFilterChanged();
    }
    const int open = std::max(0, tabIndex(wanted));
    if (open != m_category) {
        m_category = open;
        emit categoryChanged();
    }
    m_categoryKey = tabKey(categoryList()[static_cast<std::size_t>(m_category)]);
    // refresh() updates the clock and notifies the view even for the same
    // entries. Do not first redraw the list from the previous opening.
    m_model.invalidateFileProbes();
    refresh(true);
    // Its hotkey held (beginSteps, before this): on the first entry from
    // now on, not the first row, which a copy just coming in would take.
    if (m_holding && !m_heldId && m_model.count() > 0)
        m_heldId = m_model.idAt(0);
    emit categoriesChanged();
    emit listChanged();
    emit shown();
}

void Clipboard::handleHidden()
{
    // Where it was left, for 上次看的: kept whatever is chosen, so that choosing it is right at once.
    const std::vector<Category> list = categoryList();
    if (const QString left = tabKey(list[static_cast<std::size_t>(std::clamp(m_category, 0, static_cast<int>(list.size()) - 1))]);
        left != m_lastTab && m_store->isOpen()) {
        m_lastTab = left;
        m_store->setValue(kLastTab, left);
    }
    setSeen(false); // a document's handler unloaded
    setPinned(false);
    offerSpot(false);
    m_model.clearSelection();
    dropUndo();
    setField(nullptr, {}); // a paste on its way back to it has its own
}

void Clipboard::showFile(QQuickItem* area, const QString& path, bool isDir, bool dark)
{
    // A document's handler draws in the colours it was made with: made anew.
    if (area != m_fileArea || dark != m_fileDark)
        m_filePreview->close();
    m_fileArea = area;
    m_filePath = path;
    m_fileIsDir = isDir;
    m_fileDark = dark;
    m_filePreview->setDark(dark);
    placeFile();
}

void Clipboard::setSeen(bool seen)
{
    m_seen = seen;
    placeFile();
}

// The file in the area, the next row's following it as the arrows go (a
// document's handler waits until the row stays); none: closed, its handler
// let go of.
void Clipboard::placeFile()
{
    const QQuickWindow* window = m_fileArea ? m_fileArea->window() : nullptr;
    if (!m_seen || m_filePath.isEmpty() || !window || !window->isVisible() || !m_fileArea->isVisible()) {
        m_filePreview->close();
        return;
    }
    const QString name = QFileInfo(m_filePath).fileName();
    const FilePreview::Item item {m_filePath, name.isEmpty() ? QDir::toNativeSeparators(m_filePath) : name, m_fileIsDir};
    if (!m_filePreview->isOpen())
        m_filePreview->show(item);
    else
        m_filePreview->follow(item);
    m_filePreview->placeHandler();
}

void Clipboard::retranslate()
{
    m_model.retranslate();
    refreshStatus();
    emit categoriesChanged();
    emit separatorChanged();
}

std::vector<const Clip*> Clipboard::targets(int row) const
{
    if (row < 0 || (m_model.isSelected(row) && m_model.selectedCount() > 1))
        return m_model.selection();
    if (const Clip* c = m_model.at(row))
        return {c};
    return {};
}

std::vector<Clipboard::Picture> Clipboard::pictures(const std::vector<const Clip*>& clips)
{
    std::vector<Picture> found;
    for (const Clip* c : clips) {
        if (c->kind == ClipKind::Image) {
            found.push_back({.id = c->id, .animated = c->animated});
            continue;
        }
        const QStringList files = c->kind == ClipKind::Files ? c->files() : QStringList();
        if (files.isEmpty() || !std::ranges::all_of(files, [](const QString& file) { return isPinnablePicture(file); }))
            return {};
        for (const QString& file : files)
            found.push_back({.file = file});
    }
    return found;
}

void Clipboard::pinPictures(std::vector<Picture> pictures)
{
    if (std::ssize(pictures) > kPinAtOnce)
        pictures.resize(kPinAtOnce);
    int saving = 0;
    int gone = 0;
    std::erase_if(pictures, [&](const Picture& picture) {
        if (picture.id > 0) { // just copied, its file not written yet
            const bool pending = m_store->imagePending(picture.id);
            saving += pending;
            return pending;
        }
        // Copied in 微信 or QQ: a file of its own cache, which it may have cleared since.
        // A network path is not asked (it can hang): the plugin says if it cannot read it.
        const bool missing = isLocal(picture.file) && !QFileInfo::exists(picture.file);
        gone += missing;
        return missing;
    });
    int slot = 0;
    for (const Picture& picture : pictures)
        emit pinRequested(picture.id, picture.file, slot++);
    if (saving > 0)
        flash(tr("图片还在保存，请稍后再试"));
    else if (gone > 0)
        flash(pictures.empty() ? tr("这些文件已经不存在了") : tr("有 %Ln 个文件已经不存在了", nullptr, gone));
}

void Clipboard::editPicture(const Picture& picture)
{
    if (picture.id > 0 && m_store->imagePending(picture.id)) {
        flash(tr("图片还在保存，请稍后再试"));
        return;
    }
    if (picture.id == 0 && isLocal(picture.file) && !QFileInfo::exists(picture.file)) {
        flash(tr("这些文件已经不存在了"));
        return;
    }
    // The window goes first (its keys are given back), then the editing window takes the front.
    emit dismissRequested();
    emit editRequested(picture.id, picture.file);
}

QString Clipboard::separator() const
{
    if (m_separator == u"space")
        return u" "_s;
    if (m_separator == u"comma")
        return u", "_s;
    if (m_separator == u"tab")
        return u"\t"_s;
    if (m_separator == u"none")
        return {};
    return u"\r\n"_s;
}

QString Clipboard::separatorName() const
{
    if (m_separator == u"space")
        return tr("空格");
    if (m_separator == u"comma")
        return tr("逗号");
    if (m_separator == u"tab")
        return tr("Tab");
    if (m_separator == u"none")
        return tr("不分隔");
    return tr("换行");
}

void Clipboard::cycleSeparator()
{
    m_separator = kSeparators[(kSeparators.indexOf(m_separator) + 1) % kSeparators.size()];
    m_store->setValue(u"separator"_s, m_separator);
    emit separatorChanged();
}

ClipWrite Clipboard::writeFor(
    const std::vector<const Clip*>& clips, bool plainText, QString* problem, HWND target) const
{
    ClipWrite write;
    if (!clips.empty() && !plainText && filemanager::kindOf(target) == filemanager::Kind::Explorer
        && std::ranges::all_of(clips, [](const Clip* clip) { return clip->kind == ClipKind::Image; })) {
        const auto exported = clipfiles::images(*m_store, clips, m_dragFolder, tr("剪贴板图片"));
        write.files = exported.paths;
        if (clips.size() == 1)
            write.id = clips.front()->id;
        if (write.empty())
            *problem = tr("无法准备要粘贴的图片文件");
        return write;
    }
    if (clips.size() == 1) {
        const Clip& c = *clips.front();
        write.id = c.id;
        switch (c.kind) {
        case ClipKind::Image: {
            ClipPayload payload = m_store->payload(c.id); // its file written, if it was just copied
            if (!plainText) {
                write.imagePath = std::move(payload.imagePath);
                write.formats = std::move(payload.formats); // an equation: pasted from these
                // Chat and upload targets commonly accept animations as files.
                if (c.animated) {
                    const auto exported = clipfiles::images(*m_store, clips, m_dragFolder, tr("剪贴板图片"));
                    if (exported.error != clipfiles::Error::None) {
                        *problem = tr("无法准备要粘贴的图片文件");
                        return {};
                    }
                    write.files = exported.paths;
                }
                break;
            }
            // An equation has its text (Word's linear form); a picture none.
            for (const ClipFormat& format : unpackClipFormats(payload.formats)) {
                if (format.name != u"CF_UNICODETEXT"_s)
                    continue;
                write.text = QString::fromUtf16(reinterpret_cast<const char16_t*>(format.data.constData()),
                    format.data.size() / 2);
                if (const qsizetype end = write.text.indexOf(QChar()); end >= 0)
                    write.text.truncate(end);
            }
            if (write.text.trimmed().isEmpty()) {
                write.text.clear();
                *problem = tr("图片没有可以粘贴的文字");
            }
            break;
        }
        case ClipKind::Files: {
            QStringList files = c.files();
            if (plainText) {
                write.text = files.join(u"\r\n"_s);
                break;
            }
            files.removeIf([](const QString& f) { return isLocal(f) && !QFileInfo::exists(f); });
            if (files.isEmpty())
                *problem = tr("这些文件已经不存在了");
            write.files = files;
            break;
        }
        default: {
            ClipPayload payload = m_store->payload(c.id);
            write.text = std::move(payload.text);
            if (!plainText) {
                write.html = std::move(payload.html);
                write.rtf = std::move(payload.rtf);
                write.formats = std::move(payload.formats); // WPS's own copy (GitHub #367)
            }
            break;
        }
        }
        return write;
    }
    // Several: one paste of all of them, in the order they were picked.
    const ClipBundle joined = bundle(clips, [this](const Clip& c) { return m_store->payload(c.id).text; }, separator());
    if (!joined.files.isEmpty()) {
        if (plainText)
            write.text = joined.files.join(u"\r\n"_s);
        else
            write.files = joined.files;
    } else {
        write.text = joined.text;
    }
    if (write.empty())
        *problem = tr("图片只能一张一张地粘贴");
    return write;
}

void Clipboard::startPaste(ClipWrite write, Into into, std::vector<qint64> touched, QString done)
{
    // A paste of its own while the hotkey is held (a double click, a row's
    // button, Ctrl+C): letting go has nothing left to paste (finishSteps
    // ends the hold before it pastes).
    if (m_holding) {
        endSteps();
        emit holdInterrupted();
    }
    m_pasting = true;
    m_reactivated = false;
    m_route = "";
    m_write = std::move(write);
    m_into = into;
    m_pasteGuard = into == Into::Program ? std::move(m_nextGuard) : nullptr;
    if (into == Into::CurrentProgram)
        m_pasteWindow = m_target;
    m_touched = std::move(touched);
    m_doneMessage = std::move(done);
    m_pasteClock.start();
    // Only pasting into another program waits for modifier keys to be let go;
    // plain clipboard copies and own-field writes start immediately (unless
    // held off the native clipboard by PasteWriteProbe).
    if (m_holdWrites || m_into == Into::CurrentProgram || m_into == Into::Program)
        m_keysTimer.start();
    else
        beginWrite();
}

void Clipboard::beginWrite()
{
    m_keysTimer.stop();
    // On the clipboard first (the watcher's thread), then into the window.
    if (!std::exchange(m_writeAnnounced, true))
        emit clipboardWriteStarted();
    m_watcher->write(m_write, [this](std::optional<DWORD> sequence) {
        QMetaObject::invokeMethod(this, [this, sequence] { onWritten(sequence); }, Qt::QueuedConnection);
    });
    m_write.image = {}; // the watcher's from here: a full screen's pixels are not kept until the next paste
    m_write.delayedPng.reset();
}

void Clipboard::onWritten(std::optional<DWORD> sequence)
{
    if (std::exchange(m_writeAnnounced, false))
        emit clipboardWritten(sequence ? qint64(*sequence) : 0);
    // A field of Win顺's own gets its text from here, not through the
    // clipboard (which is written only to hold it after, as any paste
    // leaves it): no reason to stop.
    if (!sequence && m_into != Into::Field) {
        DWORD blockerPid = 0;
        if (const HWND holder = ::GetOpenClipboardWindow())
            ::GetWindowThreadProcessId(holder, &blockerPid);
        diagnostics::record(u"clipboard-write-failed"_s,
            {{u"into"_s, m_into == Into::Clipboard ? u"clipboard"_s
                 : m_into == Into::ClipboardThenGo ? u"clipboard-then-go"_s
                 : m_into == Into::CurrentProgram  ? u"current-program"_s
                                                   : u"program"_s},
             {u"blocker_pid"_s, qint64(blockerPid)},
             {u"blocker_exe"_s, blockerPid ? foreground::programOfProcess(blockerPid) : QString()}});
        failPaste(tr("剪贴板正被别的程序占用，请再试一次"));
        return;
    }
    // Joined pastes are not added to the history: their entries move up
    // instead, the first picked on top. (A single entry moves up when the
    // watcher sees it come back.)
    if (!m_touched.empty()) {
        const qint64 time = now();
        for (auto it = m_touched.rbegin(); it != m_touched.rend(); ++it)
            m_store->touch(*it, time + (it - m_touched.rbegin()) + 1);
        historyChanged();
    }
    if (m_into == Into::Clipboard || m_into == Into::ClipboardThenGo) {
        m_pasting = false;
        if (!m_write.quiet)
            emit copied();
        // Copied only (Ctrl+C on an entry, 复制 in its menu) while Photoshop
        // is in front, the clipboard over it without the focus: it has not
        // left the front, its own Ctrl+V would paste what it read as it came
        // there. It reads the copy now (GitHub #432).
        if (const HWND front = paste::usableTarget(::GetForegroundWindow());
            front && paste::readsClipboardOnActivation(front)) {
            const bool reread = paste::reactivate(front);
            diagnostics::record(u"clipboard-copy-reactivated"_s, {{u"front_taken"_s, reread}});
        }
        flash(m_doneMessage);
        if (m_into == Into::ClipboardThenGo)
            dismiss(); // only now it is on the clipboard: a failed write leaves the window up, saying so
        return;
    }
    if (m_into == Into::Field) {
        returnToField(std::exchange(m_fieldText, {})); // m_pasting until it is in
        return;
    }
    m_pasteSequence = *sequence;
    if (const DWORD current = ::GetClipboardSequenceNumber(); current != m_pasteSequence) {
        cancelOverwrittenPaste(current);
        return;
    }
    if (m_into != Into::CurrentProgram)
        m_pasteWindow = paste::usableTarget(m_target);
    if (!m_pasteWindow) {
        qInfo("Clipboard: paste not done: no window to paste into (the one in front as it opened: %p)", static_cast<void*>(m_target));
        m_pasting = false;
        m_pasteGuard.reset();
        flash(tr("已复制。没有找到要粘贴进去的窗口，可以自己按 Ctrl+V"));
        return;
    }
    // An elevated program while Win顺 is not: Windows drops the keys Win顺
    // would press there (UIPI), SendInput says nothing. The index service
    // presses them once the window is in front (pasteThroughService); with
    // that turned off, the user does.
    if (!m_pasteElevated && integrity::higherThanOurs(m_pasteWindow)) {
        failPaste(elevatedHint());
        return;
    }
    if (m_into == Into::CurrentProgram) {
        if (!paste::isForeground(m_pasteWindow)) {
            failPaste(tr("内容已复制；窗口已切换，未自动粘贴"));
            return;
        }
        m_pasteClock.restart();
        m_frontClock.start();
        m_route = "current-program";
        reactivateTarget();
        m_focusTimer.start();
        return;
    }
    // Pinned, it stays up: a joined paste's picks go, the next click is one
    // entry again.
    if (m_pinned)
        m_model.clearSelection();
    m_pasteClock.restart();
    // Never left the front, its text field never lost the keyboard: the
    // window goes (and with it KeyRouter, which would take the keys), then
    // the paste keys once the clipboard settles (m_focusTimer). Pinned, it
    // stays and only gives the keys back (App).
    if ((m_keysRouted || m_pinned) && paste::isForeground(m_pasteWindow)) {
        emit dismissRequested();
        m_frontClock.start();
        m_route = m_pinned ? "pinned" : "keys-routed";
        reactivateTarget(); // the keys are its own again (App, as the window went)
        m_focusTimer.start();
        return;
    }
    // A game that left full screen for the clipboard (minimized itself, or
    // only lost the focus to it, GitHub #452): the window goes first, so
    // nothing is over the game as it comes back and takes full screen again.
    if (m_targetLeft || ::IsIconic(m_pasteWindow))
        emit dismissRequested();
    paste::activate(m_pasteWindow); // the clipboard window loses the focus and goes (App)
    // Back in front, it reads the clipboard a moment after (Photoshop): the
    // keys wait as long as after reactivateTarget (GitHub #432, the clipboard
    // clicked into first).
    m_reactivated = paste::readsClipboardOnActivation(m_pasteWindow);
    m_route = "activated";
    m_frontClock.invalidate();
    m_focusTimer.start();
}

void Clipboard::reactivateTarget()
{
    // Never left the front, it would paste what it read as it came there,
    // not what was just put on the clipboard (Photoshop, GitHub #432).
    if (!paste::readsClipboardOnActivation(m_pasteWindow))
        return;
    m_reactivated = paste::reactivate(m_pasteWindow);
    if (m_reactivated) {
        m_frontClock.invalidate(); // started again once it is back
        qInfo("Clipboard: the target reads the clipboard as it comes to the front: given the front again");
    } else {
        qInfo("Clipboard: could not make the target read the clipboard again (the front was refused)");
    }
}

void Clipboard::returnToField(QString text)
{
    // m_field stays as it is until the window goes or opens again: the
    // footer goes on saying where Enter pastes until it is gone.
    m_returning = m_field;
    m_returnText = std::move(text);
    if (!m_returning.item) { // gone with its window (the settings, closed)
        m_pasting = false;
        emit dismissRequested();
        return;
    }
    m_returnClock.start();
    emit fieldRequested(m_returning.item);
    // Its window takes the keyboard back (App): the text goes in once the
    // field has it.
    if (m_returning.item && m_returning.item->hasActiveFocus())
        fillField();
    else
        m_returnTimer.start();
}

void Clipboard::fillField()
{
    m_returnTimer.stop();
    m_pasting = false;
    const Field field = std::exchange(m_returning, {});
    const QString text = std::exchange(m_returnText, {});
    QQuickItem* item = field.item;
    // Not back in front (its file dialog is gone): nothing goes into a field
    // nobody sees. The clipboard has it.
    const bool shown = item && item->isVisible() && item->window() && item->window()->isVisible();
    if (!item || (!item->hasActiveFocus() && !shown)) {
        if (!m_window || !m_window->isVisible())
            return;
        if (text.isEmpty())
            emit dismissRequested();
        else
            flash(tr("已复制。没有找到要粘贴进去的窗口，可以自己按 Ctrl+V"));
        return;
    }
    // Its caret and selection back first (the window took the focus, and with
    // it the selection), then the text over the selection.
    textfield::select(item, field.anchor, field.cursor);
    textfield::type(item, text);
}

void Clipboard::aimAtFrontProgram()
{
    // Pinned, clicked without the keys: into the program in front now, which
    // kept the focus. (Its own window in front: where it was before.)
    if (!m_pinned || m_keysRouted)
        return;
    DWORD process = 0;
    const HWND foreground = ::GetForegroundWindow();
    ::GetWindowThreadProcessId(foreground, &process);
    if (foreground && process != ::GetCurrentProcessId())
        m_target = foreground;
}

static bool allWords(const std::vector<const Clip*>& clips)
{
    return !clips.empty() && std::ranges::none_of(clips, [](const Clip* c) {
        return c->kind == ClipKind::Image || c->kind == ClipKind::Files;
    });
}

bool Clipboard::pastesPlain(const std::vector<const Clip*>& clips, bool usuallyPlain, bool other)
{
    return allWords(clips) ? usuallyPlain != other : other;
}

void Clipboard::paste(int row, bool other)
{
    if (!m_pasting)
        pasteClips(targets(row), other);
}

static QString specialPaste(QString text, Clipboard::Action action)
{
    switch (action) {
    case Clipboard::PasteTrimmed: return std::move(text).trimmed();
    case Clipboard::PasteUpper: return std::move(text).toUpper();
    case Clipboard::PasteLower: return std::move(text).toLower();
    default: break;
    }
    // One record per line. Excel terminates the last record too. Keep
    // empty cells between records and count CRLF as one separator.
    qsizetype out = 0;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        if (ch != u'\r' && ch != u'\n' && ch != QChar::LineSeparator && ch != QChar::ParagraphSeparator) {
            text[out++] = ch;
            continue;
        }
        if (ch == u'\r' && i + 1 < text.size() && text.at(i + 1) == u'\n')
            ++i;
        if (action != Clipboard::PasteJoined && i + 1 < text.size())
            text[out++] = action == Clipboard::PasteTabs ? u'\t' : u' ';
    }
    text.truncate(out);
    return text;
}

void Clipboard::pasteClips(const std::vector<const Clip*>& clips, bool other, Action action)
{
    const bool special = action != Paste;
    if (m_pasting || clips.empty() || (special && !allWords(clips)))
        return;
    aimAtFrontProgram();
    const bool plainText = special || pastesPlain(clips, m_pastePlain, other);
    std::vector<qint64> touched;
    if (clips.size() > 1) {
        for (const Clip* c : clips)
            touched.push_back(c->id);
    }
    QString problem;
    ClipWrite write = writeFor(clips, plainText || m_field.item, &problem, m_field.item ? nullptr : m_target);
    if (special) {
        write.text = specialPaste(std::move(write.text), action);
        if (write.text.isEmpty()) {
            flash(tr("处理后没有可粘贴的文字"));
            return;
        }
    }
    if (m_field.item) {
        // A field of Win顺's own takes text, a file list as its paths (gone
        // or not); the clipboard holds the entry after, as any paste leaves it.
        m_fieldText = m_field.oneLine ? textfield::oneLine(write.text) : write.text;
        if (m_fieldText.isEmpty()) {
            flash(tr("%1里只能粘贴文字").arg(m_field.name));
            return;
        }
        if (!plainText) {
            if (ClipWrite formatted = writeFor(clips, false, &problem); !formatted.empty())
                write = std::move(formatted);
        }
        startPaste(std::move(write), Into::Field, std::move(touched), {});
        return;
    }
    if (m_typeTextPaste) {
        const bool keepRich = !plainText && clips.size() == 1
            && (clips.front()->html || clips.front()->rtf || clips.front()->formats);
        if (!keepRich && allWords(clips) && !write.text.isEmpty()
            && static_cast<std::size_t>(write.text.size()) <= paste::kMaxTypedChars) {
            if (touched.empty())
                touched.push_back(clips.front()->id);
            startTypeText(std::move(write.text), std::move(touched));
            return;
        }
    }
    if (write.empty()) {
        flash(problem);
        return;
    }
    startPaste(std::move(write), Into::Program, std::move(touched), {});
}

void Clipboard::typeEntry(int row)
{
    if (m_pasting)
        return;
    const std::vector<const Clip*> clips = targets(row);
    if (clips.empty())
        return;
    aimAtFrontProgram();
    QString problem;
    ClipWrite write = writeFor(clips, true, &problem, m_target);
    if (write.text.isEmpty()) {
        flash(problem.isEmpty() ? tr("这一条没有可输入的文字") : problem);
        return;
    }
    if (static_cast<std::size_t>(write.text.size()) > paste::kMaxTypedChars) {
        flash(tr("文字超过 %1 字，请改用普通粘贴").arg(paste::kMaxTypedChars));
        return;
    }
    std::vector<qint64> touched;
    for (const Clip* c : clips)
        touched.push_back(c->id);
    if (m_field.item) {
        const QString text = m_field.oneLine ? textfield::oneLine(write.text) : write.text;
        if (text.isEmpty()) {
            flash(tr("%1里只能粘贴文字").arg(m_field.name));
            return;
        }
        m_pasting = true;
        returnToField(text);
        return;
    }
    startTypeText(std::move(write.text), std::move(touched));
}

void Clipboard::startTypeText(QString text, std::vector<qint64> touched)
{
    m_pasteWindow = paste::usableTarget(m_target);
    if (!m_pasteWindow) {
        flash(tr("没有找到要输入文字的窗口"));
        return;
    }
    if (integrity::higherThanOurs(m_pasteWindow)) {
        flash(tr("那个程序以管理员身份运行，无法模拟键盘输入"));
        return;
    }
    if (!touched.empty()) {
        const qint64 time = now();
        for (auto it = touched.rbegin(); it != touched.rend(); ++it)
            m_store->touch(*it, time + (it - touched.rbegin()) + 1);
        historyChanged();
    }
    if (m_pinned)
        m_model.clearSelection();
    m_pasting = true;
    m_into = Into::TypeProgram;
    m_typeText = std::move(text);
    m_typeCancel.store(false, std::memory_order_relaxed);
    m_pasteGuard.reset();
    m_pasteClock.restart();
    if ((m_keysRouted || m_pinned) && paste::isForeground(m_pasteWindow)) {
        emit dismissRequested();
        m_frontClock.start();
        m_focusTimer.start();
        return;
    }
    if (m_targetLeft || ::IsIconic(m_pasteWindow))
        emit dismissRequested();
    paste::activate(m_pasteWindow);
    m_frontClock.invalidate();
    m_focusTimer.start();
}

void Clipboard::pasteText(const QString& text)
{
    if (m_pasting || text.isEmpty())
        return;
    aimAtFrontProgram();
    ClipWrite write;
    write.text = text;
    if (m_field.item) {
        m_fieldText = m_field.oneLine ? textfield::oneLine(text) : text;
        if (m_fieldText.isEmpty())
            return;
        startPaste(std::move(write), Into::Field, {}, {});
        return;
    }
    if (m_typeTextPaste && static_cast<std::size_t>(text.size()) <= paste::kMaxTypedChars) {
        startTypeText(text, {});
        return;
    }
    startPaste(std::move(write), Into::Program, {}, {});
}

void Clipboard::quickPaste(int row, bool other)
{
    if (row < 0 || row >= m_model.count())
        return;
    m_model.clearSelection();
    paste(row, other);
}

void Clipboard::copy(int row)
{
    copyRows(row, Into::Clipboard);
}

void Clipboard::copyAndGo(int row)
{
    copyRows(row, Into::ClipboardThenGo);
}

void Clipboard::copyRows(int row, Into into)
{
    if (m_pasting)
        return;
    const std::vector<const Clip*> clips = targets(row);
    if (clips.empty())
        return;
    QString problem;
    ClipWrite write = writeFor(clips, false, &problem);
    if (write.empty()) {
        flash(problem);
        return;
    }
    std::vector<qint64> touched;
    if (clips.size() > 1) {
        for (const Clip* c : clips)
            touched.push_back(c->id);
    }
    const QString done = clips.size() > 1 ? tr("已把 %Ln 条合在一起复制", nullptr, static_cast<int>(clips.size()))
                                          : tr("已复制");
    startPaste(std::move(write), into, std::move(touched), done);
}

Clipboard::~Clipboard()
{
    m_typeCancel.store(true, std::memory_order_relaxed);
    m_typeWorker.reset();
    m_sendWorker.reset();
    m_saveWorker.reset();
    m_filePasteWorker.reset();
    QDir(m_dragFolder).removeRecursively();
}

void Clipboard::dragOut(int row)
{
    if (m_pasting || m_dragging || !m_window || !m_model.at(row))
        return;
    if (m_holding) { // dragged while the hotkey is held: letting go mid-drag pastes nothing
        endSteps();
        emit holdInterrupted();
    }
    const std::vector<const Clip*> clips = targets(row);
    const bool onlyImages = std::ranges::all_of(clips, [](const Clip* c) { return c->kind == ClipKind::Image; });
    QStringList paths;
    bool exported = true;
    if (onlyImages) {
        const auto images = clipfiles::images(*m_store, clips, m_dragFolder, tr("剪贴板图片"));
        if (images.error != clipfiles::Error::None) {
            flash(tr("无法准备要拖出的图片"));
            return;
        }
        paths = images.paths;
    } else {
        // Words and pictures written first, in a folder of their own under the
        // names they make; files and folders go as they are.
        clipfiles::Plan plan = clipfiles::plan(*m_store, clips, QLocale().language() != QLocale::Chinese);
        clipfiles::Plan written;
        QStringList originals;
        for (clipfiles::Planned& file : plan.files) {
            if (!file.original)
                written.files.push_back(std::move(file));
            else if (!isLocal(file.source) || QFileInfo::exists(file.source)) // a network path: not asked (it can hang)
                originals.append(QDir::toNativeSeparators(file.source));
        }
        if (!written.files.empty()) {
            const clipfiles::Saved saved = clipfiles::save(written, m_dragFolder + u"/drag "_s + QString::number(++m_drags));
            if (saved.failed) {
                flash(tr("无法准备要拖出的文件"));
                return;
            }
            paths = saved.paths;
        }
        exported = !paths.isEmpty();
        paths += originals;
        if (paths.isEmpty()) {
            flash(tr("这些文件已经不存在了"));
            return;
        }
    }
    m_dragging = true; // from here: nothing hides the window before the drag below has it
    emit focusNeeded(); // stop key routing so OLE receives Escape and Ctrl
    // From the event loop, not from here, the entry's own signal handler: the
    // drag runs Windows' message loop, and an entry deleted meanwhile (a new
    // copy moves the rows) under its handler ends the program (Launcher::dragOut).
    QMetaObject::invokeMethod(this, [this, paths, exported, onlyImages] {
        auto outcome = dragout::Outcome::Cancelled;
        if (m_window) {
            const auto hwnd = reinterpret_cast<HWND>(m_window->winId());
            const DragPicture picture = dragPicture(paths, m_window->devicePixelRatio());
            outcome = dragout::drag(paths, hwnd, !exported, picture.image, picture.hotspot); // a shortcut to an export would break
        }
        m_dragging = false; // first: a drop dismisses the window, which a drag holds off
        if (outcome == dragout::Outcome::Failed)
            flash(onlyImages ? tr("无法拖出图片") : tr("无法拖出这些内容"));
        else if (outcome == dragout::Outcome::Dropped)
            emit dismissRequested();
    }, Qt::QueuedConnection);
}

void Clipboard::saveAsFiles(int row, bool merged)
{
    if (m_saving)
        return;
    const std::vector<const Clip*> clips = targets(row);
    if (clips.empty())
        return;
    clipfiles::Plan plan
        = clipfiles::plan(*m_store, clips, QLocale().language() != QLocale::Chinese, merged, separator());
    if (plan.files.empty()) {
        flash(tr("这些文件已经不存在了"));
        return;
    }
    m_saving = true;
    const HWND over = m_target;
    // In front first, as for what opens (trigger): the dialog may then take
    // the front. The window goes once the dialog has it, as when clicked away.
    emit focusNeeded();
    if (!m_saveWorker)
        m_saveWorker = std::make_unique<ComWorker>();
    m_saveWorker->post([this, over, plan] {
        // The folder the file manager it was opened over shows (none for another program's window).
        const QString shown = QString::fromStdWString(filemanager::frontFolder(over));
        QMetaObject::invokeMethod(this, [this, shown, plan] {
            const QString folder = shell::pickFolder(m_window ? reinterpret_cast<HWND>(m_window->winId()) : nullptr,
                tr("保存到哪个文件夹"), shown.isEmpty() ? m_store->value(u"saveFolder"_s) : shown);
            if (folder.isEmpty()) {
                m_saving = false;
                return;
            }
            m_store->setValue(u"saveFolder"_s, folder);
            m_saveWorker->post([this, plan, folder] {
                const clipfiles::Saved saved = clipfiles::save(plan, folder);
                QMetaObject::invokeMethod(this, [this, saved, folder, gone = plan.missing + saved.missing] {
                    m_saving = false;
                    if (!saved.paths.isEmpty())
                        shell::reveal(saved.paths);
                    QStringList problems;
                    if (saved.failed)
                        problems.append(saved.paths.isEmpty()
                                ? tr("没能保存到“%1”，那里可能不允许写入").arg(QDir::toNativeSeparators(folder))
                                : tr("有 %Ln 个没能保存", nullptr, saved.failed));
                    if (gone)
                        problems.append(tr("%Ln 个文件已经不存在，没有保存", nullptr, gone));
                    if (!problems.isEmpty())
                        emit saveProblem(problems.join(u'\n'));
                }, Qt::QueuedConnection);
            });
        }, Qt::QueuedConnection);
    });
}

bool Clipboard::comparable(const std::vector<const Clip*>& clips)
{
    return clips.size() == 2 && std::ranges::all_of(clips, [](const Clip* c) {
        return !c->masked && (c->kind == ClipKind::Text || c->kind == ClipKind::Link || c->kind == ClipKind::Path);
    });
}

void Clipboard::compare(int row)
{
    std::vector<const Clip*> clips = targets(row);
    const std::optional<comparetool::Tool> tool = comparetool::installed();
    if (!comparable(clips) || !tool)
        return;
    std::ranges::stable_sort(clips, {}, &Clip::created); // the earlier on the left, whichever was picked first
    const auto words = [this](const Clip* c) { return c->truncated() ? m_store->payload(c->id).text : c->text; };
    const QStringList files = comparetool::writePair(compareFolder(*m_store), tr("1 先复制的") + u".txt"_s, words(clips[0]),
        tr("2 后复制的") + u".txt"_s, words(clips[1]));
    if (files.isEmpty()) {
        flash(tr("没能写入临时文件，无法比较，请检查磁盘空间"));
        return;
    }
    emit focusNeeded(); // as for what opens (trigger): it may then come to the front
    shell::StartFailure failure;
    const win32::UniqueHandle started = shell::startUnelevated(tool->program.toStdWString(),
        comparetool::arguments(*tool, files[0], files[1]).toStdWString(), {}, &failure);
    qInfo().noquote() << u"Clipboard: compare with %1: %2"_s.arg(tool->name,
        started.valid() ? u"started"_s : u"%1 failed, error %2"_s.arg(QString::fromLatin1(failure.step)).arg(failure.error));
    if (!started.valid())
        flash(tr("%1 没能启动（错误 %2），请确认它能正常打开").arg(tool->name).arg(failure.error));
}

void Clipboard::setSyncStatus(const QString& status, bool online, int pending)
{
    if (m_syncStatus == status && m_syncOnline == online && m_syncPending == pending)
        return;
    m_syncStatus = status;
    m_syncOnline = online;
    m_syncPending = pending;
    emit syncStatusChanged();
}

void Clipboard::sendSelection(int row, bool sync)
{
    if (sync && !m_syncOnline)
        return;
    if (!sync && !m_lanSendAvailable) {
        emit lanSendSetupRequested(m_lanSendUpdate);
        return;
    }
    if (m_sending)
        return;
    const auto clips = targets(row);
    if (clips.empty())
        return;
    if (std::ranges::any_of(clips, [this](const Clip* c) { return c->kind == ClipKind::Image && m_store->imagePending(c->id); })) {
        flash(tr("图片还在保存，请稍后再试"));
        return;
    }
    const auto send = sync ? &Clipboard::syncRequested : &Clipboard::lanSendRequested;
    const auto plan = clipfiles::planSend(*m_store, clips, QLocale().language() != QLocale::Chinese, separator());
    if (!plan.text.isEmpty()) {
        (this->*send)(plan.text, {});
        return;
    }
    if (plan.attachments.files.empty() || plan.attachments.missing) {
        flash(tr("选中的内容已不存在，无法发送"));
        return;
    }
    m_sending = true;
    flash(tr("正在准备发送内容…"));
    const QString folder = m_dragFolder + u"/send "_s + QString::number(++m_drags);
    if (!m_sendWorker)
        m_sendWorker = std::make_unique<ComWorker>();
    m_sendWorker->post([this, files = plan.attachments, folder, send] {
        const auto ready = clipfiles::prepareSend(files, folder);
        QMetaObject::invokeMethod(this, [this, ready, send] {
            m_sending = false;
            if (ready.error != clipfiles::Error::None || ready.paths.isEmpty()) {
                flash(ready.error == clipfiles::Error::TooMany ? tr("选的文件太多了，最多一次 1000 项")
                    : ready.error == clipfiles::Error::Missing ? tr("选中的内容已不存在，无法发送") : tr("无法准备发送内容，请重试"));
                return;
            }
            (this->*send)({}, ready.paths);
        }, Qt::QueuedConnection);
    });
}

void Clipboard::copyText(const QString& text, bool remember)
{
    copyFormula(text, ClipFormula::None, {}, {}, remember);
}

void Clipboard::copyFormula(const QString& text, ClipFormula formula, const QByteArray& look, QSize lookSize, bool remember)
{
    if (m_pasting || text.isEmpty())
        return;
    ClipWrite write;
    write.text = text;
    // Word makes an equation of MathML in these formats (as MathType puts it
    // there; checked in Word 2026-11-26), the
    // text is for every other program. Kept with the entry as a Word
    // equation's own formats are (ClipboardWatcher): pasted again the same.
    if (formula == ClipFormula::MathMl) {
        const QByteArray bytes = text.toUtf8();
        write.formats = packClipFormats({ClipFormat {u"MathML"_s, bytes}, ClipFormat {u"MathML Presentation"_s, bytes}});
    }
    if (remember && m_recording && !m_paused) { // a copy like any other: in the history, on top
        ClipCapture capture;
        capture.kind = formula != ClipFormula::None ? ClipKind::Text : kindOfText(text); // a formula is never a link or a path
        capture.text = text;
        capture.formats = write.formats;
        if (formula != ClipFormula::None && !look.isEmpty() && !lookSize.isEmpty()) {
            capture.look = look;
            capture.width = lookSize.width();
            capture.height = lookSize.height();
            capture.formula = formula;
        }
        capture.source = tr("Win顺");
        capture.sourcePath = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
        write.id = m_store->add(capture, now());
        historyChanged();
    }
    // Named in the status line: its first line, cut short (a picture's words
    // run to many); a formula by its form (a Markdown one's first line is "$$").
    QString shown = text.trimmed().section(u'\n', 0, 0).trimmed();
    if (formula != ClipFormula::None)
        shown = ClipModel::formulaName(formula);
    else if (shown.size() > 40 || shown.size() < text.trimmed().size())
        shown = shown.left(40) + u'…';
    startPaste(std::move(write), Into::Clipboard, {}, tr("已复制 %1").arg(shown));
}

void Clipboard::copyImage(const QImage& image, bool remember, bool screenshot, QByteArray project, QString imageOrigin,
    std::optional<QString> words, bool quiet)
{
    if (image.isNull())
        return;
    // Put CF_DIB / CF_DIBV5 on the clipboard immediately with Win32 delayed
    // rendering for PNG / image/png, while fast PNG encoding, pixel hashing
    // and QR scanning run in parallel off the paste critical path.
    const std::uint64_t generation = ++m_imageCopyGen;
    if (!std::exchange(m_writeAnnounced, true))
        emit clipboardWriteStarted();
    auto delayedPng = std::make_shared<DelayedClipboardPng>();
    const bool keep = remember && m_recording && !m_paused;
    encodeImage(image, keep, screenshot, std::move(project), delayedPng, std::move(words));
    writeCopiedImage(image, std::move(delayedPng), screenshot, generation, std::move(imageOrigin), quiet);
}

void Clipboard::recordImage(const QImage& image, QByteArray project, bool screenshot, std::optional<QString> words)
{
    if (!m_recording || m_paused)
        return; // nothing to keep: no need to encode it either
    encodeImage(image, true, screenshot, std::move(project), {}, std::move(words));
}

void Clipboard::encodeImage(const QImage& image, bool remember, bool screenshot, QByteArray project,
    std::shared_ptr<DelayedClipboardPng> delayedPng, std::optional<QString> words)
{
    if (image.isNull()) {
        if (delayedPng)
            delayedPng->fulfill({});
        return;
    }
    // A whole screen takes a moment to encode: queued on a background worker so
    // back-to-back copies never block the GUI thread on join().
    // Words read elsewhere are PP-OCRv6's: taken where that is the reader
    // here too, so that every picture's words are one reader's.
    if (m_recognizer.engine() == u"windows")
        words.reset();
    if (!m_imageWorker)
        m_imageWorker = std::make_unique<ComWorker>(ComWorker::Apartment::MultiThreaded);
    m_imageWorker->post([this, image, remember, screenshot, project = std::move(project),
                            delayedPng = std::move(delayedPng), words = std::move(words)]() mutable {
        // Always fulfill the delayed PNG handle even if encoding fails or throws,
        // so WM_RENDERFORMAT / WM_RENDERALLFORMATS can never block indefinitely.
        const auto finishDelayed = qScopeGuard([&delayedPng] {
            if (delayedPng)
                delayedPng->fulfill({});
        });
        QByteArray png;
        try {
            // Fast lossless PNG first so any clipboard reader requesting PNG / image/png
            // is unblocked before pixel hashing or QR scanning runs for history.
            png = encodeFastPng(image);
        } catch (...) {
            png.clear();
        }
        if (delayedPng)
            delayedPng->fulfill(png);
        if (!remember || png.isEmpty())
            return;
        try {
            // A code's content with the words, as a reading here adds it (GitHub #305).
            if (words)
                words = capture::withQrCodes(*words, image);
            const QByteArray hash = imagePixelHash(image);
            const QSize size = image.size();
            QMetaObject::invokeMethod(this,
                [this, png = std::move(png), hash, size, screenshot, project = std::move(project), words = std::move(words)] {
                    storeImage(png, hash, size, screenshot, project, words);
                },
                Qt::QueuedConnection);
        } catch (...) {
        }
    });
}

void Clipboard::writeCopiedImage(const QImage& image, std::shared_ptr<DelayedClipboardPng> delayedPng, bool screenshot,
    std::uint64_t generation, QString imageOrigin, bool quiet, int retries)
{
    if (generation != m_imageCopyGen)
        return; // superseded by a newer copyImage: leave clipboard & signal to the newer one
    if (m_pasting) { // a paste from the window still under way: wait briefly, bounded
        if (retries < 40) {
            QTimer::singleShot(50ms, this,
                [this, image, delayedPng = std::move(delayedPng), screenshot, generation,
                    imageOrigin = std::move(imageOrigin), quiet, retries]() mutable {
                    writeCopiedImage(image, std::move(delayedPng), screenshot, generation, std::move(imageOrigin), quiet, retries + 1);
                });
            return;
        }
        if (std::exchange(m_writeAnnounced, false))
            emit clipboardWritten(0);
        return;
    }
    ClipWrite write;
    write.image = image;
    write.delayedPng = std::move(delayedPng);
    write.imageOrigin = std::move(imageOrigin);
    write.quiet = quiet;
    startPaste(std::move(write), Into::Clipboard, {}, screenshot ? tr("已复制截图") : tr("已复制图片"));
}

void Clipboard::storeImage(const QByteArray& png, const QByteArray& hash, QSize size, bool screenshot,
    const QByteArray& project, const std::optional<QString>& words)
{
    if (png.isEmpty() || !m_recording || m_paused)
        return;
    ClipCapture capture;
    capture.kind = ClipKind::Image;
    capture.imageData = png;
    capture.hash = hash;
    capture.width = size.width();
    capture.height = size.height();
    capture.source = screenshot ? tr("Win顺 截图") : tr("Win顺");
    capture.sourcePath = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    capture.screenshot = screenshot;
    capture.project = project;
    const qint64 id = m_store->add(capture, now());
    if (words && id > 0) {
        if (m_wordsInHand.size() >= 16) // files that never got saved: their pictures are read at the next start
            m_wordsInHand.clear();
        m_wordsInHand.insert(id, *words);
    }
    historyChanged();
}

void Clipboard::pasteDirect(qint64 id, HWND target)
{
    if (m_pasting)
        return;
    const Clip* clip = m_store->clip(id);
    if (!clip) {
        emit quickPasteFailed(tr("这一条还没有内容，可以先复制内容，或打开剪贴板面板查看"));
        return;
    }
    const HWND window = paste::usableTarget(target);
    if (!window || !paste::isForeground(window))
        return;
    QString problem;
    ClipWrite write = writeFor({clip}, pastesPlain({clip}, m_pastePlain, false), &problem, window);
    if (write.empty()) {
        emit quickPasteFailed(problem);
        return;
    }
    m_target = window;
    startPaste(std::move(write), Into::CurrentProgram, {}, {});
}

void Clipboard::pasteLetter(const QString& letter)
{
    if (!m_active || m_holding || !m_query.isEmpty() || m_model.selectedCount() || !m_entryLetters.contains(letter))
        return;
    const Clip* clip = m_store->clip(m_entryLetters.value(letter).toLongLong());
    if (clip && clip->panelOnly() && clip->hotkeyText() == letter)
        pasteClips({clip}, false);
}

void Clipboard::pasteByHotkey(qint64 id, HWND target)
{
    const Clip* clip = m_store->clip(id);
    if (m_active && clip)
        pasteClips({clip}, false); // where the window pastes: the program it is over, or a field of Win顺's own
    else
        pasteDirect(id, target);
}

void Clipboard::pastePlainNow(HWND target)
{
    if (m_pasting || m_readingPlain)
        return;
    const HWND window = paste::usableTarget(target);
    if (!window || !paste::isForeground(window))
        return;
    const auto finish = [this, window](std::optional<QString> text) {
        m_readingPlain = false;
        if (m_pasting)
            return;
        if (!paste::isForeground(window)) {
            emit quickPasteFailed(tr("已取消快捷粘贴：当前窗口已切换"));
            return;
        }
        if (!text.has_value()) {
            emit quickPasteFailed(tr("剪贴板正被别的程序占用，请再试一次"));
            return;
        }
        if (text->isEmpty()) {
            emit quickPasteFailed(tr("剪贴板里没有文字，无法粘贴为纯文本"));
            return;
        }
        ClipWrite write;
        write.text = std::move(*text);
        m_target = window;
        startPaste(std::move(write), Into::CurrentProgram, {}, {});
    };
    if (!m_watcher) {
        finish(QGuiApplication::clipboard()->text());
        return;
    }
    m_readingPlain = true;
    // Read raw CF_UNICODETEXT on the watcher's thread (with OpenClipboard retry,
    // preserving \r\n and never blocking the GUI thread on delayed rendering).
    m_watcher->readPlainText([this, finish](std::optional<QString> text) mutable {
        QMetaObject::invokeMethod(this, [finish = std::move(finish), text = std::move(text)]() mutable {
            finish(std::move(text));
        }, Qt::QueuedConnection);
    });
}

bool Clipboard::pasteEntry(qint64 id, HWND target)
{
    const Clip* clip = m_store->clip(id);
    if (!clip)
        return false;
    if (m_pasting)
        return true; // one under way: this key is late, not wrong
    // A paste goes as the clipboard window's own would (pastePlain); a copy
    // keeps every format the entry has.
    const HWND window = paste::usableTarget(target);
    QString problem;
    ClipWrite write = writeFor({clip}, window && pastesPlain({clip}, m_pastePlain, false), &problem, window);
    if (write.empty()) {
        flash(problem);
        return true;
    }
    if (!window) { // nothing to paste into: on the clipboard, as 复制
        startPaste(std::move(write), Into::Clipboard, {}, tr("已复制"));
        return true;
    }
    m_target = target;
    if (m_typeTextPaste && clip->kind != ClipKind::Image && clip->kind != ClipKind::Files) {
        const bool plainText = pastesPlain({clip}, m_pastePlain, false);
        const bool keepRich = !plainText && (clip->html || clip->rtf || clip->formats);
        if (!keepRich) {
            ClipWrite plainWrite = writeFor({clip}, true, &problem, window);
            if (!plainWrite.text.isEmpty() && static_cast<std::size_t>(plainWrite.text.size()) <= paste::kMaxTypedChars) {
                startTypeText(std::move(plainWrite.text), {clip->id});
                return true;
            }
        }
    }
    startPaste(std::move(write), Into::Program, {}, {});
    return true;
}

void Clipboard::removeEntries(const std::vector<qint64>& ids)
{
    if (ids.empty())
        return;
    dropUndo();
    m_removed = m_store->remove(ids);
    historyChanged();
    emit undoChanged();
}

void Clipboard::togglePin(int row)
{
    const std::vector<const Clip*> clips = targets(row);
    if (clips.empty())
        return;
    const bool pinned = std::all_of(clips.begin(), clips.end(), [](const Clip* c) { return c->group == ClipStore::kPinned; });
    std::vector<qint64> ids;
    for (const Clip* c : clips)
        ids.push_back(c->id);
    m_store->setGroup(ids, pinned ? 0 : ClipStore::kPinned);
    historyChanged();
    flash(pinned ? tr("已取消固定") : tr("已固定，不会过期"));
}

bool Clipboard::canMove(int from, int to) const
{
    const Clip* a = m_model.at(from);
    const Clip* b = m_model.at(to);
    return a && b && from != to && m_model.movable(from) && m_model.movable(to) && a->group == b->group;
}

void Clipboard::moveRow(int from, int to)
{
    if (!canMove(from, to))
        return;
    m_store->moveInGroup(m_model.idAt(from), m_model.idAt(to));
    refresh(); // the row slides there (ClipModel), still the current one
}

void Clipboard::moveToGroup(int row, qint64 group)
{
    const std::vector<const Clip*> clips = targets(row);
    if (clips.empty() || (group != 0 && !m_store->group(group)))
        return;
    std::vector<qint64> ids;
    for (const Clip* c : clips) {
        if (c->group != group)
            ids.push_back(c->id);
    }
    if (ids.empty())
        return;
    m_store->setGroup(ids, group);
    historyChanged();
    if (group == 0)
        flash(tr("已移出分组"));
    else if (group == ClipStore::kPinned)
        flash(tr("已固定，不会过期"));
    else
        flash(tr("已移到“%1”，不会过期").arg(m_store->group(group)->name));
}

qint64 Clipboard::addGroup(const QString& name)
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return 0;
    for (const ClipGroup& g : m_store->groups()) {
        if (g.id != ClipStore::kPinned && g.name == trimmed)
            return g.id;
    }
    if (m_removedGroup)
        dropUndo(); // the new group may take the removed one's id
    const qint64 id = m_store->addGroup(trimmed);
    emit categoriesChanged();
    return id;
}

void Clipboard::renameGroup(qint64 group, const QString& name)
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return;
    m_store->renameGroup(group, trimmed);
    emit categoriesChanged();
    m_model.refreshTimes(); // the rows show the name
}

void Clipboard::setNote(qint64 id, const QString& note, int color)
{
    m_store->setNote(id, note, color);
    m_model.refreshTimes(); // the row shows it
}

bool Clipboard::setText(qint64 id, const QString& text)
{
    switch (m_store->setText(id, text)) {
    case ClipStore::TextChange::Changed:
        historyChanged(); // it may be a link now, or no longer what is searched for
        flash(tr("已保存修改"));
        return true;
    case ClipStore::TextChange::Unchanged:
        return true;
    case ClipStore::TextChange::Duplicate:
        flash(tr("已有一条内容相同的记录"));
        return false;
    case ClipStore::TextChange::Refused:
        break;
    }
    flash(tr("内容不能为空"));
    return false;
}

void Clipboard::remove(int row)
{
    const std::vector<const Clip*> clips = targets(row);
    if (clips.empty())
        return;
    std::vector<qint64> ids;
    for (const Clip* c : clips)
        ids.push_back(c->id);
    removeEntries(ids);
    flash(tr("已删除 %Ln 条，按 Ctrl+Z 撤销", nullptr, static_cast<int>(ids.size())));
}

void Clipboard::undo()
{
    if (m_removedGroup) {
        const QString name = m_removedGroup->group.name;
        m_store->restoreGroup(*std::exchange(m_removedGroup, std::nullopt));
        historyChanged();
        emit undoChanged();
        flash(tr("已恢复分组“%1”").arg(name));
        return;
    }
    if (m_removed.empty())
        return;
    const auto n = static_cast<int>(m_removed.size());
    m_store->restore(std::exchange(m_removed, {}));
    historyChanged();
    emit undoChanged();
    flash(tr("已恢复 %Ln 条", nullptr, n));
}

void Clipboard::dropUndo()
{
    if (m_removed.empty() && !m_removedGroup)
        return;
    std::vector<qint64> ids;
    for (const ClipRecord& r : std::exchange(m_removed, {}))
        ids.push_back(r.clip.id);
    if (m_removedGroup) {
        for (const ClipRecord& r : m_removedGroup->clips)
            ids.push_back(r.clip.id);
        m_removedGroup.reset();
    }
    m_store->discardImages(ids); // their pictures could still have come back until now
    emit undoChanged();
}

void Clipboard::toggleSelected(int row)
{
    m_model.toggle(row);
}

void Clipboard::selectRange(int from, int to, bool add)
{
    m_model.selectRange(from, to, add);
}

void Clipboard::clearSelection()
{
    m_model.clearSelection();
}

void Clipboard::offerSpot(bool offer)
{
    if (std::exchange(m_spotOffered, offer) != offer)
        emit spotOfferedChanged();
}

void Clipboard::keepSpot()
{
    if (!m_spotOffered)
        return;
    offerSpot(false);
    emit keepSpotRequested();
}

int Clipboard::selectAll()
{
    const bool inGroup = categoryIsGroup();
    const int picked = m_model.selectListed(inGroup);
    if (picked == 0 && !inGroup && m_model.count() > 0)
        flash(tr("固定和分组里的内容不会被全选，可切到对应分组操作"));
    return picked;
}

void Clipboard::removeListed()
{
    const std::vector<qint64> ids = m_model.listedIds(categoryIsGroup());
    if (ids.empty())
        return;
    removeEntries(ids);
    flash(tr("已删除 %Ln 条，按 Ctrl+Z 撤销", nullptr, static_cast<int>(ids.size())));
}

int Clipboard::clearable() const
{
    return static_cast<int>(std::ranges::count_if(m_store->clips(), [](const Clip& c) { return c.group == 0; }));
}

void Clipboard::clearHistory()
{
    std::vector<qint64> ids;
    for (const Clip& c : m_store->clips()) {
        if (c.group == 0)
            ids.push_back(c.id);
    }
    if (ids.empty())
        return;
    removeEntries(ids);
    flash(tr("已清空 %Ln 条，按 Ctrl+Z 撤销", nullptr, static_cast<int>(ids.size())));
}

void Clipboard::close()
{
    const QScopedValueRollback closing(m_closing, true);
    setPinned(false); // closing is not what a pin holds off: that is a paste, a click elsewhere
    dismiss();
}

void Clipboard::dismiss()
{
    if (m_pinned) { // it stays up
        emit keysReleased();
        return;
    }
    if (m_field.item && !m_pasting && !m_returnTimer.isActive()) {
        returnToField({});
        return;
    }
    const HWND back = m_targetLeft && !m_pasting ? paste::usableTarget(m_target) : nullptr;
    emit dismissRequested();
    if (back && (::IsIconic(back) || !paste::isForeground(back)))
        paste::activate(back); // the game that left full screen for it: in front again
}

void Clipboard::turnOn()
{
    emit turnOnRequested();
}

const Clipboard::FileHead* Clipboard::fileHead(qint64 clip, const QString& path, qint64 size, qint64 modifiedMs) const
{
    const auto same = [&](const FileHead& head) {
        return head.path == path && head.size == size && head.modifiedMs == modifiedMs;
    };
    if (const auto known = std::ranges::find_if(m_fileHeads, same); known != m_fileHeads.end())
        return known->ready ? &*known : nullptr;
    if (m_fileHeads.size() >= kFileHeads)
        m_fileHeads.erase(m_fileHeads.begin());
    m_fileHeads.push_back({path, size, modifiedMs});
    // readHead never opens a cloud file that is not on this computer, and says NotText of a binary one.
    QThreadPool::globalInstance()->start([self = QPointer<Clipboard>(const_cast<Clipboard*>(this)), clip, path, size, modifiedMs] {
        const filetext::Head head = filetext::readHead(QDir::toNativeSeparators(path).toStdWString(), kFileHeadBytes);
        const bool text = head.status == filetext::Status::Ok;
        const QString shown = text ? head.text.left(kPreviewChars) : QString();
        const bool cut = text && (head.cut || shown.size() < head.text.size());
        QMetaObject::invokeMethod(qApp, [self, clip, path, size, modifiedMs, shown, cut] {
            if (!self)
                return;
            const auto mine = std::ranges::find_if(self->m_fileHeads, [&](const FileHead& head) {
                return head.path == path && head.size == size && head.modifiedMs == modifiedMs;
            });
            if (mine == self->m_fileHeads.end())
                return; // others were asked for since: read again if this one is
            mine->ready = true;
            mine->text = shown;
            mine->cut = cut;
            if (!shown.isEmpty())
                self->m_model.fileRead(clip);
        }, Qt::QueuedConnection);
    });
    return nullptr;
}

QVariantMap Clipboard::preview(int row) const
{
    const Clip* c = m_model.at(row);
    if (!c)
        return {};
    QVariantMap map {
        {u"id"_s, QString::number(c->id)},
        {u"kind"_s, static_cast<int>(c->kind)},
        {u"source"_s, c->source},
        {u"sourceIcon"_s, c->sourcePath.isEmpty() ? QString() : FileIconProvider::iconUrl(c->sourcePath, false)},
        {u"time"_s, QLocale().toString(QDateTime::fromMSecsSinceEpoch(c->used), tr("yyyy年M月d日 HH:mm"))},
        {u"formatted"_s, c->html || c->rtf},
        {u"swatch"_s, ClipModel::colorOf(*c)},
    };
    if (c->masked) { // dots in place of whatever it is, where it came from and when below them
        map.insert(u"masked"_s, true); // nothing to select of them
        map.insert(u"kind"_s, static_cast<int>(ClipKind::Text));
        map.insert(u"formatted"_s, false);
        map.insert(u"swatch"_s, QString());
        map.insert(u"text"_s, c->secret ? secrets::veiled(c->text) : u"\u2022\u2022\u2022\u2022\u2022\u2022\u2022\u2022"_s); // a key found: down to its two ends (GitHub #590)
        map.insert(u"more"_s, 0);
        map.insert(u"size"_s, tr("已遮住"));
        map.insert(u"group"_s, QString());
        return map;
    }
    if (c->kind == ClipKind::Text) {
        if (const std::optional<QColor> color = colortext::parse(c->text)) {
            QVariantList notations;
            for (const auto& [label, value, readsBack] : colortext::notations(*color))
                notations.append(QVariantMap {{u"label"_s, label}, {u"value"_s, value}, {u"remember"_s, readsBack}});
            map.insert(u"colors"_s, notations);
        }
    }
    QString size;
    switch (c->kind) {
    case ClipKind::Image:
        // None while its file is being written: asked again once it is there (ClipModel::pictureSaved).
        map.insert(u"image"_s, m_store->imagePending(c->id) ? QString()
                                                            : QUrl::fromLocalFile(m_store->imagePath(c->id)).toString());
        map.insert(u"width"_s, c->width);
        map.insert(u"height"_s, c->height);
        map.insert(u"animated"_s, c->animated);
        map.insert(u"words"_s, c->searchText()); // what the search finds it by (an equation: its text)
        size = u"%1 · %2 × %3 · %4"_s.arg(clipImageExtension(c->imageFormat).toUpper()).arg(c->width).arg(c->height).arg(
            sizeText(static_cast<std::uint64_t>(std::max<qint64>(c->bytes, 0))));
        break;
    case ClipKind::Files:
    case ClipKind::Path: {
        const QStringList paths = c->files();
        QVariantList files;
        // Reuse ClipModel's async local-file probe cache so hovering/arrowing
        // onto files on a sleeping HDD never stalls the GUI thread (#846).
        const auto splitPath = [](const QString& raw) -> std::pair<QString, QString> {
            const QString native = QDir::toNativeSeparators(raw);
            qsizetype end = native.size();
            while (end > 3 && native[end - 1] == u'\\')
                --end;
            const QStringView trimmed = QStringView(native).left(end);
            const qsizetype slash = trimmed.lastIndexOf(u'\\');
            if (slash < 0)
                return {native, QString()};
            const QString name = trimmed.mid(slash + 1).toString();
            const QString folder = slash == 2 && trimmed[1] == u':' ? trimmed.left(3).toString()
                                                                    : trimmed.left(slash).toString();
            return {name.isEmpty() ? native : name, folder};
        };
        ClipModel::FileProbe firstProbe;
        for (qsizetype i = 0; i < std::min<qsizetype>(paths.size(), kPreviewFiles); ++i) {
            const QString& path = paths.at(i);
            const auto [name, folder] = splitPath(path);
            const bool local = isLocal(path);
            const ClipModel::FileProbe probe = local ? m_model.fileProbe(path, c->id) : ClipModel::FileProbe {};
            if (i == 0)
                firstProbe = probe;
            const bool exists = !local || !probe.ready || probe.exists;
            const bool isDir = local && probe.ready && probe.exists && probe.isDir;
            files.append(QVariantMap {
                {u"name"_s, name},
                {u"folder"_s, folder},
                {u"icon"_s, FileIconProvider::iconUrl(path, isDir)},
                {u"missing"_s, !exists},
            });
        }
        map.insert(u"files"_s, files);
        map.insert(u"more"_s, std::max<qsizetype>(0, paths.size() - kPreviewFiles));
        // One local file or folder that is there: the preview beside the list
        // shows it as the search's does (GitHub #324, showFile).
        if (paths.size() == 1 && isLocal(paths.constFirst()) && firstProbe.ready && firstProbe.exists) {
            map.insert(u"filePath"_s, QDir::toNativeSeparators(paths.constFirst()));
            map.insert(u"fileIsDir"_s, firstProbe.isDir);
        }
        // The first file's thumbnail, if Explorer has one (a picture, a video,
        // a PDF...); local files only: a network one could keep it waiting.
        if (!paths.isEmpty() && isLocal(paths.constFirst()) && firstProbe.ready && firstProbe.exists && !firstProbe.isDir) {
            map.insert(u"thumbnail"_s, FileIconProvider::thumbnailUrl(paths.constFirst()));
            // One file copied: what it says, as the search's preview shows a text file (GitHub #324).
            if (const FileHead* head = paths.size() == 1 ? fileHead(c->id, paths.constFirst(), firstProbe.size, firstProbe.modifiedMs) : nullptr;
                head && !head->text.isEmpty()) {
                map.insert(u"fileText"_s, head->text);
                map.insert(u"fileCut"_s, head->cut);
            }
        }
        if (c->kind == ClipKind::Files)
            size = tr("%Ln 个文件", nullptr, static_cast<int>(paths.size()));
        else
            map.insert(u"text"_s, c->text.left(kPreviewChars));
        break;
    }
    default: {
        // How it looked (a formula in it, GitHub #367), above its words;
        // none while its file is being written, as a picture's.
        if (c->look && !m_store->imagePending(c->id)) {
            map.insert(u"look"_s, QUrl::fromLocalFile(m_store->imagePath(c->id)).toString());
            // In logical pixels (a picture's are its own): a little larger
            // than in the document, drawn from more pixels (kClipLookScale).
            map.insert(u"width"_s, qRound(c->width * kClipLookShown / kClipLookScale));
            map.insert(u"height"_s, qRound(c->height * kClipLookShown / kClipLookScale));
        }
        const QString text = c->text.left(kPreviewChars);
        map.insert(u"text"_s, text);
        map.insert(u"more"_s, std::max<qint64>(0, c->textLength - text.size()));
        // A link: the page it leads to above its address (GitHub #573), read
        // now if it is not known (pageRead asks for this again).
        if (c->kind == ClipKind::Link) {
            map.insert(u"pageReading"_s, pageReading(*c));
            map.insert(u"pageTitle"_s, m_store->pageTitle(*c));
            map.insert(u"pageSummary"_s, m_store->pageSummary(*c));
        }
        const auto lines = static_cast<int>(c->text.count(u'\n') + 1);
        size = tr("%Ln 字", nullptr, static_cast<int>(std::min<qint64>(c->textLength, INT_MAX)));
        if (lines > 1)
            size += u" · "_s + tr("%Ln 行", nullptr, lines);
        if (c->formula != ClipFormula::None) // the form its words are in, before them (GitHub #514)
            size = ClipModel::formulaName(c->formula) + u" · "_s + size;
        break;
    }
    }
    map.insert(u"size"_s, size);
    map.insert(u"group"_s, c->group == 0 ? QString()
            : c->group == ClipStore::kPinned ? tr("固定")
            : m_store->group(c->group) ? m_store->group(c->group)->name : QString());
    return map;
}

QVariantList Clipboard::menuItems(int row) const
{
    const std::vector<const Clip*> clips = targets(row);
    if (clips.empty())
        return {};
    const auto entry = [](int action, const QString& text, const QString& shortcut, const QString& glyph,
                           bool danger = false) {
        QVariantMap map {
            {u"action"_s, action},
            {u"text"_s, text},
            {u"shortcut"_s, shortcut},
            {u"glyph"_s, glyph},
        };
        if (danger)
            map.insert(u"danger"_s, true);
        return map;
    };
    // A key shown here also does what its entry does with the menu closed
    // (ClipboardPage.menuShortcut, GitHub #379): F3 as the screenshot plugin
    // pins, Ctrl+E, Ctrl+S.
    const QVariantMap separator {{u"separator"_s, true}};
    const auto n = static_cast<int>(clips.size());
    const bool many = n > 1;
    const bool onlyImages = std::all_of(clips.begin(), clips.end(), [](const Clip* c) { return c->kind == ClipKind::Image; });
    // Glyphs: Segoe Fluent Icons / MDL2 Assets.
    QVariantList items;
    // Into a field of Win顺's own it is text either way: no plain-text entry.
    const QString field = fieldName();
    items.append(entry(Paste, many ? tr("粘贴 %Ln 条", nullptr, n) : field.isEmpty() ? tr("粘贴") : tr("粘贴到%1").arg(field),
        u"Enter"_s, u""_s));
    // Shift+Enter, the other paste: words pasted as plain text the usual way
    // (pastePlain) with their formatting, when they have one (several go
    // as their joined words either way); anything else as plain text.
    if (field.isEmpty() && pastesPlain(clips, m_pastePlain, false)) {
        if (const Clip* c = clips.front(); !many && (c->html || c->rtf || c->formats))
            items.append(entry(PasteOther, tr("保留格式粘贴"), u"Shift+Enter"_s, u"\uE771"_s));
    } else if (!onlyImages && field.isEmpty()) {
        items.append(entry(PasteOther, tr("粘贴为纯文本"), u"Shift+Enter"_s, u""_s));
    }
    if (allWords(clips)) {
        auto special = entry(-1, tr("特殊粘贴"), {}, u"ph:magic-wand"_s);
        auto back = entry(-1, tr("返回"), {}, u"ph:arrow-left"_s);
        back.insert(u"back"_s, true);
        special.insert(u"choices"_s, QVariantList {
            back,
            entry(PasteTrimmed, tr("去掉首尾空白"), {}, {}),
            entry(PasteSpaces, tr("合成一行，用空格分隔"), {}, {}),
            entry(PasteTabs, tr("合成一行，用制表符分隔"), {}, {}),
            entry(PasteJoined, tr("删除换行符"), {}, {}),
            entry(PasteUpper, tr("转为大写"), {}, {}),
            entry(PasteLower, tr("转为小写"), {}, {}),
        });
        items.append(special);
    }
    if (!onlyImages && field.isEmpty())
        items.append(entry(TypeText, tr("逐字输入"), m_keys.text(ClipKeyAction::TypeText), u"ph:keyboard"_s));
    items.append(entry(Copy, many ? tr("复制 %Ln 条", nullptr, n) : tr("复制"), u"Ctrl+C"_s, u""_s));
    // Pictures, its own or picture files a 文件 entry names (copied in 微信, QQ or
    // Explorer: listed under 图片 too, GitHub #369), on the screen (several at once, each a
    // little off the one before) or in the editing window, by the screenshot plugin.
    const std::vector<Picture> shown = pictures(clips);
    if (!many) {
        const Clip& c = *clips.front();
        if (c.kind == ClipKind::Link)
            items.append(entry(OpenLink, tr("在浏览器中打开"), QString(), u""_s));
        else if (c.kind == ClipKind::Files || c.kind == ClipKind::Path)
            items.append(entry(Reveal, tr("打开所在位置"), QString(), u""_s));
        else if (c.kind == ClipKind::Text && m_translateAvailable && !c.masked && !c.text.trimmed().isEmpty())
            items.append(entry(TranslateText, tr("翻译"), QString(), u"ph:translate"_s));
    }
    if (!shown.empty() && m_pictureVerbs.pin) {
        const auto count = static_cast<int>(shown.size());
        const QString title = count == 1 ? (shown.front().animated ? tr("贴首帧到屏幕") : tr("贴到屏幕"))
            : count <= kPinAtOnce ? tr("贴 %Ln 张到屏幕", nullptr, count)
                                  : tr("贴前 %Ln 张到屏幕", nullptr, kPinAtOnce);
        items.append(entry(PinImage, title, m_keys.text(ClipKeyAction::PinImage), u"\uE718"_s));
    } else if (!many && m_pictureVerbs.pin && clips.front()->kind != ClipKind::Image
               && clips.front()->kind != ClipKind::Files && !clips.front()->masked) {
        // Words as a card on the screen (GitHub #388), by the same plugin; not what is kept from view.
        items.append(entry(PinImage, tr("贴到屏幕"), m_keys.text(ClipKeyAction::PinImage), u"\uE718"_s));
    }
    if (shown.size() == 1 && m_pictureVerbs.edit)
        items.append(entry(EditImage, shown.front().animated ? tr("编辑首帧") : tr("编辑"),
            m_keys.text(ClipKeyAction::Edit), u"\uE70F"_s));
    if (!many && clips.front()->kind == ClipKind::Image)
        items.append(entry(OpenImage, tr("打开图片"), QString(), u""_s));
    {
        // Kept from view: a password copied, a screen being shared or recorded (GitHub #260).
        const bool masked = std::all_of(clips.begin(), clips.end(), [](const Clip* c) { return c->masked; });
        items.append(entry(Mask, masked ? tr("显示内容") : tr("遮住内容"),
            m_keys.text(ClipKeyAction::Mask), masked ? u"\uE890"_s : u"\uED1A"_s)); // View, Hide
    }
    if (!many) // a line of the user's own before it, found by the search
        items.append(entry(EditNote, clips.front()->note.isEmpty() ? tr("加备注…") : tr("改备注…"),
            m_keys.text(ClipKeyAction::EditNote), u"\uE70F"_s)); // Edit
    // Its own shortcut, pressed in any program (as Ditto's), recorded in the
    // settings. Its keys in the words, not as the menu's shortcut: pressed
    // here those would act on the current row (ClipboardPage.menuShortcut).
    if (!many) {
        const QString keys = clips.front()->hotkeyText();
        items.append(entry(SetHotkey, keys.isEmpty() ? tr("设置快捷键…") : tr("更改快捷键（%1）…").arg(keys), QString(),
            u"\uE765"_s)); // Keyboard
        if (!keys.isEmpty())
            items.append(entry(RemoveHotkey, tr("去掉快捷键"), QString(), u"\uE711"_s)); // Cancel
    }
    // Its own words changed where the preview is: text all of which is listed, not kept from view.
    if (!many && clips.front()->kind != ClipKind::Files && clips.front()->kind != ClipKind::Image
        && !clips.front()->truncated() && !clips.front()->masked)
        items.append(entry(EditText, tr("修改文字…"), m_keys.text(ClipKeyAction::Edit), u"\uE70F"_s)); // Edit
    if (comparable(clips)) {
        if (const std::optional<comparetool::Tool> tool = comparetool::installed())
            items.append(entry(Compare, tr("用 %1 比较").arg(tool->name), QString(), u"ph:git-diff"_s));
    }
    items.append(entry(SaveFiles, many ? tr("保存 %Ln 条为文件…", nullptr, n) : tr("保存为文件…"),
        m_keys.text(ClipKeyAction::SaveFiles), u"\uE74E"_s));
    if (m_syncOnline)
        items.append(entry(SendSync, tr("发送到同步设备…"), QString(), u"ph:arrows-clockwise"_s));
    items.append(entry(SendLan, m_lanSendAvailable ? tr("用局域网发送…")
        : m_lanSendUpdate ? tr("更新局域网传输…") : tr("启用局域网传输…"), QString(), u"\uE724"_s));
    if (many && std::all_of(clips.begin(), clips.end(), [](const Clip* c) {
            return c->kind == ClipKind::Text || c->kind == ClipKind::Link || c->kind == ClipKind::Path;
        }))
        items.append(entry(SaveMerged, tr("合并保存为一个文件…"), QString(), QString()));
    // The entries copied from the same program alone (GitHub #598): the search names it ("@微信"),
    // so only where there is a box to search in; again, it is taken out.
    if (!many && !clips.front()->source.isEmpty() && m_searchBox) {
        const QString& program = clips.front()->source;
        items.append(entry(OnlySource, sourceNamed(clipSourceWord(program)) ? tr("不再只看“%1”").arg(program)
            : tr("只看从“%1”复制的").arg(program), QString(), u"ph:funnel"_s));
    }
    items.append(separator);
    const bool pinned = std::all_of(clips.begin(), clips.end(), [](const Clip* c) { return c->group == ClipStore::kPinned; });
    items.append(entry(Pin, pinned ? tr("取消固定") : tr("固定"), m_keys.text(ClipKeyAction::Pin), pinned ? u""_s : u""_s));
    if (!many && canMove(row, row - 1))
        items.append(entry(MoveUp, tr("上移"), u"Ctrl+↑"_s, u""_s));
    if (!many && canMove(row, row + 1))
        items.append(entry(MoveDown, tr("下移"), u"Ctrl+↓"_s, u""_s));
    for (const ClipGroup& g : m_store->groups()) {
        if (g.id == ClipStore::kPinned)
            continue;
        if (std::all_of(clips.begin(), clips.end(), [&](const Clip* c) { return c->group == g.id; }))
            continue;
        items.append(entry(MoveToGroup + static_cast<int>(g.id), tr("移到“%1”").arg(g.name), QString(), u""_s));
    }
    items.append(entry(NewGroup, tr("移到新分组…"), QString(), u""_s));
    if (std::any_of(clips.begin(), clips.end(), [](const Clip* c) { return c->group > ClipStore::kPinned; }))
        items.append(entry(LeaveGroup, tr("移出分组"), QString(), u""_s));
    items.append(separator);
    items.append(entry(Remove, many ? tr("删除 %Ln 条", nullptr, n) : tr("删除"), u"Delete"_s, u""_s, true));
    // The whole list: in a group's tab that group, else what is in no group.
    const bool inGroup = categoryIsGroup();
    const bool filtered = !m_query.trimmed().isEmpty() || m_typeFilter != ClipFilter::Category::All;
    const auto all = static_cast<int>(m_model.listedIds(inGroup).size());
    if (all > 1) {
        QString text = filtered ? tr("删除筛选出的 %Ln 条", nullptr, all)
            : inGroup           ? tr("删除本组全部 %Ln 条", nullptr, all)
                                : tr("删除全部 %Ln 条", nullptr, all);
        if (all < m_model.count())
            text += tr("（固定和分组的保留）");
        items.append(entry(RemoveAll, text, QString(), u""_s, true));
    }
    return items;
}

QVariantList Clipboard::categoryMenuItems(int category) const
{
    const std::vector<Category> list = categoryList();
    if (category < 0 || category >= static_cast<int>(list.size()))
        return {};
    const Category& tab = list[static_cast<std::size_t>(category)];
    const auto entry = [](int action, const QString& text, const QString& glyph) {
        return QVariantMap {{u"action"_s, action}, {u"text"_s, text}, {u"glyph"_s, glyph}};
    };
    // Every tab: the one the window opens on (GitHub #404), checked while it is.
    QVariantMap openHere = entry(OpenHere, tr("打开时显示这里"), QString());
    openHere.insert(u"checked"_s, m_openTab == tabKey(tab));
    QVariantList items {openHere};
    const bool ownGroup = tab.kind == ClipFilter::Category::Group && tab.group != ClipStore::kPinned;
    if (ownGroup) {
        const int size = m_store->groupSize(tab.group);
        items.append(QVariantMap {{u"separator"_s, true}});
        items.append(entry(RenameGroup, tr("重命名…"), u""_s));
        items.append(entry(RemoveGroup, size > 0 ? tr("删除分组和里面的 %Ln 条", nullptr, size) : tr("删除分组"), u""_s));
    }
    // A built-in tab (固定 too) put away; and on every tab the ones put away
    // before, back into the row where their order puts them.
    QVariantList row;
    if (!ownGroup && tab.kind != ClipFilter::Category::All)
        row.append(entry(HideTab, tr("隐藏“%1”").arg(categoryTitle(tab)), u""_s));
    const QStringList hidden = hiddenTabKeys();
    for (int i = 0; i < hidden.size(); ++i) {
        if (const auto away = categoryForKey(hidden[i]))
            row.append(entry(ShowTab + i, tr("显示“%1”").arg(categoryTitle(*away)), u""_s));
    }
    if (!row.isEmpty()) {
        items.append(QVariantMap {{u"separator"_s, true}});
        items.append(row);
    }
    return items;
}

QVariantList Clipboard::typeFilterMenuItems() const
{
    const auto entry = [this](int action, ClipFilter::Category kind, const QString& text, const QString& glyph) {
        return QVariantMap {
            {u"action"_s, action},
            {u"text"_s, text},
            {u"glyph"_s, glyph},
            {u"checked"_s, m_typeFilter == kind},
        };
    };
    return {
        entry(0, ClipFilter::Category::All, tr("全部类型"), u"ph:funnel"_s),
        QVariantMap {{u"separator"_s, true}},
        entry(1, ClipFilter::Category::Text, tr("文本"), u"ph:text-aa"_s),
        entry(2, ClipFilter::Category::Links, tr("链接"), u"ph:link"_s),
        entry(3, ClipFilter::Category::Images, tr("图片"), u"ph:image"_s),
        entry(4, ClipFilter::Category::Files, tr("文件"), u"ph:folder"_s),
    };
}

void Clipboard::triggerTypeFilter(int action)
{
    constexpr ClipFilter::Category kinds[] {
        ClipFilter::Category::All,
        ClipFilter::Category::Text,
        ClipFilter::Category::Links,
        ClipFilter::Category::Images,
        ClipFilter::Category::Files,
    };
    if (action < 0 || action >= static_cast<int>(std::size(kinds)))
        return;
    const ClipFilter::Category chosen = kinds[action];
    setTypeFilter(typeKey(chosen == m_typeFilter ? ClipFilter::Category::All : chosen));
}

void Clipboard::trigger(int row, int action)
{
    if (action >= MoveToGroup) {
        moveToGroup(row, action - MoveToGroup);
        return;
    }
    // What an action on one entry acts on: the row, or the one picked (row -1:
    // the page's keys act on the picked rows when there are any).
    const auto one = [&]() -> const Clip* {
        const std::vector<const Clip*> clips = targets(row);
        return clips.size() == 1 ? clips.front() : nullptr;
    };
    switch (static_cast<Action>(action)) {
    case Paste:
        paste(row, false);
        break;
    case PasteOther:
        paste(row, true); // `other`
        break;
    case PasteTrimmed:
    case PasteSpaces:
    case PasteTabs:
    case PasteJoined:
    case PasteUpper:
    case PasteLower:
        pasteClips(targets(row), false, static_cast<Action>(action));
        break;
    case TypeText:
        typeEntry(row);
        break;
    case Copy:
        copy(row);
        break;
    case Pin:
        togglePin(row);
        break;
    case NewGroup:
        emit groupNameRequested(row, 0);
        break;
    case Mask: {
        const std::vector<const Clip*> clips = targets(row);
        std::vector<qint64> ids;
        for (const Clip* c : clips)
            ids.push_back(c->id);
        m_store->setMasked(ids, !std::all_of(clips.begin(), clips.end(), [](const Clip* c) { return c->masked; }));
        m_model.refreshTimes(); // the rows show it, and the preview is asked for again
        break;
    }
    case EditNote:
        if (const std::vector<const Clip*> clips = targets(row); clips.size() == 1)
            emit noteRequested(clips.front()->id, clips.front()->note, clips.front()->noteColor);
        break;
    case EditText:
        if (const std::vector<const Clip*> clips = targets(row); clips.size() == 1)
            emit textEditRequested(clips.front()->id, clips.front()->text);
        break;
    case SetHotkey:
        if (const Clip* c = one())
            emit hotkeyRequested(c->id);
        break;
    case RemoveHotkey:
        if (const Clip* c = one(); c && !c->hotkey.isEmpty()) {
            const QString keys = c->hotkeyText();
            m_store->setHotkey(c->id, {});
            refresh();
            syncEntryHotkeys();
            flash(tr("已去掉快捷键 %1").arg(keys));
        }
        break;
    case LeaveGroup:
        moveToGroup(row, 0);
        break;
    case OnlySource:
        if (const Clip* c = one(); c && !c->source.isEmpty())
            chooseSource(clipSourceWord(c->source));
        break;
    case MoveUp:
        moveRow(row, row - 1);
        break;
    case MoveDown:
        moveRow(row, row + 1);
        break;
    case Remove:
        remove(row);
        break;
    case RemoveAll:
        removeListed();
        break;
    case SaveFiles:
    case SaveMerged:
        saveAsFiles(row, action == SaveMerged);
        break;
    case SendSync:
    case SendLan:
        sendSelection(row, action == SendSync);
        break;
    case TranslateText: {
        const Clip* c = one();
        if (c && m_translateAvailable && c->kind == ClipKind::Text && !c->masked) {
            const QString full = c->textLength > c->text.size() ? m_store->payload(c->id).text : c->text;
            const QString words = normalizePastedQuery(full).trimmed().left(4000);
            if (!words.isEmpty())
                emit translateTextRequested(words);
        }
        break;
    }
    case Compare:
        compare(row);
        break;
    case PinImage: {
        const std::vector<const Clip*> clips = targets(row);
        if (std::vector<Picture> shown = pictures(clips); !shown.empty()) {
            pinPictures(std::move(shown));
            break;
        }
        const Clip* c = clips.size() == 1 ? clips.front() : nullptr;
        if (c && c->kind != ClipKind::Image && c->kind != ClipKind::Files && !c->masked) { // words (GitHub #388)
            // All of it (a long text is kept whole on disk only); the plugin takes up to kPinTextChars.
            emit pinTextRequested(c->textLength > c->text.size() ? m_store->payload(c->id).text : c->text);
        }
        break;
    }
    case EditImage:
        if (const std::vector<Picture> shown = pictures(targets(row)); shown.size() == 1)
            editPicture(shown.front());
        break;
    case OpenLink:
    case Reveal:
    case OpenImage: {
        const Clip* c = one();
        if (!c)
            break;
        // What opens may come to the front only from the program in front.
        if (action == OpenLink) {
            // Offered for a link only (the menu); asked again where it is
            // opened: shell::openUrl starts whatever the text names, and any
            // other clip's text may name a program.
            if (c->kind != ClipKind::Link)
                break;
            const QString url = c->text.trimmed();
            emit focusNeeded();
            shell::openUrl(url.startsWith(u"www.", Qt::CaseInsensitive) ? u"https://"_s + url : url);
        } else if (action == Reveal) {
            QStringList files = c->files();
            files.removeIf([](const QString& f) { return isLocal(f) && !QFileInfo::exists(f); });
            if (files.isEmpty()) {
                flash(tr("这些文件已经不存在了"));
                break;
            }
            emit focusNeeded();
            shell::reveal(files);
        } else {
            emit focusNeeded();
            shell::open(m_store->payload(c->id).imagePath);
        }
        emit dismissRequested(); // what opened it is in front now, not the field the window came from
        break;
    }
    default:
        break;
    }
}

void Clipboard::triggerCategory(int category, int action)
{
    // A hidden tab back into the row: ShowTab says which, by its place among
    // the ones put away (categoryMenuItems).
    if (action >= ShowTab && action < MoveToGroup) {
        const QStringList hidden = hiddenTabKeys();
        const int at = action - ShowTab;
        if (at < hidden.size())
            restoreTab(hidden[at]);
        return;
    }
    const std::vector<Category> list = categoryList();
    if (category < 0 || category >= static_cast<int>(list.size()))
        return;
    const Category& tab = list[static_cast<std::size_t>(category)];
    const qint64 group = tab.group;
    if (action == HideTab) {
        hideTab(tabKey(tab));
    } else if (action == OpenHere) {
        // Checked already: back to 全部, as it was before there was a choice.
        const QString key = tabKey(list[static_cast<std::size_t>(category)]);
        setOpenTab(m_openTab == key ? u"all"_s : key);
        emit openTabChosen(m_openTab); // into the settings (App)
    } else if (action == RenameGroup) {
        emit groupNameRequested(-1, group);
    } else if (action == RemoveGroup && group > ClipStore::kPinned) {
        dropUndo();
        ClipGroupRecord removed = m_store->removeGroup(group);
        if (removed.group.id == 0)
            return;
        const QString name = removed.group.name;
        const auto n = static_cast<int>(removed.clips.size());
        m_removedGroup = std::move(removed);
        historyChanged();
        emit undoChanged();
        flash(n > 0 ? tr("已删除分组“%1”和里面的 %Ln 条，按 Ctrl+Z 撤销", nullptr, n).arg(name)
                    : tr("已删除分组“%1”，按 Ctrl+Z 撤销").arg(name));
    }
}

QRectF Clipboard::screenArea(QPointF globalPos) const
{
    QScreen* screen = QGuiApplication::screenAt(globalPos.toPoint());
    if (!screen && m_window)
        screen = m_window->screen();
    return screen ? QRectF(screen->availableGeometry()) : QRectF();
}

void Clipboard::prepareMenuWindow(QWindow* menu) const
{
    if (!menu)
        return;
    // Showing it must not take the focus from the clipboard window (see Launcher::prepareMenuWindow).
    menu->setProperty("_q_showWithoutActivating", true);
    const bool dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
    win::styleFramelessWindow(menu);
    win::setDarkFrame(menu, dark);
}

} // namespace ws

#include "moc_Clipboard.cpp"
