#include "PinGroups.h"
#include "PinManager.h"

#include <QImage>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace ws::capture;

namespace ws::shell {
struct CapturedSaveCall {
    QString title;
    QString fileName;
    std::vector<SaveFileFilter> filters;
    int defaultIndex = -1;
};
CapturedSaveCall g_lastSaveCall;
QString g_saveReturn;

int popupMenu(HWND, const std::vector<MenuItem>&, POINT, std::function<void()>) { return 0; }
QString pickSaveFile(HWND, const QString&, const QString&, const QString&, const QString&) { return {}; }
QString pickSaveFile(HWND, const QString& title, const QString& fileName, const std::vector<SaveFileFilter>& filters,
    int defaultFilterIndex, const ShowSaveDialog&)
{
    g_lastSaveCall = {title, fileName, filters, defaultFilterIndex};
    return g_saveReturn;
}
} // namespace ws::shell

namespace {

QImage sampleImage(QColor color)
{
    QImage img(48, 48, QImage::Format_ARGB32_Premultiplied);
    img.fill(color);
    return img;
}

} // namespace

class PinGroupsTest : public QObject {
    Q_OBJECT

private slots:
    void storeCrudAndValidation()
    {
        PinGroupStore store;
        QCOMPARE(store.groups().size(), std::size_t {1});
        QCOMPARE(store.groups().front().id, QString());
        QVERIFY(!store.hasCustomGroups());
        QCOMPARE(store.activeGroupId(), QString());
        QVERIFY(!store.showingAll());
        QCOMPARE(store.targetGroupForNewPin(), QString());

        // Reject empty, built-in names, and overly long names.
        QString err;
        QVERIFY(!store.createGroup(u"   "_s, &err).has_value());
        QVERIFY(!err.isEmpty());
        QVERIFY(!store.createGroup(u"默认"_s, &err).has_value());
        QVERIFY(!store.createGroup(u"Default"_s, &err).has_value());
        QVERIFY(!store.createGroup(QString(PinGroupStore::kMaxNameLength + 1, u'a'), &err).has_value());

        // Create and trim custom groups, deduplicating case-insensitively.
        const auto work = store.createGroup(u"  工作  "_s, &err);
        QVERIFY(work.has_value());
        QCOMPARE(work->name, u"工作"_s);
        QVERIFY(!work->id.isEmpty());
        QVERIFY(store.hasCustomGroups());

        const auto design = store.createGroup(u"Design"_s, &err);
        QVERIFY(design.has_value());
        QVERIFY(design->id != work->id);
        QVERIFY(!store.createGroup(u"design"_s, &err).has_value());

        // Rename validation and update.
        QVERIFY(!store.renameGroup(QString(), u"New"_s, &err));
        QVERIFY(!store.renameGroup(design->id, u"工作"_s, &err));
        QVERIFY(store.renameGroup(design->id, u"设计稿"_s, &err));
        QCOMPARE(store.nameOf(design->id), u"设计稿"_s);

        // Suggested names avoid collisions.
        const auto g1 = store.createGroup(store.suggestedNewName(), &err);
        QVERIFY(g1.has_value());
        QVERIFY(store.suggestedNewName() != g1->name);

        // Deleting active group resets active back to default.
        store.setActiveGroup(work->id);
        QCOMPARE(store.activeGroupId(), work->id);
        QVERIFY(store.deleteGroup(work->id));
        QCOMPARE(store.activeGroupId(), QString());
        QVERIFY(!store.contains(work->id));
        QVERIFY(!store.deleteGroup(QString()));

        // Enforce maximum custom groups limit.
        while (static_cast<int>(store.customGroups().size()) < PinGroupStore::kMaxCustomGroups)
            QVERIFY(store.createGroup(u"组%1"_s.arg(store.customGroups().size() + 100)).has_value());
        QVERIFY(!store.createGroup(u"超出上限"_s, &err).has_value());
        QVERIFY(!err.isEmpty());
    }

