// 空格预览's keys (core/SpacePreview.h, GitHub #637): which of those typed over
// the files of Explorer are the preview's, and which must reach Explorer.

#include "SpacePreview.h"

#include <QtTest>

using namespace Qt::StringLiterals;

using namespace ws::spacepreview;

namespace {

Context onFiles()
{
    Context c;
    c.files = true;
    return c;
}

Context upOverFiles()
{
    Context c = onFiles();
    c.showing = true;
    return c;
}

constexpr Decision kPass {};
constexpr Decision kShow {Act::Show, true};
constexpr Decision kClose {Act::Close, true};
constexpr Decision kSwallow {Act::None, true};
constexpr Decision kFollow {Act::Follow, false};

} // namespace

class SpacePreviewTest : public QObject {
    Q_OBJECT

private slots:
    void spaceShowsAndCloses()
    {
        Keys keys;
        QCOMPARE(keys.key(kVkSpace, true, onFiles(), 1000), kShow);
        QCOMPARE(keys.lastIgnore(), IgnoreReason::None);
        QCOMPARE(keys.key(kVkSpace, true, upOverFiles(), 1500), kSwallow); // held: once for one press
        QCOMPARE(keys.lastIgnore(), IgnoreReason::AlreadyTaken);
        QCOMPARE(keys.key(kVkSpace, false, upOverFiles(), 1080), kSwallow); // a tap: stays up
        QCOMPARE(keys.key(kVkSpace, true, upOverFiles(), 3000), kClose);
        QCOMPARE(keys.key(kVkSpace, false, Context {}, 3050), kSwallow); // its release goes with it
        QCOMPARE(keys.key(kVkSpace, false, Context {}, 3060), kPass); // one with no press taken does not
    }

    void heldToLookClosesWhenLetGo()
    {
        Keys keys;
        QCOMPARE(keys.key(kVkSpace, true, onFiles(), 1000), kShow);
        QCOMPARE(keys.key(kVkSpace, false, upOverFiles(), 1000 + kPeekMs), kClose);
        // The press that closes it does nothing more when held.
        QCOMPARE(keys.key(kVkSpace, true, upOverFiles(), 5000), kClose);
        QCOMPARE(keys.key(kVkSpace, false, Context {}, 6000), kSwallow);
    }

    // Let go while another window had the keys (the hook never saw it): the
    // next press is a press, not a repeat of that one.
    void aReleaseThatWasNeverSeen()
    {
        Keys keys;
        QCOMPARE(keys.key(kVkSpace, true, onFiles(), 1000), kShow);
        QCOMPARE(keys.key(kVkSpace, true, onFiles(), 5000), kShow);
        // A key really held repeats, the first time after a second at most.
        QCOMPARE(keys.key(kVkSpace, true, upOverFiles(), 6000), kSwallow);
        QCOMPARE(keys.key(kVkSpace, true, upOverFiles(), 6033), kSwallow);
        QCOMPARE(keys.key(kVkSpace, true, upOverFiles(), 6066), kSwallow);
    }

    void anotherKeyCannotRenewALostRelease()
    {
        Keys keys;
        QCOMPARE(keys.key(kVkSpace, true, onFiles(), 1000), kShow);
        keys.frontChanged(); // Space came up while the hook was away.
        QCOMPARE(keys.key(kVkEscape, true, upOverFiles(), 4000), kClose);
        QCOMPARE(keys.key(kVkEscape, false, onFiles(), 4050), kSwallow);
        QCOMPARE(keys.key(kVkSpace, true, onFiles(), 4200), kShow);

        // An unseen Esc release likewise cannot make Esc inert in a new preview.
        QCOMPARE(keys.key(kVkSpace, false, upOverFiles(), 4250), kSwallow);
        QCOMPARE(keys.key(kVkEscape, true, upOverFiles(), 4400), kClose);
        QCOMPARE(keys.key(kVkSpace, true, onFiles(), 7000), kShow);
        QCOMPARE(keys.key(kVkEscape, true, upOverFiles(), 7100), kClose);
    }

