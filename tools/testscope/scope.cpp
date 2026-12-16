// What a run of this program used, for tools/test.py (README.md beside it): linked into every Qt test and into the
// WinShun.exe that the tests start, never into what users get. It does nothing unless WINSHUN_SCOPE names a folder.
//
// Functions: each one listed for this program (<stamp>.functions, written by tools/test.py from the linker's map) gets a
// breakpoint instruction on its first byte. Run for the first time, it raises an exception here, which puts the byte back
// and marks the function in <stamp>.hits. The marks are in a mapped file: they outlive a crash or a TerminateProcess.
//
// Files, programs and QML: the imports through which Qt and our own code reach them point at the functions below, which
// write a line each into used.txt and go on to the real ones.
#include <windows.h>

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iterator>

#pragma warning(disable : 4074) // a static made ahead of all others: wanted, they are code of the program too
#pragma init_seg(compiler)
#pragma code_seg(".scope") // in .text these functions would stop at their own breakpoints

namespace {

struct Text { // QString, as Qt 6 lays it out
    void* d;
    const wchar_t* characters;
    long long size;
};

std::uint8_t* g_base = nullptr; // the program
std::uint32_t g_count = 0;
const std::uint32_t* g_functions = nullptr; // offsets from g_base, ascending
std::uint8_t* g_hits = nullptr;
std::uint8_t* g_bytes = nullptr; // what the breakpoints stand on
HANDLE g_used = INVALID_HANDLE_VALUE;
wchar_t g_root[MAX_PATH] {}; // only files below it are of interest
int g_rootLength = 0;
volatile long long g_said[1 << 14] {}; // hashes of the lines written

decltype(&CreateFileW) g_createFile = nullptr;
decltype(&GetFileAttributesW) g_attributes = nullptr;
decltype(&GetFileAttributesExW) g_attributesEx = nullptr;
decltype(&FindFirstFileW) g_find = nullptr;
decltype(&FindFirstFileExW) g_findEx = nullptr;
decltype(&CreateProcessW) g_createProcess = nullptr;
void*(*g_fileOf)(void*, const Text&) = nullptr;
void (*g_setFileName)(void*, const Text&) = nullptr;
bool (*g_loadTranslation)(void*, const Text&, const Text&, const Text&, const Text&) = nullptr;
int (*g_qmlRegister)(int, void*) = nullptr;
const void* (*g_qmlUnit)(const void*) = nullptr;

__declspec(safebuffers) LONG CALLBACK onBreakpoint(EXCEPTION_POINTERS* e)
{
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_BREAKPOINT)
        return EXCEPTION_CONTINUE_SEARCH;
    const auto offset = static_cast<std::uint64_t>(static_cast<std::uint8_t*>(e->ExceptionRecord->ExceptionAddress) - g_base);
    std::uint32_t low = 0;
    std::uint32_t high = g_count;
    while (low < high) {
        const std::uint32_t middle = (low + high) / 2;
        if (g_functions[middle] < offset)
            low = middle + 1;
        else
            high = middle;
    }
    if (low == g_count || g_functions[low] != offset)
        return EXCEPTION_CONTINUE_SEARCH; // a breakpoint of somebody else's
    g_hits[low] = 1;
    g_base[offset] = g_bytes[low]; // two threads arriving together write the same byte
    return EXCEPTION_CONTINUE_EXECUTION; // the same instruction again
}

void say(char kind, const wchar_t* text, int length)
{
    if (length <= 0 || length > 8000)
        return;
    std::uint64_t hash = 14695981039346656037ull ^ static_cast<unsigned char>(kind);
    for (int i = 0; i < length; ++i)
        hash = (hash ^ text[i]) * 1099511628211ull;
    const auto mark = static_cast<long long>(hash | 1);
    for (std::uint64_t at = hash >> 40, tries = 0; tries < 64; ++at, ++tries) {
        const long long before = InterlockedCompareExchange64(&g_said[at % std::size(g_said)], mark, 0);
        if (before == mark)
            return; // said already
        if (before == 0)
            break;
    }
    char line[24100];
    line[0] = kind;
    line[1] = ' ';
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, length, line + 2, static_cast<int>(sizeof line) - 3, nullptr, nullptr);
    if (bytes <= 0)
        return;
    line[2 + bytes] = '\n';
    DWORD written = 0;
    WriteFile(g_used, line, static_cast<DWORD>(bytes + 3), &written, nullptr); // appended whole: other processes write here too
}

