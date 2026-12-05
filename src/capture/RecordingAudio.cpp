#include "RecordingAudio.h"

#include <algorithm>
#include <cmath>
#include <cstring>

using namespace Qt::StringLiterals;

namespace ws::capture::recording {

namespace {

// Packet times are averaged over about this many packets (a third of a
// second) before they count as the stream's distance from the clock.
constexpr double kSmoothing = 32;
// A frame is added or left out for each of these in a packet.
constexpr qint64 kCorrectEvery = kAudioRate / 100;

}

qint64 audioPacketTime(quint64 deviceTime, bool trusted, qint64 now, qint64 frames, qint64 counterFrequency)
{
    constexpr qint64 kSecond = 10'000'000;
    const qint64 read = now - frames * kSecond / kAudioRate;
    if (!trusted) return read;
    auto time = qint64(deviceTime);
    if (counterFrequency > 0) {
        const double turn = 18446744073709551616.0 / double(counterFrequency); // 2^64 counts × 100 ns
        time += qint64(std::llround(std::round(double(now - time) / turn) * turn));
    }
    // The device keeps a fifth of a second: nothing is older, or yet to come.
    return time > now + kSecond / 10 || time < now - kSecond ? read : time;
}

void AudioTrack::add(qint64 at, const qint16* pcm, qint64 frames, bool gap)
{
    if (frames <= 0) return;
    ++m_counts.packets;
    at += m_counts.delay;
    qint64 first = at;
    qint64 length = frames;
    if (m_running && !gap && std::abs(at - m_end) <= kBreak) {
        first = m_end;
        const double error = double(at - m_end);
        m_counts.jitter = std::max(m_counts.jitter, qint64(std::llround(std::abs(error - m_drift))));
        m_drift += (error - m_drift) / kSmoothing;
        if (std::abs(m_drift) > double(kDriftStart))
            m_correcting = true;
        else if (std::abs(m_drift) < double(kDriftStop))
            m_correcting = false;
        if (m_correcting && frames >= kCorrectEvery / 2) {
            const qint64 step = std::max<qint64>(1, frames / kCorrectEvery) * (m_drift > 0 ? 1 : -1);
            length += step;
            m_drift -= double(step);
            m_counts.corrected += step;
        }
        if (first < m_mixed) {
            // The device delivers later than the recorder waits: its place
            // is already in the file. The whole track moves a little later
            // once, and stays in one piece from there on.
            const qint64 move = m_mixed - first + kLateMargin;
            m_counts.delay += move;
            first += move;
            ++m_counts.late;
        }
    } else {
        // A stream begins: at its time, but never over what came before.
        if (m_running) {
            first = std::max(at, m_end);
            ++m_counts.breaks;
        }
        m_drift = 0;
        m_correcting = false;
    }

    Block block;
    block.first = first;
    block.pcm.resize(size_t(length) * kAudioChannels);
    if (pcm && length == frames) {
        std::memcpy(block.pcm.data(), pcm, block.pcm.size() * sizeof(qint16));
    } else if (pcm) {
        // One frame more or fewer over the whole packet: each frame a little
        // earlier or later than it was, between its two neighbours.
        for (qint64 frame = 0; frame < length; ++frame) {
            const double position = double(frame) * double(frames) / double(length);
            const qint64 before = std::min(qint64(position), frames - 1);
            const qint64 after = std::min(before + 1, frames - 1);
            const double part = position - double(before);
            for (int channel = 0; channel < kAudioChannels; ++channel) {
                const double a = pcm[before * kAudioChannels + channel], b = pcm[after * kAudioChannels + channel];
                block.pcm[size_t(frame) * kAudioChannels + channel] = qint16(std::lround(a + (b - a) * part));
            }
        }
    }
    m_end = first + length;
    m_running = true;
    m_blocks.push_back(std::move(block));
    // No more than kKept, even when an encoder stalls.
    while (m_blocks.size() > 1 && m_blocks.back().first - m_blocks.front().first > kKept)
        m_blocks.pop_front();
}

void AudioTrack::rest()
{
    m_blocks.clear();
    m_running = false;
    m_correcting = false;
    m_drift = 0;
}

void AudioTrack::mix(std::span<int> mixed, qint64 first)
{
    const qint64 end = first + qint64(mixed.size() / kAudioChannels);
    m_mixed = std::max(m_mixed, end);
    while (!m_blocks.empty() && m_blocks.front().first + m_blocks.front().frames() <= first)
        m_blocks.pop_front();
    for (const auto& block : m_blocks) {
        const qint64 from = std::max(first, block.first);
        const qint64 to = std::min(end, block.first + block.frames());
        for (qint64 frame = from; frame < to; ++frame)
            for (int channel = 0; channel < kAudioChannels; ++channel)
                mixed[size_t(frame - first) * kAudioChannels + channel] += block.pcm[size_t(frame - block.first) * kAudioChannels + channel];
    }
}

QString AudioTrack::summary() const
{
    const auto ms = [](qint64 frames) { return QString::number(double(frames) * 1000 / kAudioRate, 'f', 1); };
    return u"%1 packets, %2 breaks, %3 late (moved %4 ms), %5 frames corrected, times within %6 ms"_s
        .arg(m_counts.packets).arg(m_counts.breaks).arg(m_counts.late).arg(ms(m_counts.delay))
        .arg(m_counts.corrected).arg(ms(m_counts.jitter));
}

} // namespace ws::capture::recording
