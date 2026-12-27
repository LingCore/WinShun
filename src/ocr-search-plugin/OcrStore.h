#pragma once

#include "platform/PaddleOcr.h"

#include <QJsonObject>
#include <QJsonArray>
#include <QSet>
#include <QSqlDatabase>
#include <QStringList>

#include <functional>

namespace ws::ocrsearch {

using Cancel = std::function<bool()>;
// Text as stored and as searched for: compatibility forms and case folded,
// traditional Chinese characters folded to simplified ones, and the spaces
// OCR puts between Chinese or Japanese characters dropped.
QString normalized(QString text);
// The normalized words of a content search's words (splitContentQuery().words).
QStringList searchTerms(const QString& words);
// Whether normalized `text` holds the normalized `term`: anywhere, or as a
// whole word when the term is one or two Latin letters or digits ("a4", "12").
bool containsTerm(QStringView text, QStringView term);
QString pathKey(const QString& path);
bool inside(const QString& path, const QString& folder);
QString locationText(const QJsonObject& source, const QString& fallback);
QJsonArray piecesToJson(const QList<OcrPiece>& pieces);
QList<OcrPiece> piecesFromJson(const QJsonArray& array);
// A stored file status with nothing left to do while the file is unchanged:
// done, or failed (only a manual "recheck all" redoes those).
bool settled(const QString& status);
// What a file's rows were made by: the reader's version and OCR search's own
// way of finding, decoding and rendering the pictures in it. A file made by
// another is read again.
QString pipelineEngine();
// The key of a picture's stored recognition (with its pixels, imageHash()):
// the reader's version and how it reads one picture. While these stay, a new
// pipeline that gives the same pixels reads nothing again.
QString recognizerEngine();

struct Hit {
    QString path;
    QString location;
    QString snippet;
    qint64 asset = 0;
    qint64 size = 0;
    qint64 modified = 0;
    QJsonObject source;
};

// One connection per calling thread. Images never go into the database:
// compressed recognition results are shared by their image-content hash.
class Store {
public:
    explicit Store(const QString& folder, int capacityMB = 512);
    ~Store();
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    // The stored status while the row still describes this file (same size,
    // modified time and engine); empty otherwise.
    QString state(const QString& path, qint64 size, qint64 modified, const QString& engine) const;
    // settled(state()).
    bool current(const QString& path, qint64 size, qint64 modified, const QString& engine) const;
    bool reuse(const QString& path, qint64 size, qint64 modified, const QByteArray& hash, const QString& engine,
        qint64 generation);
    void beginFile(const QString& path, qint64 size, qint64 modified, const QByteArray& hash, const QString& engine,
        qint64 generation);
    qint64 asset(const QByteArray& hash) const;
    qint64 putAsset(const QByteArray& hash, const QSize& size, const QList<OcrPiece>& pieces);
    void addPage(qint64 asset, const QString& label, const QJsonObject& source);
    void finishFile(const QString& status = QStringLiteral("ready"), const QString& error = {});
    void rollback();
    void status(const QString& path, qint64 size, qint64 modified, const QString& engine, qint64 generation,
        const QString& state, const QString& error);
    // Drops the rows under `root` that a complete walk did not see (`seen`:
    // pathKey()s), except under folders that could not be listed.
    void prune(const QString& root, const QSet<QString>& seen, const QStringList& unreadable = {});
    void retainFolders(const QStringList& roots);
    void compact();
    QJsonObject statistics() const;
    QList<Hit> search(
        const QString& words, int limit, const QJsonObject& filters = {}, const Cancel& cancel = {}) const;
    // The recognised pieces; `size`: the recognised image's size, their coordinate space.
    QList<OcrPiece> pieces(qint64 asset, QSize* size = nullptr) const;
    QString errorText() const;
    // The files where nothing was found to read, each with why.
    QString textlessText() const;
    // Files the last upgrade marked to be read again (statistics()'s
    // "recheck"), until a round over all folders has been completed.
    int recheckRemaining() const;
    void recheckDone();

private:
    QJsonArray pieceData(qint64 id, QSize* size) const;
    void exec(const QString& sql) const;
    void begin();
    void commit();
    void remove(const QStringList& paths);
    void uncap();
    void recap() noexcept;
    void rebuildTerms();
    void recheckOlderPipeline();
    void reclaim();
    QSqlDatabase m_db;
    QString m_connection;
    QString m_path;
    QString m_file;
    bool m_transaction = false;
    int m_page = 0;
    qint64 m_maxPages = 0;
    qint64 m_changes = 0; // rows written since the last compact()
};

} // namespace ws::ocrsearch
