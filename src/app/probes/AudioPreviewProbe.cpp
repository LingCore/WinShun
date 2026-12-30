#include "AudioPreviewProbe.h"

#include "FilePreview.h"
#include "PreviewParts.h"
#include "VideoView.h"
#include "WindowFrame.h"

#include <QBuffer>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QTemporaryDir>
#include <QTimer>
#include <QWheelEvent>
#include <QtEndian>

#include <cmath>
#include <memory>
#include <numbers>

using namespace Qt::StringLiterals;

namespace ws::preview {
namespace {

void wait(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

QQuickItem* named(QQuickItem* root, QStringView name)
{
    if (!root)
        return nullptr;
    if (root->objectName() == name)
        return root;
    for (auto* child : root->childItems()) {
        if (auto* found = named(child, name))
            return found;
    }
    return nullptr;
}

QByteArray bigEndian32(quint32 n)
{
    QByteArray bytes(4, '\0');
    qToBigEndian(n, bytes.data());
    return bytes;
}

QByteArray littleEndian32(quint32 n)
{
    QByteArray bytes(4, '\0');
    qToLittleEndian(n, bytes.data());
    return bytes;
}

QByteArray littleEndian16(quint16 n)
{
    QByteArray bytes(2, '\0');
    qToLittleEndian(n, bytes.data());
    return bytes;
}

// An ID3v2.3 text frame, in UTF-16 with its byte order mark.
QByteArray textFrame(const char* id, const QString& text)
{
    QByteArray body("\x01\xFF\xFE", 3);
    body.append(reinterpret_cast<const char*>(text.utf16()), text.size() * 2);
    return QByteArray(id, 4) + bigEndian32(static_cast<quint32>(body.size())) + QByteArray(2, '\0') + body;
}

// An MP3 of `seconds` of silence (MPEG-1 layer III frames with nothing in
// them, 128 kbit/s, mono) after an ID3v2.3 tag with a title, an artist, an
// album and a front cover.
QByteArray silentMp3(const QString& title, const QString& artist, const QString& album, const QImage& cover, int seconds)
{
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    cover.save(&buffer, "PNG");
    QByteArray picture("\x00image/png\x00\x03\x00", 13); // text encoding, MIME type, front cover, no description
    picture.append(png);
    QByteArray frames = textFrame("TIT2", title) + textFrame("TPE1", artist) + textFrame("TALB", album) + "APIC"
        + bigEndian32(static_cast<quint32>(picture.size())) + QByteArray(2, '\0') + picture;
    const auto size = static_cast<quint32>(frames.size());
    QByteArray tag("ID3\x03\x00\x00", 6);
    for (int shift : {21, 14, 7, 0}) // the tag's size, seven bits a byte
        tag.append(static_cast<char>((size >> shift) & 0x7F));
    QByteArray mp3 = tag + frames;
    QByteArray frame(417, '\0'); // 144 × 128000 / 44100
    frame[0] = '\xFF';
    frame[1] = '\xFB';
    frame[2] = '\x90';
    frame[3] = '\xC4';
    for (int i = 0; i < seconds * 44100 / 1152; ++i)
        mp3.append(frame);
    return mp3;
}

// A WAV of a soft tone, with an INFO list naming it.
QByteArray toneWav(const QByteArray& title, const QByteArray& artist, const QByteArray& album, int seconds)
{
    constexpr int kRate = 22050;
    QByteArray samples;
    for (int i = 0; i < kRate * seconds; ++i) {
        const auto value = static_cast<qint16>(2000 * std::sin(2 * std::numbers::pi * 440 * i / kRate));
        samples.append(littleEndian16(static_cast<quint16>(value)));
    }
    const auto field = [](const char* id, QByteArray text) {
        text.append('\0');
        if (text.size() % 2)
            text.append('\0');
        return QByteArray(id, 4) + littleEndian32(static_cast<quint32>(text.size())) + text;
    };
    const QByteArray info = "INFO" + field("INAM", title) + field("IART", artist) + field("IPRD", album);
    const QByteArray format = littleEndian16(1) + littleEndian16(1) + littleEndian32(kRate) + littleEndian32(kRate * 2)
        + littleEndian16(2) + littleEndian16(16);
    const QByteArray body = "WAVE" + ("fmt " + littleEndian32(16) + format) + ("LIST" + littleEndian32(static_cast<quint32>(info.size())) + info)
        + ("data" + littleEndian32(static_cast<quint32>(samples.size())) + samples);
    return "RIFF" + littleEndian32(static_cast<quint32>(body.size())) + body;
}

QImage coverArt()
{
    QImage image(480, 480, QImage::Format_RGB32);
    QPainter p(&image);
    QLinearGradient sky(0, 0, 0, 480);
    sky.setColorAt(0, QColor(0xF6, 0xB0, 0x5A));
    sky.setColorAt(1, QColor(0xC8, 0x4B, 0x6C));
    p.fillRect(image.rect(), sky);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0xFF, 0xE8, 0xB0));
    p.drawEllipse(QPointF(240, 250), 90, 90);
    p.setBrush(QColor(0x3A, 0x2A, 0x4A));
    p.drawRect(0, 330, 480, 150);
    return image;
}

bool writeFile(const QString& path, const QByteArray& bytes)
{
    QFile out(path);
    return out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size();
}

} // namespace

