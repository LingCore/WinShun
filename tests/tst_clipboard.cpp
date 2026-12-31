#include "../src/app/CopySound.h"
#include "ClipMisread.h"
#include "ClipStore.h"
#include "LinkPage.h"
#include "SecretText.h"

#include <QDir>
#include <QFile>
#include <QDateTime>
#include <QFileInfo>
#include <QThread>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>

using namespace ws;
using namespace Qt::StringLiterals;

namespace {

constexpr qint64 kDay = 24ll * 60 * 60 * 1000;
constexpr qint64 kStart = 1'790'000'000'000; // some time in 2026

ClipCapture text(const QString& s, const QString& source = u"记事本"_s)
{
    ClipCapture c;
    c.kind = kindOfText(s);
    c.text = s;
    c.source = source;
    return c;
}

QStringList texts(const ClipStore& store, const std::vector<int>& rows)
{
    QStringList list;
    for (const int row : rows)
        list.append(store.clips()[static_cast<std::size_t>(row)].text);
    return list;
}

// A database file's size and its pages, for messages.
QString fileState(const QString& file)
{
    QString state = QString::number(QFileInfo(file).size()) + u" bytes"_s;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(u"QSQLITE"_s, u"probe"_s);
        db.setDatabaseName(file);
        if (db.open()) {
            QSqlQuery query(db);
            for (const QString pragma : {u"auto_vacuum"_s, u"freelist_count"_s, u"page_count"_s}) {
                if (query.exec(u"PRAGMA "_s + pragma) && query.next())
                    state += u", "_s + pragma + u" "_s + query.value(0).toString();
            }
        }
    }
    QSqlDatabase::removeDatabase(u"probe"_s);
    return state;
}

QStringList texts(const ClipStore& store)
{
    QStringList list;
    for (const Clip& c : store.clips())
        list.append(c.text);
    return list;
}

} // namespace

class ClipboardTest : public QObject {
    Q_OBJECT

private slots:
    // 复制提示音: heard for a copy the user just made, once for one written
    // twice, never for a program writing the clipboard with nobody there.
    void copySoundIsForTheUsersOwnCopies()
    {
        using namespace std::chrono_literals;
        ws::CopySound sound;
        const ws::CopySound::Clock::time_point start = ws::CopySound::Clock::now();
        QVERIFY(sound.due(20ms, start));
        QVERIFY(!sound.due(20ms, start + 100ms)); // the same copy written again
        QVERIFY(sound.due(20ms, start + 400ms));
        QVERIFY(!sound.due(6s, start + 10s)); // nobody at the keyboard or mouse
        QVERIFY(sound.due(4s, start + 10s)); // and it did not count as heard
    }

