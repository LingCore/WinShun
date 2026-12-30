#pragma once
#include <QImage>
#include <QObject>
#include <QTimer>
#include <QVariantMap>

#include <windows.h>

namespace ws::calendar {

// One child per taskbar, exactly over the clock. Explorer owns the geometry.
// The child goes away with Explorer or the plugin. No shell settings are changed.
class Clock : public QObject {
    Q_OBJECT
public:
    ~Clock() override;
    void apply(QVariantMap settings);
    bool underPointer() const;
    static QImage render(const QVariantMap& prefs, QSize size, int dpi, bool dark, bool hover);
signals:
    void pressed(bool settings);
    void available(bool ok);

private:
    void locate();
    void attach(const QHash<HWND, QRect>& positions);
    void paint();
    static LRESULT CALLBACK dispatch(HWND window, UINT message, WPARAM wp, LPARAM lp);
    QHash<HWND, HWND> children;
    QVariantMap prefs;
    QTimer refresh, check;
    bool reading = false;
    bool started = false;
};
} // namespace ws::calendar
