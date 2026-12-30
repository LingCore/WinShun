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
    bool underPointer() const;
signals:
    void approached();
    void pressed(bool settings);
    void availability(QString description);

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
    ULONGLONG started = 0;
    ULONGLONG acknowledged = 0;
    QTimer timer;
    QVariantMap prefs;
    QString issue;
};
} // namespace ws::calendar
