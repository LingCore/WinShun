#pragma once

#include <QJsonObject>
#include <QString>
#include <QList>
#include <array>
#include <functional>
#include <windows.h>

namespace downloads {

// A host UI window has no monitor/anchor option. This small native window
// uses the host's nativeLook and never takes activation from the browser.
class ProgressPopup {
public:
    enum Action { History, Pause, Resume, Cancel, Confirm, Reveal, Hide, PauseAll, ResumeAll };
    struct Button {
        Action action = Hide;
        QString label, id;
        bool operator==(const Button&) const = default;
    };
    struct Row {
        QString id, name, status, detail;
        double progress = -1;
        Button primary, cancel;
    };
    struct Model {
        QList<Row> rows;
        QString title, history, hide;
        Button bulk;
    };
    ~ProgressPopup();
    void display(Model model, const QJsonObject& look);
    void hide();
    bool showing(const QString& id) const;
    std::function<void(Action, const QString&)> clicked;

private:
    static LRESULT CALLBACK handle(HWND, UINT, WPARAM, LPARAM);
    void layout();
    void scroll(int position);
    void updatePage(bool force = false);
    int pageSize() const;
    int maxOffset() const;
    RECT thumb() const;
    void paint(HDC dc);
    void drawButton(const DRAWITEMSTRUCT& item);
    int px(int value) const { return MulDiv(value, dpi, 96); }
    COLORREF color(const QString& token, int fallback) const;
    void text(HDC, const QString&, RECT, int size, COLORREF, UINT flags, bool bold = false) const;

    HWND window = nullptr;
    static constexpr int maxRows = 3, header = 46, rowHeight = 86, footer = 50;
    static constexpr int history = maxRows * 2, bulk = history + 1, collapse = bulk + 1, count = collapse + 1;
    std::array<HWND, count> controls {};
    std::array<Button, count> bindings {};
    int offset = 0, wheel = 0, drag = -1, capacity = maxRows;
    UINT dpi = 96;
    Model model;
    QJsonObject theme;
    COLORREF background = 0;
};

} // namespace downloads
