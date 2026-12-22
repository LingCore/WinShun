#include "AutostartRun.h"
#include "platform/Shell.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>
#include <QUuid>

#include <ole2.h>
#include <taskschd.h>
#include <windows.h>
#include <wrl/client.h>

#include <array>
#include <string>

using namespace Qt::StringLiterals;
using Microsoft::WRL::ComPtr;
using namespace ws;

namespace {

struct ComInit {
    HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ~ComInit()
    {
        if (SUCCEEDED(hr))
            ::CoUninitialize();
    }
};

struct Bstr {
    BSTR value = nullptr;
    explicit Bstr(const wchar_t* s)
        : value(::SysAllocString(s))
    {
    }
    ~Bstr() { ::SysFreeString(value); }
    operator BSTR() const noexcept { return value; }
};

std::wstring selfExe()
{
    wchar_t path[MAX_PATH * 2] {};
    ::GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    return path;
}

bool writeRegString(const std::wstring& subKey, const std::wstring& name, const std::wstring& value)
{
    HKEY key = nullptr;
    if (::RegCreateKeyExW(HKEY_CURRENT_USER, subKey.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr)
        != ERROR_SUCCESS)
        return false;
    const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    const LONG rc = ::RegSetValueExW(key, name.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), bytes);
    ::RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

bool writeRegBinary(const std::wstring& subKey, const std::wstring& name, const unsigned char* data, DWORD size)
{
    HKEY key = nullptr;
    if (::RegCreateKeyExW(HKEY_CURRENT_USER, subKey.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr)
        != ERROR_SUCCESS)
        return false;
    const LONG rc = ::RegSetValueExW(key, name.c_str(), 0, REG_BINARY, data, size);
    ::RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

bool regValueExists(const std::wstring& subKey, const std::wstring& name)
{
    DWORD type = 0;
    return ::RegGetValueW(HKEY_CURRENT_USER, subKey.c_str(), name.c_str(), RRF_RT_ANY, &type, nullptr, nullptr)
        == ERROR_SUCCESS;
}

void deleteTaskQuietly(const std::wstring& taskName)
{
    const ComInit com;
    ComPtr<ITaskService> service;
    ComPtr<ITaskFolder> folder;
    VARIANT none {};
    if (SUCCEEDED(::CoCreateInstance(__uuidof(TaskScheduler), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&service)))
        && SUCCEEDED(service->Connect(none, none, none, none)) && SUCCEEDED(service->GetFolder(Bstr(L"\\"), &folder)))
        folder->DeleteTask(Bstr(taskName.c_str()), 0);
}

// Isolated Task Scheduler name and HKCU scratch tree; cleaned up on exit.
struct ScratchAutostart {
    std::wstring id;
    std::wstring rootKey;
    autostart::TestTarget target;

    explicit ScratchAutostart(const std::wstring& taskNameOverride = {})
    {
        id = QUuid::createUuid().toString(QUuid::Id128).toStdWString();
        rootKey = L"Software\\WinShunTest\\Autostart_" + id;
        target.taskName = taskNameOverride.empty() ? (L"WinShunTest_" + id) : taskNameOverride;
        target.runKey = rootKey + L"\\Run";
        target.approvedKey = rootKey + L"\\StartupApproved\\Run";
        target.runValue = L"WinShunTest";
        autostart::setTestTarget(target);
    }

    ~ScratchAutostart()
    {
        autostart::setTestTarget(std::nullopt);
        if (target.taskName.starts_with(L"WinShunTest_"))
            deleteTaskQuietly(target.taskName);
        ::RegDeleteTreeW(HKEY_CURRENT_USER, rootKey.c_str());
        ::RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\WinShunTest");
    }
};

} // namespace

