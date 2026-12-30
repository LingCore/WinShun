#include "PinKeep.h"
#include "FileHold.h"
#include "PinManager.h"
#include "RoundedCorners.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QTemporaryDir>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace ws::capture;

// PinManager's menus and dialogs: none comes up here.
namespace ws::shell {
int popupMenu(HWND, const std::vector<MenuItem>&, POINT, std::function<void()>) { return 0; }
QString pickSaveFile(HWND, const QString&, const QString&, const QString&, const QString&) { return {}; }
QString pickSaveFile(HWND, const QString&, const QString&, const std::vector<SaveFileFilter>&, int, const ShowSaveDialog&) { return {}; }
} // namespace ws::shell

namespace {

constexpr qint64 kNoon = 1796817600000; // 2026-12-09 12:00:00 UTC

// A picture no turn or flip leaves as it was.
QImage sample(QSize size, QColor color)
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(color);
    QPainter painter(&image);
    painter.fillRect(2, 2, size.width() / 3, size.height() / 4, Qt::white);
    painter.fillRect(size.width() - 6, size.height() - 4, 4, 2, Qt::black);
    return image;
}

bool samePixels(const QImage& a, const QImage& b)
{
    return a.convertToFormat(QImage::Format_RGB32) == b.convertToFormat(QImage::Format_RGB32);
}

QStringList names(const QString& folder)
{
    return QDir(folder).entryList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
}

// One pin's content on disk, as the manager's thread writes it.
quint64 keep(pinkeep::Store& store, const pinkeep::State& state, const pinkeep::Content& content)
{
    const quint64 id = store.add(state, content.picture.size(), kNoon);
    const pinkeep::Files files = store.reserve(id, content);
    if (!pinkeep::write(files, content))
        return 0;
    store.written(id, files, content.picture.size());
    return id;
}

PinWindow* pinOfSize(const PinManager& manager, QSize size)
{
    for (PinWindow* pin : manager.all()) {
        if (pin->imageSize() == size)
            return pin;
    }
    return nullptr;
}

} // namespace

