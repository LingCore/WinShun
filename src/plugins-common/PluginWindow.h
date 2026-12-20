#pragma once

// What the DLLs of the plugins with a Qt window (QtHost.h) set up alike.

#include "FontFile.h"
#include "SystemTheme.h"

#include <QDir>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QJsonObject>
#include <QQuickImageProvider>
#include <QQuickWindow>
#include <QStringList>
#include <QStyleHints>

#include <algorithm>

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

namespace ws::pluginwindow {

inline void writeToStderr(const QByteArray& line)
{
    const HANDLE err = ::GetStdHandle(STD_ERROR_HANDLE);
    if (!err || err == INVALID_HANDLE_VALUE)
        return;
    DWORD put = 0;
    ::WriteFile(err, line.constData(), static_cast<DWORD>(line.size()), &put, nullptr);
}

// Qt's messages to stderr, which the plugin host logs, in UTF-8: without a
// console Qt gives them to OutputDebugString, and its own stderr logging
// (QT_FORCE_STDERR_LOGGING) writes the ANSI code page. Debug messages stay out. For
// qInstallMessageHandler.
inline void logToStderrAsUtf8(QtMsgType type, const QMessageLogContext& context, const QString& text)
{
    if (type != QtDebugMsg)
        writeToStderr(qFormatLogMessage(type, context, text).toUtf8() + '\n');
}

// The program's arguments, its own name left out: the DLL has no main().
inline QStringList arguments()
{
    QStringList result;
    int count = 0;
    if (LPWSTR* wide = ::CommandLineToArgvW(::GetCommandLineW(), &count)) {
        for (int i = 1; i < count; ++i)
            result.append(QString::fromWCharArray(wide[i]));
        ::LocalFree(wide);
    }
    return result;
}

// The program's icon in the title bars, read from an exe: Win顺's WinShun.exe.
class AppIcon : public QQuickImageProvider {
public:
    explicit AppIcon(const QString& exe)
        : QQuickImageProvider(QQuickImageProvider::Image)
        , m_exe(QDir::toNativeSeparators(exe))
    {
    }
    QImage requestImage(const QString&, QSize* size, const QSize& requested) override
    {
        const int side = requested.isValid() ? std::max(requested.width(), requested.height()) : 32;
        HICON icon = nullptr;
        ::SHDefExtractIconW(reinterpret_cast<LPCWSTR>(m_exe.utf16()), 0, 0, &icon, nullptr, MAKELONG(side, 0));
        QImage image;
        if (icon) {
            image = QImage::fromHICON(icon);
            ::DestroyIcon(icon);
        }
        if (image.isNull()) { // none (a preview without WinShun.exe): nothing drawn, not a failure
            image = QImage(side, side, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
        }
        if (size)
            *size = image.size();
        return image;
    }

private:
    const QString m_exe;
};

// Win顺's UI font (main.cpp, applyUiFont): Alibaba PuHuiTi from its fonts\.
// After setGraphicsApi(): the software renderer goes with GDI's fonts.
inline bool useUiFont(const QString& file)
{
    const QStringList families = QFontDatabase::applicationFontFamilies(
        ws::addInterfaceFont(file, QQuickWindow::graphicsApi() != QSGRendererInterface::Software));
    if (families.isEmpty()) {
        qWarning("UI font: nothing loaded from %s, using the system font", qUtf8Printable(QDir::toNativeSeparators(file)));
        return false;
    }
    QFont font(families.first());
    font.setHintingPreference(QFont::PreferVerticalHinting); // vertical only: full hinting moves glyphs sideways
    QGuiApplication::setFont(font);
    return true;
}

inline QString uiFontFile(const QString& appDir) { return appDir + QStringLiteral("/fonts/AlibabaPuHuiTi-3-55-Regular.ttf"); }

// Win顺's look as it says it (initialize, then `appearance` as it changes): the
// part that is the same in every window. The language is each window's own.
inline void applyLook(const QJsonObject& look)
{
    const QString theme = look.value(u"themeSetting").toString();
    QGuiApplication::styleHints()->setColorScheme(theme == u"dark" ? Qt::ColorScheme::Dark
            : theme == u"light"                                    ? Qt::ColorScheme::Light
                                                                   : Qt::ColorScheme::Unknown);
    ws::SystemTheme::setRoundedCorners(look.value(u"corners").toString(QStringLiteral("round")) == u"round");
    ws::SystemTheme::setUiSize(look.value(u"uiSize").toString(QStringLiteral("standard")));
    ws::SystemTheme::setUiStyle(look.value(u"uiStyle").toString());
    ws::SystemTheme::setGlassAppearance(look.value(u"glassTransparency").toInt(50), look.value(u"glassClarity").toInt(50));
    ws::SystemTheme::setHoverTips(look.value(u"hoverTips").toBool(true)); // 外观 › 悬停提示
}

} // namespace ws::pluginwindow