    void aSpaceAnywhereElse()
    {
        Keys keys;
        QCOMPARE(keys.key(kVkSpace, true, Context {}, 1000), kPass); // a name being renamed, the address bar
        QCOMPARE(keys.lastIgnore(), IgnoreReason::NotFiles);
        for (const auto& [set, expected] : std::initializer_list<std::pair<bool Context::*, IgnoreReason>> {
                 {&Context::ctrl, IgnoreReason::Modifiers},
                 {&Context::shift, IgnoreReason::Modifiers},
                 {&Context::altOrWin, IgnoreReason::Modifiers},
                 {&Context::dragging, IgnoreReason::Dragging},
                 {&Context::others, IgnoreReason::OthersRunning},
             }) {
            Context c = onFiles();
            c.*set = true;
            QCOMPARE(keys.key(kVkSpace, true, c, 2000), kPass);
            QCOMPARE(keys.lastIgnore(), expected);
            QCOMPARE(keys.key(kVkSpace, false, c, 2010), kPass);
        }
        // QuickLook started while ours is up: Space still closes ours.
        Context c = upOverFiles();
        c.others = true;
        QCOMPARE(keys.key(kVkSpace, true, c, 3000), kClose);
        QCOMPARE(keys.lastIgnore(), IgnoreReason::None);
    }

    void aSpaceInANameBeingTyped()
    {
        Keys keys;
        QCOMPARE(keys.key('M', true, onFiles(), 1000), kPass);
        QCOMPARE(keys.key('Y', true, onFiles(), 1200), kPass);
        QCOMPARE(keys.key(kVkSpace, true, onFiles(), 1600), kPass); // "my "
        QCOMPARE(keys.lastIgnore(), IgnoreReason::TypingCooldown);
        QCOMPARE(keys.key(kVkSpace, false, onFiles(), 1650), kPass);
        QCOMPARE(keys.key(kVkSpace, true, onFiles(), 2500), kPass); // the space went on with the name
        QCOMPARE(keys.lastIgnore(), IgnoreReason::TypingCooldown);
        QCOMPARE(keys.key(kVkSpace, true, onFiles(), 2500 + kTypingMs), kShow); // a pause: done typing
        QCOMPARE(keys.lastIgnore(), IgnoreReason::None);
    }

    void movingOnEndsTheName()
    {
        for (const unsigned vk : {0x28u /* Down */, kVkReturn, kVkEscape, kVkBack}) {
            Keys keys;
            QCOMPARE(keys.key('A', true, onFiles(), 1000), kPass);
            keys.key(vk, true, onFiles(), 1100);
            QCOMPARE(keys.key(kVkSpace, true, onFiles(), 1200), kShow);
        }
        Keys keys;
        keys.key('A', true, onFiles(), 1000);
        keys.frontChanged(); // over to another window and back
        QCOMPARE(keys.key(kVkSpace, true, onFiles(), 1200), kShow);
    }

    void shortcutsAreNotTyping()
    {
        Keys keys;
        Context c = onFiles();
        c.ctrl = true;
        QCOMPARE(keys.key('A', true, c, 1000), kPass); // Ctrl+A, then Space
        QCOMPARE(keys.key(kVkSpace, true, onFiles(), 1100), kShow);
    }

    void whileItIsUp()
    {
        Keys keys;
        for (unsigned vk = kVkPrior; vk <= kVkDown; ++vk) // Page Up/Down, End, Home, the arrows
            QCOMPARE(keys.key(vk, true, upOverFiles(), 1000), kFollow);
        QCOMPARE(keys.key('B', true, upOverFiles(), 1000), kFollow); // jumping to a name
        QCOMPARE(keys.key(kVkReturn, true, upOverFiles(), 3000), (Decision {Act::Close, false})); // Explorer opens it
        QCOMPARE(keys.key(kVkDelete, true, upOverFiles(), 3000), kFollow);
        QCOMPARE(keys.key(kVkF2, true, upOverFiles(), 3000), kPass);
        QCOMPARE(keys.key(kVkEscape, true, upOverFiles(), 3000), kClose);
        QCOMPARE(keys.key(kVkEscape, false, Context {}, 3050), kSwallow);
    }

