#pragma once

#include <QJsonObject>
#include <QStringList>

namespace downloads {

class BrowserSetup final {
public:
    BrowserSetup() = default;
    Q_DISABLE_COPY_MOVE(BrowserSetup)
    ~BrowserSetup() { stop(); }

    QString start(const QString& dir, bool zh);
    void stop();
    QString code() const { return session; }
    bool ready() const { return !registrations.isEmpty(); }
    QString defaultStore() const;
    QJsonObject guide(bool zh, const QString& status) const;

private:
    QString session, manifest;
    QStringList registrations;
    void* mapping = nullptr;
};

} // namespace downloads
