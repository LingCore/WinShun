#pragma once

#include <QByteArray>
#include <QMap>
#include <QString>

#include <optional>

// The plugins' passwords and keys in a backup (GitHub #502). Windows'
// Credential Manager keeps them ("WinShun/plugin/<id>/<key>", as
// plugin/Secrets.h writes them), never the settings file; a backup takes
// them only once the user set a backup password, sealed with it:
// AES-256-GCM under a key made from the password with PBKDF2-HMAC-SHA256.
// Whoever has the backup without the password (the cloud's operator, a
// plugin carrying it) reads none of them. The backup password is a
// credential of its own ("WinShun/backup": a salt and the password), never
// in a backup. Qt Core, CNG and the Credential Manager; any thread.
namespace ws::backupsecrets {

inline constexpr qsizetype kShortest = 8; // a backup password has at least this many characters

using Values = QMap<QString, QString>; // "<plugin id>/<key>": the password

// The plugins' passwords there are.
Values read();
// `values` into the Credential Manager, all or none: when one cannot be
// written, those written already are put back as they were. Empty on
// success, else why.
QString write(const Values& values);

// The backup password.
bool hasPassword();
std::optional<QString> password();
// A new one, with a new salt; empty removes it. Empty on success, else why.
QString setPassword(const QString& password);

// secrets.bin as a backup made now holds it: empty without a backup
// password, or with no password of a plugin to keep.
QByteArray sealedNow();

// "WSB1", the salt (16 bytes), the nonce (12), the tag (16), the values
// encrypted (JSON). The nonce is an HMAC of the values under the key: the
// same values, password and salt give the same bytes, so a backup that
// did not change keeps its hash (and is not uploaded again).
QByteArray seal(const Values& values, const QString& password, const QByteArray& salt);
// Nothing when the password is not the one, or the bytes were changed.
std::optional<Values> open(const QByteArray& sealed, const QString& password);

// Tests: credentials of their own ("<root>plugin/…", "<root>backup")
// instead of Win顺's ("WinShun/").
void useRoot(const QString& root);

} // namespace ws::backupsecrets
