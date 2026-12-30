#include "Clock.h"

#include <QDateTime>
#include <QLocale>
#include <QPainter>
#include <QThreadPool>
#include <QRegularExpression>
#include <ole2.h>
#include <UIAutomation.h>
#include <wrl/client.h>

using namespace Qt::StringLiterals;
using Microsoft::WRL::ComPtr;
namespace ws::calendar {
namespace {
constexpr wchar_t widget[] = L"WinShun.Calendar.Clock";

QRect bounds(HWND w)
{
    RECT r {};
    GetWindowRect(w, &r);
    return QRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
}

bool darkBar()
{
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return !light;
}

// Windows 11 has no clock HWND. Do not assume the rightmost tray item is
// the clock: notifications and Show Desktop can both be to its right.
QRect measure(HWND bar, IUIAutomation* ui, IUIAutomationCondition* condition)
{
    const auto area = bounds(bar);
    if (area.isEmpty())
        return {};
    if (auto tray = FindWindowExW(bar, nullptr, L"TrayNotifyWnd", nullptr)) {
        HWND c = FindWindowExW(tray, nullptr, L"TrayClockWClass", nullptr);
        if (c && IsWindowVisible(c) && area.contains(bounds(c)))
            return bounds(c).translated(-area.topLeft());
    }
    if (auto c = FindWindowExW(bar, nullptr, L"ClockButton", nullptr);
        c && IsWindowVisible(c) && area.contains(bounds(c)))
        return bounds(c).translated(-area.topLeft());
    ComPtr<IUIAutomationElement> root;
    ComPtr<IUIAutomationElementArray> found;
    if (!ui || !condition || FAILED(ui->ElementFromHandle(bar, &root)) || !root
        || FAILED(root->FindAll(TreeScope_Descendants, condition, &found)) || !found)
        return {};
    int count = 0;
    found->get_Length(&count);
    QRect match;
    for (int i = 0; i < count; ++i) {
        ComPtr<IUIAutomationElement> item;
        if (FAILED(found->GetElement(i, &item)) || !item)
            continue;
        BSTR name = nullptr;
        RECT r {};
        item->get_CurrentName(&name);
        const auto accessible = QString::fromWCharArray(name);
        SysFreeString(name);
        static const QRegularExpression time(u"[0-9]{1,2}[:.][0-9]{2}"_s);
        if (!time.match(accessible).hasMatch() || FAILED(item->get_CurrentBoundingRectangle(&r)))
            continue;
        const QRect pos(r.left, r.top, r.right - r.left, r.bottom - r.top);
        if (!area.contains(pos) || !match.isEmpty() || pos.width() > MulDiv(220, int(GetDpiForWindow(bar)), 96))
            return {};
        match = pos.translated(-area.topLeft());
    }
    return match;
}

QHash<HWND, QRect> positions()
{
    ComPtr<IUIAutomation> ui;
    ComPtr<IUIAutomationCondition> condition;
    if (SUCCEEDED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&ui)))) {
        ComPtr<IUIAutomation2> timed;
        if (SUCCEEDED(ui.As(&timed))) {
            timed->put_ConnectionTimeout(1200);
            timed->put_TransactionTimeout(1200);
        }
        VARIANT v {};
        v.vt = VT_BSTR;
        v.bstrVal = SysAllocString(L"SystemTray.OmniButton");
        ui->CreatePropertyCondition(UIA_ClassNamePropertyId, v, &condition);
        VariantClear(&v);
    }
    QHash<HWND, QRect> result;
    for (auto type : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) {
        HWND bar = nullptr;
        while ((bar = FindWindowExW(nullptr, bar, type, nullptr))) {
            const auto pos = measure(bar, ui.Get(), condition.Get());
            if (pos.width() >= 32 && pos.height() >= 20)
                result.insert(bar, pos);
        }
    }
    return result;
}
} // namespace

Clock::~Clock()
{
    for (auto child : std::as_const(children))
        DestroyWindow(child);
    if (started)
        UnregisterClassW(widget, GetModuleHandleW(nullptr));
}

void Clock::apply(QVariantMap settings)
{
    prefs = std::move(settings);
    if (!started) {
        started = true;
        WNDCLASSW wc {};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = dispatch;
        wc.lpszClassName = widget;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        connect(&check, &QTimer::timeout, this, &Clock::locate);
        refresh.setSingleShot(true);
        refresh.setTimerType(Qt::PreciseTimer);
        connect(&refresh, &QTimer::timeout, this, &Clock::paint);
    }
    if (!prefs.value(u"enabled"_s).toBool()) {
        check.stop();
        refresh.stop();
        attach({});
        return;
    }
    check.start(15000);
    locate();
    paint();
}

void Clock::locate()
{
    if (reading)
        return;
    reading = true;
    // UIA can block on Explorer. Only the resulting rectangles reach the GUI.
    QThreadPool::globalInstance()->start([this] {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        QHash<HWND, QRect> result;
        try {
            if (SUCCEEDED(hr))
                result = positions();
        } catch (...) {
            qWarning("calendar: clock measurement");
        }
        if (SUCCEEDED(hr))
            CoUninitialize();
        QMetaObject::invokeMethod(
            this,
            [this, result] {
                reading = false;
                if (check.isActive())
                    attach(result);
            },
            Qt::QueuedConnection);
    });
}