    void nothingIsTakenWhileItIsNotUp()
    {
        Keys keys;
        for (const unsigned vk : {kVkEscape, kVkReturn, kVkDelete, kVkF2, kVkBack, 0x26u /* Up */, 0x28u /* Down */})
            QCOMPARE(keys.key(vk, true, onFiles(), 1000), kPass);
    }

    void aRenameBoxKeepsItsKeys()
    {
        Keys keys;
        Context c; // the preview up, the focus in a name being renamed
        c.showing = true;
        for (const unsigned vk : {kVkSpace, kVkEscape, kVkReturn, kVkDelete})
            QCOMPARE(keys.key(vk, true, c, 1000), kPass);
    }

    void copiesTheTextPickedAndOtherwiseTheFile()
    {
        Keys keys;
        Context c = upOverFiles();
        c.ctrl = true;
        QCOMPARE(keys.key('C', true, c, 1000), kPass); // Explorer copies the file
        c.textPicked = true;
        QCOMPARE(keys.key('C', true, c, 2000), (Decision {Act::Copy, true}));
        QCOMPARE(keys.key('C', false, c, 2050), kSwallow);
    }

    // GitHub #755: Ctrl+A selects all preview text when a text/Markdown file is
    // shown, and leaves Explorer's Ctrl+A alone otherwise.
    void selectsAllPreviewTextAndOtherwiseLeavesCtrlAAlone()
    {
        Keys keys;
        Context c = upOverFiles();
        c.ctrl = true;
        QCOMPARE(keys.key('A', true, c, 1000), kPass); // picture/archive/folder: Explorer keeps Ctrl+A
        c.hasText = true;
        QCOMPARE(keys.key('A', true, c, 2000), (Decision {Act::SelectAll, true}));
        QCOMPARE(keys.key('A', false, c, 2050), kSwallow);
        c.shift = true;
        QCOMPARE(keys.key('A', true, c, 3000), kPass);
        c.shift = false;
        c.files = false;
        QCOMPARE(keys.key('A', true, c, 4000), kPass);
    }

    void letsGoOfAFileItHoldsBeforeDeleteOrRename()
    {
        Keys keys;
        Context c = upOverFiles();
        c.holdsFile = true;
        QCOMPARE(keys.key(kVkDelete, true, c, 1000), (Decision {Act::Release, true}));
        QCOMPARE(keys.key(kVkDelete, false, c, 1050), kSwallow);
        QCOMPARE(keys.key(kVkF2, true, c, 2000), (Decision {Act::Release, true}));
    }

    void theClockWrapping()
    {
        Keys keys;
        keys.key('A', true, onFiles(), 0xFFFFFF00u);
        QCOMPARE(keys.key(kVkSpace, true, onFiles(), 0x00000010u), kPass); // 272 ms later
        QCOMPARE(keys.key(kVkSpace, true, onFiles(), 0x00001000u), kShow);
    }

