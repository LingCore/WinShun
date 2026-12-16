// The parts of tools/test.py that Python would be slow at (README.md beside it).
//
//   testscope table <program> <its .map> <folder>
//       From the linker's map: <folder>\<stamp>.functions, the offsets scope.cpp puts breakpoints on, and
//       <folder>\<stamp>.symbols, "offset kind object symbol" a line. Prints the stamp.
//   testscope hash <questions> <answers> <source folder>
//       What functions and data in object files consist of. A question is "O <object file>" or "S <symbol>" (of the last
//       object). An answer to each S is "-" (not there) or a hash and the symbols of data it uses from other objects.
//   testscope run <seconds> <desktop or -> <output file> -- <command line>
//       Runs it with nothing shown on the user's screen, ends it and what it started after that time (exit code 3000).
#include <windows.h>
#include <sddl.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

class File {
public:
    explicit File(const std::wstring& path)
    {
        const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return;
        LARGE_INTEGER size {};
        GetFileSizeEx(file, &size);
        if (const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr)) {
            m_data = static_cast<const char*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
            m_size = m_data ? static_cast<std::size_t>(size.QuadPart) : 0;
            CloseHandle(mapping);
        }
        CloseHandle(file);
    }
    ~File()
    {
        if (m_data)
            UnmapViewOfFile(m_data);
    }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    std::string_view bytes() const { return {m_data, m_size}; }

private:
    const char* m_data = nullptr;
    std::size_t m_size = 0;
};

std::wstring wide(std::string_view utf8)
{
    std::wstring result(MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), result.data(), static_cast<int>(result.size()));
    return result;
}

std::string narrow(std::wstring_view text)
{
    std::string result(WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), static_cast<int>(result.size()), nullptr, nullptr);
    return result;
}

// A name in an unnamed namespace has a number made from the file's whole path: another one in every worktree.
std::string steady(std::string_view name)
{
    constexpr std::string_view kUnnamed = "?A0x";
    std::string result(name);
    for (std::size_t at = result.find(kUnnamed); at != std::string::npos; at = result.find(kUnnamed, at + kUnnamed.size()))
        result.erase(at + kUnnamed.size(), std::min<std::size_t>(8, result.size() - at - kUnnamed.size()));
    return result;
}

// ---- hash ------------------------------------------------------------------------------------------------

class Hash {
public:
    void add(std::uint64_t value)
    {
        m_state = (m_state ^ value) * 0x9E3779B97F4A7C15ull;
        m_state ^= m_state >> 29;
    }
    void add(std::string_view bytes)
    {
        add(bytes.size());
        while (bytes.size() >= 8) {
            std::uint64_t word;
            std::memcpy(&word, bytes.data(), 8);
            add(word);
            bytes.remove_prefix(8);
        }
        std::uint64_t word = 0;
        std::memcpy(&word, bytes.data(), bytes.size());
        add(word);
    }
    std::uint64_t value() const { return m_state; }

private:
    std::uint64_t m_state = 0xCBF29CE484222325ull;
};

std::vector<std::string> g_roots; // the source folder as it stands in literals: UTF-8 and UTF-16, both slashes

