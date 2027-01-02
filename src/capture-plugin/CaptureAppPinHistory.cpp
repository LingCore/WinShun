#include "CaptureApp.h"

#include "Capture.h"
#include "CaptureAutoSave.h"
#include "CaptureEditor.h"
#include "CaptureHistory.h"
#include "CaptureOcr.h"
#include "CapturePinHistory.h"
#include "PinManager.h"
#include "PinWindow.h"
#include "Protocol.h"
#include "RecordingFolder.h"
#include "WindowFrame.h"
#include "platform/IdleTrim.h"
#include "platform/Shell.h"
#include "platform/WindowEffects.h"

#include <QCoreApplication>
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonArray>
#include <QMetaObject>
#include <QQmlComponent>
#include <QQuickWindow>
#include <QScreen>

#include <windows.h>

#include <algorithm>
#include <thread>

using namespace Qt::StringLiterals;

namespace ws::captureplugin {

CapturePinHistory& CaptureApp::pinHistoryModel()
{
    if (m_pinHistoryModel)
        return *m_pinHistoryModel;
    m_pinHistoryModel = std::make_unique<CapturePinHistory>();
    CapturePinHistory* model = m_pinHistoryModel.get();
    connect(model, &CapturePinHistory::restoreRequested, this, &CaptureApp::restorePinHistoryFromPanel);
    connect(model, &CapturePinHistory::copyRequested, this, &CaptureApp::copyPinHistoryFromPanel);
    connect(model, &CapturePinHistory::editRequested, this, &CaptureApp::editPinHistoryFromPanel);
    connect(model, &CapturePinHistory::removeRequested, this, &CaptureApp::removePinHistoryFromPanel);
    connect(model, &CapturePinHistory::clearAllRequested, this, &CaptureApp::clearPinHistoryFromPanel);
    connect(model, &CapturePinHistory::screenshotHistoryRequested, this, &CaptureApp::openScreenshotHistory);
    connect(model, &CapturePinHistory::recordingFolderRequested, this, &CaptureApp::openRecordingFolder);
    connect(model, &CapturePinHistory::saveFolderRequested, this, &CaptureApp::openSaveFolder);
    connect(model, &CapturePinHistory::settingsRequested, this, &CaptureApp::showSettings);
    connect(model, &CapturePinHistory::closeRequested, this, [this] { closePinHistory(); });
    connect(model, &CapturePinHistory::filterChanged, this, [this] { schedulePinHistoryOcr(); });
    m_clipShotRetryTimer.setSingleShot(true);
    m_clipShotRetryTimer.setInterval(1500);
    connect(&m_clipShotRetryTimer, &QTimer::timeout, this, [this] { fetchClipScreenshots(); });
    return *model;
}

void CaptureApp::showPinHistory(const QString& initialFilter)
{
    ensureUiFonts();
    if (!m_pinHistoryWindow) {
        pinHistoryModel();
        m_pinHistoryFrame = std::make_unique<WindowFrame>(true);
        QQmlComponent component(&m_qml, u"WinShun"_s, u"PinHistoryPanel"_s);
        QObject* object = component.createWithInitialProperties({
            {u"history"_s, QVariant::fromValue(m_pinHistoryModel.get())},
            {u"frame"_s, QVariant::fromValue(m_pinHistoryFrame.get())},
        });
        auto* window = qobject_cast<QQuickWindow*>(object);
        if (!window) {
            qWarning().noquote() << "Screen capture: no pin history window:" << component.errorString();
            delete object;
            notify(tr("截图与贴图历史"), tr("没能打开截图与贴图历史窗口。"));
            return;
        }
        prepareWindow(window, true);
        m_pinHistoryFrame->setWindow(window);
        window->installEventFilter(this);
        m_pinHistoryWindow = window;
    }

    if (!initialFilter.isEmpty()) {
        m_pinHistoryModel->setSearchText({});
        m_pinHistoryModel->setFilterMode(initialFilter);
    }
    m_clipShotRetries = 0;
    m_clipShotRetryTimer.stop();
    m_clipShotsPending = true; // wait for host OCR before launching local CaptureOcr (#940)
    m_pinHistoryModel->setActive(true);
    refreshPinHistoryWindow(true);
    fetchClipScreenshots();

    if (!m_pinHistoryWindow->isVisible()) {
        QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
        if (!screen)
            screen = QGuiApplication::primaryScreen();
        if (screen) {
            const QRect work = screen->availableGeometry();
            const int margin = 24;
            const int w = std::min(m_pinHistoryWindow->width(), std::max(m_pinHistoryWindow->minimumWidth(), work.width() - 2 * margin));
            const int h = std::min(m_pinHistoryWindow->height(), std::max(m_pinHistoryWindow->minimumHeight(), work.height() - 2 * margin));
            m_pinHistoryWindow->setGeometry(work.x() + (work.width() - w) / 2, work.y() + (work.height() - h) / 2, w, h);
        }
    }
    if (m_pinHistoryWindow->windowStates() & Qt::WindowMinimized)
        m_pinHistoryWindow->showNormal();
    else
        m_pinHistoryWindow->show();
    m_pinHistoryWindow->raise();
    win::bringToFront(m_pinHistoryWindow);
    m_pinHistoryWindow->requestActivate();
}

void CaptureApp::refreshPinHistoryWindow(bool force)
{
    if (!m_pinHistoryModel || !m_pinHistoryWindow)
        return;
    if (!force && (!m_pinHistoryModel->active() || !m_pinHistoryWindow->isVisible()))
        return;
    const auto isOpen = [this](quint64 id) { return m_pins && m_pins->hasHistoryPin(id); };
    const QString diskFolder = m_capture ? m_capture->historyFolder() : QString();
    const QStringList diskIds = m_capture ? m_capture->historyIds() : QStringList();
    m_pinHistoryModel->refresh(m_pinHistory, isOpen, diskFolder, diskIds, m_settings.options().lastPinHotkey,
        m_clipScreenshots, m_clipImageOcr, m_pinHistoryOcrCache);
    schedulePinHistoryOcr();
}

void CaptureApp::fetchClipScreenshots()
{
    if (!m_pinHistoryModel || !m_pinHistoryModel->active())
        return;
    const quint64 gen = ++m_clipShotFetchGen;
    QPointer<CaptureApp> self(this);
    m_protocol.tool(u"screenshot_history"_s, {{u"limit"_s, 200}}, [self, gen](const QJsonValue& result, const QString& error) {
        if (!self || gen != self->m_clipShotFetchGen)
            return;
        self->m_clipShotsPending = false;
        if (!error.isEmpty()) {
            self->schedulePinHistoryOcr();
            return;
        }
        const QJsonObject root = result.toObject();
        std::vector<CapturePinHistory::ClipScreenshot> shots;
        const QJsonArray arr = root.value(u"items"_s).toArray();
        shots.reserve(static_cast<std::size_t>(arr.size()));
        bool hasUnreadHostShot = false;
        for (const QJsonValue& v : arr) {
            const QJsonObject o = v.toObject();
            CapturePinHistory::ClipScreenshot s;
            s.clipId = o.value(u"id"_s).toInteger();
            s.filePath = o.value(u"file"_s).toString();
            s.ocrText = o.value(u"ocr"_s).toString();
            s.pixelSize = QSize(o.value(u"width"_s).toInt(), o.value(u"height"_s).toInt());
            s.createdMs = o.value(u"created"_s).toInteger();
            s.usedMs = o.value(u"used"_s).toInteger();
            s.ocrRead = o.value(u"read"_s).toBool(!s.ocrText.isEmpty());
            if (s.clipId > 0 && !s.filePath.isEmpty()) {
                if (!s.ocrRead)
                    hasUnreadHostShot = true;
                shots.push_back(std::move(s));
            }
        }
        std::vector<CapturePinHistory::ImageOcr> imageOcr;
        const QJsonArray imgArr = root.value(u"imageOcr"_s).toArray();
        imageOcr.reserve(static_cast<std::size_t>(imgArr.size()));
        for (const QJsonValue& v : imgArr) {
            const QJsonObject o = v.toObject();
            CapturePinHistory::ImageOcr item;
            item.pixelSize = QSize(o.value(u"width"_s).toInt(), o.value(u"height"_s).toInt());
            item.createdMs = o.value(u"created"_s).toInteger();
            item.usedMs = o.value(u"used"_s).toInteger();
            item.ocrText = o.value(u"ocr"_s).toString();
            if (item.pixelSize.isValid() && !item.ocrText.isEmpty())
                imageOcr.push_back(std::move(item));
        }
        self->m_clipScreenshots = std::move(shots);
        self->m_clipImageOcr = std::move(imageOcr);
        if (self->m_pinHistoryModel && self->m_pinHistoryModel->active())
            self->refreshPinHistoryWindow(true);
        // Without local enhanced OCR (Windows.Media.Ocr on host only), retry briefly
        // while fresh screenshots are still being recognized in the host (#940).
        if (!capture::CaptureOcr::available() && hasUnreadHostShot && self->m_clipShotRetries < 5
            && self->m_pinHistoryModel && self->m_pinHistoryModel->active()) {
            ++self->m_clipShotRetries;
            self->m_clipShotRetryTimer.start();
        }
    });
}

void CaptureApp::schedulePinHistoryOcr()
{
    if (m_clipShotsPending)
        return;
    if (!m_pinHistoryModel || !m_pinHistoryModel->active() || !capture::CaptureOcr::available()) {
        stopPinHistoryOcr();
        return;
    }
    pumpPinHistoryOcr();
}

void CaptureApp::stopPinHistoryOcr()
{
    if (m_pinHistoryOcrCancel) {
        m_pinHistoryOcrCancel->store(true, std::memory_order_release);
        m_pinHistoryOcrCancel.reset();
    }
    m_pinHistoryOcrInFlight.clear();
    if (m_pinHistoryModel)
        m_pinHistoryModel->setRecognizing(false);
}

void CaptureApp::pumpPinHistoryOcr()
{
    if (!m_pinHistoryModel || !m_pinHistoryModel->active() || !capture::CaptureOcr::available()) {
        stopPinHistoryOcr();
        return;
    }
    if (!m_pinHistoryOcrInFlight.isEmpty())
        return;
    const auto targets = m_pinHistoryModel->pendingOcrTargets();
    if (targets.empty()) {
        m_pinHistoryModel->setRecognizing(false);
        return;
    }
    const CapturePinHistory::OcrTarget target = targets.front();
    if (!m_pinHistoryOcrCancel)
        m_pinHistoryOcrCancel = std::make_shared<std::atomic<bool>>(false);
    const auto cancel = m_pinHistoryOcrCancel;
    m_pinHistoryOcrInFlight = target.key;
    m_pinHistoryModel->setRecognizing(true);

    QPointer<CaptureApp> self(this);
    const auto finish = [self, cancel, target](const QString& text) {
        if (!self || cancel->load(std::memory_order_acquire))
            return;
        const QString cleaned = text.simplified();
        if (target.memoryId != 0)
            self->m_pinHistory.setOcrText(target.memoryId, target.memoryGeneration, cleaned);
        if (self->m_pinHistoryOcrCache.size() >= 256)
            self->m_pinHistoryOcrCache.clear();
        self->m_pinHistoryOcrCache.insert(target.cacheKey, cleaned);
        if (self->m_pinHistoryModel)
            self->m_pinHistoryModel->applyOcrText(target.key, cleaned);
        self->m_pinHistoryOcrInFlight.clear();
        self->pumpPinHistoryOcr();
    };
    const auto scanImage = [self, cancel, finish](const QImage& image) {
        if (!self || cancel->load(std::memory_order_acquire))
            return;
        if (image.isNull()) {
            finish({});
            return;
        }
        self->captureOcr().scan(
            image, 1.0,
            [self, cancel, finish](QList<capture::RedactLine> lines) {
                if (!self || cancel->load(std::memory_order_acquire))
                    return;
                finish(linesToOcrText(lines));
            },
            cancel);
    };

    if (target.memoryId != 0) {
        const capture::PinHistoryEntry* entry = m_pinHistory.find(target.memoryId);
        if (!entry || entry->generation != target.memoryGeneration) {
            m_pinHistoryOcrInFlight.clear();
            pumpPinHistoryOcr();
            return;
        }
        if (!entry->image.isNull()) {
            scanImage(entry->image);
            return;
        }
        const QByteArray png = entry->png;
        std::thread([self, cancel, png, scanImage] {
            QImage image;
            if (!cancel->load(std::memory_order_acquire)) {
                try {
                    image = capture::PinHistory::decodePng(png);
                } catch (...) {
                    image = {};
                }
            }
            QMetaObject::invokeMethod(qApp, [self, cancel, image = std::move(image), scanImage]() mutable {
                if (self && !cancel->load(std::memory_order_acquire))
                    scanImage(image);
            }, Qt::QueuedConnection);
        }).detach();
        return;
    }

    const QString diskFolder = !target.captureHistoryId.isEmpty() && m_capture ? m_capture->historyFolder() : QString();
    const QString diskId = target.captureHistoryId;
    const QString filePath = target.filePath;
    std::thread([self, cancel, diskFolder, diskId, filePath, scanImage] {
        QImage image;
        if (!cancel->load(std::memory_order_acquire)) {
            try {
                if (!diskFolder.isEmpty() && !diskId.isEmpty()) {
                    if (const auto shot = capture::CaptureHistory::read(diskFolder, diskId)) {
                        if (const auto rendered = capture::renderHistoryShot(*shot))
                            image = std::move(rendered->image);
                    }
                } else if (!filePath.isEmpty()) {
                    QImageReader reader(filePath);
                    reader.setAutoTransform(true);
                    image = reader.read();
                }
            } catch (...) {
                image = {};
            }
        }
        QMetaObject::invokeMethod(qApp, [self, cancel, image = std::move(image), scanImage]() mutable {
            if (self && !cancel->load(std::memory_order_acquire))
                scanImage(image);
        }, Qt::QueuedConnection);
    }).detach();
}

void CaptureApp::closePinHistory(bool destroy)
{
    ++m_clipShotFetchGen;
    m_clipShotRetries = 0;
    m_clipShotsPending = false;
    m_clipShotRetryTimer.stop();
    stopPinHistoryOcr();
    m_clipScreenshots.clear();
    m_clipImageOcr.clear();
    if (m_pinHistoryModel)
        m_pinHistoryModel->setActive(false);
    if (m_pinHistoryWindow) {
        if (destroy) {
            delete m_pinHistoryWindow.data(); // before its view-model
        } else {
            m_pinHistoryWindow->hide();
            m_pinHistoryWindow->releaseResources();
        }
    }
    if (destroy) {
        m_pinHistoryFrame.reset();
        m_pinHistoryModel.reset();
    } else if (m_idleTrim) {
        m_idleTrim->poke();
    }
}

void CaptureApp::restorePinHistoryFromPanel(quint64 memoryId, const QString& captureHistoryId, qint64 clipId, const QString& filePath)
{
    Q_UNUSED(clipId);
    if (memoryId != 0) {
        if (m_pins && m_pins->revealHistoryPin(memoryId)) {
            if (m_pinHistoryModel)
                m_pinHistoryModel->say(tr("已定位到屏幕上的贴图"));
            return;
        }
        if (const capture::PinHistoryEntry* entry = m_pinHistory.find(memoryId)) {
            const capture::PinHistoryEntry copy = *entry;
            restorePinHistoryEntry(copy);
            if (m_pinHistoryModel)
                m_pinHistoryModel->say(tr("已贴回屏幕"));
            return;
        }
    }
    if (!captureHistoryId.isEmpty() && m_capture) {
        const QString folder = m_capture->historyFolder();
        QPointer<CaptureApp> self(this);
        std::thread([self, folder, captureHistoryId] {
            std::optional<capture::RenderedHistoryShot> rendered;
            try {
                if (const auto shot = capture::CaptureHistory::read(folder, captureHistoryId))
                    rendered = capture::renderHistoryShot(*shot);
            } catch (...) {
            }
            QMetaObject::invokeMethod(qApp, [self, captureHistoryId, rendered = std::move(rendered)]() mutable {
                if (!self)
                    return;
                if (!rendered || rendered->image.isNull()) {
                    if (self->m_pinHistoryModel)
                        self->m_pinHistoryModel->say(tr("这条历史记录已无法读取"), true);
                    return;
                }
                capture::PinHistoryEntry entry;
                entry.image = std::move(rendered->image);
                entry.project = std::move(rendered->project);
                entry.origin = rendered->origin;
                entry.anchor = rendered->origin;
                entry.fitted = false;
                entry.screenshot = true;
                entry.captureHistoryId = captureHistoryId;
                bool ok = false;
                const qint64 ts = captureHistoryId.toLongLong(&ok);
                entry.createdMs = ok && ts > 0 ? ts : QDateTime::currentMSecsSinceEpoch();
                const quint64 id = self->recordPinHistory(std::move(entry), nullptr);
                if (const auto* stored = self->m_pinHistory.find(id)) {
                    self->restorePinHistoryEntry(*stored);
                    if (self->m_pinHistoryModel)
                        self->m_pinHistoryModel->say(tr("已贴回屏幕"));
                }
            }, Qt::QueuedConnection);
        }).detach();
        return;
    }
    if (!filePath.isEmpty()) {
        pinPicture(filePath, true, 0, false);
        if (m_pinHistoryModel)
            m_pinHistoryModel->say(tr("已贴回屏幕"));
    }
}

void CaptureApp::copyPinHistoryFromPanel(quint64 memoryId, const QString& captureHistoryId, qint64 clipId, const QString& filePath)
{
    Q_UNUSED(clipId);
    if (memoryId != 0) {
        if (const capture::PinHistoryEntry* entry = m_pinHistory.find(memoryId)) {
            if (!entry->copiedText.isEmpty()) {
                copyText(entry->copiedText);
                if (m_pinHistoryModel)
                    m_pinHistoryModel->say(tr("已复制文字"));
                return;
            }
            const QImage image = capture::PinHistory::resolveImage(*entry);
            if (!image.isNull()) {
                copyImage(image, entry->project, true, entry->screenshot);
                if (m_pinHistoryModel)
                    m_pinHistoryModel->say(tr("已复制图片"));
                return;
            }
        }
    }
    if (!captureHistoryId.isEmpty() && m_capture) {
        const QString folder = m_capture->historyFolder();
        QPointer<CaptureApp> self(this);
        std::thread([self, folder, captureHistoryId] {
            std::optional<capture::RenderedHistoryShot> rendered;
            try {
                if (const auto shot = capture::CaptureHistory::read(folder, captureHistoryId))
                    rendered = capture::renderHistoryShot(*shot);
            } catch (...) {
            }
            QMetaObject::invokeMethod(qApp, [self, rendered = std::move(rendered)]() mutable {
                if (!self)
                    return;
                if (!rendered || rendered->image.isNull()) {
                    if (self->m_pinHistoryModel)
                        self->m_pinHistoryModel->say(tr("这条历史记录已无法读取"), true);
                    return;
                }
                self->copyImage(rendered->image, rendered->project, true, true);
                if (self->m_pinHistoryModel)
                    self->m_pinHistoryModel->say(tr("已复制图片"));
            }, Qt::QueuedConnection);
        }).detach();
        return;
    }
    if (!filePath.isEmpty()) {
        QPointer<CaptureApp> self(this);
        std::thread([self, filePath] {
            QImageReader reader(filePath);
            reader.setAutoTransform(true);
            QImage image = reader.read();
            QMetaObject::invokeMethod(qApp, [self, image = std::move(image)]() mutable {
                if (!self)
                    return;
                if (image.isNull()) {
                    if (self->m_pinHistoryModel)
                        self->m_pinHistoryModel->say(tr("这条历史记录已无法读取"), true);
                    return;
                }
                self->copyImage(image, {}, true, true);
                if (self->m_pinHistoryModel)
                    self->m_pinHistoryModel->say(tr("已复制图片"));
            }, Qt::QueuedConnection);
        }).detach();
    }
}

void CaptureApp::editPinHistoryFromPanel(quint64 memoryId, const QString& captureHistoryId, qint64 clipId, const QString& filePath)
{
    Q_UNUSED(clipId);
    if (memoryId != 0) {
        if (const capture::PinHistoryEntry* entry = m_pinHistory.find(memoryId)) {
            if (!entry->copiedText.isEmpty())
                return;
            const QImage image = capture::PinHistory::resolveImage(*entry);
            capture::CaptureEditor* ed = editor();
            if (!ed || !ed->openImage(image, entry->sourcePath, entry->project)) {
                if (m_pinHistoryModel)
                    m_pinHistoryModel->say(tr("没能打开编辑窗口"), true);
            }
            return;
        }
    }
    if (!captureHistoryId.isEmpty() && m_capture) {
        const QString folder = m_capture->historyFolder();
        QPointer<CaptureApp> self(this);
        std::thread([self, folder, captureHistoryId] {
            std::optional<capture::RenderedHistoryShot> rendered;
            try {
                if (const auto shot = capture::CaptureHistory::read(folder, captureHistoryId))
                    rendered = capture::renderHistoryShot(*shot);
            } catch (...) {
            }
            QMetaObject::invokeMethod(qApp, [self, rendered = std::move(rendered)]() mutable {
                if (!self)
                    return;
                capture::CaptureEditor* ed = self->editor();
                if (!rendered || rendered->image.isNull() || !ed || !ed->openImage(rendered->image, {}, rendered->project)) {
                    if (self->m_pinHistoryModel)
                        self->m_pinHistoryModel->say(tr("没能打开编辑窗口"), true);
                }
            }, Qt::QueuedConnection);
        }).detach();
        return;
    }
    if (!filePath.isEmpty()) {
        QPointer<CaptureApp> self(this);
        std::thread([self, filePath] {
            QImageReader reader(filePath);
            reader.setAutoTransform(true);
            QImage image = reader.read();
            QMetaObject::invokeMethod(qApp, [self, image = std::move(image)]() mutable {
                if (!self)
                    return;
                capture::CaptureEditor* ed = self->editor();
                if (image.isNull() || !ed || !ed->openImage(image, {}, {})) {
                    if (self->m_pinHistoryModel)
                        self->m_pinHistoryModel->say(tr("没能打开编辑窗口"), true);
                }
            }, Qt::QueuedConnection);
        }).detach();
    }
}

void CaptureApp::removePinHistoryFromPanel(quint64 memoryId, const QString& captureHistoryId, qint64 clipId)
{
    QString diskId = captureHistoryId;
    if (memoryId != 0) {
        if (const capture::PinHistoryEntry* entry = m_pinHistory.find(memoryId); entry && diskId.isEmpty())
            diskId = entry->captureHistoryId;
        if (m_pins) {
            if (capture::PinWindow* pin = m_pins->findHistoryPin(memoryId)) {
                pin->setHistoryId(0);
                pin->setSkipHistoryOnClose(true);
            }
        }
        m_pinHistory.remove(memoryId);
    }
    if (!diskId.isEmpty() && m_capture) {
        m_capture->removeHistory(diskId);
        m_diskHistoryTried.removeAll(diskId);
    }
    if (clipId > 0) {
        std::erase_if(m_clipScreenshots, [clipId](const CapturePinHistory::ClipScreenshot& s) { return s.clipId == clipId; });
        m_protocol.tool(u"screenshot_history_remove"_s, {{u"id"_s, clipId}});
    }
    if (memoryId != 0) {
        const QString prefix = u"mem:%1:"_s.arg(memoryId);
        for (auto it = m_pinHistoryOcrCache.begin(); it != m_pinHistoryOcrCache.end();) {
            if (it.key().startsWith(prefix))
                it = m_pinHistoryOcrCache.erase(it);
            else
                ++it;
        }
    }
    if (!diskId.isEmpty())
        m_pinHistoryOcrCache.remove(u"disk:"_s + diskId);
    if (clipId > 0)
        m_pinHistoryOcrCache.remove(u"clip:"_s + QString::number(clipId));
    stopPinHistoryOcr();
    refreshPinHistoryWindow();
    if (m_idleTrim)
        m_idleTrim->poke();
}

void CaptureApp::clearPinHistoryFromPanel()
{
    stopPinHistoryOcr();
    m_pinHistoryOcrCache.clear();
    if (m_pins) {
        for (capture::PinWindow* pin : m_pins->all()) {
            if (pin && pin->historyId() != 0)
                pin->setHistoryId(0);
        }
    }
    m_pinHistory.clear();
    m_diskHistoryTried.clear();
    m_lastPinnedClipboardSeq = 0;
    if (m_settings.options().pinSource != u"pins"_s && m_capture)
        m_capture->clearHistory();
    refreshPinHistoryWindow();
    if (m_pinHistoryModel)
        m_pinHistoryModel->say(tr("已清空历史贴图"));
    if (m_idleTrim)
        m_idleTrim->poke();
}

void CaptureApp::openScreenshotHistory()
{
    m_protocol.tool(u"show_launcher"_s, {{u"screenshots"_s, true}, {u"text"_s, u"jt "_s}});
}

void CaptureApp::openRecordingFolder()
{
    const QString configured = m_settings.options().recordingFolder;
    const QString folder = configured.isEmpty() ? capture::defaultRecordingFolder() : configured;
    openFolderOrNotify(folder, tr("录屏文件夹"));
}

void CaptureApp::openSaveFolder()
{
    const QString configured = m_settings.options().saveFolder;
    const QString folder = configured.isEmpty() ? capture::screenshotsFolder() : configured;
    openFolderOrNotify(folder, tr("截图文件夹"));
}

void CaptureApp::openFolderOrNotify(const QString& folder, const QString& label)
{
    const QString native = QDir::toNativeSeparators(folder.trimmed());
    if (native.isEmpty() || (!QDir(native).exists() && !QDir().mkpath(native))) {
        notify(label, tr("无法创建或访问文件夹“%1”，请检查路径是否存在及是否有写入权限。").arg(native));
        return;
    }
    QPointer<CaptureApp> self(this);
    shell::open(native, false, [self, native, label](bool ok) {
        if (!ok && self)
            self->notify(label, tr("没能打开文件夹“%1”，请检查路径是否存在或稍后重试。").arg(native));
    });
}

} // namespace ws::captureplugin
