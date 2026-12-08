#include "ScintillaText.h"

#include "Win32Util.h"

#include <QScopeGuard>
#include <QStringDecoder>

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>

namespace ws::scintilla {

namespace {

// Scintilla.h's numbers; they have not changed since they were given.
constexpr UINT kGetCodePage = 2137;
constexpr UINT kGetSelText = 2161;
constexpr UINT kGetSelectionEmpty = 2650;
constexpr int kUtf8 = 65001;
// The longest selection read: all of it is copied, whatever of it is wanted.
constexpr LRESULT kMostBytes = 8 * 1024 * 1024;

std::optional<LRESULT> ask(HWND control, UINT message, DWORD timeoutMs, WPARAM wParam = 0, LPARAM lParam = 0)
{
    DWORD_PTR answer = 0;
    if (!::SendMessageTimeoutW(control, message, wParam, lParam, SMTO_ABORTIFHUNG, timeoutMs, &answer))
        return std::nullopt; // hung, gone, or an administrator's (UIPI)
    return static_cast<LRESULT>(answer);
}

} // namespace

bool isControl(HWND window)
{
    wchar_t name[32] = {};
    const int n = window ? ::GetClassNameW(window, name, static_cast<int>(std::size(name))) : 0;
    return std::wstring_view(name, static_cast<std::size_t>(std::max(n, 0))) == L"Scintilla";
}

QString decoded(QByteArrayView bytes, int codePage)
{
    if (bytes.isEmpty())
        return {};
    if (codePage == kUtf8) {
        // Stateful: a character cut off at the end is kept back, not made a U+FFFD.
        QStringDecoder utf8(QStringDecoder::Utf8);
        return utf8.decode(bytes);
    }
    // 0: single bytes, in the PC's own code page (a document Notepad++
    // calls ANSI); else the double-byte code page the document is in.
    const UINT page = codePage > 0 ? static_cast<UINT>(codePage) : CP_ACP;
    int length = static_cast<int>(bytes.size());
    // A lead byte left alone at the end is half a character.
    if (codePage > 0) {
        for (int i = 0; i < length;) {
            const int step = ::IsDBCSLeadByteEx(page, static_cast<BYTE>(bytes[i])) ? 2 : 1;
            if (i + step > length)
                length = i;
            i += step;
        }
    }
    if (length <= 0)
        return {};
    const int wide = ::MultiByteToWideChar(page, 0, bytes.data(), length, nullptr, 0);
    if (wide <= 0)
        return {};
    std::wstring text(static_cast<std::size_t>(wide), L'\0');
    ::MultiByteToWideChar(page, 0, bytes.data(), length, text.data(), wide);
    return QString::fromStdWString(text);
}

std::optional<QString> selectedText(HWND control, int mostCharacters, DWORD timeoutMs)
{
    // Most asks find the caret alone: answered without touching the program's memory.
    const std::optional<LRESULT> empty = ask(control, kGetSelectionEmpty, timeoutMs);
    if (!empty)
        return std::nullopt;
    if (*empty)
        return QString();
    // How many bytes it is; with or without the closing zero, by the Scintilla's age.
    const std::optional<LRESULT> length = ask(control, kGetSelText, timeoutMs);
    const std::optional<LRESULT> codePage = length ? ask(control, kGetCodePage, timeoutMs) : std::nullopt;
    if (!codePage)
        return std::nullopt;
    if (*length <= 0)
        return QString();
    if (*length > kMostBytes)
        return std::nullopt;

    DWORD pid = 0;
    if (!::GetWindowThreadProcessId(control, &pid))
        return std::nullopt;
    const win32::UniqueHandle process(
        ::OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process.valid())
        return std::nullopt;
    // Room for the text and its closing zero, should the length not count it. It comes zeroed.
    const auto room = static_cast<SIZE_T>(*length) + 1;
    void* const remote = ::VirtualAllocEx(process.get(), nullptr, room, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote)
        return std::nullopt;
    // Unanswered (hung): it may still write there later; the pages are left rather than freed under it.
    bool answered = false;
    const auto free = qScopeGuard([&] {
        if (answered)
            ::VirtualFreeEx(process.get(), remote, 0, MEM_RELEASE);
    });
    if (!ask(control, kGetSelText, timeoutMs, 0, reinterpret_cast<LPARAM>(remote)))
        return std::nullopt;
    answered = true;
    QByteArray bytes(static_cast<qsizetype>(room), Qt::Uninitialized);
    SIZE_T got = 0;
    if (!::ReadProcessMemory(process.get(), remote, bytes.data(), room, &got))
        return std::nullopt;
    bytes.truncate(static_cast<qsizetype>(::strnlen(bytes.constData(), got)));
    return decoded(bytes, static_cast<int>(*codePage)).left(mostCharacters);
}

} // namespace ws::scintilla
