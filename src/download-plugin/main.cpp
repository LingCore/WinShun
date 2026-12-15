#include "BrowserBridge.h"
#include "BrowserSetup.h"
#include "DownloadTray.h"
#include "ProgressPopup.h"
#include "Transfer.h"
#include "Http.h"
#include <utility>
#include "../capture-plugin/Protocol.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <windows.h>
#include <dpapi.h>

#include <algorithm>
#include <cstdio>

using namespace Qt::StringLiterals;
using ws::captureplugin::Protocol;
using Object = QJsonObject;
using Array = QJsonArray;

namespace downloads {
namespace {

constexpr int maxJobs = 100;

QString bytes(qint64 value)
{
    static const QStringList units {u"B"_s, u"KiB"_s, u"MiB"_s, u"GiB"_s, u"TiB"_s};
    double number = double(value);
    int unit = 0;
    while (number >= 1024 && unit < units.size() - 1) {
        number /= 1024;
        ++unit;
    }
    return QString::number(number, 'f', unit > 0 && number < 100 ? 1 : 0) + u' ' + units[unit];
}

// Direct links can contain temporary credentials. Protect the entire queue
// for this Windows user and omit the link altogether on completion.
QByteArray protect(QByteArray input, bool encrypt)
{
    DATA_BLOB in {DWORD(input.size()), reinterpret_cast<BYTE*>(input.data())}, out {};
    const BOOL ok = encrypt ? CryptProtectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)
                            : CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out);
    if (!ok)
        return {};
    const QByteArray result(reinterpret_cast<const char*>(out.pbData), out.cbData);
    LocalFree(out.pbData);
    return result;
}

Object button(const QString& id, const QString& text, const QString& icon, bool primary = false)
{
    return {{u"type"_s, u"button"_s}, {u"id"_s, id}, {u"text"_s, text}, {u"icon"_s, icon},
        {u"variant"_s, primary ? u"primary"_s : u"default"_s}};
}

class Manager : public QObject {
public:
    Manager(Protocol& protocol, const Object& params) : rpc(protocol)
    {
        zh = params.value(u"locale"_s).toString() == u"zh";
        hostUi = params.value(u"capabilities"_s).toObject().value(u"hostUi"_s).toBool();
        look = params.value(u"appearance"_s).toObject().value(u"nativeLook"_s).toObject();
        popup.clicked = [this](ProgressPopup::Action action, const QString& id) {
            // Leave the native button's window procedure before mutating the queue.
            QTimer::singleShot(0, this, [this, action, id] { popupAction(action, id); });
        };
        tray.clicked = [this](DownloadTray::Action action) {
            QTimer::singleShot(0, this, [this, action] {
                switch (action) {
                case DownloadTray::Toggle:
                    if (popupHidden)
                        return restorePopup();
                    return popupAction(ProgressPopup::Hide, {});
                case DownloadTray::Manage: return show();
                case DownloadTray::History: return showHistory();
                case DownloadTray::PauseAll: return popupAction(ProgressPopup::PauseAll, {});
                case DownloadTray::ResumeAll: return popupAction(ProgressPopup::ResumeAll, {});
                }
            });
        };
        clock.start();
        popupTimer.setSingleShot(true);
        connect(&popupTimer, &QTimer::timeout, this, &Manager::refreshPopup);
        settings = params.value(u"settings"_s).toObject();
        const auto dir = params.value(u"dataDir"_s).toString();
        if (QDir::isAbsolutePath(dir) && QDir().mkpath(dir))
            queue = QDir(dir).filePath(u"downloads.dat"_s);
        loadProxy();
        load();
        browserTimeout.setSingleShot(true);
        connect(&browserTimeout, &QTimer::timeout, this, [this] { update(); });
        browser.onPing = [this] {
            const bool first = !browserTimeout.isActive();
            browserTimeout.start(300000);
            if (first) {
                update();
                if (setup.ready())
                    rememberIntro();
                if (setupOpen)
                    rpc.tool(u"ui_close"_s, {{u"id"_s, u"setup"_s}});
            }
        };
        configureBrowser();
        if (setup.ready() && hostUi && !QFileInfo::exists(guideMarker())) {
            QTimer::singleShot(1200, this, [this] {
                if (!setup.ready() || browserTimeout.isActive() || setupOpen || QFileInfo::exists(guideMarker()))
                    return;
                const auto store = setup.defaultStore();
                if (store.isEmpty()) {
                    showSetup();
                    return;
                }
                rpc.tool(u"open_url"_s, {{u"url"_s, store}}, [this](const QJsonValue&, const QString& reason) {
                    if (reason.isEmpty())
                        rememberIntro();
                    else if (setup.ready() && !browserTimeout.isActive())
                        showSetup();
                });
            });
        }
        connect(&rpc, &Protocol::requested, this, &Manager::request);
        connect(&rpc, &Protocol::notified, this, &Manager::event);
        connect(&rpc, &Protocol::closed, this, &Manager::shutdown);
        connect(&tick, &QTimer::timeout, this, [this] {
            for (auto* job : std::as_const(jobs))
                if (job->state == Transfer::Running)
                    job->sample();
            if (++ticks % 5 == 0)
                save();
            update();
        });
    }

