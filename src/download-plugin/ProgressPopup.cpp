#include "ProgressPopup.h"

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace downloads {
namespace {
constexpr wchar_t className[] = L"WinShunDownloadProgress";

void fill(HDC dc, RECT bounds, COLORREF color, int radius = 0)
{
    const auto brush = CreateSolidBrush(color);
    if (radius > 0) {
        const auto oldBrush = SelectObject(dc, brush);
        const auto oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom, 2 * radius, 2 * radius);
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
    } else {
        FillRect(dc, &bounds, brush);
    }
    DeleteObject(brush);
}
} // namespace

ProgressPopup::~ProgressPopup()
{
    if (window)
        DestroyWindow(window);
}

void ProgressPopup::hide()
{
    if (window) {
        if (GetCapture() == window)
            ReleaseCapture();
        ShowWindow(window, SW_HIDE);
        model = {};
        offset = 0;
    }
}

COLORREF ProgressPopup::color(const QString& token, int fallback) const
{
    bool ok = false;
    const auto value = theme.value(token).toString().mid(1).toUInt(&ok, 16);
    if (!ok)
        return GetSysColor(fallback);
    const int alpha = value >> 24;
    const auto mix = [alpha](int v, int base) { return ((v & 255) * alpha + base * (255 - alpha)) / 255; };
    return RGB(mix(value >> 16, GetRValue(background)), mix(value >> 8, GetGValue(background)),
               mix(value, GetBValue(background)));
}

bool ProgressPopup::showing(const QString& id) const
{
    if (!window || !IsWindowVisible(window))
        return false;
    for (int i = 0; i < pageSize(); ++i)
        if (model.rows.at(offset + i).id == id)
            return true;
    return false;
}

int ProgressPopup::pageSize() const
{
    return std::min(capacity, int(model.rows.size()));
}

int ProgressPopup::maxOffset() const
{
    return int(model.rows.size()) - pageSize();
}

void ProgressPopup::display(Model next, const QJsonObject& look)
{
    if (next.rows.isEmpty())
        return hide();
    const bool first = !window || !IsWindowVisible(window);
    const bool changed = first || theme != look || model.rows.size() != next.rows.size();
    if (first) {
        offset = wheel = 0;
    } else if (offset > 0) {
        // Keep the same file at the top as earlier downloads leave the list.
        const auto& anchor = model.rows.at(offset).id;
        for (int i = 0; i < next.rows.size(); ++i) {
            if (next.rows.at(i).id == anchor) {
                offset = i;
                break;
            }
        }
    }
    model = std::move(next);
    offset = std::min(offset, maxOffset());
    if (theme != look || first) {
        theme = look;
        background = GetSysColor(COLOR_WINDOW);
        background = color(u"background"_s, COLOR_WINDOW);
    }
    if (!window) {
        WNDCLASSW wc {};
        wc.lpfnWndProc = handle;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = className;
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return;
        window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            className, L"", WS_POPUP | WS_CLIPCHILDREN, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, this);
        if (!window)
            return;
        for (int i = 0; i < count; ++i)
            controls[i] = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | BS_OWNERDRAW,
                0, 0, 0, 0, window, reinterpret_cast<HMENU>(INT_PTR(i + 1)), wc.hInstance, nullptr);
    }
    if (first) {
        MONITORINFO info {sizeof info};
        if (GetMonitorInfoW(MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY), &info))
            SetWindowPos(window, nullptr, info.rcWork.left, info.rcWork.top, 1, 1, SWP_NOACTIVATE | SWP_NOZORDER);
    }
    if (changed)
        layout();
    else
        updatePage();
    if (first)
        ShowWindow(window, SW_SHOWNOACTIVATE);
}

void ProgressPopup::layout()
{
    MONITORINFO info {sizeof info};
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info))
        return;
    dpi = GetDpiForWindow(window);
    const auto& work = info.rcWork;
    capacity = std::clamp((int(work.bottom - work.top) - px(header + footer + 16)) / px(rowHeight), 1, maxRows);
    offset = std::min(offset, maxOffset());
    const int width = std::min(px(440), int(work.right - work.left));
    const int height = px(header + rowHeight * pageSize() + footer);
    const int x = std::max(int(work.left), int(work.right) - width - px(16));
    const int y = std::max(int(work.top), int(work.bottom) - height - px(16));
    SetWindowPos(window, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE);
    const int r = px(theme.value(u"menuRadius"_s).toInt(12));
    const auto region = r > 0 ? CreateRoundRectRgn(0, 0, width + 1, height + 1, 2 * r, 2 * r) : nullptr;
    if (!SetWindowRgn(window, region, TRUE) && region)
        DeleteObject(region);
    updatePage(true);
}

