#pragma once
class QQmlEngine;
class QDir;
namespace ws::preview {
// --preview-results <dir> --audio-preview [--english | --russian] [--dark] [--scale 1.5] [--narrow]:
// a sound in the preview (官网 f8f02920), on the off-screen platform, muted: an MP3 with its
// tags and cover, a WAV with tags and no cover, and a damaged file.
bool checkAudioPreview(QQmlEngine* engine, const QDir& output, bool narrow);
}