    void update()
    {
        int running = 0, waiting = 0, failed = 0, done = 0;
        qint64 speed = 0;
        double fractions = 0;
        bool unknown = false;
        for (auto* job : std::as_const(jobs)) {
            if (job->state == Transfer::Running) {
                ++running;
                speed += job->speed;
                if (job->total > 0)
                    fractions += double(job->received) / double(job->total);
                else
                    unknown = true;
            }
            waiting += job->state == Transfer::Queued;
            failed += job->state == Transfer::Failed;
            done += job->state == Transfer::Done;
        }
        const int paused = int(jobs.size()) - running - waiting - done - failed;
        const QString summary = running
            ? (zh ? u"%1 个下载中 · %2/s · %3 个等待"_s : u"%1 active · %2/s · %3 queued"_s).arg(running).arg(bytes(speed)).arg(waiting)
            : (zh ? u"%1 个已完成 · %2 个已暂停 · %3 个失败"_s : u"%1 complete · %2 paused · %3 failed"_s).arg(done).arg(paused).arg(failed);
        const double progress = unknown || !running ? -1 : fractions / running;
        const QString status = !storageOk ? (zh ? u"无法读写任务记录"_s : u"Cannot read or save the queue"_s)
                                         : jobs.isEmpty() ? (zh ? u"暂无下载任务"_s : u"No downloads"_s) : summary;
        Object report {{u"text"_s, status}, {u"tone"_s, running ? u"busy"_s : failed || !storageOk ? u"error"_s : u"idle"_s},
            {u"actions"_s, Array {Object {{u"id"_s, u"manage"_s}, {u"title"_s, title()}},
                Object {{u"id"_s, u"setup"_s}, {u"title"_s, zh ? u"连接浏览器"_s : u"Connect browser"_s}}}}};
        if (!browserError.isEmpty()) {
            report.insert(u"text"_s, browserError);
            report.insert(u"tone"_s, u"error"_s);
        } else if (browser.active()) {
            report.insert(u"text"_s, status + u" · "_s + browserStatus());
        }
        if (progress >= 0)
            report.insert(u"progress"_s, progress);
        if (report != lastReport) {
            rpc.notify(u"winshun/status"_s, report);
            lastReport = report;
        }
        if (running && !tick.isActive())
            tick.start(1000);
        if (!running)
            tick.stop();
        refreshPopup();
        if (historyOpen) {
            const auto completed = rows(true);
            if (completed != lastHistory) {
                lastHistory = completed;
                rpc.tool(u"ui_update"_s, {{u"id"_s, u"history"_s}, {u"patch"_s, Object {
                    {u"completed"_s, Object {{u"items"_s, completed}}}}}});
            }
        }
        if (!visible)
            return;
        Object patch {
            {u"jobs"_s, Object {{u"items"_s, rows()}}},
            {u"summary"_s, Object {{u"text"_s, status}}},
            {u"bar"_s, Object {{u"value"_s, progress}, {u"visible"_s, running > 0}}},
            {u"showPopup"_s, Object {{u"disabled"_s, !popupHidden}}},
            {u"pauseAll"_s, Object {{u"disabled"_s, !running && !waiting}}},
            {u"resumeAll"_s, Object {{u"disabled"_s, !paused}}},
            {u"clear"_s, Object {{u"disabled"_s, !done}}}
        };
        rpc.tool(u"ui_update"_s, {{u"id"_s, u"main"_s}, {u"patch"_s, patch}});
    }

private:
    QString title() const { return zh ? u"下载管理"_s : u"Downloads"_s; }