void sayFile(const wchar_t* path)
{
    const DWORD error = GetLastError();
    if (path && path[0]) {
        if (wcsncmp(path, L"\\\\?\\", 4) == 0)
            path += 4;
        wchar_t whole[2 * MAX_PATH];
        const DWORD length = GetFullPathNameW(path, static_cast<DWORD>(std::size(whole)), whole, nullptr);
        if (length > static_cast<DWORD>(g_rootLength) && length < std::size(whole)
            && CompareStringOrdinal(whole, g_rootLength, g_root, g_rootLength, TRUE) == CSTR_EQUAL)
            say('F', whole, static_cast<int>(length));
    }
    SetLastError(error);
}

void sayResource(const Text& name)
{
    if (name.size > 2 && name.characters[0] == L':' && name.characters[1] == L'/')
        say('R', name.characters, static_cast<int>(name.size));
}

HANDLE WINAPI createFile(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security, DWORD how, DWORD flags, HANDLE like)
{
    if (how == OPEN_EXISTING && !(access & (GENERIC_WRITE | DELETE)))
        sayFile(path);
    return g_createFile(path, access, share, security, how, flags, like);
}

DWORD WINAPI attributes(LPCWSTR path)
{
    sayFile(path);
    return g_attributes(path);
}

BOOL WINAPI attributesEx(LPCWSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID data)
{
    sayFile(path);
    return g_attributesEx(path, level, data);
}

HANDLE WINAPI find(LPCWSTR path, LPWIN32_FIND_DATAW data)
{
    sayFile(path);
    return g_find(path, data);
}

HANDLE WINAPI findEx(LPCWSTR path, FINDEX_INFO_LEVELS level, LPVOID data, FINDEX_SEARCH_OPS operation, LPVOID filter, DWORD flags)
{
    sayFile(path);
    return g_findEx(path, level, data, operation, filter, flags);
}

BOOL WINAPI createProcess(LPCWSTR program, LPWSTR command, LPSECURITY_ATTRIBUTES process, LPSECURITY_ATTRIBUTES thread, BOOL inherit,
    DWORD flags, LPVOID environment, LPCWSTR folder, LPSTARTUPINFOW startup, LPPROCESS_INFORMATION information)
{
    if (program)
        say('P', program, lstrlenW(program));
    if (command)
        say('P', command, lstrlenW(command));
    return g_createProcess(program, command, process, thread, inherit, flags, environment, folder, startup, information);
}

void* fileOf(void* file, const Text& name)
{
    sayResource(name);
    return g_fileOf(file, name);
}

void setFileName(void* file, const Text& name)
{
    sayResource(name);
    g_setFileName(file, name);
}

bool loadTranslation(void* translator, const Text& name, const Text& folder, const Text& delimiters, const Text& suffix)
{
    sayResource(name);
    return g_loadTranslation(translator, name, folder, delimiters, suffix);
}

// A QML file compiled into the program, asked for by its address: what comes back is the compiled one, named in the map.
const void* qmlUnit(const void* url)
{
    const void* unit = g_qmlUnit(url);
    if (unit) {
        wchar_t offset[32];
        wsprintfW(offset, L"%08X", static_cast<unsigned>(static_cast<const std::uint8_t*>(unit) - g_base));
        say('U', offset, 8);
    }
    return unit;
}

int qmlRegister(int kind, void* registration)
{
    struct UnitLookup { // QQmlPrivate::RegisterQmlUnitCacheHook
        int version;
        const void* (*lookup)(const void*);
    };
    constexpr int kUnitLookup = 6; // QQmlPrivate::QmlUnitCacheHookRegistration
    if (kind == kUnitLookup && !g_qmlUnit) { // this program has one module of its own
        UnitLookup ours = *static_cast<UnitLookup*>(registration);
        g_qmlUnit = ours.lookup;
        ours.lookup = qmlUnit;
        return g_qmlRegister(kind, &ours);
    }
    return g_qmlRegister(kind, registration);
}

// `module`'s import of that name leads to `ours` from now on; `real` is where it led.
template <typename Function>
void redirect(HMODULE module, const char* name, Function* ours, Function*& real)
{
    if (!module)
        return;
    auto* base = reinterpret_cast<std::uint8_t*>(module);
    const auto* headers = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const auto& directory = headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!directory.Size)
        return;
    for (auto* from = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress); from->Name; ++from) {
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + from->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + from->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                continue;
            if (std::strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name, name) != 0)
                continue;
            DWORD before = 0;
            if (!VirtualProtect(slots, sizeof *slots, PAGE_READWRITE, &before))
                return;
            if (!real)
                real = reinterpret_cast<Function*>(slots->u1.Function);
            slots->u1.Function = reinterpret_cast<ULONGLONG>(ours);
            VirtualProtect(slots, sizeof *slots, before, &before);
        }
    }
}

