#include "Store.h"

#include "winshun.h"

#include "../core/HeldFile.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <emmintrin.h>

namespace semantic {

namespace {

constexpr char kMagic[8] = {'W', 'S', 'S', 'E', 'M', '1', 0, 0};
constexpr std::size_t kHeader = 16; // magic, dims, records
constexpr std::uint8_t kFileRecord = 1;
constexpr std::uint8_t kRemovedRecord = 2;
constexpr std::size_t kMostSegments = 24;
constexpr std::size_t kTopPassages = 400;

std::string keyOf(std::string_view path)
{
    std::string key(path);
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return key;
}

template <typename T> void put(std::string& out, T value)
{
    out.append(reinterpret_cast<const char*>(&value), sizeof value);
}

void putText(std::string& out, const std::string& s, std::size_t most, bool wide)
{
    std::size_t n = std::min(s.size(), most);
    while (n > 0 && n < s.size() && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80)
        --n; // not half a character
    if (wide)
        put(out, static_cast<std::uint16_t>(n));
    else
        put(out, static_cast<std::uint8_t>(n));
    out.append(s.data(), n);
}

// Reads a segment's bytes, checking every step against its end.
struct Reader {
    const std::uint8_t* p;
    const std::uint8_t* end;
    bool ok = true;

    template <typename T> T get()
    {
        T value {};
        if (static_cast<std::size_t>(end - p) < sizeof value) {
            ok = false;
            return value;
        }
        std::memcpy(&value, p, sizeof value);
        p += sizeof value;
        return value;
    }
    std::string_view text(std::size_t n)
    {
        if (static_cast<std::size_t>(end - p) < n) {
            ok = false;
            return {};
        }
        const std::string_view s(reinterpret_cast<const char*>(p), n);
        p += n;
        return s;
    }
    const std::uint8_t* skip(std::size_t n)
    {
        if (static_cast<std::size_t>(end - p) < n) {
            ok = false;
            return nullptr;
        }
        const std::uint8_t* at = p;
        p += n;
        return at;
    }
};

std::wstring segmentName(std::uint32_t number, const wchar_t* extension)
{
    wchar_t name[32];
    swprintf_s(name, L"seg-%08u.%s", number, extension);
    return name;
}

std::int32_t dot(const std::int8_t* a, const std::int8_t* b, std::uint32_t n)
{
    // SSE2 on x64. Sign-extend both int8 vectors before multiplying:
    // pair sums and the entire dot product (at most 8192 terms) fit int32.
    __m128i sums = _mm_setzero_si128();
    std::uint32_t i = 0;
    for (; i + 16 <= n; i += 16) {
        const auto x = _mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i));
        const auto y = _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i));
        const auto sx = _mm_cmpgt_epi8(_mm_setzero_si128(), x);
        const auto sy = _mm_cmpgt_epi8(_mm_setzero_si128(), y);
        const auto lo = _mm_madd_epi16(_mm_unpacklo_epi8(x, sx), _mm_unpacklo_epi8(y, sy));
        const auto hi = _mm_madd_epi16(_mm_unpackhi_epi8(x, sx), _mm_unpackhi_epi8(y, sy));
        sums = _mm_add_epi32(sums, _mm_add_epi32(lo, hi));
    }
    sums = _mm_add_epi32(sums, _mm_srli_si128(sums, 8));
    sums = _mm_add_epi32(sums, _mm_srli_si128(sums, 4));
    std::int32_t sum = _mm_cvtsi128_si32(sums);
    for (; i < n; ++i)
        sum += static_cast<std::int32_t>(a[i]) * static_cast<std::int32_t>(b[i]);
    return sum;
}

// int8 with one scale: value ≈ q * scale.
float quantize(const std::vector<float>& v, std::int8_t* out)
{
    float most = 0;
    for (const float x : v)
        most = std::max(most, std::fabs(x));
    const float scale = most > 0 ? most / 127.0f : 1.0f;
    for (std::size_t i = 0; i < v.size(); ++i)
        out[i] = static_cast<std::int8_t>(std::lround(std::clamp(v[i] / scale, -127.0f, 127.0f)));
    return scale;
}

} // namespace