class PinKeepTest : public QObject {
    Q_OBJECT

private slots:
    void roundedScreenshotStaysRound()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QImage image = roundedCorners(sample({64, 48}, Qt::red), 12);
        const auto check = [&](PinWindow* pin, bool expectedFramed) {
            QVERIFY(pin && pin->screenshot());
            QCOMPARE(qAlpha(pin->image().pixel(0, 0)), 0);
            QCOMPARE(qAlpha(pin->image().pixel(3, 3)), qAlpha(image.pixel(3, 3)));
            QCOMPARE(qAlpha(pin->image().pixel(32, 24)), 255);
            QCOMPARE(pin->framed(), expectedFramed);
        };
        {
            PinManager manager({});
            manager.setKeepFolder(temp.path());
            check(manager.pin(image, {60, 80}), true);
            manager.flushKept();
        }
        {
            PinManager restored({});
            restored.setKeepFolder(temp.path());
            bool done = false;
            restored.restoreKept([&] { done = true; });
            QTRY_VERIFY(done);
            check(pinOfSize(restored, image.size()), true);
        }
        // Turning frame off keeps a rounded screenshot unframed across restarts.
        QTemporaryDir tempBare;
        QVERIFY(tempBare.isValid());
        {
            PinManager manager({});
            manager.setFramed(false);
            manager.setKeepFolder(tempBare.path());
            check(manager.pin(image, {60, 80}), false);
            manager.flushKept();
        }
        PinManager restoredBare({});
        restoredBare.setKeepFolder(tempBare.path());
        bool doneBare = false;
        restoredBare.restoreKept([&] { doneBare = true; });
        QTRY_VERIFY(doneBare);
        check(pinOfSize(restoredBare, image.size()), false);
    }

    // A see-through picture (透明底的 PNG) comes back see-through: its clear
    // and half-clear places as they were written.
    void seeThroughPictureComesBack()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QImage logo(64, 48, QImage::Format_ARGB32);
        logo.fill(Qt::transparent);
        for (int y = 10; y < 30; ++y) {
            for (int x = 10; x < 50; ++x)
                logo.setPixel(x, y, qRgba(30, 120, 220, 255));
        }
        logo.setPixel(5, 40, qRgba(255, 255, 255, 128));
        pinkeep::Content content;
        content.picture = pinPixels(logo);
        QCOMPARE(content.picture.format(), QImage::Format_ARGB32_Premultiplied);
        pinkeep::Store store(temp.filePath(u"pins"_s));
        store.load();
        const quint64 id = keep(store, pinkeep::State {}, content);
        QVERIFY(id);
        const pinkeep::Content back = pinkeep::read(store.find(id)->files);
        QCOMPARE(back.picture.format(), QImage::Format_ARGB32_Premultiplied);
        QCOMPARE(qAlpha(back.picture.pixel(0, 0)), 0);
        QCOMPARE(back.picture.pixel(20, 20), qRgba(30, 120, 220, 255));
        QCOMPARE(qAlpha(back.picture.pixel(5, 40)), 128);
    }

    // What is written comes back: every part of the state, the pictures and the words.
    void storeRoundTrip()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString folder = temp.filePath(u"pins"_s);
        QVERIFY(!pinkeep::Store::present(folder));

        pinkeep::State plain;
        plain.origin = QPoint(-1200, 340);
        pinkeep::State full;
        full.origin = QPoint(300, 200);
        full.zoom = 1.5;
        full.fitZoom = 0.5;
        full.opacity = 0.6;
        full.scroll = QPoint(120, 1450);
        full.topmost = false;
        full.clickThrough = true;
        full.framed = false;
        full.screenshot = false;
        full.translationShown = true;
        full.form = PinForm::Edge;
        full.tab = QPoint(640, 0);
        full.group = u"g2"_s;
        full.sourcePath = u"D:/图/示意.png"_s;

        pinkeep::Content rich;
        rich.picture = sample({120, 80}, Qt::darkCyan);
        rich.translated = sample({120, 80}, Qt::darkMagenta);
        rich.project = QByteArray("annotations\0bytes", 17);
        rich.text = u"复制的文字\n第二行"_s;
        rich.words = u"the translation"_s;
        pinkeep::Content bare;
        bare.picture = sample({64, 48}, Qt::red);

        quint64 first = 0, second = 0;
        {
            pinkeep::Store store(folder);
            store.load();
            first = keep(store, plain, bare);
            second = keep(store, full, rich);
            QVERIFY(first && second && first != second);
            QVERIFY(!store.dirty());
        }
        QVERIFY(pinkeep::Store::present(folder));
        QCOMPARE(names(folder).size(), 7); // the list, one picture, and the other pin's five files

        pinkeep::Store store(folder);
        store.load();
        QCOMPARE(store.items().size(), 2);
        const pinkeep::Item* a = store.find(first);
        const pinkeep::Item* b = store.find(second);
        QVERIFY(a && b);
        QCOMPARE(a->state, plain);
        QCOMPARE(b->state, full);
        QCOMPARE(a->size, QSize(64, 48));
        QCOMPARE(a->createdMs, kNoon);
        QVERIFY(a->files.translated.isEmpty() && a->files.project.isEmpty() && a->files.text.isEmpty());

        const pinkeep::Content back = pinkeep::read(b->files);
        QVERIFY(samePixels(back.picture, rich.picture));
        QVERIFY(samePixels(back.translated, rich.translated));
        QCOMPARE(back.picture.format(), QImage::Format_RGB32);
        QCOMPARE(back.project, rich.project);
        QCOMPARE(back.text, rich.text);
        QCOMPARE(back.words, rich.words);
        QVERIFY(samePixels(pinkeep::read(a->files).picture, bare.picture));

        // A pin not written yet is not in the list on disk, and its id is not given twice.
        const quint64 third = store.add(plain, {10, 10}, kNoon);
        store.save();
        pinkeep::Store again(folder);
        again.load();
        QCOMPARE(again.items().size(), 2);
        QVERIFY(again.add(plain, {10, 10}, kNoon) > second);
        Q_UNUSED(third);
    }

    // A changed state is written when asked; a changed content takes the place of the one before.
    void storeChanges()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString folder = temp.filePath(u"pins"_s);
        pinkeep::Store store(folder);
        pinkeep::Content content;
        content.picture = sample({64, 48}, Qt::red);
        content.project = "one";
        pinkeep::State state;
        const quint64 id = keep(store, state, content);
        QVERIFY(id);
        const pinkeep::Files before = store.find(id)->files;

        QVERIFY(!store.setState(id, state)); // as it was
        state.origin = QPoint(50, 60);
        state.zoom = 2.0;
        QVERIFY(store.setState(id, state));
        QVERIFY(store.dirty());
        store.save();
        QVERIFY(!store.dirty());
        QVERIFY(!store.setState(99, state));

        // Turned: another picture, no annotations.
        pinkeep::Content turned;
        turned.picture = sample({48, 64}, Qt::blue);
        const pinkeep::Files after = store.reserve(id, turned);
        QVERIFY(after.picture != before.picture && after.project.isEmpty());
        QVERIFY(pinkeep::write(after, turned));
        store.written(id, after, turned.picture.size());
        QVERIFY(!QFileInfo::exists(before.picture) && !QFileInfo::exists(before.project));
        QCOMPARE(names(folder).size(), 2);

        pinkeep::Store loaded(folder);
        loaded.load();
        QCOMPARE(loaded.find(id)->state, state);
        QCOMPARE(loaded.find(id)->size, QSize(48, 64));
        QVERIFY(samePixels(pinkeep::read(loaded.find(id)->files).picture, turned.picture));

        // Closed while its next content was being written: that goes when it arrives.
        const pinkeep::Files late = store.reserve(id, turned);
        QVERIFY(pinkeep::write(late, turned));
        QVERIFY(store.remove(id));
        QVERIFY(!store.remove(id));
        store.written(id, late, turned.picture.size());
        QCOMPARE(names(folder), QStringList {u"index.json"_s});
        // A content that could not be written leaves nothing.
        const quint64 other = store.add(state, {64, 48}, kNoon);
        const pinkeep::Files failed = store.reserve(other, content);
        QVERIFY(pinkeep::write(failed, content));
        store.discard(failed);
        QCOMPARE(names(folder), QStringList {u"index.json"_s});
    }

    // Only the store's own files are ever deleted: a damaged list leads
    // nowhere else, and what the user put in the folder stays.
    void storeTouchesOnlyItsOwn()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString folder = temp.filePath(u"pins"_s);
        const QString outside = temp.filePath(u"outside.png"_s);
        QVERIFY(sample({8, 8}, Qt::green).save(outside, "PNG"));

        pinkeep::Content content;
        content.picture = sample({64, 48}, Qt::red);
        quint64 good = 0, lost = 0;
        {
            pinkeep::Store store(folder);
            good = keep(store, {}, content);
            lost = keep(store, {}, content);
            QVERIFY(good && lost);
            QVERIFY(QFile::remove(store.find(lost)->files.picture)); // its picture went missing
        }
        const QDir dir(folder);
        QVERIFY(dir.mkdir(u"sub"_s));
        const auto put = [&](const QString& name) {
            QFile file(dir.filePath(name));
            return file.open(QIODevice::WriteOnly) && file.write("x") == 1;
        };
        QVERIFY(put(u"notes.txt"_s)); // the user's
        QVERIFY(put(u"pin-7-3.png"_s)); // ours, named by nothing: a write cut short
        QVERIFY(put(u"pin-7-3-t.txt"_s));
        QVERIFY(put(u"pin-x-3.png"_s)); // not our naming
        QVERIFY(put(u"sub/pin-1-1.png"_s)); // not directly in the folder

        // A list that names files elsewhere.
        QFile index(dir.filePath(u"index.json"_s));
        QVERIFY(index.open(QIODevice::ReadOnly));
        QJsonObject root = QJsonDocument::fromJson(index.readAll()).object();
        index.close();
        QJsonArray items = root.value(u"items"_s).toArray();
        QJsonObject evil = items.at(0).toObject();
        evil.insert(u"id"_s, 40);
        evil.insert(u"picture"_s, u"../outside.png"_s);
        items.append(evil);
        QJsonObject absolute = evil;
        absolute.insert(u"id"_s, 41);
        absolute.insert(u"picture"_s, outside);
        items.append(absolute);
        root.insert(u"items"_s, items);
        QVERIFY(index.open(QIODevice::WriteOnly | QIODevice::Truncate));
        index.write(QJsonDocument(root).toJson());
        index.close();

        pinkeep::Store store(folder);
        store.load();
        QCOMPARE(store.items().size(), 1);
        QVERIFY(store.find(good) && !store.find(lost) && !store.find(40) && !store.find(41));
        QVERIFY(QFileInfo::exists(outside));
        QVERIFY(!dir.exists(u"pin-7-3.png"_s) && !dir.exists(u"pin-7-3-t.txt"_s));
        QVERIFY(dir.exists(u"notes.txt"_s) && dir.exists(u"pin-x-3.png"_s) && dir.exists(u"sub/pin-1-1.png"_s));

        store.clear();
        QVERIFY(store.items().isEmpty());
        QCOMPARE(names(folder), (QStringList {u"index.json"_s, u"notes.txt"_s, u"pin-x-3.png"_s, u"sub"_s}));
        QVERIFY(QFileInfo::exists(outside));
        pinkeep::Store empty(folder);
        empty.load();
        QVERIFY(empty.items().isEmpty());
    }

    // A pin stays where it was while enough of it shows; else onto the nearest monitor.
    void reachablePlace()
    {
        const std::vector<QRect> one {QRect(0, 0, 2560, 1540)};
        const std::vector<QRect> two {QRect(0, 0, 2560, 1540), QRect(2560, 200, 1920, 1040)};
        QCOMPARE(pinkeep::reachable(QRect(100, 100, 400, 300), one), QPoint(100, 100));
        // Half off the edge, as the user left it.
        QCOMPARE(pinkeep::reachable(QRect(-300, 100, 400, 300), one), QPoint(-300, 100));
        QCOMPARE(pinkeep::reachable(QRect(2400, 1400, 400, 300), one), QPoint(2400, 1400));
        // Only a sliver shows: back in.
        QCOMPARE(pinkeep::reachable(QRect(-390, 100, 400, 300), one), QPoint(0, 100));
        QCOMPARE(pinkeep::reachable(QRect(100, 1530, 400, 300), one), QPoint(100, 1240));
        // On the second monitor, which is there, and which is gone.
        QCOMPARE(pinkeep::reachable(QRect(3000, 500, 400, 300), two), QPoint(3000, 500));
        QCOMPARE(pinkeep::reachable(QRect(3000, 500, 400, 300), one), QPoint(2160, 500));
        QCOMPARE(pinkeep::reachable(QRect(-1800, -900, 400, 300), two), QPoint(0, 0));
        // Larger than the monitor: its top left on it.
        QCOMPARE(pinkeep::reachable(QRect(9000, 9000, 4000, 3000), one), QPoint(0, 0));
        // A small one needs only itself to show.
        QCOMPARE(pinkeep::reachable(QRect(2540, 10, 20, 20), one), QPoint(2540, 10));
        QCOMPARE(pinkeep::reachable(QRect(2550, 10, 20, 20), one), QPoint(2540, 10));
        QCOMPARE(pinkeep::reachable(QRect(100, 100, 400, 300), {}), QPoint(100, 100));
    }

    // The real manager: pins made and changed are kept as they are, come back
    // in another manager without the focus, and a closed one does not.
    void managerBringsPinsBack()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString folder = temp.filePath(u"pins"_s);
        const QImage red = sample({64, 48}, Qt::red);
        const QImage blue = sample({80, 56}, Qt::blue);
        const QImage green = sample({96, 40}, Qt::darkGreen);
        QString groups, workId;
        QPoint blueAt;
        {
            PinManager manager({});
            manager.setKeepFolder(folder);
            QVERIFY(manager.keeping());
            const auto work = manager.createGroup(u"工作"_s);
            QVERIFY(work);
            workId = work->id;
            groups = manager.groups().serializeGroups();
            PinWindow* a = manager.pin(red, {60, 80});
            PinWindow* b = manager.pin(blue, {200, 80}, true, QByteArray("project bytes"));
            PinWindow* c = manager.pinFitted(green, {360, 80}, {370, 90}, false, u"copied words"_s);
            QVERIFY(a && b && c);
            a->flip(true); // its picture changes: kept as it is now
            a->setTopmost(false);
            a->setFramed(false);
            manager.movePinToGroup(b, workId);
            blueAt = b->fullOrigin();
            c->collapse(PinForm::Tile);
            manager.flushKept();
            QCOMPARE(QDir(folder).entryList({u"pin-*.png"_s}, QDir::Files).size(), 3);
        } // the manager goes (Win顺 quits): its pins stay kept

        {
            PinManager manager({});
            manager.loadGroups(groups, QString());
            manager.setKeepFolder(folder);
            bool done = false;
            manager.restoreKept([&] { done = true; });
            QTRY_VERIFY(done);
            QCOMPARE(manager.count(), 3);
            PinWindow* a = pinOfSize(manager, red.size());
            PinWindow* b = pinOfSize(manager, blue.size());
            PinWindow* c = pinOfSize(manager, green.size());
            QVERIFY(a && b && c);
            for (PinWindow* pin : manager.all())
                QVERIFY2(::GetForegroundWindow() != pin->hwnd(), "a pin that came back took the focus");

            QVERIFY(samePixels(a->image(), red.flipped(Qt::Horizontal)));
            QCOMPARE(a->fullOrigin(), QPoint(60, 80));
            QVERIFY(!a->topmost() && !a->framed());
            QVERIFY((::GetWindowLongPtrW(a->hwnd(), GWL_EXSTYLE) & WS_EX_TOPMOST) == 0);
            QVERIFY(a->visibleNow() && ::IsWindowVisible(a->hwnd()));

            QVERIFY(samePixels(b->image(), blue));
            QCOMPARE(b->project(), QByteArray("project bytes"));
            QCOMPARE(b->groupId(), workId);
            QCOMPARE(b->fullOrigin(), blueAt);
            QVERIFY(b->screenshot() && b->topmost() && b->framed());
            QVERIFY(b->groupHidden() && !::IsWindowVisible(b->hwnd())); // the default group shows

            QCOMPARE(c->form(), PinForm::Tile);
            QCOMPARE(c->copiedText(), u"copied words"_s);
            QVERIFY(!c->screenshot());
            c->expand();
            QVERIFY(samePixels(c->image(), green));

            // Closed by the user: not one that comes back. A new one is.
            a->close();
            QTRY_COMPARE(manager.count(), 2);
            QVERIFY(manager.pin(sample({30, 30}, Qt::yellow), {500, 80}));
            manager.flushKept();
            QCOMPARE(QDir(folder).entryList({u"pin-*.png"_s}, QDir::Files).size(), 3);
        }
        {
            PinManager manager({});
            manager.loadGroups(groups, PinGroupStore::kAllGroupsToken.toString());
            manager.setKeepFolder(folder);
            bool done = false;
            manager.restoreKept([&] { done = true; });
            QTRY_VERIFY(done);
            QCOMPARE(manager.count(), 3);
            QVERIFY(!pinOfSize(manager, red.size()));
            PinWindow* c = pinOfSize(manager, green.size());
            QVERIFY(c && c->form() == PinForm::Full && c->copiedText() == u"copied words"_s);
            QVERIFY(pinOfSize(manager, {30, 30}));
            QVERIFY(::IsWindowVisible(pinOfSize(manager, blue.size())->hwnd())); // all groups show
            // Not kept any more: nothing of them stays on the disk, the pins stay on the screen.
            manager.setKeepFolder({});
            QVERIFY(!manager.keeping());
            QCOMPARE(manager.count(), 3);
            QCOMPARE(names(folder), QStringList {u"index.json"_s});
            manager.closeAll();
        }
        pinkeep::Store store(folder);
        store.load();
        QVERIFY(store.items().isEmpty());
    }

    // What only the list can say: a zoom, an opacity, two sides, a click-through
    // pin, a tab on the top edge, a monitor that is no longer there.
    void managerRestoresEveryPart()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString folder = temp.filePath(u"pins"_s);
        const QImage original = sample({100, 60}, Qt::darkCyan);
        const QImage translated = sample({100, 60}, Qt::darkMagenta);
        const QImage tabbed = sample({90, 70}, Qt::darkYellow);
        const QImage faraway = sample({70, 50}, Qt::gray);
        {
            pinkeep::Store store(folder);
            pinkeep::State zoomed;
            zoomed.origin = QPoint(80, 300);
            zoomed.zoom = 2.0;
            zoomed.opacity = 0.5;
            zoomed.clickThrough = true;
            zoomed.translationShown = true;
            pinkeep::Content two;
            two.picture = original;
            two.translated = translated;
            two.words = u"译文"_s;
            QVERIFY(keep(store, zoomed, two));

            pinkeep::State edge;
            edge.origin = QPoint(400, 300);
            edge.form = PinForm::Edge;
            edge.tab = QPoint(700, 0);
            pinkeep::Content tab;
            tab.picture = tabbed;
            QVERIFY(keep(store, edge, tab));

            pinkeep::State gone;
            gone.origin = QPoint(-60000, 52000); // on a monitor unplugged since
            gone.sourcePath = u"D:/pictures/far.png"_s;
            pinkeep::Content distant;
            distant.picture = faraway;
            QVERIFY(keep(store, gone, distant));
        }
        PinManager manager({});
        manager.setKeepFolder(folder);
        bool done = false;
        manager.restoreKept([&] { done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(manager.count(), 3);

        PinWindow* two = pinOfSize(manager, original.size());
        QVERIFY(two);
        QCOMPARE(two->zoom(), 2.0);
        QCOMPARE(two->opacity(), 0.5);
        QCOMPARE(two->pictureRect(), QRect(80, 300, 200, 120));
        QVERIFY(two->clickThrough() && manager.watching());
        QVERIFY(two->hasOtherSide() && two->translationShown());
        QCOMPARE(two->translatedWords(), u"译文"_s);
        QVERIFY(samePixels(two->image(), translated));
        QVERIFY(samePixels(two->originalImage(), original));

        PinWindow* tab = pinOfSize(manager, tabbed.size());
        QVERIFY(tab);
        QCOMPARE(tab->form(), PinForm::Edge);
        QVERIFY(tab->edgeTab().has_value());
        QCOMPARE(tab->fullOrigin(), QPoint(400, 300));

        PinWindow* moved = pinOfSize(manager, faraway.size());
        QVERIFY(moved);
        QCOMPARE(moved->sourcePath(), u"D:/pictures/far.png"_s);
        const RECT rect {moved->pictureRect().left(), moved->pictureRect().top(), moved->pictureRect().right() + 1,
            moved->pictureRect().bottom() + 1};
        // The pins' pixels are physical, whatever this thread's awareness.
        const DPI_AWARENESS_CONTEXT previous = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const HMONITOR monitor = ::MonitorFromRect(&rect, MONITOR_DEFAULTTONULL);
        if (previous)
            ::SetThreadDpiAwarenessContext(previous);
        QVERIFY2(monitor != nullptr, "the pin is on no monitor");

        // Nothing changed: nothing is written again.
        const QStringList before = names(folder);
        manager.flushKept();
        QCOMPARE(names(folder), before);
        // Turned over, it comes back that way; its pictures are the same files.
        two->showOtherSide();
        manager.flushKept();
        QCOMPARE(names(folder), before);
        pinkeep::Store store(folder);
        store.load();
        const auto item = std::ranges::find(store.items(), original.size(), &pinkeep::Item::size);
        QVERIFY(item != store.items().end());
        QVERIFY(!item->state.translationShown);
        // The pins go with the manager here: all three stay kept.
        QCOMPARE(store.items().size(), 3);
    }

    // The list held by another program as it is read: the pictures stay, and come back the next time.
    void heldIndexKeepsThePictures()
    {
        QTemporaryDir temp;
        const QString folder = temp.filePath(u"pins"_s);
        pinkeep::State s;
        pinkeep::Content c;
        c.picture = sample({40, 30}, Qt::red);
        {
            pinkeep::Store store(folder);
            QVERIFY(keep(store, s, c));
        }
        const QStringList before = names(folder);
        FileHold hold(QDir(folder).filePath(u"index.json"_s));
        QVERIFY(hold.held());
        pinkeep::Store store(folder);
        store.load();
        QVERIFY(store.items().isEmpty());
        hold.let();
        QCOMPARE(names(folder), before);
        c.picture = sample({50, 20}, Qt::blue); // a pin of this run: beside the old ones, not over them
        QVERIFY(keep(store, s, c));
        store.save();
        pinkeep::Store again(folder);
        again.load();
        QCOMPARE(again.items().size(), 1);
        QCOMPARE(again.items().first().size, QSize(40, 30));
        QVERIFY(samePixels(QImage(again.items().first().files.picture), sample({40, 30}, Qt::red)));
    }

    // #786 #8: corrupt index.json is backed up and existing pin-* files are not wiped.
    void corruptIndexBacksUpAndKeepsPinFiles()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString folder = temp.filePath(u"pins"_s);
        {
            pinkeep::Store store(folder);
            pinkeep::State s;
            pinkeep::Content c;
            c.picture = sample({40, 30}, Qt::red);
            QVERIFY(keep(store, s, c));
        }
        const QStringList beforePngs = QDir(folder).entryList({u"pin-*.png"_s}, QDir::Files);
        QCOMPARE(beforePngs.size(), 1);

        QFile idx(QDir(folder).filePath(u"index.json"_s));
        QVERIFY(idx.open(QIODevice::WriteOnly | QIODevice::Truncate));
        idx.write("{ truncated json");
        idx.close();

        pinkeep::Store store(folder);
        store.load();
        QVERIFY(store.items().isEmpty());
        QCOMPARE(QDir(folder).entryList({u"pin-*.png"_s}, QDir::Files), beforePngs);
        QCOMPARE(QDir(folder).entryList({u"index.corrupt-*.json"_s}, QDir::Files).size(), 1);
    }
};

QTEST_MAIN(PinKeepTest)
#include "tst_pinkeep.moc"