class TestAutostart : public QObject {
    Q_OBJECT

private slots:
    void pureHelpers()
    {
        // Task path quote stripping
        QCOMPARE(autostart::stripTaskPathQuotes(L"\"C:\\Program Files\\WinShun\\WinShun.exe\""),
            std::wstring(L"C:\\Program Files\\WinShun\\WinShun.exe"));
        QCOMPARE(autostart::stripTaskPathQuotes(L"  C:\\WinShun\\WinShun.exe  "),
            std::wstring(L"C:\\WinShun\\WinShun.exe"));
        QCOMPARE(autostart::stripTaskPathQuotes(L""), std::wstring());

        // StartupApproved\Run binary flag rules (even = enabled, odd = disabled)
        const std::array<unsigned char, 12> enabled02 {0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        const std::array<unsigned char, 12> enabled06 {0x06, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        const std::array<unsigned char, 12> disabled03 {0x03, 0, 0, 0, 0x11, 0x22, 0x33, 0x44, 0, 0, 0, 0};
        const std::array<unsigned char, 12> disabled07 {0x07, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        const std::array<unsigned char, 12> disabled01 {0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        QVERIFY(autostart::startupApprovedEnabled(nullptr, 0));
        QVERIFY(autostart::startupApprovedEnabled(enabled02.data(), 0));
        QVERIFY(autostart::startupApprovedEnabled(enabled02.data(), enabled02.size()));
        QVERIFY(autostart::startupApprovedEnabled(enabled06.data(), enabled06.size()));
        QVERIFY(!autostart::startupApprovedEnabled(disabled03.data(), disabled03.size()));
        QVERIFY(!autostart::startupApprovedEnabled(disabled07.data(), disabled07.size()));
        QVERIFY(!autostart::startupApprovedEnabled(disabled01.data(), disabled01.size()));

        // Trigger UserId matching (empty = any user, SID, SAM, PC-rename mismatch)
        const std::wstring sid = L"S-1-5-21-100-200-300-1001";
        const std::wstring sam = L"NEWPC\\Alice";
        QVERIFY(autostart::triggerUserMatches(L"", sid, sam));
        QVERIFY(autostart::triggerUserMatches(L"  ", sid, sam));
        QVERIFY(autostart::triggerUserMatches(L"s-1-5-21-100-200-300-1001", sid, sam));
        QVERIFY(autostart::triggerUserMatches(L"newpc\\alice", sid, sam));
        QVERIFY(!autostart::triggerUserMatches(L"OLDPC\\Alice", sid, sam));
        QVERIFY(!autostart::triggerUserMatches(L"NEWPC\\Bob", sid, sam));

        // AppCompatFlags\Layers RUNASADMIN check
        QVERIFY(autostart::hasRunAsAdminLayer(L"~ RUNASADMIN"));
        QVERIFY(autostart::hasRunAsAdminLayer(L"~ HIGHDPIAWARE runasadmin"));
        QVERIFY(!autostart::hasRunAsAdminLayer(L"~ HIGHDPIAWARE"));
        QVERIFY(!autostart::hasRunAsAdminLayer(L"MYRUNASADMIN"));
        QVERIFY(!autostart::hasRunAsAdminLayer(L""));
    }

    // Disabling a task's LogonTrigger (while leaving the task itself Enabled)
    // must report autostart as OFF rather than falsely showing ON.
    void disabledLogonTriggerNotEnabled()
    {
        ScratchAutostart scratch;
        autostart::setEnabled(true);
        const QJsonObject created = autostart::diagnosticStatus();
        if (!created.value(u"task"_s).toObject().value(u"exists"_s).toBool())
            QSKIP("Task Scheduler refused registration in this environment");
        QVERIFY(autostart::isEnabled());

        // Disable the LogonTrigger directly while leaving the task Enabled.
        {
            const ComInit com;
            ComPtr<ITaskService> service;
            ComPtr<ITaskFolder> folder;
            ComPtr<IRegisteredTask> task;
            ComPtr<ITaskDefinition> def;
            ComPtr<ITriggerCollection> triggers;
            ComPtr<ITrigger> trigger;
            VARIANT none {};
            QVERIFY(SUCCEEDED(::CoCreateInstance(__uuidof(TaskScheduler), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&service))));
            QVERIFY(SUCCEEDED(service->Connect(none, none, none, none)));
            QVERIFY(SUCCEEDED(service->GetFolder(Bstr(L"\\"), &folder)));
            QVERIFY(SUCCEEDED(folder->GetTask(Bstr(scratch.target.taskName.c_str()), &task)));
            QVERIFY(SUCCEEDED(task->get_Definition(&def)));
            QVERIFY(SUCCEEDED(def->get_Triggers(&triggers)));
            QVERIFY(SUCCEEDED(triggers->get_Item(1, &trigger)));
            QVERIFY(SUCCEEDED(trigger->put_Enabled(VARIANT_FALSE)));
            ComPtr<IRegisteredTask> updated;
            QVERIFY(SUCCEEDED(folder->RegisterTaskDefinition(Bstr(scratch.target.taskName.c_str()), def.Get(),
                TASK_UPDATE, none, none, TASK_LOGON_INTERACTIVE_TOKEN, none, &updated)));
        }

        // Re-read without cache: task is still enabled, but trigger is disabled -> must be false.
        autostart::setTestTarget(scratch.target);
        QVERIFY(!autostart::isEnabled());
        const QJsonObject diag = autostart::diagnosticStatus();
        const QJsonObject taskObj = diag.value(u"task"_s).toObject();
        QVERIFY(taskObj.value(u"exists"_s).toBool());
        QVERIFY(taskObj.value(u"enabled"_s).toBool());
        QVERIFY(!taskObj.value(u"logon_trigger_enabled"_s).toBool());
        QVERIFY(!diag.value(u"enabled"_s).toBool());

        // Re-enabling restores an enabled logon trigger.
        autostart::setEnabled(true);
        QVERIFY(autostart::isEnabled());
        QVERIFY(autostart::diagnosticStatus().value(u"task"_s).toObject().value(u"logon_trigger_enabled"_s).toBool());
    }

    // A task with no logon trigger at all must not report autostart as ON.
    void missingLogonTriggerNotEnabled()
    {
        ScratchAutostart scratch;
        autostart::setEnabled(true);
        if (!autostart::diagnosticStatus().value(u"task"_s).toObject().value(u"exists"_s).toBool())
            QSKIP("Task Scheduler refused registration in this environment");

        {
            const ComInit com;
            ComPtr<ITaskService> service;
            ComPtr<ITaskFolder> folder;
            ComPtr<IRegisteredTask> task;
            ComPtr<ITaskDefinition> def;
            ComPtr<ITriggerCollection> triggers;
            VARIANT none {};
            QVERIFY(SUCCEEDED(::CoCreateInstance(__uuidof(TaskScheduler), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&service))));
            QVERIFY(SUCCEEDED(service->Connect(none, none, none, none)));
            QVERIFY(SUCCEEDED(service->GetFolder(Bstr(L"\\"), &folder)));
            QVERIFY(SUCCEEDED(folder->GetTask(Bstr(scratch.target.taskName.c_str()), &task)));
            QVERIFY(SUCCEEDED(task->get_Definition(&def)));
            QVERIFY(SUCCEEDED(def->get_Triggers(&triggers)));
            QVERIFY(SUCCEEDED(triggers->Clear()));
            ComPtr<IRegisteredTask> updated;
            QVERIFY(SUCCEEDED(folder->RegisterTaskDefinition(Bstr(scratch.target.taskName.c_str()), def.Get(),
                TASK_UPDATE, none, none, TASK_LOGON_INTERACTIVE_TOKEN, none, &updated)));
        }

        autostart::setTestTarget(scratch.target);
        QVERIFY(!autostart::isEnabled());
        QCOMPARE(autostart::diagnosticStatus().value(u"task"_s).toObject().value(u"logon_trigger_count"_s).toInt(), 0);
    }

    // StartupApproved\Run disabled entry must make Run-key autostart report OFF,
    // and re-enabling through the Run-key fallback must clear the block.
    void startupApprovedDisabledRunKey()
    {
        // Characters illegal in Task Scheduler names force writeTask() to fail
        // cleanly without creating a task, exercising the Run-key fallback.
        ScratchAutostart scratch(L"WinShunTest:Invalid*Name?");
        const std::wstring cmd = autostart::runCommand(selfExe());
        QVERIFY(writeRegString(scratch.target.runKey, scratch.target.runValue, cmd));

        // Disabled in StartupApproved\Run (first byte 0x03).
        const std::array<unsigned char, 12> disabled {0x03, 0, 0, 0, 0x10, 0x20, 0x30, 0x40, 0, 0, 0, 0};
        QVERIFY(writeRegBinary(scratch.target.approvedKey, scratch.target.runValue, disabled.data(),
            static_cast<DWORD>(disabled.size())));

        autostart::setTestTarget(scratch.target);
        QVERIFY(!autostart::isEnabled());
        const QJsonObject blockedDiag = autostart::diagnosticStatus();
        QVERIFY(!blockedDiag.value(u"enabled"_s).toBool());
        const QJsonObject runDiag = blockedDiag.value(u"run"_s).toObject();
        QVERIFY(runDiag.value(u"exists"_s).toBool());
        QVERIFY(runDiag.value(u"starts_this_copy"_s).toBool());
        QVERIFY(!runDiag.value(u"approved"_s).toBool());

        // Turning autostart ON via Run-key fallback clears StartupApproved\Run and enables it.
        autostart::setEnabled(true);
        QVERIFY(autostart::isEnabled());
        QVERIFY(!regValueExists(scratch.target.approvedKey, scratch.target.runValue));
        QCOMPARE(autostart::diagnosticStatus().value(u"mechanism"_s).toString(), u"run"_s);

        // Turning autostart OFF removes the Run value cleanly.
        autostart::setEnabled(false);
        QVERIFY(!autostart::isEnabled());
        QVERIFY(!regValueExists(scratch.target.runKey, scratch.target.runValue));
    }

    // Diagnostic status must never leak user names or full file paths.
    void diagnosticStatusHasNoPii()
    {
        ScratchAutostart scratch;
        autostart::setEnabled(true);
        const QByteArray json = QJsonDocument(autostart::diagnosticStatus()).toJson(QJsonDocument::Compact);
        const QByteArray user = qEnvironmentVariable("USERNAME").toUtf8();
        const QByteArray exe = QString::fromStdWString(selfExe()).toUtf8();
        if (user.size() >= 3)
            QVERIFY2(!json.toLower().contains(user.toLower()), json.constData());
        QVERIFY2(!json.toLower().contains(exe.toLower()), json.constData());
    }
};

QTEST_MAIN(TestAutostart)
#include "tst_autostart.moc"
