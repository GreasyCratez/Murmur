// mm/grains.h - the grain engine shared by Murmur and Murmur FX.
//
// SPDX-License-Identifier: MIT
//
// A grain is a short window of a source, read at its own speed (pitch, direction), panned and faded in and out by
// the grain window. Many grains overlap to make a cloud.
//
//   Window     the grain envelope as a 1024-point table, rebuilt only when Sides / Tilt / Curve move.
//              Sides = how much of the grain is fade, Tilt = attack against decay, Curve = soft (sine) .. hann ..
//              sharp (cubic). The table starts and ends at exactly 0, so a grain can never click.
//   Grain      one playing grain: where it reads, how fast, how far through its window, its gains.
//   GrainPool  a fixed set of grains (no allocation). When it is full, new grains are skipped (never cut short).
//   renderSampleGrain  reads a SourceData (instrument): int16, mono or stereo, with up to three spectral bands.
//   renderRingGrain    reads a float ring buffer (effect): the live history of the input.
//
// Interpolation: 4-point Hermite on 64-bit CPUs (arm64 MPCs, desktop), linear on 32-bit ARM to save CPU.
// Per sample a grain costs one window lookup, one interpolated read per channel (three when the layers differ),
// and a few multiply-adds. No transcendental functions run per sample.
#ifndef MM_GRAINS_H
#define MM_GRAINS_H

#include "common.h"
#include "source.h"

#include <cmath>
#include <cstdint>

namespace mm {

#if defined(__aarch64__) || defined(__x86_64__) || defined(_M_X64)
constexpr bool kHQ = true;
constexpr int kMaxGrains = 96;
#else
constexpr bool kHQ = false;
constexpr int kMaxGrains = 48;
#endif

constexpr int kWinSize = 1024;

// ---------------------------------------------------------------------------------------------------------------
// Window
// ---------------------------------------------------------------------------------------------------------------
struct Window
{
    float t[kWinSize + 2];
    float meanSq = 0.375f;     // mean of w^2 over the grain: used to keep the cloud's level steady
    float sides_ = -1.0f, tilt_ = -9.0f, curve_ = -1.0f;

    Window() { build(0.7f, 0.0f, 0.5f); }

    // the soft (quarter sine) and hann fade shapes as tables, made once (the first Window is built in a constructor,
    // never on the audio thread), so rebuilding while a knob turns costs no trig at all
    struct FadeTables
    {
        float hann[kWinSize + 2], soft[kWinSize + 2];
        FadeTables()
        {
            for (int i = 0; i <= kWinSize + 1; ++i)
            {
                const float x = std::fmin(1.0f, (float)i / (float)kWinSize);
                hann[i] = 0.5f - 0.5f * std::cos(kPi * x);
                soft[i] = std::sin(0.5f * kPi * x);
            }
        }
    };
    static const FadeTables& tables() { static const FadeTables t; return t; }

    static float fade(float x, float curve)
    {
        const FadeTables& T = tables();
        x = clampv(x, 0.0f, 1.0f) * (float)kWinSize;
        const int i = (int)x;
        const float f = x - (float)i;
        const float hann = T.hann[i] + (T.hann[i + 1] - T.hann[i]) * f;
        if (curve < 0.5f)
        {
            const float soft = T.soft[i] + (T.soft[i + 1] - T.soft[i]) * f;
            return lerp(soft, hann, curve * 2.0f);
        }
        const float y = x * (1.0f / (float)kWinSize);
        return lerp(hann, y * y * y, (curve - 0.5f) * 2.0f);
    }

    // sides 0..1, tilt -1..1 (negative = slow swell, positive = pluck), curve 0..1. Returns true if it changed.
    bool build(float sides, float tilt, float curve)
    {
        if (std::fabs(sides - sides_) < 1e-4f && std::fabs(tilt - tilt_) < 1e-4f && std::fabs(curve - curve_) < 1e-4f) return false;
        sides_ = sides; tilt_ = tilt; curve_ = curve;
        const float s = clampv(sides, 0.0f, 1.0f) * 0.94f + 0.06f;           // never a hard edge
        const float tl = clampv(tilt, -1.0f, 1.0f);
        float a = s * (1.0f - tl) * 0.5f, d = s * (1.0f + tl) * 0.5f;
        a = clampv(a, 0.03f, 0.97f); d = clampv(d, 0.03f, 0.97f);
        if (a + d > 1.0f) { const float k = 1.0f / (a + d); a *= k; d *= k; }
        double acc = 0.0;
        for (int i = 0; i <= kWinSize; ++i)
        {
            const float p = (float)i / (float)kWinSize;
            float v = 1.0f;
            if (p < a) v = fade(p / a, curve);
            if (p > 1.0f - d) v = std::fmin(v, fade((1.0f - p) / d, curve));
            t[i] = v;
            acc += (double)v * v;
        }
        t[0] = 0.0f; t[kWinSize] = 0.0f; t[kWinSize + 1] = 0.0f;
        meanSq = (float)(acc / (kWinSize + 1));
        if (meanSq < 0.02f) meanSq = 0.02f;
        return true;
    }

