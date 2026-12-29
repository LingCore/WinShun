#pragma once

#include <QByteArray>
#include <QString>

namespace ws::media {

// Lightweight header inspection for video and audio files (zero external
// libraries): identifies Sony XAVC HS (10-bit 4:2:2 HEVC + LPCM in MP4),
// HEVC/AV1/ProRes streams, and non-standard WAV formats so playback failures
// explain why Windows' media engine refused them and record actionable
// diagnostics (extension, codec tags and bit depth only — never paths).
struct ProbeInfo {
    QString container;     // "mp4", "mov", "mkv", "wav"
    QString brand;         // e.g. "XAVC", "mp42", "qt"
    QString videoCodec;    // e.g. "hvc1", "hev1", "avc1", "av01", "vp09", "apch"
    int bitDepth = 0;      // luma bit depth from hvcC (8, 10, 12)
    int chromaFormat = 0;  // 1 = 4:2:0, 2 = 4:2:2, 3 = 4:4:4
    QString audioCodec;    // e.g. "mp4a", "twos", "ipcm", "sowt", "lpcm", "pcm", "ieee_float"
    int audioBits = 0;     // bits per sample for WAV
    int audioChannels = 0;
    bool validHeader = false;
    bool scannedTracks = false;
    bool audioHandler = false; // a sound track even when the sample entry is unfamiliar

    bool isHevc() const;
    bool isHighBitOr422() const;
    bool isLpcmInMp4() const;
    // When Windows plays just the picture, should the helper check for sound?
    bool mayHaveAudioTrack() const;
    QString chromaLabel() const;   // "4:2:0", "4:2:2", "4:4:4", or empty
    QString codecSummary() const;  // e.g. "H.265 10-bit 4:2:2 + LPCM"
};

ProbeInfo probeFile(const QString& path);
ProbeInfo probeBuffer(const QByteArray& bytes);

} // namespace ws::media
