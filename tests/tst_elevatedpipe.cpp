// Who may open the pipe of an elevated plugin runner.
#include "runner/Sandbox.h"

#include <QtTest>

#include <windows.h>
#include <sddl.h>

using namespace ws::plugin;

class TestElevatedPipe : public QObject
{
    Q_OBJECT

private slots:
    // An account elevated without being an administrator (website 9af88c2d,
    // "管理员组 absent"): its runner could not open the pipe made for it, and
    // the screenshot plugin was off after three waits of 15 s. This test's
    // token has the group for denying only, so to Windows it is one of those;
    // the label at its own level stands for the account's.
    void elevatedPipeLetsItsUserIn()
    {
        const auto opens = [](std::wstring sddl, bool atOwnLevel) {
            if (atOwnLevel)
                sddl.replace(sddl.find(L";;;HI)"), 6, L";;;ME)");
            PSECURITY_DESCRIPTOR descriptor = nullptr;
            // An owner and a group, which AccessCheck wants; and the rights a
            // pipe gets for GA, which it does not map in a descriptor.
            for (size_t at = 0; (at = sddl.find(L";GA;", at)) != std::wstring::npos;)
                sddl.replace(at, 4, L";FA;");
            const std::wstring full = L"O:SYG:SY" + sddl;
            if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(full.c_str(), SDDL_REVISION_1, &descriptor, nullptr))
                return -1;
            HANDLE own = nullptr, token = nullptr;
            ::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &own);
            ::DuplicateToken(own, SecurityIdentification, &token);
            GENERIC_MAPPING mapping {FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
            DWORD wanted = GENERIC_READ | GENERIC_WRITE;
            ::MapGenericMask(&wanted, &mapping);
            PRIVILEGE_SET privileges {};
            DWORD size = sizeof privileges, granted = 0;
            BOOL allowed = FALSE;
            const BOOL asked = ::AccessCheck(descriptor, token, wanted, &mapping, &privileges, &size, &granted, &allowed);
            ::CloseHandle(token);
            ::CloseHandle(own);
            ::LocalFree(descriptor);
            return asked ? int(allowed) : -1;
        };
        HANDLE token = nullptr;
        QVERIFY(::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token));
        BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
        DWORD got = 0;
        LPWSTR text = nullptr;
        const bool read = ::GetTokenInformation(token, TokenUser, user, sizeof user, &got)
            && ::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(user)->User.Sid, &text);
        ::CloseHandle(token);
        QVERIFY(read);
        const std::wstring sid = text;
        ::LocalFree(text);
        QVERIFY(sandbox::elevatedPipeSddl("enabled", sid).find(sid) == std::wstring::npos); // administrators alone, as before
        if (sandbox::administratorsGroup(::GetCurrentProcessToken()) == "enabled")
            QSKIP("the rest asks as a user who is no administrator");
        QCOMPARE(opens(sandbox::elevatedPipeSddl("enabled", sid), true), 0); // what that account was up against
        QCOMPARE(opens(sandbox::elevatedPipeSddl("absent", sid), true), 1);
        QCOMPARE(opens(sandbox::elevatedPipeSddl("absent", sid), false), 0); // and still nothing with normal rights
    }
};

QTEST_APPLESS_MAIN(TestElevatedPipe)
#include "tst_elevatedpipe.moc"
