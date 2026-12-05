#pragma once

#include <QString>

#include <deque>
#include <span>
#include <vector>

namespace ws::capture::recording {

inline constexpr int kAudioRate = 48000;
inline constexpr int kAudioChannels = 2;

// When a packet's first frame was recorded, on the recorder's clock
// (monotonicTime(): the performance counter in 100 ns). `deviceTime` is what
// WASAPI gives for it, the same counter in 100 ns, but worked out in 64 bits
// as counter × 10 000 000 / counterFrequency: with the usual 10 MHz counter
// the product no longer fits once the computer has been up for 51 hours, and
// the time starts again from nothing (measured on Windows 11 26200: 58 hours
// up, packets "6.9 hours" up). Every packet then looked as if it came before
// the recording began and the track was silent. So whole turns of that
// counter are added back, and a time that still is not within the last second
// (or one the device marks as wrong, `trusted` false) is taken from `now`,
// when the packet of `frames` frames was read.
qint64 audioPacketTime(quint64 deviceTime, bool trusted, qint64 now, qint64 frames, qint64 counterFrequency);

// One endpoint's sound (the speakers' or the microphone's) on the
// recording's clock, as 16-bit interleaved PCM at kAudioRate.
//
// A device hands its sound over in packets of some 10 ms, each with the time
// of its first frame. Those times are a little early or late each (a part of
// a millisecond with a USB microphone), and the device counts its 48 000
// frames a second by its own crystal, not by the computer's clock. Placing
// every packet at its own time therefore leaves a few frames empty between
// two packets or lays two over each other, a hundred times a second: a buzz
// like mains hum over the whole track (GitHub #529).
//
// So only where a stream begins is taken from the packet's time. What follows
// is joined to the frame, and the times only say how far the stream has
// wandered from the clock: past kDriftStart it is brought back a frame in
// about 480 (0.2 %, which nobody hears) until it is within kDriftStop.
// Positions are frames since the recording began.
class AudioTrack {
public:
    // What happened, for the recording's log line.
    struct Counts {
        quint64 packets = 0;
        quint64 breaks = 0; // the stream began again at a packet's time: frames lost in the device, or times that jumped
        quint64 late = 0; // packets that came after their place had been written
        qint64 corrected = 0; // frames added (+) or left out (−) to stay with the clock
        qint64 delay = 0; // frames the whole track was moved later for a device that delivers late
        qint64 jitter = 0; // the furthest a packet's time was from its place in the stream, in frames
    };

    static constexpr qint64 kDriftStart = kAudioRate / 200; // 5 ms
    static constexpr qint64 kDriftStop = kAudioRate / 1000; // 1 ms
    static constexpr qint64 kBreak = kAudioRate / 20; // 50 ms: not a wander any more
    static constexpr qint64 kLateMargin = kAudioRate / 100; // 10 ms
    static constexpr qint64 kKept = kAudioRate / 2; // at most this much waits to be mixed

    // A packet of `frames` frames whose first is due at `at`. `pcm` is
    // frames × kAudioChannels samples, or null for silence. `gap`: the
    // device says frames were lost before this packet.
    void add(qint64 at, const qint16* pcm, qint64 frames, bool gap);

    // Paused: what waits is dropped and the next packet begins a stream.
    void rest();

    // Adds the frames from `first` on into `mixed` (interleaved). Called with
    // rising positions; what lies before `first` is let go.
    void mix(std::span<int> mixed, qint64 first);

    qint64 end() const { return m_end; } // where the next joined packet goes
    const Counts& counts() const { return m_counts; }
    QString summary() const;

private:
    struct Block {
        qint64 first = 0;
        std::vector<qint16> pcm;
        qint64 frames() const { return qint64(pcm.size() / kAudioChannels); }
    };

    std::deque<Block> m_blocks;
    Counts m_counts;
    qint64 m_end = 0;
    qint64 m_mixed = 0; // everything before this has been written to the file
    bool m_running = false;
    bool m_correcting = false;
    double m_drift = 0; // packet times against the stream, smoothed; + where the stream is behind the clock
};

} // namespace ws::capture::recording
