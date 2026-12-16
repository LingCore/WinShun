#pragma once

#include <QCoreApplication>
#include <QDebug>
#include <QProcess>
#include <QScopeGuard>
#include <QString>

#include <windows.h>

#include <string>

// Tests that really copy and paste do it on a window station nobody sees, whose clipboard is another one than the
// user's: the program runs itself again there. An administrator gets a new station; others have one per logon, shared,
// so there the tests take turns.
namespace ws::test {

inline constexpr auto kStationVariable = "WINSHUN_TEST_STATION";

inline QString stationName(HWINSTA station)
{
    wchar_t name[256] {};
    DWORD size = 0;
    return ::GetUserObjectInformationW(station, UOI_NAME, name, sizeof name, &size) ? QString::fromWCharArray(name) : QString();
}

// Not the one with the user's desktop and clipboard.
inline bool isPrivate(HWINSTA station)
{
    USEROBJECTFLAGS flags {};
    DWORD size = 0;
    return station && stationName(station).compare(QLatin1StringView("WinSta0"), Qt::CaseInsensitive) != 0
        && ::GetUserObjectInformationW(station, UOI_FLAGS, &flags, sizeof flags, &size) && !(flags.dwFlags & WSF_VISIBLE);
}

inline void emptyPrivateClipboard()
{
    if (isPrivate(::GetProcessWindowStation()) && ::OpenClipboard(nullptr)) {
        ::EmptyClipboard();
        ::CloseClipboard();
    }
}

// First thing in main(). In the run on the private station: -1, `isolated` true and an empty clipboard; so too without a
// station to be had, `isolated` false. Otherwise the exit code of the run there.
inline int runOnPrivateClipboard(int argc, char** argv, bool* isolated)
{
    *isolated = false;
    if (const QString given = qEnvironmentVariable(kStationVariable); !given.isEmpty()) {
        const HWINSTA station = ::GetProcessWindowStation();
        *isolated = isPrivate(station) && stationName(station) == given;
        emptyPrivateClipboard();
        return -1;
    }
    const HWINSTA users = ::GetProcessWindowStation();
    const QString wanted = QStringLiteral("WinShunTest-%1").arg(::GetCurrentProcessId());
    HWINSTA station = ::CreateWindowStationW(qUtf16Printable(wanted), CWF_CREATE_ONLY, WINSTA_ALL_ACCESS, nullptr);
    if (!station)
        station = ::CreateWindowStationW(nullptr, 0, WINSTA_ALL_ACCESS, nullptr);
    const QString name = stationName(station);
    const HANDLE turn = ::CreateMutexW(nullptr, FALSE, qUtf16Printable(QStringLiteral("Local\\WinShun.PrivateClipboard.") + name));
    const DWORD waited = turn ? ::WaitForSingleObject(turn, 60'000) : WAIT_FAILED;
    const bool mine = waited == WAIT_OBJECT_0 || waited == WAIT_ABANDONED;
    const QString desktopName = QStringLiteral("test-%1").arg(::GetCurrentProcessId());
    HDESK desktop = nullptr;
    if (mine && isPrivate(station) && ::SetProcessWindowStation(station)) {
        desktop = ::CreateDesktopW(qUtf16Printable(desktopName), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        ::SetProcessWindowStation(users);
    }
    const auto close = qScopeGuard([&] {
        if (desktop)
            ::CloseDesktop(desktop);
        if (station)
            ::CloseWindowStation(station);
        if (mine)
            ::ReleaseMutex(turn);
        if (turn)
            ::CloseHandle(turn);
    });
    if (!desktop)
        qWarning() << "No private clipboard, Windows error" << ::GetLastError();

    // The run there starts on that desktop: changing a thread's that Qt has is too late.
    QCoreApplication runner(argc, argv);
    QProcess run;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QString::fromLatin1(kStationVariable), desktop ? name : QStringLiteral("none"));
    run.setProcessEnvironment(environment);
    run.setProcessChannelMode(QProcess::ForwardedChannels);
    std::wstring where = (name + u'\\' + desktopName).toStdWString();
    if (desktop) {
        run.setCreateProcessArgumentsModifier(
            [&](QProcess::CreateProcessArguments* arguments) { arguments->startupInfo->lpDesktop = where.data(); });
    }
    run.start(QCoreApplication::applicationFilePath(), QCoreApplication::arguments().mid(1));
    if (!run.waitForStarted(5000) || !run.waitForFinished(240'000) || run.exitStatus() != QProcess::NormalExit) {
        qCritical() << "The run on the private clipboard:" << run.errorString() << Qt::hex << static_cast<unsigned>(run.exitCode());
        return 2;
    }
    return run.exitCode();
}

} // namespace ws::test