std::size_t memoryLimitMB()
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info {};
    // A null job: the one this process is in.
    if (!::QueryInformationJobObject(nullptr, JobObjectExtendedLimitInformation, &info, sizeof info, nullptr)
        || !(info.BasicLimitInformation.LimitFlags & JOB_OBJECT_LIMIT_PROCESS_MEMORY))
        return 0;
    return static_cast<std::size_t>(info.ProcessMemoryLimit >> 20);
}

std::string outOfMemoryText(std::size_t limitMB, bool chinese)
{
    const std::string mb = std::to_string(limitMB);
    if (chinese)
        return "内存不够：索引太大，装不进这个插件的内存上限" + (limitMB ? "（" + mb + " MB）" : std::string())
            + "。请把“只看这些文件夹”缩小到要找的几个文件夹";
    return "Out of memory: the index is too big for this plugin's memory limit" + (limitMB ? " (" + mb + " MB)" : std::string())
        + ". Narrow “Only these folders” down to the folders you search";
}

struct Store::Segment {
    std::wstring path;
    std::uint32_t number = 0;
    HANDLE file = INVALID_HANDLE_VALUE;
    HANDLE mapping = nullptr;
    const std::uint8_t* base = nullptr;
    std::size_t size = 0;

    ~Segment()
    {
        if (base)
            ::UnmapViewOfFile(base);
        if (mapping)
            ::CloseHandle(mapping);
        if (file != INVALID_HANDLE_VALUE)
            ::CloseHandle(file);
    }
};

Store::Store(std::wstring folder)
    : m_folder(std::move(folder))
{
}

Store::~Store()
{
    unmapAll();
}

void Store::unmapAll()
{
    for (Segment* s : m_segments)
        delete s;
    m_segments.clear();
    m_files.clear();
    m_byPath.clear();
    m_passageCount = 0;
    m_deadPassages = 0;
}

bool Store::open(const std::string& signature)
{
    const std::unique_lock lock(m_mutex);
    ::CreateDirectoryW(m_folder.c_str(), nullptr);
    if (::GetFileAttributesW(m_folder.c_str()) == INVALID_FILE_ATTRIBUTES)
        return false;
    m_signature = signature;
    const std::wstring model = m_folder + L"\\model.txt";
    if (ws::fileHeld(model, std::chrono::seconds(3)))
        return false; // not another model's vectors: to be opened another time
    std::string was;
    {
        std::ifstream in(model, std::ios::binary);
        was.assign(std::istreambuf_iterator<char>(in), {});
    }
    unmapAll();
    m_pending.clear();
    m_pendingDims = 0;
    if (was != signature) {
        // Vectors of another model (or of another way of asking it) do not
        // compare with this one's.
        WIN32_FIND_DATAW found;
        const HANDLE find = ::FindFirstFileW((m_folder + L"\\seg-*").c_str(), &found);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                ::DeleteFileW((m_folder + L"\\" + found.cFileName).c_str());
            } while (::FindNextFileW(find, &found));
            ::FindClose(find);
        }
        std::ofstream out(model, std::ios::binary | std::ios::trunc);
        out << signature;
        m_dims = 0;
        return static_cast<bool>(out);
    }
    return load();
}

void Store::wipe()
{
    const std::string signature = m_signature;
    {
        const std::unique_lock lock(m_mutex);
        ::DeleteFileW((m_folder + L"\\model.txt").c_str());
    }
    open(signature);
}

bool Store::load()
{
    unmapAll();
    m_dims = 0;
    std::vector<std::pair<std::uint32_t, std::wstring>> found;
    WIN32_FIND_DATAW data;
    const HANDLE find = ::FindFirstFileW((m_folder + L"\\seg-*").c_str(), &data);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = data.cFileName;
            if (name.ends_with(L".tmp")) { // a write that did not finish
                ::DeleteFileW((m_folder + L"\\" + name).c_str());
                continue;
            }
            if (name.size() == 16 && name.ends_with(L".bin"))
                found.emplace_back(static_cast<std::uint32_t>(std::wcstoul(name.c_str() + 4, nullptr, 10)), m_folder + L"\\" + name);
        } while (::FindNextFileW(find, &data));
        ::FindClose(find);
    }
    std::sort(found.begin(), found.end());
    for (const auto& [number, path] : found) {
        if (!mapSegment(path))
            winshun::debug("semantic: a damaged segment was skipped: " + winshun::utf8(path));
    }
    return true;
}