    void closedHistoryReleasesMemoryAndKeepsPendingWrites()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString folder = dir.filePath(u"history"_s);
        ClipStore store(folder);
        QVERIFY(!store.isOpen());
        store.flush();
        store.close();
        QVERIFY(!QFileInfo::exists(folder)); // disabled startup creates no database or folders
        QVERIFY(store.open(kStart));
        const qint64 entry = store.add(text(u"关闭再开启，内容还在"_s), kStart);
        const qint64 group = store.addGroup(u"保留的分组"_s);
        store.setGroup(std::span(&entry, 1), group);
        store.setValue(u"preview"_s, u"open"_s);
        ClipCapture picture;
        picture.kind = ClipKind::Image;
        picture.imageData = QByteArray("\x89PNG-pending", 12);
        picture.hash = "screenshot";
        picture.width = 12;
        picture.height = 8;
        picture.screenshot = true;
        picture.project = "editable-project";
        const qint64 image = store.add(picture, kStart + 1);
        QVERIFY(store.imagePending(image));
        store.close(); // drains the queued PNG and project before the connection is released
        QVERIFY(!store.isOpen());
        QVERIFY(store.clips().empty());
        QVERIFY(store.groups().empty());
        QVERIFY(!store.imagePending(image));
        QVERIFY(QFileInfo::exists(store.imagePath(image)));
        QVERIFY(store.open(kStart + 2));
        QCOMPARE(store.clips().size(), std::size_t(2));
        QVERIFY(store.clip(entry));
        QCOMPARE(store.clip(entry)->group, group);
        QCOMPARE(store.group(group)->name, u"保留的分组"_s);
        QCOMPARE(store.value(u"preview"_s), u"open"_s);
        QCOMPARE(store.project(image), picture.project);
        QVERIFY(store.clip(image)->screenshot);
        QFile file(store.imagePath(image));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), picture.imageData);
        QVERIFY(store.add(text(u"新记录"_s), kStart + 3) > image);
        store.close();
        store.close(); // retiring an already closed history is harmless
    }

    void globalQuickPasteEntries()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        QCOMPARE(store.quickPasteEntry(1, false), 0);
        std::vector<qint64> ids;
        for (int i = 0; i < 12; ++i)
            ids.push_back(store.add(text(QString::number(i)), kStart + i));
        QCOMPARE(store.quickPasteEntry(0, false), 0);
        QCOMPARE(store.quickPasteEntry(10, false), 0);
        QCOMPARE(store.quickPasteEntry(1, false), ids[11]);
        QCOMPARE(store.quickPasteEntry(9, false), ids[3]);
        store.setGroup(std::span(&ids[0], 1), ClipStore::kPinned);
        QCOMPARE(store.quickPasteEntry(1, true), ids[0]);
        QCOMPARE(store.quickPasteEntry(2, true), ids[11]);
        QCOMPARE(store.quickPasteEntry(1, false), ids[11]);
        store.setHidden({{ids[11], store.clip(ids[11])->used}});
        QCOMPARE(store.quickPasteEntry(2, true), ids[10]);
        store.remove(std::span(&ids[10], 1));
        QCOMPARE(store.quickPasteEntry(2, true), ids[9]);
        store.touch(ids[1], kStart + 50);
        QCOMPARE(store.quickPasteEntry(1, false), ids[1]);
        QCOMPARE(store.quickPasteEntry(1, true), ids[0]);
        QCOMPARE(store.quickPasteEntry(2, true), ids[1]);
    }

    void kinds()
    {
        QCOMPARE(kindOfText(u"会议改到周三"_s), ClipKind::Text);
        QCOMPARE(kindOfText(u"https://github.com/LingCore/WinShun"_s), ClipKind::Link);
        QCOMPARE(kindOfText(u"  www.example.com/a?b=1 \n"_s), ClipKind::Link);
        QCOMPARE(kindOfText(u"see https://example.com"_s), ClipKind::Text);
        QCOMPARE(kindOfText(u"C:\\Users\\young\\年度报告.docx"_s), ClipKind::Path);
        QCOMPARE(kindOfText(u"\"C:\\Program Files\\WinShun\\WinShun.exe\""_s), ClipKind::Path); // "Copy as path"
        QCOMPARE(kindOfText(u"\\\\nas\\share\\a.txt\r\nD:/b.txt"_s), ClipKind::Path);
        QCOMPARE(kindOfText(u"C:\\a\nnot a path"_s), ClipKind::Text);
        QCOMPARE(kindOfText(u"C:"_s), ClipKind::Text);

        Clip path;
        path.kind = ClipKind::Path;
        path.text = u"\"C:/a b/c.txt\"\r\nD:\\d.txt"_s;
        QCOMPARE(path.files(), (QStringList {u"C:\\a b\\c.txt"_s, u"D:\\d.txt"_s}));
    }

    void pasteKeepsPlaceWhenAsked() // GitHub #122
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        const qint64 a = store.add(text(u"甲"_s), kStart);
        const qint64 b = store.add(text(u"乙"_s), kStart + 1);
        const qint64 c = store.add(text(u"丙"_s), kStart + 2);
        QVERIFY(!store.keepsPlaceOnPaste()); // off: today's behaviour
        store.touch(a, kStart + 3);
        QCOMPARE(texts(store), (QStringList {u"甲"_s, u"丙"_s, u"乙"_s}));

        store.setKeepsPlaceOnPaste(true);
        store.touch(b, kStart + 4); // pasted from the middle: stays
        store.touch(c, kStart + 5);
        QCOMPARE(texts(store), (QStringList {u"甲"_s, u"丙"_s, u"乙"_s}));
        QCOMPARE(store.clip(b)->used, kStart + 1);
        // Pinned or grouped entries too; copying the content again is a new copy.
        store.setGroup(std::span(&b, 1), ClipStore::kPinned);
        store.touch(b, kStart + 6);
        QCOMPARE(texts(store), (QStringList {u"甲"_s, u"丙"_s, u"乙"_s}));
        QCOMPARE(store.add(text(u"乙"_s), kStart + 7), b);
        QCOMPARE(texts(store), (QStringList {u"乙"_s, u"甲"_s, u"丙"_s}));

        // Pasted is set either way; `used` only when the entry moves.
        QCOMPARE(store.clip(b)->pasted, kStart + 6);
        QCOMPARE(store.clip(c)->pasted, kStart + 5);
        QCOMPARE(store.clip(a)->pasted, kStart + 3);
        QCOMPARE(store.clip(c)->used, kStart + 2);

        // The same order after a restart (the list is sorted by `used`).
        store.touch(a, kStart + 8);
        store.close();
        QVERIFY(store.open(kStart + 9));
        QCOMPARE(texts(store), (QStringList {u"乙"_s, u"甲"_s, u"丙"_s}));
        QCOMPARE(store.clip(a)->pasted, kStart + 8);
        QCOMPARE(store.clip(c)->pasted, kStart + 5);
        QCOMPARE(store.clip(c)->used, kStart + 2);
        store.setKeepsPlaceOnPaste(false);
        store.touch(c, kStart + 10);
        QCOMPARE(texts(store), (QStringList {u"丙"_s, u"乙"_s, u"甲"_s}));
        QCOMPARE(store.clip(c)->pasted, kStart + 10);
        QCOMPARE(store.clip(c)->used, kStart + 10);
    }

    // Expiry goes by the later of the last copy and the last paste; the count
    // limit still keeps the first ones listed.
    void pastedEntriesDoNotExpire()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        store.setKeepsPlaceOnPaste(true);
        const qint64 old = store.add(text(u"旧"_s), kStart);
        const qint64 stale = store.add(text(u"更旧"_s), kStart);
        store.setLimits({100, 30}, kStart + 20 * kDay); // both are 20 days old
        QVERIFY(store.clip(old) && store.clip(stale));
        store.touch(old, kStart + 35 * kDay); // pasted every few weeks, never copied again
        const qint64 fresh = store.add(text(u"新"_s), kStart + 39 * kDay);
        store.setLimits({100, 30}, kStart + 40 * kDay);
        QVERIFY(store.clip(old));
        QVERIFY(!store.clip(stale));
        QVERIFY(store.clip(fresh));
        QCOMPARE(store.clip(old)->used, kStart); // still where it was, as old as ever
        QCOMPARE(texts(store).first(), u"新"_s);
        // Past 30 days since the paste too: gone, kept or not.
        store.setLimits({100, 30}, kStart + 66 * kDay);
        QVERIFY(!store.clip(old));
        // The count limit counts in list order, whatever was pasted.
        store.setLimits({2, 0}, kStart + 67 * kDay);
        const qint64 other = store.add(text(u"又一条"_s), kStart + 66 * kDay);
        store.touch(fresh, kStart + 67 * kDay); // pasted last, but listed second
        store.setLimits({1, 0}, kStart + 67 * kDay);
        QVERIFY(store.clip(other));
        QVERIFY(!store.clip(fresh));
    }

    // A history from before `pasted`: the column is added, nothing is lost;
    // an older Win顺 opening the upgraded file still reads it.
    void pastedColumnAddedToAnOldHistory()
    {
        QTemporaryDir dir;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            QVERIFY(store.add(text(u"旧记录"_s), kStart) > 0);
        }
        const auto sql = [&](const QString& statement) {
            bool ok = false;
            {
                QSqlDatabase db = QSqlDatabase::addDatabase(u"QSQLITE"_s, u"old3"_s);
                db.setDatabaseName(dir.filePath(u"clipboard.db"_s));
                ok = db.open() && QSqlQuery(db).exec(statement);
                db.close();
            }
            QSqlDatabase::removeDatabase(u"old3"_s);
            return ok;
        };
        QVERIFY(sql(u"ALTER TABLE clips DROP COLUMN pasted"_s)); // as a file from before
        qint64 id = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart + 1));
            QCOMPARE(store.clips().size(), std::size_t(1));
            id = store.clips().front().id;
            QCOMPARE(store.clip(id)->pasted, qint64(0));
            store.touch(id, kStart + 2);
        }
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart + 3));
            QCOMPARE(store.clip(id)->pasted, kStart + 2);
        }
        // What an older version does with the file: its own columns, no `pasted`.
        QVERIFY(sql(u"INSERT INTO clips (id, kind, text, hash, created, used) VALUES (99, 0, 'x', 'h', %1, %1)"_s.arg(kStart + 3)));
        QVERIFY(sql(u"UPDATE clips SET used = %1 WHERE id = 99"_s.arg(kStart + 3)));
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart + 4));
        QVERIFY(store.clip(99));
        QCOMPARE(store.clip(99)->pasted, qint64(0));
    }

    void addMovesCopiesToTheTop()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        const qint64 a = store.add(text(u"甲"_s), kStart);
        const qint64 b = store.add(text(u"乙"_s), kStart + 1);
        QVERIFY(a > 0 && b > a);
        QCOMPARE(texts(store), (QStringList {u"乙"_s, u"甲"_s}));
        // The same text again: no new entry, moved up, from where it came this time.
        QCOMPARE(store.add(text(u"甲"_s, u"微信"_s), kStart + 2), a);
        QCOMPARE(texts(store), (QStringList {u"甲"_s, u"乙"_s}));
        QCOMPARE(store.clips().front().source, u"微信"_s);
        QCOMPARE(store.clips().front().created, kStart);
        store.touch(b, kStart + 3);
        QCOMPARE(texts(store), (QStringList {u"乙"_s, u"甲"_s}));
        // A path as text and the same file copied in Explorer are two things.
        ClipCapture file;
        file.kind = ClipKind::Files;
        file.text = u"C:\\x.txt"_s;
        QVERIFY(store.add(text(u"C:\\x.txt"_s), kStart + 4) != store.add(file, kStart + 5));
        QCOMPARE(store.clips().size(), std::size_t(4));

        // On the clipboard when the history started: a listed entry stays
        // where it is, with its times; one not listed yet is added.
        ClipCapture already = text(u"甲"_s, u"微信"_s);
        already.initial = true;
        QCOMPARE(store.add(already, kStart + 6), a);
        QCOMPARE(store.clips().back().text, u"甲"_s);
        QCOMPARE(store.clips().back().used, kStart + 2);
        ClipCapture fresh = text(u"丙"_s);
        fresh.initial = true;
        QVERIFY(store.add(fresh, kStart + 7) > 0);
        QCOMPARE(store.clips().front().text, u"丙"_s);
    }

    // 保留重复项 (Ditto's "allow duplicates"): copied again, a new entry on
    // top, the newest one too; only what is written again within kSameCopyMs
    // of it is the same copy.
    void duplicatesKeptWhenAsked()
    {
        constexpr qint64 kSame = ClipStore::kSameCopyMs;
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        QVERIFY(!store.keepsDuplicates()); // off: today's behaviour
        store.setKeepsDuplicates(true);
        const qint64 a = store.add(text(u"甲"_s), kStart);
        const qint64 b = store.add(text(u"乙"_s), kStart + 1);
        // A program writing the clipboard twice (or Ctrl+C twice in a hurry): one entry, its time and source new.
        QCOMPARE(store.add(text(u"乙"_s, u"微信"_s), kStart + 2), b);
        QCOMPARE(store.clips().size(), std::size_t(2));
        QCOMPARE(store.clip(b)->used, kStart + 2);
        QCOMPARE(store.clip(b)->source, u"微信"_s);
        // ... each write counted from the one before it, up to the last moment.
        QCOMPARE(store.add(text(u"乙"_s), kStart + 1 + kSame), b);
        QCOMPARE(store.clips().size(), std::size_t(2));
        // An older one copied again: a new entry on top, the old one where it was.
        qint64 now = kStart + 2 * kSame;
        const qint64 again = store.add(text(u"甲"_s), now);
        QVERIFY(again > b);
        QCOMPARE(texts(store), (QStringList {u"甲"_s, u"乙"_s, u"甲"_s}));
        QCOMPARE(store.clip(a)->used, kStart);
        QCOMPARE(store.clip(again)->created, now);
        // The newest one copied again, twice running: entries of their own too.
        const qint64 running = store.add(text(u"甲"_s), now += kSame);
        QVERIFY(running > again);
        QVERIFY(store.add(text(u"甲"_s), now += 60'000) > running);
        QCOMPARE(texts(store), (QStringList {u"甲"_s, u"甲"_s, u"甲"_s, u"乙"_s, u"甲"_s}));
        QCOMPARE(store.clip(again)->used, kStart + 2 * kSame);
        // The clock set back: no telling how long ago, a copy of its own.
        const qint64 newest = store.clips().front().id;
        QVERIFY(store.add(text(u"甲"_s), now - 1) != newest);
        QCOMPARE(store.clips().size(), std::size_t(6));
        // An old one in a group stays in it; the copy is a new entry in none.
        store.setGroup(std::span(&b, 1), ClipStore::kPinned);
        const qint64 copy = store.add(text(u"乙"_s), now += kSame);
        QVERIFY(copy != b);
        QCOMPARE(store.clip(copy)->group, qint64(0));
        QCOMPARE(store.clip(b)->group, ClipStore::kPinned);
        // What was on the clipboard as the history started is not a copy: no new entry.
        ClipCapture already = text(u"甲"_s);
        already.initial = true;
        const qint64 firstListed = store.clips()[1].id; // of those that are 甲
        QCOMPARE(store.add(already, now += kSame), firstListed);
        QCOMPARE(store.clips().size(), std::size_t(7));
        // Pasting from the history is not a copy either: the entry moves, none is added.
        store.touch(a, now += kSame);
        QCOMPARE(store.clips().size(), std::size_t(7));
        QCOMPARE(store.clips().front().id, a);
        // ... what the paste itself sets off is still that one,
        QCOMPARE(store.add(text(u"甲"_s), now + 1), a);
        QCOMPARE(store.clips().size(), std::size_t(7));
        // ... and copying it after is a copy like any other, though the
        // paste moved it to the top (粘贴后保持位置 off) ...
        const qint64 afterPaste = store.add(text(u"甲"_s), now += kSame + 1);
        QVERIFY(afterPaste != a);
        QCOMPARE(store.clips().size(), std::size_t(8));
        // ... as it is when the paste left it where it was.
        store.setKeepsPlaceOnPaste(true);
        store.touch(afterPaste, now += kSame);
        QVERIFY(store.add(text(u"甲"_s), now += kSame) != afterPaste);
        QCOMPARE(store.clips().size(), std::size_t(9));
        store.setKeepsPlaceOnPaste(false);
        // Its words changed to another entry's: allowed while duplicates are kept.
        QCOMPARE(store.setText(copy, u"甲"_s), ClipStore::TextChange::Changed);
        store.setKeepsDuplicates(false);
        QCOMPARE(store.setText(copy, u"乙"_s), ClipStore::TextChange::Duplicate);
        // Off again: a copy moves the first entry it matches up, however long after.
        QCOMPARE(store.add(text(u"乙"_s), now += kSame), b);
        QCOMPARE(store.clips().front().id, b);
        QCOMPARE(store.add(text(u"乙"_s), now += 60'000), b);
        // All of them kept on disk as entries of their own.
        store.close();
        QVERIFY(store.open(now + 1));
        QCOMPARE(store.clips().size(), std::size_t(9));
    }

    // Texts differing only in the last two characters are never deduplicated,
    // even when an earlier entry is pinned, masked and noted (#782); exact
    // duplicates report their prior metadata for privacy-safe diagnostics.
    void dedupDistinguishesTrailingCharsAndReportsMerge()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        QVERIFY(!store.keepsDuplicates());

        std::optional<ClipStore::AddDeduplicated> dedup;
        const qint64 first = store.add(text(u"Passw0rd!2026aa"_s), kStart, &dedup);
        QVERIFY(first > 0);
        QVERIFY(!dedup.has_value());
        store.setNote(first, u"密码"_s);
        store.setMasked(std::span(&first, 1), true);
        store.setGroup(std::span(&first, 1), ClipStore::kPinned);

        const qint64 second = store.add(text(u"Passw0rd!2026bb"_s), kStart + 1000, &dedup);
        QVERIFY(second > 0);
        QVERIFY(second != first);
        QVERIFY(!dedup.has_value());
        QCOMPARE(store.clips().size(), std::size_t(2));

        // Exact repeat merges into the pinned/masked/noted entry and reports it.
        const qint64 merged = store.add(text(u"Passw0rd!2026aa"_s), kStart + 5000, &dedup);
        QCOMPARE(merged, first);
        QVERIFY(dedup.has_value());
        QCOMPARE(dedup->previousUsed, kStart);
        QCOMPARE(dedup->group, ClipStore::kPinned);
        QVERIFY(dedup->masked);
        QVERIFY(dedup->hasNote);
        QCOMPARE(store.clips().size(), std::size_t(2));

        // Initial clipboard read is not reported as a dedup merge.
        ClipCapture initial = text(u"Passw0rd!2026aa"_s);
        initial.initial = true;
        QCOMPARE(store.add(initial, kStart + 6000, &dedup), first);
        QVERIFY(!dedup.has_value());

        // With keepsDuplicates on (past kSameCopyMs), a repeat creates a new row.
        store.setKeepsDuplicates(true);
        const qint64 kept = store.add(text(u"Passw0rd!2026aa"_s), kStart + 10000, &dedup);
        QVERIFY(kept != first);
        QVERIFY(!dedup.has_value());
        QCOMPARE(store.clips().size(), std::size_t(3));
    }

    // An entry's own shortcut (Clip::hotkey): one entry each, kept in 固定,
    // on disk, and back with the entry on undo.
    void entryHotkeys()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        const qint64 a = store.add(text(u"我的邮箱 someone@example.com"_s), kStart);
        const qint64 b = store.add(text(u"收货地址"_s), kStart + 1);
        const qint64 group = store.addGroup(u"常用"_s);
        store.setGroup(std::span(&b, 1), group);
        QVERIFY(!store.setHotkey(9999, u"Ctrl+Alt+1"_s)); // no such entry
        QVERIFY(store.setHotkey(a, u"Ctrl+Alt+1"_s));
        QCOMPARE(store.clip(a)->hotkey, u"Ctrl+Alt+1"_s);
        // In no group: into 固定, so that it never expires from under its keys.
        QCOMPARE(store.clip(a)->group, ClipStore::kPinned);
        QCOMPARE(store.hotkeyEntry(u"ctrl+alt+1"_s), a);
        QCOMPARE(store.hotkeyEntry(u"Ctrl+Alt+2"_s), qint64(0));
        QCOMPARE(store.hotkeyEntry(QString()), qint64(0));
        // In a group of its own: it stays there.
        QVERIFY(store.setHotkey(b, u"Ctrl+Alt+2"_s));
        QCOMPARE(store.clip(b)->group, group);
        // The same keys for another entry: the first gives them up.
        QVERIFY(store.setHotkey(b, u"CTRL+ALT+1"_s));
        QCOMPARE(store.clip(a)->hotkey, QString());
        QCOMPARE(store.hotkeyEntry(u"Ctrl+Alt+1"_s), b);
        store.close(); // given up on disk too
        QVERIFY(store.open(kStart + 2));
        QCOMPARE(store.clip(a)->hotkey, QString());
        QCOMPARE(store.hotkeyEntry(u"Ctrl+Alt+1"_s), b);
        QVERIFY(store.setHotkey(a, u"Ctrl+Alt+3"_s));
        // Limits leave them alone (both are in groups).
        store.setLimits({1, 1}, kStart + 400 * kDay);
        QVERIFY(store.clip(a) && store.clip(b));
        // On disk.
        store.close();
        QVERIFY(store.open(kStart + 401 * kDay));
        QCOMPARE(store.clip(a)->hotkey, u"Ctrl+Alt+3"_s);
        QCOMPARE(store.clip(b)->hotkey, u"CTRL+ALT+1"_s);
        // Taken away.
        QVERIFY(store.setHotkey(a, {}));
        QCOMPARE(store.clip(a)->hotkey, QString());
        QCOMPARE(store.clip(a)->group, ClipStore::kPinned); // stays kept
        store.close();
        QVERIFY(store.open(kStart + 401 * kDay));
        QCOMPARE(store.clip(a)->hotkey, QString());
        // Deleted and put back: with its keys, unless another entry took them meanwhile.
        std::vector<ClipRecord> records = store.remove(std::span(&b, 1));
        QCOMPARE(store.hotkeyEntry(u"Ctrl+Alt+1"_s), qint64(0));
        store.restore(std::move(records));
        QCOMPARE(store.clip(b)->hotkey, u"CTRL+ALT+1"_s);
        records = store.remove(std::span(&b, 1));
        QVERIFY(store.setHotkey(a, u"Ctrl+Alt+1"_s));
        store.restore(std::move(records));
        QCOMPARE(store.clip(b)->hotkey, QString());
        QCOMPARE(store.hotkeyEntry(u"Ctrl+Alt+1"_s), a);
        store.close();
        QVERIFY(store.open(kStart + 402 * kDay));
        QCOMPARE(store.clip(b)->hotkey, QString());
        QCOMPARE(store.clip(a)->hotkey, u"Ctrl+Alt+1"_s);
    }

    // A history from before entries had shortcuts: the column is added.
    void panelLetterSurvivesReopen()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        const auto id = store.add(text(u"固定电话"_s), kStart);
        const auto group = store.addGroup(u"报表"_s);
        store.setGroup(std::span(&id, 1), group);
        QVERIFY(store.setHotkey(id, u"P"_s));
        store.close();
        QVERIFY(store.open(kStart + 1));
        QCOMPARE(store.hotkeyEntry(u"p"_s), id);
        QCOMPARE(store.clip(id)->group, group);
        // An older build must never register P system-wide.
        QCOMPARE(store.clip(id)->hotkey, u"local:P"_s);
        QVERIFY(store.setHotkey(id, u"Ctrl+Alt+P"_s));
        QCOMPARE(store.hotkeyEntry(u"P"_s), 0);
        QCOMPARE(store.hotkeyEntry(u"Ctrl+Alt+P"_s), id);
    }

    void hotkeyColumnAddedToAnOldHistory()
    {
        QTemporaryDir dir;
        qint64 id = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            id = store.add(text(u"旧记录"_s), kStart);
        }
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(u"QSQLITE"_s, u"oldhotkey"_s);
            db.setDatabaseName(dir.filePath(u"clipboard.db"_s));
            QVERIFY(db.open());
            QVERIFY(QSqlQuery(db).exec(u"ALTER TABLE clips DROP COLUMN hotkey"_s));
            db.close();
        }
        QSqlDatabase::removeDatabase(u"oldhotkey"_s);
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart + 1));
        QCOMPARE(store.clip(id)->hotkey, QString());
        QVERIFY(store.setHotkey(id, u"Ctrl+Shift+F9"_s));
        store.close();
        QVERIFY(store.open(kStart + 2));
        QCOMPARE(store.clip(id)->hotkey, u"Ctrl+Shift+F9"_s);
    }

    void limits()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        store.setLimits({3, 30}, kStart);
        const qint64 pinned = store.add(text(u"1"_s), kStart);
        const qint64 one = pinned;
        store.setGroup(std::span(&one, 1), ClipStore::kPinned);
        for (int i = 2; i <= 6; ++i)
            store.add(text(QString::number(i)), kStart + i);
        // Three in no group, and the pinned one however old.
        QCOMPARE(texts(store), (QStringList {u"6"_s, u"5"_s, u"4"_s, u"1"_s}));
        store.setLimits({100, 30}, kStart + 40 * kDay);
        QCOMPARE(texts(store), (QStringList {u"1"_s}));
        store.setLimits({100, 0}, kStart + 400 * kDay); // no time limit
        store.add(text(u"old"_s), kStart);
        store.setLimits({100, 0}, kStart + 4000 * kDay);
        QCOMPARE(store.clips().size(), std::size_t(2));
        // No limit on the number (GitHub #32): only the days count.
        store.setLimits({0, 30}, kStart + 4000 * kDay);
        for (int i = 0; i < 400; ++i)
            store.add(text(u"n%1"_s.arg(i)), kStart + 4000 * kDay + i);
        QCOMPARE(store.clips().size(), std::size_t(401));
        store.setLimits({0, 30}, kStart + 4100 * kDay);
        QCOMPARE(texts(store), (QStringList {u"1"_s}));
    }

    // The limits must be set before open(): open() prunes by what is set, and
    // the defaults (300 entries, 30 days) would drop the history of anyone who
    // chose "no limit" at every start.
    void limitsBeforeOpenKeepTheHistory()
    {
        QTemporaryDir dir;
        const qint64 now = kStart + 200 * kDay;
        {
            ClipStore store(dir.path());
            store.setLimits({0, 0}, now);
            QVERIFY(store.open(now));
            for (int i = 0; i < 3; ++i) // older than 30 days
                store.add(text(u"old%1"_s.arg(i)), kStart + i);
            for (int i = 0; i < 400; ++i)
                store.add(text(u"n%1"_s.arg(i)), now - 1000 + i);
            QCOMPARE(store.clips().size(), std::size_t(403));
            store.flush();
        }
        { // no limit at all: not one is lost
            ClipStore store(dir.path());
            store.setLimits({0, 0}, now);
            QVERIFY(store.open(now));
            QCOMPARE(store.clips().size(), std::size_t(403));
        }
        { // no limit on the number, 30 days: only the old three go
            ClipStore store(dir.path());
            store.setLimits({0, 30}, now);
            QVERIFY(store.open(now));
            QCOMPARE(store.clips().size(), std::size_t(400));
        }
        { // the defaults still prune: 300 entries
            ClipStore store(dir.path());
            QVERIFY(store.open(now));
            QCOMPARE(store.clips().size(), std::size_t(300));
        }
        { // and the old ones are gone for good
            ClipStore store(dir.path());
            store.setLimits({0, 0}, now);
            QVERIFY(store.open(now));
            QCOMPARE(store.clips().size(), std::size_t(300));
        }
    }

    // GitHub #369: files copied that are all pictures are listed under 图片
    // too, and still under 文件 (they paste as files); others only there.
    void picturesCopiedAsFiles()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        const auto files = [&store](const QString& paths, qint64 at) {
            ClipCapture c;
            c.kind = ClipKind::Files;
            c.text = paths;
            c.hash = clipHash(c.kind, c.text);
            return store.add(c, at);
        };
        const qint64 one = files(u"C:\\图片\\截图 1.PNG"_s, kStart);
        const qint64 two = files(u"C:\\a.jpg\nD:\\相册\\b.webp"_s, kStart + 1);
        const qint64 mixed = files(u"C:\\a.jpg\nC:\\notes.txt"_s, kStart + 2);
        const qint64 folder = files(u"C:\\相册.png\\照片"_s, kStart + 3); // the dot is the folder's
        const qint64 hidden = files(u"C:\\x\\.png"_s, kStart + 4); // a name, not an extension
        QVERIFY(one > 0 && two > 0 && mixed > 0 && folder > 0 && hidden > 0);
        const auto ids = [&store](ClipFilter::Category category) {
            QList<qint64> out;
            for (const int row : store.find({category, 0, {}}))
                out.append(store.clips()[static_cast<std::size_t>(row)].id);
            return out;
        };
        using Category = ClipFilter::Category;
        QCOMPARE(ids(Category::Images), (QList<qint64> {two, one}));
        QCOMPARE(ids(Category::Files), (QList<qint64> {hidden, folder, mixed, two, one}));
        QVERIFY(store.clip(one)->picturesOnly());
        QVERIFY(!store.clip(mixed)->picturesOnly());
    }

    void selectedSourceIsNotASubstring()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        store.add(text(u"私人消息"_s, u"微信"_s), kStart);
        store.add(text(u"工作消息"_s, u"企业微信"_s), kStart + 1);
        store.add(text(u"代码"_s, u"Visual　Studio Code"_s), kStart + 2);
        const auto findBy = [&](const QString& query) {
            return texts(store, store.find({ClipFilter::Category::All, 0, query}));
        };
        QCOMPARE(findBy(clipSourceWord(u"微信") + u" 消息"_s), QStringList {u"私人消息"_s});
        QVERIFY(findBy(u"@微信 工作"_s).isEmpty());
        QCOMPARE(findBy(u"@wx"_s).size(), 2);
        QCOMPARE(findBy(u"@微"_s).size(), 2);
        QCOMPARE(findBy(clipSourceWord(u"Visual　Studio Code")), QStringList {u"代码"_s});
    }

    void find()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        store.add(text(u"下周三的会议改到十点"_s, u"微信"_s), kStart);
        store.add(text(u"https://github.com/LingCore/WinShun"_s, u"Edge"_s), kStart + 1);
        store.add(text(u"C:\\报告\\年度报告.docx"_s), kStart + 2);
        ClipCapture image;
        image.kind = ClipKind::Image;
        image.imageData = QByteArray("\x89PNG", 4);
        image.hash = "pixels";
        image.width = 10;
        image.height = 20;
        image.source = u"PixPin"_s;
        const qint64 imageId = store.add(image, kStart + 3);
        QVERIFY(imageId > 0);
        store.flush(); // written in the background
        QVERIFY(QFile::exists(store.imagePath(imageId)));
        QVERIFY(!store.imagePending(imageId));

        using Category = ClipFilter::Category;
        QCOMPARE(store.find({}).size(), std::size_t(4));
        QCOMPARE(texts(store, store.find({Category::Links, 0, {}})), (QStringList {u"https://github.com/LingCore/WinShun"_s}));
        QCOMPARE(texts(store, store.find({Category::Files, 0, {}})), (QStringList {u"C:\\报告\\年度报告.docx"_s}));
        QCOMPARE(store.find({Category::Images, 0, {}}).size(), std::size_t(1));
        QCOMPARE(store.find({Category::Text, 0, {}}).size(), std::size_t(1));
        // Words, all of them, any case; pinyin; the program after @.
        QCOMPARE(texts(store, store.find({Category::All, 0, u"WINSHUN github"_s})).size(), qsizetype(1));
        QCOMPARE(texts(store, store.find({Category::All, 0, u"hy"_s})), (QStringList {u"下周三的会议改到十点"_s}));
        QCOMPARE(texts(store, store.find({Category::All, 0, u"ndbg"_s})), (QStringList {u"C:\\报告\\年度报告.docx"_s}));
        QCOMPARE(texts(store, store.find({Category::All, 0, u"会议　十点"_s})).size(), qsizetype(1)); // full-width space
        QCOMPARE(texts(store, store.find({Category::All, 0, u"会议 github"_s})).size(), qsizetype(0));
        QCOMPARE(store.find({Category::All, 0, u"@wx"_s}).size(), std::size_t(1));
        QCOMPARE(store.find({Category::All, 0, u"@pixpin"_s}).size(), std::size_t(1));

        // GitHub #598: the programs to choose from, the one copied from last first, each once
        // whatever its case, with how many entries it has; an entry that names none is in no one's.
        store.add(text(u"copied in Code"_s, u"Visual Studio Code"_s), kStart + 4);
        store.add(text(u"再发一条"_s, u"微信"_s), kStart + 5);
        store.add(text(u"edge again"_s, u"EDGE"_s), kStart + 6);
        const std::vector<ClipSource> sources = clipSources(store.clips());
        QStringList names;
        QList<int> counts;
        for (const ClipSource& source : sources) {
            names.append(source.name);
            counts.append(source.count);
        }
        QCOMPARE(names, (QStringList {u"EDGE"_s, u"微信"_s, u"Visual Studio Code"_s, u"PixPin"_s, u"记事本"_s}));
        QCOMPARE(counts, (QList<int> {2, 2, 1, 1, 1}));
        QVERIFY(clipSources({}).empty());
        // What names one alone is one word, found with or without the name's spaces.
        QCOMPARE(clipSourceWord(u"Visual Studio Code"), u"@VisualStudioCode"_s);
        QCOMPARE(clipSourceWord(u"微信"), u"@微信"_s);
        QCOMPARE(texts(store, store.find({Category::All, 0, u"@VisualStudioCode"_s})), (QStringList {u"copied in Code"_s}));
        QCOMPARE(texts(store, store.find({Category::All, 0, u"@visual copied"_s})), (QStringList {u"copied in Code"_s}));
        QCOMPARE(store.find({Category::All, 0, u"@微信 "_s}).size(), std::size_t(2));
        QCOMPARE(store.find({Category::All, 0, u"@微信 再发"_s}).size(), std::size_t(1));
        QCOMPARE(store.find({Category::All, 0, u"@nobody"_s}).size(), std::size_t(0));
        // "@" alone names none yet: everything, and the programs are shown to choose from.
        QCOMPARE(store.find({Category::All, 0, u"@"_s}).size(), store.find({}).size());
        QVERIFY(ClipMatcher(u"@"_s).namesSource() && ClipMatcher(u"@"_s).empty());
        QVERIFY(ClipMatcher(u"会议 @wx"_s).namesSource() && !ClipMatcher(u"会议"_s).namesSource());
        QVERIFY(!ClipMatcher(u"a@b.com"_s).namesSource()); // an address is words
        QVERIFY(ClipMatcher(u"@wx"_s).matchesSource(u"微信") && !ClipMatcher(u"@wx"_s).matchesSource(u"Edge"));
        QVERIFY(ClipMatcher(u"会议"_s).matchesSource(u"Edge")); // none named: any

        const ClipMatcher matcher(u"hy 十点"_s);
        const QString line = u"下周三的会议改到十点"_s;
        QCOMPARE(matcher.spans(line), (QList<std::pair<qsizetype, qsizetype>> {{4, 2}, {8, 2}}));

        // GitHub #716: a short word is marked where no other word is, at a
        // word's start for preference, in whichever order they are typed.
        using Spans = QList<std::pair<qsizetype, qsizetype>>;
        QCOMPARE(ClipMatcher(u"cheat e"_s).spans(u"Cheat Engine"), (Spans {{0, 5}, {6, 1}}));
        QCOMPARE(ClipMatcher(u"e cheat"_s).spans(u"Cheat Engine"), (Spans {{0, 5}, {6, 1}}));
        QCOMPARE(ClipMatcher(u"tr e"_s).spans(u"Tree Editor"), (Spans {{0, 2}, {5, 1}}));
        QCOMPARE(ClipMatcher(u"net e"_s).spans(u"cabinet"), (Spans {{4, 3}, {5, 1}})); // nowhere else: inside it
    }

    void pinyinInLongEntries()
    {
        const ClipMatcher matcher(u"hy"_s);
        // 会议 straddles the old 512-code-point buffer. Highlight offsets
        // are UTF-16 units, including both halves of the preceding emoji.
        Clip clip;
        clip.text = QString(510, u'.') + u"📅会议"_s;
        QVERIFY(matcher.matches(clip));
        using Spans = QList<std::pair<qsizetype, qsizetype>>;
        QCOMPARE(matcher.spans(clip.text), (Spans {{512, 2}}));
        QVERIFY(matcher.spans(u"会📅议").isEmpty());

        clip.kind = ClipKind::Image;
        clip.ocr = QString(4094, u'.') + u"会议"_s;
        QVERIFY(matcher.matches(clip));
        clip.ocr.prepend(u'.'); // only the first 4096 UTF-16 units are searched by pinyin
        QVERIFY(!matcher.matches(clip));
        QVERIFY(ClipMatcher(u"会议"_s).matches(clip));
        clip.ocr = QString(4095, u'.') + u"HY"_s;
        QVERIFY(matcher.matches(clip)); // literal text can cross that boundary
        clip.ocr = u"DiſK"_s;
        QVERIFY(ClipMatcher(u"disk"_s).matches(clip));
        QCOMPARE(matcher.spans(u"会议 HY"), (Spans {{3, 2}})); // the literal is highlighted first
    }

    // "固定" listed first in its own order (pinnedFirst), a group in its own
    // order, moved by the user; pasting or copying again does not move them.
    void pinnedFirstAndOwnOrder()
    {
        QTemporaryDir dir;
        using Category = ClipFilter::Category;
        qint64 a = 0, b = 0, c = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            a = store.add(text(u"甲"_s), kStart);
            b = store.add(text(u"乙"_s), kStart + 1);
            c = store.add(text(u"丙"_s), kStart + 2);
            store.add(text(u"丁"_s), kStart + 3);
            store.add(text(u"https://example.com"_s), kStart + 4);
            // Pinned one by one: each at the top of "固定".
            store.setGroup(std::span(&a, 1), ClipStore::kPinned);
            store.setGroup(std::span(&c, 1), ClipStore::kPinned);
            QCOMPARE(texts(store, store.find({})), (QStringList {u"https://example.com"_s, u"丁"_s, u"丙"_s, u"乙"_s, u"甲"_s}));
            ClipFilter first;
            first.pinnedFirst = true;
            QCOMPARE(texts(store, store.find(first)), (QStringList {u"丙"_s, u"甲"_s, u"https://example.com"_s, u"丁"_s, u"乙"_s}));
            // Pasting one keeps it in its place among the pinned.
            store.touch(a, kStart + 5);
            QCOMPARE(texts(store, store.find(first)), (QStringList {u"丙"_s, u"甲"_s, u"https://example.com"_s, u"丁"_s, u"乙"_s}));
            QCOMPARE(texts(store, store.find({Category::Group, ClipStore::kPinned, {}})), (QStringList {u"丙"_s, u"甲"_s}));
            // Moved down below 甲, then a third one pinned on top.
            store.moveInGroup(c, a);
            QCOMPARE(texts(store, store.find({Category::Group, ClipStore::kPinned, {}})), (QStringList {u"甲"_s, u"丙"_s}));
            store.setGroup(std::span(&b, 1), ClipStore::kPinned);
            QCOMPARE(store.groupOrder(ClipStore::kPinned), (std::vector<qint64> {b, a, c}));
            store.moveInGroup(c, b); // up, to the top
            QCOMPARE(store.groupOrder(ClipStore::kPinned), (std::vector<qint64> {c, b, a}));
            store.moveInGroup(c, a); // down, to the end
            QCOMPARE(store.groupOrder(ClipStore::kPinned), (std::vector<qint64> {b, a, c}));
            // A category: its pinned ones first; a search keeps them first too.
            first.category = Category::Links;
            QCOMPARE(texts(store, store.find(first)), (QStringList {u"https://example.com"_s}));
            first.category = Category::All;
            first.query = u"丙"_s;
            QCOMPARE(texts(store, store.find(first)), (QStringList {u"丙"_s}));
            // Out of the group and back: at its top again.
            store.setGroup(std::span(&c, 1), 0);
            store.setGroup(std::span(&c, 1), ClipStore::kPinned);
            QCOMPARE(store.groupOrder(ClipStore::kPinned), (std::vector<qint64> {c, b, a}));
        }
        {
            ClipStore store(dir.path()); // the order is kept
            QVERIFY(store.open(kStart + 6));
            QCOMPARE(store.groupOrder(ClipStore::kPinned), (std::vector<qint64> {c, b, a}));
        }
        // A history from before the order was kept: its groups' entries keep
        // the order they were listed in, newest first.
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(u"QSQLITE"_s, u"old"_s);
            db.setDatabaseName(dir.path() + u"/clipboard.db"_s);
            QVERIFY(db.open());
            QSqlQuery query(db);
            QVERIFY(query.exec(u"ALTER TABLE clips DROP COLUMN rank"_s));
            db.close();
        }
        QSqlDatabase::removeDatabase(u"old"_s);
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart + 7));
        QCOMPARE(store.groupOrder(ClipStore::kPinned), (std::vector<qint64> {a, c, b})); // a pasted last
    }

    // An entry's note (GitHub #267): one line of the user's own, found by the
    // search as the text is, kept over a restart and an undone removal.
    // What the search box takes of a text copied just before it opens (GitHub #171).
    void searchFill()
    {
        QCOMPARE(searchFillOf(u"  github.com/LingCore \t"_s), u"github.com/LingCore"_s);
        QCOMPARE(searchFillOf(u"会议纪要 2026"_s), u"会议纪要 2026"_s);
        QCOMPARE(searchFillOf(u"one line\r\n"_s), u"one line"_s); // a line copied with its end
        QVERIFY(searchFillOf(u"two\nlines"_s).isEmpty());
        QVERIFY(searchFillOf(u"   "_s).isEmpty());
        QVERIFY(searchFillOf({}).isEmpty());
        QCOMPARE(searchFillOf(QString(200, u'a')).size(), 200);
        QVERIFY(searchFillOf(QString(201, u'a')).isEmpty());
        // A link copied from a shop's or a search page's address bar runs
        // past 200 with its query; it is still one thing to open.
        const QString link = u"https://item.taobao.com/item.htm?id=1234567890&spm="_s + QString(300, u'x');
        QCOMPARE(searchFillOf(link + u"\r\n"_s), link);
        QVERIFY(searchFillOf(u"https://a.com/ "_s + QString(300, u'x')).isEmpty()); // words after it: a sentence
        QVERIFY(searchFillOf(u"https://a.com/"_s + QString(2048, u'x')).isEmpty()); // longer than a link is
    }

    // Pasting multi-line text into the single-line search box collapses line breaks
    // into spaces while leaving single-line text untouched.
    void pasteIntoSearchBox()
    {
        QCOMPARE(normalizePastedQuery(u"plain text"_s), u"plain text"_s);
        QCOMPARE(normalizePastedQuery(u"  keep spaces  "_s), u"  keep spaces  "_s);
        QCOMPARE(normalizePastedQuery(u"Unified stat\r\nlog guard"_s), u"Unified stat log guard"_s);
        QCOMPARE(normalizePastedQuery(u"Unified stat \r\n log guard\r\n"_s), u"Unified stat log guard"_s);
        QCOMPARE(normalizePastedQuery(u"First paragraph\n\nSecond paragraph\n"_s), u"First paragraph Second paragraph"_s);
        QCOMPARE(normalizePastedQuery(u"\r\n\n"_s), QString());
        QCOMPARE(normalizePastedQuery(u"{\r\n  \"a\": 1,\r\n  \"b\": 2\r\n}"_s), u"{  \"a\": 1,  \"b\": 2 }"_s);
    }

    // An entry's text changed by the user (GitHub #267).
    void editedText()
    {
        QTemporaryDir dir;
        qint64 plain = 0;
        qint64 rich = 0;
        qint64 lines = 0;
        qint64 picture = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            plain = store.add(text(u"sk-old-key"_s), kStart);
            ClipCapture formatted = text(u"bold words"_s);
            formatted.html = "<b>bold words</b>";
            formatted.rtf = "{\\rtf1 bold words}";
            rich = store.add(formatted, kStart + 1);
            lines = store.add(text(u"one\r\ntwo"_s), kStart + 2);
            ClipCapture shot;
            shot.kind = ClipKind::Image;
            shot.imageData = QByteArray("PNG-edit", 8);
            shot.hash = "edited-text-picture";
            picture = store.add(shot, kStart + 3);
            store.setNote(plain, u"the key"_s);
            const qint64 used = store.clip(plain)->used;
            const QByteArray hash = store.clip(plain)->hash;

            QCOMPARE(store.setText(plain, u"sk-new-key"_s), ClipStore::TextChange::Changed);
            QCOMPARE(store.clip(plain)->text, u"sk-new-key"_s);
            QCOMPARE(store.clip(plain)->textLength, 10);
            QVERIFY(store.clip(plain)->hash != hash);
            QCOMPARE(store.clip(plain)->used, used); // where and when it was
            QCOMPARE(store.clip(plain)->note, u"the key"_s);
            QCOMPARE(store.clips().back().id, plain); // still the oldest
            QCOMPARE(store.setText(plain, u"sk-new-key"_s), ClipStore::TextChange::Unchanged);
            // What its words say now: a link, then text again.
            QCOMPARE(store.setText(plain, u"https://example.com/key"_s), ClipStore::TextChange::Changed);
            QCOMPARE(store.clip(plain)->kind, ClipKind::Link);
            QCOMPARE(store.setText(plain, u"sk-new-key"_s), ClipStore::TextChange::Changed);
            QCOMPARE(store.clip(plain)->kind, ClipKind::Text);
            // Nothing left of it, another entry's very words, a picture, no such entry: as it was.
            QCOMPARE(store.setText(plain, u"  \n "_s), ClipStore::TextChange::Refused);
            QCOMPARE(store.setText(plain, u"bold words"_s), ClipStore::TextChange::Duplicate);
            QCOMPARE(store.setText(picture, u"words"_s), ClipStore::TextChange::Refused);
            QCOMPARE(store.setText(987654, u"words"_s), ClipStore::TextChange::Refused);
            QCOMPARE(store.clip(plain)->text, u"sk-new-key"_s);
            // The formatted versions would paste the old words: gone.
            QVERIFY(store.clip(rich)->html && store.clip(rich)->rtf);
            QCOMPARE(store.setText(rich, u"plain words"_s), ClipStore::TextChange::Changed);
            QVERIFY(!store.clip(rich)->html && !store.clip(rich)->rtf);
            QVERIFY(store.payload(rich).html.isEmpty() && store.payload(rich).rtf.isEmpty());
            QCOMPARE(store.payload(rich).text, u"plain words"_s);
            // An editor's line ends are the entry's own again; the same words are no change.
            QCOMPARE(store.setText(lines, u"one\ntwo"_s), ClipStore::TextChange::Unchanged);
            QCOMPARE(store.setText(lines, u"one\ntwo\nthree"_s), ClipStore::TextChange::Changed);
            QCOMPARE(store.clip(lines)->text, u"one\r\ntwo\r\nthree"_s);
            // Copied again as it is now: the same entry, to the top. As it was: a new one.
            QCOMPARE(store.add(text(u"sk-new-key"_s), kStart + 10), plain);
            QVERIFY(store.add(text(u"sk-old-key"_s), kStart + 11) != plain);
        }
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart + 20));
        QCOMPARE(store.clip(plain)->text, u"sk-new-key"_s);
        QCOMPARE(store.clip(plain)->kind, ClipKind::Text);
        QCOMPARE(store.clip(plain)->note, u"the key"_s);
        QCOMPARE(store.clip(rich)->text, u"plain words"_s);
        QVERIFY(!store.clip(rich)->html && !store.clip(rich)->rtf);
        QCOMPARE(store.clip(lines)->text, u"one\r\ntwo\r\nthree"_s);
        QCOMPARE(store.add(text(u"plain words"_s), kStart + 30), rich); // found by its new words
    }

    void notes()
    {
        QTemporaryDir dir;
        qint64 noted = 0;
        qint64 other = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            noted = store.add(text(u"张三 13800000000 北京市海淀区"_s), kStart);
            other = store.add(text(u"会议纪要：周五发版"_s), kStart + 1);
            store.setNote(noted, u"  学校\n收件地址\t"_s, 4); // in green (GitHub #398)
            QCOMPARE(store.clip(noted)->note, u"学校 收件地址"_s); // one line, no spaces around it
            QCOMPARE(int(store.clip(noted)->noteColor), 4);
            QVERIFY(store.clip(other)->note.isEmpty());
            // No colour without a note, nor one that is not among them.
            store.setNote(other, QString(), 2);
            QCOMPARE(int(store.clip(other)->noteColor), 0);
            store.setNote(other, u"x"_s, ClipStore::kNoteColors + 1);
            QCOMPARE(int(store.clip(other)->noteColor), 0);
            store.setNote(other, u"x"_s, -1);
            QCOMPARE(int(store.clip(other)->noteColor), 0);
            // Found by the note, by the text, by one word in each, by the note's pinyin; not by another entry's words.
            QVERIFY(ClipMatcher(u"学校"_s).matches(*store.clip(noted)));
            QVERIFY(ClipMatcher(u"海淀"_s).matches(*store.clip(noted)));
            QVERIFY(ClipMatcher(u"学校 138"_s).matches(*store.clip(noted)));
            QVERIFY(ClipMatcher(u"xuexiao"_s).matches(*store.clip(noted)));
            QVERIFY(!ClipMatcher(u"学校 周五"_s).matches(*store.clip(noted)));
            QVERIFY(!ClipMatcher(u"学校"_s).matches(*store.clip(other)));
            // No longer than a line of the list.
            store.setNote(other, QString(200, u'注'));
            QCOMPARE(store.clip(other)->note.size(), ClipStore::kNoteLength);
            const QString note(ClipStore::kNoteLength - 1, u'注');
            store.setNote(other, note + u"📅"_s);
            QCOMPARE(store.clip(other)->note, note);
            store.setNote(other, u"   "_s); // empty: none
            QVERIFY(store.clip(other)->note.isEmpty());
            store.setNote(987654, u"nobody's"_s); // no such entry: nothing happens
            // Copied again, the entry (and its note) comes to the top; it is still one.
            QCOMPARE(store.add(text(u"张三 13800000000 北京市海淀区"_s), kStart + 5), noted);
            QCOMPARE(store.clip(noted)->note, u"学校 收件地址"_s);
        }
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart + 10));
        QCOMPARE(store.clip(noted)->note, u"学校 收件地址"_s);
        QCOMPARE(int(store.clip(noted)->noteColor), 4);
        QVERIFY(store.clip(other)->note.isEmpty());
        QCOMPARE(int(store.clip(other)->noteColor), 0);
        // Removed and put back (undo): with its note, after a restart too.
        std::vector<ClipRecord> removed = store.remove(std::span(&noted, 1));
        QVERIFY(!store.clip(noted));
        store.restore(std::move(removed));
        QCOMPARE(store.clip(noted)->note, u"学校 收件地址"_s);
        QCOMPARE(int(store.clip(noted)->noteColor), 4);
        store.close();
        ClipStore again(dir.path());
        QVERIFY(again.open(kStart + 20));
        QCOMPARE(again.clip(noted)->note, u"学校 收件地址"_s);
        QCOMPARE(int(again.clip(noted)->noteColor), 4);
        // The colour alone changed is saved too.
        again.setNote(noted, u"学校 收件地址"_s, 1);
        again.close();
        ClipStore third(dir.path());
        QVERIFY(third.open(kStart + 30));
        QCOMPARE(int(third.clip(noted)->noteColor), 1);
    }

    // A history from before the notes' colours (GitHub #398): the column is
    // added, its notes stay, in no colour.
    void notesFromBeforeColors()
    {
        QTemporaryDir dir;
        qint64 noted = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            noted = store.add(text(u"old entry"_s), kStart);
            store.setNote(noted, u"旧备注"_s);
        }
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(u"QSQLITE"_s, u"old-history"_s);
            db.setDatabaseName(QDir(dir.path()).filePath(u"clipboard.db"_s));
            QVERIFY(db.open());
            QSqlQuery drop(db);
            QVERIFY(drop.exec(u"ALTER TABLE clips DROP COLUMN noteColor"_s));
            db.close();
        }
        QSqlDatabase::removeDatabase(u"old-history"_s);
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart + 10));
        QCOMPARE(store.clip(noted)->note, u"旧备注"_s);
        QCOMPARE(int(store.clip(noted)->noteColor), 0);
        store.setNote(noted, u"旧备注"_s, 6);
        store.close();
        ClipStore again(dir.path());
        QVERIFY(again.open(kStart + 20));
        QCOMPARE(int(again.clip(noted)->noteColor), 6);
    }

    // An entry kept from view (GitHub #260): not found by what it says, kept over a restart and an
    // undone removal, shown again when asked.
    void masked()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        const qint64 secret = store.add(text(u"hunter2-password"_s), kStart);
        const qint64 plain = store.add(text(u"hunter gatherers"_s), kStart + 1);
        store.setNote(secret, u"mail"_s);
        store.setMasked(std::span(&secret, 1), true);
        QVERIFY(store.clip(secret)->masked);
        QVERIFY(!store.clip(plain)->masked);
        QVERIFY(!ClipMatcher(u"hunter"_s).matches(*store.clip(secret)));
        QVERIFY(ClipMatcher(u"hunter"_s).matches(*store.clip(plain)));
        QVERIFY(ClipMatcher(u"mail"_s).matches(*store.clip(secret))); // by its note still
        std::vector<ClipRecord> removed = store.remove(std::span(&secret, 1));
        store.restore(std::move(removed));
        QVERIFY(store.clip(secret)->masked);
        store.close();
        ClipStore again(dir.path());
        QVERIFY(again.open(kStart + 20));
        QVERIFY(again.clip(secret)->masked);
        QVERIFY(!again.clip(plain)->masked);
        again.setMasked(std::span(&secret, 1), false);
        QVERIFY(ClipMatcher(u"hunter2"_s).matches(*again.clip(secret)));
        again.close();
        ClipStore third(dir.path());
        QVERIFY(third.open(kStart + 40));
        QVERIFY(!third.clip(secret)->masked);
    }

    // Keys and tokens (GitHub #590), known by their own shape alone. The
    // samples are put together here, never written out whole: a key's look
    // in a public repository sets off the scanners.
    static QString sample(const QString& prefix, int length)
    {
        static const QString letters = u"a1B2c3D4e5F6g7H8i9J0kLmNoPqRsTuVwXyZ"_s;
        QString key = prefix;
        for (int i = 0; i < length; ++i)
            key += letters[i % letters.size()];
        return key;
    }

    void secretsAreFoundByTheirShape()
    {
        using ws::secrets::Span;
        const QString openAi = sample(u"sk-"_s + u"proj-"_s, 40);
        const QString gitHub = sample(u"gh"_s + u"p_"_s, 36);
        const QString aws = u"AK"_s + u"IA"_s + u"ABCDEFGHIJKLMNOP"_s;
        const QString jwt = sample(u"ey"_s + u"J"_s, 20) + u'.' + sample(u"ey"_s + u"J"_s, 30) + u'.' + sample(QString(), 30);
        for (const QString& key : {openAi, gitHub, aws, jwt, sample(u"hf"_s + u"_"_s, 34), sample(u"xox"_s + u"b-"_s, 24)}) {
            QCOMPARE(ws::secrets::find(key), (QList<Span> {{0, key.size()}}));
            const QString line = u"export KEY = "_s + key + u"  # 别外传"_s; // in a line of other words
            QCOMPARE(ws::secrets::find(line), (QList<Span> {{13, key.size()}}));
        }
        // What follows a name that says so, and Bearer.
        const QString value = sample(QString(), 24);
        for (const QString& line : {u"OPENAI_API_KEY="_s + value, u"\"client_secret\": \""_s + value + u'"', u"password: "_s + value,
                 u"Authorization: Bearer "_s + value, u"访问令牌："_s + value}) {
            const QList<Span> found = ws::secrets::find(line);
            QCOMPARE(found.size(), 1);
            QCOMPARE(line.mid(found[0].start, found[0].length), value);
        }
        // A private key: what is between its two lines.
        const QString body = sample(QString(), 64) + u'\n' + sample(QString(), 64);
        const QString pem = u"-----BEGIN RSA PRIVATE "_s + u"KEY-----\n"_s + body + u"\n-----END RSA PRIVATE "_s + u"KEY-----"_s;
        QCOMPARE(ws::secrets::find(pem).size(), 1);
        QCOMPARE(pem.mid(ws::secrets::find(pem)[0].start, ws::secrets::find(pem)[0].length), body);
        // Two in one text, in order; one that is also a name's value, once.
        const QString two = u"A_TOKEN="_s + gitHub + u"\nB="_s + aws;
        QCOMPARE(ws::secrets::find(two).size(), 2);
        QVERIFY(ws::secrets::find(two)[0].start < ws::secrets::find(two)[1].start);

        // Not keys: words, a hash, an id, a path, an address, code, a prefix inside a word, a long document.
        for (const QString& plain : {u"hunter gatherers went out again"_s, u"da39a3ee5e6b4b0d3255bfef95601890afd80709"_s,
                 u"550e8400-e29b-41d4-a716-446655440000"_s, u"C:\\Users\\me\\Documents\\report-2026-final-v2.docx"_s,
                 u"https://example.com/docs/api-keys?page=2&sort=newest1"_s, u"token = read_token_from_env_2(config)"_s,
                 u"password: 请联系管理员获取，不要发到群里1234"_s, u"tokenizer_path=./models/bert-base-uncased-v2"_s,
                 u"task-"_s + sample(QString(), 30), u"secret=short1"_s, QString(5000, u'x') + u' ' + gitHub}) {
            QVERIFY2(ws::secrets::find(plain).isEmpty(), qUtf8Printable(plain.left(60)));
            QCOMPARE(ws::secrets::veiled(plain), plain);
        }

        // Down to its two ends, the rest as it is; a short one all dots.
        const QString dots(6, QChar(0x2022));
        QCOMPARE(ws::secrets::veiled(u"key: "_s + gitHub + u" (prod)"_s), u"key: "_s + gitHub.left(4) + dots + gitHub.right(4) + u" (prod)"_s);
        QCOMPARE(ws::secrets::veiled(two), u"A_TOKEN="_s + gitHub.left(4) + dots + gitHub.right(4) + u"\nB="_s + aws.left(4) + dots + aws.right(4));
    }

    // 自动遮住密钥和令牌 (GitHub #590): a key copied comes in kept from view,
    // with its two ends to tell it by; by hand it is dots, or shown for good.
    void secretsCopiedAreKeptFromView()
    {
        QTemporaryDir dir;
        const QString key = sample(u"gh"_s + u"p_"_s, 36);
        qint64 off = 0;
        qint64 found = 0;
        qint64 plain = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            off = store.add(text(u"old " + key), kStart); // the setting is off: as any text
            QVERIFY(!store.clip(off)->masked);
            store.setMaskSecrets(true);
            QVERIFY(!store.clip(off)->masked); // what was there stays
            found = store.add(text(u"GITHUB_TOKEN=" + key), kStart + 1);
            plain = store.add(text(u"hunter gatherers"_s), kStart + 2);
            QVERIFY(store.clip(found)->masked);
            QVERIFY(store.clip(found)->secret);
            QVERIFY(!store.clip(plain)->masked);
            QVERIFY(!ClipMatcher(u"GITHUB"_s).matches(*store.clip(found))); // not found by what it says, as any kept from view
            QCOMPARE(store.clip(found)->text, u"GITHUB_TOKEN=" + key); // pasted whole
            QCOMPARE(store.add(text(u"old " + key), kStart + 3), off); // copied again: the entry it was, shown as it was
            QVERIFY(!store.clip(off)->masked);
            std::vector<ClipRecord> removed = store.remove(std::span(&found, 1));
            store.restore(std::move(removed));
            QVERIFY(store.clip(found)->masked && store.clip(found)->secret);
            store.close();
        }
        {
            ClipStore again(dir.path());
            QVERIFY(again.open(kStart + 20));
            QVERIFY(again.clip(found)->masked && again.clip(found)->secret); // over a restart, and one undone
            again.setMasked(std::span(&found, 1), true); // 遮住内容 by hand: dots
            QVERIFY(again.clip(found)->masked && !again.clip(found)->secret);
            again.setMasked(std::span(&found, 1), false); // 显示内容: for good
            QVERIFY(!again.clip(found)->masked && !again.clip(found)->secret);
            again.close();
        }
        ClipStore third(dir.path());
        QVERIFY(third.open(kStart + 40));
        QVERIFY(!third.clip(found)->masked && !third.clip(found)->secret);
    }

    void persistsAndRestores()
    {
        QTemporaryDir dir;
        qint64 kept = 0;
        qint64 group = 0;
        const QString prefix(ClipStore::kTextInMemory - 1, u'字');
        const QString longText = prefix + u"📅会议原文"_s;
        QString before;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            ClipCapture formatted = text(u"粗体"_s);
            formatted.html = "Version:0.9\r\n<b>粗体</b>";
            formatted.rtf = "{\\rtf1 \\b 粗体}";
            kept = store.add(formatted, kStart);
            const auto added = store.add(text(longText), kStart + 1);
            before = store.clip(added)->text;
            group = store.addGroup(u"常用回复"_s);
            QVERIFY(group > ClipStore::kPinned);
            store.setGroup(std::span(&kept, 1), group);
            store.setValue(u"separator"_s, u"comma"_s);
        }
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart + 2));
        QCOMPARE(store.groups().size(), std::size_t(2));
        QCOMPARE(store.groups().front().id, ClipStore::kPinned);
        QCOMPARE(store.groups().back().name, u"常用回复"_s);
        QCOMPARE(store.value(u"separator"_s), u"comma"_s);
        const Clip* c = store.clip(kept);
        QVERIFY(c);
        QCOMPARE(c->group, group);
        QVERIFY(c->html && c->rtf);
        const ClipPayload payload = store.payload(kept);
        QCOMPARE(payload.html, QByteArray("Version:0.9\r\n<b>粗体</b>"));
        QCOMPARE(payload.rtf, QByteArray("{\\rtf1 \\b 粗体}"));
        // Only the start of a long text is kept in memory; pasting reads all of it.
        const Clip& big = store.clips().front();
        QVERIFY(big.truncated());
        // SQLite counts code points, QString counts UTF-16 units. The
        // preview must stop before the same whole character on reopening.
        QCOMPARE(big.text.size(), prefix.size());
        QCOMPARE(big.text, prefix);
        QCOMPARE(before, prefix);
        QCOMPARE(store.payload(big.id).text, longText);

        // Removed and put back, as it was.
        const qint64 ids[] {kept, big.id};
        std::vector<ClipRecord> removed = store.remove(ids);
        QCOMPARE(removed.size(), std::size_t(2));
        QVERIFY(store.clips().empty());
        store.restore(std::move(removed));
        QCOMPARE(store.clips().size(), std::size_t(2));
        QCOMPARE(store.clips().front().textLength, longText.size());
        QCOMPARE(store.payload(store.clips().front().id).text, longText);
        QCOMPARE(store.clip(kept)->group, group);
        QCOMPARE(store.payload(kept).rtf, QByteArray("{\\rtf1 \\b 粗体}"));

        // Removing a group removes what is in it.
        store.removeGroup(group);
        QCOMPARE(store.groups().size(), std::size_t(1));
        QVERIFY(!store.clip(kept));
        store.removeGroup(ClipStore::kPinned); // the built-in one stays
        QCOMPARE(store.groups().size(), std::size_t(1));
        QCOMPARE(store.clearHistory(), 1);
        QVERIFY(store.clips().empty());
    }

    void removedEntriesFreeTheDisk()
    {
        QTemporaryDir dir;
        const QString file = dir.filePath(u"clipboard.db"_s);
        const auto fill = [](ClipStore& store) {
            std::vector<qint64> ids;
            for (int i = 0; i < 20; ++i)
                ids.push_back(store.add(text(QString(100'000, QChar(u'a' + i))), kStart + i));
            return ids;
        };
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            store.remove(fill(store));
            store.flush();
        }
        QVERIFY2(QFileInfo(file).size() < 256 * 1024, qPrintable(fileState(file)));

        // A file made before it gave back its free pages: turned into one
        // that does when opened.
        QFile::remove(file);
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(u"QSQLITE"_s, u"old"_s);
            db.setDatabaseName(file);
            QVERIFY(db.open());
            QSqlQuery query(db);
            QVERIFY(query.exec(u"CREATE TABLE junk (data BLOB)"_s));
            QVERIFY(query.exec(u"INSERT INTO junk VALUES (zeroblob(4000000))"_s));
            QVERIFY(query.exec(u"DROP TABLE junk"_s));
            db.close();
        }
        QSqlDatabase::removeDatabase(u"old"_s);
        QVERIFY(QFileInfo(file).size() > 3'000'000);
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            store.flush();
        }
        QVERIFY2(QFileInfo(file).size() < 256 * 1024, qPrintable(fileState(file)));
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            store.remove(fill(store));
            store.flush();
        }
        QVERIFY2(QFileInfo(file).size() < 256 * 1024, qPrintable(fileState(file)));
    }

    void picturesOfRemovedEntries()
    {
        QTemporaryDir dir;
        qint64 id = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            ClipCapture image;
            image.kind = ClipKind::Image;
            image.imageData = "png";
            image.hash = "a";
            id = store.add(image, kStart);
            const std::vector<ClipRecord> removed = store.remove(std::span(&id, 1));
            QVERIFY(QFile::exists(store.imagePath(id))); // for undo
        }
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        store.flush(); // cleared away in the background
        QVERIFY(!QFile::exists(store.imagePath(id))); // nothing refers to it any more
    }

    // The words in a picture (GitHub #9): found by a search, read once.
    void picturesWords()
    {
        QTemporaryDir dir;
        // A history from before: no column for them yet.
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(u"QSQLITE"_s, u"old"_s);
            db.setDatabaseName(dir.filePath(u"clipboard.db"_s));
            QVERIFY(db.open());
            QSqlQuery query(db);
            QVERIFY(query.exec(u"CREATE TABLE clips (id INTEGER PRIMARY KEY AUTOINCREMENT, kind INTEGER NOT NULL, "
                               u"text TEXT NOT NULL DEFAULT '', length INTEGER NOT NULL DEFAULT 0, html BLOB, rtf BLOB, "
                               u"hash BLOB NOT NULL, created INTEGER NOT NULL, used INTEGER NOT NULL, "
                               u"source TEXT NOT NULL DEFAULT '', sourcePath TEXT NOT NULL DEFAULT '', "
                               u"groupId INTEGER NOT NULL DEFAULT 0, width INTEGER NOT NULL DEFAULT 0, "
                               u"height INTEGER NOT NULL DEFAULT 0, bytes INTEGER NOT NULL DEFAULT 0)"_s));
            QVERIFY(query.exec(u"INSERT INTO clips (id, kind, hash, created, used) VALUES (5, 4, 'old', %1, %1)"_s.arg(kStart - 1)));
        }
        QSqlDatabase::removeDatabase(u"old"_s);
        QVERIFY(QDir(dir.path()).mkpath(u"images"_s));
        QFile file(dir.filePath(u"images/5.png"_s)); // else cleared away as no one's
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();

        qint64 id = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            QCOMPARE(store.unreadPictures(), std::vector<qint64> {5});
            ClipCapture image;
            image.kind = ClipKind::Image;
            image.imageData = "png";
            image.hash = "a";
            id = store.add(image, kStart);
            QCOMPARE(store.unreadPictures(), std::vector<qint64> {5}); // its file is still being written
            store.flush();
            QCOMPARE(store.unreadPictures(), (std::vector<qint64> {id, 5}));
            store.setPictureText(id, u"第三季度会议纪要 Q3"_s);
            QCOMPARE(store.unreadPictures(true), (std::vector<qint64> {5, id})); // unread first, then the read ones
            store.setPictureText(5, QString()); // read, nothing in it
            QVERIFY(store.unreadPictures().empty());
            QCOMPARE(store.unreadPictures(true), (std::vector<qint64> {id, 5})); // all, to read again
            ClipFilter filter;
            filter.query = u"会议"_s;
            QCOMPARE(store.find(filter).size(), std::size_t(1));
            filter.query = u"hyjy"_s; // by pinyin too
            QCOMPARE(store.find(filter).size(), std::size_t(1));
        }
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        QVERIFY(store.unreadPictures().empty()); // not read again
        QCOMPARE(store.clip(id)->ocr, u"第三季度会议纪要 Q3"_s);
        // Removed and put back: with its words.
        std::vector<ClipRecord> removed = store.remove(std::span(&id, 1));
        store.restore(std::move(removed));
        QCOMPARE(store.clip(id)->ocr, u"第三季度会议纪要 Q3"_s);
        QVERIFY(store.clip(id)->read);
        ClipFilter filter;
        filter.query = u"Q3"_s;
        QCOMPARE(store.find(filter).size(), std::size_t(1));
    }

    // The screenshot history (jt): pictures Win顺's capture took, marked so;
    // a history from before the mark gets it from the source they were saved
    // with (in either language), and only pictures from WinShun.exe do.
    void screenshotHistory()
    {
        QTemporaryDir dir;
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(u"QSQLITE"_s, u"old"_s);
            db.setDatabaseName(dir.filePath(u"clipboard.db"_s));
            QVERIFY(db.open());
            QSqlQuery query(db);
            QVERIFY(query.exec(u"CREATE TABLE clips (id INTEGER PRIMARY KEY AUTOINCREMENT, kind INTEGER NOT NULL, "
                               u"text TEXT NOT NULL DEFAULT '', length INTEGER NOT NULL DEFAULT 0, html BLOB, rtf BLOB, "
                               u"hash BLOB NOT NULL, created INTEGER NOT NULL, used INTEGER NOT NULL, "
                               u"source TEXT NOT NULL DEFAULT '', sourcePath TEXT NOT NULL DEFAULT '', "
                               u"groupId INTEGER NOT NULL DEFAULT 0, width INTEGER NOT NULL DEFAULT 0, "
                               u"height INTEGER NOT NULL DEFAULT 0, bytes INTEGER NOT NULL DEFAULT 0)"_s));
            const auto insert = [&](int id, int kind, const QString& hash, qint64 created, qint64 used, const QString& source,
                                    const QString& path) {
                query.prepare(u"INSERT INTO clips (id, kind, text, hash, created, used, source, sourcePath) "
                              u"VALUES (?, ?, ?, ?, ?, ?, ?, ?)"_s);
                query.addBindValue(id);
                query.addBindValue(kind);
                query.addBindValue(kind == 0 ? source : u""_s);
                query.addBindValue(hash.toUtf8());
                query.addBindValue(created);
                query.addBindValue(used);
                query.addBindValue(source);
                query.addBindValue(path);
                const bool ok = query.exec();
                if (!ok)
                    qWarning().noquote() << query.lastError().text();
                return ok;
            };
            QVERIFY(insert(5, 4, u"p5"_s, kStart - 10, kStart - 10, u"Win顺 截图"_s, u"C:\\Program Files\\WinShun\\WinShun.exe"_s));
            // Taken earlier, pasted later: still listed by when it was taken.
            QVERIFY(insert(6, 4, u"p6"_s, kStart - 20, kStart - 1, u"WinShun screenshot"_s, u"D:\\apps\\winshun.exe"_s));
            QVERIFY(insert(7, 4, u"p7"_s, kStart - 5, kStart - 5, u"微信"_s, u"C:\\WeChat\\WeChat.exe"_s));
            QVERIFY(insert(8, 4, u"p8"_s, kStart - 4, kStart - 4, u"Win顺 截图"_s, u"C:\\Other\\Snipper.exe"_s)); // not ours
            QVERIFY(insert(9, 0, u"p9"_s, kStart - 3, kStart - 3, u"Win顺 截图"_s, u"C:\\WinShun\\WinShun.exe"_s)); // text
        }
        QSqlDatabase::removeDatabase(u"old"_s);
        QVERIFY(QDir(dir.path()).mkpath(u"images"_s));
        for (const int id : {5, 6, 7, 8}) { // else cleared away as no one's
            QFile file(dir.filePath(u"images/%1.png"_s.arg(id)));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        ClipFilter shots;
        shots.screenshots = true;
        const auto ids = [](const ClipStore& store, const std::vector<int>& rows) {
            std::vector<qint64> list;
            for (const int row : rows)
                list.push_back(store.clips()[static_cast<std::size_t>(row)].id);
            return list;
        };
        qint64 taken = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            QVERIFY(store.clip(5)->screenshot);
            QVERIFY(store.clip(6)->screenshot);
            QVERIFY(!store.clip(7)->screenshot);
            QVERIFY(!store.clip(8)->screenshot);
            QVERIFY(!store.clip(9)->screenshot);
            QCOMPARE(ids(store, store.find(shots)), (std::vector<qint64> {5, 6}));

            ClipCapture image;
            image.kind = ClipKind::Image;
            image.imageData = "png";
            image.hash = "new";
            image.screenshot = true;
            taken = store.add(image, kStart + 1);
            ClipCapture other = image; // a picture copied in a program
            other.hash = "other";
            other.screenshot = false;
            store.add(other, kStart + 2);
            // The same pixels copied again from a program: still a screenshot,
            // at the top of the clipboard history, in its place in this list.
            image.screenshot = false;
            QCOMPARE(store.add(image, kStart + 3), taken);
            QVERIFY(store.clip(taken)->screenshot);
            store.touch(6, kStart + 4);
            QCOMPARE(ids(store, store.find(shots)), (std::vector<qint64> {taken, 5, 6}));
            // Words: in what was read in them, by pinyin too; nothing else counts.
            store.flush();
            store.setPictureText(5, u"季度报表 Q3"_s);
            store.setPictureText(6, u"会议纪要"_s);
            shots.query = u"jdbb"_s;
            QCOMPARE(ids(store, store.find(shots)), (std::vector<qint64> {5}));
            shots.query = u"会议"_s;
            QCOMPARE(ids(store, store.find(shots)), (std::vector<qint64> {6}));
            shots.query = u"微信"_s; // a source is no word in the picture
            QVERIFY(store.find(shots).empty());
            shots.query.clear();
        }
        ClipStore store(dir.path()); // kept, and not migrated again
        QVERIFY(store.open(kStart + 5));
        QCOMPARE(ids(store, store.find(shots)), (std::vector<qint64> {taken, 5, 6}));
        // Removed and put back: still one.
        std::vector<ClipRecord> removed = store.remove(std::span(&taken, 1));
        QCOMPARE(ids(store, store.find(shots)), (std::vector<qint64> {5, 6}));
        store.restore(std::move(removed));
        QVERIFY(store.clip(taken)->screenshot);
        QCOMPARE(ids(store, store.find(shots)), (std::vector<qint64> {taken, 5, 6}));
    }

    void removedGroupsComeBack()
    {
        QTemporaryDir dir;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            const qint64 work = store.addGroup(u"工作"_s);
            const qint64 home = store.addGroup(u"家"_s);
            const qint64 a = store.add(text(u"甲"_s), kStart);
            ClipCapture image;
            image.kind = ClipKind::Image;
            image.imageData = "png";
            image.hash = "b";
            const qint64 picture = store.add(image, kStart + 1);
            const qint64 members[] {a, picture};
            store.setGroup(members, work);

            ClipGroupRecord removed = store.removeGroup(work);
            QCOMPARE(removed.group.name, u"工作"_s);
            QCOMPARE(removed.clips.size(), std::size_t(2));
            QVERIFY(store.clips().empty());
            QCOMPARE(store.groups().size(), std::size_t(2));
            QVERIFY(QFile::exists(store.imagePath(picture))); // for undo
            QCOMPARE(store.removeGroup(ClipStore::kPinned).group.id, 0); // the built-in one stays

            store.restoreGroup(std::move(removed));
            QCOMPARE(store.groups().size(), std::size_t(3));
            QCOMPARE(store.groups()[1].id, work); // back in its place, before 家
            QCOMPARE(store.groups()[2].id, home);
            QCOMPARE(store.groupSize(work), 2);
        }
        ClipStore store(dir.path()); // and so it was saved
        QVERIFY(store.open(kStart));
        QCOMPARE(store.groups().size(), std::size_t(3));
        QCOMPARE(store.groups()[1].name, u"工作"_s);
        QCOMPARE(store.groupSize(store.groups()[1].id), 2);
    }

    void writtenInTheBackground()
    {
        QTemporaryDir dir;
        const QString big(300'000, u'长');
        qint64 picture = 0;
        qint64 formatted = 0;
        qint64 last = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            store.setLimits({2, 0}, kStart);
            ClipCapture image;
            image.kind = ClipKind::Image;
            image.imageData = "png";
            image.hash = "c";
            picture = store.add(image, kStart);
            ClipCapture capture = text(big);
            capture.html = "Version:0.9\r\n<b>长</b>";
            formatted = store.add(capture, kStart + 1);
            // Read back at once, all of it, written yet or not.
            const ClipPayload payload = store.payload(formatted);
            QCOMPARE(payload.text, big);
            QCOMPARE(payload.html, capture.html);
            // Over the limit: the picture goes, maybe before it was even written.
            const qint64 removed = store.add(text(u"甲"_s), kStart + 2);
            QVERIFY(!store.clip(picture) && !store.imagePending(picture));
            QCOMPARE(store.remove(std::span(&removed, 1)).size(), std::size_t(1));
            last = store.add(text(u"乙"_s), kStart + 3);
            QVERIFY(last > removed); // an id is never given twice
        } // what is still queued is written before the store goes
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart + 4));
            QCOMPARE(texts(store), (QStringList {u"乙"_s, big.left(ClipStore::kTextInMemory)}));
            QCOMPARE(store.payload(formatted).text, big);
            QVERIFY(!QFile::exists(store.imagePath(picture)));
            store.remove(std::span(&last, 1)); // the highest id there was
        }
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart + 5));
        QVERIFY(store.add(text(u"丙"_s), kStart + 5) > last);
    }

    void entriesThatCannotBeSaved()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        int lost = 0;
        QList<qint64> saved;
        store.setListener({.lost = [&] { ++lost; }, .pictureSaved = [&](qint64 id) { saved.append(id); }});
        store.add(text(u"甲"_s), kStart);
        ClipCapture image;
        image.kind = ClipKind::Image;
        image.imageData = "png";
        image.hash = "d";
        const qint64 good = store.add(image, kStart + 1);
        // A folder where the next picture's file would go: it cannot be written.
        QVERIFY(QDir().mkpath(store.imagePath(good + 1)));
        image.hash = "e";
        const qint64 bad = store.add(image, kStart + 2);
        QCOMPARE(bad, good + 1);
        QVERIFY(store.clip(bad)); // listed at once
        store.flush();
        QCOMPARE(saved, QList<qint64> {good});
        QCOMPARE(lost, 1);
        QVERIFY(!store.clip(bad));
        QVERIFY(!store.imagePending(bad));
        QCOMPARE(store.clips().size(), std::size_t(2));
    }

    // A picture's project (annotation, stage 4a): a file beside the PNG that
    // lives and dies with the entry; ClipStore keeps its bytes as they are.
    void projects()
    {
        const auto picture = [](const QByteArray& hash, const QByteArray& project) {
            ClipCapture image;
            image.kind = ClipKind::Image;
            image.imageData = "png";
            image.hash = hash;
            image.screenshot = true;
            image.project = project;
            return image;
        };
        const auto sqlCount = [](const QString& file, const QString& where) {
            int n = -1;
            {
                QSqlDatabase db = QSqlDatabase::addDatabase(u"QSQLITE"_s, u"count"_s);
                db.setDatabaseName(file);
                if (db.open()) {
                    QSqlQuery query(db);
                    if (query.exec(u"SELECT COUNT(*) FROM clips WHERE "_s + where) && query.next())
                        n = query.value(0).toInt();
                }
            }
            QSqlDatabase::removeDatabase(u"count"_s);
            return n;
        };
        const QByteArray bytes("PK-project-bytes\0with a zero", 28);
        QTemporaryDir dir;
        const QString dbFile = dir.filePath(u"clipboard.db"_s);
        qint64 a = 0;
        qint64 plain = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            store.setLimits({3, 0}, kStart);

            // Added with a project: the file is there, the flag set, the bytes read back.
            a = store.add(picture("a", bytes), kStart);
            QVERIFY(store.clip(a)->project);
            QCOMPARE(store.project(a), bytes);
            QVERIFY(QFile::exists(store.projectPath(a)));
            QVERIFY(store.projectPath(a).endsWith(u"projects\\%1.wsedit"_s.arg(a)));
            QVERIFY(QFile::exists(store.imagePath(a)));
            // Without: no flag, no file, nothing to read.
            plain = store.add(picture("plain", {}), kStart + 1);
            QVERIFY(!store.clip(plain)->project);
            QVERIFY(store.project(plain).isEmpty());
            QVERIFY(!QFile::exists(store.projectPath(plain)));
            // A text has none either.
            ClipCapture words = text(u"甲"_s);
            words.project = bytes;
            QVERIFY(!store.clip(store.add(words, kStart + 2))->project);

            // The same pixels again: a new project replaces the old one ...
            QCOMPARE(store.add(picture("a", "second"), kStart + 3), a);
            QCOMPARE(store.project(a), QByteArray("second"));
            QCOMPARE(store.clips().front().id, a);
            // ... none keeps it ...
            QCOMPARE(store.add(picture("a", {}), kStart + 4), a);
            QCOMPARE(store.project(a), QByteArray("second"));
            QVERIFY(store.clip(a)->project);
            // ... and an entry without one gets one.
            QCOMPARE(store.add(picture("plain", "late"), kStart + 5), plain);
            QVERIFY(store.clip(plain)->project);
            QCOMPARE(store.project(plain), QByteArray("late"));
            store.flush();
            QCOMPARE(sqlCount(dbFile, u"project = 1"_s), 2);

            // Removed: the file stays for undo, comes back with the column.
            std::vector<ClipRecord> removed = store.remove(std::span(&a, 1));
            QVERIFY(removed.front().clip.project);
            QVERIFY(!store.clip(a));
            QVERIFY(QFile::exists(store.projectPath(a)));
            store.restore(std::move(removed));
            QVERIFY(store.clip(a)->project);
            QCOMPARE(store.project(a), QByteArray("second"));
            store.flush();
            QCOMPARE(sqlCount(dbFile, u"project = 1"_s), 2);

            // Removed and discarded: gone.
            removed = store.remove(std::span(&plain, 1));
            QVERIFY(QFile::exists(store.projectPath(plain)));
            store.discardImages(std::span(&plain, 1));
            store.flush();
            QVERIFY(!QFile::exists(store.projectPath(plain)));
            QVERIFY(!QFile::exists(store.imagePath(plain)));
        }

        // Orphans go at open(): a name that is no id, an id nobody has.
        const QString folder = dir.filePath(u"projects"_s);
        QVERIFY(QDir().mkpath(folder));
        const auto touch = [&](const QString& name) {
            QFile file(QDir(folder).filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("x");
        };
        touch(u"notanumber.wsedit"_s);
        touch(u"99999.wsedit"_s);
        touch(u"readme.txt"_s); // not ours: stays
        qint64 kept = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart + 10));
            store.flush();
            QVERIFY(!QFile::exists(QDir(folder).filePath(u"notanumber.wsedit"_s)));
            QVERIFY(!QFile::exists(QDir(folder).filePath(u"99999.wsedit"_s)));
            QVERIFY(QFile::exists(QDir(folder).filePath(u"readme.txt"_s)));
            kept = a;
            QVERIFY(QFile::exists(store.projectPath(kept))); // listed, so it stays
            QVERIFY(store.clip(kept)->project);

            // The file is lost (a crash between the two writes): no project, the
            // column goes back to 0, also for the next time.
            QVERIFY(QFile::remove(store.projectPath(kept)));
            QVERIFY(store.project(kept).isEmpty());
            store.flush();
            QCOMPARE(sqlCount(dbFile, u"project = 1"_s), 0);
        }
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart + 11));
            QVERIFY(!store.clip(kept)->project);
            // Dropped by the limits: the project goes with the row.
            store.setLimits({3, 0}, kStart + 11);
            const qint64 b = store.add(picture("b", "bee"), kStart + 12);
            QVERIFY(QFile::exists(store.projectPath(b)) || store.project(b) == QByteArray("bee"));
            store.setLimits({1, 0}, kStart + 13);
            store.flush();
            QCOMPARE(store.clips().size(), std::size_t(1));
            QVERIFY(QFile::exists(store.projectPath(b)));
            store.add(picture("c", "sea"), kStart + 14);
            store.flush();
            QVERIFY(!store.clip(b));
            QVERIFY(!QFile::exists(store.projectPath(b))); // pruned
            // Clearing the history is the same.
            const qint64 c = store.clips().front().id;
            QVERIFY(QFile::exists(store.projectPath(c)));
            QCOMPARE(store.clearHistory(), 1);
            store.flush();
            QVERIFY(!QFile::exists(store.projectPath(c)));
            QVERIFY(!QFile::exists(store.imagePath(c)));
        }
    }

    // 编辑 then Enter without a change copies the original entry again; the
    // watcher sees the picture come back and adds it, a duplicate of the same
    // pixels: the entry moves to the top and its PNG file is not written
    // again (the bytes stay the ones that were stored), its project not touched.
    void copiedAgainKeepsThePicture()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        ClipCapture first;
        first.kind = ClipKind::Image;
        first.imageData = "first-png-bytes";
        first.hash = "same";
        first.screenshot = true;
        first.project = "the-project";
        const qint64 id = store.add(first, kStart);
        store.flush();
        const QString path = store.imagePath(id);
        QVERIFY(QFile::exists(path));
        const QDateTime written = QFileInfo(path).lastModified();
        QThread::msleep(30);
        ClipCapture other = text(u"between"_s);
        store.add(other, kStart + 1);
        ClipCapture again;
        again.kind = ClipKind::Image;
        again.imageData = "re-encoded-differently";
        again.hash = "same";
        const qint64 back = store.add(again, kStart + 2);
        store.flush();
        QCOMPARE(back, id);
        QCOMPARE(store.clips().front().id, id); // moved to the top
        QCOMPARE(store.clips().size(), std::size_t(2));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("first-png-bytes"));
        file.close();
        QCOMPARE(QFileInfo(path).lastModified(), written);
        QVERIFY(store.clip(id)->screenshot);
        QCOMPARE(store.project(id), QByteArray("the-project"));
    }

    // An equation or an embedded object (GitHub #58): a picture, with the
    // formats it was copied in to paste it back from, kept through undo, the
    // same picture copied again and a restart; found by its own text (Word's
    // linear form), which reading the picture does not replace.
    void objectFormats()
    {
        const QString linear = u"x=(-b±√(b^2-4ac))/2a"_s;
        const QList<ClipFormat> formats {
            {u"MathML"_s, QByteArray("<mml:math/>")},
            {u"Rich Text Format"_s, QByteArray("{\\rtf1{\\mmath{\\*\\moMathPara x}}}")},
            {u"CF_UNICODETEXT"_s, QByteArray(reinterpret_cast<const char*>(linear.utf16()), (linear.size() + 1) * 2)},
            {u"CF_ENHMETAFILE"_s, QByteArray(100, '\x01')},
            {u"Embed Source"_s, QByteArray(4096, '\0')},
        };
        const QByteArray packed = packClipFormats(formats);
        const QList<ClipFormat> unpacked = unpackClipFormats(packed);
        QCOMPARE(unpacked.size(), formats.size());
        for (qsizetype i = 0; i < formats.size(); ++i) {
            QCOMPARE(unpacked[i].name, formats[i].name);
            QCOMPARE(unpacked[i].data, formats[i].data);
        }
        QVERIFY(packClipFormats({}).isEmpty());
        QVERIFY(unpackClipFormats({}).isEmpty());
        QVERIFY(unpackClipFormats("not packed formats").isEmpty());
        QVERIFY(unpackClipFormats(packed.chopped(3)).isEmpty()); // cut short

        const auto equation = [&linear](const QByteArray& kept) {
            ClipCapture c;
            c.kind = ClipKind::Image;
            c.imageData = "png";
            c.hash = "equation";
            c.formats = kept;
            if (!kept.isEmpty())
                c.text = linear; // the watcher keeps it, as the program gave it
            return c;
        };
        const auto found = [](const ClipStore& store, const QString& query) {
            ClipFilter filter;
            filter.query = query;
            return store.find(filter).size();
        };
        QTemporaryDir dir;
        qint64 id = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            id = store.add(equation(packed), kStart);
            QVERIFY(store.clip(id)->formats);
            QCOMPARE(store.payload(id).formats, packed);
            // Found by its text, also once its picture was read: the words
            // read are not what it is found by.
            QCOMPARE(found(store, u"b^2"_s), std::size_t(1));
            store.flush();
            store.setPictureText(id, u"unrelated words"_s);
            QCOMPARE(store.clip(id)->text, linear);
            QCOMPARE(found(store, u"b^2"_s), std::size_t(1));
            QCOMPARE(found(store, u"unrelated"_s), std::size_t(0));
            QCOMPARE(store.payload(id).text, linear);
            // The same picture from somewhere else, without them: kept.
            QCOMPARE(store.add(equation({}), kStart + 1), id);
            QVERIFY(store.clip(id)->formats);
            QCOMPARE(store.payload(id).formats, packed);
            // Removed and put back.
            const qint64 ids[] {id};
            std::vector<ClipRecord> removed = store.remove(ids);
            QCOMPARE(removed.size(), std::size_t(1));
            QCOMPARE(removed.front().formats, packed);
            store.restore(std::move(removed));
            QVERIFY(store.clip(id)->formats);
            QCOMPARE(store.payload(id).formats, packed);
            QCOMPARE(found(store, u"b^2"_s), std::size_t(1));
            // Text has none.
            const qint64 plain = store.add(text(u"x=1"_s), kStart + 2);
            QVERIFY(!store.clip(plain)->formats);
            QVERIFY(store.payload(plain).formats.isEmpty());
        }
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart + 3));
        QVERIFY(store.clip(id)->formats);
        QCOMPARE(store.payload(id).formats, packed);
        QCOMPARE(store.payload(id).imagePath, store.imagePath(id));
        QCOMPARE(found(store, u"b^2"_s), std::size_t(1)); // its text, read back from the disk
        QCOMPARE(found(store, u"unrelated"_s), std::size_t(0));
        // Copied again with formats: the new ones.
        const QByteArray newer = packClipFormats({{u"MathML"_s, QByteArray("<mml:math>2</mml:math>")}});
        QCOMPARE(store.add(equation(newer), kStart + 4), id);
        QCOMPARE(store.payload(id).formats, newer);
    }

    // Text copied in WPS (GitHub #367): its own document package, which holds
    // a formula as one (its RTF only a picture of it), kept with the text and
    // its HTML and RTF, through copying the same words elsewhere and a
    // restart; dropped once the words are edited, which it would paste back.
    void documentFormatsWithText()
    {
        const QByteArray packed = packClipFormats({{u"Kingsoft Data Descriptor"_s, QByteArray("<registry/>")},
            {u"Kingsoft WPS 9.0 Format"_s, QByteArray("PK\x03\x04 m:oMath")}});
        const auto fromWps = [&packed](const QString& words) {
            ClipCapture c = text(words, u"WPS Office"_s);
            c.html = "<p>x+1 over y</p>";
            c.rtf = "{\\rtf1{\\pict x}}";
            c.formats = packed;
            return c;
        };
        QTemporaryDir dir;
        qint64 formula = 0;
        qint64 edited = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            formula = store.add(fromWps(u"x+1y"_s), kStart);
            QVERIFY(store.clip(formula)->formats);
            ClipPayload payload = store.payload(formula);
            QCOMPARE(payload.formats, packed);
            QCOMPARE(payload.text, u"x+1y"_s);
            QVERIFY(!payload.html.isEmpty() && !payload.rtf.isEmpty());
            // The same words copied in Notepad: kept, as HTML and RTF are.
            QCOMPARE(store.add(text(u"x+1y"_s), kStart + 1), formula);
            QCOMPARE(store.payload(formula).formats, packed);
            edited = store.add(fromWps(u"a+bc"_s), kStart + 2);
            QCOMPARE(store.setText(edited, u"a+b+c"_s), ClipStore::TextChange::Changed);
            QVERIFY(!store.clip(edited)->formats);
            QVERIFY(store.payload(edited).formats.isEmpty());
            // Files never keep any.
            ClipCapture files;
            files.kind = ClipKind::Files;
            files.text = u"C:\\公式.docx"_s;
            files.formats = packed;
            const qint64 file = store.add(files, kStart + 3);
            QVERIFY(!store.clip(file)->formats);
            QVERIFY(store.payload(file).formats.isEmpty());
        }
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart + 4));
        QVERIFY(store.clip(formula)->formats);
        QCOMPARE(store.payload(formula).formats, packed);
        QVERIFY(!store.clip(edited)->formats);
        QVERIFY(store.payload(edited).formats.isEmpty());
        QCOMPARE(store.payload(edited).text, u"a+b+c"_s);
    }

    // A web editor keeps what its page cannot say in words in a format of its
    // own (GitHub #698), and reads that before the HTML. So those formats go
    // with the copy that brought them: a later copy of the same words with its
    // own HTML drops them, the words alone (from a plain editor) keep them.
    void ownFormatsGoWithTheirHtml()
    {
        const QByteArray packed = packClipFormats({{u"Chromium Web Custom MIME Data Format"_s, QByteArray("chips")}});
        const auto copied = [](const QByteArray& html, const QByteArray& formats) {
            ClipCapture c = text(u"words   "_s, u"Chrome"_s);
            c.html = html;
            c.formats = formats;
            return c;
        };
        QTemporaryDir dir;
        qint64 id = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            id = store.add(copied("<p>words</p>", packed), kStart);
            QCOMPARE(store.add(copied({}, {}), kStart + 1), id);
            QVERIFY(store.clip(id)->formats);
            QCOMPARE(store.payload(id).formats, packed);
            QCOMPARE(store.add(copied("<b>words</b>", {}), kStart + 2), id);
            QVERIFY(!store.clip(id)->formats);
            QVERIFY(store.payload(id).formats.isEmpty());
        }
        ClipStore store(dir.path()); // the disk says the same
        QVERIFY(store.open(kStart + 3));
        QVERIFY(!store.clip(id)->formats);
        QVERIFY(store.payload(id).formats.isEmpty());
    }

    // A history from before projects (and kept formats): the columns are
    // added, nothing is lost.
    // Whether copied text shows more than its words (GitHub #367): WPS gives
    // a formula as a picture in its RTF and HTML, Word its math, and the
    // picture it keeps beside it; Word's math settings alone are in any RTF
    // it writes, and a control word is no other that starts like it.
    void formattedPictures()
    {
        QVERIFY(formattedHasPictures("{\\rtf1{\\*\\shppict {\\pict {\\*\\picprop}\\pngblip 89504e47}}}", {}));
        QVERIFY(formattedHasPictures({}, "<p class=MsoNormal ><img width=\"47\" src=\"file:///C:/ksohtml/wps1.jpg\" ></p>"));
        QVERIFY(formattedHasPictures("{\\rtf1{\\mmathPr\\mmathFont34}{\\mmath{\\*\\moMath{\\mr x}}}}", {}));
        QVERIFY(formattedHasPictures({}, "<!--[if gte msEquation 12]><m:oMath><m:r>x</m:r></m:oMath><![endif]-->"));
        QVERIFY(formattedHasPictures("{\\pict", {}));
        QVERIFY(!formattedHasPictures("{\\rtf1{\\mmathPr\\mmathFont34\\mbrkBin0}\\pichgoal240 words \\pictures}", "<p>words</p>"));
        QVERIFY(!formattedHasPictures({}, {}));
    }

    // How text with a formula looked (GitHub #367): a PNG where a picture's
    // is, listed with the text before it is written; kept when the same words
    // come again (added to an entry without one), back after undo and a
    // restart, gone with edited words and with the entry. Never pasted.
    void textLook()
    {
        const QByteArray png("look-png");
        const auto withLook = [&png](const QString& words) {
            ClipCapture c = text(words, u"WPS Office"_s);
            c.rtf = "{\\rtf1{\\pict x}}";
            c.look = png;
            c.width = 120;
            c.height = 30;
            return c;
        };
        const auto lookFile = [](const ClipStore& store, qint64 id) {
            QFile file(store.imagePath(id));
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        QTemporaryDir dir;
        qint64 formula = 0;
        qint64 plain = 0;
        qint64 edited = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            formula = store.add(withLook(u"E=mc2"_s), kStart);
            QVERIFY(store.clip(formula)->look);
            QCOMPARE(store.clip(formula)->kind, ClipKind::Text);
            QCOMPARE(store.clip(formula)->width, 120);
            QCOMPARE(store.clip(formula)->height, 30);
            QVERIFY(store.imagePending(formula));
            QTRY_VERIFY(!store.imagePending(formula));
            QVERIFY(store.clip(formula)->look);
            QCOMPARE(lookFile(store, formula), png);
            const ClipPayload payload = store.payload(formula);
            QCOMPARE(payload.text, u"E=mc2"_s);
            QVERIFY(payload.formats.isEmpty() && payload.imagePath.isEmpty());

            // Plain words have none; the same words copied with a look get it,
            // and copied again without one keep it.
            plain = store.add(text(u"plain"_s), kStart + 1);
            QVERIFY(!store.clip(plain)->look);
            QCOMPARE(store.clip(plain)->width, 0);
            QCOMPARE(store.add(withLook(u"plain"_s), kStart + 2), plain);
            QVERIFY(store.clip(plain)->look);
            QTRY_VERIFY(!store.imagePending(plain));
            QCOMPARE(lookFile(store, plain), png);
            QCOMPARE(store.add(text(u"E=mc2"_s), kStart + 3), formula);
            QVERIFY(store.clip(formula)->look);

            // Files never have one.
            ClipCapture files;
            files.kind = ClipKind::Files;
            files.text = u"C:\\公式.docx"_s;
            files.look = png;
            const qint64 file = store.add(files, kStart + 4);
            QVERIFY(!store.clip(file)->look);
            QVERIFY(!store.imagePending(file));

            // Edited words: their look is gone with them.
            edited = store.add(withLook(u"a+bc"_s), kStart + 5);
            QTRY_VERIFY(!store.imagePending(edited));
            QCOMPARE(store.setText(edited, u"a+b+c"_s), ClipStore::TextChange::Changed);
            QVERIFY(!store.clip(edited)->look);
            store.flush();
            QVERIFY(!QFile::exists(store.imagePath(edited)));

            // Removed: the file stays for undo, and comes back with the entry.
            std::vector<ClipRecord> removed = store.remove(std::span(&formula, 1));
            QVERIFY(removed.front().clip.look);
            QVERIFY(QFile::exists(store.imagePath(formula)));
            store.restore(std::move(removed));
            QVERIFY(store.clip(formula)->look);
            store.flush();
        }
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart + 6));
        store.flush(); // what nothing refers to is cleared away
        QVERIFY(store.clip(formula)->look);
        QCOMPARE(store.clip(formula)->width, 120);
        QCOMPARE(lookFile(store, formula), png);
        QVERIFY(store.clip(plain)->look);
        QVERIFY(!store.clip(edited)->look);
        QCOMPARE(store.clip(edited)->width, 0);
        // Gone for good: the file with it.
        const std::vector<ClipRecord> removed = store.remove(std::span(&formula, 1));
        store.discardImages(std::span(&formula, 1));
        store.flush();
        QVERIFY(!QFile::exists(store.imagePath(formula)));
    }

    // A formula Win顺's 公式识别 copied (GitHub #514): its look is the
    // formula drawn, and the entry knows which of the four forms its text
    // is in; both kept over a restart and an undo, gone with edited words.
    // A look of words copied elsewhere (#367) is no formula.
    void formulaLook()
    {
        const auto formula = [](const QString& words, ClipFormula form) {
            ClipCapture c = text(words, u"Win顺"_s);
            c.look = "formula-png";
            c.width = 300;
            c.height = 60;
            c.formula = form;
            return c;
        };
        QTemporaryDir dir;
        qint64 latex = 0;
        qint64 typst = 0;
        qint64 word = 0;
        qint64 copied = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            latex = store.add(formula(u"\\frac{a}{b}"_s, ClipFormula::Latex), kStart);
            typst = store.add(formula(u"$ a/b $"_s, ClipFormula::Typst), kStart + 1);
            word = store.add(formula(u"<math>…</math>"_s, ClipFormula::MathMl), kStart + 2);
            ClipCapture wps = text(u"a+bc"_s, u"WPS Office"_s);
            wps.look = "look-png";
            wps.width = 120;
            wps.height = 30;
            copied = store.add(wps, kStart + 3);
            QCOMPARE(store.clip(latex)->formula, ClipFormula::Latex);
            QVERIFY(store.clip(latex)->look);
            QCOMPARE(store.clip(copied)->formula, ClipFormula::None);
            QTRY_VERIFY(!store.imagePending(latex) && !store.imagePending(typst) && !store.imagePending(word)
                        && !store.imagePending(copied));
            QCOMPARE(store.clip(typst)->formula, ClipFormula::Typst);

            // Without a picture it is plain text, whatever it says it is.
            ClipCapture bare = formula(u"x^2"_s, ClipFormula::Latex);
            bare.look.clear();
            const qint64 plain = store.add(bare, kStart + 4);
            QCOMPARE(store.clip(plain)->formula, ClipFormula::None);
            QVERIFY(!store.clip(plain)->look);

            // The same words copied as a formula later: the entry is one.
            const qint64 later = store.add(text(u"E=mc^2"_s), kStart + 5);
            QCOMPARE(store.add(formula(u"E=mc^2"_s, ClipFormula::Markdown), kStart + 6), later);
            QCOMPARE(store.clip(later)->formula, ClipFormula::Markdown);
            QTRY_VERIFY(!store.imagePending(later));

            QCOMPARE(store.setText(word, u"<math>x</math>"_s), ClipStore::TextChange::Changed);
            QCOMPARE(store.clip(word)->formula, ClipFormula::None);

            std::vector<ClipRecord> removed = store.remove(std::span(&latex, 1));
            QCOMPARE(removed.front().clip.formula, ClipFormula::Latex);
            store.restore(std::move(removed));
            QCOMPARE(store.clip(latex)->formula, ClipFormula::Latex);
            store.flush();
        }
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart + 7));
        QCOMPARE(store.clip(latex)->formula, ClipFormula::Latex);
        QVERIFY(store.clip(latex)->look);
        QCOMPARE(store.clip(typst)->formula, ClipFormula::Typst);
        QCOMPARE(store.clip(word)->formula, ClipFormula::None);
        QVERIFY(!store.clip(word)->look);
        QCOMPARE(store.clip(copied)->formula, ClipFormula::None);
        QVERIFY(store.clip(copied)->look);
    }

    void projectColumnAddedToAnOldHistory()
    {
        QTemporaryDir dir;
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(u"QSQLITE"_s, u"old2"_s);
            db.setDatabaseName(dir.filePath(u"clipboard.db"_s));
            QVERIFY(db.open());
            QSqlQuery query(db);
            QVERIFY(query.exec(u"CREATE TABLE clips (id INTEGER PRIMARY KEY AUTOINCREMENT, kind INTEGER NOT NULL, "
                               u"text TEXT NOT NULL DEFAULT '', length INTEGER NOT NULL DEFAULT 0, html BLOB, rtf BLOB, "
                               u"hash BLOB NOT NULL, created INTEGER NOT NULL, used INTEGER NOT NULL, "
                               u"source TEXT NOT NULL DEFAULT '', sourcePath TEXT NOT NULL DEFAULT '', "
                               u"groupId INTEGER NOT NULL DEFAULT 0, width INTEGER NOT NULL DEFAULT 0, "
                               u"height INTEGER NOT NULL DEFAULT 0, bytes INTEGER NOT NULL DEFAULT 0, ocr TEXT, "
                               u"rank INTEGER NOT NULL DEFAULT 0, screenshot INTEGER NOT NULL DEFAULT 0)"_s));
            QVERIFY(query.exec(u"INSERT INTO clips (id, kind, text, hash, created, used) "
                               u"VALUES (3, 0, 'old', 'h', %1, %1)"_s.arg(kStart)));
        }
        QSqlDatabase::removeDatabase(u"old2"_s);
        qint64 picture = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            QCOMPARE(store.clips().size(), std::size_t(1));
            QVERIFY(!store.clip(3)->project);
            QVERIFY(!store.clip(3)->formats);
            ClipCapture image;
            image.kind = ClipKind::Image;
            image.imageData = "png";
            image.hash = "p";
            image.project = "proj";
            image.formats = packClipFormats({{u"Embedded Object"_s, QByteArray("storage")}});
            picture = store.add(image, kStart + 1);
            QCOMPARE(store.project(picture), QByteArray("proj"));
        }
        ClipStore store(dir.path()); // and the columns are there the second time
        QVERIFY(store.open(kStart + 2));
        QVERIFY(store.clip(picture)->project);
        QCOMPARE(store.project(picture), QByteArray("proj"));
        QVERIFY(store.clip(picture)->formats);
        QCOMPARE(unpackClipFormats(store.payload(picture).formats).front().data, QByteArray("storage"));
        QCOMPARE(store.payload(3).text, u"old"_s);
    }

    void bundles()
    {
        Clip a;
        a.kind = ClipKind::Text;
        a.text = u"甲"_s;
        Clip link;
        link.kind = ClipKind::Link;
        link.text = u"https://a.com"_s;
        Clip files;
        files.kind = ClipKind::Files;
        files.text = u"C:\\a.txt\nC:\\b.txt"_s;
        Clip moreFiles;
        moreFiles.kind = ClipKind::Files;
        moreFiles.text = u"c:\\A.txt\nC:\\c.txt"_s;
        Clip image;
        image.kind = ClipKind::Image;
        const auto whole = [](const Clip& c) { return c.text + u"!"_s; };

        const Clip* mixed[] {&link, &a, &files, &image};
        ClipBundle b = bundle(mixed, whole, u", ");
        QCOMPARE(b.text, u"https://a.com!, 甲!, C:\\a.txt\r\nC:\\b.txt"_s);
        QVERIFY(b.files.isEmpty());
        QCOMPARE(b.skippedImages, 1);

        const Clip* onlyFiles[] {&files, &moreFiles};
        b = bundle(onlyFiles, whole, u"\n");
        QCOMPARE(b.files, (QStringList {u"C:\\a.txt"_s, u"C:\\b.txt"_s, u"C:\\c.txt"_s}));
        QVERIFY(b.text.isEmpty());

        const Clip* onlyImage[] {&image};
        b = bundle(onlyImage, whole, u"\n");
        QVERIFY(b.text.isEmpty() && b.files.isEmpty());
        QCOMPARE(b.skippedImages, 1);
    }

    // GitHub #573: what a copied address leads to, read from the page's HTML.
    void linkPageRead()
    {
        // og:title before <title>, whichever way round its attributes are;
        // entities read, runs of white space as one space.
        const QByteArray article = "<!doctype html><html><head><meta charset=\"utf-8\">\n"
                                   "<title>  站点 &amp; 首页\n  - Home </title>\n"
                                   "<meta content=\"三步掌握标准平板支撑\" property=\"og:title\" />\n"
                                   "<meta name='description' content='核心稳定训练，&quot;每天&quot; 3 组 &#215; 30&nbsp;秒 &gt; 够了'>\n"
                                   "<meta property=\"og:description\" content=\"\">\n"
                                   "</head><body><title>not this one</title></body></html>";
        linkpage::Page page = linkpage::read(article, u"text/html"_s);
        QCOMPARE(page.title, u"三步掌握标准平板支撑"_s);
        QCOMPARE(page.summary, u"核心稳定训练，\"每天\" 3 组 × 30 秒 > 够了"_s);
        QVERIFY(!page.empty());

        // No og:title: the <title>, as one line; a '>' inside a quoted value ends no tag.
        page = linkpage::read("<html><head><meta name=\"x\" content=\"a > b\"><TITLE lang=en>\r\n Qt Documentation |\tHome\r\n</TITLE>"
                              "<meta name=\"twitter:description\" content=\"All about Qt\"></head></html>",
            u"text/html; charset=UTF-8"_s);
        QCOMPARE(page.title, u"Qt Documentation | Home"_s);
        QCOMPARE(page.summary, u"All about Qt"_s);

        // A Chinese page in GBK: named by the answer, by the page itself, or by nobody.
        const QByteArray gbkTitle = QByteArray::fromHex("cfd4bfa8"); // 显卡
        const QByteArray gbkPage = "<html><head><title>" + gbkTitle + "</title></head></html>";
        QCOMPARE(linkpage::read(gbkPage, u"text/html; charset=GBK"_s).title, u"显卡"_s);
        QCOMPARE(linkpage::read("<meta http-equiv=\"Content-Type\" content=\"text/html; charset=gb2312\">" + gbkPage, u"text/html"_s).title,
            u"显卡"_s);
        QCOMPARE(linkpage::read(gbkPage, QString()).title, u"显卡"_s);
        // UTF-8 named by nobody, with a byte order mark, and cut in the middle of a character by the read.
        QCOMPARE(linkpage::read("<title>显卡</title>", QString()).title, u"显卡"_s);
        QCOMPARE(linkpage::read("\xEF\xBB\xBF<title>显卡</title>", u"text/html; charset=gbk"_s).title, u"显卡"_s);
        QCOMPARE(linkpage::read(QByteArray("<title>显卡</title><p>正文").chopped(1), QString()).title, u"显卡"_s);

        // No longer than a row can use; the same words twice are said once; markup is no part of them.
        page = linkpage::read("<title>" + QByteArray(1000, 'a') + "</title><meta name=description content=\"" + QByteArray(1000, 'b') + "\">",
            QString());
        QCOMPARE(page.title.size(), linkpage::kTitleLength);
        QVERIFY(page.title.endsWith(u"…"_s));
        QCOMPARE(page.summary.size(), linkpage::kSummaryLength);
        page = linkpage::read("<title>Same <b>words</b></title><meta name=description content=\"Same words\">", QString());
        QCOMPARE(page.title, u"Same words"_s);
        QVERIFY(page.summary.isEmpty());

        // Nothing to read: no title anywhere, an empty answer.
        QVERIFY(linkpage::read("<html><body><p>hello</p></body></html>", u"text/html"_s).empty());
        QVERIFY(linkpage::read({}, u"text/html"_s).empty());
        QVERIFY(linkpage::read("<title>   </title>", QString()).empty());
    }

    void linkAddresses()
    {
        QCOMPARE(linkpage::address(u" https://example.com/a?b=1#c \r\n"), u"https://example.com/a?b=1#c"_s);
        QCOMPARE(linkpage::address(u"HTTP://Example.com"), u"HTTP://Example.com"_s);
        QCOMPARE(linkpage::address(u"www.example.com/x"), u"https://www.example.com/x"_s);
        QVERIFY(linkpage::address(u"ftp://example.com/file").isEmpty()); // not a page
        QVERIFY(linkpage::address(u"https://").isEmpty());
        QVERIFY(linkpage::address(u"just words").isEmpty());
        QVERIFY(linkpage::address(u"").isEmpty());
        QCOMPARE(linkpage::host(u"https://mp.weixin.qq.com/s?__biz=abc"), u"mp.weixin.qq.com"_s);
        QCOMPARE(linkpage::host(u"www.example.com/x"), u"example.com"_s);
        QCOMPARE(linkpage::host(u"https://WWW.Example.com:8080/"), u"example.com"_s);
        QVERIFY(linkpage::host(u"ftp://example.com").isEmpty());
        QCOMPARE(linkpage::shortAddress(u" HTTPS://www.example.com/ "), u"example.com"_s);
        QCOMPARE(linkpage::shortAddress(u"http://localhost:3000/admin?a=1#b"), u"localhost:3000/admin?a=1#b"_s);
    }

    // Edge copies an address from its bar with the page's title in the HTML Format.
    void linkCopiedTitle()
    {
        const auto html = [](const QByteArray& fragment) {
            return QByteArray("Version:0.9\r\nStartHTML:0000000105\r\nEndHTML:0000000300\r\nStartFragment:0000000141\r\n"
                              "EndFragment:0000000264\r\n<html>\r\n<body>\r\n<!--StartFragment-->")
                + fragment + "<!--EndFragment-->\r\n</body>\r\n</html>";
        };
        const QString link = u"https://example.com/news?id=1&lang=zh"_s;
        QCOMPARE(linkpage::copiedTitle(html("<a href=\"https://example.com/news?id=1&amp;lang=zh\">今日要闻 &amp; 快讯</a>"), link),
            u"今日要闻 & 快讯"_s);
        // However the link is written: single quotes, other attributes, a last slash.
        QCOMPARE(linkpage::copiedTitle(html("<A class=x HREF='https://example.com/'>Example <b>Domain</b></A>"), u"https://example.com"),
            u"Example Domain"_s);
        // Its words are the address again (a browser's "copy link"): no title.
        QVERIFY(linkpage::copiedTitle(html("<a href=\"https://example.com/\">https://example.com/</a>"), u"https://example.com/").isEmpty());
        QVERIFY(linkpage::copiedTitle(html("<a href=\"https://example.com/\">www.example.org/other</a>"), u"https://example.com/").isEmpty());
        // A link to somewhere else, more than the link, two links, no link, no fragment.
        QVERIFY(linkpage::copiedTitle(html("<a href=\"https://example.org/\">Title</a>"), u"https://example.com/").isEmpty());
        QVERIFY(linkpage::copiedTitle(html("See <a href=\"https://example.com/\">Title</a>"), u"https://example.com/").isEmpty());
        QVERIFY(linkpage::copiedTitle(html("<a href=\"https://example.com/\">One</a><a href=\"https://example.com/\">Two</a>"),
            u"https://example.com/").isEmpty());
        QVERIFY(linkpage::copiedTitle(html("<span>https://example.com/</span>"), u"https://example.com/").isEmpty());
        QVERIFY(linkpage::copiedTitle("<a href=\"https://example.com/\">Title</a>", u"https://example.com/").isEmpty());
        QVERIFY(linkpage::copiedTitle({}, u"https://example.com/").isEmpty());
    }

    // GitHub #573: a link keeps the title and the summary of its page.
    void linkPages()
    {
        QTemporaryDir dir;
        qint64 link = 0;
        qint64 words = 0;
        qint64 fromEdge = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            link = store.add(text(u"https://mp.weixin.qq.com/s?__biz=MjM5&mid=2650999898"_s), kStart);
            words = store.add(text(u"核心稳定训练动作"_s), kStart + 1);
            QCOMPARE(store.clip(link)->kind, ClipKind::Link);
            QVERIFY(store.clip(link)->title.isEmpty());
            QVERIFY(!ClipMatcher(u"平板支撑"_s).matches(*store.clip(link)));
            // Each as one line, no longer than a row and a preview use; only a link has a page.
            QVERIFY(store.setPage(link, u"  三步掌握\n标准平板支撑 "_s, QString(1000, u'简')));
            QCOMPARE(store.clip(link)->title, u"三步掌握 标准平板支撑"_s);
            QCOMPARE(store.clip(link)->summary.size(), linkpage::kSummaryLength);
            QVERIFY(store.setPage(link, u"三步掌握标准平板支撑"_s, u"每天 3 组，每组 30 秒"_s));
            QVERIFY(!store.setPage(words, u"标题"_s, QString()));
            QVERIFY(store.clip(words)->title.isEmpty());
            QVERIFY(!store.setPage(987654, u"nobody's"_s, QString()));
            // Found by the title as by the address, by a word in each, by the title's pinyin; not by the summary.
            QVERIFY(ClipMatcher(u"平板支撑"_s).matches(*store.clip(link)));
            QVERIFY(ClipMatcher(u"weixin"_s).matches(*store.clip(link)));
            QVERIFY(ClipMatcher(u"平板 weixin"_s).matches(*store.clip(link)));
            QVERIFY(ClipMatcher(u"pbzc"_s).matches(*store.clip(link)));
            QVERIFY(!ClipMatcher(u"每组"_s).matches(*store.clip(link)));
            ClipFilter filter;
            filter.query = u"平板支撑"_s;
            QCOMPARE(texts(store, store.find(filter)), QStringList {u"https://mp.weixin.qq.com/s?__biz=MjM5&mid=2650999898"_s});
            // Kept from view, it is not found by its title either.
            store.setMasked(std::span(&link, 1), true);
            QVERIFY(!ClipMatcher(u"平板支撑"_s).matches(*store.clip(link)));
            store.setMasked(std::span(&link, 1), false);
            // Copied again, the entry and its page come to the top.
            QCOMPARE(store.add(text(u"https://mp.weixin.qq.com/s?__biz=MjM5&mid=2650999898"_s), kStart + 5), link);
            QCOMPARE(store.clip(link)->title, u"三步掌握标准平板支撑"_s);

            // An address copied in Edge comes with its title: known at once.
            ClipCapture edge = text(u"https://example.com/"_s, u"Microsoft Edge"_s);
            edge.html = "Version:0.9\r\n<html><body><!--StartFragment--><a href=\"https://example.com/\">Example Domain</a>"
                        "<!--EndFragment--></body></html>";
            fromEdge = store.add(edge, kStart + 6);
            QCOMPARE(store.clip(fromEdge)->title, u"Example Domain"_s);
            // Words copied with a link in them are words: no title.
            ClipCapture sentence = text(u"Example Domain"_s);
            sentence.html = edge.html;
            QVERIFY(store.clip(store.add(sentence, kStart + 7))->title.isEmpty());
        }
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart + 10));
            QCOMPARE(store.clip(link)->title, u"三步掌握标准平板支撑"_s);
            QCOMPARE(store.clip(link)->summary, u"每天 3 组，每组 30 秒"_s);
            QCOMPARE(store.clip(fromEdge)->title, u"Example Domain"_s);
            // Removed and put back (undo): with its page.
            std::vector<ClipRecord> removed = store.remove(std::span(&link, 1));
            QCOMPARE(removed.size(), std::size_t(1));
            store.restore(std::move(removed));
            QCOMPARE(store.clip(link)->title, u"三步掌握标准平板支撑"_s);
            // One copied without its title first learns it from a later copy that has one.
            const qint64 plain = store.add(text(u"https://example.org/"_s), kStart + 11);
            ClipCapture again = text(u"https://example.org/"_s);
            again.html = "<!--StartFragment--><a href=\"https://example.org/\">Example Org</a><!--EndFragment-->";
            QCOMPARE(store.add(again, kStart + 12), plain);
            QCOMPARE(store.clip(plain)->title, u"Example Org"_s);
        }
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart + 20));
        QCOMPARE(store.clip(link)->title, u"三步掌握标准平板支撑"_s);
        QCOMPARE(store.clip(link)->summary, u"每天 3 组，每组 30 秒"_s);
        // Its words changed to another address: that page is not this one's.
        QCOMPARE(store.setText(link, u"https://example.net/other"_s), ClipStore::TextChange::Changed);
        QVERIFY(store.clip(link)->title.isEmpty());
        QVERIFY(store.clip(link)->summary.isEmpty());
        // Both taken away.
        QVERIFY(store.setPage(fromEdge, QString(), QString()));
        store.close();
        QVERIFY(store.open(kStart + 30));
        QVERIFY(store.clip(link)->title.isEmpty());
        QVERIFY(store.clip(fromEdge)->title.isEmpty());
    }

    void pageColumnsAddedToAnOldHistory()
    {
        QTemporaryDir dir;
        qint64 id = 0;
        {
            ClipStore store(dir.path());
            QVERIFY(store.open(kStart));
            id = store.add(text(u"https://example.com/old"_s), kStart);
        }
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(u"QSQLITE"_s, u"oldpage"_s);
            db.setDatabaseName(dir.filePath(u"clipboard.db"_s));
            QVERIFY(db.open());
            QVERIFY(QSqlQuery(db).exec(u"ALTER TABLE clips DROP COLUMN title"_s));
            QVERIFY(QSqlQuery(db).exec(u"ALTER TABLE clips DROP COLUMN summary"_s));
            db.close();
        }
        QSqlDatabase::removeDatabase(u"oldpage"_s);
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart + 1));
        QVERIFY(store.clip(id)->title.isEmpty());
        QVERIFY(store.setPage(id, u"旧链接的标题"_s, u"简介"_s));
        store.close();
        QVERIFY(store.open(kStart + 2));
        QCOMPARE(store.clip(id)->title, u"旧链接的标题"_s);
        QCOMPARE(store.clip(id)->summary, u"简介"_s);
    }

    // A remote-desktop sync (UU Remote, GitHub #181) turns the ANSI bytes of a
    // copy into UTF-16. Tested with GBK whatever the machine's code page is.
    void ansiMisread()
    {
        const QString date = u"2026年11月2日"_s;
        const QString garbled = QString::fromUtf16(u"〲㘲\uEAC4ㄱ싔젲"); // the last byte dropped
        QVERIFY(isAnsiMisread(garbled, date, 936));
        QVERIFY(isAnsiMisread(garbled + QChar(0xD5), date, 936)); // ... or kept as a character
        QVERIFY(isAnsiMisread(garbled + QChar(0), date, 936)); // trailing NULs are no part of it
        QVERIFY(!isAnsiMisread(garbled + QChar(0xD6), date, 936));
        QVERIFY(!isAnsiMisread(garbled.left(5), date, 936));
        // ASCII is garbled the same way.
        QVERIFY(isAnsiMisread(QString(QChar(0x6261)), u"ab"_s, 936));
        QVERIFY(isAnsiMisread(QString(QChar(0x6261)) + QChar(0x63), u"abc"_s, 936));
        QVERIFY(!isAnsiMisread(QString(QChar(0x6261)), u"ac"_s, 936));
        // Not a match, nothing to compare with, the same text.
        QVERIFY(!isAnsiMisread(u"另一段文字"_s, date, 936));
        QVERIFY(!isAnsiMisread(garbled, QString(), 936));
        QVERIFY(!isAnsiMisread(QString(), date, 936));
        QVERIFY(!isAnsiMisread(date, date, 936));
        QVERIFY(!isAnsiMisread(QString(QChar(0)), u"ab"_s, 936));
    }

    // GitHub #781: when pinnedFirst is off (newest-first browsing), typing a
    // content query promotes up to kSearchPinnedPromoted matching "固定" items
    // to the top (note matches first, then pinned rank order) so pinned items
    // are easy to reach without burying recent copies under broad matches.
    void searchPromotesPinnedWithinCap()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));

        const auto addText = [&](const QString& body, qint64 at, const QString& source = u"记事本"_s) {
            return store.add(text(body, source), at);
        };

        // Five pinned entries matching "地址", added earlier than the transient copies.
        const qint64 p1 = addText(u"固定地址1"_s, kStart, u"微信"_s);
        const qint64 p2 = addText(u"固定地址2"_s, kStart + 1, u"浏览器"_s);
        const qint64 p3 = addText(u"固定地址3"_s, kStart + 2, u"微信"_s);
        const qint64 p4 = addText(u"固定地址4"_s, kStart + 3, u"记事本"_s);
        const qint64 p5 = addText(u"常用条目5"_s, kStart + 4, u"记事本"_s); // matches "地址" via note only
        // Pin p1..p5 so rank order in "固定" is p5, p4, p3, p2, p1.
        for (const qint64 id : {p1, p2, p3, p4, p5})
            store.setGroup(std::span(&id, 1), ClipStore::kPinned);
        // Move p5 to the bottom of "固定" rank order, then give p5 a note containing "地址":
        // note-matched pinned entries should still outrank body-only pinned matches.
        store.moveInGroup(p5, p1);
        store.setNote(p5, u"公司地址"_s);
        // Expected pinned rank order now: p4, p3, p2, p1, p5.
        QCOMPARE(store.groupOrder(ClipStore::kPinned), (std::vector<qint64> {p4, p3, p2, p1, p5}));

        // Newer unpinned entries matching "地址" (newest first: u2, u1).
        const qint64 u1 = addText(u"临时地址1"_s, kStart + 10, u"微信"_s);
        const qint64 u2 = addText(u"临时地址2"_s, kStart + 11, u"微信"_s);

        // 1. Empty query with pinnedFirst=false: pure chronological, leading == 0.
        int leading = -1;
        QCOMPARE(texts(store, store.find({}, &leading)),
            (QStringList {u"临时地址2"_s, u"临时地址1"_s, u"常用条目5"_s, u"固定地址4"_s, u"固定地址3"_s, u"固定地址2"_s, u"固定地址1"_s}));
        QCOMPARE(leading, 0);

        // 2. Source-only query ("@微信") with pinnedFirst=false: pure chronological, leading == 0.
        QCOMPARE(texts(store, store.find({ClipFilter::Category::All, 0, u"@微信"_s, false}, &leading)),
            (QStringList {u"临时地址2"_s, u"临时地址1"_s, u"固定地址3"_s, u"固定地址1"_s}));
        QCOMPARE(leading, 0);

        // 3. Broad keyword query ("地址") with pinnedFirst=false:
        //    promotes at most kSearchPinnedPromoted (3) pinned items (note-match p5 first, then p4, p3 by rank),
        //    followed by newest unpinned copies (u2, u1) and remaining pinned matches (p2, p1) in chronological order.
        QCOMPARE(ClipStore::kSearchPinnedPromoted, 3);
        QCOMPARE(texts(store, store.find({ClipFilter::Category::All, 0, u"地址"_s, false}, &leading)),
            (QStringList {u"常用条目5"_s, u"固定地址4"_s, u"固定地址3"_s, u"临时地址2"_s, u"临时地址1"_s, u"固定地址2"_s, u"固定地址1"_s}));
        QCOMPARE(leading, 3);

        // 4. Narrower query ("地址1") where only 1 pinned item matches: promoted right to row 0.
        QCOMPARE(texts(store, store.find({ClipFilter::Category::All, 0, u"地址1"_s, false}, &leading)),
            (QStringList {u"固定地址1"_s, u"临时地址1"_s}));
        QCOMPARE(leading, 1);

        // 5. Combined source + keyword ("@微信 地址"): promotes matching pinned clips from WeChat.
        QCOMPARE(texts(store, store.find({ClipFilter::Category::All, 0, u"@微信 地址"_s, false}, &leading)),
            (QStringList {u"固定地址3"_s, u"固定地址1"_s, u"临时地址2"_s, u"临时地址1"_s}));
        QCOMPARE(leading, 2);

        // 6. pinnedFirst=true: all 5 pinned matches stay promoted in exact pinned rank order (unchanged).
        QCOMPARE(texts(store, store.find({ClipFilter::Category::All, 0, u"地址"_s, true}, &leading)),
            (QStringList {u"固定地址4"_s, u"固定地址3"_s, u"固定地址2"_s, u"固定地址1"_s, u"常用条目5"_s, u"临时地址2"_s, u"临时地址1"_s}));
        QCOMPARE(leading, 5);

        // 7. Inside "固定" group tab: stays in group rank order, leading == 0 (no divider).
        QCOMPARE(texts(store, store.find({ClipFilter::Category::Group, ClipStore::kPinned, u"地址"_s, false}, &leading)),
            (QStringList {u"固定地址4"_s, u"固定地址3"_s, u"固定地址2"_s, u"固定地址1"_s, u"常用条目5"_s}));
        QCOMPARE(leading, 0);

        Q_UNUSED(u1);
        Q_UNUSED(u2);
    }

    // #786 #17 & #18: restore() writes masked/note/hotkey atomically in the same
    // transaction as the row, and project() clears the in-memory flag when a
    // .wsedit file is missing so remove()+restore() does not resurrect project=1.
    void restoreAtomicAndLostProjectClearsInMemory()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));

        // #17: masked + note + hotkey restored atomically (immediately visible in SQLite).
        const qint64 secretId = store.add(text(u"sk-secret-value"_s), kStart);
        store.setNote(secretId, u"API 密钥"_s, 2);
        store.setMasked(std::span(&secretId, 1), true);
        store.setHotkey(secretId, u"Ctrl+Alt+9"_s);
        std::vector<ClipRecord> removedSecret = store.remove(std::span(&secretId, 1));
        QCOMPARE(removedSecret.size(), std::size_t(1));
        store.restore(std::move(removedSecret));
        // Even without waiting on any post() queue, reopening immediately sees masked/note/hotkey.
        store.close();
        QVERIFY(store.open(kStart + 1));
        const Clip* restored = store.clip(secretId);
        QVERIFY(restored);
        QVERIFY(restored->masked);
        QCOMPARE(restored->note, u"API 密钥"_s);
        QCOMPARE(restored->noteColor, 2);
        QCOMPARE(restored->hotkey, u"Ctrl+Alt+9"_s);

        // #18: missing .wsedit clears both SQL and in-memory Clip::project.
        ClipCapture shot;
        shot.kind = ClipKind::Image;
        shot.imageData = "fake-png";
        shot.hash = QByteArray("img-hash-18");
        shot.width = 10;
        shot.height = 10;
        shot.screenshot = true;
        shot.project = "wsedit-bytes";
        const qint64 imgId = store.add(shot, kStart + 2);
        store.flush();
        QVERIFY(store.clip(imgId)->project);
        QVERIFY(QFile::remove(store.projectPath(imgId)));
        QVERIFY(store.project(imgId).isEmpty());
        QVERIFY(!store.clip(imgId)->project);
        std::vector<ClipRecord> removedImg = store.remove(std::span(&imgId, 1));
        store.restore(std::move(removedImg));
        QVERIFY(!store.clip(imgId)->project);
        store.close();
        QVERIFY(store.open(kStart + 3));
        QVERIFY(!store.clip(imgId)->project);
    }

    // Moving entries into a group skips those already in it so their existing
    // order stays intact, while newly moved entries land at the top in order.
    void setGroupSkipsAlreadyGroupedAndPreservesOrder()
    {
        QTemporaryDir dir;
        ClipStore store(dir.path());
        QVERIFY(store.open(kStart));
        const qint64 work = store.addGroup(u"工作"_s);
        const qint64 a = store.add(text(u"甲"_s), kStart + 1);
        const qint64 b = store.add(text(u"乙"_s), kStart + 2);
        const qint64 c = store.add(text(u"丙"_s), kStart + 3);
        const qint64 d = store.add(text(u"丁"_s), kStart + 4);
        const qint64 initial[] {a, b};
        store.setGroup(initial, work);
        const qint64 rankA = store.clip(a)->rank;
        const qint64 rankB = store.clip(b)->rank;

        // Re-moving already grouped entries alone is a no-op.
        store.setGroup(initial, work);
        QCOMPARE(store.clip(a)->rank, rankA);
        QCOMPARE(store.clip(b)->rank, rankB);

        // Mixed selection (c ungrouped, b already in work, d ungrouped):
        // c and d land above a and b, while a and b keep their original ranks.
        const qint64 mixed[] {c, b, d};
        store.setGroup(mixed, work);
        QCOMPARE(store.clip(a)->rank, rankA);
        QCOMPARE(store.clip(b)->rank, rankB);
        QCOMPARE(texts(store, store.find({ClipFilter::Category::Group, work, {}})),
            (QStringList {u"丙"_s, u"丁"_s, u"甲"_s, u"乙"_s}));

        // Moving back to 0 leaves the group.
        const qint64 leave[] {c, d};
        store.setGroup(leave, 0);
        QCOMPARE(store.clip(c)->group, 0);
        QCOMPARE(store.clip(d)->group, 0);
        QCOMPARE(texts(store, store.find({ClipFilter::Category::Group, work, {}})),
            (QStringList {u"甲"_s, u"乙"_s}));
    }
};

QTEST_GUILESS_MAIN(ClipboardTest)
#include "tst_clipboard.moc"
