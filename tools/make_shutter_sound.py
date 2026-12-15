"""Generates resources/sounds/shutter.wav, the screenshot plugin's 快门声
(GitHub #727): a camera's two clicks, synthesized here so that there is no
one's recording to license. As loud as copy.wav (peak -10 dBFS), 44.1 kHz
mono, about 150 ms.

Usage: python tools/make_shutter_sound.py   (requires numpy)
"""
import pathlib
import wave

import numpy as np

RATE = 44100
PEAK = 10 ** (-10 / 20)


def click(rng, ms, tones, decay_ms, noise):
    """A mechanism hitting its stop: noise above 1.5 kHz and a few damped
    resonances, gone within a few decay times."""
    t = np.arange(int(RATE * ms / 1000)) / RATE
    hiss = rng.standard_normal(t.size)
    hiss = np.diff(hiss, prepend=hiss[0])  # tilted to the highs
    out = noise * hiss + sum(a * np.sin(2 * np.pi * f * t) for f, a in tones)
    envelope = np.exp(-t / (decay_ms / 1000)) * np.minimum(1, t / 0.0004)
    return out * envelope


def main():
    rng = np.random.default_rng(727)  # the same file every run
    out = np.zeros(int(RATE * 0.15))
    opening = click(rng, 45, [(2300, 0.5), (3900, 0.3)], 6, 0.45)
    closing = click(rng, 70, [(1400, 0.7), (2900, 0.35)], 11, 0.5)
    out[: opening.size] += 0.75 * opening
    start = int(RATE * 0.072)
    out[start : start + closing.size] += closing
    out *= PEAK / np.abs(out).max()

    path = pathlib.Path(__file__).resolve().parent.parent / "resources" / "sounds" / "shutter.wav"
    with wave.open(str(path), "wb") as file:
        file.setnchannels(1)
        file.setsampwidth(2)
        file.setframerate(RATE)
        file.writeframes(np.round(out * 32767).astype("<i2").tobytes())
    print(path, path.stat().st_size, "bytes")


if __name__ == "__main__":
    main()
