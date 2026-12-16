#pragma once

#include "Win32Util.h"

#include <QElapsedTimer>
#include <QCoreApplication>
#include <QJsonObject>
#include <QObject>
#include <QTemporaryDir>
#include <QTimer>
#include <QStringList>

#include <functional>
#include <string>
#include <vector>

namespace ws {

class Favorites;
struct Settings;

// An elevated launcher cannot receive Explorer's OLE drops. Keep only the
// pie and its input listener in a process with the desktop user's token.
// It is started again whenever it is not running: once the desktop shell is
// there (an elevated autostart at logon comes first), and after it exits.
class DropPieHelper : public QObject {
    Q_DECLARE_TR_FUNCTIONS(DropPieHelper)
public:
    // A notification; `retry`, when given, is what clicking it does.
    using Notify = std::function<void(const QString& title, const QString& text, std::function<void()> retry)>;
    DropPieHelper(Favorites* favorites, Notify notify, QObject* parent = nullptr);
    ~DropPieHelper() override;
    void update(const Settings& settings);
    void retry(); // now, not at the next try: the shell is back (TaskbarCreated), or 重试
    // 对选中的文件弹出 (GitHub #687) while Win顺 runs as administrator: the pie
    // is the helper's, at `at` for `files`, so the move or copy is done with
    // the user's own rights; no files puts it away. False: it is not up.
    bool pick(POINT at, const std::vector<std::wstring>& files);
    bool picking() const; // its pie is up for files picked
    // The helper's word that another program has the pie's key: shown only
    // when this says so (once ever, App::keyTakenFirstTime).
    void setKeyTakenGate(std::function<bool()> gate) { m_keyTakenGate = std::move(gate); }
    QJsonObject state() const;
    // Where the helper and this hand each other files (its favorites'
    // snapshot, 收藏's request, its log): for the checks (PreviewDropPie.cpp).
    QString profilePath() const { return m_profile.path(); }
private:
    enum class Failure { Start, Exit, NoAnswer };
    bool snapshot();
    void start();
    void poll();
    void relayLog();
    void failed(Failure kind, const QString& detail, unsigned long code);
    Favorites* m_favorites;
    Notify m_notify;
    std::function<bool()> m_keyTakenGate;
    QTemporaryDir m_profile;
    win32::UniqueHandle m_process;
    QTimer m_poll; // while it runs
    QTimer m_retry; // the next start
    QElapsedTimer m_starting;
    qint64 m_shellSince = 0; // when the desktop shell started (ms since the epoch)
    qint64 m_logRead = 0; // of helper.log, relayed so far
    int m_relayed = 0; // lines, for the diagnostics
    int m_failures = 0; // in a row
    int m_noShell = 0; // WINSHUN_TEST_PIE_NO_SHELL: lookups still to fail
    QString m_failure; // the last one, for the log and the diagnostics
    bool m_ready = false;
    bool m_reported = false; // this run of failures shown
};

int runDropPieHelper(const QStringList& arguments);

} // namespace ws