    void storeCyclingAndSerialization()
    {
        PinGroupStore store;
        QVERIFY(!store.nextGroupId().has_value()); // no custom groups yet

        const auto a = store.createGroup(u"工作"_s);
        const auto b = store.createGroup(u"参考"_s);
        QVERIFY(a && b);

        // Cycle: default -> a -> b -> default.
        QCOMPARE(store.nextGroupId(), std::optional<QString>(a->id));
        store.setActiveGroup(a->id);
        QCOMPARE(store.nextGroupId(), std::optional<QString>(b->id));
        store.setActiveGroup(b->id);
        QCOMPARE(store.nextGroupId(), std::optional<QString>(QString()));

        // From "show all" view, cycling lands on the first custom group.
        store.setShowingAll(true);
        QCOMPARE(store.activeStateToken(), u"*"_s);
        QCOMPARE(store.targetGroupForNewPin(), QString());
        QCOMPARE(store.nextGroupId(), std::optional<QString>(a->id));

        // JSON round-trip preserves order, ids, names, and advances id allocator.
        const QString json = store.serializeGroups();
        PinGroupStore reloaded;
        reloaded.loadGroups(json);
        reloaded.setActiveStateToken(b->id);
        QCOMPARE(reloaded.customGroups().size(), std::size_t {2});
        QCOMPARE(reloaded.nameOf(a->id), u"工作"_s);
        QCOMPARE(reloaded.nameOf(b->id), u"参考"_s);
        QCOMPARE(reloaded.activeGroupId(), b->id);
        const auto c = reloaded.createGroup(u"第三个"_s);
        QVERIFY(c.has_value());
        QVERIFY(c->id != a->id && c->id != b->id);

        // Unknown/malformed active token and malformed JSON degrade cleanly.
        reloaded.loadGroups(u"not-json"_s);
        QVERIFY(!reloaded.hasCustomGroups());
        QCOMPARE(reloaded.activeGroupId(), QString());
        reloaded.setActiveStateToken(u"missing-id"_s);
        QCOMPARE(reloaded.activeGroupId(), QString());
    }

    // [Capture] PinFrame and OcrMergeLines: the pins made later and, when the
    // setting changes, those there; told the value it has (any other setting
    // saved), a pin's own choice from its menu stays.
    void pinManagerFrameAndMergedWords()
    {
        QStringList copied;
        PinManager::Callbacks cb;
        cb.copyText = [&](const QString& text) { copied.append(text); };
        PinManager manager(std::move(cb));
        PinWindow* first = manager.pin(sampleImage(Qt::red), {40, 40});
        QVERIFY(first && first->framed());
        manager.setFramed(true); // unchanged
        first->setFramed(false); // its menu
        manager.setFramed(true);
        QVERIFY(!first->framed());
        manager.setFramed(false);
        PinWindow* second = manager.pin(sampleImage(Qt::blue), {80, 80});
        QVERIFY(second && !second->framed());
        QCOMPARE(second->windowRect(), second->pictureRect());
        second->setFramed(true);
        manager.setFramed(false);
        QVERIFY(second->framed());
        manager.setFramed(true);
        QVERIFY(first->framed() && second->framed());

        const auto lineAt = [](const QString& text, qreal y) {
            RedactLine line;
            line.text = text;
            line.quad = QPolygonF({QPointF(4, y), QPointF(60, y), QPointF(60, y + 12), QPointF(4, y + 12)});
            return line;
        };
        first->setRecognizedLines({lineAt(u"这一段还没"_s, 4), lineAt(u"说完。"_s, 20)});
        QVERIFY(first->copyAllRecognizedText());
        QCOMPARE(copied, QStringList {u"这一段还没\n说完。"_s});
        manager.setMergeLines(true);
        QVERIFY(first->copyAllRecognizedText());
        QCOMPARE(copied.last(), u"这一段还没说完。"_s);
        manager.closeAll();
    }

