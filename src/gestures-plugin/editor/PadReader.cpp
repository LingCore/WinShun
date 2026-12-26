#include "PadReader.h"

#include <QEvent>
#include <QKeyEvent>
#include <QMouseEvent>

#include <algorithm>
#include <cmath>
#include <utility>

namespace ws::gestureseditor {

namespace {

constexpr int kStrokeLogical = 24; // as the engine's: how far a direction takes

std::optional<gestures::MouseButton> fromQtButton(Qt::MouseButton button)
{
    switch (button) {
    case Qt::LeftButton: return gestures::MouseButton::Left;
    case Qt::RightButton: return gestures::MouseButton::Right;
    case Qt::MiddleButton: return gestures::MouseButton::Middle;
    case Qt::BackButton: return gestures::MouseButton::X1;
    case Qt::ForwardButton: return gestures::MouseButton::X2;
    default: return std::nullopt;
    }
}

// Ctrl, Alt and Shift held with the button: a gesture of their own, as the engine reads them.
gestures::Modifiers fromQtModifiers(Qt::KeyboardModifiers modifiers)
{
    return static_cast<gestures::Modifiers>((modifiers & Qt::ControlModifier ? gestures::kModCtrl : 0)
        | (modifiers & Qt::AltModifier ? gestures::kModAlt : 0) | (modifiers & Qt::ShiftModifier ? gestures::kModShift : 0));
}

// Canonical keyboard chord key name from a Qt key event (validated through
// gestures::parseChordKey so only keys the runtime hook recognizes can be recorded).
std::string chordKeyFromQt(int key, bool shift)
{
    std::string raw;
    if (key >= Qt::Key_A && key <= Qt::Key_Z) {
        raw.assign(1, static_cast<char>(key));
    } else if (key >= Qt::Key_0 && key <= Qt::Key_9) {
        raw.assign(1, static_cast<char>(key));
    } else if (key >= Qt::Key_F1 && key <= Qt::Key_F24) {
        raw = "F" + std::to_string(key - Qt::Key_F1 + 1);
    } else {
        switch (key) {
        case Qt::Key_Left: raw = "Left"; break;
        case Qt::Key_Right: raw = "Right"; break;
        case Qt::Key_Up: raw = "Up"; break;
        case Qt::Key_Down: raw = "Down"; break;
        case Qt::Key_Home: raw = "Home"; break;
        case Qt::Key_End: raw = "End"; break;
        case Qt::Key_PageUp: raw = "PgUp"; break;
        case Qt::Key_PageDown: raw = "PgDn"; break;
        case Qt::Key_Return:
        case Qt::Key_Enter: raw = "Enter"; break;
        case Qt::Key_Tab:
        case Qt::Key_Backtab: raw = "Tab"; break;
        case Qt::Key_Space: raw = "Space"; break;
        case Qt::Key_Backspace: raw = "Backspace"; break;
        case Qt::Key_Delete: raw = "Delete"; break;
        case Qt::Key_Insert: raw = "Insert"; break;
        case Qt::Key_Minus: case Qt::Key_Equal: case Qt::Key_Comma: case Qt::Key_Period: case Qt::Key_Slash:
        case Qt::Key_Semicolon: case Qt::Key_BracketLeft: case Qt::Key_BracketRight: case Qt::Key_QuoteLeft:
        case Qt::Key_Apostrophe: case Qt::Key_Backslash:
            raw.assign(1, static_cast<char>(key));
            break;
        default:
            if (key > 0 && key < 128) {
                const QString shiftedDigits = QStringLiteral(")!@#$%^&*(");
                if (const int d = shiftedDigits.indexOf(QChar(key)); d >= 0) {
                    raw.assign(1, static_cast<char>('0' + d));
                } else {
                    static const QString from = QStringLiteral("_+{}|:\"<>?~");
                    static const QString to = QStringLiteral("-=[]\\;',./`");
                    if (const int at = from.indexOf(QChar(key)); at >= 0)
                        raw.assign(1, to[at].toLatin1());
                    else if (key == Qt::Key_Plus && shift)
                        raw = "=";
                }
            }
            break;
        }
    }
    return raw.empty() ? std::string() : gestures::parseChordKey(raw);
}

// What a press at `scenePos` lands on, looked for as Qt Quick looks: the
// topmost visible, enabled item there that takes mouse buttons (or `pad`,
// which takes none: its window filter reads it), never past the edge of an
// item that clips. So the pad scrolled under the page's tabs (its Flickable
// clips it) or under an open panel is not what is pressed there.
const QQuickItem* pressedItem(const QQuickItem* item, QPointF scenePos, const QQuickItem* pad)
{
    if (!item->isVisible() || !item->isEnabled())
        return nullptr;
    const bool inside = item->contains(item->mapFromScene(scenePos));
    if (item->clip() && !inside)
        return nullptr;
    QList<QQuickItem*> children = item->childItems();
    std::ranges::stable_sort(children, {}, &QQuickItem::z); // the order they are painted in
    for (auto child = children.crbegin(); child != children.crend(); ++child) {
        if (const QQuickItem* hit = pressedItem(*child, scenePos, pad))
            return hit;
    }
    return inside && (item == pad || item->acceptedMouseButtons() != Qt::NoButton) ? item : nullptr;
}

} // namespace

PadReader::PadReader(QObject* parent)
    : QObject(parent)
{
    m_recognizer.reset(0, 0, kStrokeLogical);
}

PadReader::~PadReader()
{
    if (m_window)
        m_window->removeEventFilter(this);
}

void PadReader::setTarget(QQuickItem* target)
{
    if (m_target == target)
        return;
    if (m_target)
        disconnect(m_target, &QQuickItem::windowChanged, this, &PadReader::attachWindow);
    cancelRecording();
    m_target = target;
    if (m_target) {
        connect(m_target, &QQuickItem::windowChanged, this, &PadReader::attachWindow);
        attachWindow(m_target->window());
    } else {
        attachWindow(nullptr);
    }
    emit targetChanged();
}

void PadReader::attachWindow(QQuickWindow* window)
{
    if (m_window == window)
        return;
    if (m_window)
        m_window->removeEventFilter(this);
    cancelRecording();
    m_window = window;
    if (m_window)
        m_window->installEventFilter(this);
}

void PadReader::setDpr(double dpr)
{
    const double next = dpr > 0 ? dpr : 1.0;
    if (qFuzzyCompare(m_dpr, next))
        return;
    m_dpr = next;
    emit dprChanged();
}

void PadReader::setChinese(bool chinese)
{
    if (m_chinese == chinese)
        return;
    m_chinese = chinese;
    emit chineseChanged();
    emit changed();
}

void PadReader::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    if (!m_active)
        cancelRecording();
    emit activeChanged();
}