    void looksOnlyAtItsKeys()
    {
        QVERIFY(concerns(kVkSpace));
        QVERIFY(concerns('A'));
        QVERIFY(concerns('C'));
        QVERIFY(concerns('J'));
        QVERIFY(concerns('K'));
        QVERIFY(concerns('N'));
        QVERIFY(concerns('P'));
        QVERIFY(concerns('U'));
        QVERIFY(concerns('D'));
        QVERIFY(concerns(kVkOemPlus));
        QVERIFY(concerns(kVkAdd));
        QVERIFY(concerns(kVkOemMinus));
        QVERIFY(concerns(kVkSubtract));
        QVERIFY(concerns('0'));
        QVERIFY(concerns(kVkNumpad0));
        QVERIFY(concerns(kVkF2));
        QVERIFY(!concerns(0x70)); // F1
        QVERIFY(!concerns(0x10)); // Shift
        QVERIFY(!concerns(0x09)); // Tab
    }
    // GitHub #691: folders and types left out of 空格预览.
    void leftOutTypes()
    {
        using ws::spacepreview::skipped;
        const QStringList types {u"exe"_s, u"lnk"_s};
        QVERIFY(skipped(u"C:\\a\\Setup.EXE", false, types, true));
        QVERIFY(skipped(u"C:\\a\\x.lnk", false, types, true));
        QVERIFY(!skipped(u"C:\\a.exe\\readme", false, types, true)); // no extension of its own
        QVERIFY(!skipped(u"C:\\a\\notes.txt", false, types, false));
        QVERIFY(!skipped(u"", false, types, false)); // nothing on disk
        QVERIFY(!skipped(u"C:\\a\\folder.exe", true, types, true)); // a folder is no .exe
        QVERIFY(skipped(u"C:\\a\\folder", true, {}, false));
    }

    // GitHub #762: Left / Right step through files in a single-column list (Details, Content),
    // keeping key repeat alive, while multi-column / desktop views keep their own arrows.
    void leftAndRightStepInSingleColumnView()
    {
        constexpr Decision kStep {Act::Step, true};
        Keys keys;
        Context c = upOverFiles();
        c.singleColumn = true;

        // Press, auto-repeat while held, and release.
        QCOMPARE(keys.key(kVkRight, true, c, 1000), kStep);
        QCOMPARE(keys.key(kVkRight, true, c, 1400), kStep);
        QCOMPARE(keys.key(kVkRight, true, c, 1433), kStep);
        QCOMPARE(keys.key(kVkRight, false, c, 1460), kSwallow);
        QCOMPARE(keys.key(kVkRight, false, c, 1470), kPass);

        QCOMPARE(keys.key(kVkLeft, true, c, 2000), kStep);
        QCOMPARE(keys.key(kVkLeft, false, c, 2040), kSwallow);

        // Multi-column views (Icons, Tiles, List, Desktop): Explorer handles Left / Right itself.
        QCOMPARE(keys.key(kVkLeft, true, upOverFiles(), 3000), kFollow);
        QCOMPARE(keys.key(kVkRight, true, upOverFiles(), 3010), kFollow);

        // Not showing: Left / Right are untouched even in a single-column view.
        Context hidden = onFiles();
        hidden.singleColumn = true;
        QCOMPARE(keys.key(kVkLeft, true, hidden, 3500), kPass);
        QCOMPARE(keys.key(kVkRight, true, hidden, 3510), kPass);

        // Modifiers (Alt+Left Back, Shift+Left, Ctrl+Left) and mouse drag are never taken.
        for (const auto set : {&Context::ctrl, &Context::shift, &Context::altOrWin, &Context::dragging}) {
            Context mod = c;
            mod.*set = true;
            QCOMPARE(keys.key(kVkLeft, true, mod, 4000), kFollow);
            QCOMPARE(keys.key(kVkLeft, false, mod, 4020), kPass);
        }

        // If a modifier is pressed while Right is held, repeat stops stepping but still swallows until release.
        QCOMPARE(keys.key(kVkRight, true, c, 5000), kStep);
        Context altDown = c;
        altDown.altOrWin = true;
        QCOMPARE(keys.key(kVkRight, true, altDown, 5050), kSwallow);
        QCOMPARE(keys.key(kVkRight, false, altDown, 5080), kSwallow);

        // Left / Right also end an in-progress type-to-jump name, just like Up / Down.
        QCOMPARE(keys.key('A', true, c, 6000), kFollow);
        QCOMPARE(keys.key(kVkRight, true, c, 6100), kStep);
        QCOMPARE(keys.key(kVkRight, false, c, 6120), kSwallow);
        QCOMPARE(keys.key(kVkSpace, true, c, 6200), kClose);
        QCOMPARE(keys.key(kVkSpace, false, Context {}, 6220), kSwallow);
    }

