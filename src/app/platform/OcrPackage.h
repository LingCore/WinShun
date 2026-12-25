#pragma once

#include "Download.h"
#include "FormulaModel.h"

#include <QJsonObject>
#include <QObject>
#include <QFileSystemWatcher>
#include <QString>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <memory>
#include <thread>

namespace ws {

namespace ocr {
struct File {
    QString path;
    QByteArray sha256;
    qint64 size = 0;
};
struct Package {
    QString version;
    QString name;
    qint64 downloadBytes = 0;
    QList<File> files;
};
Package package();
QString verify(const QByteArray& archive, const Package& package, const std::atomic_bool& cancelled);
// Move a staged component within its volume. Returns a Windows error or 0.
quint32 renameComponentFolder(const QString& source, const QString& destination, const std::atomic_bool* cancelled = nullptr);
// Extracts only pinned files; verifies every size and hash before publishing.
// A failed or cancelled operation leaves the previous installed copy intact.
QString install(const QByteArray& archive, const QString& root, const Package& package, const std::atomic_bool& cancelled);
// Removes leftover .previous-* backups, interrupted staging folders, and obsolete
// ppocr-* runtime folders under `root` without following links or touching locked installs.
int sweepLeftovers(const QString& root);

// The larger reading model (OcrFiles: ocr::preciseModel), one file fetched
// from where RapidOCR publishes it and taken only with this size and hash.
struct Model {
    QString url;
    QByteArray sha256;
    qint64 size = 0;
};
Model preciseSpec();
// The file as ocr::preciseModel finds it, or nothing: staged beside its
// place and moved in whole. Empty, or why not in words for the user.
QString installPrecise(const QByteArray& model, const Model& spec, const std::atomic_bool& cancelled);
// Empty, or why it is still there (a reader has it open).
QString removePrecise();

// A reading model of the user's own (OcrFiles: ocr::ownModel): the file
// picked is tried (PaddleOcr::tryReadingModel, with the .txt of its name
// beside it as its dictionary when it has no characters of its own), then
// copied in whole. Empty, or why not in words for the user.
QString installOwn(const QString& file, const QString& programFolder, const std::atomic_bool& cancelled);
QString removeOwn();

// Reading models for other writing (PP-OCRv5's, where RapidOCR publishes
// them beside the larger one): each reads its language with English and
// digits, and no Chinese. One is fetched, checked by size and hash, and taken
// as installOwn takes a file of the user's, under its file's name: in use
// before the larger and the tiny one, and known again by that name.
struct Language {
    QString id; // "korean"
    Model model;
};
QList<Language> languages();
QString fileName(const Model& model); // the last part of its address
// Privacy-safe OCR component and active recognition model state for
// WinShun-diagnostics.zip (no custom filenames or user paths).
QJsonObject diagnosticStatus(const QString& programFolder);
}

// The larger reading model in the settings: fetched, installed and removed.
// Installed is in use (PaddleOcr::load), by the next reader that is made.
class OcrModel : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")
    Q_PROPERTY(bool installed READ installed NOTIFY changed FINAL)
    Q_PROPERTY(bool busy READ busy NOTIFY changed FINAL)
    Q_PROPERTY(double progress READ progress NOTIFY changed FINAL)
    Q_PROPERTY(QString status READ status NOTIFY changed FINAL)
    Q_PROPERTY(QString downloadSize READ downloadSize CONSTANT FINAL)
    Q_PROPERTY(QString link READ link CONSTANT FINAL)
    // The user's own reading model in use, by its file's name; else empty.
    Q_PROPERTY(QString ownName READ ownName NOTIFY changed FINAL)
    // 识别其他语言: what can be picked ({value, text}; the first is none),
    // the one in use (its id, else empty), and its download's own progress,
    // message and, once a download failed, address to fetch it by hand.
    Q_PROPERTY(QVariantList languages READ languages CONSTANT FINAL)
    Q_PROPERTY(QString language READ language NOTIFY changed FINAL)
    Q_PROPERTY(bool languageBusy READ languageBusy NOTIFY changed FINAL)
    Q_PROPERTY(QString languageStatus READ languageStatus NOTIFY changed FINAL)
    Q_PROPERTY(QString languageLink READ languageLink NOTIFY changed FINAL)
    Q_PROPERTY(bool working READ working NOTIFY changed FINAL) // at either: nothing else can start

public:
    explicit OcrModel(QObject* parent = nullptr, download::Fetcher fetcher = {}, ocr::Model spec = ocr::preciseSpec(),
        const QString& programFolder = {});
    ~OcrModel() override;
    bool installed() const { return m_installed; }
    bool busy() const { return m_busy && !m_languageTask; }
    double progress() const { return m_progress; }
    QString status() const { return m_status; } // of the last download or removal; empty before any
    QString downloadSize() const;
    QString link() const { return m_spec.url; } // the model file's address, for 复制下载地址
    QVariantList languages() const;
    QString language() const { return m_language; }
    bool languageBusy() const { return m_busy && m_languageTask; }
    QString languageStatus() const { return m_languageStatus; }
    QString languageLink() const { return m_languageLink; }
    bool working() const { return m_busy; }
    // Fetched, checked, tried and in use; empty: back to the models above.
    Q_INVOKABLE void useLanguage(const QString& id);
    void setLanguages(QList<ocr::Language> languages) { m_languages = std::move(languages); } // tests and previews
    Q_INVOKABLE void download();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void installLocal();
    Q_INVOKABLE void remove();
    QString ownName() const { return m_ownName; }
    Q_INVOKABLE void chooseOwn(); // asks for the file (ownRequested)
    Q_INVOKABLE void removeOwn();
    void useOwnFile(const QString& file); // tried, then copied in and used
    void installFile(const QString& file); // the .onnx file itself, fetched by hand
    void refresh(); // another window, or the screenshot plugin, installed or removed it

signals:
    void changed();
    void localRequested();
    void ownRequested();

private:
    void start(const QString& source);
    download::Fetcher m_fetcher;
    ocr::Model m_spec;
    QString m_programFolder;
    QString m_ownName;
    QList<ocr::Language> m_languages = ocr::languages();
    QString m_language;
    QString m_languageStatus;
    QString m_languageLink;
    bool m_languageTask = false; // what is busy is a language's download
    bool m_installed = false;
    bool m_busy = false;
    double m_progress = 0;
    QString m_status;
    std::shared_ptr<std::atomic_bool> m_cancel;
    QFileSystemWatcher m_watcher;
    std::jthread m_worker; // joined before the QObject and cancellation state are destroyed
};

