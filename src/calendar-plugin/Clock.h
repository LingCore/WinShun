#pragma once

#include "ClockLink.h"
#include <QObject>
#include <QTimer>
#include <QVariantMap>

namespace ws::calendar {

class Clock : public QObject {
    Q_OBJECT
public:
    Clock();
    ~Clock() override;
    void apply(QVariantMap settings);
    void stop();
    bool underPointer() const;
signals:
    void approached();
    void pressed(bool settings);
    void notificationCenterRequested();
    void availability(QString description);
    void systemTimeChanged();

private:
    static LRESULT CALLBACK receive(HWND window, UINT message, WPARAM wp, LPARAM lp);
    void tick();
    void clear();
    void report(const QString& reason, HRESULT code = S_OK);
    HWND sender = nullptr;
    HWND receiver = nullptr;
    DWORD shell = 0;
    bool starting = false;
    bool blocked = false;
    bool hoverSeen = false;
    bool hovering = false;
    int quickRestarts = 0;
    ULONGLONG started = 0;
    link::Watchdog watchdog;
    QTimer timer;
    QTimer hoverTimer;
    QVariantMap prefs;
    QString issue;
};
} // namespace ws::calendar
