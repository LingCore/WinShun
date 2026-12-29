// One user-protected manifest per transfer. No file contents are copied
// here. Only the tick thread writes, plus a final flush after it stops.
#include "Engine.h"
#include "Util.h"
#include "winshun.h"

#include <algorithm>
#include <filesystem>
#include <utility>

namespace shunsync {
using winshun::Json;

namespace {
namespace fs = std::filesystem;
constexpr std::size_t kManifestLimit = 64u * 1024 * 1024;

std::optional<Json> readManifest(const fs::path& path)
{
    localsend::Handle file(::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    LARGE_INTEGER size {};
    if (!file.valid() || !::GetFileSizeEx(file.get(), &size) || size.QuadPart <= 0 || size.QuadPart > kManifestLimit)
        return {};
    Bytes bytes(static_cast<std::size_t>(size.QuadPart), '\0');
    DWORD n = 0;
    if (!::ReadFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &n, nullptr) || n != bytes.size())
        return {};
    const auto plain = unprotectForUser(bytes);
    return plain ? Json::parse(*plain) : std::nullopt;
}

bool writeManifest(const fs::path& path, const Json& value)
{
    const auto bytes = protectForUser(value.dump());
    if (!bytes || bytes->size() > kManifestLimit)
        return false;
    const auto temp = path.wstring() + L".new";
    localsend::Handle file(::CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    DWORD n = 0;
    if (!file.valid() || !::WriteFile(file.get(), bytes->data(), static_cast<DWORD>(bytes->size()), &n, nullptr)
        || n != bytes->size() || !::FlushFileBuffers(file.get()))
        return false;
    file.reset();
    return ::MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}
} // namespace

void Engine::resetTransfersLocked()
{
    for (auto& [id, in] : m_incoming)
        in.cancel->store(true);
    m_lastReady.clear();
    m_clipboardFiles.clear();
    m_incoming.clear();
    m_outgoing.clear();
    m_transfersDirty = true;
}

std::size_t Engine::dismissFiles(const std::vector<std::string>& ids)
{
    std::size_t removed = 0;
    {
        const std::lock_guard lock(m_mutex);
        for (const auto& id : ids) {
            const auto it = m_incoming.find(id);
            if (it != m_incoming.end() && (it->second.view.pending() || it->second.view.unavailable()) && !it->second.saving) {
                m_incoming.erase(it);
                ++removed;
            }
        }
        if (removed)
            m_transfersDirty = true;
    }
    if (removed) {
        m_wake.notify_one();
        changed();
    }
    return removed;
}

// Called after loading our identity and before starting network threads.
// An interrupted download becomes a manual offer, never an automatic paste.
void Engine::loadTransfers()
{
    const fs::path root = fs::path(m_options.dataDir) / L"Transfers";
    if (::GetFileAttributesW(root.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)
        return;
    std::error_code ec;
    const auto now = nowMs();
    for (fs::directory_iterator it(root, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const auto key = localsend::narrow(it->path().filename().wstring());
        if (key.size() != 38 || (!key.starts_with("i-") && !key.starts_with("o-")) || !uuidBytes(key.substr(2)))
            continue;
        const auto id = key.substr(2);
        const auto record = readManifest(it->path());
        if (!record || (*record)["key"].toString() != key)
            continue;
        const auto& r = *record;
        const bool ready = r["ready"].toBool();
        m_storedTransfers[key] = ready;
        m_transfersDirty = true; // drop expired or superseded records on the first tick
        if (r["group"].toString() != m_groupId || r["device"].toString() != m_deviceId)
            continue;
        const auto created = r["time"].toInt();
        if (created <= 0 || created > now + 60000 || now - created >= (ready ? kReceivedLifetime : kOfferLifetime))
            continue;
        if (key.front() == 'o') {
            Outgoing out;
            out.createdMs = created;
            out.target = r["target"].toString();
            const auto& paths = r["paths"].toArray();
            if (paths.empty() || paths.size() > kMaxEntries || m_outgoing.size() >= kOfferLimit)
                continue;
            for (const auto& e : paths)
                out.files.push_back({localsend::wide(e["path"].toString()),
                    static_cast<std::uint64_t>(e["size"].toInt()), e["modifiedMs"].toInt()});
            m_outgoing[id] = std::move(out);
        } else {
            Incoming in;
            in.originId = r["origin"].toString();
            if (!uuidBytes(in.originId) || !m_peers.count(in.originId) || m_incoming.size() >= kOfferLimit || !readEntries(r, in))
                continue;
            in.view.transferId = id;
            in.view.originName = r["name"].toString();
            in.view.timestampMs = r["sent"].toInt();
            in.view.expiresMs = created + kOfferLifetime;
            in.cancel = std::make_shared<std::atomic_bool>(false);
            if (ready) {
                const auto folder = fs::path(m_options.dataDir) / L"SharedFiles" / localsend::wide(id);
                std::error_code missing;
                if (!fs::is_directory(folder, missing) || (::GetFileAttributesW(folder.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT))
                    continue;
                in.view.stage = FilesView::Stage::Ready;
                in.view.receivedBytes = in.view.totalBytes;
                if (m_lastReady.empty() || in.view.timestampMs > m_incoming.at(m_lastReady).view.timestampMs)
                    m_lastReady = id;
            }
            m_incoming[id] = std::move(in);
        }
    }
}

void Engine::flushTransfers()
{
    // Copy only the changed manifests. JSON, DPAPI and disk I/O stay outside
    // the engine lock, including for a folder with thousands of entries.
    std::map<std::string, Outgoing> sending;
    std::map<std::string, Incoming> receiving;
    std::map<std::string, bool> keep;
    fs::path root;
    std::string group, device;
    {
        const std::lock_guard lock(m_mutex);
        if (!std::exchange(m_transfersDirty, false))
            return;
        root = fs::path(m_options.dataDir) / L"Transfers";
        group = m_groupId;
        device = m_deviceId;
        for (const auto& [id, out] : m_outgoing) {
            const auto key = "o-" + id;
            keep[key] = false;
            if (!m_storedTransfers.contains(key))
                sending.emplace(key, out);
        }
        for (const auto& [id, in] : m_incoming) {
            if (in.view.unavailable())
                continue;
            const auto key = "i-" + id;
            const bool ready = in.view.stage == FilesView::Stage::Ready;
            keep[key] = ready;
            const auto old = m_storedTransfers.find(key);
            if (old == m_storedTransfers.end() || old->second != ready)
                receiving.emplace(key, in);
        }
    }
    if (m_storedTransfers.empty() && keep.empty())
        return;
    std::error_code ec;
    fs::create_directory(root, ec);
    bool failed = ec || (::GetFileAttributesW(root.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT);
    if (!failed) {
        std::erase_if(m_storedTransfers, [&](const auto& p) {
            if (keep.contains(p.first))
                return false;
            if (::DeleteFileW((root / localsend::wide(p.first)).c_str()) || ::GetLastError() == ERROR_FILE_NOT_FOUND)
                return true;
            failed = true;
            return false;
        });
        const auto save = [&](const std::string& key, Json::Object fields) {
            fields.emplace("group", group);
            fields.emplace("device", device);
            fields.emplace("key", key);
            if (writeManifest(root / localsend::wide(key), Json(std::move(fields))))
                m_storedTransfers[key] = keep.at(key);
            else
                failed = true;
        };
        for (const auto& [key, out] : sending) {
            Json::Array paths;
            for (const auto& e : out.files)
                paths.push_back(Json::Object {{"path", localsend::narrow(e.path)}, {"size", static_cast<double>(e.size)},
                    {"modifiedMs", static_cast<double>(e.modifiedMs)}});
            save(key, {{"time", static_cast<double>(out.createdMs)}, {"target", out.target}, {"paths", Json(std::move(paths))}});
        }
        for (const auto& [key, in] : receiving) {
            Json::Array entries;
            for (const auto& e : in.entries)
                entries.push_back(Json::Object {{"index", static_cast<double>(e.index)}, {"relativePath", e.relativePath},
                    {"isDirectory", e.directory}, {"size", static_cast<double>(e.size)}, {"modifiedMs", static_cast<double>(e.modifiedMs)}});
            save(key, {{"time", static_cast<double>(in.view.expiresMs - kOfferLifetime)}, {"origin", in.originId},
                {"sent", static_cast<double>(in.view.timestampMs)}, {"name", in.view.originName}, {"ready", keep.at(key)},
                {"entries", Json(std::move(entries))}});
        }
    }
    if (failed) {
        log("transfer manifest: could not update protected local history");
        toast(zh() ? "收件箱记录未保存" : "Inbox history not saved",
            zh() ? "请检查磁盘空间和插件目录权限，重启后记录可能不完整" : "Check disk space and plugin folder permissions. History may be incomplete after restart.");
    }
}

} // namespace shunsync