class Object {
public:
    explicit Object(std::string_view bytes) : m_bytes(bytes)
    {
        if (bytes.size() < sizeof(ANON_OBJECT_HEADER_BIGOBJ))
            return;
        const auto* big = reinterpret_cast<const ANON_OBJECT_HEADER_BIGOBJ*>(bytes.data());
        std::uint32_t sections = 0;
        std::uint32_t symbolsAt = 0;
        if (big->Sig1 == IMAGE_FILE_MACHINE_UNKNOWN && big->Sig2 == 0xFFFF && big->Version >= 2) { // /bigobj
            m_wide = true;
            sections = big->NumberOfSections;
            symbolsAt = big->PointerToSymbolTable;
            m_symbols = big->NumberOfSymbols;
            m_headers = reinterpret_cast<const IMAGE_SECTION_HEADER*>(big + 1);
        } else {
            const auto* header = reinterpret_cast<const IMAGE_FILE_HEADER*>(bytes.data());
            if (header->Machine != IMAGE_FILE_MACHINE_AMD64)
                return;
            sections = header->NumberOfSections;
            symbolsAt = header->PointerToSymbolTable;
            m_symbols = header->NumberOfSymbols;
            m_headers = reinterpret_cast<const IMAGE_SECTION_HEADER*>(header + 1);
        }
        m_table = bytes.data() + symbolsAt;
        m_strings = m_table + static_cast<std::size_t>(m_symbols) * (m_wide ? sizeof(IMAGE_SYMBOL_EX) : sizeof(IMAGE_SYMBOL));
        m_parts.resize(sections + 1);
        for (std::uint32_t i = 0; i < m_symbols; ++i) {
            const Symbol s = symbol(i);
            if (s.section > 0 && s.section <= static_cast<int>(sections)) {
                if (s.storage == IMAGE_SYM_CLASS_STATIC && s.extra && s.value == 0 && s.type == 0) { // the section itself
                    const auto* aux = reinterpret_cast<const IMAGE_AUX_SYMBOL_EX*>(record(i + 1));
                    if (aux->Section.Selection == IMAGE_COMDAT_SELECT_ASSOCIATIVE) {
                        const auto owner = static_cast<std::uint16_t>(aux->Section.Number) | (m_wide ? static_cast<std::uint32_t>(static_cast<std::uint16_t>(aux->Section.HighNumber)) << 16 : 0u);
                        if (owner && owner <= sections)
                            m_parts[owner].goWith.push_back(static_cast<std::uint32_t>(s.section));
                    }
                } else if (!comdat(s.section)) {
                    m_parts[s.section].starts.push_back(s.value);
                }
            }
            i += s.extra;
        }
        for (Part& part : m_parts) {
            std::ranges::sort(part.starts);
            part.starts.erase(std::ranges::unique(part.starts).begin(), part.starts.end());
        }
    }

    bool valid() const { return m_headers != nullptr; }

    // Symbols defined here, by their steady names.
    std::unordered_map<std::string, std::uint32_t> find(const std::unordered_set<std::string>& names) const
    {
        std::unordered_map<std::string, std::uint32_t> found;
        for (std::uint32_t i = 0; i < m_symbols; ++i) {
            const Symbol s = symbol(i);
            if (s.section > 0 && !(s.storage == IMAGE_SYM_CLASS_STATIC && s.extra)) {
                std::string name = steady(nameOf(i));
                if (names.contains(name))
                    found.emplace(std::move(name), i);
            }
            i += s.extra;
        }
        return found;
    }

    // The machine code of a function (with its handlers) or the content of data, and of all the data it leads to in this
    // object. Functions it calls count by name: one that runs is asked for itself.
    std::uint64_t hash(std::uint32_t index, std::vector<std::string>& elsewhere) const
    {
        Hash whole;
        std::vector<std::uint32_t> queue {index};
        std::unordered_set<std::uint64_t> seen;
        std::unordered_set<std::string> outside;
        for (std::size_t at = 0; at < queue.size(); ++at) {
            const Symbol s = symbol(queue[at]);
            std::uint32_t from = 0;
            std::uint32_t to = m_headers[s.section - 1].SizeOfRawData;
            if (!comdat(s.section)) { // up to the next name in a section shared by many
                from = s.value;
                const auto& starts = m_parts[s.section].starts;
                const auto next = std::ranges::upper_bound(starts, s.value);
                if (next != starts.end())
                    to = *next;
            }
            if (!seen.insert(static_cast<std::uint64_t>(s.section) << 32 | from).second)
                continue;
            add(whole, s.section, from, to, queue, outside);
            if (comdat(s.section)) {
                for (const std::uint32_t part : m_parts[s.section].goWith) {
                    if (!std::string_view(reinterpret_cast<const char*>(m_headers[part - 1].Name), 6).starts_with(".debug"))
                        add(whole, static_cast<int>(part), 0, m_headers[part - 1].SizeOfRawData, queue, outside);
                }
            }
        }
        elsewhere.assign(outside.begin(), outside.end());
        std::ranges::sort(elsewhere);
        return whole.value();
    }

private:
    struct Symbol {
        std::uint32_t value;
        int section;
        std::uint16_t type;
        std::uint8_t storage;
        std::uint8_t extra;
    };
    struct Part {
        std::vector<std::uint32_t> goWith; // unwind data and catch blocks of a function
        std::vector<std::uint32_t> starts; // of the names in a section without COMDAT
    };

