#pragma once

#include "Proxy.h"
#include <QObject>
#include <QTimer>
#include <QUrl>

class QNetworkReply;

namespace downloads {

// A streaming GET. One outstanding read per request bounds memory even if
// the disk is slow. All signals and file operations run on the Qt thread.
class Http final : public QObject {
    Q_OBJECT
public:
    explicit Http(QObject* parent, const Proxy& proxy = Proxy::current);
    ~Http() override;
    void get(const QUrl& url, const QString& range, const QString& validator = {});
    void cancel();
    QString routeName(bool zh) const;
    QString header(unsigned long field) const;

signals:
    void headers(int status);
    void data(QByteArrayView bytes);
    void finished(unsigned long error);

private:
    struct Context;
    void send();
    void viaProxy();
    bool redirect(int status);
    Proxy m_proxy;
    QUrl m_url;
    QString m_range, m_validator;
    QNetworkReply* m_reply = nullptr;
    int m_redirects = 0;
    unsigned m_generation = 0;
    void complete(unsigned long event, unsigned long size);
    void started(bool ok);
    void finish(unsigned long error);

    Context* m_context = nullptr;
    void* m_connection = nullptr;
    void* m_request = nullptr;
    QTimer m_timeout;
};

} // namespace downloads
