#pragma once

#include "Proxy.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <list>

namespace downloads {

class Http;

QUrl parseLink(const QString& text);
QString fileName(const QUrl& url, const QString& disposition = {});
qint64 responseSize(Http* http, int status);
bool browserResponse(Http* http, bool video);

class Transfer final : public QObject {
    Q_OBJECT
public:
    enum State { Queued, Running, Paused, Failed, Done };

    explicit Transfer(const QUrl& url, const QString& folder, QObject* parent);
    ~Transfer() override;
    static Transfer* restore(const QJsonObject& saved, QObject* parent);
    QJsonObject save() const;
    void start(int connections, bool chinese);
    void pause();
    bool discard();
    void sample();

    QString id;
    QUrl url;
    QString folder;
    QString name;
    State state = Queued;
    QString error;
    qint64 received = 0;
    qint64 total = -1;
    qint64 speed = 0;
    qint64 browserSize = -2; // -2 manual, -1 browser response of unknown size
    bool video = false;
    bool resumable() const { return !m_validator.isEmpty(); }
    int connections() const { return int(m_requests.size()); }

signals:
    void changed();

private:
    struct Segment {
        qint64 next;
        qint64 end; // exclusive, -1 for unknown length
        Http* owner = nullptr;
        qint64 requestedEnd = 0; // original HTTP boundary, even after a split
        qint64 sampled = 0;
        int slowTicks = 0;
        bool validated = false;
    };
    enum Mode { Probe, Range, Full };
    void request(Mode mode, Segment* part = nullptr);
    void fillConnections();
    void tune();
    void retire(Segment& part);
    void onHeaders(Http* http, Mode mode, Segment* part, int status);
    void onData(Http* http, Segment* part, QByteArrayView bytes);
    void onEnd(Http* http, Segment* part, unsigned long code);
    void stopRequests();
    void retry(const QString& message);
    void fail(const QString& message);
    void publish();
    bool openPart();
    void closePart();
    bool resetFile();
    bool validSegments() const;
    QString partPath() const;

    bool zh = true;
    int m_limit = 1;
    int m_target = 1;
    int m_rebuilds = 0;
    int m_stableTicks = 0;
    qint64 m_tuneSample = 0;
    qint64 m_baseline = 0;
    QTimer m_tuner;
    int m_retries = 0;
    QTimer m_backoff;
    QElapsedTimer m_clock;
    qint64 m_sample = 0;
    QList<Http*> m_requests;
    // Requests hold pointers to their ranges while idle workers split off tails.
    std::list<Segment> m_segments;
    Proxy m_proxy;
    QString m_validator;
    QString m_fileId;
    void* m_file = nullptr;
};

} // namespace downloads
