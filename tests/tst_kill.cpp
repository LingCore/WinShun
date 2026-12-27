// winshun.kill's processes (src/kill-plugin/Processes, GitHub #517), built
// in again: which are listed for the words typed, what a row says of a
// process, and ending one or a whole tree. Only processes this test starts
// itself are ended (ping.exe, cmd.exe waiting on one; no window), each in a
// job that ends whatever is left when the test does. Nothing of Windows'
// own is ended: of those, it only asks whether one could be.

#include "Processes.h"

#include <QTest>

#include <windows.h>

#include <tlhelp32.h>

#include <memory>
#include <string_view>

namespace {

struct HandleCloser {
    void operator()(HANDLE h) const
    {
        if (h)
            ::CloseHandle(h);
    }
};
using Handle = std::unique_ptr<void, HandleCloser>;

// A program of the test's, started in `job` (ended with it), no window.
struct Child {
    Handle process;
    unsigned long pid = 0;
};
Child start(HANDLE job, const std::wstring& commandLine)
{
    std::wstring line = commandLine;
    STARTUPINFOW si {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi {};
    if (!::CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi))
        return {};
    Handle thread(pi.hThread);
    Child child {Handle(pi.hProcess), pi.dwProcessId};
    if (!::AssignProcessToJobObject(job, pi.hProcess)) {
        ::TerminateProcess(pi.hProcess, 1);
        return {};
    }
    ::ResumeThread(pi.hThread);
    return child;
}

Handle killOnCloseJob()
{
    Handle job(::CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !::SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof limits))
        return {};
    return job;
}

std::wstring system32(const wchar_t* program)
{
    wchar_t dir[MAX_PATH] {};
    ::GetSystemDirectoryW(dir, MAX_PATH);
    return L"\"" + std::wstring(dir) + L"\\" + program + L"\"";
}

// A child of `parent` running `exe`, 0 when none (cmd.exe has conhost.exe too).
unsigned long childOf(unsigned long parent, std::wstring_view exe)
{
    Handle snap(::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W e {};
    e.dwSize = sizeof e;
    for (BOOL ok = ::Process32FirstW(snap.get(), &e); ok; ok = ::Process32NextW(snap.get(), &e)) {
        if (e.th32ParentProcessID == parent && ::CompareStringOrdinal(e.szExeFile, -1, exe.data(), static_cast<int>(exe.size()), TRUE) == CSTR_EQUAL)
            return e.th32ProcessID;
    }
    return 0;
}

bool gone(unsigned long pid, int ms = 3000)
{
    Handle h(::OpenProcess(SYNCHRONIZE, FALSE, pid));
    return !h || ::WaitForSingleObject(h.get(), ms) == WAIT_OBJECT_0;
}

std::vector<unsigned long> pids(const std::vector<kill::Process>& list)
{
    std::vector<unsigned long> out;
    for (const kill::Process& p : list)
        out.push_back(p.pid);
    return out;
}

} // namespace

class TstKill : public QObject {
    Q_OBJECT

private slots:
    void picksByNamePidAndMoreWords()
    {
        const std::vector<kill::Process> all {{0, L"Idle", 8}, {4, L"System", 1 << 20}, {10, L"notepad", 5 << 20}, {11, L"Notepad2", 10 << 20},
            {12, L"chrome", 50 << 20}, {13, L"svchost", 30 << 20}, {99, L"tst_kill", 1}};
        using Pids = std::vector<unsigned long>;
        QCOMPARE(pids(kill::pick(all, L"note", false, 30, 99, nullptr)), (Pids {11, 10})); // the biggest first
        QCOMPARE(pids(kill::pick(all, L"  NOTE ", false, 30, 99, nullptr)), (Pids {11, 10}));
        QCOMPARE(pids(kill::pick(all, L"12", false, 30, 99, nullptr)), (Pids {12})); // a number is a PID
        QCOMPARE(pids(kill::pick(all, L"99", false, 30, 99, nullptr)), Pids {}); // never itself
        QCOMPARE(pids(kill::pick(all, L"0", false, 30, 99, nullptr)), Pids {});
        QCOMPARE(pids(kill::pick(all, L"4294967300", false, 30, 99, nullptr)), Pids {});
        QCOMPARE(pids(kill::pick(all, L"svc", false, 30, 99, nullptr)), (Pids {13})); // typed: Windows' own too

        // Its window's title or its program's description: asked for only
        // where the name does not have the words.
        std::vector<unsigned long> asked;
        const auto more = [&](unsigned long pid) {
            asked.push_back(pid);
            return pid == 10 ? std::wstring(L"无标题 - 记事本\nNotepad") : pid == 12 ? std::wstring(L"Google Chrome") : std::wstring();
        };
        QCOMPARE(pids(kill::pick(all, L"记事本", false, 30, 99, more)), (Pids {10}));
        asked.clear();
        QCOMPARE(pids(kill::pick(all, L"chrome", false, 30, 99, more)), (Pids {12}));
        QVERIFY(std::find(asked.begin(), asked.end(), 12u) == asked.end());
        QVERIFY(std::find(asked.begin(), asked.end(), 99u) == asked.end());
        QCOMPARE(pids(kill::pick(all, L"google", false, 30, 99, more)), (Pids {12}));
        int reads = 0;
        const auto first = kill::pick(all, L"shared description", false, 1, 99, [&](unsigned long) {
            ++reads;
            return std::wstring(L"shared description");
        });
        QCOMPARE(first.size(), std::size_t(1));
        QCOMPARE(reads, 1);
    }

