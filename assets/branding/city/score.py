"""Original 15-second stereo cue. All instruments, impulse responses and location sounds are synthetic."""

from math import tau
from pathlib import Path
import wave

import numpy as np


RATE = 48000


def hz(note):
    return 440.0 * 2.0 ** ((note - 69.0) / 12.0)


def seconds(length):
    return np.arange(round(length * RATE), dtype=np.float64) / RATE


def smooth(x):
    t = np.clip(x, 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


class Score:
    def __init__(self, length):
        self.t = seconds(length)
        self.rng = np.random.default_rng(8143)
        self.bus = np.zeros((len(self.t), 2))

    def mix(self, start, signal, pan=0.0):
        # Equal power pan. Allow notes to ring out beyond the end of the shot.
        i = round(start * RATE)
        stop = min(i + len(signal), len(self.t))
        if i >= stop:
            return
        angle = (np.asarray(pan) + 1.0) * tau / 8.0
        stereo = np.stack((signal * np.cos(angle), signal * np.sin(angle)), axis=-1)
        self.bus[i:stop] += stereo[: stop - i]

    def wind(self, t, center, spread=1.0):
        # A smooth random pressure band spanning roughly two octaves.
        n = 1 << (len(t) - 1).bit_length()
        f = np.fft.rfftfreq(n, 1.0 / RATE)
        band = np.exp(-0.5 * (np.log2(np.maximum(1.0, f) / center) / spread) ** 2)
        band[f < 28.0] = 0.0
        samples = np.fft.irfft(np.fft.rfft(self.rng.normal(size=n)) * band)[: len(t)]
        return samples / np.std(samples)

    def air(self, center, duration, frequency, gain, pan=0.0, width=0.81):
        start = max(0.0, center - duration)
        t = seconds(duration + center - start)
        bell = np.sin(t * tau * 0.5 / t[-1]) ** 2
        self.mix(start, self.wind(t, frequency, width) * bell * gain, pan)

    def bell(self, start, note, gain, pan=0.0, life=1.0):
        # Inharmonic partials of a struck glass rod. The shortest ones carry
        # only the attack. Stagger the longer partials for slow beating.
        t = seconds(min(6.0, 4.7 * life))
        x = np.zeros_like(t)
        for partial, amp, decay in [
            (1.0, 1.0, 1.05),
            (1.003, 0.37, 0.57),
            (2.006, 0.28, 0.6),
            (2.714, 0.105, 0.315),
            (3.948, 0.14, 0.23),
            (6.314, 0.037, 0.089),
        ]:
            pitch = hz(note) * partial
            if pitch < 16500.0:
                x += amp * np.cos(tau * pitch * t + 0.17 * partial) * np.exp(-t / (life * decay))
        x *= gain * smooth(t / 0.006) * smooth((t[-1] - t) / 0.23)
        self.mix(start, x, pan)
        self.mix(start + 0.363, x * 0.19, -pan * 0.83)
        self.mix(start + 0.739, x * 0.091, pan)

    def chord(self, start, attack, hold, release, notes, gain):
        t = seconds(attack + hold + release)
        env = smooth(t / attack) * smooth((t[-1] - t) / release)
        for i, note in enumerate(notes):
            # Two slightly detuned bowed voices on opposite sides of the stereo field.
            for side in (-1, 1):
                f = hz(note) * (1.0 + side * self.rng.uniform(0.0009, 0.0029))
                vibrato = self.rng.uniform(0.12, 0.38)
                p = tau * f * t + self.rng.uniform(0.0, tau) + 0.152 * np.sin(vibrato * tau * t)
                bow = 0.79 + 0.21 * np.sin(tau * (vibrato * 0.68) * t + note) ** 2
                tone = (
                    np.sin(p)
                    + 0.323 * np.sin(2 * p)
                    + 0.19 * env * np.sin(3 * p)
                    + 0.048 * np.sin(5 * p)
                )
                pan = side * (0.21 if note < 45 else 0.55 + 0.24 * np.cos(i))
                self.mix(start, tone * env * gain * bow * (0.89**i), pan)

    def pulse(self, start, note, gain):
        t = seconds(3.1)
        pitch = hz(note)
        phi = tau * (pitch * t + 4.4 * (1.0 - np.exp(-17.0 * t)))
        envelope = np.exp(-t * 0.95) * smooth(t / 0.028) * smooth((3.1 - t) / 0.83)
        self.mix(start, gain * envelope * (np.sin(phi) + 0.32 * np.sin(phi * 2.0)))
        self.air(start + 0.18, 0.79, 85, gain * 0.18)
        for side in (-1, 1):
            self.air(start + 0.06, 0.54, 1790, gain * 0.021, 0.66 * side)

    def lake(self):
        for pan in (-0.77, 0.77):
            self.air(12.8, 5.9, 190, 0.006, pan)
            self.air(13.2, 5.4, 1350, 0.006, pan)
            self.air(13.6, 4.7, 4220, 0.002, pan)
        # Groups of breaking wavelets, with tiny descending air bubbles.
        for _ in range(42):
            when = self.rng.uniform(9.16, 15.0)
            pan = self.rng.uniform(-1.0, 1.0)
            self.air(when, self.rng.uniform(0.21, 0.9), self.rng.uniform(500, 3400), 0.0029, pan)
            t = seconds(0.085)
            f = self.rng.uniform(620.0, 1780.0)
            bubble = np.sin(tau * f * t * (1.0 + 2.0 * t)) * np.exp(-74.0 * t) * smooth(t / 0.009)
            self.mix(when, bubble * 0.009, pan)
        # One short Doppler pass as the illuminated train crosses the viaduct.
        t = seconds(4.5)
        env = np.sin(t * 0.5 * tau / t[-1]) ** 2
        carrier = tau * (184 * t - 7.9 * t * t)
        passby = 0.0085 * np.sin(carrier) + 0.003 * np.sin(carrier * 4.0)
        passby += 0.0089 * self.wind(t, 410.0, 0.66)
        self.mix(10.47, 1.76 * passby * env, np.linspace(-0.14, 0.91, len(t)))

    def reverberate(self):
        t = seconds(3.65)
        n = 1 << (len(self.t) + len(t) - 1).bit_length()
        dry = self.bus.copy()
        for channel in range(2):
            ir = 0.6 * self.wind(t, 800.0, 1.36) + 0.18 * self.wind(t, 4920.0, 0.77)
            ir *= smooth((t - 0.015) / 0.051) * np.exp(-2.0 * t)
            ir *= 0.422 / np.linalg.norm(ir)
            source = 0.72 * dry[:, channel] + 0.28 * dry[:, 1 - channel]
            tail = np.fft.irfft(np.fft.rfft(source, n) * np.fft.rfft(ir, n))
            self.bus[:, channel] += tail[: len(self.t)]

    def compose(self):
        # First light, then two phrases in F-sharp minor over a rising bass.
        self.air(0.53, 1.42, 4200, 0.009, -0.15)
        self.bell(0.088, 85, 0.029, -0.18, 1.51)
        self.bell(0.277, 92, 0.019, 0.3, 0.6)
        self.pulse(0.67, 30, 0.234)
        self.chord(0.0, 1.65, 1.09, 2.38, [42, 49, 56, 61, 64], 0.058)
        self.chord(2.42, 1.54, 1.09, 2.27, [38, 45, 52, 57, 61, 66], 0.062)
        self.chord(4.67, 1.91, 0.54, 1.91, [40, 47, 54, 59, 64, 69], 0.053)
        for i, note in enumerate([73, 80, 85, 88, 78, 81, 85, 90, 88, 83, 80, 76]):
            t = 1.01 + 0.36 * i
            self.bell(t, note, 0.023 + 0.013 * (i % 4 == 0), 0.64 * np.sin(i * 1.52 - 1.0), 0.66)
        for _ in range(69):
            t = self.rng.uniform(0.83, 5.8)
            self.bell(
                t,
                self.rng.choice([85, 88, 90, 92, 95, 97, 100]),
                0.006,
                self.rng.uniform(-0.88, 0.88),
                0.104,
            )
        for side in (-1, 1):
            self.air(2.6, 0.96, 1543, 0.005, 0.68 * side)
            self.air(4.1, 2.6, 133, 0.014, 0.61 * side)
            self.air(5.5, 2.0, 2680, 0.004, 0.52 * side)
            self.air(7.36, 1.57, 448, 0.013, 0.78 * side)
            self.air(7.46, 1.08, 4830, 0.006, 0.56 * side)
        # The dawn reveals a D major ninth and resolves to an open A chord.
        self.bell(5.61, 71, 0.051, 0.23, 1.51)
        self.bell(6.32, 76, 0.046, -0.39, 1.21)
        self.pulse(7.22, 26, 0.36)
        self.chord(6.59, 0.98, 1.76, 2.23, [38, 45, 50, 54, 57, 61, 64, 69], 0.089)
        self.chord(9.17, 1.22, 1.19, 2.47, [40, 47, 52, 57, 59, 64, 68, 71], 0.056)
        self.pulse(10.93, 33, 0.201)
        self.chord(10.54, 1.32, 0.37, 2.68, [33, 45, 52, 56, 61, 64, 71, 76], 0.067)
        for i, (start, note) in enumerate(
            [
                (7.34, 78),
                (7.7, 81),
                (8.44, 85),
                (9.53, 83),
                (10.26, 80),
                (10.97, 76),
                (11.69, 73),
                (12.41, 81),
            ]
        ):
            self.bell(start, note, 0.042, 0.46 * np.cos(tau * i / 5.0), 1.08)
        self.lake()
        self.reverberate()
        self.bus *= smooth((self.t[-1] - self.t) / 1.07)[:, None]
        self.bus *= smooth(self.t / 0.023)[:, None]
        peak = np.max(abs(self.bus))
        self.bus = np.tanh(self.bus * 1.28 / peak) * 0.76
        return self.bus


def write_score(path: Path, length: float):
    data = Score(length).compose()
    if not np.all(np.isfinite(data)):
        raise ValueError("Invalid samples in soundtrack")
    with wave.open(str(path), "wb") as file:
        file.setnchannels(2)
        file.setsampwidth(2)
        file.setframerate(RATE)
        file.writeframes(np.rint(data * 32767.0).astype("<i2").tobytes())
