#pragma once

#include "IdleTrim.h"
#include "Look.h"

#include <windows.h>

#include <functional>
#include <future>
#include <optional>
#include <string>

namespace deskbox {

// The box itself is a layered window. Give the system Edit control its own
// small popup so it owns the caret, selection, clipboard and IME composition.
class RenameEditor {
public:
    using Rename = std::function<std::wstring(const std::wstring&, const std::wstring&, Lang)>;
    using Closed = std::function<void(HWND)>;
    void setOnClosed(Closed cb) { m_onClosed = std::move(cb); }
    bool open(HWND owner, RECT label, bool list, UINT dpi, const Look& look, const std::wstring& path,
        const std::wstring& name, bool folder, Rename rename);
    bool handleKey(const MSG& msg);
    void close();
    void stop();
    HWND owner() const { return (m_frame && !m_dismissed) ? m_owner : nullptr; }

private:
    static LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void submit();
    void showError(std::wstring error);
    void paint(HDC dc) const;

    HWND m_owner = nullptr;
    HWND m_frame = nullptr;
    HWND m_input = nullptr;
    HFONT m_font = nullptr;
    HBRUSH m_background = nullptr;
    Look m_look;
    RECT m_work {};
    int m_top = 0;
    int m_height = 0;
    int m_padding = 0;
    std::wstring m_path;
    std::wstring m_error;
    bool m_dismissed = false;
    std::optional<wsplugin::Working> m_editing;
    Rename m_rename;
    Closed m_onClosed;
    std::future<std::wstring> m_pending;
};

} // namespace deskbox
