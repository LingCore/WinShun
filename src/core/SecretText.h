#pragma once

#include <QList>
#include <QString>
#include <QStringView>

// Keys and tokens in a text copied (GitHub #590: the clipboard history on a
// screen being shared or recorded). Only what is one for certain by its own
// shape: a service's key by its prefix (sk-…, ghp_…, AKIA…), a JWT, a
// private key's block, what follows "Bearer", and the value of a name that
// says key, token, secret or password. A long random-looking word alone is
// not taken: a hash, an id or a file's name looks the same.
namespace ws::secrets {

struct Span {
    qsizetype start = 0;
    qsizetype length = 0;
    bool operator==(const Span&) const = default;
};

// A text longer than this is not looked at: a key copied is a line or a
// few, and a document that happens to hold one is not kept from view whole.
inline constexpr qsizetype kLongestText = 4096;

// Where they are in `text`, in order, none overlapping; empty: none.
QList<Span> find(QStringView text);

// `text` with each of them down to its first and last four characters,
// dots between (a short one: dots alone), the rest as it is: enough to tell
// two keys apart, not to use one.
QString veiled(QStringView text);

} // namespace ws::secrets
