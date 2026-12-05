#!/usr/bin/env python3
"""Murmur's built-in sources: 16 original sounds made here from code (additive, modal, Karplus-Strong, noise
shaping), so the plugin ships no third-party audio. Licence: the same as the plugin (MIT), free to use in music.

    python tools/make_content.py            writes Content/Samples/NN Name.wav (44.1 kHz, 16-bit)

The file order is fixed (programs name the sources by number). Pitched sources are in C (root C3 = MIDI 60).
Needs numpy. Deterministic: the same files every run.
"""
import math
import os
import struct
import sys

import numpy as np

SR = 44100
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "Content", "Samples")
RNG = np.random.default_rng(20261204)


def hz(midi):
    return 440.0 * 2.0 ** ((midi - 69) / 12.0)


def t_axis(sec):
    return np.arange(int(sec * SR)) / SR


def fade(x, a=0.01, r=0.05):
    n = len(x)
    na, nr = int(a * SR), int(r * SR)
    env = np.ones(n)
    if na > 0:
        env[:na] = np.linspace(0, 1, na) ** 2
    if nr > 0:
        env[-nr:] = np.linspace(1, 0, nr) ** 2
    return x * env


def smooth_noise(n, rate_hz, seed=None):
    """A slow random curve (-1..1), cosine-interpolated points every 1/rate_hz seconds."""
    rng = np.random.default_rng(seed) if seed is not None else RNG
    step = max(1, int(SR / rate_hz))
    pts = rng.uniform(-1, 1, n // step + 3)
    idx = np.arange(n) / step
    i0 = np.floor(idx).astype(int)
    f = idx - i0
    w = 0.5 - 0.5 * np.cos(np.pi * f)
    return pts[i0] * (1 - w) + pts[i0 + 1] * w


def spec_filter(x, fn):
    """Static filter in the frequency domain: fn(freqs) -> gain."""
    n = len(x)
    X = np.fft.rfft(x)
    f = np.fft.rfftfreq(n, 1.0 / SR)
    return np.fft.irfft(X * fn(f), n)


def lowpass_gain(fc, order=2):
    return lambda f: 1.0 / np.sqrt(1.0 + (f / fc) ** (2 * order))


def highpass_gain(fc, order=2):
    return lambda f: 1.0 / np.sqrt(1.0 + (np.maximum(f, 1e-3) / fc) ** (-2 * order))


def bandpass_gain(fc, q):
    return lambda f: 1.0 / np.sqrt(1.0 + (q * (f / fc - fc / np.maximum(f, 1e-3))) ** 2)


def formant_weight(freq, vowel):
    """Spectral envelope of a sung vowel at freq (Hz)."""
    table = {"a": [(800, 80, 1.0), (1150, 90, 0.5), (2900, 120, 0.25), (3900, 130, 0.1)],
             "e": [(400, 60, 1.0), (1600, 80, 0.3), (2700, 120, 0.2), (3300, 150, 0.1)],
             "i": [(250, 60, 1.0), (1750, 90, 0.12), (2600, 100, 0.12), (3050, 120, 0.08)],
             "o": [(450, 70, 1.0), (800, 80, 0.4), (2830, 100, 0.1), (3500, 130, 0.05)],
             "u": [(325, 50, 1.0), (700, 60, 0.2), (2530, 170, 0.05), (3500, 180, 0.03)]}
    w = np.zeros_like(freq, dtype=float)
    for fc, bw, g in table[vowel]:
        w += g / (1.0 + ((freq - fc) / bw) ** 2)
    return w + 0.002


def additive(freqs, amps, t, phases=None):
    out = np.zeros_like(t)
    for k, (f, a) in enumerate(zip(freqs, amps)):
        if np.isscalar(f) and f >= SR * 0.45:
            continue
        ph = 0.0 if phases is None else phases[k]
        if np.isscalar(f):
            out += a * np.sin(2 * np.pi * f * t + ph)
        else:   # f is a per-sample frequency curve
            out += a * np.sin(2 * np.pi * np.cumsum(f) / SR + ph)
    return out


def norm(x, peak=0.89):
    m = np.max(np.abs(x))
    return x * (peak / m) if m > 0 else x


def write_wav(name, chans):
    os.makedirs(OUT, exist_ok=True)
    chans = [spec_filter(c, highpass_gain(18, 2)) for c in chans]       # no DC, no sub-sonic rumble
    m = max(np.max(np.abs(c)) for c in chans)
    chans = [c * (0.89 / m) for c in chans]
    data = np.stack(chans, axis=1) if len(chans) > 1 else chans[0][:, None]
    data = np.clip(np.round(data * 32767.0), -32768, 32767).astype("<i2")
    path = os.path.join(OUT, name + ".wav")
    ch = data.shape[1]
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + data.nbytes) + b"WAVE")
        f.write(b"fmt " + struct.pack("<IHHIIHH", 16, 1, ch, SR, SR * ch * 2, ch * 2, 16))
        f.write(b"data" + struct.pack("<I", data.nbytes) + data.tobytes())
    print("  %-22s %5.2f s  %s  %4d KB" % (name, data.shape[0] / SR, "stereo" if ch == 2 else "mono  ", os.path.getsize(path) // 1024))


def stereo(l, r, peak=0.89):
    m = max(np.max(np.abs(l)), np.max(np.abs(r)))
    g = peak / m if m > 0 else 1.0
    return [l * g, r * g]


# ------------------------------------------------------------------------------------------------------------------
def glass_pad():
    t = t_axis(8.0)
    notes = [48, 52, 55, 59, 62]          # C3 E3 G3 B3 D4 (Cmaj9)
    out = []
    for side, det in ((0, -3.0), (1, 3.0)):
        x = np.zeros_like(t)
        for i, n in enumerate(notes):
            f0 = hz(n) * 2 ** (det / 1200.0)
            for h in range(1, 9):
                fr = f0 * h * (1 + 0.0007 * h * h)                  # a little glassy stretch
                a = (1.0 / h ** 1.3) * (1.0 + 0.6 * smooth_noise(len(t), 0.3 + 0.1 * h, seed=side * 100 + i * 10 + h))
                x += a * np.sin(2 * np.pi * fr * t + RNG.uniform(0, 6.28))
        x = fade(x, 1.5, 1.5)
        out.append(x)
    return stereo(*out)


def dust_choir():
    t = t_axis(8.0)
    notes = [48, 55, 60, 64]
    vowels = ["a", "o", "a", "e"]
    seg = len(t) // (len(vowels) - 1)
    out = []
    for side in (0, 1):
        x = np.zeros_like(t)
        for n in notes:
            for singer in range(3):
                f0 = hz(n) * 2 ** (RNG.uniform(-8, 8) / 1200.0)
                vib = 1 + 0.004 * np.sin(2 * np.pi * RNG.uniform(4.5, 5.8) * t + RNG.uniform(0, 6)) + 0.002 * smooth_noise(len(t), 1.5)
                fcurve = f0 * vib
                ph = 2 * np.pi * np.cumsum(fcurve) / SR
                for h in range(1, 40):
                    fh = f0 * h
                    if fh > 7000:
                        break
                    # formant weight morphing through the vowels over time
                    w = np.zeros_like(t)
                    for k in range(len(vowels) - 1):
                        a0, a1 = formant_weight(np.array([fh]), vowels[k])[0], formant_weight(np.array([fh]), vowels[k + 1])[0]
                        s = slice(k * seg, (k + 1) * seg if k < len(vowels) - 2 else len(t))
                        u = np.linspace(0, 1, s.stop - s.start)
                        w[s] = a0 + (a1 - a0) * (0.5 - 0.5 * np.cos(np.pi * u))
                    x += w * np.sin(h * ph + RNG.uniform(0, 6.28)) / math.sqrt(h)
        breath = spec_filter(RNG.normal(0, 1, len(t)), lambda f: formant_weight(f, "a") * (f > 300))
        x = x / np.max(np.abs(x)) + 0.05 * breath / np.max(np.abs(breath))
        out.append(fade(x, 0.8, 1.2))
    return stereo(*out)


def bowed_metal():
    t = t_axis(8.0)
    f0 = hz(48)
    ratios = [1.0, 2.32, 4.25, 6.63, 9.38, 12.53, 16.1, 20.2]
    out = []
    for side in (0, 1):
        x = np.zeros_like(t)
        for k, r in enumerate(ratios):
            amp = (0.7 / (k + 1) ** 0.8) * (0.55 + 0.45 * smooth_noise(len(t), 0.5 + 0.2 * k, seed=side * 50 + k)) ** 2
            x += amp * np.sin(2 * np.pi * f0 * r * (1 + 0.0004 * (side - 0.5)) * t + RNG.uniform(0, 6))
        bow = spec_filter(RNG.normal(0, 1, len(t)), bandpass_gain(f0 * 6.63, 4)) * 0.08
        x = x + bow / np.max(np.abs(bow)) * 0.15
        out.append(fade(x, 1.2, 1.0))
    return stereo(*out)


def piano_note(n, dur, vel=1.0):
    t = t_axis(dur)
    f0 = hz(n)
    x = np.zeros_like(t)
    for h in range(1, 18):
        fr = f0 * h * math.sqrt(1 + 0.0004 * h * h)
        if fr > 9000:
            break
        decay = 1.2 + 0.25 * h
        a = vel * math.exp(-0.35 * h) * (1.0 / h ** 0.5)
        x += a * np.exp(-decay * t * (1 + 0.15 * (n - 48) / 12)) * np.sin(2 * np.pi * fr * t)
    att = np.minimum(1.0, t / 0.004)
    thump = np.exp(-t * 60) * np.sin(2 * np.pi * 70 * t) * 0.15 * vel
    return (x * att + thump)


def felt_piano():
    seq = [(0.0, 48, 0.9), (0.0, 55, 0.6), (0.7, 60, 0.7), (1.4, 64, 0.65), (2.1, 67, 0.6), (2.8, 71, 0.55),
           (3.5, 64, 0.6), (3.5, 53, 0.7), (4.2, 69, 0.55), (4.9, 72, 0.5), (5.6, 67, 0.55)]
    total = 7.0
    out = []
    for side in (0, 1):
        x = np.zeros(int(total * SR))
        for st, n, v in seq:
            note = piano_note(n, total - st, v)
            pan = 0.5 + (n - 60) / 40.0
            g = (1 - pan) if side == 0 else pan
            i = int(st * SR)
            x[i:i + len(note)] += note[: len(x) - i] * (0.6 + 0.8 * g)
        x = spec_filter(x, lowpass_gain(3200, 1))
        out.append(fade(x, 0.002, 0.4))
    return stereo(*out)


def saw_additive(fcurve, t, cutoff):
    ph = 2 * np.pi * np.cumsum(fcurve) / SR
    f0 = float(np.mean(fcurve))
    x = np.zeros_like(t)
    for h in range(1, 60):
        if f0 * h > cutoff * 3 or f0 * h > 16000:
            break
        x += (1.0 / h) * math.exp(-(f0 * h) / cutoff) * np.sin(h * ph)
    return x


def tape_strings():
    t = t_axis(8.0)
    notes = [48, 55, 60, 64, 67]
    wow = 1 + 0.0025 * np.sin(2 * np.pi * 0.55 * t) + 0.0015 * smooth_noise(len(t), 3)
    out = []
    for side in (0, 1):
        x = np.zeros_like(t)
        for n in notes:
            for d in (-7, 0, 7):
                f = hz(n) * 2 ** ((d + (3 if side else -3)) / 1200.0) * wow
                x += saw_additive(f, t, 3000)
        swell = 0.75 + 0.25 * np.sin(2 * np.pi * 0.12 * t - 1.2)
        out.append(fade(x * swell, 1.6, 1.4))
    return stereo(*out)


def kalimba():
    melody = [(0.0, 72), (0.4, 76), (0.8, 79), (1.2, 84), (1.8, 81), (2.2, 79), (2.6, 76), (3.2, 72), (3.6, 74),
              (4.0, 76), (4.6, 79), (5.0, 72)]
    total = 6.0
    x = np.zeros(int(total * SR))
    for st, n in melody:
        t = t_axis(total - st)
        f0 = hz(n - 12)
        note = (np.sin(2 * np.pi * f0 * t) * np.exp(-t * 2.2) + 0.35 * np.sin(2 * np.pi * f0 * 5.4 * t) * np.exp(-t * 9)
                + 0.12 * np.sin(2 * np.pi * f0 * 2.0 * t) * np.exp(-t * 5))
        note *= np.minimum(1.0, t / 0.0015)
        i = int(st * SR)
        x[i:i + len(note)] += note[: len(x) - i]
    return [norm(fade(x, 0.0, 0.3))]


def stft_noise(total, envfn, seed):
    """Noise shaped by a time-varying spectral envelope (overlap-add of random-phase frames)."""
    rng = np.random.default_rng(seed)
    n = int(total * SR)
    N, hop = 2048, 512
    win = np.hanning(N)
    out = np.zeros(n + N)
    freqs = np.fft.rfftfreq(N, 1.0 / SR)
    for start in range(0, n, hop):
        tt = start / SR
        mag = envfn(freqs, tt)
        spec = mag * np.exp(1j * rng.uniform(0, 2 * np.pi, len(freqs)))
        out[start:start + N] += np.fft.irfft(spec, N) * win
    return out[:n]


def breath():
    total = 6.0

    def env(f, tt):
        swell = 0.5 + 0.5 * math.sin(2 * math.pi * tt / 3.0 - 1.5)
        fc = 600 + 2200 * swell
        return (swell ** 1.5) * (1.0 / (1 + ((f - fc) / (900 + 600 * swell)) ** 2) + 0.25 / (1 + (f / 6000.0) ** 2)) * (f > 120)
    l = stft_noise(total, env, 11)
    r = stft_noise(total, env, 12)
    return stereo(fade(l, 0.3, 0.5), fade(r, 0.3, 0.5))


def vinyl_room():
    total = 6.0
    n = int(total * SR)
    t = t_axis(total)
    out = []
    for side in (0, 1):
        rng = np.random.default_rng(30 + side)
        crackle = np.zeros(n)
        idx = rng.integers(0, n, 420)
        crackle[idx] = rng.normal(0, 1, 420) * rng.uniform(0.2, 1.0, 420) ** 3
        crackle = spec_filter(crackle, bandpass_gain(2500, 0.7))
        crackle = np.tanh(crackle / (np.max(np.abs(crackle)) * 0.25)) * 0.35     # tame the loudest pops
        hiss = spec_filter(rng.normal(0, 1, n), lambda f: highpass_gain(3000, 1)(f) * lowpass_gain(9000, 1)(f)) * 0.04
        room = spec_filter(rng.normal(0, 1, n), lambda f: lowpass_gain(400, 2)(f) * (f > 30)) * 0.25
        hum = 0.02 * (np.sin(2 * np.pi * 50 * t) + 0.5 * np.sin(2 * np.pi * 100 * t))
        tone = 0.12 * np.sin(2 * np.pi * hz(48) * t + 0.3 * np.sin(2 * np.pi * 0.5 * t)) * (0.6 + 0.4 * smooth_noise(n, 0.4, 7))
        out.append(fade(crackle + hiss + room + hum + tone, 0.2, 0.3))
    return stereo(*out)


def bell(f0, dur, t0, x, pan, amp):
    t = t_axis(dur)
    ratios = [(0.5, 1.2, 0.5), (1.0, 1.0, 1.0), (1.19, 1.4, 0.6), (1.56, 1.7, 0.45), (2.0, 2.0, 0.5), (2.51, 2.6, 0.3),
              (3.01, 3.2, 0.25), (4.12, 4.4, 0.18)]
    note = np.zeros_like(t)
    for r, d, a in ratios:
        note += a * np.exp(-t * d * 1.1) * np.sin(2 * np.pi * f0 * r * t + RNG.uniform(0, 6))
    note *= np.minimum(1.0, t / 0.001) * amp
    i = int(t0 * SR)
    m = min(len(note), x.shape[1] - i)
    x[0, i:i + m] += note[:m] * math.cos(pan * math.pi / 2)
    x[1, i:i + m] += note[:m] * math.sin(pan * math.pi / 2)


def bell_tree():
    total = 7.0
    x = np.zeros((2, int(total * SR)))
    scale = [72, 74, 76, 79, 81, 84, 86, 88, 91]
    times = sorted(RNG.uniform(0, 5.2, 26))
    for k, st in enumerate(times):
        bell(hz(int(RNG.choice(scale))), total - st, st, x, RNG.uniform(0.1, 0.9), RNG.uniform(0.3, 1.0))
    bell(hz(60), total, 0.0, x, 0.5, 1.2)
    return stereo(fade(x[0], 0.0, 0.5), fade(x[1], 0.0, 0.5))


def sub_drone():
    t = t_axis(6.0)
    f0 = hz(36)
    move = smooth_noise(len(t), 0.4, 5)
    x = (np.sin(2 * np.pi * f0 * t) + 0.45 * np.sin(2 * np.pi * 2 * f0 * t + 0.4)
         + (0.18 + 0.12 * move) * np.sin(2 * np.pi * 3 * f0 * t) + (0.08 + 0.08 * move) * np.sin(2 * np.pi * 5 * f0 * t))
    x = np.tanh(1.4 * x)
    return [norm(fade(x, 0.8, 0.8))]


def vowels():
    t = t_axis(6.0)
    f0 = hz(48)
    vib = 1 + 0.006 * np.sin(2 * np.pi * 5.2 * t) * np.minimum(1.0, t / 1.0)
    ph = 2 * np.pi * np.cumsum(f0 * vib) / SR
    order = ["a", "e", "i", "o", "u"]
    seg = len(t) / (len(order) - 1)
    x = np.zeros_like(t)
    for h in range(1, 50):
        fh = f0 * h
        if fh > 8000:
            break
        w = np.zeros_like(t)
        for k in range(len(order) - 1):
            a0 = formant_weight(np.array([fh]), order[k])[0]
            a1 = formant_weight(np.array([fh]), order[k + 1])[0]
            s0, s1 = int(k * seg), int((k + 1) * seg) if k < len(order) - 2 else len(t)
            u = np.linspace(0, 1, s1 - s0)
            w[s0:s1] = a0 + (a1 - a0) * (0.5 - 0.5 * np.cos(np.pi * u))
        x += w * np.sin(h * ph) / math.sqrt(h)
    return [norm(fade(x, 0.15, 0.4))]


def rain_glass():
    total = 6.0
    n = int(total * SR)
    x = np.zeros((2, n))
    rng = np.random.default_rng(77)
    for _ in range(900):
        st = rng.uniform(0, total - 0.1)
        f = rng.uniform(1800, 7500)
        d = rng.uniform(0.015, 0.09)
        t = t_axis(d)
        ping = np.sin(2 * np.pi * f * t) * np.exp(-t / (d / 5)) * rng.uniform(0.05, 0.5) ** 2
        p = rng.uniform(0, 1)
        i = int(st * SR)
        x[0, i:i + len(t)] += ping * math.cos(p * math.pi / 2)
        x[1, i:i + len(t)] += ping * math.sin(p * math.pi / 2)
    for c in (0, 1):
        x[c] += spec_filter(rng.normal(0, 1, n), lambda f: bandpass_gain(4000, 0.6)(f)) * 0.03
    return stereo(fade(x[0], 0.3, 0.3), fade(x[1], 0.3, 0.3))


def organ_swell():
    t = t_axis(7.0)
    notes = [48, 52, 55, 60]
    bars = [(1.0, 1.0), (2.0, 0.7), (3.0, 0.5), (4.0, 0.35), (6.0, 0.15)]
    swell = np.minimum(1.0, t / 2.5) ** 1.5 * (0.85 + 0.15 * np.sin(2 * np.pi * 0.2 * t))
    out = []
    for side in (0, 1):
        lfo = np.sin(2 * np.pi * 6.1 * t + side * math.pi / 2)
        fmod = 1 + 0.0012 * lfo
        x = np.zeros_like(t)
        for n in notes:
            ph = 2 * np.pi * np.cumsum(hz(n) * fmod) / SR
            for r, a in bars:
                x += a * np.sin(r * ph)
        x *= (0.8 + 0.2 * lfo) * swell
        out.append(fade(x, 0.0, 0.6))
    return stereo(*out)


def karplus(f0, dur, bright=0.5, seed=0):
    rng = np.random.default_rng(seed)
    n = int(dur * SR)
    L = int(SR / f0)
    buf = rng.uniform(-1, 1, L)
    buf = np.convolve(buf, [0.5, 0.5], "same") * (0.5 + bright * 0.5)
    buf -= buf.mean()
    out = np.zeros(n)
    idx = 0
    prev = 0.0
    decay = 0.996
    for i in range(n):
        v = buf[idx]
        nv = decay * (0.5 * v + 0.5 * prev)
        prev = v
        buf[idx] = nv
        out[i] = v
        idx += 1
        if idx >= L:
            idx = 0
    return out


def nylon_pluck():
    seq = [(0.0, 48), (0.35, 55), (0.7, 60), (1.05, 64), (1.6, 67), (2.1, 64), (2.5, 60), (3.0, 57), (3.35, 60),
           (3.7, 64), (4.2, 69), (4.8, 67)]
    total = 6.0
    x = np.zeros(int(total * SR))
    for k, (st, n) in enumerate(seq):
        note = karplus(hz(n), total - st, 0.4, seed=k)
        i = int(st * SR)
        x[i:i + len(note)] += note[: len(x) - i]
    x = spec_filter(x, lowpass_gain(4500, 1))
    return [norm(fade(x, 0.0, 0.2))]


def drum_loop():
    bpm = 92.0
    beat = 60.0 / bpm
    total = 8 * beat
    n = int(total * SR)
    x = np.zeros((2, n))
    rng = np.random.default_rng(5)

    def put(sig, at, pan=0.5):
        i = int(at * SR)
        m = min(len(sig), n - i)
        x[0, i:i + m] += sig[:m] * math.cos(pan * math.pi / 2) * 1.414
        x[1, i:i + m] += sig[:m] * math.sin(pan * math.pi / 2) * 1.414

    def kick():
        t = t_axis(0.5)
        f = 45 + 110 * np.exp(-t * 30)
        return np.sin(2 * np.pi * np.cumsum(f) / SR) * np.exp(-t * 7) * 0.9

    def snare():
        t = t_axis(0.35)
        noise = spec_filter(rng.normal(0, 1, len(t)), bandpass_gain(3000, 0.7))
        return (0.4 * np.sin(2 * np.pi * 190 * t) * np.exp(-t * 25) + 0.5 * noise / np.max(np.abs(noise)) * np.exp(-t * 14))

    def hat(open_=False):
        t = t_axis(0.25 if open_ else 0.06)
        noise = spec_filter(rng.normal(0, 1, len(t)), highpass_gain(7000, 2))
        return noise / np.max(np.abs(noise)) * np.exp(-t * (12 if open_ else 70)) * 0.3

    kicks = [0, 1.5, 2.5, 4, 5.5, 6.75]
    snares = [1, 3, 5, 7]
    for b in kicks:
        put(kick(), b * beat)
    for b in snares:
        put(snare(), b * beat, 0.45)
    for k in range(16):
        put(hat(k % 4 == 3), k * beat / 2 + (0.02 if k % 2 else 0), 0.65 if k % 2 else 0.35)
    put(snare() * 0.3, 7.75 * beat, 0.55)
    return stereo(x[0], x[1])


def night_birds():
    total = 8.0
    n = int(total * SR)
    t = t_axis(total)
    x = np.zeros((2, n))
    rng = np.random.default_rng(99)
    for _ in range(18):
        st = rng.uniform(0, total - 0.6)
        notes = rng.integers(2, 6)
        base = rng.uniform(2200, 4200)
        pan = rng.uniform(0.1, 0.9)
        for k in range(notes):
            d = rng.uniform(0.05, 0.14)
            tt = t_axis(d)
            sweep = base * (1 + rng.uniform(-0.3, 0.4) * tt / d)
            ch = np.sin(2 * np.pi * np.cumsum(sweep) / SR + 1.5 * np.sin(2 * np.pi * rng.uniform(30, 80) * tt))
            ch *= np.sin(np.pi * tt / d) ** 2 * rng.uniform(0.2, 0.6)
            i = int((st + k * (d + rng.uniform(0.02, 0.06))) * SR)
            m = min(len(tt), n - i)
            if m <= 0:
                continue
            x[0, i:i + m] += ch[:m] * math.cos(pan * math.pi / 2)
            x[1, i:i + m] += ch[:m] * math.sin(pan * math.pi / 2)
    cr = (np.sin(2 * np.pi * 4600 * t) * (np.sin(2 * np.pi * 28 * t) > 0.6) * (np.sin(2 * np.pi * 0.9 * t) > 0) * 0.03)
    for c in (0, 1):
        wind = spec_filter(rng.normal(0, 1, n), lowpass_gain(500, 2)) * (0.5 + 0.5 * smooth_noise(n, 0.3, 40 + c))
        x[c] += 0.4 * wind / np.max(np.abs(wind)) + cr * (0.6 if c else 1.0)
    return stereo(fade(x[0], 0.8, 0.8), fade(x[1], 0.8, 0.8))


SOURCES = [("01 Glass Pad", glass_pad), ("02 Dust Choir", dust_choir), ("03 Bowed Metal", bowed_metal),
           ("04 Felt Piano", felt_piano), ("05 Tape Strings", tape_strings), ("06 Kalimba", kalimba),
           ("07 Breath", breath), ("08 Vinyl Room", vinyl_room), ("09 Bell Tree", bell_tree),
           ("10 Sub Drone", sub_drone), ("11 Vowels", vowels), ("12 Rain Glass", rain_glass),
           ("13 Organ Swell", organ_swell), ("14 Nylon Pluck", nylon_pluck), ("15 Drum Loop", drum_loop),
           ("16 Night Birds", night_birds)]


def main():
    only = sys.argv[1:]
    if os.path.isdir(OUT) and not only:
        for f in os.listdir(OUT):
            if f.lower().endswith(".wav"):
                os.remove(os.path.join(OUT, f))
    print("make_content: writing %s" % os.path.abspath(OUT))
    for name, fn in SOURCES:
        if only and not any(o.lower() in name.lower() for o in only):
            continue
        write_wav(name, fn())
    total = sum(os.path.getsize(os.path.join(OUT, f)) for f in os.listdir(OUT))
    print("make_content: %d files, %.1f MB" % (len(os.listdir(OUT)), total / 1048576.0))


if __name__ == "__main__":
    main()
