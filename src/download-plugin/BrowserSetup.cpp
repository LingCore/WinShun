#include "BrowserSetup.h"
#include "BrowserIds.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSettings>
#include <utility>
#include <windows.h>
#include <bcrypt.h>
#include <dpapi.h>

using namespace Qt::StringLiterals;

namespace downloads {
namespace {

QString registryPath(bool edge)
{
    return (edge ? u"Software\\Microsoft\\Edge\\"_s : u"Software\\Google\\Chrome\\"_s)
        + u"NativeMessagingHosts\\"_s + QString::fromLatin1(native::hostName);
}

bool registered(const QString& path, const QString& file)
{
    wchar_t value[32768];
    DWORD size = sizeof value;
    return RegGetValueW(HKEY_CURRENT_USER, qUtf16Printable(path), nullptr,
        RRF_RT_REG_SZ | RRF_SUBKEY_WOW6432KEY, nullptr, value, &size) == ERROR_SUCCESS
        && QString::fromWCharArray(value).compare(file, Qt::CaseInsensitive) == 0;
}

bool registerHost(const QString& path, const QString& file)
{
    // Only our own leaf should be volatile. A volatile parent would also
    // block installation of other browsers' persistent Native Messaging hosts.
    const auto split = path.lastIndexOf(u'\\');
    HKEY parent = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, qUtf16Printable(path.left(split)), 0, nullptr,
            REG_OPTION_NON_VOLATILE, KEY_CREATE_SUB_KEY | KEY_WOW64_32KEY, nullptr, &parent, nullptr) != ERROR_SUCCESS)
        return false;
    HKEY key = nullptr;
    DWORD created = 0;
    const auto result = RegCreateKeyExW(parent, qUtf16Printable(path.mid(split + 1)), 0, nullptr,
        REG_OPTION_VOLATILE, KEY_SET_VALUE | KEY_WOW64_32KEY, nullptr, &key, &created);
    RegCloseKey(parent);
    if (result != ERROR_SUCCESS)
        return false;
    bool ok = false;
    if (created == REG_CREATED_NEW_KEY) {
        ok = RegSetValueExW(key, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE*>(file.utf16()),
            DWORD((file.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
    } else {
        ok = registered(path, file); // never replace another installation
    }
    RegCloseKey(key);
    if (!ok && created == REG_CREATED_NEW_KEY)
        RegDeleteKeyExW(HKEY_CURRENT_USER, qUtf16Printable(path), KEY_WOW64_32KEY, 0);
    return ok;
}

QString storeUrl(bool edge)
{
    const char* id = edge ? native::edgeId : native::chromeId;
    if (!*id)
        return {};
    return (edge ? u"https://microsoftedge.microsoft.com/addons/detail/"_s
                 : u"https://chromewebstore.google.com/detail/"_s) + QString::fromLatin1(id);
}

bool installed(const QString& exe)
{
    for (const auto& hive : {u"HKEY_CURRENT_USER"_s, u"HKEY_LOCAL_MACHINE"_s}) {
        const QSettings paths(hive + u"\\Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\"_s + exe,
            QSettings::NativeFormat);
        if (!paths.value(u"Default"_s).toString().isEmpty())
            return true;
    }
    return false;
}

} // namespace

QString BrowserSetup::start(const QString& dir, bool zh)
{
    if (ready()) {
        for (const auto& path : std::as_const(registrations)) {
            if (!registered(path, manifest)) {
                stop();
                break;
            }
        }
        if (ready() && QFileInfo::exists(manifest))
            return {};
        stop();
    }
    const auto fail = [this, zh] {
        stop();
        return zh ? u"浏览器连接初始化失败，请点「连接浏览器」重试"_s
                  : u"Browser setup failed. Choose Connect browser to retry."_s;
    };
    const auto helper = QDir(QCoreApplication::applicationDirPath()).filePath(u"WinShunBrowser.exe"_s);
    if (!QDir::isAbsolutePath(dir) || !QFileInfo(helper).isFile())
        return fail();

    // Lifetime is bound to this session. Neither the manifest nor the registry
    // contains credentials. A second Win顺 instance must not take ownership.
    mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 32, native::mappingName);
    if (!mapping || GetLastError() == ERROR_ALREADY_EXISTS)
        return fail();
    BYTE bytes[32] {};
    if (BCryptGenRandom(nullptr, bytes, sizeof bytes, BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        return fail();
    session = QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(bytes), sizeof bytes).toBase64());
    if (!CryptProtectMemory(bytes, sizeof bytes, CRYPTPROTECTMEMORY_SAME_LOGON))
        return fail();
    auto* view = MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof bytes);
    if (!view)
        return fail();
    CopyMemory(view, bytes, sizeof bytes);
    UnmapViewOfFile(view);