class OcrPackage : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")
    Q_PROPERTY(bool available READ available NOTIFY changed FINAL)
    Q_PROPERTY(bool busy READ busy NOTIFY changed FINAL)
    Q_PROPERTY(double progress READ progress NOTIFY changed FINAL)
    Q_PROPERTY(QString status READ status NOTIFY changed FINAL)
    Q_PROPERTY(QString downloadSize READ downloadSize CONSTANT FINAL)
    Q_PROPERTY(QString link READ link CONSTANT FINAL)
    Q_PROPERTY(ws::OcrModel* preciseModel READ preciseModel CONSTANT FINAL)
    Q_PROPERTY(ws::FormulaModel* formulaModel READ formulaModel CONSTANT FINAL)

public:
    explicit OcrPackage(QObject* parent = nullptr, const QString& programFolder = {}, download::Fetcher fetcher = {});
    ~OcrPackage() override;
    bool available() const { return m_available; }
    bool busy() const { return m_busy; }
    double progress() const { return m_progress; }
    QString status() const { return m_available && !m_busy ? tr("增强识别已安装，可以离线使用。") : m_status; }
    QString downloadSize() const;
    // Where this version's package is, to fetch by hand on a computer that
    // is online and install from the file (复制下载地址, GitHub #595).
    QString link() const;
    Q_INVOKABLE void download();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void installLocal();
    void installFile(const QString& file); // local archives, including the full offline distribution
    void refresh();
    OcrModel* preciseModel() const { return m_precise; } // offered once this package is there
    FormulaModel* formulaModel() const { return m_formula; } // runs on this package: fetches it first

signals:
    void changed();
    void localRequested();

private:
    void start(const QString& source);
    QString m_programFolder;
    download::Fetcher m_fetcher;
    bool m_available = false;
    bool m_busy = false;
    double m_progress = 0;
    QString m_status;
    std::shared_ptr<std::atomic_bool> m_cancel;
    QFileSystemWatcher m_watcher;
    OcrModel* m_precise; // a child
    FormulaModel* m_formula = nullptr; // a child
    std::jthread m_worker; // joined before the QObject and cancellation state are destroyed
};

} // namespace ws
