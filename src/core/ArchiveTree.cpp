#include "ArchiveTree.h"

#include "Win32Util.h"

#include <windows.h>

#include <algorithm>
#include <deque>
#include <memory>
#include <unordered_map>

namespace ws::archivetree {

namespace {

struct Node {
    std::string name;
    std::wstring key; // the name as the file list orders it (compareNames)
    bool folder = false;
    bool locked = false;
    std::uint32_t member = 0; // a file: its index in the list
    std::uint64_t size = 0;
    std::uint32_t items = 0;
    std::int64_t modified = 0;
    std::vector<std::unique_ptr<Node>> children;
    std::unordered_map<std::string_view, Node*> folders; // by name (a view of the child's own)
    std::size_t nodes = 0; // everything below it, folders and files
    std::vector<Node*> order; // its children as shown (sortChildren)
    bool included = false; // a row is made of it
};

std::wstring wide(std::string_view utf8)
{
    if (utf8.empty())
        return {};
    std::wstring out(utf8.size(), L'\0');
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), static_cast<int>(out.size()));
    out.resize(static_cast<std::size_t>(std::max(n, 0)));
    return out;
}

// As the file list orders names: by the user's language (pinyin for Chinese),
// letters without regard to case, a run of digits by its number, marks like
// letters (not skipped). Names that come out equal are told apart by their
// letters, so the order is a total one.
int compareWide(const std::wstring& a, const std::wstring& b)
{
    const int r = ::CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS | SORT_STRINGSORT, a.data(), static_cast<int>(a.size()),
        b.data(), static_cast<int>(b.size()), nullptr, nullptr, 0);
    if (r == CSTR_LESS_THAN)
        return -1;
    if (r == CSTR_GREATER_THAN)
        return 1;
    return a.compare(b);
}

// The part of `path` up to the next separator, and what follows it.
bool nextPart(std::string_view& rest, std::string_view& part, bool& last, std::size_t depth)
{
    const std::size_t cut = rest.find('\\');
    last = cut == std::string_view::npos || depth + 1 >= kMaxDepth;
    part = last ? rest : rest.substr(0, cut);
    if (!last)
        rest.remove_prefix(cut + 1);
    return !part.empty();
}

Node* addChild(Node& parent, std::string_view name, bool folder)
{
    auto child = std::make_unique<Node>();
    child->name.assign(name);
    child->key = wide(name);
    child->folder = folder;
    Node* raw = child.get();
    parent.children.push_back(std::move(child));
    if (folder)
        parent.folders.emplace(std::string_view(raw->name), raw);
    return raw;
}

// What a folder holds, added up; the count of the nodes below `node`.
std::size_t total(Node& node)
{
    std::size_t nodes = 0;
    for (const auto& child : node.children) {
        ++nodes;
        if (child->folder) {
            nodes += total(*child);
            node.size += child->size;
            node.items += child->items;
        } else {
            node.size += child->size;
            ++node.items;
        }
    }
    node.nodes = nodes;
    return nodes;
}

// The children of `node` in the order shown: the folders, then the files.
void sortChildren(Node& node)
{
    node.order.clear();
    node.order.reserve(node.children.size());
    for (const auto& child : node.children)
        node.order.push_back(child.get());
    std::stable_sort(node.order.begin(), node.order.end(), [](const Node* a, const Node* b) {
        return a->folder != b->folder ? a->folder : compareWide(a->key, b->key) < 0;
    });
}

// Which nodes get a row, `maxRows` at the most: level by level from the top, so
// that what is cut off is the depths of the biggest folders and every
// folder at the top still shows (the archive of a project whose first folder
// holds the thousands is no use with one folder in it). Within a level the
// order is the shown one. Returns how many.
std::size_t choose(Node& root, std::size_t maxRows)
{
    std::size_t made = 0;
    std::vector<Node*> level {&root};
    while (!level.empty() && made < maxRows) {
        std::vector<Node*> next;
        for (Node* node : level) {
            sortChildren(*node);
            for (Node* child : node->order) {
                if (made >= maxRows)
                    break;
                child->included = true;
                ++made;
                if (child->folder)
                    next.push_back(child);
            }
        }
        level = std::move(next);
    }
    return made;
}

// The rows of the chosen nodes below `node`, a folder's after its own; where
// a folder has more than were chosen, a row says how many.
struct Counted {
    std::size_t made = 0; // nodes that got a row
    std::size_t said = 0; // ... and those that a row says are left out
};

Counted addRows(const Node& node, std::uint32_t depth, Tree& tree)
{
    Counted counted;
    for (const Node* child : node.order) {
        if (!child->included)
            break; // those chosen are the first of them
        const std::size_t at = tree.rows.size();
        Row& row = tree.rows.emplace_back();
        row.name = child->name;
        row.depth = depth;
        row.folder = child->folder;
        row.locked = child->locked;
        row.member = child->member;
        row.size = child->size;
        row.items = child->items;
        row.modified = child->modified;
        ++counted.made;
        ++counted.said;
        if (child->folder) {
            const Counted below = addRows(*child, depth + 1, tree);
            counted.made += below.made;
            counted.said += below.said;
        }
        tree.rows[at].end = static_cast<std::uint32_t>(tree.rows.size());
    }
    if (counted.said < node.nodes) { // some of what is in it has no row: said at the end of what has
        Row& more = tree.rows.emplace_back();
        more.depth = depth;
        more.more = static_cast<std::uint32_t>(node.nodes - counted.said);
        more.end = static_cast<std::uint32_t>(tree.rows.size());
        counted.said = node.nodes;
    }
    return counted;
}
} // namespace

