#pragma once

#include <QString>
#include <QTimer>
#include <functional>
#include <windows.h>

namespace downloads {

class DownloadTray {
public:
    enum Action { Toggle, Manage, History, PauseAll, ResumeAll };
    struct Model {
        QString tooltip, manage, history, bulk;
        bool resume = false;
    };
    DownloadTray();
    ~DownloadTray();
    void display(Model next);
    void hide();
    std::function<void(Action)> clicked;

private:
    static LRESULT CALLBACK handle(HWND, UINT, WPARAM, LPARAM);
    void publish();
    void menu(POINT anchor);

    Model model;
    HWND window = nullptr;
    HICON icon = nullptr;
    UINT taskbarCreated = 0;
    bool registered = false, menuOpen = false;
    QTimer retry;
};

} // namespace downloads
