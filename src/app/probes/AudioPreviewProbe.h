#pragma once
class QQmlEngine;
class QDir;
namespace ws::preview {
// --preview-results <dir> --audio-preview [--renderer d3d11] [--volume-controls] [--narrow]:
// a silent MP3 with tags and cover, a muted WAV and a damaged file (官网 f8f02920).
// --volume-controls tests the shared playback bar on just the silent MP3.
bool checkAudioPreview(QQmlEngine* engine, const QDir& output, bool narrow);
}
