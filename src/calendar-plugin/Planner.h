#pragma once

#include "Calendar.h"
#include <QJsonObject>
#include <QObject>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

namespace ws::calendar {

class Planner : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by the plugin")
    Q_PROPERTY(QVariantMap month READ month NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList agenda READ agenda NOTIFY changed FINAL)
    Q_PROPERTY(QVariantMap clock READ clock NOTIFY clockChanged FINAL)
    Q_PROPERTY(QString issue READ issue NOTIFY problem FINAL)
    Q_PROPERTY(QString fallback MEMBER fallback NOTIFY problem FINAL)
public:
    explicit Planner(const QString& folder);
    QVariantMap month() const;
    QVariantList agenda() const;
    QVariantMap clock() const
    {
        auto result = settings.toVariantMap();
        if (!loaded && !path.isEmpty())
            result.insert(QStringLiteral("enabled"), false);
        return result;
    }
    QString issue() const { return error; }
    QString fallback;
    Q_INVOKABLE void select(const QString& iso);
    Q_INVOKABLE void move(int months, int days);
    Q_INVOKABLE QString describe(const QString& iso) const;
    Q_INVOKABLE QString format(const QString& pattern) const;
    static QString clockText(const QDateTime& now, const QString& pattern);
    Q_INVOKABLE bool configure(const QJsonObject& values);
    Q_INVOKABLE bool save(int index, const QJsonObject& values);
    Q_INVOKABLE bool remove(int index);
    void tick(QDateTime now);
    void reload();
signals:
    void changed();
    void clockChanged();
    void problem();
    void remind(QString title, QString text);

private:
    QString path, error;
    QDate today = QDate::currentDate(), selected = today;
    QList<Event> events;
    QJsonObject settings;
    bool loaded = false;
    bool dirty = false;
    bool store(const QList<Event>& rows, const QJsonObject& prefs);
    bool failed(const char* stage, int code);
};

} // namespace ws::calendar
