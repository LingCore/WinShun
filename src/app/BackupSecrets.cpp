#include "BackupSecrets.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QMessageAuthenticationCode>
#include <QMutex>
#include <QRandomGenerator>

#include <algorithm>

#include <windows.h>

#include <bcrypt.h>
#include <wincred.h>

using namespace Qt::StringLiterals;

namespace ws::backupsecrets {

namespace {

constexpr QByteArrayView kMagic = "WSB1";
constexpr qsizetype kSaltBytes = 16;
constexpr qsizetype kNonceBytes = 12;
constexpr qsizetype kTagBytes = 16;
constexpr qsizetype kKeyBytes = 32;
constexpr ULONGLONG kIterations = 600'000; // OWASP's count for PBKDF2-HMAC-SHA256
constexpr qsizetype kNameMost = 256;

QMutex mutex; // the root, and the keys made last
QString root = u"WinShun/"_s;
// PBKDF2 is meant to be slow: the backups every half hour, and the restore
// after them, make the keys of the same password and salt once.
struct Made {
    QByteArray salt;
    QByteArray password; // a hash of it
    QByteArray keys; // the cipher's key, then the nonce's
};
Made made;

QString tr(const char* text)
{
    return QCoreApplication::translate("ws::backupsecrets", text);
}

QString rootNow()
{
    const QMutexLocker lock(&mutex);
    return root;
}

QString pluginPrefix()
{
    return rootNow() + u"plugin/"_s;
}

QString passwordTarget()
{
    return rootNow() + u"backup"_s;
}

bool succeeded(NTSTATUS status)
{
    return status >= 0; // BCRYPT_SUCCESS
}

PUCHAR bytes(const QByteArray& data)
{
    return reinterpret_cast<PUCHAR>(const_cast<char*>(data.constData()));
}

void wipe(QByteArray& data)
{
    if (!data.isEmpty())
        ::SecureZeroMemory(data.data(), static_cast<SIZE_T>(data.size()));
}

// "<plugin id>/<key>" as the Credential Manager may be asked for it: no
// wildcard, no control character.
bool validName(const QString& name)
{
    const qsizetype slash = name.indexOf(u'/');
    return slash > 0 && !name.endsWith(u'/') && name.size() <= kNameMost && !name.contains(u'*')
        && std::ranges::none_of(name, [](QChar c) { return c.unicode() < 0x20; });
}

bool validValue(const QString& value)
{
    return !value.isEmpty() && value.size() * qsizetype(sizeof(wchar_t)) <= CRED_MAX_CREDENTIAL_BLOB_SIZE;
}

// The two keys of a password and a salt: AES-256's, and the HMAC's that makes the nonce.
QByteArray keysOf(const QString& password, const QByteArray& salt)
{
    QByteArray secret = password.toUtf8();
    const QByteArray hashed = QCryptographicHash::hash(secret, QCryptographicHash::Sha256);
    {
        const QMutexLocker lock(&mutex);
        if (made.salt == salt && made.password == hashed) {
            wipe(secret);
            return made.keys;
        }
    }
    QByteArray keys(2 * kKeyBytes, Qt::Uninitialized);
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    bool derived = succeeded(::BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG));
    if (derived) {
        derived = succeeded(::BCryptDeriveKeyPBKDF2(algorithm, bytes(secret), static_cast<ULONG>(secret.size()), bytes(salt),
            static_cast<ULONG>(salt.size()), kIterations, reinterpret_cast<PUCHAR>(keys.data()), static_cast<ULONG>(keys.size()), 0));
        ::BCryptCloseAlgorithmProvider(algorithm, 0);
    }
    wipe(secret);
    if (!derived)
        return {};
    const QMutexLocker lock(&mutex);
    made = {salt, hashed, keys};
    return keys;
}

// AES-256-GCM over `data`, in place: `tag` is made (encrypting) or checked.
bool gcm(bool encrypt, const QByteArray& key, const QByteArray& nonce, const QByteArray& header, QByteArray& data, QByteArray& tag)
{
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (!succeeded(::BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_AES_ALGORITHM, nullptr, 0)))
        return false;
    BCRYPT_KEY_HANDLE handle = nullptr;
    bool done = succeeded(::BCryptSetProperty(algorithm, BCRYPT_CHAINING_MODE,
                    reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)), sizeof(BCRYPT_CHAIN_MODE_GCM), 0))
        && succeeded(::BCryptGenerateSymmetricKey(algorithm, &handle, nullptr, 0, bytes(key), static_cast<ULONG>(key.size()), 0));
    if (done) {
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
        BCRYPT_INIT_AUTH_MODE_INFO(info);
        info.pbNonce = bytes(nonce);
        info.cbNonce = static_cast<ULONG>(nonce.size());
        info.pbAuthData = bytes(header);
        info.cbAuthData = static_cast<ULONG>(header.size());
        info.pbTag = reinterpret_cast<PUCHAR>(tag.data());
        info.cbTag = static_cast<ULONG>(tag.size());
        QByteArray out(data.size(), Qt::Uninitialized);
        ULONG written = 0;
        const ULONG size = static_cast<ULONG>(data.size());
        const NTSTATUS status = encrypt
            ? ::BCryptEncrypt(handle, reinterpret_cast<PUCHAR>(data.data()), size, &info, nullptr, 0,
                  reinterpret_cast<PUCHAR>(out.data()), size, &written, 0)
            : ::BCryptDecrypt(handle, reinterpret_cast<PUCHAR>(data.data()), size, &info, nullptr, 0,
                  reinterpret_cast<PUCHAR>(out.data()), size, &written, 0);
        done = succeeded(status) && written == size;
        if (done) {
            if (encrypt)
                wipe(data); // the plain text, encrypted in `out` now
            data = std::move(out);
        } else {
            wipe(out); // what a decryption that failed left
        }
    }
    if (handle)
        ::BCryptDestroyKey(handle);
    ::BCryptCloseAlgorithmProvider(algorithm, 0);
    return done;
}

