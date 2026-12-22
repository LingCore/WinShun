#include "KeyListener.h" // KeyboardRawInputAside
#include "ShortcutCapture.h"

#include <QCoreApplication>
#include <QtLogging>

#include <utility>

namespace ws {

namespace {

// KeyboardRawInputAside's lines: the set-aside itself with WINSHUN_LOG_INFO
// (main.cpp's logToFile drops info lines without it), what Windows refused
// always. Written on the GUI thread, as TypeToSearch's are (that one's come
// from inside its hook): the capture's thread only sets the hook up and takes
// it down around them, and the settings window waits for it. With no
// application (a test), here.
void logRawInput(bool warning, const std::string& line)
{
    static const bool info = qEnvironmentVariableIsSet("WINSHUN_LOG_INFO");
    if (!warning && !info)
        return;
    auto write = [warning, line] {
        if (warning)
            qWarning("ShortcutCapture: %s", line.c_str());
        else
            qInfo("ShortcutCapture: %s", line.c_str());
    };
    if (QCoreApplication* app = QCoreApplication::instance())
        QMetaObject::invokeMethod(app, std::move(write), Qt::QueuedConnection);
    else
        write();
}

} // namespace

std::unique_ptr<ShortcutCapture> captureForWindow(QWindow* window, std::function<bool()> recording)
{
    // Shared with a hold of TypeToSearch's still on.
    return captureForWindow(window, std::move(recording), [] { return std::make_shared<KeyboardRawInputAside>(&logRawInput); });
}

} // namespace ws