int compareNames(std::string_view a, std::string_view b)
{
    return compareWide(wide(a), wide(b));
}

Tree build(const std::vector<archiveproto::Member>& members, std::size_t maxRows)
{
    Tree tree;
    Node root;
    root.folder = true;
    for (std::size_t index = 0; index < members.size(); ++index) {
        const archiveproto::Member& member = members[index];
        Node* at = &root;
        std::string_view rest = member.path;
        for (std::size_t depth = 0;; ++depth) {
            std::string_view part;
            bool last = false;
            const bool named = nextPart(rest, part, last, depth);
            if (named) {
                if (!last || member.folder) {
                    const auto found = at->folders.find(part);
                    Node* folder = found != at->folders.end() ? found->second : addChild(*at, part, true);
                    if (last && member.modified > 0)
                        folder->modified = member.modified;
                    at = folder;
                } else {
                    Node* file = addChild(*at, part, false);
                    file->size = member.size;
                    file->modified = member.modified;
                    file->locked = member.locked;
                    file->member = static_cast<std::uint32_t>(index);
                    tree.bytes += member.size;
                    tree.anyLocked = tree.anyLocked || member.locked;
                    ++tree.files;
                }
            }
            if (last)
                break;
        }
    }
    const std::size_t nodes = total(root);
    tree.folders = nodes - tree.files;
    choose(root, maxRows);
    tree.hidden = nodes - addRows(root, 0, tree).made;
    return tree;
}

std::uint32_t openDepth(const Tree& tree, std::size_t limit)
{
    // How many rows are at each depth, and so how many show with all the
    // folders above that depth open.
    std::vector<std::size_t> perDepth;
    for (const Row& row : tree.rows) {
        if (row.depth >= perDepth.size())
            perDepth.resize(row.depth + 1, 0);
        ++perDepth[row.depth];
    }
    std::size_t shown = 0;
    std::uint32_t depth = 0;
    for (std::uint32_t d = 0; d < perDepth.size(); ++d) {
        shown += perDepth[d];
        if (d > 0 && shown > limit)
            break;
        depth = d;
    }
    return depth;
}

namespace {

std::string utf8Of(std::wstring_view wideText)
{
    if (wideText.empty())
        return {};
    const int needed = ::WideCharToMultiByte(CP_UTF8, 0, wideText.data(), static_cast<int>(wideText.size()), nullptr, 0,
        nullptr, nullptr);
    if (needed <= 0)
        return {};
    std::string out(static_cast<std::size_t>(needed), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, wideText.data(), static_cast<int>(wideText.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

} // namespace

FolderScan listFolder(std::wstring_view root, const FolderScanOptions& options, const std::function<bool()>& stale)
{
    FolderScan out;
    if (root.empty() || options.maxEntries == 0 || options.maxDepth == 0)
        return out;
    std::wstring base(root);
    while (base.size() > 3 && (base.back() == L'\\' || base.back() == L'/'))
        base.pop_back();
    if (base.size() == 2 && base[1] == L':')
        base.push_back(L'\\');

    constexpr DWORD kCloudOnly = FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    const auto deadline = std::chrono::steady_clock::now() + options.timeLimit;
    struct Pending {
        std::wstring full;
        std::string relative;
        std::size_t depth = 0;
    };
    std::deque<Pending> queue;
    queue.push_back({std::move(base), {}, 0});

    while (!queue.empty()) {
        if (stale && stale())
            break;
        if (std::chrono::steady_clock::now() >= deadline) {
            out.cutByTime = true;
            break;
        }
        const Pending current = std::move(queue.front());
        queue.pop_front();
        std::wstring pattern = win32::longPath(current.full);
        if (!pattern.empty() && pattern.back() != L'\\')
            pattern.push_back(L'\\');
        pattern.push_back(L'*');

        WIN32_FIND_DATAW data {};
        const HANDLE find = ::FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr,
            FIND_FIRST_EX_LARGE_FETCH);
        if (find == INVALID_HANDLE_VALUE)
            continue;
        std::size_t seenInDir = 0;
        do {
            const std::wstring_view name(data.cFileName);
            if (name == L"." || name == L"..")
                continue;
            if ((++seenInDir & 0xFFu) == 0) {
                if (stale && stale())
                    break;
                if (std::chrono::steady_clock::now() >= deadline) {
                    out.cutByTime = true;
                    break;
                }
            }
            if (out.members.size() >= options.maxEntries) {
                out.cutByCount = true;
                break;
            }
            const bool isDir = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            const bool isReparse = (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
            const bool isCloud = (data.dwFileAttributes & kCloudOnly) != 0;
            const std::string nameUtf8 = utf8Of(name);
            if (nameUtf8.empty())
                continue;
            std::string rel = current.relative.empty() ? nameUtf8 : (current.relative + '\\' + nameUtf8);

            archiveproto::Member member;
            member.path = rel;
            member.folder = isDir;
            if (!isDir)
                member.size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
            out.members.push_back(std::move(member));

            if (isDir && !isReparse && !isCloud) {
                if (current.depth + 1 < options.maxDepth) {
                    std::wstring childFull = current.full;
                    if (!childFull.empty() && childFull.back() != L'\\')
                        childFull.push_back(L'\\');
                    childFull.append(name);
                    queue.push_back({std::move(childFull), std::move(rel), current.depth + 1});
                } else {
                    out.cutByDepth = true;
                }
            }
        } while (::FindNextFileW(find, &data));
        ::FindClose(find);
        if (out.cutByTime || out.cutByCount)
            break;
    }
    return out;
}

} // namespace ws::archivetree
