// Explorer's 贴到屏幕（Win顺）on a picture file (src/app/platform/ShellMenu):
// where it is written, and what an update or turning it off leaves behind.
// HKCU of this process is a key under the real one: nothing of the user's
// verbs is read or changed.
#include "ExplorerLanguage.h"
#include "PictureFile.h"
#include "platform/ShellMenu.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstring>
#include <string>

using namespace Qt::StringLiterals;

namespace {

constexpr const wchar_t* kClasses = L"Software\\Classes\\";

bool exists(const std::wstring& key)
{
    HKEY handle = nullptr;
    if (::RegOpenKeyExW(HKEY_CURRENT_USER, (kClasses + key).c_str(), 0, KEY_QUERY_VALUE, &handle) != ERROR_SUCCESS)
        return false;
    ::RegCloseKey(handle);
    return true;
}

QString value(const std::wstring& key, const wchar_t* name)
{
    wchar_t text[1024] {};
    DWORD bytes = sizeof text;
    if (::RegGetValueW(HKEY_CURRENT_USER, (kClasses + key).c_str(), name, RRF_RT_REG_SZ, nullptr, text, &bytes) != ERROR_SUCCESS)
        return QString();
    return QString::fromWCharArray(text);
}

bool write(const std::wstring& key, const wchar_t* name, const QString& text)
{
    const std::wstring wide = text.toStdWString();
    return ::RegSetKeyValueW(HKEY_CURRENT_USER, (kClasses + key).c_str(), name, REG_SZ, wide.c_str(),
               static_cast<DWORD>((wide.size() + 1) * sizeof(wchar_t)))
        == ERROR_SUCCESS;
}

std::wstring verbOf(QStringView extension)
{
    return L"SystemFileAssociations\\." + extension.toString().toStdWString() + L"\\shell\\WinShun.PinPicture";
}

std::wstring hangOf(QStringView extension) // 挂到晾衣绳
{
    return verbOf(extension) + L"Line";
}

// The names of the keys in `key`, as the registry gives them (the order
// Explorer lists a key's verbs in).
QStringList keysIn(const std::wstring& key)
{
    QStringList names;
    HKEY handle = nullptr;
    if (::RegOpenKeyExW(HKEY_CURRENT_USER, (kClasses + key).c_str(), 0, KEY_ENUMERATE_SUB_KEYS, &handle) != ERROR_SUCCESS)
        return names;
    for (DWORD i = 0;; ++i) {
        wchar_t name[256] {};
        DWORD size = 256;
        if (::RegEnumKeyExW(handle, i, name, &size, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        names.append(QString::fromWCharArray(name));
    }
    ::RegCloseKey(handle);
    return names;
}

const std::wstring kAllFiles = L"*\\shell\\WinShun.PinPicture"; // 0.45.0
const std::wstring kImages = L"SystemFileAssociations\\image\\shell\\WinShun.PinPicture"; // up to 0.44.0

} // namespace

class ShellMenuTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_stub = QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + u"/WinShunSearch.exe"_s);
        if (!QFileInfo::exists(m_stub))
            QSKIP("No WinShunSearch.exe beside the test: the verbs are only written for a copy that has it");
        m_scratch = L"Software\\WinShunTest\\" + QUuid::createUuid().toString(QUuid::WithoutBraces).toStdWString();
        QVERIFY(::RegCreateKeyExW(HKEY_CURRENT_USER, m_scratch.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &m_root, nullptr)
            == ERROR_SUCCESS);
        QCOMPARE(::RegOverridePredefKey(HKEY_CURRENT_USER, m_root), static_cast<LONG>(ERROR_SUCCESS));
        m_redirected = true;
        QVERIFY(!exists(L"")); // the scratch key, not the user's classes
    }

    void cleanupTestCase()
    {
        if (m_redirected)
            ::RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
        if (m_root)
            ::RegCloseKey(m_root);
        if (!m_scratch.empty()) {
            ::RegDeleteTreeW(HKEY_CURRENT_USER, m_scratch.c_str());
            ::RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\WinShunTest"); // only if no other run is in it
        }
    }

    // On: a verb for each picture extension, beside the file type's own verbs
    // (the top of Explorer's menu), run once a file; the ones this copy wrote
    // where earlier versions had them are gone, so that the menu shows one.
    void onEachPictureExtension()
    {
        const QString command = u"\"%1\" --pin-picture \"%2\""_s.arg(m_stub, u"%1"_s);
        for (const std::wstring& legacy : {kAllFiles, kImages}) {
            QVERIFY(write(legacy, L"MUIVerb", u"贴到屏幕（Win顺）"_s));
            QVERIFY(write(legacy + L"\\command", nullptr, command));
        }
        // Another program's, under the same keys: they stay.
        QVERIFY(write(L"*\\shell\\Other.Program\\command", nullptr, u"other.exe \"%1\""_s));
        QVERIFY(write(L"SystemFileAssociations\\.png\\ShellEx\\ContextMenuHandlers\\Other", nullptr, u"{00000000-0000-0000-0000-000000000000}"_s));

        ws::shellmenu::applyPinPicture(true);

        for (const QStringView extension : ws::kPinnablePictureExtensions) {
            const std::wstring verb = verbOf(extension);
            QVERIFY2(!value(verb, L"MUIVerb").isEmpty(), qPrintable(extension.toString()));
            QCOMPARE(value(verb, L"MultiSelectModel"), u"Document"_s);
            QCOMPARE(value(verb + L"\\command", nullptr), command);
            QVERIFY(value(verb, L"Icon").endsWith(u"\\WinShun.exe,0"));
            QVERIFY(value(verb, L"AppliesTo").isEmpty()); // on its own types already
        }
        QVERIFY(!exists(kAllFiles));
        QVERIFY(!exists(kImages));
        QVERIFY2(!exists(L"SystemFileAssociations\\image"), "an empty key left where the verb was");
        QVERIFY(exists(L"*\\shell\\Other.Program"));
    }

    // 挂到晾衣绳: a verb of its own on the same extensions, the next one
    // after 贴到屏幕 in the menu, and each goes or stays by its own switch.
    void hangIsNextAfterPin()
    {
        const QString command = u"\"%1\" --hang-picture \"%2\""_s.arg(m_stub, u"%1"_s);
        // Another program's verb that sorts between ours and what follows.
        QVERIFY(write(L"SystemFileAssociations\\.png\\shell\\Zzz.Other\\command", nullptr, u"other.exe \"%1\""_s));
        QVERIFY(write(L"SystemFileAssociations\\.png\\shell\\Aaa.Other\\command", nullptr, u"other.exe \"%1\""_s));

        ws::shellmenu::applyHangPicture(true);

        for (const QStringView extension : ws::kPinnablePictureExtensions) {
            const std::wstring verb = hangOf(extension);
            QVERIFY2(!value(verb, L"MUIVerb").isEmpty(), qPrintable(extension.toString()));
            QVERIFY(value(verb, L"MUIVerb") != value(verbOf(extension), L"MUIVerb"));
            QCOMPARE(value(verb, L"MultiSelectModel"), u"Document"_s);
            QCOMPARE(value(verb + L"\\command", nullptr), command);
            QVERIFY(value(verb, L"Icon").endsWith(u"\\WinShun.exe,0"));
        }
        const QStringList verbs = keysIn(L"SystemFileAssociations\\.png\\shell");
        const qsizetype pin = verbs.indexOf(u"WinShun.PinPicture"_s);
        QVERIFY2(pin >= 0, qPrintable(verbs.join(u' ')));
        QVERIFY2(verbs.value(pin + 1) == u"WinShun.PinPictureLine", qPrintable(verbs.join(u' ')));

        ws::shellmenu::applyPinPicture(false);
        QVERIFY(!exists(verbOf(u"png")));
        QVERIFY(exists(hangOf(u"png")));
        ws::shellmenu::applyPinPicture(true);
        ws::shellmenu::applyHangPicture(false);
        for (const QStringView extension : ws::kPinnablePictureExtensions)
            QVERIFY2(!exists(hangOf(extension)), qPrintable(extension.toString()));
        QVERIFY(exists(verbOf(u"png")));
        QVERIFY(::RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(kClasses) + L"SystemFileAssociations\\.png\\shell\\Zzz.Other").c_str()) == ERROR_SUCCESS);
        QVERIFY(::RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(kClasses) + L"SystemFileAssociations\\.png\\shell\\Aaa.Other").c_str()) == ERROR_SUCCESS);
    }

    // Off: this copy's verbs go, and the keys that held nothing else; what
    // another program has there stays.
    void offLeavesNothingOfOurs()
    {
        ws::shellmenu::applyPinPicture(false);
        for (const QStringView extension : ws::kPinnablePictureExtensions)
            QVERIFY2(!exists(verbOf(extension)), qPrintable(extension.toString()));
        QVERIFY2(!exists(L"SystemFileAssociations\\.webp"), "an empty key left where the verb was");
        QVERIFY(!exists(L"SystemFileAssociations\\.png\\shell"));
        QVERIFY(exists(L"SystemFileAssociations\\.png\\ShellEx\\ContextMenuHandlers\\Other"));
        QVERIFY(exists(L"*\\shell\\Other.Program"));
    }

    // Another copy's verb (a portable one elsewhere, still there) is not this
    // copy's to remove, where it is now or where it was.
    void anotherCopyStays()
    {
        wchar_t system[MAX_PATH] {};
        QVERIFY(::GetSystemDirectoryW(system, MAX_PATH) > 0);
        const QString other = u"\"%1\\cmd.exe\" --pin-picture \"%2\""_s.arg(QString::fromWCharArray(system), u"%1"_s);
        QVERIFY(write(verbOf(u"png") + L"\\command", nullptr, other));
        QVERIFY(write(kAllFiles + L"\\command", nullptr, other));
        ws::shellmenu::applyPinPicture(false);
        QCOMPARE(value(verbOf(u"png") + L"\\command", nullptr), other);
        QCOMPARE(value(kAllFiles + L"\\command", nullptr), other);
    }

    // SendTo shortcut for LAN transfer: must opt out of LinkInfo so creating or
    // reading it never triggers ntshrui!NetShareEnum (which can stall for 40 s
    // when Server/SMB RPC pipes hang), stay untouched on repeated calls, and
    // leave another copy's shortcut alone when turned off.
    void lanSendShortcutOmitsLinkInfoAndStaysUntouched()
    {
        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const auto uninit = qScopeGuard([com] {
            if (SUCCEEDED(com))
                ::CoUninitialize();
        });
        QTemporaryDir sendTo;
        QVERIFY(sendTo.isValid());
        const std::wstring dir = QDir::toNativeSeparators(sendTo.path()).toStdWString();
        const std::wstring title(ws::explorerlang::lanSendTitle(ws::explorerlang::system()));
        const QString linkPath = QDir::toNativeSeparators(sendTo.path() + u'\\' + QString::fromStdWString(title) + u".lnk"_s);
        const std::wstring linkWide = linkPath.toStdWString();

        ws::shellmenu::applyLanSendIn(dir, true);
        QVERIFY(QFileInfo::exists(linkPath));

        // Verify IShellLink target, arguments, and SLDF_FORCE_NO_LINKINFO.
        Microsoft::WRL::ComPtr<IShellLinkW> link;
        Microsoft::WRL::ComPtr<IPersistFile> file;
        Microsoft::WRL::ComPtr<IShellLinkDataList> dataList;
        QVERIFY(SUCCEEDED(::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))));
        QVERIFY(SUCCEEDED(link.As(&file)));
        QVERIFY(SUCCEEDED(link.As(&dataList)));
        QVERIFY(SUCCEEDED(file->Load(linkWide.c_str(), STGM_READ)));
        wchar_t target[MAX_PATH] {};
        wchar_t args[128] {};
        QCOMPARE(link->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH), S_OK);
        QVERIFY(SUCCEEDED(link->GetArguments(args, 128)));
        QCOMPARE(QString::fromWCharArray(target).toLower(), m_stub.toLower());
        QCOMPARE(QString::fromWCharArray(args), u"--lan-send"_s);
        DWORD slFlags = 0;
        QVERIFY(SUCCEEDED(dataList->GetFlags(&slFlags)));
        QVERIFY2((slFlags & SLDF_FORCE_NO_LINKINFO) != 0,
            "LAN Send shortcut must set SLDF_FORCE_NO_LINKINFO to avoid LinkInfo/NetShareEnum stalls");

        // Verify the binary .lnk header (LinkFlags at offset 20) does not embed LinkInfo (bit 0x02).
        QFile raw(linkPath);
        QVERIFY(raw.open(QIODevice::ReadOnly));
        const QByteArray bytes = raw.read(24);
        raw.close();
        QCOMPARE(bytes.size(), 24);
        std::uint32_t linkFlags = 0;
        std::memcpy(&linkFlags, bytes.constData() + 20, sizeof(linkFlags));
        QVERIFY2((linkFlags & 0x00000002u) == 0, "Binary .lnk header must not set HasLinkInfo");

        // Repeated applyLanSendIn(true) must leave the existing shortcut untouched.
        WIN32_FILE_ATTRIBUTE_DATA before {};
        QVERIFY(::GetFileAttributesExW(linkWide.c_str(), GetFileExInfoStandard, &before));
        ws::shellmenu::applyLanSendIn(dir, true);
        WIN32_FILE_ATTRIBUTE_DATA after {};
        QVERIFY(::GetFileAttributesExW(linkWide.c_str(), GetFileExInfoStandard, &after));
        QCOMPARE(::CompareFileTime(&before.ftLastWriteTime, &after.ftLastWriteTime), 0);

        // Turning off removes our shortcut.
        ws::shellmenu::applyLanSendIn(dir, false);
        QVERIFY(!QFileInfo::exists(linkPath));

        // Another copy's shortcut stays when turned off.
        wchar_t system[MAX_PATH] {};
        QVERIFY(::GetSystemDirectoryW(system, MAX_PATH) > 0);
        const std::wstring otherTarget = std::wstring(system) + L"\\cmd.exe";
        Microsoft::WRL::ComPtr<IShellLinkW> otherLink;
        Microsoft::WRL::ComPtr<IPersistFile> otherFile;
        QVERIFY(SUCCEEDED(::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&otherLink))));
        QVERIFY(SUCCEEDED(otherLink->SetPath(otherTarget.c_str())));
        QVERIFY(SUCCEEDED(otherLink.As(&otherFile)));
        QVERIFY(SUCCEEDED(otherFile->Save(linkWide.c_str(), TRUE)));
        ws::shellmenu::applyLanSendIn(dir, false);
        QVERIFY(QFileInfo::exists(linkPath));
    }

private:
    QString m_stub;
    std::wstring m_scratch;
    HKEY m_root = nullptr;
    bool m_redirected = false;
};

QTEST_GUILESS_MAIN(ShellMenuTest)
#include "tst_shellmenu.moc"
