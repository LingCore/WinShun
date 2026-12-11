// The kind of file the preview names (fileTypeName), with types of the test's
// own registered for this user.
#include "platform/FileTypeName.h"

#include <QtTest>

#include <windows.h>
#include <objbase.h>

using namespace Qt::StringLiterals;

namespace {

bool setDefault(const QString& key, const QString& value)
{
    const QString full = u"Software\\Classes\\"_s + key;
    return ::RegSetKeyValueW(HKEY_CURRENT_USER, reinterpret_cast<const wchar_t*>(full.utf16()), nullptr, REG_SZ,
               value.utf16(), static_cast<DWORD>((value.size() + 1) * sizeof(char16_t)))
        == ERROR_SUCCESS;
}

void remove(const QString& key)
{
    const QString full = u"Software\\Classes\\"_s + key;
    ::RegDeleteTreeW(HKEY_CURRENT_USER, reinterpret_cast<const wchar_t*>(full.utf16()));
}

} // namespace

class TestFileTypeName : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QVERIFY(SUCCEEDED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
        const QString run = QString::number(::GetCurrentProcessId());
        m_leftBehind = u"wsleft"_s + run;
        m_leftBehindId = u"WinShunTest.gone."_s + run;
        m_registered = u"wshere"_s + run;
        m_registeredId = u"WinShunTest.here."_s + run;
        QVERIFY(setDefault(u'.' + m_leftBehind, m_leftBehindId)); // nothing under that name
        QVERIFY(setDefault(u'.' + m_registered, m_registeredId));
        QVERIFY(setDefault(m_registeredId, u"WinShun Test Document"_s));
    }

    void cleanupTestCase()
    {
        remove(u'.' + m_leftBehind);
        remove(u'.' + m_registered);
        remove(m_registeredId);
        ::CoUninitialize();
    }

    // A program removed leaves its type behind (WPS: .pptx still names
    // "wpp.pptx.6"), and Windows gives that code for the type's name.
    void aTypeLeftBehindIsNotShownByItsCode()
    {
        QCOMPARE(ws::fileTypeName(u"C:\\somewhere\\talk."_s + m_leftBehind, false),
            m_leftBehind.toUpper() + u" 文件"_s);
    }

    void aRegisteredTypeKeepsItsName()
    {
        QCOMPARE(ws::fileTypeName(u"C:\\somewhere\\talk."_s + m_registered, false), u"WinShun Test Document"_s);
    }

    // What Windows says for a kind nothing registered, and for a folder.
    void theRestIsAsWindowsSays()
    {
        const QString unknown = ws::fileTypeName(u"C:\\somewhere\\talk.wsnobody"_s, false);
        QVERIFY2(unknown.contains(u"WSNOBODY"_s), qUtf8Printable(unknown));
        QVERIFY(!ws::fileTypeName(u"C:\\somewhere\\folder."_s + m_leftBehind, true).contains(m_leftBehindId));
        QVERIFY(!ws::fileTypeName(u"C:\\some.where\\README"_s, false).isEmpty());
    }

private:
    QString m_leftBehind, m_leftBehindId, m_registered, m_registeredId;
};

QTEST_APPLESS_MAIN(TestFileTypeName)

#include "tst_filetypename.moc"
