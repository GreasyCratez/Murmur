// touch.h - the touch surface of Murmur and Murmur FX: what the pad, the ribbon and a moving finger do to the cloud.
//
// SPDX-License-Identifier: MIT
//
// The MPC host draws the surface and turns touches into parameter values (the plugin never sees a finger):
//   strip   the touch strip (0.3.0, where the waveform pad was): "Strip" (0..1, rest 0.5) goes to "Strip To". With
//           Strip To = Position the skin binds the strip to the Position parameter itself (absolute: the knob
//           follows the finger, as the old pad's X did) and the plugin ignores "Strip";
//   ribbon  the thin strip under it: X is "Ribbon" (0..1, rest 0.5), it goes to "Ribbon To";
//   cloud   an XY pad over the orb: X is Spray, Y is Density (plain parameters, nothing to do here).
// The strip and the ribbon each go to one destination (TouchDst) by an amount (+ or -). Their rest value 0.5 means
// "no change", so a Spring (the skin's ResetOnGestureEnd) brings the sound back to the knobs when the finger lifts.
//
// Flock Lag glides the cloud to a new Position (the flock follows the finger). Bow measures how fast Position moves
// and opens the sound only while it moves, like a bow on a string or a hand on a tape reel.
// All of it runs on the audio thread at control rate (once per 32-frame chunk): no allocation, no locks.
#pragma once

#include "common.h"

#include <cmath>
#include <cstdio>

namespace mm {

// Order is permanent (saved projects store the index): append only. Position was appended in 0.3.0.
enum TouchDst { kTdOff = 0, kTdPitch, kTdSpeed, kTdCloud2, kTdSize, kTdDensity, kTdSpray, kTdPitchSpray, kTdCutoff,
                kTdBlend, kTdReverse, kTdTone, kTdLevel, kTdPosition, kNumTouchDst };

// fx: Murmur FX has one source, so its "Blend" slot is the effect's Mix
inline const char* const* touchDstNames(bool fx)
{
    static const char* const inst[kNumTouchDst] = { "Off", "Pitch", "Speed", "Cloud 2", "Size", "Density", "Spray",
                                                    "Pitch Spray", "Cutoff", "Blend", "Reverse", "Tone", "Level",
                                                    "Position" };
    static const char* const eff[kNumTouchDst] = { "Off", "Pitch", "Speed", "Cloud 2", "Size", "Density", "Spray",
                                                   "Pitch Spray", "Cutoff", "Mix", "Reverse", "Tone", "Level",
                                                   "Position" };
    return fx ? eff : inst;
}

enum TouchSnap { kSnapOff = 0, kSnapSemi, kSnapScale, kNumSnap };

// What the touches add to the cloud this chunk. Offsets use the same units as the mod matrix (-1..1 = full range of
// that destination) except pitch (semitones), scan (x speed) and the second cloud (absolute position, share).
struct TouchOut
{
    float pitch = 0.0f, scan = 0.0f, size = 0.0f, density = 0.0f, spray = 0.0f, pitchSpray = 0.0f, cutoff = 0.0f,
          blend = 0.0f, reverse = 0.0f, tone = 0.0f, level = 0.0f;
    float pos = 0.0f;       // Position offset (-1..1 of the source / history)
    bool cloud2 = false;
    float pos2 = 0.5f;      // where the second cloud reads (0..1)
    float share2 = 0.0f;    // the share of grains it takes (0..1)
};

// u: the touch value 0..1 (0.5 = rest); depth: -1..1
inline void applyTouch(TouchOut& o, int dst, float u, float depth, int snap, int scale)
{
    const float b = clampv(2.0f * u - 1.0f, -1.0f, 1.0f);
    const float a = b * depth;
    switch (dst)
    {
        case kTdPitch:
        {
            float st = a * 24.0f;
            if (snap == kSnapSemi) st = std::round(st);
            else if (snap == kSnapScale) st = quantizeToScale(st, scale <= kScaleFree ? kScaleChrom : scale);
            o.pitch += st;
            break;
        }
        case kTdSpeed: o.scan += a * 4.0f; break;
        case kTdCloud2: o.cloud2 = true; o.pos2 = clampv(u, 0.0f, 1.0f); o.share2 = clampv(std::fabs(depth), 0.0f, 1.0f); break;
        case kTdSize: o.size += a; break;
        case kTdDensity: o.density += a; break;
        case kTdSpray: o.spray += a; break;
        case kTdPitchSpray: o.pitchSpray += a; break;
        case kTdCutoff: o.cutoff += a; break;
        case kTdBlend: o.blend += a; break;
        case kTdReverse: o.reverse += a; break;
        case kTdTone: o.tone += a; break;
        case kTdLevel: o.level += a; break;
        case kTdPosition: o.pos += a; break;
        default: break;
    }
}

// text for the touch values: what the destination does at u (shown under the pad and the ribbon)
inline void touchText(char* b, size_t n, int dst, float u, float depth, int snap, int scale, bool fx)
{
    const float a = clampv(2.0f * u - 1.0f, -1.0f, 1.0f) * depth;
    const char* nm = touchDstNames(fx)[clampv(dst, 0, kNumTouchDst - 1)];
    switch (dst)
    {
        case kTdOff: std::snprintf(b, n, "Off"); return;
        case kTdPitch:
        {
            TouchOut o;
            applyTouch(o, dst, u, depth, snap, scale);
            if (snap == kSnapOff) std::snprintf(b, n, "Pitch %+.1f st", (double)o.pitch);
            else std::snprintf(b, n, "Pitch %+d st", (int)std::lround(o.pitch));
            return;
        }
        case kTdSpeed: std::snprintf(b, n, "Speed %+.2fx", (double)(a * 4.0f)); return;
        case kTdCloud2: std::snprintf(b, n, "Cloud 2 at %.0f%%", (double)(clampv(u, 0.0f, 1.0f) * 100.0f)); return;
        case kTdPosition:
            if (fx) std::snprintf(b, n, "Back %+.2f s", (double)(a * 10.0f));      // the effect's 10 s history
            else std::snprintf(b, n, "Position %+.0f%%", (double)(a * 100.0f));
            return;
        case kTdSize: case kTdDensity:
            std::snprintf(b, n, "%s x%.2f", nm, (double)std::exp2(a * (dst == kTdSize ? 3.0f : 4.0f))); return;
        default: std::snprintf(b, n, "%s %+.0f%%", nm, (double)(a * 100.0f)); return;
    }
}

// Flock Lag and Bow, per instance
struct TouchMotion
{
    float pos = -1.0f;        // the cloud's Position after Flock Lag (-1: not started)
    float pos2 = -1.0f;       // the second cloud's
    float lastRaw = -1.0f;    // Position as the host last set it
    float speed = 0.0f;       // leaky sum of |movement| (fraction of the source)
    float bow = 0.0f;         // 0..1 the bow's opening