    const char* record(std::uint32_t index) const
    {
        return m_table + static_cast<std::size_t>(index) * (m_wide ? sizeof(IMAGE_SYMBOL_EX) : sizeof(IMAGE_SYMBOL));
    }
    Symbol symbol(std::uint32_t index) const
    {
        if (m_wide) {
            IMAGE_SYMBOL_EX s;
            std::memcpy(&s, record(index), sizeof s);
            return {s.Value, static_cast<int>(s.SectionNumber), s.Type, s.StorageClass, s.NumberOfAuxSymbols};
        }
        IMAGE_SYMBOL s;
        std::memcpy(&s, record(index), sizeof s);
        return {s.Value, s.SectionNumber, s.Type, s.StorageClass, s.NumberOfAuxSymbols};
    }
    std::string_view nameOf(std::uint32_t index) const
    {
        const char* at = record(index);
        std::uint32_t parts[2];
        std::memcpy(parts, at, 8);
        if (parts[0] == 0)
            return m_strings + parts[1];
        return {at, strnlen(at, 8)};
    }
    bool comdat(int section) const { return m_headers[section - 1].Characteristics & IMAGE_SCN_LNK_COMDAT; }
    bool code(int section) const { return m_headers[section - 1].Characteristics & IMAGE_SCN_CNT_CODE; }

    void add(Hash& hash, int section, std::uint32_t from, std::uint32_t to, std::vector<std::uint32_t>& queue,
        std::unordered_set<std::string>& outside) const
    {
        const IMAGE_SECTION_HEADER& header = m_headers[section - 1];
        hash.add(to - from);
        if (header.Characteristics & IMAGE_SCN_CNT_UNINITIALIZED_DATA || to <= from)
            return;
        const std::string_view raw = m_bytes.substr(header.PointerToRawData + from, to - from);
        if (code(section))
            hash.add(raw);
        else
            addWithoutRoot(hash, raw);

        const char* relocations = m_bytes.data() + header.PointerToRelocations;
        std::uint32_t count = header.NumberOfRelocations;
        std::uint32_t first = 0;
        if (header.Characteristics & IMAGE_SCN_LNK_NRELOC_OVFL) {
            IMAGE_RELOCATION all;
            std::memcpy(&all, relocations, sizeof(IMAGE_RELOCATION) < 10 ? sizeof(IMAGE_RELOCATION) : 10);
            count = all.RelocCount;
            first = 1;
        }
        for (std::uint32_t i = first; i < count; ++i) {
            const char* at = relocations + static_cast<std::size_t>(i) * 10; // IMAGE_SIZEOF_RELOCATION
            std::uint32_t offset;
            std::uint32_t target;
            std::uint16_t type;
            std::memcpy(&offset, at, 4);
            std::memcpy(&target, at + 4, 4);
            std::memcpy(&type, at + 8, 2);
            if (offset < from || offset >= to)
                continue;
            hash.add(static_cast<std::uint64_t>(offset - from) << 16 | type);
            const Symbol s = symbol(target);
            const std::string_view name = nameOf(target);
            if (s.section == section && !(s.storage == IMAGE_SYM_CLASS_EXTERNAL && s.value == 0)) {
                hash.add(s.value); // a label of its own: a switch's table, a handler
            } else if (s.section > 0 && !code(s.section)) {
                if (!name.starts_with("??_C@") && !name.starts_with("$")) // a literal: named after its content, or numbered
                    hash.add(steady(name));
                queue.push_back(target);
            } else {
                hash.add(steady(name));
                if (s.section == 0 && s.type != 0x20 && !name.starts_with("__imp_"))
                    outside.insert(steady(name));
            }
        }
    }

    static void addWithoutRoot(Hash& hash, std::string_view raw)
    {
        for (const std::string& root : g_roots) {
            if (const std::size_t at = raw.find(root); at != std::string_view::npos) {
                hash.add(raw.substr(0, at));
                addWithoutRoot(hash, raw.substr(at + root.size()));
                return;
            }
        }
        hash.add(raw);
    }