bool checkAudioPreview(QQmlEngine* engine, const QDir& output, bool narrow)
{
    if (QGuiApplication::platformName() != u"offscreen")
        keepWindowsUnseen();
    bool passed = true;
    const auto check = [&](bool okay, const QString& what) {
        passed &= okay;
        qInfo().noquote() << (okay ? u"ok: "_s : u"FAILED: "_s) + what;
    };
    QTemporaryDir temp;
    const QString song = temp.filePath(u"晨间散步.mp3"_s);
    const QString tone = temp.filePath(u"Evening Rain.wav"_s);
    const QString broken = temp.filePath(u"会议录音.mp3"_s);
    check(writeFile(song, silentMp3(u"晨间散步"_s, u"林间乐队"_s, u"四季小品"_s, coverArt(), 12)), u"made the MP3"_s);
    check(writeFile(tone, toneWav("Evening Rain", "Studio Band", "Demo Tracks", 6)), u"made the WAV"_s);
    check(writeFile(broken, QByteArray("This is no sound at all, only words in a file called .mp3.\n").repeated(40)), u"made the damaged file"_s);

    FilePreview look;
    look.setBuiltInOnly(true);
    look.addImageProviders(engine);
    WindowFrame frame(false);
    QQmlComponent component(engine, u"WinShun"_s, u"PreviewWindow"_s);
    std::unique_ptr<QObject> root(component.createWithInitialProperties({
        {u"preview"_s, QVariant::fromValue(&look)}, {u"frame"_s, QVariant::fromValue(&frame)}}));
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    check(window, u"the preview window loads: "_s + component.errorString());
    if (!window)
        return false;
    window->create();
    frame.setWindow(window);
    frame.setResizable(true);
    look.setWindowFactory([window] { return window; });
    look.setStandalone(QGuiApplication::primaryScreen());
    if (narrow)
        look.setUserSize(QSize(360, 420)); // the narrowest an edge can be dragged to
    QQuickItem* player = named(window->contentItem(), u"previewVideo");
    check(player, u"the player is in the window"_s);
    if (!player)
        return false;
    player->setProperty("muted", true); // for the session: nothing is heard from the speakers

    // VideoView::Status: Empty, Loading, Ready, Failed.
    const auto status = [&] { return player->property("status").toInt(); };
    const auto showFile = [&](const QString& path) {
        const QString native = QDir::toNativeSeparators(path);
        look.show({.path = native, .name = QFileInfo(path).fileName()});
        for (int i = 0; i < 400 && (look.reading() || !look.isShowing(native) || look.kind() == FilePreview::Loading); ++i)
            wait(20);
        for (int i = 0; i < 250 && status() != 2 && status() != 3; ++i)
            wait(20);
        wait(400);
        window->grabWindow();
    };
    const auto grab = [&](const QString& file) {
        wait(50);
        const QImage image = window->grabWindow();
        check(!image.isNull() && image.save(output.filePath(file)), u"saved "_s + file);
    };
    const auto facts = [&] { return look.facts().join(u" | "_s); };

    showFile(song);
    check(look.kind() == FilePreview::Audio, u"an MP3 is shown as a sound"_s);
    check(status() == 2, u"Windows plays it: status %1"_s.arg(status()));
    check(player->property("playing").toBool() && player->property("duration").toDouble() > 10,
        u"it plays, %1 s long"_s.arg(player->property("duration").toDouble()));
    check(facts().contains(u"晨间散步"_s) && facts().contains(u"林间乐队"_s) && facts().contains(u"四季小品"_s), u"its tags: "_s + facts());
    check(!look.imageUrl().isEmpty(), u"its cover"_s);
    check(look.summary().contains(u"0:12"_s), u"its length among what is said of it: "_s + look.summary());
    grab(u"audio-mp3.png"_s);

    // Exercise the shared video/audio bar on the silent MP3, never on the tone.
    if (QCoreApplication::arguments().contains(u"--volume-controls"_s)) {
        auto* summary = named(window->contentItem(), u"previewSummary");
        check(summary && summary->isVisible() && !summary->property("truncated").toBool(),
            u"the media summary fits in the header"_s);
        auto* speaker = named(window->contentItem(), u"previewVideoMute");
        auto* track = named(window->contentItem(), u"previewVideoVolume");
        if (!speaker || !track || !speaker->isVisible() || !track->isVisible())
            return false;
        const auto click = [&](QQuickItem* item, double fraction) {
            const auto point = item->mapToScene({fraction * item->width(), item->height() / 2});
            systemMouse(window, QEvent::MouseButtonPress, point);
            systemMouse(window, QEvent::MouseButtonRelease, point);
        };
        const auto level = [&] { return track->property("value").toDouble(); };
        click(track, 0.5);
        check(qFuzzyCompare(level(), 0.5), u"setting the volume unmutes"_s);
        const QPointF at = track->mapToScene(track->boundingRect().center());
        const QPointF left = at - QPointF(track->width() / 2, 0);
        systemMouse(window, QEvent::MouseButtonPress, at);
        systemMouse(window, QEvent::MouseMove, left + QPointF(2, 0));
        systemMouse(window, QEvent::MouseMove, left);
        systemMouse(window, QEvent::MouseButtonRelease, left);
        check(level() == 0 && player->property("muted").toBool(), u"zero mutes"_s);
        click(speaker, 0.5);
        check(qFuzzyCompare(level(), 0.5), u"the speaker restores the volume after reaching zero"_s);
        click(track, 0.25);
        QWheelEvent wheel(at, window->mapToGlobal(at), {}, {0, -600}, {}, {}, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(window, &wheel);
        check(level() == 0, u"the wheel can mute"_s);
        click(speaker, 0.5);
        check(qFuzzyCompare(level(), 0.25), u"the speaker restores the volume after scrolling to zero"_s);
        VideoView other;
        other.setMuted(true);
        check(level() == 0, u"muting in another preview updates this bar too"_s);
        other.setMuted(false);
        other.setVolume(0.5);
        check(qFuzzyCompare(level(), 0.5), u"the bar follows volume changes from another preview"_s);
        // #923: sound persistence restores volume/mute on startup without echoing back,
        // persists user changes, sanitizes invalid initial values, and preserves audible level when muted.
        {
            double savedVolume = -1.0;
            bool savedMuted = false;
            int saveCalls = 0;
            VideoView::setSoundPersistence(0.35, true, [&](double v, bool m) {
                savedVolume = v;
                savedMuted = m;
                ++saveCalls;
            });
            check(saveCalls == 0 && qFuzzyCompare(other.volume(), 0.35) && other.muted() && level() == 0,
                u"#923: initial persisted volume and muted state load without echoing back"_s);
            other.setMuted(false);
            check(saveCalls == 1 && qFuzzyCompare(savedVolume, 0.35) && !savedMuted && qFuzzyCompare(level(), 0.35),
                u"#923: unmuting persists and restores remembered volume"_s);
            other.setVolume(0.0);
            check(saveCalls == 2 && qFuzzyCompare(savedVolume, 0.35) && savedMuted,
                u"#923: setting volume to zero mutes while preserving last audible level"_s);
            other.setVolume(0.6);
            check(saveCalls == 3 && qFuzzyCompare(savedVolume, 0.6) && savedMuted,
                u"#923: volume change persists exact level"_s);
            VideoView::setSoundPersistence(0.0, false, {});
            check(qFuzzyCompare(other.volume(), 1.0) && !other.muted(),
                u"#923: non-positive stored volume falls back to 1.0"_s);
            other.setVolume(0.5);
        }
        grab(u"audio-restored.png"_s);
        look.close();
        return passed;
    }

    showFile(tone);
    check(look.kind() == FilePreview::Audio, u"a WAV is shown as a sound"_s);
    check(status() == 2, u"Windows plays it: status %1"_s.arg(status()));
    check(look.imageUrl().isEmpty(), u"no cover: the note is drawn"_s);
    qInfo().noquote() << u"the WAV's tags: "_s + facts();
    grab(u"audio-wav.png"_s);

    showFile(broken);
    check(look.kind() == FilePreview::Audio, u"a damaged one is still a sound"_s);
    check(status() == 3, u"Windows cannot play it, and it is said: status %1"_s.arg(status()));
    grab(u"audio-damaged.png"_s);

    look.close();
    check(status() == 0 || status() == 3, u"closed: the file is let go (status %1)"_s.arg(status()));
    root.reset();
    return passed;
}

} // namespace ws::preview