void PadReader::setPinTrigger(bool pin)
{
    if (m_pinTrigger == pin)
        return;
    m_pinTrigger = pin;
    emit pinTriggerChanged();
    emit changed();
}

void PadReader::setEnabledButtons(const QStringList& buttons)
{
    if (m_enabledButtons == buttons)
        return;
    m_enabledButtons = buttons;
    emit enabledButtonsChanged();
    emit changed();
}

bool PadReader::targetInteractive() const
{
    if (!m_active || !m_target)
        return false;
    for (const QQuickItem* item = m_target; item; item = item->parentItem()) {
        if (!item->isVisible() || !item->isEnabled())
            return false;
    }
    return true;
}

gestures::MouseButton PadReader::effectiveTrigger() const
{
    if (!gestures::isTriggerButton(m_primaryButton))
        return gestures::MouseButton::Any;
    if (m_pinTrigger)
        return m_primaryButton;
    // If the user chords with the single currently enabled trigger button (e.g.
    // only Right is enabled, user holds Middle + clicks Right), pin the held
    // trigger button so the recorded rule is reachable instead of "+r".
    if (m_chordButton != gestures::MouseButton::Any && m_enabledButtons.size() == 1
        && m_enabledButtons.front() == QString::fromLatin1(gestures::buttonId(m_chordButton)))
        return m_primaryButton;
    return gestures::MouseButton::Any;
}

std::string PadReader::buildGesture() const
{
    if (!m_disabledButton.isEmpty() || tooLong())
        return {};
    // One straight slanted stroke is a slant here (#616), and a V ↓↑: drawn on
    // the pad to be set, where the arrow shown says at once what it was read as.
    const bool chord = hasChord();
    const std::string shape = !chord ? m_recognizer.shape() : std::string();
    const std::string stroke = chord       ? m_chordStroke
        : !shape.empty()                   ? shape
                                           : m_recognizer.gesture();
    return gestures::formatGestureTrigger(effectiveTrigger(), stroke, m_chordButton, m_modifiers, m_chordKey);
}