    std::string_view m_bytes;
    bool m_wide = false;
    std::uint32_t m_symbols = 0;
    const IMAGE_SECTION_HEADER* m_headers = nullptr;
    const char* m_table = nullptr;
    const char* m_strings = nullptr;
    std::vector<Part> m_parts;
};

int hash(const std::wstring& questions, const std::wstring& answers, const std::wstring& root)
{
    std::wstring slashed = root;
    std::ranges::replace(slashed, L'\\', L'/');
    for (const std::wstring& text : {root, slashed}) {
        g_roots.push_back(narrow(text));
        g_roots.emplace_back(reinterpret_cast<const char*>(text.data()), text.size() * sizeof(wchar_t));
    }

    struct Question {
        std::string object;
        std::vector<std::string> symbols;
        std::string answer;
    };
    std::vector<Question> all;
    std::ifstream in(questions, std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        if (line.starts_with("O "))
            all.push_back({line.substr(2), {}, {}});
        else if (line.starts_with("S ") && !all.empty())
            all.back().symbols.push_back(line.substr(2));
    }
    std::atomic<std::size_t> next = 0;
    const auto work = [&] {
        for (std::size_t i = next++; i < all.size(); i = next++) {
            Question& q = all[i];
            const File file(wide(q.object));
            const Object object(file.bytes());
            const auto found = object.valid() ? object.find({q.symbols.begin(), q.symbols.end()}) : std::unordered_map<std::string, std::uint32_t> {};
            for (const std::string& name : q.symbols) {
                const auto at = found.find(name);
                if (at == found.end()) {
                    q.answer += "-\n";
                    continue;
                }
                std::vector<std::string> elsewhere;
                char digits[17];
                std::snprintf(digits, sizeof digits, "%016llx", static_cast<unsigned long long>(object.hash(at->second, elsewhere)));
                q.answer += digits;
                for (const std::string& other : elsewhere)
                    q.answer += ' ' + other;
                q.answer += '\n';
            }
        }
    };
    {
        std::vector<std::jthread> threads;
        for (unsigned i = 0; i < std::max(1u, std::thread::hardware_concurrency()); ++i)
            threads.emplace_back(work);
    }
    std::ofstream out(answers, std::ios::binary);
    for (const Question& q : all)
        out << q.answer;
    return out ? 0 : 1;
}

// ---- table -----------------------------------------------------------------------------------------------

int table(const std::wstring& program, const std::wstring& map, const std::wstring& folder)
{
    const File image(program);
    const std::string_view bytes = image.bytes();
    if (bytes.size() < sizeof(IMAGE_DOS_HEADER))
        return 1;
    const auto* headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(bytes.data() + reinterpret_cast<const IMAGE_DOS_HEADER*>(bytes.data())->e_lfanew);
    char stamp[64]; // as scope.cpp makes it
    std::snprintf(stamp, sizeof stamp, "%08lX-%08lX-%08lX", headers->FileHeader.TimeDateStamp, headers->OptionalHeader.SizeOfImage,
        headers->OptionalHeader.AddressOfEntryPoint);
    const std::uint64_t base = headers->OptionalHeader.ImageBase;

    const File text(map);
    std::string_view rest = text.bytes();
    std::vector<std::uint32_t> functions;
    std::string symbols;
    while (!rest.empty()) {
        const std::size_t end = std::min(rest.find('\n'), rest.size());
        std::string_view line = rest.substr(0, end);
        rest.remove_prefix(std::min(end + 1, rest.size()));
        // " 0001:00000010       ?name@@...       0000000140001010 f i Query.cpp.obj"; "i" for an inline one.
        if (line.size() < 22 || line[0] != ' ' || line[5] != ':')
            continue;
        if (line.back() == '\r')
            line.remove_suffix(1);
        const auto word = [&line] {
            line.remove_prefix(std::min(line.find_first_not_of(' '), line.size()));
            const std::size_t length = std::min(line.find(' '), line.size());
            const std::string_view result = line.substr(0, length);
            line.remove_prefix(length);
            return result;
        };
        word(); // section:offset
        const std::string_view name = word();
        const std::string_view address = word();
        std::uint64_t value = 0;
        if (address.size() != 16 || std::from_chars(address.data(), address.data() + 16, value, 16).ec != std::errc() || value < base)
            continue;
        bool function = false;
        std::string_view object = word();
        while (object == "f" || object == "i") {
            function = function || object == "f";
            object = word();
        }
        const auto offset = static_cast<std::uint32_t>(value - base);
        if (function)
            functions.push_back(offset);
        char start[16];
        std::snprintf(start, sizeof start, "%08X %c ", offset, function ? 'f' : 'd');
        symbols.append(start).append(object).append(1, ' ').append(steady(name)).append(1, '\n');
    }
    std::ranges::sort(functions);
    functions.erase(std::ranges::unique(functions).begin(), functions.end());
    const std::wstring to = folder + L'\\' + wide(stamp);
    std::ofstream(to + L".symbols", std::ios::binary) << symbols;
    std::ofstream out(to + L".functions", std::ios::binary);
    const auto count = static_cast<std::uint32_t>(functions.size());
    out.write(reinterpret_cast<const char*>(&count), 4);
    out.write(reinterpret_cast<const char*>(functions.data()), static_cast<std::streamsize>(functions.size() * 4));
    std::puts(stamp);
    return out && count ? 0 : 1;
}

