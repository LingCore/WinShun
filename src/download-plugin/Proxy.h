#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>

namespace downloads {

struct Proxy {
    enum Route { System, Direct, Custom, Blocked };
    Route fallback = System;
    bool socks = false;
    QString host, user, password;
    quint16 port = 0;
    QHash<QString, Route> rules;

    Route route(QString domain) const;
    QString parse(const QJsonObject& values, bool zh);
    static Proxy current;
};

} // namespace downloads
