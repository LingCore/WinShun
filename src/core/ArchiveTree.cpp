#include "ArchiveTree.h"

#include <algorithm>
#include <memory>
#include <unordered_map>

namespace ws::archivetree {

namespace {

struct Node {
    std::string name;
    bool folder = false;
    bool locked = false;
    std::uint64_t size = 0;
    std::uint32_t items = 0;
    std::int64_t modified = 0;
    std::vector<std::unique_ptr<Node>> children;
    std::unordered_map<std::string_view, Node*> folders; // by name (a view of the child's own)
};

bool isDigit(char c)
{
    return c >= '0' && c <= '9';
}

char folded(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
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
    return nodes;
}

void emit(const Node& node, std::uint32_t depth, std::size_t maxRows, Tree& tree)
{
    std::vector<const Node*> order;
    order.reserve(node.children.size());
    for (const auto& child : node.children)
        order.push_back(child.get());
    std::stable_sort(order.begin(), order.end(), [](const Node* a, const Node* b) {
        return a->folder != b->folder ? a->folder : compareNames(a->name, b->name) < 0;
    });
    for (const Node* child : order) {
        if (tree.rows.size() >= maxRows)
            return;
        const std::size_t at = tree.rows.size();
        Row& row = tree.rows.emplace_back();
        row.name = child->name;
        row.depth = depth;
        row.folder = child->folder;
        row.locked = child->locked;
        row.size = child->size;
        row.items = child->items;
        row.modified = child->modified;
        if (child->folder)
            emit(*child, depth + 1, maxRows, tree);
        tree.rows[at].end = static_cast<std::uint32_t>(tree.rows.size());
    }
}

} // namespace

int compareNames(std::string_view a, std::string_view b)
{
    std::size_t i = 0;
    std::size_t j = 0;
    while (i < a.size() && j < b.size()) {
        if (isDigit(a[i]) && isDigit(b[j])) {
            std::size_t ei = i;
            std::size_t ej = j;
            while (ei < a.size() && isDigit(a[ei]))
                ++ei;
            while (ej < b.size() && isDigit(b[ej]))
                ++ej;
            std::string_view da = a.substr(i, ei - i);
            std::string_view db = b.substr(j, ej - j);
            while (da.size() > 1 && da.front() == '0')
                da.remove_prefix(1);
            while (db.size() > 1 && db.front() == '0')
                db.remove_prefix(1);
            if (da.size() != db.size())
                return da.size() < db.size() ? -1 : 1;
            if (const int c = da.compare(db); c != 0)
                return c;
            i = ei;
            j = ej;
            continue;
        }
        const char ca = folded(a[i]);
        const char cb = folded(b[j]);
        if (ca != cb)
            return static_cast<unsigned char>(ca) < static_cast<unsigned char>(cb) ? -1 : 1;
        ++i;
        ++j;
    }
    if (i < a.size() || j < b.size())
        return i < a.size() ? 1 : -1;
    return a.compare(b); // the same but for case or leading zeros: a fixed order all the same
}

Tree build(const std::vector<archiveproto::Member>& members, std::size_t maxRows)
{
    Tree tree;
    Node root;
    root.folder = true;
    for (const archiveproto::Member& member : members) {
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
    emit(root, 0, maxRows, tree);
    tree.hidden = nodes - tree.rows.size();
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

} // namespace ws::archivetree