    // GitHub #795: Ctrl+J/K/N/P/U/D and Ctrl+arrows/PageUp/PageDown/Home/End scroll or page
    // the preview while plain arrows/PageUp/PageDown keep switching files.
    void ctrlScrollKeysScrollAndPagePreview()
    {
        constexpr Decision kScroll {Act::Scroll, true};
        Keys keys;
        Context c = upOverFiles();
        c.ctrl = true;
        c.canScroll = true;

        for (const unsigned vk : {unsigned('J'), unsigned('N'), unsigned('K'), unsigned('P'), unsigned('U'), unsigned('D'),
                 kVkDown, kVkUp, kVkLeft, kVkRight, kVkNext, kVkPrior}) {
            QCOMPARE(keys.key(vk, true, c, 1000), kScroll);
            QCOMPARE(keys.key(vk, true, c, 1300), kScroll); // auto-repeat keeps scrolling
            QCOMPARE(keys.key(vk, false, c, 1350), kSwallow);
            QCOMPARE(keys.key(vk, false, c, 1360), kPass);
        }
        for (const unsigned vk : {kVkHome, kVkEnd}) {
            QCOMPARE(keys.key(vk, true, c, 2000), kScroll);
            QCOMPARE(keys.key(vk, true, c, 2300), kSwallow); // Home/End do not repeat
            QCOMPARE(keys.key(vk, false, c, 2350), kSwallow);
        }

        // Plain arrows and PageUp/PageDown still go to Explorer to switch files.
        Context plain = upOverFiles();
        plain.canScroll = true;
        QCOMPARE(keys.key(kVkDown, true, plain, 3000), kFollow);
        QCOMPARE(keys.key(kVkNext, true, plain, 3010), kFollow);

        // Non-scrollable preview: Ctrl+J/D pass through, Ctrl+Down follows Explorer.
        Context noScroll = upOverFiles();
        noScroll.ctrl = true;
        QCOMPARE(keys.key('D', true, noScroll, 3500), kPass);
        QCOMPARE(keys.key(kVkDown, true, noScroll, 3510), kFollow);

        // Not showing, or extra modifiers / dragging: never taken.
        Context hidden = onFiles();
        hidden.ctrl = true;
        hidden.canScroll = true;
        QCOMPARE(keys.key('D', true, hidden, 4000), kPass);
        for (const auto set : {&Context::shift, &Context::altOrWin, &Context::dragging}) {
            Context mod = c;
            mod.*set = true;
            QCOMPARE(keys.key('D', true, mod, 4100), kPass);
            QCOMPARE(keys.key(kVkNext, true, mod, 4110), kFollow);
        }
    }

    // GitHub #795: Ctrl++ / Ctrl+= / Ctrl+- / Ctrl+0 zoom a previewed picture.
    void ctrlZoomKeysZoomPicturePreview()
    {
        constexpr Decision kZoom {Act::Zoom, true};
        Keys keys;
        Context c = upOverFiles();
        c.ctrl = true;
        c.canZoom = true;

        for (const unsigned vk : {kVkOemPlus, kVkAdd, kVkOemMinus, kVkSubtract}) {
            QCOMPARE(keys.key(vk, true, c, 1000), kZoom);
            QCOMPARE(keys.key(vk, true, c, 1300), kZoom); // auto-repeat keeps zooming
            QCOMPARE(keys.key(vk, false, c, 1350), kSwallow);
        }
        // Ctrl+Shift+= (Ctrl++ on US layout) zooms in; Ctrl+Shift+- and Ctrl+Shift+0 stay free.
        Context shifted = c;
        shifted.shift = true;
        QCOMPARE(keys.key(kVkOemPlus, true, shifted, 1500), kZoom);
        QCOMPARE(keys.key(kVkOemPlus, false, shifted, 1550), kSwallow);
        QCOMPARE(keys.key(kVkOemMinus, true, shifted, 1600), kPass);
        QCOMPARE(keys.key('0', true, shifted, 1610), kPass);

        for (const unsigned vk : {unsigned('0'), kVkNumpad0}) {
            QCOMPARE(keys.key(vk, true, c, 2000), kZoom);
            QCOMPARE(keys.key(vk, true, c, 2300), kSwallow); // reset does not repeat
            QCOMPARE(keys.key(vk, false, c, 2350), kSwallow);
        }

        // Non-picture preview: zoom keys pass through.
        Context noZoom = upOverFiles();
        noZoom.ctrl = true;
        QCOMPARE(keys.key(kVkOemPlus, true, noZoom, 3000), kPass);
        QCOMPARE(keys.key(kVkOemMinus, true, noZoom, 3010), kPass);
        QCOMPARE(keys.key('0', true, noZoom, 3020), kPass);
    }