    inline float at(float ph) const
    {
        const float x = ph * (float)kWinSize;
        const int i = (int)x;
        const float f = x - (float)i;
        return t[i] + (t[i + 1] - t[i]) * f;
    }
};

// ---------------------------------------------------------------------------------------------------------------
// Grain + pool
// ---------------------------------------------------------------------------------------------------------------
struct Grain
{
    bool on = false;
    bool bands = false;
    int voice = 0;
    int delay = 0;              // samples to wait inside the current block before starting
    int32_t idx = 0;            // read position: integer part (source frames, or ring index)
    float frac = 0.0f;          //                fraction 0..1
    float inc = 1.0f;           // source frames per output sample, negative = backwards
    float ph = 0.0f, phInc = 0.0f;
    float gl = 0.0f, gr = 0.0f;
    float cF = 1.0f, cL = 0.0f, cA = 0.0f;   // band mix: full*cF + low*cL + air*cA
    const SourceData* src = nullptr;
};

struct GrainPool
{
    Grain g[kMaxGrains];
    int active = 0;
    Grain* alloc()
    {
        for (int i = 0; i < kMaxGrains; ++i)
            if (!g[i].on) { g[i].on = true; ++active; return &g[i]; }
        return nullptr;
    }
    void clear() { for (int i = 0; i < kMaxGrains; ++i) g[i].on = false; active = 0; }
    int count() const { int n = 0; for (int i = 0; i < kMaxGrains; ++i) n += g[i].on ? 1 : 0; return n; }
    bool uses(const SourceData* s) const { for (int i = 0; i < kMaxGrains; ++i) if (g[i].on && g[i].src == s) return true; return false; }
};

inline void advance(Grain& gr)
{
    gr.frac += gr.inc;
    const int di = (int)(gr.frac + 1024.0f) - 1024;      // floor for |frac| < 1024
    gr.idx += di;
    gr.frac -= (float)di;
}

inline float hermite(float xm1, float x0, float x1, float x2, float t)
{
    const float c1 = 0.5f * (x1 - xm1);
    const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + x0;
}

// read channel c of an int16 interleaved buffer at frame idx + t
inline float readI16(const int16_t* d, int ch, int c, int32_t idx, float t)
{
    const int16_t* p = d + (size_t)idx * ch + c;
    if (kHQ) return hermite((float)p[-ch], (float)p[0], (float)p[ch], (float)p[2 * ch], t) * (1.0f / 32768.0f);
    return ((float)p[0] + ((float)p[ch] - (float)p[0]) * t) * (1.0f / 32768.0f);
}

// Instrument: render one grain into L / R (n frames). The grain was placed so it never reads outside the source.
inline void renderSampleGrain(Grain& gr, const Window& w, float* L, float* R, int n)
{
    int k = 0;
    if (gr.delay > 0)
    {
        if (gr.delay >= n) { gr.delay -= n; return; }
        k = gr.delay; gr.delay = 0;
    }
    const SourceData* s = gr.src;
    const int ch = s->ch;
    const int16_t* F = s->full.data() + kPad * ch;
    const int16_t* Lo = s->low.empty() ? F : s->low.data() + kPad * ch;
    const int16_t* Ai = s->air.empty() ? F : s->air.data() + kPad * ch;
    const bool bands = gr.bands && !s->low.empty();
    const uint32_t frames = (uint32_t)s->frames;
    for (; k < n; ++k)
    {
        if ((uint32_t)gr.idx >= frames - 1u) { gr.on = false; return; }     // safety: never read outside
        const float e = w.at(gr.ph);
        float a, b;
        if (ch == 1)
        {
            a = readI16(F, 1, 0, gr.idx, gr.frac);
            if (bands) a = a * gr.cF + readI16(Lo, 1, 0, gr.idx, gr.frac) * gr.cL + readI16(Ai, 1, 0, gr.idx, gr.frac) * gr.cA;
            b = a;
        }
        else
        {
            a = readI16(F, 2, 0, gr.idx, gr.frac);
            b = readI16(F, 2, 1, gr.idx, gr.frac);
            if (bands)
            {
                a = a * gr.cF + readI16(Lo, 2, 0, gr.idx, gr.frac) * gr.cL + readI16(Ai, 2, 0, gr.idx, gr.frac) * gr.cA;
                b = b * gr.cF + readI16(Lo, 2, 1, gr.idx, gr.frac) * gr.cL + readI16(Ai, 2, 1, gr.idx, gr.frac) * gr.cA;
            }
        }
        L[k] += e * gr.gl * a;
        R[k] += e * gr.gr * b;
        gr.ph += gr.phInc;
        if (gr.ph >= 1.0f) { gr.on = false; return; }
        advance(gr);
    }
}

// Effect: render one grain from a float ring (mask = size - 1). Placement keeps it clear of the write head.
inline void renderRingGrain(Grain& gr, const Window& w, const float* rl, const float* rr, uint32_t mask, float* L, float* R, int n)
{
    int k = 0;
    if (gr.delay > 0)
    {
        if (gr.delay >= n) { gr.delay -= n; return; }
        k = gr.delay; gr.delay = 0;
    }
    for (; k < n; ++k)
    {
        const float e = w.at(gr.ph);
        const uint32_t i0 = (uint32_t)gr.idx & mask;
        float a, b;
        if (kHQ)
        {
            const uint32_t im = (i0 - 1u) & mask, i1 = (i0 + 1u) & mask, i2 = (i0 + 2u) & mask;
            a = hermite(rl[im], rl[i0], rl[i1], rl[i2], gr.frac);
            b = hermite(rr[im], rr[i0], rr[i1], rr[i2], gr.frac);
        }
        else
        {
            const uint32_t i1 = (i0 + 1u) & mask;
            a = rl[i0] + (rl[i1] - rl[i0]) * gr.frac;
            b = rr[i0] + (rr[i1] - rr[i0]) * gr.frac;
        }
        L[k] += e * gr.gl * a;
        R[k] += e * gr.gr * b;
        gr.ph += gr.phInc;
        if (gr.ph >= 1.0f) { gr.on = false; return; }
        advance(gr);
    }
}

// ---------------------------------------------------------------------------------------------------------------
// What a cloud asks for when it makes a grain (after modulation)
// ---------------------------------------------------------------------------------------------------------------
struct CloudParams
{
    float pos = 0.25f;          // 0..1 where in the source / how far back in the history
    float sizeSec = 0.12f;
    float density = 20.0f;      // grains per second
    float spray = 0.1f;         // 0..1
    float jitter = 0.3f;        // 0..1
    float pitch = 0.0f;         // semitones (incl. key, bend, mods)
    float pitchSpray = 0.0f;    // semitones
    int scale = 0;
    float reverse = 0.0f;       // probability 0..1
    float pan = 0.0f;           // -1..1 centre of the cloud
    float panSpray = 0.4f;      // 0..1
    float gainSpray = 0.0f;     // 0..1
    float gain = 1.0f;
};

// mean interval to the next grain, with Time Jitter (0 = metronomic, 1 = anywhere from 0 to twice the mean)
inline float nextInterval(const CloudParams& cp, Rng& rng, float sr)
{
    const float mean = sr / clampv(cp.density, 0.05f, 2000.0f);
    const float j = clampv(cp.jitter, 0.0f, 1.0f);
    return std::fmax(1.0f, mean * (1.0f - j + 2.0f * j * rng.uni()));
}

// level correction for overlapping grains: steady loudness whatever Size and Density are
inline float overlapNorm(const CloudParams& cp, const Window& w)
{
    const float ov = cp.density * cp.sizeSec * w.meanSq;
    return ov > 1.0f ? 1.0f / std::sqrt(ov) : 1.0f;
}

// per-grain pitch offset (semitones) from Pitch Spray and its scale
inline float sprayPitch(const CloudParams& cp, Rng& rng)
{
    if (cp.pitchSpray <= 0.001f) return 0.0f;
    const float x = cp.pitchSpray * rng.bi();
    return quantizeToScale(x, cp.scale);
}

inline void panGains(float pan, float& gl, float& gr)
{
    const float a = (clampv(pan, -1.0f, 1.0f) + 1.0f) * (kPi * 0.25f);
    gl = std::cos(a) * 1.41421356f;   // equal power, unity on both sides in the centre
    gr = std::sin(a) * 1.41421356f;
}

} // namespace mm

#endif
