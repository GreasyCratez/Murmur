// mm/mod.h - Murmur's modulation: two LFOs and the 6-slot matrix tables.
//
// SPDX-License-Identifier: MIT
//
// Everything here runs at control rate (once per 32-sample chunk), so a sine per chunk is fine.
#ifndef MM_MOD_H
#define MM_MOD_H

#include "common.h"

#include <cmath>

namespace mm {

enum LfoShape { kLfoSine = 0, kLfoTri, kLfoSawUp, kLfoSawDown, kLfoSquare, kLfoSH, kLfoSmooth, kNumLfoShapes };

inline const char* const* lfoShapeNames()
{
    static const char* const n[kNumLfoShapes] = { "Sine", "Triangle", "Saw Up", "Saw Down", "Square", "Sample+Hold", "Drift" };
    return n;
}

struct Lfo
{
    float phase = 0.0f;       // 0..1
    float held = 0.0f, from = 0.0f, to = 0.0f;
    float fadePos = 1.0f;     // 0..1 fade-in progress
    bool started = false;
    Rng rng;

    void retrigger(float phase01)
    {
        phase = phase01 - std::floor(phase01);
        fadePos = 0.0f;
    }
    // advance by dt seconds at hz; returns -1..1
    float step(float hz, int shape, float dt, float fadeSec)
    {
        float ph = phase + hz * dt;
        const bool wrapped = ph >= 1.0f;
        ph -= std::floor(ph);
        if (wrapped || !started) { from = started ? to : 0.0f; to = rng.bi(); held = rng.bi(); started = true; }
        phase = ph;
        float v = 0.0f;
        switch (shape)
        {
            case kLfoSine: v = std::sin(kTwoPi * ph); break;
            case kLfoTri: v = ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph; break;
            case kLfoSawUp: v = 2.0f * ph - 1.0f; break;
            case kLfoSawDown: v = 1.0f - 2.0f * ph; break;
            case kLfoSquare: v = ph < 0.5f ? 1.0f : -1.0f; break;
            case kLfoSH: v = held; break;
            case kLfoSmooth: { const float t = 0.5f - 0.5f * std::cos(kPi * ph); v = from + (to - from) * t; } break;
            default: break;
        }
        if (fadeSec > 0.001f && fadePos < 1.0f)
        {
            fadePos = std::fmin(1.0f, fadePos + dt / fadeSec);
            v *= fadePos;
        }
        else fadePos = 1.0f;
        return v;
    }
};

// ----- matrix -----------------------------------------------------------------------------------------------
enum ModSrc { kSrcNone = 0, kSrcLfo1, kSrcLfo2, kSrcEnv, kSrcVel, kSrcWheel, kSrcAT, kSrcKey, kSrcRandom, kNumSrc };
enum ModDst { kDstNone = 0, kDstPos, kDstScan, kDstSize, kDstDensity, kDstSpray, kDstPitch, kDstPitchSpray, kDstBlend,
              kDstLow, kDstBody, kDstAir, kDstPanSpray, kDstReverse, kDstCutoff, kDstLevel, kDstDrift, kNumDst };

inline const char* const* modSrcNames()
{
    static const char* const n[kNumSrc] = { "None", "LFO 1", "LFO 2", "Mod Env", "Velocity", "Mod Wheel", "Aftertouch", "Key", "Random" };
    return n;
}
inline const char* const* modDstNames()
{
    static const char* const n[kNumDst] = { "None", "Position", "Scan", "Size", "Density", "Spray", "Pitch", "Pitch Spray", "Blend",
                                            "Low", "Body", "Air", "Pan Spray", "Reverse", "Cutoff", "Level", "Drift" };
    return n;
}

} // namespace mm

#endif