std::optional<QByteArray> readBlob(const QString& target)
{
    const std::wstring name = target.toStdWString();
    PCREDENTIALW credential = nullptr;
    if (!::CredReadW(name.c_str(), CRED_TYPE_GENERIC, 0, &credential))
        return std::nullopt;
    QByteArray blob(reinterpret_cast<const char*>(credential->CredentialBlob), static_cast<qsizetype>(credential->CredentialBlobSize));
    if (credential->CredentialBlob)
        ::SecureZeroMemory(credential->CredentialBlob, credential->CredentialBlobSize);
    ::CredFree(credential);
    return blob;
}

// As plugin/Secrets.cpp writes a plugin's password.
bool writeBlob(const QString& target, QByteArray blob)
{
    std::wstring name = target.toStdWString();
    std::wstring user = L"WinShun";
    CREDENTIALW credential {};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = name.data();
    credential.UserName = user.data();
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(blob.data());
    credential.CredentialBlobSize = static_cast<DWORD>(blob.size());
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    const bool written = ::CredWriteW(&credential, 0) != FALSE;
    wipe(blob);
    return written;
}

bool removeBlob(const QString& target)
{
    const std::wstring name = target.toStdWString();
    return ::CredDeleteW(name.c_str(), CRED_TYPE_GENERIC, 0) || ::GetLastError() == ERROR_NOT_FOUND;
}

QByteArray utf16(const QString& text)
{
    return QByteArray(reinterpret_cast<const char*>(text.utf16()), text.size() * qsizetype(sizeof(char16_t)));
}

QString fromUtf16(const QByteArray& blob)
{
    return QString(reinterpret_cast<const QChar*>(blob.constData()), blob.size() / qsizetype(sizeof(char16_t)));
}

} // namespace

Values read()
{
    Values values;
    const QString prefix = pluginPrefix();
    const std::wstring filter = (prefix + u'*').toStdWString();
    DWORD count = 0;
    PCREDENTIALW* credentials = nullptr;
    if (!::CredEnumerateW(filter.c_str(), 0, &count, &credentials))
        return values;
    QStringList names;
    for (DWORD i = 0; i < count; ++i) {
        if (credentials[i]->Type == CRED_TYPE_GENERIC && credentials[i]->TargetName)
            names.append(QString::fromWCharArray(credentials[i]->TargetName));
    }
    ::CredFree(credentials);
    for (const QString& target : std::as_const(names)) {
        if (!target.startsWith(prefix, Qt::CaseInsensitive) || !validName(target.mid(prefix.size())))
            continue;
        if (std::optional<QByteArray> blob = readBlob(target)) {
            if (const QString value = fromUtf16(*blob); !value.isEmpty())
                values.insert(target.mid(prefix.size()), value);
            wipe(*blob);
        }
    }
    return values;
}

