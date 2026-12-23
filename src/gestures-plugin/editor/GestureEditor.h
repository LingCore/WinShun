// What the settings window changes and shows: the rules, the options of the
// card, the programs. QML reads and writes it; every change that is kept
// goes out as `saveRequested` (EditorLink sends it to the plugin as a
// "save" line) and what the plugin says (applyState) comes back in without
// undoing what was typed since.
#pragma once

#include "RuleModels.h"

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QWindow>
#include <QtQmlIntegration/qqmlintegration.h>



namespace ws::gestureseditor {

class GestureEditor : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Made by the plugin")
    Q_PROPERTY(ws::gestureseditor::RulesModel* rules READ rules CONSTANT)
    Q_PROPERTY(bool chinese READ chinese NOTIFY chineseChanged)
    // Counts every change of the rules: a binding that reads it reads them again.
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)
    Q_PROPERTY(bool trail READ trail WRITE setTrail NOTIFY trailChanged)
    Q_PROPERTY(bool hints READ hints WRITE setHints NOTIFY hintsChanged) // the words: what the drag will do, "Copied"
    Q_PROPERTY(bool fullScreen READ fullScreen WRITE setFullScreen NOTIFY fullScreenChanged)
    Q_PROPERTY(bool bar READ bar WRITE setBar NOTIFY barChanged) // the toolbar by words selected
    Q_PROPERTY(bool barOnly READ barOnly WRITE setBarOnly NOTIFY barOnlyChanged)
    Q_PROPERTY(bool paused READ paused WRITE setPaused NOTIFY pausedChanged)
    Q_PROPERTY(int brightnessStep READ brightnessStep WRITE setBrightnessStep NOTIFY brightnessStepChanged)
    // The corners and edges work in the programs left alone too (GitHub #651).
    Q_PROPERTY(bool cornersInExcluded READ cornersInExcluded WRITE setCornersInExcluded NOTIFY cornersInExcludedChanged)
    // Modifier + mouse button moves or resizes the window under the pointer (GitHub #717, #829).
    Q_PROPERTY(bool altDrag READ altDrag WRITE setAltDrag NOTIFY altDragChanged)
    Q_PROPERTY(QString dragCombo READ dragCombo WRITE setDragCombo NOTIFY dragComboChanged)
    Q_PROPERTY(bool altResize READ altResize WRITE setAltResize NOTIFY altResizeChanged)
    Q_PROPERTY(QString resizeCombo READ resizeCombo WRITE setResizeCombo NOTIFY resizeComboChanged)
    // How long the pointer stays in a corner before its rule is done, ms.
    Q_PROPERTY(int cornerDelay READ cornerDelay WRITE setCornerDelay NOTIFY cornerDelayChanged)
    // Enabled trigger mouse buttons ("right", "middle", "x1", "x2"), at least one.
    Q_PROPERTY(QStringList buttons READ buttons NOTIFY buttonsChanged)
    Q_PROPERTY(QStringList excluded READ excluded NOTIFY excludedChanged)
    // The programs with rules of their own ({name, count, groupRefs}), those added here after them.
    Q_PROPERTY(QVariantList programs READ programs NOTIFY programsChanged)
    // Named program groups ({id, scope, name, apps, count}) (GitHub #826).
    Q_PROPERTY(QVariantList groups READ groups NOTIFY groupsChanged)
    // The builtin actions by category ({title, icon, items: [{id, title, note}]}), for the picker.
    Q_PROPERTY(QVariantList categories READ categories NOTIFY chineseChanged)
    // The places in Windows 打开 offers by name ({target, title}).
    Q_PROPERTY(QVariantList places READ places NOTIFY chineseChanged)
    // The rules' shortcuts another program holds, as the rules write them ("key:Ctrl+Alt+T").
    Q_PROPERTY(QStringList taken READ taken NOTIFY takenChanged)