void ProgressPopup::scroll(int position)
{
    position = std::clamp(position, 0, maxOffset());
    if (position == offset)
        return;
    offset = position;
    updatePage();
}

RECT ProgressPopup::thumb() const
{
    RECT rect {};
    GetClientRect(window, &rect);
    const int top = px(header + 4);
    const int span = px(rowHeight * pageSize() - 8);
    const int length = std::max(px(24), MulDiv(span, pageSize(), int(model.rows.size())));
    const int y = top + MulDiv(span - length, offset, maxOffset());
    return {rect.right - px(10), y, rect.right - px(5), y + length};
}

void ProgressPopup::updatePage(bool force)
{
    RECT rect {};
    GetClientRect(window, &rect);
    const int right = rect.right - px(17);
    auto bind = [&](int i, const Button& button, int x, int y, int width) {
        if (!force && bindings[i] == button)
            return;
        const auto ctl = controls[i];
        // A file can disappear while the mouse button is held down.
        if (GetCapture() == ctl)
            SendMessageW(ctl, WM_CANCELMODE, 0, 0);
        bindings[i] = button;
        SetWindowTextW(ctl, qUtf16Printable(button.label));
        if (button.label.isEmpty()) {
            ShowWindow(ctl, SW_HIDE);
            return;
        }
        SetWindowPos(ctl, nullptr, x, px(y), px(width), px(30),
                     SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
        InvalidateRect(ctl, nullptr, FALSE);
    };
    QString caption;
    for (int i = 0; i < maxRows; ++i) {
        if (i >= pageSize()) {
            bind(2 * i, {}, 0, 0, 0);
            bind(2 * i + 1, {}, 0, 0, 0);
            continue;
        }
        const auto& row = model.rows.at(offset + i);
        if (i)
            caption += u" | "_s;
        caption += row.name + u" · "_s + row.status + u" · "_s + row.detail;
        const int y = header + rowHeight * i + 7;
        bind(2 * i, row.primary, right - px(146), y, row.cancel.label.isEmpty() ? 146 : 66);
        bind(2 * i + 1, row.cancel, right - px(74), y, 74);
    }
    const int y = header + pageSize() * rowHeight + 10;
    bind(history, {History, model.history, {}}, px(17), y, 105);
    bind(bulk, model.bulk, right - px(110), y, 110);
    bind(collapse, {Hide, model.hide, {}}, right - px(60), 8, 60);
    SetWindowTextW(window, qUtf16Printable(caption));
    InvalidateRect(window, nullptr, FALSE);
}

void ProgressPopup::text(HDC dc, const QString& value, RECT rect, int size, COLORREF ink, UINT flags, bool bold) const
{
    const auto font = CreateFontW(-px(size), 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    const auto old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, ink);
    DrawTextW(dc, qUtf16Printable(value), int(value.size()), &rect, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | flags);
    SelectObject(dc, old);
    DeleteObject(font);
}

void ProgressPopup::paint(HDC dest)
{
    RECT rect {};
    GetClientRect(window, &rect);
    const int width = rect.right;
    const auto dc = CreateCompatibleDC(dest);
    const auto bitmap = CreateCompatibleBitmap(dest, width, rect.bottom);
    const auto old = SelectObject(dc, bitmap);
    fill(dc, rect, color(u"windowEdge"_s, COLOR_WINDOWFRAME));
    InflateRect(&rect, -1, -1);
    fill(dc, rect, background, std::max(0, px(theme.value(u"menuRadius"_s).toInt(12)) - 1));
    const auto accent = color(u"accent"_s, COLOR_HIGHLIGHT);
    const int pad = px(17);
    const auto ink = color(u"text"_s, COLOR_WINDOWTEXT);
    const auto muted = color(u"subtext"_s, COLOR_WINDOWTEXT);
    const auto line = color(u"controlBorder"_s, COLOR_3DFACE);
    text(dc, model.title, {pad, 0, width - px(90), px(header)}, 15, ink, DT_END_ELLIPSIS, true);
    for (int i = 0; i <= pageSize(); ++i) {
        const int top = header + rowHeight * i;
        fill(dc, {pad, px(top), width - pad, px(top) + 1}, line);
        if (i == pageSize())
            break;
        const auto& row = model.rows.at(offset + i);
        const int end = width - px(171);
        text(dc, row.name, {pad, px(top + 6), end - px(78), px(top + 38)}, 14, ink, DT_END_ELLIPSIS, true);
        text(dc, row.status, {end - px(75), px(top + 6), end, px(top + 38)}, 13, accent, DT_RIGHT, true);
        RECT track {pad, px(top + 44), width - pad, px(top + 49)};
        fill(dc, track, line, px(3));
        if (row.progress > 0) {
            track.right = pad + std::max(1, int(double(width - 2 * pad) * std::min(1., row.progress)));
            fill(dc, track, accent, px(3));
        }
        text(dc, row.detail, {pad, px(top + 52), width - pad, px(top + 80)}, 13, muted, DT_END_ELLIPSIS);
    }
    if (maxOffset() > 0)
        fill(dc, thumb(), muted, px(3));
    BitBlt(dest, 0, 0, width, rect.bottom + 1, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

void ProgressPopup::drawButton(const DRAWITEMSTRUCT& item)
{
    const auto index = item.CtlID - 1;
    if (index >= count)
        return;
    const auto& button = bindings[index];
    const bool link = button.action == History;
    const bool pressed = item.itemState & ODS_SELECTED;
    const auto bg = pressed ? u"pressed"_s : (item.itemState & ODS_HOTLIGHT) ? u"controlHover"_s : u"control"_s;
    fill(item.hDC, item.rcItem, background);
    if (!link || pressed)
        fill(item.hDC, item.rcItem, color(bg, COLOR_BTNFACE), px(theme.value(u"controlRadius"_s).toInt(6)));
    const auto ink = link ? u"accent"_s : (button.action == Cancel || button.action == Confirm) ? u"danger"_s : u"text"_s;
    text(item.hDC, button.label, item.rcItem, 13, color(ink, COLOR_BTNTEXT), link ? DT_LEFT : DT_CENTER);
}

LRESULT CALLBACK ProgressPopup::handle(HWND hwnd, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    auto* self = reinterpret_cast<ProgressPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self || !self->window)
        return DefWindowProcW(hwnd, message, w, l);
    switch (message) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps {};
        self->paint(BeginPaint(hwnd, &ps));
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DRAWITEM:
        self->drawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(l));
        return TRUE;
    case WM_DPICHANGED:
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        if (IsWindowVisible(hwnd))
            self->layout();
        return 0;
    case WM_MOUSEWHEEL:
        self->wheel += GET_WHEEL_DELTA_WPARAM(w);
        self->scroll(self->offset - self->wheel / WHEEL_DELTA);
        self->wheel %= WHEEL_DELTA;
        return 0;
    case WM_LBUTTONDOWN:
        if (self->maxOffset() > 0) {
            const auto bar = self->thumb();
            const int y = HIWORD(l);
            if (LOWORD(l) < bar.left - self->px(5) || y < self->px(header)
                || y >= self->px(header + self->pageSize() * rowHeight))
                break;
            if (y < bar.top || y >= bar.bottom)
                self->scroll(self->offset + (y < bar.top ? -1 : 1) * self->pageSize());
            else {
                self->drag = y - bar.top;
                SetCapture(hwnd);
            }
        }
        return 0;
    case WM_MOUSEMOVE:
        if (self->drag >= 0 && self->maxOffset() > 0) {
            const auto bar = self->thumb();
            const int span = self->px(rowHeight * self->pageSize() - 8) - (bar.bottom - bar.top);
            const int pos = int(short(HIWORD(l))) - self->px(header + 4) - self->drag;
            self->scroll(MulDiv(pos, self->maxOffset(), span));
        }
        return 0;
    case WM_LBUTTONUP:
        if (GetCapture() == hwnd)
            ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        self->drag = -1;
        return 0;
    case WM_CLOSE:
        if (self->clicked)
            self->clicked(Hide, {});
        return 0;
    case WM_COMMAND:
        if (HIWORD(w) == BN_CLICKED && LOWORD(w) >= 1 && LOWORD(w) <= count && self->clicked) {
            const auto& button = self->bindings[LOWORD(w) - 1];
            if (!button.label.isEmpty() && HWND(l) == self->controls[LOWORD(w) - 1])
                self->clicked(button.action, button.id);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, message, w, l);
}
} // namespace downloads