    void reset() { pos = pos2 = lastRaw = -1.0f; speed = 0.0f; bow = 0.0f; }

    // raw: Position from the host (0..1); lagSec: Flock Lag; dt: seconds in this chunk
    float follow(float raw, float lagSec, float dt)
    {
        if (pos < 0.0f || lagSec < 0.002f) pos = raw;
        else pos += (raw - pos) * (1.0f - std::exp(-dt / lagSec));
        return pos;
    }

    float follow2(float raw, float lagSec, float dt)
    {
        if (pos2 < 0.0f || lagSec < 0.002f) pos2 = raw;
        else pos2 += (raw - pos2) * (1.0f - std::exp(-dt / lagSec));
        return pos2;
    }

    // Bow: how open the sound is (0..1). Movement is measured on the host's Position, which arrives in steps
    // (one per screen update), so it is summed in a leaky bucket (60 ms) and read as a speed.
    float bowStep(float raw, float releaseSec, float dt)
    {
        const float d = lastRaw < 0.0f ? 0.0f : std::fabs(raw - lastRaw);
        lastRaw = raw;
        constexpr float tau = 0.06f;
        speed = speed * std::exp(-dt / tau) + d;
        const float v = speed / tau;                         // source fraction per second
        const float target = clampv(v / 0.35f, 0.0f, 1.0f);  // a third of the sample per second opens it fully
        const float t = target > bow ? 0.008f : std::max(0.01f, releaseSec);
        bow += (target - bow) * (1.0f - std::exp(-dt / t));
        return bow;
    }
};

} // namespace mm