QString PadReader::gesture() const
{
    return QString::fromStdString(buildGesture());
}

QString PadReader::arrows() const
{
    if (tooLong())
        return QString::fromUtf8(gestures::arrows(m_recognizer.gesture().substr(0, gestures::kMaxDirections)));
    const std::string built = buildGesture();
    if (built.empty())
        return {};
    if (const auto parsed = gestures::parseGestureTrigger(built);
        parsed && parsed->trigger == gestures::MouseButton::Any && parsed->stroke.empty() && hasChord()
        && gestures::isTriggerButton(m_primaryButton)) {
        const std::string shown = gestures::formatGestureTrigger(m_primaryButton, "", parsed->chord, parsed->modifiers, parsed->chordKey);
        if (!shown.empty())
            return QString::fromStdWString(gestures::gestureBadge(shown, m_chinese));
    }
    return QString::fromStdWString(gestures::gestureBadge(built, m_chinese));
}

void PadReader::begin(double x, double y, double dpr)
{
    const double nextDpr = dpr > 0 ? dpr : 1.0;
    const bool dprChangedNow = !qFuzzyCompare(m_dpr, nextDpr);
    m_dpr = nextDpr;
    m_primaryButton = gestures::MouseButton::Right;
    m_chordButton = gestures::MouseButton::Any;
    m_chordKey.clear();
    m_chordStroke.clear();
    m_disabledButton.clear();
    m_leftPrimaryChord = false;
    m_modifiers = 0;
    m_winHeld = false;
    m_recognizer.reset(static_cast<int>(std::lround(x * m_dpr)), static_cast<int>(std::lround(y * m_dpr)),
        static_cast<int>(std::lround(kStrokeLogical * m_dpr)));
    if (dprChangedNow)
        emit dprChanged();
    emit changed();
}

void PadReader::add(double x, double y)
{
    if (!hasChord()
        && m_recognizer.add(static_cast<int>(std::lround(x * m_dpr)), static_cast<int>(std::lround(y * m_dpr))))
        emit changed();
}

void PadReader::clear()
{
    m_drawing = false;
    m_completed = false;
    m_leftPrimaryChord = false;
    m_modifiers = 0;
    m_winHeld = false;
    m_primaryButton = gestures::MouseButton::Any;
    m_chordButton = gestures::MouseButton::Any;
    m_chordKey.clear();
    m_chordStroke.clear();
    m_disabledButton.clear();
    m_points.clear();
    m_pendingGesture.clear();
    m_pendingTooLong = false;
    m_recognizer.reset(0, 0, static_cast<int>(std::lround(kStrokeLogical * m_dpr)));
    emit changed();
}

void PadReader::cancelRecording()
{
    if (!m_drawing)
        return;
    clear();
}

