// Ctrl+Shift+T in File Explorer, as in a browser: the tab (or window) closed
// last comes back (GitHub #572). The key is a hotkey of this plugin's only
// while a File Explorer window is in front, so in every other program
// Ctrl+Shift+T is that program's own (a browser's, an editor's). One thread
// of its own, which hears which window comes to the front (a WinEvent hook,
// out of context) and never calls into Explorer.
#pragma once

#include <functional>
#include <memory>
#include <string>

namespace tabs {

class ReopenKey {
public:
    // `pressed` is called on the key's thread: it only asks, and returns at once.
    ReopenKey(std::function<void()> pressed, std::function<void(const std::string&)> log);
    ~ReopenKey();
    ReopenKey(const ReopenKey&) = delete;
    ReopenKey& operator=(const ReopenKey&) = delete;

    void setEnabled(bool enabled);

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace tabs