    QString folder() const
    {
        const auto path = settings.value(u"folder"_s).toString().trimmed();
        return path.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::DownloadLocation) : QDir::fromNativeSeparators(path);
    }

    int limit(const QString& key, int fallback, int maximum) const
    {
        const int value = settings.value(key).toVariant().toInt();
        return value > 0 && value <= maximum ? value : fallback;
    }

    void load()
    {
        QFile file(queue);
        if (queue.isEmpty() || !file.exists()) {
            storageOk = !queue.isEmpty();
            return;
        }
        if (!file.open(QIODevice::ReadOnly) || file.size() > 8 * 1024 * 1024) {
            readable = storageOk = false;
            return;
        }
        const auto saved = QJsonDocument::fromJson(protect(file.readAll(), false));
        if (!saved.isArray() || saved.array().size() > maxJobs) {
            readable = storageOk = false;
            return;
        }
        for (const auto item : saved.array()) {
            auto* job = Transfer::restore(item.toObject(), this);
            if (!job || find(job->id)) {
                delete job;
                readable = storageOk = false;
                return;
            }
            watch(job);
        }
    }

    bool save()
    {
        if (!readable || queue.isEmpty())
            return false;
        Array records;
        for (auto* job : std::as_const(jobs))
            records.append(job->save());
        const QByteArray data = protect(QJsonDocument(records).toJson(QJsonDocument::Compact), true);
        QSaveFile file(queue);
        storageOk = !data.isEmpty() && file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
        return storageOk;
    }

    void watch(Transfer* job)
    {
        jobs.append(job);
        connect(job, &Transfer::changed, this, [this, job] {
            const bool done = job->state == Transfer::Done;
            if (!done || !popup.showing(job->id))
                rpc.notify(u"winshun/notify"_s, {{u"toast"_s, true},
                    {u"title"_s, done ? (zh ? u"下载完成"_s : u"Download complete"_s) : (zh ? u"下载失败"_s : u"Download failed"_s)},
                    {u"text"_s, done ? job->name : job->name + u" · "_s + job->error}});
            QTimer::singleShot(0, this, &Manager::schedule);
        });
    }

    Transfer* find(const QString& id) const
    {
        for (auto* job : jobs)
            if (job->id == id)
                return job;
        return nullptr;
    }

    void follow(Transfer* job)
    {
        if (!hostUi)
            return;
        // A new download starts a fresh group. Only an explicit restore
        // brings previously hidden paused rows back into the bulk controls.
        if (popupHidden) {
            popupRows.clear();
            popupHidden = false;
        }
        if (popupRows.isEmpty()) {
            for (const auto* current : std::as_const(jobs))
                if (current->state == Transfer::Running || current->state == Transfer::Queued)
                    popupRows.insert(current->id, {});
        }
        popupRows.insert(job->id, {});
    }

    void restorePopup()
    {
        if (popupHidden) {
            popupHidden = false;
            update();
        }
    }

    void refreshPopup()
    {
        using Popup = ProgressPopup;
        Popup::Model m;
        const auto now = clock.elapsed();
        qint64 next = 0;
        int active = 0, waiting = 0, paused = 0;
        qint64 speed = 0;
        qint64 received = 0;
        double total = 0;
        bool unknown = false;
        for (const auto* job : std::as_const(jobs)) {
            auto it = popupRows.find(job->id);
            if (it == popupRows.end())
                continue;
            const bool done = job->state == Transfer::Done;
            const bool failed = job->state == Transfer::Failed;
            if (done || failed) {
                if (!it->dismiss)
                    it->dismiss = now + (done ? 3000 : 7000);
                if (popupHidden || it->dismiss <= now) {
                    popupRows.erase(it);
                    continue;
                }
            } else {
                active += job->state == Transfer::Running;
                waiting += job->state == Transfer::Queued;
                paused += job->state == Transfer::Paused;
                if (job->state == Transfer::Running)
                    speed += job->speed;
                const auto size = job->total > 0 ? job->total : job->browserSize;
                unknown |= size <= 0;
                total += double(std::max<qint64>(0, size));
                received += job->received;
            }
            if (popupHidden)
                continue;
            if (done || it->confirm <= now)
                it->confirm = 0;
            for (auto deadline : {it->dismiss, it->confirm})
                if (deadline && (!next || deadline < next))
                    next = deadline;
            Popup::Row row;
            row.id = job->id;
            row.name = job->name;
            row.status = label(*job);
            row.detail = detail(*job, true);
            if (done)
                row.progress = 1;
            else if (job->total > 0)
                row.progress = double(job->received) / double(job->total);
            const auto action = done ? Popup::Reveal : failed || job->state == Transfer::Paused ? Popup::Resume : Popup::Pause;
            row.primary = {action, primary(*job).value(u"text"_s).toString(), job->id};
            if (!done) {
                row.cancel = it->confirm
                    ? Popup::Button {Popup::Confirm, zh ? u"确认取消"_s : u"Confirm"_s, job->id}
                    : Popup::Button {Popup::Cancel, zh ? u"取消"_s : u"Cancel"_s, job->id};
            }
            m.rows.append(std::move(row));
        }
        const int unfinished = active + waiting + paused;
        m.history = zh ? u"下载历史"_s : u"History"_s;
        if (unfinished) {
            QStringList counts;
            if (active)
                counts << (zh ? u"%1 个下载中"_s : u"%1 active"_s).arg(active);
            if (waiting)
                counts << (zh ? u"%1 个等待"_s : u"%1 queued"_s).arg(waiting);
            if (paused)
                counts << (zh ? u"%1 个已暂停"_s : u"%1 paused"_s).arg(paused);
            const QString progress = unknown ? bytes(received)
                : QString::number(std::min(100., 100. * double(received) / total), 'f', 1) + u'%';
            const auto tip = title() + u" · "_s + counts.join(u" · "_s)
                + u"\n"_s + progress + u" · "_s + bytes(speed) + u"/s"_s;
            const bool resume = !active && !waiting;
            const auto bulk = resume ? (zh ? u"全部继续"_s : u"Resume all"_s)
                                     : (zh ? u"全部暂停"_s : u"Pause all"_s);
            tray.display({tip, title(), m.history, bulk, resume});
            if (unfinished > 1)
                m.bulk = {resume ? Popup::ResumeAll : Popup::PauseAll, bulk, {}};
        } else {
            tray.hide();
            popupHidden = false;
        }
        if (popupHidden)
            return;
        if (next)
            popupTimer.start(int(next - now));
        else
            popupTimer.stop();
        if (m.rows.isEmpty())
            return popup.hide();
        m.title = active ? (zh ? u"下载中 %1"_s : u"Downloading %1"_s).arg(active) : title();
        if (waiting)
            m.title += (zh ? u" · 等待中 %1"_s : u" · %1 queued"_s).arg(waiting);
        m.hide = zh ? u"收起"_s : u"Hide"_s;
        popup.display(std::move(m), look);
    }

    void popupAction(ProgressPopup::Action action, const QString& id)
    {
        using Popup = ProgressPopup;
        if (action == Popup::Hide) {
            popupHidden = true;
            for (auto& row : popupRows)
                row.confirm = 0;
            popupTimer.stop();
            popup.hide();
            return update();
        }
        if (action == Popup::History)
            return showHistory();
        if (action == Popup::PauseAll || action == Popup::ResumeAll) {
            for (auto* job : std::as_const(jobs)) {
                if (!popupRows.contains(job->id))
                    continue;
                if (action == Popup::PauseAll && (job->state == Transfer::Running || job->state == Transfer::Queued))
                    job->pause();
                if (action == Popup::ResumeAll && job->state == Transfer::Paused)
                    job->state = Transfer::Queued;
                popupRows[job->id].confirm = 0;
            }
            return schedule();
        }
        auto* job = find(id);
        if (!job || !popupRows.contains(id))
            return;
        if (action == Popup::Reveal)
            return operate(job, u"reveal"_s);
        if (job->state == Transfer::Done)
            return;
        auto& confirm = popupRows[id].confirm;
        if (action == Popup::Pause || action == Popup::Resume) {
            confirm = 0;
            return operate(job, action == Popup::Pause ? u"pause"_s : u"resume"_s);
        }
        const auto now = clock.elapsed();
        if (action == Popup::Cancel) {
            confirm = now + 4000;
            return refreshPopup();
        }
        if (action != Popup::Confirm || confirm <= now || confirm - now > 4000 - int(GetDoubleClickTime()))
            return;
        confirm = 0;
        if (job->state == Transfer::Running)
            job->pause();
        removeJob(job);
        schedule();
    }

    void schedule()
    {
        int available = limit(u"parallel"_s, 2, 4);
        for (auto* job : std::as_const(jobs))
            available -= job->state == Transfer::Running;
        for (auto* job : std::as_const(jobs)) {
            if (available <= 0)
                break;
            if (job->state == Transfer::Queued) {
                job->start(limit(u"connections"_s, 32, 32), zh);
                --available;
            }
        }
        save();
        update();
        rpc.notify(u"winshun/refresh"_s);
    }

    QString guideMarker() const { return QFileInfo(queue).absolutePath() + u"/browser-intro-v1"_s; }

    void rememberIntro()
    {
        QFile marker(guideMarker());
        if (!marker.exists() && marker.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            marker.close();
    }

    QString browserStatus() const
    {
        if (!browserError.isEmpty())
            return browserError;
        if (!browser.active())
            return zh ? u"请在插件设置中开启「连接浏览器」"_s : u"Enable Connect browsers in plugin settings."_s;
        if (browserTimeout.isActive())
            return zh ? u"浏览器已连接"_s : u"Browser connected"_s;
        if (!setup.ready())
            return zh ? u"旧版配对中，清空旧版配对码可自动连接"_s : u"Clear the legacy code for automatic connection."_s;
        return zh ? u"等待浏览器扩展连接"_s : u"Waiting for browser extension"_s;
    }

    void configureBrowser()
    {
        // The host sends manifest defaults. Older hosts and isolated tests
        // without that setting retain the original manual-only behavior.
        const auto option = settings.value(u"browserIntegration"_s);
        auto code = settings.value(u"browserKey"_s).toString().trimmed();
        if (!option.isUndefined() && !option.toBool())
            code.clear();
        const bool automatic = option.toBool() && code.isEmpty();
        browserError.clear();
        if (automatic && !queue.isEmpty()) {
            browserError = setup.start(QFileInfo(queue).absolutePath(), zh);
            code = setup.code();
        } else {
            setup.stop();
        }
        if (previousCode != code)
            browserTimeout.stop();
        previousCode = code;
        const auto error = browser.configure(code, zh);
        if (!error.isEmpty()) {
            browserError = error;
            setup.stop();
        }
    }

    void showSetup()
    {
        if (!hostUi)
            return notice(browserStatus());
        configureBrowser();
        update();
        if (!setup.ready())
            return notice(browserStatus(), !browserError.isEmpty());
        setupOpen = true;
        rpc.tool(u"ui_open"_s, setup.guide(zh, browserStatus()), [this](const QJsonValue&, const QString& error) {
            if (!error.isEmpty()) {
                setupOpen = false;
                return notice(error);
            }
            rememberIntro();
        });
    }

    QString add(const QString& text, const QString& destination, qint64 browserSize = -2, bool video = false)
    {
        const auto link = parseLink(text);
        if (link.isEmpty())
            return zh ? u"请输入有效的 HTTP 或 HTTPS 下载链接"_s : u"Enter a valid HTTP or HTTPS link"_s;
        if (destination == QStandardPaths::writableLocation(QStandardPaths::DownloadLocation)
            && !destination.isEmpty() && !QFileInfo::exists(destination))
            QDir().mkdir(destination);
        if (!QDir::isAbsolutePath(destination) || !QFileInfo(destination).isDir())
            return zh ? u"请选择已有的保存文件夹"_s : u"Choose an existing folder"_s;
        for (const auto* job : std::as_const(jobs))
            if (job->url == link && QDir(job->folder) == QDir(destination))
                return zh ? u"此链接已在任务列表中"_s : u"This link is already in the queue"_s;
        if (jobs.size() >= maxJobs)
            return zh ? u"任务已达 100 个，请先清理记录"_s : u"100 tasks reached. Clear some history first."_s;
        auto* added = new Transfer(link, destination, this);
        added->browserSize = browserSize;
        added->video = video;
        watch(added);
        if (!save()) {
            delete jobs.takeLast();
            return zh ? u"无法保存任务，请检查插件数据目录"_s : u"Cannot save the queue in the plugin data folder"_s;
        }
        follow(added);
        schedule();
        return browserSize >= -1 && added->state == Transfer::Failed ? added->error : QString();
    }

    QString label(const Transfer& job) const
    {
        switch (job.state) {
        case Transfer::Done: return zh ? u"已完成"_s : u"Complete"_s;
        case Transfer::Paused: return zh ? u"已暂停"_s : u"Paused"_s;
        case Transfer::Queued: return zh ? u"等待中"_s : u"Queued"_s;
        case Transfer::Failed: return zh ? u"失败"_s : u"Failed"_s;
        case Transfer::Running:
            if (job.total > 0)
                return QString::number(100.0 * double(job.received) / double(job.total), 'f', 1) + u'%';
            return zh ? u"下载中"_s : u"Active"_s;
        }
        return {};
    }

    QString detail(const Transfer& job, bool compact = false) const
    {
        if (compact && job.state == Transfer::Queued && !job.received)
            return job.browserSize > 0 ? bytes(job.browserSize) + u" · "_s + job.url.host() : job.url.host();
        QString text = bytes(job.received);
        if (job.state == Transfer::Done)
            return text + u" · "_s + QDir::toNativeSeparators(job.folder);
        if (job.total > 0)
            text += u" / "_s + bytes(job.total);
        if (job.state == Transfer::Failed)
            return job.error + u" · "_s + text;
        if (job.state == Transfer::Running) {
            if (compact && job.total > 0)
                text = bytes(job.received) + u"/"_s + bytes(job.total);
            text += u" · %1/s"_s.arg(bytes(job.speed));
            text += (zh ? u" · %1 连接"_s : u" · %1 connections"_s).arg(job.connections());
            if (job.speed > 0 && job.total > job.received) {
                const auto seconds = 1 + (job.total - job.received - 1) / job.speed;
                text += (zh ? u" · 剩余 %1:%2"_s : u" · %1:%2 left"_s).arg(seconds / 60).arg(seconds % 60, 2, 10, u'0');
            }
        }
        if (job.state == Transfer::Paused && !job.resumable() && job.received)
            text += zh ? u" · 继续将从头下载"_s : u" · Will restart from zero"_s;
        return compact ? text : text + u" · "_s + job.url.host();
    }

    Object primary(const Transfer& job) const
    {
        if (job.state == Transfer::Done)
            return button(u"reveal"_s, zh ? u"打开所在目录"_s : u"Show in folder"_s, u"ph:folder-open"_s);
        if (job.state == Transfer::Failed)
            return button(u"resume"_s, zh ? u"重试"_s : u"Retry"_s, u"ph:arrow-clockwise"_s);
        if (job.state == Transfer::Paused)
            return button(u"resume"_s, zh ? u"继续"_s : u"Resume"_s, u"ph:play"_s);
        return button(u"pause"_s, zh ? u"暂停"_s : u"Pause"_s, u"ph:pause"_s);
    }

    Array rows(bool completedOnly = false) const
    {
        Array list;
        for (const auto* job : jobs) {
            if (completedOnly && job->state != Transfer::Done)
                continue;
            Array actions {primary(*job)};
            if (!completedOnly && job->state != Transfer::Running) {
                const bool confirm = removing == job->id;
                actions.append(Object {{u"id"_s, confirm ? u"confirm"_s : u"remove"_s},
                    {u"icon"_s, u"ph:trash"_s}, {u"danger"_s, confirm},
                    {u"text"_s, confirm ? (zh ? u"确认移除"_s : u"Confirm"_s) : QString()},
                    {u"tooltip"_s, job->state == Transfer::Done ? (zh ? u"移除记录，保留文件"_s : u"Forget, keeping file"_s)
                        : (zh ? u"移除任务及临时文件"_s : u"Remove task and partial file"_s)}});
            }
            list.insert(completedOnly ? 0 : list.size(), Object {{u"id"_s, job->id}, {u"title"_s, job->name}, {u"subtitle"_s, detail(*job)},
                {u"badge"_s, completedOnly ? QString() : label(*job)}, {u"badgeTone"_s, job->state == Transfer::Failed ? u"error"_s
                    : job->state == Transfer::Done ? u"ok"_s : job->state == Transfer::Running ? u"accent"_s : u"muted"_s},
                {u"icon"_s, job->state == Transfer::Done ? u"ph:check-circle"_s : u"ph:download-simple"_s}, {u"actions"_s, actions}});
        }
        return list;
    }

    void notice(const QString& text, bool error = true)
    {
        if (visible)
            rpc.tool(u"ui_update"_s, {{u"id"_s, u"main"_s},
                {u"notice"_s, Object {{u"text"_s, text}, {u"tone"_s, error ? u"error"_s : u"info"_s}}}});
        else
            rpc.notify(u"winshun/notify"_s, {{u"text"_s, text}});
    }

    void loadProxy()
    {
        if (queue.isEmpty())
            return;
        proxyPath = QFileInfo(queue).dir().filePath(u"proxy.dat"_s);
        QFile file(proxyPath);
        if (!file.exists())
            return;
        if (file.open(QIODevice::ReadOnly) && file.size() <= 256 * 1024) {
            auto saved = QJsonDocument::fromJson(protect(file.readAll(), false)).object();
            Proxy parsed;
            if (parsed.parse(saved, zh).isEmpty()) {
                proxyValues = saved;
                Proxy::current = parsed;
                return;
            }
        }
        Proxy::current.fallback = Proxy::Blocked;
    }

    void proxyMessage(const QString& text, bool error = true)
    {
        rpc.tool(u"ui_update"_s, {{u"id"_s, u"proxy"_s}, {u"notice"_s, Object {
            {u"text"_s, text}, {u"tone"_s, error ? u"error"_s : u"info"_s}}}});
    }

    void showProxy()
    {
        if (proxyOpen) {
            rpc.tool(u"ui_update"_s, {{u"id"_s, u"proxy"_s}, {u"activate"_s, true}});
            return;
        }
        auto input = [this](QString key, QString label, QString hint) {
            const bool secret = key == u"password";
            return Object {{u"type"_s, u"input"_s}, {u"id"_s, key}, {u"label"_s, label},
                {u"placeholder"_s, hint}, {u"password"_s, secret}, {u"fill"_s, true},
                {u"value"_s, secret ? QString() : proxyValues.value(key).toString()}};
        };
        auto choice = [this](QString key, QString label, QString fallback, Array options) {
            return Object {{u"type"_s, u"choice"_s}, {u"id"_s, key}, {u"label"_s, label},
                {u"options"_s, options}, {u"fill"_s, true}, {u"value"_s, proxyValues.value(key).toString(fallback)}};
        };
        auto row = [](Object first, Object second) {
            return Object {{u"type"_s, u"row"_s}, {u"children"_s, Array {first, second}}};
        };
        const auto optional = zh ? u"可选"_s : u"Optional"_s;
        const bool saved = !Proxy::current.password.isEmpty();
        Array body {
            row(choice(u"mode"_s, zh ? u"默认连接方式"_s : u"Default connection"_s, u"system"_s, {
                    Object {{u"value"_s, u"system"_s}, {u"title"_s, zh ? u"跟随系统代理"_s : u"System proxy"_s}},
                    Object {{u"value"_s, u"direct"_s}, {u"title"_s, zh ? u"直接连接"_s : u"Direct"_s}},
                    Object {{u"value"_s, u"proxy"_s}, {u"title"_s, zh ? u"使用代理"_s : u"Use proxy"_s}}}),
                choice(u"protocol"_s, zh ? u"代理协议"_s : u"Protocol"_s, u"http"_s, {
                    Object {{u"value"_s, u"http"_s}, {u"title"_s, u"HTTP"_s}},
                    Object {{u"value"_s, u"socks5"_s}, {u"title"_s, u"SOCKS5"_s}}})),
            row(input(u"host"_s, zh ? u"代理地址"_s : u"Proxy host"_s, u"127.0.0.1"_s),
                input(u"port"_s, zh ? u"端口"_s : u"Port"_s, u"7890"_s)),
            row(input(u"user"_s, zh ? u"用户名"_s : u"Username"_s, optional),
                input(u"password"_s, zh ? u"密码"_s : u"Password"_s,
                    saved ? (zh ? u"留空保留原密码"_s : u"Leave blank to keep"_s) : optional))};
        if (saved)
            body.append(Object {{u"type"_s, u"checkbox"_s}, {u"id"_s, u"forget"_s},
                {u"label"_s, zh ? u"清除已保存的密码"_s : u"Forget saved password"_s}});
        body.append(input(u"via"_s, zh ? u"使用代理的域名"_s : u"Proxied domains"_s, u"github.com, *.githubusercontent.com"_s));
        body.append(input(u"bypass"_s, zh ? u"直连域名"_s : u"Direct domains"_s, u"*.aliyuncs.com, localhost"_s));
        body.append(input(u"testUrl"_s, zh ? u"测试网址"_s : u"Test URL"_s, u"https://example.com/"_s));
        const Array buttons {
            button(u"test"_s, zh ? u"测试连接"_s : u"Test connection"_s, u"ph:globe"_s),
            button(u"save"_s, zh ? u"保存"_s : u"Save"_s, u"ph:check"_s, true)};
        proxyOpen = true;
        rpc.tool(u"ui_open"_s, {{u"id"_s, u"proxy"_s}, {u"title"_s, zh ? u"网络代理"_s : u"Network proxy"_s},
            {u"icon"_s, u"ph:globe"_s}, {u"width"_s, 560}, {u"height"_s, 600}, {u"minWidth"_s, 410},
            {u"body"_s, body}, {u"footer"_s, Object {{u"actions"_s, buttons}}}},
            [this](const QJsonValue&, const QString& reason) {
                if (!reason.isEmpty()) {
                    proxyOpen = false;
                    notice(reason);
                } else if (Proxy::current.fallback == Proxy::Blocked) {
                    proxyMessage(zh ? u"代理配置无法读取，请重新设置后保存"_s : u"Cannot read proxy settings. Configure and save again."_s);
                }
            });
    }

    void stopTest()
    {
        if (auto* test = std::exchange(proxyTest, nullptr)) {
            test->cancel();
            test->deleteLater();
        }
    }

    void proxyEvent(const Object& p)
    {
        const auto type = p.value(u"type"_s).toString();
        if (type == u"close") {
            stopTest();
            proxyOpen = false;
            return;
        }
        const auto id = p.value(u"id"_s).toString();
        if (type != u"click" || (id != u"test" && id != u"save"))
            return;
        stopTest();
        auto values = p.value(u"values"_s).toObject();
        const auto target = values.take(u"testUrl"_s).toString().trimmed();
        const bool forget = values.take(u"forget"_s).toBool();
        if (!forget && values.value(u"password"_s).toString().isEmpty() && !Proxy::current.password.isEmpty()) {
            for (const auto& key : {u"host"_s, u"port"_s, u"user"_s, u"protocol"_s}) {
                if (values.value(key) != proxyValues.value(key))
                    return proxyMessage(zh ? u"代理或用户名已更改，请重新输入密码或清除原密码"_s
                                           : u"Proxy or username changed. Re-enter or forget the saved password."_s);
            }
            values.insert(u"password"_s, Proxy::current.password);
        }
        Proxy next;
        const auto why = next.parse(values, zh);
        if (!why.isEmpty())
            return proxyMessage(why);
        if (id == u"test") {
            const auto url = parseLink(target.isEmpty() ? u"https://example.com/"_s : target);
            if (url.isEmpty())
                return proxyMessage(zh ? u"请输入 HTTP 或 HTTPS 测试网址"_s : u"Enter an HTTP or HTTPS test URL"_s);
            proxyTest = new Http(this, next);
            const auto start = clock.elapsed();
            connect(proxyTest, &Http::headers, this, [this, start](int status) {
                const auto route = proxyTest->routeName(zh);
                stopTest();
                if (status >= 200 && status < 300)
                    proxyMessage((zh ? u"%1 · 连接成功 %2 毫秒"_s : u"%1 · Connected in %2 ms"_s).arg(route).arg(clock.elapsed() - start), false);
                else
                    proxyMessage(route + u" · HTTP "_s + QString::number(status));
            });
            connect(proxyTest, &Http::finished, this, [this](DWORD) {
                const auto route = proxyTest->routeName(zh);
                stopTest();
                proxyMessage(route + (zh ? u" · 连接失败，请检查代理和测试网址"_s : u" · Failed. Check your proxy and URL."_s));
            });
            proxyMessage(zh ? u"正在测试连接…"_s : u"Testing connection…"_s, false);
            proxyTest->get(url, u"0-0"_s);
            return;
        }
        const auto encrypted = protect(QJsonDocument(values).toJson(QJsonDocument::Compact), true);
        QSaveFile file(proxyPath);
        if (proxyPath.isEmpty() || encrypted.isEmpty() || !file.open(QIODevice::WriteOnly)
            || file.write(encrypted) != encrypted.size() || !file.commit())
            return proxyMessage(zh ? u"无法保存代理设置"_s : u"Could not save proxy settings"_s);
        Proxy::current = next;
        proxyValues = values;
        proxyOpen = false;
        rpc.tool(u"ui_close"_s, {{u"id"_s, u"proxy"_s}});
        notice(zh ? u"代理设置已保存，新建和继续下载的任务将使用新设置"_s : u"Proxy saved for new and resumed downloads"_s, false);
    }

    void showHistory()
    {
        if (historyOpen) {
            rpc.tool(u"ui_update"_s, {{u"id"_s, u"history"_s}, {u"activate"_s, true}});
            return;
        }
        lastHistory = rows(true);
        historyOpen = true;
        const Object list {{u"type"_s, u"list"_s}, {u"id"_s, u"completed"_s}, {u"fill"_s, true},
            {u"searchable"_s, true}, {u"searchPlaceholder"_s, zh ? u"搜索文件名"_s : u"Search filenames"_s},
            {u"emptyText"_s, zh ? u"暂无下载记录"_s : u"No downloads yet"_s}, {u"items"_s, lastHistory}};
        rpc.tool(u"ui_open"_s, {{u"id"_s, u"history"_s}, {u"title"_s, zh ? u"下载历史"_s : u"Download history"_s},
            {u"icon"_s, u"ph:clock-counter-clockwise"_s}, {u"width"_s, 660}, {u"height"_s, 480},
            {u"minWidth"_s, 480}, {u"scrollable"_s, false}, {u"body"_s, Array {list}}},
            [this](const QJsonValue&, const QString& error) {
                if (!error.isEmpty()) {
                    historyOpen = false;
                    notice(error);
                }
            });
    }

    void show()
    {
        if (!hostUi) {
            notice(zh ? u"当前宿主不支持下载窗口"_s : u"The host does not support download windows"_s);
            return;
        }
        if (visible) {
            rpc.tool(u"ui_update"_s, {{u"id"_s, u"main"_s}, {u"activate"_s, true}});
            return;
        }
        const Array addRow {
            Object {{u"type"_s, u"input"_s}, {u"id"_s, u"url"_s}, {u"fill"_s, true}, {u"clearable"_s, true}, {u"maxLength"_s, 8192},
                {u"placeholder"_s, zh ? u"粘贴 HTTP 或 HTTPS 下载链接"_s : u"Paste an HTTP or HTTPS download link"_s}},
            button(u"add"_s, zh ? u"开始下载"_s : u"Download"_s, u"ph:download-simple"_s, true)};
        auto restore = button(u"showPopup"_s, zh ? u"显示浮窗"_s : u"Show popup"_s, u"ph:picture-in-picture"_s);
        restore.insert(u"disabled"_s, !popupHidden);
        const Array body {
            Object {{u"type"_s, u"row"_s}, {u"children"_s, addRow}},
            Object {{u"type"_s, u"folder"_s}, {u"id"_s, u"folder"_s}, {u"label"_s, zh ? u"保存到"_s : u"Save to"_s},
                {u"value"_s, QDir::toNativeSeparators(folder())}},
            Object {{u"type"_s, u"row"_s}, {u"children"_s, Array {
                Object {{u"type"_s, u"text"_s}, {u"id"_s, u"summary"_s}, {u"fill"_s, true}, {u"variant"_s, u"title"_s}},
                restore,
                button(u"history"_s, zh ? u"下载历史"_s : u"Download history"_s, u"ph:clock-counter-clockwise"_s),
                button(u"setup"_s, zh ? u"连接浏览器"_s : u"Connect browser"_s, u"ph:globe"_s)}}},
            Object {{u"type"_s, u"progress"_s}, {u"id"_s, u"bar"_s}, {u"tone"_s, u"busy"_s}, {u"visible"_s, false}},
            Object {{u"type"_s, u"list"_s}, {u"id"_s, u"jobs"_s}, {u"fill"_s, true}, {u"items"_s, rows()},
                {u"emptyText"_s, zh ? u"暂无任务，粘贴链接后按回车开始下载"_s : u"No tasks. Paste a link and press Enter to start."_s}}};
        const Array buttons {
            button(u"proxy"_s, zh ? u"网络代理"_s : u"Network proxy"_s, u"ph:globe"_s),
            button(u"pauseAll"_s, zh ? u"全部暂停"_s : u"Pause all"_s, u"ph:pause"_s),
            button(u"resumeAll"_s, zh ? u"全部继续"_s : u"Resume all"_s, u"ph:play"_s),
            button(u"clear"_s, zh ? u"清除已完成记录"_s : u"Clear completed"_s, u"ph:broom"_s)};
        visible = true;
        rpc.tool(u"ui_open"_s, {{u"id"_s, u"main"_s}, {u"title"_s, zh ? u"下载任务"_s : u"Download queue"_s}, {u"icon"_s, u"ph:download-simple"_s},
            {u"width"_s, 760}, {u"height"_s, 560}, {u"minWidth"_s, 600}, {u"minHeight"_s, 400}, {u"scrollable"_s, false},
            {u"focus"_s, u"url"_s}, {u"body"_s, body}, {u"footer"_s, Object {{u"actions"_s, buttons}}}},
            [this](const QJsonValue&, const QString& reason) {
                if (!reason.isEmpty()) {
                    visible = false;
                    notice(reason);
                } else {
                    update();
                }
            });
    }

    void removeJob(Transfer* job)
    {
        if (!job->discard())
            return notice(zh ? u"临时文件已变化或被占用，未移除"_s : u"Partial file changed or in use. Task kept."_s);
        if (removing == job->id)
            removing.clear();
        popupRows.remove(job->id);
        jobs.removeOne(job);
        delete job;
    }

    void operate(Transfer* job, const QString& action)
    {
        if (!job)
            return;
        if (action == u"reveal" && job->state == Transfer::Done) {
            rpc.tool(u"show_in_folder"_s, {{u"path"_s, QDir(job->folder).filePath(job->name)}},
                [this](const QJsonValue&, const QString& error) { if (!error.isEmpty()) notice(error); });
            return;
        }
        if (action == u"pause" && (job->state == Transfer::Running || job->state == Transfer::Queued))
            job->pause();
        else if (action == u"resume" && (job->state == Transfer::Paused || job->state == Transfer::Failed)) {
            job->state = Transfer::Queued;
            follow(job);
        } else if (action == u"remove" && job->state != Transfer::Running && job->state != Transfer::Done) {
            removing = job->id;
            notice(zh ? u"再次确认会移除任务和临时文件"_s : u"Confirm to remove this task and its partial file"_s, false);
            update();
            return;
        } else if ((action == u"confirm" && removing == job->id) || (action == u"remove" && job->state == Transfer::Done)) {
            removeJob(job);
        } else {
            return;
        }
        removing.clear();
        schedule();
    }

    void event(const QString& method, const Object& p)
    {
        if (method == u"settingsChanged") {
            settings = p.value(u"settings"_s).toObject();
            configureBrowser();
            schedule();
            return;
        }
        if (method == u"appearance") {
            zh = p.value(u"locale"_s).toString() == u"zh";
            look = p.value(u"nativeLook"_s).toObject();
            refreshPopup();
        }
        if (method == u"ui/event" && p.value(u"windowId"_s).toString() == u"proxy")
            return proxyEvent(p);
        if (method == u"ui/event" && p.value(u"windowId"_s).toString() == u"history") {
            const auto type = p.value(u"type"_s).toString();
            if (type == u"close") {
                historyOpen = false;
                lastHistory = {};
            } else if (type == u"activate" || type == u"itemAction" || type == u"rowAction") {
                operate(find(p.value(u"item"_s).toObject().value(u"id"_s).toString()), u"reveal"_s);
            }
            return;
        }
        if (method == u"ui/event" && p.value(u"windowId"_s).toString() == u"setup") {
            if (p.value(u"type"_s).toString() == u"close")
                setupOpen = false;
            return;
        }
        if (method != u"ui/event" || p.value(u"windowId"_s).toString() != u"main")
            return;
        const auto type = p.value(u"type"_s).toString();
        const auto id = p.value(u"id"_s).toString();
        if (type == u"close") {
            visible = false;
            removing.clear();
        } else if (type == u"itemAction" || type == u"rowAction" || type == u"activate") {
            auto* job = find(p.value(u"item"_s).toObject().value(u"id"_s).toString());
            if (job)
                operate(job, type == u"activate" ? primary(*job).value(u"id"_s).toString() : p.value(u"action"_s).toString());
        } else if ((type == u"submit" && id == u"url") || (type == u"click" && id == u"add")) {
            const auto values = p.value(u"values"_s).toObject();
            const auto why = add(values.value(u"url"_s).toString(), QDir::fromNativeSeparators(values.value(u"folder"_s).toString(folder())));
            if (!why.isEmpty())
                return notice(why);
            rpc.tool(u"ui_update"_s, {{u"id"_s, u"main"_s}, {u"values"_s, Object {{u"url"_s, QString()}}}, {u"focus"_s, u"url"_s}});
        } else if (type == u"click" && id == u"showPopup") {
            restorePopup();
        } else if (type == u"click" && id == u"history") {
            showHistory();
        } else if (type == u"click" && id == u"proxy") {
            showProxy();
        } else if (type == u"click" && id == u"setup") {
            showSetup();
        } else if (type == u"click") {
            for (int i = int(jobs.size()) - 1; i >= 0; --i) {
                auto* job = jobs[i];
                if (id == u"pauseAll" && (job->state == Transfer::Running || job->state == Transfer::Queued))
                    job->pause();
                if (id == u"resumeAll" && job->state == Transfer::Paused) {
                    job->state = Transfer::Queued;
                    follow(job);
                }
                if (id == u"clear" && job->state == Transfer::Done) {
                    popupRows.remove(job->id);
                    delete jobs.takeAt(i);
                }
            }
            removing.clear();
            schedule();
        }
    }

    Object query(const Object& p) const
    {
        const auto text = p.value(u"text"_s).toString().trimmed();
        const auto link = parseLink(text);
        const bool interactive = p.value(u"source"_s).toString() != u"command";
        Array items;
        if (!text.isEmpty()) {
            const bool valid = !link.isEmpty();
            items.append(Object {{u"id"_s, u"add"_s}, {u"valid"_s, valid}, {u"icon"_s, u"ph:download-simple"_s},
                {u"title"_s, valid ? (zh ? u"下载 "_s : u"Download "_s) + fileName(link)
                                    : (zh ? u"请输入有效的 HTTP 或 HTTPS 链接"_s : u"Enter a valid HTTP or HTTPS link"_s)},
                {u"subtitle"_s, interactive && valid ? QDir::toNativeSeparators(folder()) : QString()}});
        }
        items.append(Object {{u"id"_s, u"manage"_s}, {u"title"_s, title()}, {u"favorite"_s, true}, {u"icon"_s, u"ph:queue"_s},
            {u"subtitle"_s, zh ? u"新建下载，查看进度和历史记录"_s : u"New download, progress and history"_s}});
        if (interactive && text.isEmpty()) {
            for (auto* job : jobs) {
                if (items.size() >= p.value(u"limit"_s).toInt(200))
                    break;
                const auto act = primary(*job);
                items.append(Object {{u"id"_s, job->id}, {u"title"_s, job->name},
                    {u"subtitle"_s, label(*job) + u" · "_s + detail(*job)}, {u"icon"_s, act.value(u"icon"_s)},
                    {u"actions"_s, Array {Object {{u"id"_s, act.value(u"id"_s)}, {u"title"_s, act.value(u"text"_s)}}}}});
            }
        }
        return {{u"items"_s, items}, {u"rerun"_s, interactive && text.isEmpty() && tick.isActive() ? 1 : 0}};
    }

    void request(const QJsonValue& id, const QString& method, const Object& p)
    {
        if (method == u"query")
            return rpc.respond(id, query(p));
        if (method == u"shutdown") {
            shutdown();
            return rpc.respond(id, Object {});
        }
        if (method != u"action")
            return rpc.respondError(id, -32601, u"Unknown method"_s);
        const auto item = p.value(u"item"_s).toObject().value(u"id"_s).toString();
        const auto action = p.value(u"action"_s).toString();
        QString why;
        if (item == u"add") {
            why = add(p.value(u"text"_s).toString(), folder());
        } else if (item == u"manage" || (p.value(u"trigger"_s) == u"status"_s && action == u"manage")) {
            show();
        } else if (p.value(u"trigger"_s) == u"status"_s && action == u"setup") {
            showSetup();
        } else if (p.value(u"trigger"_s) == u"status"_s && action == u"extension") {
            const auto path = QDir(QCoreApplication::applicationDirPath()).filePath(u"browser/manifest.json"_s);
            rpc.tool(u"show_in_folder"_s, {{u"path"_s, path}},
                [this](const QJsonValue&, const QString& error) { if (!error.isEmpty()) notice(error); });
        } else if (action == u"resume" || action == u"pause" || action == u"reveal") {
            operate(find(item), action);
        }
        Array effects;
        if (!why.isEmpty())
            effects.append(Object {{u"type"_s, u"notify"_s}, {u"text"_s, why}});
        effects.append(Object {{u"type"_s, why.isEmpty() ? u"hide"_s : u"keep"_s}});
        rpc.respond(id, Object {{u"effects"_s, effects}});
    }

    void shutdown()
    {
        if (tick.isActive()) {
            for (auto* job : std::as_const(jobs))
                if (job->state == Transfer::Running)
                    job->pause();
            save();
        }
        QCoreApplication::quit();
    }

    Protocol& rpc;
    Object settings, lastReport;
    bool zh = true, hostUi = false, visible = false, readable = true, storageOk = true;
    bool proxyOpen = false;
    Http* proxyTest = nullptr;
    QString proxyPath;
    Object proxyValues;
    QString queue, removing;
    QList<Transfer*> jobs;
    QTimer tick;
    int ticks = 0;
    QString browserError, previousCode;
    BrowserSetup setup;
    QTimer browserTimeout;
    bool setupOpen = false;
    bool historyOpen = false;
    Array lastHistory;
    Object look;
    ProgressPopup popup;
    DownloadTray tray;
    struct PopupState { qint64 dismiss = 0, confirm = 0; };
    QHash<QString, PopupState> popupRows;
    bool popupHidden = false;
    QElapsedTimer clock;
    QTimer popupTimer;
    BrowserBridge browser {[this](const QString& url, qint64 size, bool video) {
        return add(url, folder(), size, video);
    }};
};

} // namespace
} // namespace downloads

int main(int argc, char** argv)
{
    qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& text) {
        std::fprintf(stderr, "%s\n", qUtf8Printable(text));
    });
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    QCoreApplication app(argc, argv);
    QByteArray pending;
    const auto first = Protocol::readFirst(&pending);
    if (!first || first->value(u"method"_s).toString() != u"initialize")
        return 2;
    Protocol protocol(pending);
    downloads::Manager manager(protocol, first->value(u"params"_s).toObject());
    protocol.respond(first->value(u"id"_s), Object {{u"protocolVersion"_s, u"1"_s}, {u"name"_s, u"winshun.download"_s}});
    manager.update();
    return app.exec();
}
