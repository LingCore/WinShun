// A one-shot Native Messaging host without a dependency on the browser's Qt/PATH.
#include "BrowserIds.h"
#include <windows.h>
#include <dpapi.h>
#include <string>
#include <string_view>

namespace {
bool allowed(const wchar_t* arg)
{
    using namespace downloads::native;
    for (const char* id : {chromeId, edgeId, development ? developmentId : ""}) {
        if (!*id)
            continue;
        std::wstring origin = L"chrome-extension://";
        for (; *id; ++id)
            origin += static_cast<wchar_t>(*id);
        if (origin + L"/" == arg)
            return true;
    }
    return false;
}

bool readAll(void* dest, DWORD count)
{
    auto* out = static_cast<BYTE*>(dest);
    while (count) {
        DWORD got = 0;
        if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), out, count, &got, nullptr) || !got)
            return false;
        out += got;
        count -= got;
    }
    return true;
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc < 2 || !allowed(argv[1]))
        return 1;
    constexpr std::string_view request = R"({"op":"connect"})";
    DWORD length = 0;
    char buffer[request.size()];
    if (!readAll(&length, sizeof length) || length != sizeof buffer ||
        !readAll(buffer, length) || std::string_view(buffer, length) != request)
        return 2;
    HANDLE handle = OpenFileMappingW(FILE_MAP_READ, FALSE, downloads::native::mappingName);
    if (!handle)
        return 3;
    BYTE bytes[32] {};
    const auto view = MapViewOfFile(handle, FILE_MAP_READ, 0, 0, sizeof bytes);
    CloseHandle(handle);
    if (!view)
        return 3;
    CopyMemory(bytes, view, sizeof bytes);
    UnmapViewOfFile(view);
    if (!CryptUnprotectMemory(bytes, sizeof bytes, CRYPTPROTECTMEMORY_SAME_LOGON))
        return 3;

    constexpr char hex[] = "0123456789abcdef";
    std::string payload = R"({"key":")";
    for (const auto byte : bytes) {
        payload.push_back(hex[byte >> 4]);
        payload.push_back(hex[byte & 15]);
    }
    SecureZeroMemory(bytes, sizeof bytes);
    payload += R"("})";
    length = static_cast<DWORD>(payload.size());
    DWORD written = 0;
    const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    const bool ok = WriteFile(output, &length, sizeof length, &written, nullptr) && written == sizeof length &&
        WriteFile(output, payload.data(), length, &written, nullptr) && written == length;
    SecureZeroMemory(payload.data(), payload.size());
    return ok ? 0 : 4;
}