    QJsonArray origins;
    for (const char* id : {native::chromeId, native::edgeId, native::development ? native::developmentId : ""}) {
        if (*id)
            origins.append(u"chrome-extension://"_s + QString::fromLatin1(id) + u"/"_s);
    }
    const QJsonObject config {
        {u"name"_s, QString::fromLatin1(native::hostName)}, {u"type"_s, u"stdio"_s},
        {u"description"_s, u"WinShun Downloads"_s}, {u"path"_s, QDir::toNativeSeparators(helper)},
        {u"allowed_origins"_s, origins}};
    manifest = QDir::toNativeSeparators(QDir(dir).filePath(u"native-host.json"_s));
    const QByteArray data = QJsonDocument(config).toJson();
    QSaveFile out(manifest);
    if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size() || !out.commit())
        return fail();
    for (bool edge : {false, true}) {
        if constexpr (!native::development) {
            if (!(edge ? *native::edgeId : *native::chromeId))
                continue;
        }
        const auto path = registryPath(edge);
        if (registerHost(path, manifest))
            registrations.append(path);
    }
    return ready() ? QString() : fail();
}

void BrowserSetup::stop()
{
    if (mapping)
        CloseHandle(mapping);
    mapping = nullptr;
    session.clear();
    for (const auto& path : std::as_const(registrations)) {
        if (registered(path, manifest))
            RegDeleteKeyExW(HKEY_CURRENT_USER, qUtf16Printable(path), KEY_WOW64_32KEY, 0);
    }
    registrations.clear();
}

QString BrowserSetup::defaultStore() const
{
    if (native::development)
        return {};
    const QSettings https(u"HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\https\\UserChoice"_s,
        QSettings::NativeFormat);
    const auto handler = https.value(u"ProgId"_s).toString();
    const bool edge = handler == u"MSEdgeHTM";
    if (!edge && handler != u"ChromeHTML")
        return {};
    return registrations.contains(registryPath(edge)) ? storeUrl(edge) : QString();
}

QJsonObject BrowserSetup::guide(bool zh, const QString& status) const
{
    const auto label = [](const QString& text) {
        return QJsonObject {{u"type"_s, u"text"_s}, {u"text"_s, text}, {u"wrap"_s, true}};
    };
    const auto button = [](const QString& title, const QString& key, const QString& value) {
        return QJsonObject {{u"type"_s, u"button"_s}, {u"text"_s, title}, {key, value}};
    };
    QJsonArray body;
    auto line = label(status);
    line.insert(u"id"_s, u"browserState"_s);
    body.append(line);
    if (native::development) {
        const auto folder = QDir::toNativeSeparators(QDir(QCoreApplication::applicationDirPath()).filePath(u"browser"_s));
        body.append(label(zh ? u"本地版只需加载一次。打开浏览器扩展页，开启开发者模式，点「加载已解压的扩展程序」，粘贴以下目录并选择。"_s
                             : u"Open the extensions page, enable Developer mode, choose Load unpacked and select this folder."_s));
        body.append(label(folder));
        body.append(button(zh ? u"复制扩展目录"_s : u"Copy extension folder"_s, u"copy"_s, folder));
        body.append(label(u"Chrome   chrome://extensions/     ·     Edge   edge://extensions/"_s));
    } else {
        body.append(label(zh ? u"在常用浏览器中添加扩展，确认后自动连接。"_s
                             : u"Add the extension in your preferred browser. It will connect automatically."_s));
        const bool edgeFirst = installed(u"msedge.exe"_s) && !installed(u"chrome.exe"_s);
        for (bool edge : {edgeFirst, !edgeFirst}) {
            const auto* id = edge ? native::edgeId : native::chromeId;
            if (!*id)
                continue;
            const auto name = edge ? u"Edge"_s : u"Chrome"_s;
            if (!registrations.contains(registryPath(edge))) {
                body.append(label(name + (zh ? u" 连接组件注册失败"_s : u" registration failed"_s)));
                continue;
            }
            body.append(button((zh ? u"打开商店 · "_s : u"Open store · "_s) + name, u"openUrl"_s, storeUrl(edge)));
        }
    }
    return {{u"id"_s, u"setup"_s}, {u"title"_s, zh ? u"连接浏览器"_s : u"Connect browser"_s},
        {u"icon"_s, u"ph:download-simple"_s}, {u"width"_s, 480}, {u"height"_s, 360}, {u"body"_s, body}};
}

} // namespace downloads