void* mapped(const wchar_t* path, DWORD access, DWORD how, DWORD protection, DWORD view, DWORD size)
{
    const HANDLE file = CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, how, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return nullptr;
    const HANDLE mapping = CreateFileMappingW(file, nullptr, protection, 0, size, nullptr);
    CloseHandle(file);
    if (!mapping)
        return nullptr;
    void* memory = MapViewOfFile(mapping, view, 0, 0, 0);
    CloseHandle(mapping);
    return memory;
}

struct Scope {
    Scope()
    {
        wchar_t folder[MAX_PATH]; // this run's
        wchar_t tables[MAX_PATH];
        if (!GetEnvironmentVariableW(L"WINSHUN_SCOPE", folder, MAX_PATH) || !GetEnvironmentVariableW(L"WINSHUN_SCOPE_TABLES", tables, MAX_PATH))
            return;
        g_rootLength = static_cast<int>(GetEnvironmentVariableW(L"WINSHUN_SCOPE_ROOT", g_root, MAX_PATH));
        g_base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
        const auto* headers = reinterpret_cast<IMAGE_NT_HEADERS*>(g_base + reinterpret_cast<IMAGE_DOS_HEADER*>(g_base)->e_lfanew);
        wchar_t stamp[64]; // not its name: some tests run copies of themselves under another one
        wsprintfW(stamp, L"%08X-%08X-%08X", headers->FileHeader.TimeDateStamp, headers->OptionalHeader.SizeOfImage,
            headers->OptionalHeader.AddressOfEntryPoint);

        wchar_t path[2 * MAX_PATH];
        wsprintfW(path, L"%s\\used.txt", folder);
        g_used = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, 0, nullptr);
        if (g_used == INVALID_HANDLE_VALUE)
            return;
        for (const wchar_t* name : {static_cast<const wchar_t*>(nullptr), L"Qt6Core.dll", L"Qt6Gui.dll", L"Qt6Qml.dll", L"Qt6Quick.dll",
                 L"Qt6Svg.dll", L"ucrtbase.dll"}) {
            const HMODULE module = GetModuleHandleW(name);
            redirect(module, "CreateFileW", createFile, g_createFile);
            redirect(module, "GetFileAttributesW", attributes, g_attributes);
            redirect(module, "GetFileAttributesExW", attributesEx, g_attributesEx);
            redirect(module, "FindFirstFileW", find, g_find);
            redirect(module, "FindFirstFileExW", findEx, g_findEx);
            redirect(module, "CreateProcessW", createProcess, g_createProcess);
            redirect(module, "??0QFile@@QEAA@AEBVQString@@@Z", fileOf, g_fileOf);
            redirect(module, "?setFileName@QFile@@QEAAXAEBVQString@@@Z", setFileName, g_setFileName);
            redirect(module, "?load@QTranslator@@QEAA_NAEBVQString@@000@Z", loadTranslation, g_loadTranslation);
        }
        redirect(GetModuleHandleW(nullptr), "?qmlregister@QQmlPrivate@@YAHW4RegistrationType@1@PEAX@Z", qmlRegister, g_qmlRegister);

        wsprintfW(path, L"%s\\%s.functions", tables, stamp);
        const auto* table = static_cast<const std::uint32_t*>(
            mapped(path, GENERIC_READ, OPEN_EXISTING, PAGE_READONLY, FILE_MAP_READ, 0));
        if (!table || !table[0])
            return;
        wsprintfW(path, L"%s\\%s.hits", folder, stamp);
        g_hits = static_cast<std::uint8_t*>(
            mapped(path, GENERIC_READ | GENERIC_WRITE, OPEN_ALWAYS, PAGE_READWRITE, FILE_MAP_WRITE, table[0]));
        g_bytes = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, table[0], MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!g_hits || !g_bytes)
            return;
        const auto* section = IMAGE_FIRST_SECTION(headers);
        for (int i = 0; i < headers->FileHeader.NumberOfSections; ++i, ++section) {
            if (std::memcmp(section->Name, ".text\0\0", 8) != 0)
                continue;
            DWORD before = 0;
            if (!VirtualProtect(g_base + section->VirtualAddress, section->Misc.VirtualSize, PAGE_EXECUTE_READWRITE, &before))
                return;
            g_functions = table + 1;
            g_count = table[0];
            AddVectoredExceptionHandler(1, onBreakpoint);
            const std::uint32_t end = section->VirtualAddress + section->Misc.VirtualSize;
            for (std::uint32_t f = 0; f < g_count; ++f) {
                if (g_functions[f] >= section->VirtualAddress && g_functions[f] < end)
                    g_bytes[f] = g_base[g_functions[f]];
            }
            for (std::uint32_t f = 0; f < g_count; ++f) { // all kept first: these loops may call into .text
                if (g_functions[f] >= section->VirtualAddress && g_functions[f] < end)
                    g_base[g_functions[f]] = 0xCC;
            }
            return;
        }
    }
} g_scope;

} // namespace