    void pinManagerGroupVisibilityAndMove()
    {
        int groupsChangedCount = 0;
        QStringList notices;
        PinManager::Callbacks cb;
        cb.groupsChanged = [&] { ++groupsChangedCount; };
        cb.groupNotice = [&](const QString& text) { notices.append(text); };

        PinManager manager(std::move(cb));
        PinWindow* pDefault = manager.pin(sampleImage(Qt::red), {40, 40});
        QVERIFY(pDefault != nullptr);
        QCOMPARE(pDefault->groupId(), QString());
        QVERIFY(!pDefault->groupHidden());
        QVERIFY(pDefault->visibleNow());

        // Create two custom groups and switch to "工作".
        const auto work = manager.createGroup(u"工作"_s);
        const auto ref = manager.createGroup(u"参考"_s);
        QVERIFY(work && ref);
        QVERIFY(groupsChangedCount >= 2);

        manager.switchGroup(work->id);
        QVERIFY(pDefault->groupHidden());
        QVERIFY(!pDefault->visibleNow());

        // New pins created while "工作" is active belong to "工作".
        PinWindow* pWork1 = manager.pin(sampleImage(Qt::green), {120, 40});
        PinWindow* pWork2 = manager.pin(sampleImage(Qt::blue), {200, 40});
        QVERIFY(pWork1 && pWork2);
        QCOMPARE(pWork1->groupId(), work->id);
        QCOMPARE(pWork2->groupId(), work->id);
        QVERIFY(!pWork1->groupHidden());
        QCOMPARE(manager.pinCountInGroup(QString()), 1);
        QCOMPARE(manager.pinCountInGroup(work->id), 2);
        QCOMPARE(manager.visiblePinCount(), 2);

        // Moving a pin out of the active group hides it and notifies the user.
        manager.movePinToGroup(pWork2, ref->id);
        QCOMPARE(pWork2->groupId(), ref->id);
        QVERIFY(pWork2->groupHidden());
        QCOMPARE(manager.pinCountInGroup(ref->id), 1);
        QCOMPARE(manager.visiblePinCount(), 1);
        QVERIFY(!notices.isEmpty() && notices.last().contains(u"参考"_s));

        // closeOthers only closes other pins in the currently visible group, never hidden groups!
        PinWindow* pWorkExtra = manager.pin(sampleImage(Qt::yellow), {280, 40});
        QVERIFY(pWorkExtra != nullptr);
        manager.closeOthers(pWork1);
        QCoreApplication::processEvents();
        QVERIFY(manager.contains(pWork1));
        QVERIFY(!manager.contains(pWorkExtra));
        QVERIFY(manager.contains(pDefault)); // hidden default group preserved!
        QVERIFY(manager.contains(pWork2)); // hidden ref group preserved!

        // showAllGroups makes every group's pins visible simultaneously.
        manager.showAllGroups();
        QVERIFY(!pDefault->groupHidden());
        QVERIFY(!pWork1->groupHidden());
        QVERIFY(!pWork2->groupHidden());
        QCOMPARE(manager.visiblePinCount(), 3);

        // cycleGroup from showAll jumps to the first custom group ("工作") and un-hides global hide.
        manager.setAllHidden(true);
        QVERIFY(manager.allHidden());
        const auto cycled = manager.cycleGroup();
        QCOMPARE(cycled, std::optional<QString>(work->id));
        QVERIFY(!manager.allHidden());
        QVERIFY(!pWork1->groupHidden());
        QVERIFY(pDefault->groupHidden());

        // deleteGroup rescues pins back to default non-destructively.
        QVERIFY(manager.deleteGroup(work->id));
        QCOMPARE(manager.groups().activeGroupId(), QString());
        QCOMPARE(pWork1->groupId(), QString());
        QVERIFY(!pWork1->groupHidden());
        QVERIFY(!pDefault->groupHidden());
        QVERIFY(pWork2->groupHidden()); // still safely in "参考"

        manager.closeAll();
        QCoreApplication::processEvents();
        QCOMPARE(manager.count(), 0);
    }