bool PadReader::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != m_window || !m_target)
        return false;

    if (event->type() == QEvent::WindowDeactivate || event->type() == QEvent::FocusOut) {
        cancelRecording();
        return false;
    }

    if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) {
        if (!m_drawing)
            return false;
        const auto* ke = static_cast<const QKeyEvent*>(event);
        if (event->type() == QEvent::KeyRelease)
            return !m_chordKey.empty();
        if (ke->isAutoRepeat())
            return !m_chordKey.empty();
        if (ke->key() == Qt::Key_Escape) {
            cancelRecording();
            return true;
        }
        if (ke->key() == Qt::Key_Control || ke->key() == Qt::Key_Shift || ke->key() == Qt::Key_Alt
            || ke->key() == Qt::Key_Meta || ke->key() == Qt::Key_AltGr)
            return false;
        const std::string keyName = chordKeyFromQt(ke->key(), ke->modifiers().testFlag(Qt::ShiftModifier));
        if (keyName.empty())
            return false;
        if (!m_completed && !hasChord()) {
            if (!gestures::isTriggerButton(m_primaryButton)) {
                m_leftPrimaryChord = true;
            } else if (m_disabledButton.isEmpty() && !m_recognizer.tooLong()) {
                m_chordKey = keyName;
                const std::string vee = m_recognizer.vee();
                m_chordStroke = vee.empty() ? m_recognizer.gesture() : vee;
                emit changed();
            }
        }
        return true;
    }

    if (event->type() != QEvent::MouseButtonPress && event->type() != QEvent::MouseMove
        && event->type() != QEvent::MouseButtonRelease)
        return false;

    const auto* me = static_cast<const QMouseEvent*>(event);
    const QPointF local = m_target->mapFromScene(me->scenePosition());

    if (event->type() == QEvent::MouseButtonPress) {
        if (!m_drawing) {
            if (!targetInteractive() || pressedItem(m_window->contentItem(), me->scenePosition(), m_target) != m_target)
                return false;
            const auto btn = fromQtButton(me->button());
            if (!btn)
                return false;
            m_drawing = true;
            m_completed = false;
            m_leftPrimaryChord = false;
            // The keys held as it goes down, as the engine reads them then; Win never makes a gesture.
            m_modifiers = fromQtModifiers(me->modifiers());
            m_winHeld = me->modifiers().testFlag(Qt::MetaModifier);
            m_primaryButton = *btn;
            m_chordButton = gestures::MouseButton::Any;
            m_chordKey.clear();
            m_chordStroke.clear();
            m_disabledButton.clear();
            if (gestures::isTriggerButton(*btn)) {
                const QString id = QString::fromLatin1(gestures::buttonId(*btn));
                if (!m_enabledButtons.contains(id))
                    m_disabledButton = id;
            }
            m_pendingGesture.clear();
            m_pendingTooLong = false;
            m_points = {QVariant::fromValue(local)};
            m_recognizer.reset(static_cast<int>(std::lround(local.x() * m_dpr)),
                static_cast<int>(std::lround(local.y() * m_dpr)),
                static_cast<int>(std::lround(kStrokeLogical * m_dpr)));
            emit changed();
            return true;
        }

        // A second button pressed while the primary button is held on the pad!
        const auto btn = fromQtButton(me->button());
        if (btn && *btn != m_primaryButton && !hasChord() && !m_completed) {
            if (!gestures::isTriggerButton(m_primaryButton)) {
                m_leftPrimaryChord = true;
            } else if (m_disabledButton.isEmpty() && !m_recognizer.tooLong()) {
                m_chordButton = *btn;
                const std::string vee = m_recognizer.vee();
                m_chordStroke = vee.empty() ? m_recognizer.gesture() : vee;
                emit changed();
            }
        }
        return true;
    }

    if (!m_drawing)
        return false;

    if (event->type() == QEvent::MouseMove) {
        if (!hasChord() && !m_completed) {
            const QPointF last = m_points.isEmpty() ? QPointF() : m_points.last().toPointF();
            if (m_points.isEmpty() || std::abs(local.x() - last.x()) + std::abs(local.y() - last.y()) >= 2.0) {
                m_points.append(QVariant::fromValue(local));
                m_recognizer.add(static_cast<int>(std::lround(local.x() * m_dpr)),
                    static_cast<int>(std::lround(local.y() * m_dpr)));
                emit changed();
            }
        }
        return true;
    }

    // QEvent::MouseButtonRelease
    const auto btn = fromQtButton(me->button());
    if (!m_completed && (!btn || *btn == m_primaryButton || *btn == m_chordButton)) {
        m_pendingTooLong = tooLong();
        m_pendingGesture = (m_pendingTooLong || !m_disabledButton.isEmpty()) ? QString() : QString::fromStdString(buildGesture());
        m_completed = true;
    }
    if (me->buttons() == Qt::NoButton) {
        const QString finalGesture = std::exchange(m_pendingGesture, {});
        const bool finalTooLong = std::exchange(m_pendingTooLong, false);
        const bool leftChord = std::exchange(m_leftPrimaryChord, false);
        const bool winHeld = m_winHeld;
        const QString disabled = std::exchange(m_disabledButton, {});
        clear();
        emit finished((winHeld || !disabled.isEmpty()) ? QString() : finalGesture, finalTooLong, leftChord, winHeld, disabled);
    }
    return true;
}

} // namespace ws::gestureseditor

#include "moc_PadReader.cpp"