// ---- run -------------------------------------------------------------------------------------------------

int run(DWORD seconds, const std::wstring& desktop, const std::wstring& output, std::wstring command)
{
    constexpr int kTimeout = 3000;
    constexpr int kNotStarted = 3001;
    // Missing libraries and crashes end the program instead of asking the user; inherited by what it starts.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    HDESK own = nullptr;
    std::wstring place = L"winsta0\\" + desktop;
    if (desktop != L"-") {
        // For sandboxed programs too (restricted ones, low integrity, app containers): without, their user32 does not load.
        SECURITY_ATTRIBUTES open {sizeof open, nullptr, FALSE};
        ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;WD)(A;;GA;;;RC)(A;;GA;;;AC)S:(ML;;NW;;;LW)", SDDL_REVISION_1,
            &open.lpSecurityDescriptor, nullptr);
        own = CreateDesktopW(desktop.c_str(), nullptr, nullptr, 0, GENERIC_ALL, &open);
        if (!own)
            return kNotStarted;
    }
    SECURITY_ATTRIBUTES inherited {sizeof inherited, nullptr, TRUE};
    const HANDLE file = CreateFileW(output.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &inherited, CREATE_ALWAYS, 0, nullptr);
    const HANDLE nothing = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherited, OPEN_EXISTING, 0, nullptr);
    const HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits);

    STARTUPINFOW startup {sizeof startup};
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = nothing;
    startup.hStdOutput = file;
    startup.hStdError = file;
    if (own)
        startup.lpDesktop = place.data();
    PROCESS_INFORMATION process {};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
        std::fprintf(stderr, "not started (%lu)\n", GetLastError());
        return kNotStarted;
    }
    AssignProcessToJobObject(job, process.hProcess);
    ResumeThread(process.hThread);
    DWORD code = kTimeout;
    if (WaitForSingleObject(process.hProcess, seconds * 1000) == WAIT_OBJECT_0)
        GetExitCodeProcess(process.hProcess, &code);
    TerminateJobObject(job, kTimeout); // what it left running
    if (own)
        CloseDesktop(own);
    return static_cast<int>(code);
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    const std::wstring_view what = argc > 1 ? argv[1] : L"";
    if (what == L"table" && argc == 5)
        return table(argv[2], argv[3], argv[4]);
    if (what == L"hash" && argc == 5)
        return hash(argv[2], argv[3], argv[4]);
    if (what == L"run" && argc > 6) {
        const wchar_t* line = std::wcsstr(GetCommandLineW(), L" -- ");
        if (line)
            return run(std::wcstoul(argv[2], nullptr, 10), argv[3], argv[4], line + 4);
    }
    std::fputs("usage: see the top of tools/testscope/testscope.cpp\n", stderr);
    return 2;
}