    // GitHub #806: single pins out of sight without closing them, and the ways back.
    void singlePinsPutAwayAndBack()
    {
        int told = 0;
        QString pick;
        QStringList offered;
        PinManager::Callbacks cb;
        cb.noneLeft = [&] { ++told; };
        cb.popupMenu = [&](HWND, const std::vector<ws::shell::MenuItem>& items, POINT) {
            offered.clear();
            int chosen = 0;
            for (const auto& item : items) {
                if (item.enabled)
                    offered.append(item.text);
                if (item.text == pick)
                    chosen = item.id;
            }
            return chosen;
        };
        PinManager manager(std::move(cb));
        const auto menu = [&](PinWindow* pin, const QString& text) {
            pick = text;
            ::SendMessageW(pin->hwnd(), WM_CONTEXTMENU, reinterpret_cast<WPARAM>(pin->hwnd()), MAKELPARAM(100, 100));
        };
        PinWindow* a = manager.pin(sampleImage(Qt::red), {40, 40});
        menu(a, {});
        QVERIFY(offered.contains(u"隐藏"_s) && !offered.contains(u"隐藏其他"_s)); // there are no others
        PinWindow* b = manager.pin(sampleImage(Qt::green), {120, 40});
        PinWindow* c = manager.pin(sampleImage(Qt::blue), {200, 40});

        menu(a, u"隐藏"_s);
        QVERIFY(!a->visibleNow() && !::IsWindowVisible(a->hwnd()) && b->visibleNow() && c->visibleNow());
        QCOMPARE(manager.count(), 3);
        QCOMPARE(told, 0); // the others' menus show the way back
        menu(b, u"隐藏其他"_s);
        QVERIFY(b->visibleNow() && !c->visibleNow());
        QCOMPARE(manager.putAwayCount(), 2);

        // A new pin leaves them away; 关闭其他 closes none the user does not see.
        PinWindow* d = manager.pin(sampleImage(Qt::yellow), {280, 40});
        QVERIFY(!a->visibleNow() && !c->visibleNow());
        manager.closeOthers(b);
        QCoreApplication::processEvents();
        QVERIFY(!manager.contains(d) && manager.contains(a) && manager.contains(c));
        menu(b, u"显示隐藏的贴图（2）"_s);
        QVERIFY(a->visibleNow() && b->visibleNow() && c->visibleNow());
        QCOMPARE(manager.putAwayCount(), 0);

        // The last in sight: said once where they come back; the one key shows all of them.
        manager.putOthersAway(a);
        manager.putAway(a);
        QVERIFY(manager.noneInSight());
        manager.toggleAll();
        QVERIFY(a->visibleNow() && b->visibleNow() && c->visibleNow() && !manager.noneInSight());
        manager.toggleAll();
        QVERIFY(manager.allHidden() && !a->visibleNow());
        manager.toggleAll();
        QVERIFY(a->visibleNow());
        manager.putOthersAway(a);
        manager.putAway(a);
        QCOMPARE(told, 1);
        manager.closeAll();
        QCoreApplication::processEvents();
        QCOMPARE(manager.count(), 0);
    }

    void pinContextMenuOffersSaveAsPdfAndMultiFormatSaveAs()
    {
        QString menuPickText;
        std::vector<ws::shell::MenuItem> lastMenu;
        QString savedPath;
        int saveCalls = 0;

        PinManager::Callbacks cb;
        cb.popupMenu = [&](HWND, const std::vector<ws::shell::MenuItem>& items, POINT) {
            lastMenu = items;
            for (const auto& item : items) {
                if (item.text == menuPickText)
                    return item.id;
            }
            return 0;
        };
        cb.save = [&](const QImage& img, const PictureTarget& target) {
            const auto& path = target.path;
            if (!img.isNull()) {
                ++saveCalls;
                savedPath = path;
            }
        };

        PinManager manager(std::move(cb));
        PinWindow* pin = manager.pin(sampleImage(Qt::blue), {80, 80});
        QVERIFY(pin != nullptr);
        pin->setSourcePath(u"C:\\work\\report.jpg"_s);

        // 1) "保存为 PDF…" selects PDF filter (index 1) and keeps source stem ("report.pdf").
        menuPickText = u"保存为 PDF…"_s;
        ws::shell::g_lastSaveCall = {};
        ws::shell::g_saveReturn = u"C:\\out\\report.pdf"_s;
        ::SendMessageW(pin->hwnd(), WM_CONTEXTMENU, reinterpret_cast<WPARAM>(pin->hwnd()), MAKELPARAM(100, 100));

        bool foundPdfItem = false;
        for (const auto& item : lastMenu) {
            if (item.text == u"保存为 PDF…"_s) {
                foundPdfItem = true;
                QCOMPARE(item.glyph, u"ph:file-pdf"_s);
            }
        }
        QVERIFY(foundPdfItem);
        QCOMPARE(ws::shell::g_lastSaveCall.title, u"保存为 PDF"_s);
        QCOMPARE(ws::shell::g_lastSaveCall.fileName, u"report.pdf"_s);
        QCOMPARE(ws::shell::g_lastSaveCall.filters.size(), std::size_t(6));
        QCOMPARE(ws::shell::g_lastSaveCall.defaultIndex, 1);
        QCOMPARE(ws::shell::g_lastSaveCall.filters[1].extension, u"pdf"_s);
        QCOMPARE(saveCalls, 1);
        QCOMPARE(savedPath, u"C:\\out\\report.pdf"_s);

        // 2) "另存为…" offers all 6 formats (including PDF) and defaults to source format (JPEG = index 2).
        menuPickText = u"另存为…"_s;
        ws::shell::g_lastSaveCall = {};
        ws::shell::g_saveReturn = u"C:\\out\\report.jpg"_s;
        ::SendMessageW(pin->hwnd(), WM_CONTEXTMENU, reinterpret_cast<WPARAM>(pin->hwnd()), MAKELPARAM(100, 100));
        QCOMPARE(ws::shell::g_lastSaveCall.fileName, u"report.jpg"_s);
        QCOMPARE(ws::shell::g_lastSaveCall.filters.size(), std::size_t(6));
        QCOMPARE(ws::shell::g_lastSaveCall.defaultIndex, 2);
        QCOMPARE(saveCalls, 2);
        QCOMPARE(savedPath, u"C:\\out\\report.jpg"_s);

        // A WebP pinned is saved as a WebP.
        pin->setSourcePath(u"C:\\work\\report.webp"_s);
        ::SendMessageW(pin->hwnd(), WM_CONTEXTMENU, reinterpret_cast<WPARAM>(pin->hwnd()), MAKELPARAM(100, 100));
        QCOMPARE(ws::shell::g_lastSaveCall.fileName, u"report.webp"_s);

        manager.closeAll();
        QCoreApplication::processEvents();
    }