public:
    explicit GestureEditor(QObject* parent = nullptr);

    RulesModel* rules() { return &m_rules; }
    bool chinese() const { return m_chinese; }
    int revision() const { return m_revision; }
    bool trail() const { return m_trail; }
    bool hints() const { return m_hints; }
    bool fullScreen() const { return m_fullScreen; }
    bool bar() const { return m_bar; }
    bool barOnly() const { return m_barOnly; }
    void setBarOnly(bool on);
    void setBar(bool on); // turned on with no buttons yet, it gets the usual four
    // A new button at the end, its row: kept once it is given an action (discardProvisional
    // otherwise). -1 when the bar is full.
    Q_INVOKABLE int addBarButton();
    Q_INVOKABLE void moveBarButton(int row, int by); // -1 to the left, 1 to the right
    Q_INVOKABLE void removeBarButton(int row);
    bool paused() const { return m_paused; }
    int brightnessStep() const { return m_brightnessStep; }
    bool cornersInExcluded() const { return m_cornersInExcluded; }
    bool altDrag() const { return m_altDrag; }
    QString dragCombo() const { return m_dragCombo; }
    bool altResize() const { return m_altResize; }
    QString resizeCombo() const { return m_resizeCombo; }
    int cornerDelay() const { return m_cornerDelay; }
    QStringList buttons() const;
    QStringList excluded() const { return m_excluded; }
    QVariantList programs() const { return m_programs; }
    QVariantList groups() const { return m_groupEntries; }
    const std::vector<gestures::AppGroup>& appGroups() const { return m_groups; }
    QVariantList categories() const;
    QVariantList places() const;
    QStringList taken() const { return m_taken; }

    void setTrail(bool on);
    void setHints(bool on);
    void setFullScreen(bool on);
    void setPaused(bool on);
    void setBrightnessStep(int step);
    void setCornersInExcluded(bool on);
    void setAltDrag(bool on);
    void setDragCombo(const QString& combo);
    void setAltResize(bool on);
    void setResizeCombo(const QString& combo);
    void setCornerDelay(int ms);
    void setChinese(bool chinese);
    void setWindow(QWindow* window) { m_window = window; }

    // What the plugin says: {rules, buttons, exclude, trail, hints, fullScreen, paused, taken}. `first`: the window was just
    // opened, everything is taken as it is; later what differs from what this window saved is
    // taken (an edit made here is not undone by the answer to an earlier one).
    void applyState(const QJsonObject& state, bool first);
    // For the preview and the self test: sample settings, without a plugin.
    void useSample();

    Q_INVOKABLE bool hasButton(const QString& id) const;
    Q_INVOKABLE void toggleButton(const QString& id);
    Q_INVOKABLE int addOrFind(const QString& on, int where, bool selection, const QString& app);
    Q_INVOKABLE void discardProvisional();
    // `name` (a string): its words for the hint too; left out: as they were.
    Q_INVOKABLE void setAction(int row, const QString& kind, const QString& value, const QString& app,
        const QVariant& name = QVariant());
    Q_INVOKABLE void setName(int row, const QString& name, const QString& app); // the hint's words alone (GitHub #472)
    Q_INVOKABLE void setWhere(int row, int zone, const QString& app);
    Q_INVOKABLE QVariantList zoneChoices(int row) const; // [{text, glyph, zone}]: where it can be moved to
    Q_INVOKABLE void setTriggerButton(int row, const QString& buttonId, const QString& app);
    Q_INVOKABLE QVariantList buttonChoices(int row) const; // [{text, glyph, button}]: trigger button scopes available
    Q_INVOKABLE void remove(int row, const QString& app);
    // A gesture dragged to where another is (GitHub #721).
    Q_INVOKABLE void moveRule(int from, int to) { m_rules.move(from, to); }
    // A trigger that is one rule everywhere (a corner, an edge, the wheel), or a program's: {has, kind, title, icon, note, id}.
    Q_INVOKABLE QVariantMap slot(const QString& on, const QString& app) const;
    Q_INVOKABLE void setSlot(const QString& on, const QString& app, const QString& kind, const QString& value,
        const QVariant& name = QVariant());
    Q_INVOKABLE void setSlotName(const QString& on, const QString& app, const QString& name); // a slot that is set
    Q_INVOKABLE void clearSlot(const QString& on, const QString& app);
    // Modifier wheel rules ("ctrl:wheel:up", "ctrl+shift:wheel:down", GitHub #769)
    // for global (empty `app`) or a specific program: [{trigger, title}].
    Q_INVOKABLE QVariantList modifierWheelSlots(const QString& app) const;
    Q_INVOKABLE QString wheelTrigger(bool ctrl, bool shift, bool alt, bool up) const;
    Q_INVOKABLE QString addProgram(const QString& name); // its name as kept ("" when it is none)
    Q_INVOKABLE void removeProgram(const QString& app);
    Q_INVOKABLE QString addGroup(const QString& name); // returns scope "group:<id>", or "" when name is empty
    Q_INVOKABLE bool renameGroup(const QString& id, const QString& name);
    Q_INVOKABLE void removeGroup(const QString& id);
    Q_INVOKABLE void addAppToGroup(const QString& id, const QString& program);
    Q_INVOKABLE void removeAppFromGroup(const QString& id, const QString& program);
    Q_INVOKABLE QString normalizeProgram(const QString& text) const; // "C:\x\Foo.EXE" -> "foo.exe", "" when none
    Q_INVOKABLE void addExcluded(const QString& program);
    Q_INVOKABLE void removeExcluded(const QString& program);
    Q_INVOKABLE void restoreDefaults();
    // The programs of the windows open now (file names, lower case), the window's own left out.
    Q_INVOKABLE QStringList visiblePrograms() const;
    Q_INVOKABLE QString browseFile(const QString& title);
    Q_INVOKABLE QString browseFolder(const QString& title);
    // A key pressed in the window, as the action's keys read it ("Ctrl+Shift+T"); "" when it cannot be one.
    Q_INVOKABLE QString keyText(int key, int modifiers, quint32 scanCode) const;
    Q_INVOKABLE bool keysValid(const QString& text) const;
    // A shortcut recorded for words selected ("Ctrl+Alt+T"): a rule for it that translates them
    // (what it is wanted for most), or the one there is already, flashed (shortcutFocused).
    // "" when done, else what is wrong.
    Q_INVOKABLE QString addShortcut(const QString& keys);
    // Another shortcut for the rule in `row`: "" when done, else what is wrong.
    Q_INVOKABLE QString setShortcut(int row, const QString& keys);
    // A key is being recorded here (or no longer): the plugin lets its shortcuts go meanwhile.
    Q_INVOKABLE void setRecording(bool recording);