    void nothingTypedLeavesOutWindowsOwnUnlessAsked()
    {
        const std::vector<kill::Process> all {{4, L"System", 1 << 20}, {10, L"notepad", 5 << 20}, {12, L"chrome", 50 << 20},
            {13, L"svchost", 30 << 20}, {14, L"CSRSS", 2 << 20}};
        using Pids = std::vector<unsigned long>;
        QCOMPARE(pids(kill::pick(all, L"", false, 30, 99, nullptr)), (Pids {12, 10}));
        QCOMPARE(pids(kill::pick(all, L"", true, 30, 99, nullptr)), (Pids {12, 13, 10, 14, 4}));
        QCOMPARE(pids(kill::pick(all, L"", true, 2, 99, nullptr)), (Pids {12, 13}));
        QVERIFY(kill::isSystemName(L"svchost"));
        QVERIFY(kill::isSystemName(L"Memory Compression"));
        QVERIFY(!kill::isSystemName(L"svchost2"));
        QCOMPARE(kill::lower(L"ABC记事本Ä"), std::wstring(L"abc记事本ä"));
    }

    void snapshotHasEveryProcessWithItsMemory()
    {
        const std::vector<kill::Process> all = kill::snapshot();
        QVERIFY(all.size() > 10);
        const auto self = std::find_if(all.begin(), all.end(), [](const kill::Process& p) { return p.pid == ::GetCurrentProcessId(); });
        QVERIFY(self != all.end());
        QCOMPARE(self->name, std::wstring(L"tst_kill")); // ".exe" taken off
        QVERIFY(self->workingSet > 0);
        QVERIFY(std::any_of(all.begin(), all.end(), [](const kill::Process& p) { return p.pid == 4 && p.name == L"System"; }));
    }

    void factsOfAProcessOfOursAndOfWindows()
    {
        const Handle job = killOnCloseJob();
        QVERIFY(job);
        const Child ping = start(job.get(), system32(L"PING.EXE") + L" -n 30 127.0.0.1");
        QVERIFY(ping.pid);
        const kill::Facts facts = kill::factsOf(ping.pid);
        QVERIFY2(QString::fromStdWString(facts.path).endsWith(u"\\PING.EXE", Qt::CaseInsensitive), qPrintable(QString::fromStdWString(facts.path)));
        QVERIFY(facts.started != 0);
        QCOMPARE(facts.reach, kill::Reach::Endable);
        QVERIFY(!kill::descriptionOf(facts.path).empty()); // "TCP/IP Ping Command", in Windows' language
        QVERIFY(kill::descriptionOf(L"C:\\no\\such\\program.exe").empty());
        // System: asked only whether it could be ended (it cannot, from anywhere).
        QVERIFY(kill::factsOf(4).reach != kill::Reach::Endable);
    }

    void endsOneOfOurs()
    {
        const Handle job = killOnCloseJob();
        const Child ping = start(job.get(), system32(L"PING.EXE") + L" -n 30 127.0.0.1");
        QVERIFY(ping.pid);
        const std::uint64_t started = kill::factsOf(ping.pid).started;

        // Started at another time: another process with its PID now, not ended.
        QCOMPARE(kill::end(ping.pid, started + 1, false).outcome, kill::Outcome::Gone);
        QCOMPARE(::WaitForSingleObject(ping.process.get(), 0), static_cast<DWORD>(WAIT_TIMEOUT));

        const kill::Ending ended = kill::end(ping.pid, started, false);
        QCOMPARE(ended.outcome, kill::Outcome::Ended);
        QCOMPARE(::WaitForSingleObject(ping.process.get(), 0), static_cast<DWORD>(WAIT_OBJECT_0));
        QCOMPARE(kill::end(ping.pid, started, false).outcome, kill::Outcome::Gone); // again: already gone
        QCOMPARE(kill::end(0xFFFFFFFCu, 0, false).outcome, kill::Outcome::Gone); // no such process
    }

    void endsATreeOfOurs()
    {
        const Handle job = killOnCloseJob();
        const Child shell = start(job.get(), system32(L"cmd.exe") + L" /d /c \"" + system32(L"PING.EXE") + L" -n 30 127.0.0.1 >nul\"");
        QVERIFY(shell.pid);
        unsigned long ping = 0;
        QVERIFY(QTest::qWaitFor([&] { return (ping = childOf(shell.pid, L"PING.EXE")) != 0; }, 5000));
        const kill::Ending ended = kill::end(shell.pid, kill::factsOf(shell.pid).started, true);
        QCOMPARE(ended.outcome, kill::Outcome::Ended);
        QCOMPARE(ended.childrenLeft, 0);
        QVERIFY(gone(shell.pid));
        QVERIFY(gone(ping));
    }

    void errorTextIsWindowsOwn()
    {
        QVERIFY(!kill::errorText(ERROR_ACCESS_DENIED).empty());
        QVERIFY(kill::errorText(ERROR_ACCESS_DENIED).back() != L'.');
        QCOMPARE(kill::errorText(0x7FFFFFF0u), std::wstring(L"error 2147483632"));
    }
};

QTEST_GUILESS_MAIN(TstKill)
#include "tst_kill.moc"