    // 透明度 in a pin's menu, where Ctrl+wheel's opacity can be found: the
    // steps with the pin's own checked, one the wheel put between them too.
    void pinMenuSetsTheOpacity()
    {
        std::vector<ws::shell::MenuItem> lastMenu;
        QString pick;
        PinManager::Callbacks cb;
        cb.popupMenu = [&](HWND, const std::vector<ws::shell::MenuItem>& items, POINT) {
            lastMenu = items;
            for (const auto& item : items) {
                for (const auto& child : item.children) {
                    if (!pick.isEmpty() && child.text == pick && child.enabled)
                        return child.id;
                }
            }
            return 0;
        };
        PinManager manager(std::move(cb));
        PinWindow* pin = manager.pin(sampleImage(Qt::blue), {80, 80});
        QVERIFY(pin != nullptr);
        const auto open = [&](const QString& choose) {
            pick = choose;
            ::SendMessageW(pin->hwnd(), WM_CONTEXTMENU, reinterpret_cast<WPARAM>(pin->hwnd()), MAKELPARAM(100, 100));
        };
        const auto opacityMenu = [&]() -> const ws::shell::MenuItem* {
            const auto at = std::ranges::find(lastMenu, u"ph:drop-half"_s, &ws::shell::MenuItem::glyph);
            return at == lastMenu.end() ? nullptr : &*at;
        };
        const auto steps = [](const ws::shell::MenuItem& menu) {
            QStringList shown;
            for (const auto& step : menu.children) {
                if (step.id)
                    shown << (step.checked ? u"*"_s : QString()) + step.text;
            }
            return shown;
        };

        open({});
        const ws::shell::MenuItem* menu = opacityMenu();
        QVERIFY(menu);
        QCOMPARE(menu->text, u"透明度"_s);
        QCOMPARE(steps(*menu), (QStringList {u"*100%"_s, u"80%"_s, u"60%"_s, u"40%"_s, u"20%"_s}));
        QVERIFY(!menu->children.back().enabled); // the line that tells of Ctrl+wheel
        QVERIFY(menu->children.back().text.contains(u"Ctrl"_s));

        open(u"60%"_s);
        QCOMPARE(pin->opacity(), 0.6);

        // A notch of Ctrl+wheel up: 70 %, between two steps, and checked there.
        ::SendMessageW(pin->hwnd(), WM_MOUSEWHEEL, MAKEWPARAM(MK_CONTROL, WHEEL_DELTA), MAKELPARAM(100, 100));
        QCOMPARE(pin->opacity(), 0.7);
        open({});
        menu = opacityMenu();
        QVERIFY(menu);
        QCOMPARE(menu->text, u"透明度 70%"_s);
        QCOMPARE(steps(*menu), (QStringList {u"100%"_s, u"80%"_s, u"*70%"_s, u"60%"_s, u"40%"_s, u"20%"_s}));

        open(u"100%"_s);
        QCOMPARE(pin->opacity(), 1.0);
        manager.closeAll();
        QCoreApplication::processEvents();
    }
};

QTEST_MAIN(PinGroupsTest)
#include "tst_pingroups.moc"
