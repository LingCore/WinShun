// Reading another program's copy through OLE, the clipboard left free
// (GitHub #538).
//
// A program that copied through OLE (OleSetClipboard: Qt's clipboard, which
// screenshot tools and 微信 are built on, .NET's, WinRT's, Office, Firefox)
// draws what it copied only when it is asked for. Asked through the
// clipboard (GetClipboardData) it draws it while the clipboard is open, and
// no other program can open it meanwhile: a paste right after the copy finds
// it held and pastes nothing (Qt takes about a second for a big picture's
// PNG). Asked of its data object instead (OleGetClipboard), the clipboard
// stays free: a paste meanwhile waits for the program, it is never refused.
//
// On a thread of its own, an apartment of its own: the call's message loop
// runs no window of the caller's, and a program that never answers is given
// up after `timeout` (the thread ends when the call does, or with the
// process).
//
// Header only, no Qt: the history (ClipboardWatcher) and winshun.sync
// (ClipboardWin). Link ole32.
#pragma once

#include <windows.h>
#include <ole2.h>

#include <chrono>
#include <cstddef>
#include <future>
#include <memory>
#include <optional>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>

namespace ws::oleclipboard {

// Whether what is on the clipboard was copied through OLE: its data object
// is there to ask. Known without opening the clipboard.
inline bool owned()
{
    static const UINT privateData = ::RegisterClipboardFormatW(L"Ole Private Data");
    return privateData != 0 && ::IsClipboardFormatAvailable(privateData) != FALSE;
}

// `format`'s bytes (memory only) as a `Bytes` (QByteArray, std::string);
// empty when the copy has none, and beyond `maxBytes` (*tooBig set then).
template <typename Bytes>
Bytes read(IDataObject* data, UINT format, std::size_t maxBytes, bool* tooBig = nullptr)
{
    FORMATETC wanted {static_cast<CLIPFORMAT>(format), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium {};
    if (FAILED(data->GetData(&wanted, &medium)))
        return {};
    Bytes bytes;
    if (medium.tymed == TYMED_HGLOBAL && medium.hGlobal) {
        const SIZE_T size = ::GlobalSize(medium.hGlobal);
        if (size > maxBytes) {
            if (tooBig)
                *tooBig = true;
        } else if (const void* memory = ::GlobalLock(medium.hGlobal)) {
            using Size = decltype(bytes.size());
            bytes = Bytes(static_cast<const char*>(memory), static_cast<Size>(size));
            ::GlobalUnlock(medium.hGlobal);
        }
    }
    ::ReleaseStgMedium(&medium);
    return bytes;
}

// `work(IDataObject*)`'s result, with the copy's data object, on a thread of
// its own; nothing when there is none, or after `timeout` (*timedOut set).
// `work` must own all it uses: it may go on after this returns.
template <typename Work>
auto withCopy(Work work, std::chrono::milliseconds timeout, bool* timedOut = nullptr)
    -> std::optional<std::invoke_result_t<Work&, IDataObject*>>
{
    using Result = std::invoke_result_t<Work&, IDataObject*>;
    auto done = std::make_shared<std::promise<std::optional<Result>>>();
    std::future<std::optional<Result>> result = done->get_future();
    try {
        std::thread([done, work = std::move(work)]() mutable {
            std::optional<Result> value;
            if (SUCCEEDED(::OleInitialize(nullptr))) {
                IDataObject* data = nullptr;
                if (SUCCEEDED(::OleGetClipboard(&data)) && data) {
                    try {
                        value = work(data);
                    } catch (...) { // out of memory for a huge copy: nothing
                    }
                    data->Release();
                }
                ::OleUninitialize();
            }
            done->set_value(std::move(value));
        }).detach();
    } catch (const std::system_error&) {
        return std::nullopt;
    }
    if (result.wait_for(timeout) != std::future_status::ready) {
        if (timedOut)
            *timedOut = true;
        return std::nullopt;
    }
    return result.get();
}

} // namespace ws::oleclipboard