void Clock::attach(const QHash<HWND, QRect>& locations)
{
    for (HWND bar : children.keys()) {
        if (!locations.contains(bar) || !IsWindow(children.value(bar)))
            DestroyWindow(children.take(bar));
    }
    bool changed = false;
    for (auto i = locations.cbegin(); i != locations.cend(); ++i) {
        HWND bar = i.key();
        auto child = children.value(bar);
        if (!child) {
            child = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOPARENTNOTIFY, widget, L"Win顺", WS_CHILD | WS_CLIPSIBLINGS,
                0, 0, 0, 0, bar, nullptr, GetModuleHandleW(nullptr), this);
            if (!child) {
                qWarning("calendar: clock window (%lu)", GetLastError());
                continue;
            }
            children.insert(bar, child);
        }
        const auto r = i.value();
        if (bounds(child).translated(-bounds(bar).topLeft()) != r || !IsWindowVisible(child)) {
            SetWindowPos(child, HWND_TOP, r.x(), r.y(), r.width(), r.height(), SWP_NOACTIVATE | SWP_SHOWWINDOW);
            changed = true;
        }
    }
    if (changed)
        paint();
    const HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr);
    emit available(!check.isActive() || (primary && IsWindowVisible(children.value(primary))));
}

bool Clock::underPointer() const
{
    POINT p {};
    GetCursorPos(&p);
    return children.values().contains(WindowFromPoint(p));
}

LRESULT CALLBACK Clock::dispatch(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_NCCREATE)
        SetWindowLongPtrW(
            w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    auto self = reinterpret_cast<Clock*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (self) {
        if (msg == WM_MOUSEACTIVATE)
            return MA_NOACTIVATE;
        if (msg == WM_LBUTTONUP || msg == WM_RBUTTONUP) {
            QMetaObject::invokeMethod(
                self, [self, msg] { emit self->pressed(msg == WM_RBUTTONUP); }, Qt::QueuedConnection);
            return 0;
        }
        if (msg == WM_MOUSEMOVE && !GetPropW(w, L"hover")) {
            TRACKMOUSEEVENT track {sizeof(track), TME_LEAVE, w, 0};
            TrackMouseEvent(&track);
            SetPropW(w, L"hover", reinterpret_cast<HANDLE>(1));
            self->paint();
        } else if (msg == WM_MOUSELEAVE) {
            RemovePropW(w, L"hover");
            self->paint();
        } else if (msg == WM_TIMECHANGE || msg == WM_THEMECHANGED)
            self->paint();
    }
    return DefWindowProcW(w, msg, wp, lp);
}

QImage Clock::render(const QVariantMap& p, QSize size, int dpi, bool dark, bool hover)
{
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    image.fill(dark ? (hover ? 0xff383b40 : 0xff25272b) : (hover ? 0xffe4eaf2 : 0xfff3f5fa));
    QPainter painter(&image);
    const int tone = p.value(u"tone"_s).toInt();
    painter.setPen(QColor::fromRgb(tone == 1 ? (dark ? 0xff83ceff : 0xff00549a)
            : tone == 2                      ? (dark ? 0xff86e4cb : 0xff006450)
                                             : (dark ? 0xfffafafa : 0xff17191c)));
    const auto now = QDateTime::currentDateTime();
    const QStringList fonts = {u"Segoe UI"_s, u"Consolas"_s, u"Microsoft YaHei UI"_s};
    QFont font(fonts.value(p.value(u"font"_s).toInt()));
    const bool single = p.value(u"bottom"_s).toString().isEmpty() || size.height() < MulDiv(29, dpi, 96);
    const int height = single ? size.height() : size.height() / 2;
    for (int i = 0; i < (single ? 1 : 2); ++i) {
        const auto text = QLocale().toString(now, p.value(i ? u"bottom"_s : u"top"_s).toString());
        const int width = size.width() - MulDiv(4, dpi, 96);
        font.setWeight(i ? QFont::Normal : QFont::DemiBold);
        int px = MulDiv(i ? 12 : 16, dpi, 96);
        font.setPixelSize(px);
        while (px > MulDiv(9, dpi, 96)
            && (QFontMetrics(font).horizontalAdvance(text) > width || QFontMetrics(font).height() > height))
            font.setPixelSize(--px);
        painter.setFont(font);
        painter.drawText(0, i * height, size.width(), height, Qt::AlignCenter,
            QFontMetrics(font).elidedText(text, Qt::ElideRight, width));
    }
    return image;
}

void Clock::paint()
{
    for (auto child : std::as_const(children)) {
        const auto size = bounds(child).size();
        if (size.isEmpty())
            continue;
        auto image = render(prefs, size, int(GetDpiForWindow(child)), darkBar(), GetPropW(child, L"hover") != nullptr);
        HDC dc = CreateCompatibleDC(nullptr);
        HBITMAP bitmap = image.toHBITMAP();
        auto old = SelectObject(dc, bitmap);
        POINT origin {};
        SIZE s {size.width(), size.height()};
        BLENDFUNCTION blend {AC_SRC_OVER, 0, 255, 0};
        if (!bitmap || !dc || !UpdateLayeredWindow(child, nullptr, nullptr, &s, dc, &origin, 0, &blend, ULW_ALPHA)) {
            qWarning("calendar: painting clock (%lu)", GetLastError());
            ShowWindow(child, SW_HIDE);
            emit available(false);
        }
        SelectObject(dc, old);
        DeleteObject(bitmap);
        DeleteDC(dc);
    }
    if (check.isActive() && !children.isEmpty()) {
        int unit
            = (prefs.value(u"top"_s).toString() + prefs.value(u"bottom"_s).toString()).contains(u's') ? 1000 : 60000;
        refresh.start(unit - int(QDateTime::currentMSecsSinceEpoch() % unit));
    }
}
} // namespace ws::calendar
