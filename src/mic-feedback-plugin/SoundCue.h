// Minimal synthesized audio cues (Start, Stop, Cancel) for voice dictation.
// Uses tiny in-memory PCM WAV buffers played asynchronously via PlaySoundW;
// zero external sound files and zero audio threads kept alive.
#pragma once

namespace micfeedback {

enum class CueKind {
    Start,
    Stop,
    Cancel,
};

void playSoundCue(CueKind kind) noexcept;

} // namespace micfeedback
