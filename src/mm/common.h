// mm/common.h - small shared pieces of the Murmur engine: random numbers, fast math, tempo divisions, pitch scales.
//
// SPDX-License-Identifier: MIT
//
// Shared by Murmur (instrument) and Murmur FX (effect). Nothing here allocates; everything is realtime safe.
#ifndef MM_COMMON_H
#define MM_COMMON_H

#include <cmath>
#include <cstdint>
#include <cstring>

namespace mm {

constexpr float kPi = 3.14159265358979f;
constexpr float kTwoPi = 6.28318530717959f;

template <typename T> inline T clampv(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }

// xorshift32: one per cloud / voice, so every voice has its own scatter and nothing is shared between threads.
struct Rng
{
    uint32_t s = 0x9E3779B9u;
    void seed(uint32_t v) { s = v ? v : 0x9E3779B9u; }
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float uni() { return (float)(next() >> 8) * (1.0f / 16777216.0f); }        // 0 .. 1
    float bi() { return uni() * 2.0f - 1.0f; }                                  // -1 .. 1
};

// 2^x for the start of a grain (not used per sample, but cheap anyway)
inline float exp2f_fast(float x) { return std::exp2(x); }
inline float semisToRatio(float st) { return std::exp2(st * (1.0f / 12.0f)); }

// tanh-like soft clipper (Pade), exact 0 at 0, slope 1, limits at +-1
inline float softClip(float x)
{
    x = clampv(x, -3.0f, 3.0f);
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

inline float dbToGain(float db) { return std::pow(10.0f, db * 0.05f); }

// Level parameters (0..100 %) as gain: a square law, 100 % = 0 dB, 0 % = silent.
inline float levelGain(float pct)
{
    const float x = clampv(pct, 0.0f, 100.0f) * 0.01f;
    return x * x;   // 75 % = -5 dB, 50 % = -12 dB
}

// ---------------------------------------------------------------------------------------------------------------
// Tempo divisions
// ---------------------------------------------------------------------------------------------------------------
// Density with Sync on: one grain every N beats (slow to fast as the knob turns up)
constexpr int kNumGrainDivs = 12;
inline const char* grainDivName(int i)
{
    static const char* const n[kNumGrainDivs] = { "1 Bar", "1/2", "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/32T",
                                                  "1/64", "1/64T", "1/128" };
    return n[clampv(i, 0, kNumGrainDivs - 1)];
}
inline double grainDivBeats(int i)
{
    static const double b[kNumGrainDivs] = { 4.0, 2.0, 1.0, 0.5, 1.0 / 3.0, 0.25, 1.0 / 6.0, 0.125, 1.0 / 12.0,
                                             0.0625, 1.0 / 24.0, 0.03125 };
    return b[clampv(i, 0, kNumGrainDivs - 1)];
}

// Delay time with Sync on
constexpr int kNumDelayDivs = 13;
inline const char* delayDivName(int i)
{
    static const char* const n[kNumDelayDivs] = { "1/32", "1/16T", "1/16", "1/8T", "1/16D", "1/8", "1/4T", "1/8D", "1/4",
                                                  "1/2T", "1/4D", "1/2", "1/1" };
    return n[clampv(i, 0, kNumDelayDivs - 1)];
}
inline double delayDivBeats(int i)
{
    static const double b[kNumDelayDivs] = { 0.125, 1.0 / 6.0, 0.25, 1.0 / 3.0, 0.375, 0.5, 2.0 / 3.0, 0.75, 1.0,
                                             4.0 / 3.0, 1.5, 2.0, 4.0 };
    return b[clampv(i, 0, kNumDelayDivs - 1)];
}

// LFO rate with Sync on: one cycle every N beats (slow to fast)
constexpr int kNumLfoDivs = 12;
inline const char* lfoDivName(int i)
{
    static const char* const n[kNumLfoDivs] = { "8 Bars", "4 Bars", "2 Bars", "1 Bar", "1/2", "1/4D", "1/4", "1/8D", "1/4T",
                                                "1/8", "1/8T", "1/16" };
    return n[clampv(i, 0, kNumLfoDivs - 1)];
}
inline double lfoDivBeats(int i)
{
    static const double b[kNumLfoDivs] = { 32.0, 16.0, 8.0, 4.0, 2.0, 1.5, 1.0, 0.75, 2.0 / 3.0, 0.5, 1.0 / 3.0, 0.25 };
    return b[clampv(i, 0, kNumLfoDivs - 1)];
}

// a knob's 0..1 travel to one of n steps
inline int stepOf(float norm, int n) { return clampv((int)std::lround(clampv(norm, 0.0f, 1.0f) * (float)(n - 1)), 0, n - 1); }

// ---------------------------------------------------------------------------------------------------------------
// Pitch Spray scales: a random offset is pulled onto the nearest note of the scale, so a wide spray stays musical.
// ---------------------------------------------------------------------------------------------------------------
enum Scale { kScaleFree = 0, kScaleOct, kScaleFifth, kScaleMajTriad, kScaleMinTriad, kScaleMajor, kScaleMinor,
             kScalePenta, kScaleChrom, kNumScales };

inline const char* const* scaleNames()
{
    static const char* const n[kNumScales] = { "Free", "Octaves", "Oct + 5th", "Major Chord", "Minor Chord", "Major",
                                               "Minor", "Pentatonic", "Chromatic" };
    return n;
}

// nearest note of the scale to x semitones (x may be negative)
inline float quantizeToScale(float x, int scale)
{
    if (scale <= kScaleFree || scale >= kNumScales) return x;
    static const uint16_t masks[kNumScales] = {
        0x0FFF,                                                     // free (unused)
        0x0001,                                                     // octaves: 0
        0x0081,                                                     // 0, 7
        0x0091,                                                     // 0, 4, 7
        0x0089,                                                     // 0, 3, 7
        0x0AB5,                                                     // 0 2 4 5 7 9 11
        0x05AD,                                                     // 0 2 3 5 7 8 10
        0x0295,                                                     // 0 2 4 7 9
        0x0FFF };                                                   // all
    const uint16_t m = masks[scale];
    const float r = std::round(x);
    // search outwards from the rounded value for the nearest allowed degree
    for (int d = 0; d <= 12; ++d)
    {
        const int cands[2] = { (int)r + d, (int)r - d };
        float best = 1e9f; int bestN = 0; bool found = false;
        for (int c : cands)
        {
            const int pc = ((c % 12) + 12) % 12;
            if (m & (1u << pc))
            {
                const float dist = std::fabs((float)c - x);
                if (dist < best) { best = dist; bestN = c; found = true; }
            }
        }
        if (found) return (float)bestN;
    }
    return r;
}

// A cheap sine oscillator for LFOs and chorus: rotating phasor, renormalised now and then.
struct Phasor
{
    float c = 1.0f, s = 0.0f, dc = 1.0f, ds = 0.0f;
    int n = 0;
    void setFreq(float hz, float sr)
    {
        const float w = kTwoPi * hz / sr;
        dc = std::cos(w); ds = std::sin(w);
    }
    float step()
    {
        const float nc = c * dc - s * ds;
        s = c * ds + s * dc;
        c = nc;
        if (++n >= 512) { n = 0; const float g = 1.0f / std::sqrt(c * c + s * s); c *= g; s *= g; }
        return s;
    }
};

} // namespace mm

#endif