signals:
    void chineseChanged();
    void revisionChanged();
    void trailChanged();
    void hintsChanged();
    void fullScreenChanged();
    void barChanged();
    void barOnlyChanged();
    void pausedChanged();
    void brightnessStepChanged();
    void cornersInExcludedChanged();
    void altDragChanged();
    void dragComboChanged();
    void altResizeChanged();
    void resizeComboChanged();
    void cornerDelayChanged();
    void buttonsChanged();
    void excludedChanged();
    void programsChanged();
    void groupsChanged();
    // A rule the pad drew: the one there was already (flash it) or a new one (ask for its action).
    void ruleFocused(int sourceRow, bool created);
    // A shortcut's rule added or found (addShortcut): flash it.
    void shortcutFocused(int sourceRow);
    void takenChanged();
    void recordingRequested(bool recording);
    // Values to keep, as the plugin's settings name them: rules, buttons, exclude, trail, hints, fullScreen.
    void saveRequested(const QJsonObject& values);
    void pauseRequested(bool paused);

private:
    void rulesEdited();
    void rebuildPrograms();
    void saveRules();
    void saveButtons();
    void saveExcluded();
    int slotRow(const QString& on, const QString& app) const;
    static bool accept(QStringList& pending, QString& heard, const QString& incoming, const QString& current);

    RulesModel m_rules;
    bool m_chinese = true;
    int m_revision = 0;
    bool m_trail = true;
    bool m_hints = true;
    bool m_fullScreen = false;
    bool m_bar = false;
    QStringList m_pendingBar;
    QString m_heardBar;
    bool m_barOnly = false;
    QStringList m_pendingBarOnly;
    QString m_heardBarOnly;
    bool m_paused = false;
    int m_brightnessStep = 5;
    bool m_cornersInExcluded = false;
    bool m_altDrag = false;
    QString m_dragCombo = QString::fromStdString(gestures::formatDragCombo(gestures::kDefaultMoveCombo));
    bool m_altResize = false;
    QString m_resizeCombo = QString::fromStdString(gestures::formatDragCombo(gestures::kDefaultResizeCombo));
    int m_cornerDelay = gestures::kDefaultCornerDwellMs;
    std::vector<gestures::MouseButton> m_buttons = gestures::defaultTriggerButtons();
    QStringList m_excluded;
    QStringList m_added; // programs added here that have no rule yet
    std::vector<gestures::AppGroup> m_groups;
    QVariantList m_groupEntries;
    QVariantList m_programs;
    QStringList m_taken;
    bool m_recording = false;
    QTimer m_saveLater; // one "rules" line for the edits of a turn
    QPointer<QWindow> m_window;
    // What was saved and not yet heard back, per setting (the answers come in order).
    QStringList m_pendingRules;
    QStringList m_pendingButtons;
    QStringList m_pendingExclude;
    QStringList m_pendingTrail;
    QStringList m_pendingHints;
    QStringList m_pendingFullScreen;
    QStringList m_pendingPaused;
    QStringList m_pendingBrightnessStep;
    QStringList m_pendingCornersInExcluded;
    QStringList m_pendingAltDrag;
    QStringList m_pendingDragCombo;
    QStringList m_pendingAltResize;
    QStringList m_pendingResizeCombo;
    QStringList m_pendingCornerDelay;
    // What the plugin said last, per setting: an answer that still says that carries a change of
    // another setting (the answers are of everything), not a change of this one.
    QString m_heardRules;
    QString m_heardButtons;
    QString m_heardExclude;
    QString m_heardTrail;
    QString m_heardHints;
    QString m_heardFullScreen;
    QString m_heardPaused;
    QString m_heardBrightnessStep;
    QString m_heardCornersInExcluded;
    QString m_heardAltDrag;
    QString m_heardDragCombo;
    QString m_heardAltResize;
    QString m_heardResizeCombo;
    QString m_heardCornerDelay;
};

} // namespace ws::gestureseditor
