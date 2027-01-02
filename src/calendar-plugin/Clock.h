#pragma once

#include "ClockLink.h"
#include <QObject>
#include <QTimer>
#include <QVariantMap>
#include <functional>
#include <optional>

namespace ws::calendar {

class Clock : public QObject {
    Q_OBJECT
public:
    struct Hooks {
        std::function<DWORD()> taskbarProcess;
        std::function<HWND(DWORD)> endpoint;
        std::function<link::ConnectOutcome(DWORD)> connect;
        std::function<bool(HWND, HWND, link::Face*)> send;
        std::function<ULONGLONG()> now;
        int taskbarSettleMs = 1500;
        std::function<int(int)> retryDelayMs;
    };
    explicit Clock(Hooks hooks = {});
    ~Clock() override;
    void apply(QVariantMap settings);
    void stop();
    bool underPointer() const;
    HWND windowHandle() const { return sender; }
    int refreshIntervalMs() const { return lastRefreshIntervalMs; }
signals:
    void approached();
    void pressed(bool settings);
    void notificationCenterRequested();
    void availability(QString description);
    void systemTimeChanged();

private:
    static LRESULT CALLBACK receive(HWND window, UINT message, WPARAM wp, LPARAM lp);
    void tick();
    void handleTaskbarCreated();
    void clear(bool notifyReceiver = true);
    void report(const QString& reason, HRESULT code = S_OK, const char* phase = "connect");
    void nativeStatus(WPARAM packed, HRESULT hr);
    DWORD currentShell() const;
    HWND currentEndpoint(DWORD pid) const;
    ULONGLONG currentTimeMs() const;
    HWND sender = nullptr;
    HWND receiver = nullptr;
    UINT taskbarCreated = 0;
    DWORD shell = 0;
    bool starting = false;
    bool rescanPending = false;
    bool hoverSeen = false;
    bool hovering = false;
    bool activeLogged = false;
    link::ConnectGuard guard;
    link::Watchdog watchdog;
    std::optional<ULONGLONG> unavailableSince;
    QTimer timer;
    QTimer hoverTimer;
    QVariantMap prefs;
    QString issue;
    Hooks hooks;
    int lastRefreshIntervalMs = 0;
};
} // namespace ws::calendar