    // GitHub #845: resolving the disk entry chosen in a file dialog's Shell view,
    // including hidden extensions, type filters, and Details-view type names.
    void dialogCandidatePicking()
    {
        const auto pick = [](QStringView name, QStringView type, const QStringList& filter,
                              const std::vector<DialogCandidate>& candidates) -> QString {
            const std::optional<DialogCandidate> chosen = pickDialogCandidate(name, type, filter, candidates);
            return chosen ? chosen->path : QString();
        };

        // Single exact file or hidden-extension file or folder.
        const DialogCandidate md {u"C:\\work\\notes.md"_s, u"notes.md"_s, u"notes.md"_s, u"MD 文件"_s, false};
        const DialogCandidate pdfHidden {u"C:\\work\\report.pdf"_s, u"report.pdf"_s, u"report"_s, u"PDF 文档"_s, false};
        const DialogCandidate docxHidden {u"C:\\work\\report.docx"_s, u"report.docx"_s, u"report"_s, u"Word 文档"_s, false};
        const DialogCandidate folder {u"C:\\work\\report"_s, u"report"_s, u"report"_s, u"文件夹"_s, true};
        const DialogCandidate shortcut {u"C:\\work\\MyDoc.lnk"_s, u"MyDoc.lnk"_s, u"MyDoc"_s, u"快捷方式"_s, false};

        QCOMPARE(pick(u"notes.md", {}, {}, {md}), u"C:\\work\\notes.md"_s);
        QCOMPARE(pick(u"report", {}, {}, {pdfHidden}), u"C:\\work\\report.pdf"_s);
        QCOMPARE(pick(u"report", {}, {}, {folder}), u"C:\\work\\report"_s);
        QCOMPARE(pick(u"MyDoc", {}, {}, {shortcut}), u"C:\\work\\MyDoc.lnk"_s);

        // Two hidden-extension files: narrowed by the dialog's file-type filter.
        QCOMPARE(pick(u"report", {}, {u"pdf"_s}, {pdfHidden, docxHidden}), u"C:\\work\\report.pdf"_s);

        // Two hidden-extension files with *.*: narrowed by Details view's System.ItemTypeText.
        QCOMPARE(pick(u"report", u"Word 文档", {}, {pdfHidden, docxHidden}), u"C:\\work\\report.docx"_s);

        // Folder and hidden-extension file sharing a display name: filter keeps folders too,
        // so type text distinguishes them; without type text, ambiguity refuses to guess.
        QCOMPARE(pick(u"report", u"文件夹", {u"pdf"_s}, {folder, pdfHidden}), u"C:\\work\\report"_s);
        QCOMPARE(pick(u"report", u"PDF 文档", {u"pdf"_s}, {folder, pdfHidden}), u"C:\\work\\report.pdf"_s);
        QCOMPARE(pick(u"report", {}, {u"pdf"_s}, {folder, pdfHidden}), QString());
        QCOMPARE(pick(u"report", {}, {}, {pdfHidden, docxHidden}), QString());
        QCOMPARE(pick(u"missing", {}, {}, {md}), QString());
    }
};

QTEST_GUILESS_MAIN(SpacePreviewTest)
#include "tst_spacepreview.moc"