QString write(const Values& values)
{
    for (auto it = values.begin(); it != values.end(); ++it) {
        if (!validName(it.key()) || !validValue(it.value()))
            return tr("备份里的密码和密钥不完整");
    }
    struct Before {
        QString target;
        std::optional<QByteArray> blob;
    };
    QList<Before> written;
    const QString prefix = pluginPrefix();
    for (auto it = values.begin(); it != values.end(); ++it) {
        const QString target = prefix + it.key();
        Before before {target, readBlob(target)};
        if (writeBlob(target, utf16(it.value()))) {
            written.append(std::move(before));
            continue;
        }
        for (const Before& b : std::as_const(written)) {
            if (b.blob)
                writeBlob(b.target, *b.blob);
            else
                removeBlob(b.target);
        }
        return tr("密码和密钥写不进 Windows 凭据管理器");
    }
    for (Before& b : written) {
        if (b.blob)
            wipe(*b.blob);
    }
    return {};
}

bool hasPassword()
{
    return password().has_value();
}

std::optional<QString> password()
{
    std::optional<QByteArray> blob = readBlob(passwordTarget());
    if (!blob || blob->size() <= kSaltBytes || (blob->size() - kSaltBytes) % 2 != 0)
        return std::nullopt;
    QString text = fromUtf16(blob->mid(kSaltBytes));
    wipe(*blob);
    return text;
}

QString setPassword(const QString& password)
{
    if (password.isEmpty())
        return removeBlob(passwordTarget()) ? QString() : tr("备份密码删不掉");
    if (password.size() < kShortest)
        return tr("备份密码至少要 %1 个字符").arg(kShortest);
    QByteArray blob(kSaltBytes, Qt::Uninitialized);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32*>(blob.data()), kSaltBytes / 4);
    blob += utf16(password);
    return writeBlob(passwordTarget(), std::move(blob)) ? QString() : tr("备份密码存不进 Windows 凭据管理器");
}

QByteArray sealedNow()
{
    std::optional<QByteArray> blob = readBlob(passwordTarget());
    if (!blob || blob->size() <= kSaltBytes)
        return {};
    const Values values = read();
    QByteArray sealed;
    if (!values.isEmpty())
        sealed = seal(values, fromUtf16(blob->mid(kSaltBytes)), blob->left(kSaltBytes));
    wipe(*blob);
    return sealed;
}

QByteArray seal(const Values& values, const QString& password, const QByteArray& salt)
{
    if (values.isEmpty() || password.isEmpty() || salt.size() != kSaltBytes)
        return {};
    const QByteArray keys = keysOf(password, salt);
    if (keys.isEmpty())
        return {};
    QJsonObject object;
    for (auto it = values.begin(); it != values.end(); ++it)
        object.insert(it.key(), it.value());
    QByteArray data = QJsonDocument(object).toJson(QJsonDocument::Compact); // keys in order: the same bytes each time
    const QByteArray nonce = QMessageAuthenticationCode::hash(data, keys.mid(kKeyBytes), QCryptographicHash::Sha256).left(kNonceBytes);
    const QByteArray header = kMagic.toByteArray() + salt;
    QByteArray tag(kTagBytes, '\0');
    if (!gcm(true, keys.left(kKeyBytes), nonce, header, data, tag))
        return {};
    return header + nonce + tag + data;
}

std::optional<Values> open(const QByteArray& sealed, const QString& password)
{
    const qsizetype head = kMagic.size() + kSaltBytes;
    if (password.isEmpty() || sealed.size() <= head + kNonceBytes + kTagBytes || !sealed.startsWith(kMagic))
        return std::nullopt;
    const QByteArray header = sealed.left(head);
    const QByteArray keys = keysOf(password, sealed.mid(kMagic.size(), kSaltBytes));
    if (keys.isEmpty())
        return std::nullopt;
    QByteArray tag = sealed.mid(head + kNonceBytes, kTagBytes);
    QByteArray data = sealed.mid(head + kNonceBytes + kTagBytes);
    if (!gcm(false, keys.left(kKeyBytes), sealed.mid(head, kNonceBytes), header, data, tag))
        return std::nullopt;
    const QJsonObject object = QJsonDocument::fromJson(data).object();
    wipe(data);
    Values values;
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (!validName(it.key()) || !it.value().isString() || !validValue(it.value().toString()))
            return std::nullopt;
        values.insert(it.key(), it.value().toString());
    }
    if (values.isEmpty())
        return std::nullopt;
    return values;
}

void useRoot(const QString& name)
{
    const QMutexLocker lock(&mutex);
    root = name;
}

} // namespace ws::backupsecrets
