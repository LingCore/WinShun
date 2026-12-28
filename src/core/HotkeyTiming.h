#pragma once

#include "ShortcutAgain.h"

#include <QJsonObject>

namespace ws {

// GetTickCount64 has the same origin in both processes. A missing timestamp
// (an older host, a menu action) is not a zero-length wait.
struct HotkeyTiming {
    qint64 pressedAt = -1;
    qint64 sentAt = -1;
    qint64 receivedAt = -1;

    static HotkeyTiming local(std::uint32_t messageTime, std::uint64_t now)
    {
        return {.pressedAt = static_cast<qint64>(tickTime(messageTime, now)), .receivedAt = static_cast<qint64>(now)};
    }

    static QJsonObject notification(const QString& key, qint64 pressed, qint64 sent)
    {
        using namespace Qt::StringLiterals;
        QJsonObject params {{u"key"_s, key}};
        if (pressed >= 0 && pressed <= sent) {
            params.insert(u"pressedAtMs"_s, pressed);
            params.insert(u"sentAtMs"_s, sent);
        }
        return params;
    }

    static HotkeyTiming received(const QJsonObject& params, qint64 now)
    {
        using namespace Qt::StringLiterals;
        const qint64 pressed = params.value(u"pressedAtMs"_s).toInteger(-1);
        const qint64 sent = params.value(u"sentAtMs"_s).toInteger(-1);
        if (pressed < 0 || pressed > sent || sent > now)
            return {.receivedAt = now};
        return {pressed, sent, now};
    }

    // Keep the existing capture clock: it starts just before grabbing.
    void report(QJsonObject& details, qint64 start, qint64 overlayMs) const
    {
        using namespace Qt::StringLiterals;
        if (receivedAt < 0 || receivedAt > start)
            return;
        details.insert(u"prepare_ms"_s, start - receivedAt);
        if (pressedAt < 0 || pressedAt > receivedAt)
            return;
        if (sentAt >= 0) {
            details.insert(u"host_queue_ms"_s, sentAt - pressedAt);
            details.insert(u"delivery_ms"_s, receivedAt - sentAt);
        } else {
            details.insert(u"local_queue_ms"_s, receivedAt - pressedAt);
        }
        if (overlayMs >= 0)
            details.insert(u"hotkey_to_overlay_ms"_s, start - pressedAt + overlayMs);
    }
};

} // namespace ws