// Memory can run out in here (the plugin has a limit, and a big index is read
// into structures on the heap): then what was read so far points into a
// segment that is unmapped on the way out, so all of it goes, and the
// exception on to the caller. The index on disk is untouched.
bool Store::mapSegment(const std::wstring& path)
try {
    auto segment = std::make_unique<Segment>();
    segment->path = path;
    segment->number = static_cast<std::uint32_t>(std::wcstoul(path.c_str() + path.size() - 12, nullptr, 10));
    segment->file = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (segment->file == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size {};
    if (!::GetFileSizeEx(segment->file, &size) || size.QuadPart < static_cast<LONGLONG>(kHeader))
        return false;
    segment->size = static_cast<std::size_t>(size.QuadPart);
    segment->mapping = ::CreateFileMappingW(segment->file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!segment->mapping)
        return false;
    segment->base = static_cast<const std::uint8_t*>(::MapViewOfFile(segment->mapping, FILE_MAP_READ, 0, 0, 0));
    if (!segment->base)
        return false;

    Reader r {segment->base, segment->base + segment->size};
    if (std::memcmp(r.skip(sizeof kMagic), kMagic, sizeof kMagic) != 0)
        return false;
    const auto dims = r.get<std::uint32_t>();
    const auto records = r.get<std::uint32_t>();
    // 0: no vectors in it (removals, files without text, before the first vector).
    if (!r.ok || dims > 8192 || (dims != 0 && m_dims != 0 && dims != m_dims))
        return false;
    if (dims != 0)
        m_dims = dims;
    const auto index = static_cast<std::uint32_t>(m_segments.size());
    for (std::uint32_t i = 0; i < records && r.ok; ++i) {
        const std::uint8_t* start = r.p;
        const auto type = r.get<std::uint8_t>();
        const std::string_view path8 = r.text(r.get<std::uint16_t>());
        const auto stamp = r.get<std::uint32_t>();
        if (!r.ok)
            break;
        const std::string key = keyOf(path8);
        kill(key);
        if (type == kRemovedRecord)
            continue;
        // A record this reader does not know: the segment is damaged from here
        // on. What came before it is already pointed to, so the segment stays
        // mapped (returning here would unmap it under those records: the next
        // search read freed pages). The file of this record is read again.
        if (type != kFileRecord) {
            r.ok = false;
            break;
        }
        File file;
        file.path = path8;
        file.stamp = stamp;
        file.segment = index;
        file.offset = static_cast<std::size_t>(start - segment->base);
        const auto count = r.get<std::uint16_t>();
        if (count > 0 && dims == 0) { // passages without a vector size: damaged, as above
            r.ok = false;
            break;
        }
        const auto fileIndex = static_cast<std::uint32_t>(m_files.size());
        // Looked through once, to know the whole record is there: a search
        // then reads it without asking again how long each part is.
        for (std::uint16_t k = 0; k < count && r.ok; ++k) {
            r.text(r.get<std::uint8_t>()); // where
            r.text(r.get<std::uint16_t>()); // snippet
            r.get<float>(); // scale
            r.skip(dims); // the vector
        }
        if (!r.ok)
            break;
        file.passages = count;
        file.size = static_cast<std::size_t>(r.p - start);
        m_passageCount += count;
        m_files.push_back(file);
        m_byPath[key] = fileIndex;
    }
    m_segments.push_back(segment.release());
    return r.ok;
} catch (...) {
    unmapAll();
    throw;
}

void Store::kill(const std::string& key)
{
    const auto it = m_byPath.find(key);
    if (it == m_byPath.end())
        return;
    File& f = m_files[it->second];
    f.live = false;
    m_deadPassages += f.passages;
    m_byPath.erase(it);
}

std::unordered_map<std::string, std::uint32_t> Store::stamps() const
{
    const std::shared_lock lock(m_mutex);
    std::unordered_map<std::string, std::uint32_t> out;
    out.reserve(m_byPath.size());
    for (const auto& [key, index] : m_byPath)
        out.emplace(std::string(m_files[index].path), m_files[index].stamp);
    return out;
}

std::size_t Store::files() const
{
    const std::shared_lock lock(m_mutex);
    return m_byPath.size();
}

std::size_t Store::passages() const
{
    const std::shared_lock lock(m_mutex);
    return m_passageCount - m_deadPassages;
}

std::size_t Store::pending() const
{
    const std::shared_lock lock(m_mutex);
    return m_pending.size();
}

void Store::add(NewFile file)
{
    const std::unique_lock lock(m_mutex);
    std::uint32_t dims = m_dims != 0 ? m_dims : m_pendingDims;
    for (const NewPassage& p : file.passages) {
        if (dims == 0)
            dims = static_cast<std::uint32_t>(p.vector.size());
        if (p.vector.size() != dims)
            return; // the model changed under us; the next pass starts over
    }
    m_pendingDims = dims;
    std::string record;
    put(record, kFileRecord);
    putText(record, file.path, 0xFFFF, true);
    put(record, file.stamp);
    put(record, static_cast<std::uint16_t>(file.passages.size()));
    std::vector<std::int8_t> q(dims);
    for (const NewPassage& p : file.passages) {
        putText(record, p.where, 0xFF, false);
        putText(record, p.snippet, 600, true);
        put(record, quantize(p.vector, q.data()));
        record.append(reinterpret_cast<const char*>(q.data()), q.size());
    }
    m_pending.push_back(std::move(record));
}

void Store::remove(const std::string& path)
{
    const std::unique_lock lock(m_mutex);
    std::string record;
    put(record, kRemovedRecord);
    putText(record, path, 0xFFFF, true);
    put(record, std::uint32_t {0});
    m_pending.push_back(std::move(record));
}

std::uint32_t Store::nextNumber() const
{
    std::uint32_t n = 0;
    for (const Segment* s : m_segments)
        n = std::max(n, s->number);
    return n + 1;
}

bool Store::writeSegment(const std::vector<std::string_view>& records, std::uint32_t& number, std::uint32_t dims)
{
    const std::wstring tmp = m_folder + L"\\" + segmentName(number, L"tmp");
    const std::wstring bin = m_folder + L"\\" + segmentName(number, L"bin");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        std::string header(kMagic, sizeof kMagic);
        put(header, dims);
        put(header, static_cast<std::uint32_t>(records.size()));
        out.write(header.data(), static_cast<std::streamsize>(header.size()));
        for (const std::string_view r : records)
            out.write(r.data(), static_cast<std::streamsize>(r.size()));
        if (!out.flush())
            return false;
    }
    if (!::MoveFileExW(tmp.c_str(), bin.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        ::DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

bool Store::flush()
{
    std::vector<std::string> records;
    std::uint32_t number = 0;
    std::uint32_t dims = 0;
    {
        const std::unique_lock lock(m_mutex);
        if (m_pending.empty())
            return true;
        records.swap(m_pending);
        number = nextNumber();
        dims = m_dims != 0 ? m_dims : m_pendingDims;
    }
    // Written without the lock: searches go on meanwhile.
    const std::vector<std::string_view> views(records.begin(), records.end());
    if (!writeSegment(views, number, dims)) {
        const std::unique_lock lock(m_mutex);
        m_pending.insert(m_pending.begin(), records.begin(), records.end());
        return false;
    }
    const std::unique_lock lock(m_mutex);
    return mapSegment(m_folder + L"\\" + segmentName(number, L"bin"));
}

bool Store::compactIfWorth()
{
    std::uint32_t number = 0;
    std::vector<std::wstring> old;
    {
        // Held while the new segment is written: its records are read straight
        // from the mapped ones, not copied first (the copy was the size of the
        // whole index: hundreds of MB at once for tens of thousands of files).
        // Nothing else takes the write lock but the thread that is here.
        const std::shared_lock lock(m_mutex);
        const std::size_t total = m_passageCount;
        const bool many = m_segments.size() > kMostSegments;
        const bool dead = m_deadPassages > 1000 && m_deadPassages * 3 > total;
        const bool deadFiles = m_files.size() > 2 * m_byPath.size() + 1000;
        if (!many && !dead && !deadFiles)
            return true;
        std::vector<std::string_view> records;
        records.reserve(m_byPath.size());
        for (const File& f : m_files) {
            if (f.live)
                records.emplace_back(reinterpret_cast<const char*>(m_segments[f.segment]->base + f.offset), f.size);
        }
        for (const Segment* s : m_segments)
            old.push_back(s->path);
        number = nextNumber();
        if (!writeSegment(records, number, m_dims != 0 ? m_dims : m_pendingDims))
            return false;
    }
    const std::unique_lock lock(m_mutex);
    unmapAll();
    for (const std::wstring& path : old)
        ::DeleteFileW(path.c_str());
    return load();
}

std::vector<Hit> Store::search(const std::vector<float>& query, std::size_t files) const
{
    const std::shared_lock lock(m_mutex);
    if (files == 0 || m_dims == 0 || query.size() != m_dims)
        return {};
    std::vector<std::int8_t> q(m_dims);
    const float qScale = quantize(query, q.data());
    // The best passages so far, the worst of them on top: every passage of every
    // file is scored straight from the mapped record, and only these are kept.
    struct Candidate {
        float score;
        std::uint32_t file;
        const std::uint8_t* at; // the passage in its record
    };
    const auto better = [](const Candidate& a, const Candidate& b) { return a.score > b.score; };
    std::vector<Candidate> best;
    best.reserve(kTopPassages);
    for (std::uint32_t i = 0; i < m_files.size(); ++i) {
        const File& f = m_files[i];
        if (!f.live || f.passages == 0)
            continue;
        const std::uint8_t* const base = m_segments[f.segment]->base + f.offset;
        // The record: type, path (2 + length), stamp (4), passage count (2), the passages.
        Reader r {base + 9 + f.path.size(), base + f.size};
        for (std::uint32_t k = 0; k < f.passages; ++k) {
            const std::uint8_t* const at = r.p;
            r.text(r.get<std::uint8_t>()); // where
            r.text(r.get<std::uint16_t>()); // snippet
            const float scale = r.get<float>();
            const auto* vector = reinterpret_cast<const std::int8_t*>(r.skip(m_dims));
            if (!r.ok)
                break;
            const float score = static_cast<float>(dot(q.data(), vector, m_dims)) * scale * qScale;
            if (best.size() < kTopPassages) {
                best.push_back({score, i, at});
                std::push_heap(best.begin(), best.end(), better);
            } else if (score > best.front().score) {
                std::pop_heap(best.begin(), best.end(), better);
                best.back() = {score, i, at};
                std::push_heap(best.begin(), best.end(), better);
            }
        }
    }
    std::sort(best.begin(), best.end(), better);
    // A file ranks by its best passage; one with more passages among the
    // best goes a little higher (it is about the subject, not in passing).
    std::vector<Hit> hits;
    std::unordered_map<std::uint32_t, std::size_t> at;
    for (const Candidate& c : best) {
        const auto [it, added] = at.emplace(c.file, hits.size());
        if (added) {
            const File& f = m_files[c.file];
            Reader r {c.at, m_segments[f.segment]->base + f.offset + f.size};
            Hit h;
            h.path = std::string(f.path);
            h.where = std::string(r.text(r.get<std::uint8_t>()));
            h.snippet = std::string(r.text(r.get<std::uint16_t>()));
            h.score = c.score;
            hits.push_back(std::move(h));
        }
        ++hits[it->second].passages;
    }
    for (Hit& h : hits)
        h.score += 0.01f * static_cast<float>(std::min(h.passages - 1, 3));
    std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.score > b.score; });
    if (hits.size() > files)
        hits.resize(files);
    return hits;
}

} // namespace semantic
