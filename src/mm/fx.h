// mm/fx.h - what happens after the grain cloud: filter, drift, delay, reverb, output stage.
//
// SPDX-License-Identifier: MIT
//
//   Filter   state-variable (TPT), Low Pass / Band Pass / High Pass, coefficients per 32-sample chunk
//   Drift    a slow, wide double chorus: two delay taps wandering on unrelated slow sines
//   Delay    stereo or ping-pong, up to 2.5 s, glides when the time moves, Tone (high cut) in the loop
//   Reverb   8-line feedback delay network (Householder mixing, per-line damping, two lines gently modulated),
//            four input all-passes for diffusion, pre-delay up to 250 ms
//   Output   DC blocker and a soft clipper
//
// Buffers are allocated in prepare() (sized for the sample rate), never while audio runs.
#ifndef MM_FX_H
#define MM_FX_H

#include "common.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace mm {

// ---------------------------------------------------------------------------------------------------------------
struct StereoSVF
{
    float g = 0.5f, k = 1.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
    float s1[2] = {0, 0}, s2[2] = {0, 0};
    int type = 1;   // 0 off, 1 LP, 2 BP, 3 HP
    float sr = 48000.0f;
    float curHz = 20000.0f;

    void prepare(float sampleRate) { sr = sampleRate; reset(); }
    void reset() { s1[0] = s1[1] = s2[0] = s2[1] = 0.0f; }
    // cutoff in Hz, resonance 0..1
    void set(int t, float hz, float reso)
    {
        type = t;
        curHz = clampv(hz, 16.0f, 0.45f * sr);
        g = std::tan(kPi * curHz / sr);
        k = 2.0f - 1.9f * clampv(reso, 0.0f, 1.0f);   // Q 0.5 .. 20
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    inline float tick(int c, float x)
    {
        const float v3 = x - s2[c];
        const float v1 = a1 * s1[c] + a2 * v3;
        const float v2 = s2[c] + a2 * s1[c] + a3 * v3;
        s1[c] = 2.0f * v1 - s1[c];
        s2[c] = 2.0f * v2 - s2[c];
        switch (type)
        {
            case 1: return v2;
            case 2: return v1 * k;               // unity gain at the centre
            case 3: return x - k * v1 - v2;
            default: return x;
        }
    }
    void process(float* L, float* R, int n)
    {
        if (type == 0) return;
        for (int i = 0; i < n; ++i) { L[i] = tick(0, L[i]); R[i] = tick(1, R[i]); }
    }
};

// ---------------------------------------------------------------------------------------------------------------
struct FracDelay
{
    std::vector<float> buf;
    uint32_t mask = 0, w = 0;
    void alloc(int minSize)
    {
        uint32_t n = 1;
        while ((int)n < minSize) n <<= 1;
        buf.assign(n, 0.0f);
        mask = n - 1; w = 0;
    }
    void clear() { std::fill(buf.begin(), buf.end(), 0.0f); w = 0; }
    inline void push(float x) { buf[w] = x; w = (w + 1) & mask; }
    // d samples ago (d >= 1)
    inline float read(float d) const
    {
        const float pos = (float)w - d;
        const float fl = std::floor(pos);
        const float t = pos - fl;
        const uint32_t i0 = (uint32_t)(int32_t)fl & mask;
        const uint32_t i1 = (i0 + 1u) & mask;
        return buf[i0] + (buf[i1] - buf[i0]) * t;
    }
    inline float readInt(uint32_t d) const { return buf[(w - d) & mask]; }
};

// ---------------------------------------------------------------------------------------------------------------
struct Drift
{
    FracDelay dl, dr;
    Phasor p1, p2, p3;
    float sr = 48000.0f;
    void prepare(float sampleRate)
    {
        sr = sampleRate;
        dl.alloc((int)(0.05f * sr) + 8); dr.alloc((int)(0.05f * sr) + 8);
        p1.setFreq(0.13f, sr); p2.setFreq(0.21f, sr); p3.setFreq(0.071f, sr);
        p1.c = 1.0f; p1.s = 0.0f; p2.c = 0.0f; p2.s = 1.0f; p3.c = 0.6f; p3.s = 0.8f;
    }
    void reset() { dl.clear(); dr.clear(); }
    void process(float* L, float* R, int n, float amount)
    {
        if (amount <= 0.001f) { for (int i = 0; i < n; ++i) { dl.push(L[i]); dr.push(R[i]); } return; }
        const float base = 0.011f * sr, depth = 0.0045f * sr * amount;
        const float wet = 0.5f * amount;
        for (int i = 0; i < n; ++i)
        {
            const float m1 = p1.step(), m2 = p2.step(), m3 = p3.step();
            dl.push(L[i]); dr.push(R[i]);
            const float a = dl.read(base + depth * (0.6f * m1 + 0.4f * m3));
            const float b = dr.read(base + depth * (0.6f * m2 - 0.4f * m3));
            L[i] = L[i] * (1.0f - 0.35f * amount) + wet * b;   // crossed: the drift widens as well
            R[i] = R[i] * (1.0f - 0.35f * amount) + wet * a;
        }
    }
};

// ---------------------------------------------------------------------------------------------------------------
struct StereoDelay
{
    FracDelay dl, dr;
    float sr = 48000.0f;
    float curSamples = 0.0f;
    float lpL = 0.0f, lpR = 0.0f, hpL = 0.0f, hpR = 0.0f;
    void prepare(float sampleRate)
    {
        sr = sampleRate;
        dl.alloc((int)(2.6f * sr) + 8); dr.alloc((int)(2.6f * sr) + 8);
        curSamples = 0.3f * sr;
    }
    void reset() { dl.clear(); dr.clear(); lpL = lpR = hpL = hpR = 0.0f; }
    // seconds, feedback 0..0.95, tone 0..1 (dark .. bright), mix 0..1
    void process(float* L, float* R, int n, float seconds, float fb, float tone, float mix, bool ping)
    {
        const float target = clampv(seconds, 0.001f, 2.5f) * sr;
        if (mix <= 0.0005f)
        {
            for (int i = 0; i < n; ++i) { dl.push(0.0f); dr.push(0.0f); }
            curSamples = target;
            lpL = lpR = 0.0f;
            return;
        }
        const float glide = 1.0f - std::exp(-1.0f / (0.08f * sr));   // about 80 ms to a new time
        const float fc = 900.0f * std::pow(20.0f, clampv(tone, 0.0f, 1.0f));   // 900 Hz .. 18 kHz
        const float lpc = 1.0f - std::exp(-kTwoPi * fc / sr);
        const float hpc = 1.0f - std::exp(-kTwoPi * 50.0f / sr);
        fb = clampv(fb, 0.0f, 0.95f);
        for (int i = 0; i < n; ++i)
        {
            curSamples += (target - curSamples) * glide;
            const float d = clampv(curSamples, 1.0f, (float)dl.mask - 2.0f);
            float a = dl.read(d), b = dr.read(d);
            lpL += (a - lpL) * lpc; lpR += (b - lpR) * lpc;
            hpL += (lpL - hpL) * hpc; hpR += (lpR - hpR) * hpc;
            const float ya = lpL - hpL, yb = lpR - hpR;
            if (ping)
            {
                dl.push(softClip(0.5f * (L[i] + R[i]) + fb * yb));
                dr.push(softClip(fb * ya));
            }
            else
            {
                dl.push(softClip(L[i] + fb * ya));
                dr.push(softClip(R[i] + fb * yb));
            }
            L[i] += mix * a;
            R[i] += mix * b;
        }
    }
};

// ---------------------------------------------------------------------------------------------------------------
struct Reverb
{
    static constexpr int N = 8;
    FracDelay line[N];
    FracDelay pre;
    FracDelay ap[4];
    float apLen[4] = {0, 0, 0, 0};
    float len[N] = {0};
    float gain[N] = {0};
    float damp[N] = {0};
    float dampC = 0.3f;
    Phasor mod;
    float sr = 48000.0f;
    float sizeCur = -1.0f, decayCur = -1.0f, dampCur = -1.0f;

    void prepare(float sampleRate)
    {
        sr = sampleRate;
        const int maxLen = (int)(0.075f * 1.7f * sr) + 64;
        for (int i = 0; i < N; ++i) line[i].alloc(maxLen);
        pre.alloc((int)(0.26f * sr) + 8);
        static const float apMs[4] = { 4.77f, 3.59f, 12.73f, 9.31f };
        for (int i = 0; i < 4; ++i) { apLen[i] = apMs[i] * 0.001f * sr; ap[i].alloc((int)apLen[i] + 8); }
        mod.setFreq(0.37f, sr);
        sizeCur = decayCur = dampCur = -1.0f;
    }
    void reset()
    {
        for (int i = 0; i < N; ++i) { line[i].clear(); damp[i] = 0.0f; }
        pre.clear();
        for (int i = 0; i < 4; ++i) ap[i].clear();
    }
    // size 0..1, decay seconds, damping 0..1
    void setParams(float size, float decaySec, float damping)
    {
        if (std::fabs(size - sizeCur) < 1e-4f && std::fabs(decaySec - decayCur) < 1e-4f && std::fabs(damping - dampCur) < 1e-4f) return;
        sizeCur = size; decayCur = decaySec; dampCur = damping;
        static const float baseMs[N] = { 29.7f, 37.1f, 41.1f, 43.7f, 53.9f, 59.9f, 67.1f, 73.3f };
        const float scale = 0.35f + 1.3f * clampv(size, 0.0f, 1.0f);
        const float t60 = clampv(decaySec, 0.1f, 60.0f);
        for (int i = 0; i < N; ++i)
        {
            len[i] = clampv(baseMs[i] * 0.001f * scale * sr, 8.0f, (float)line[i].mask - 16.0f);
            gain[i] = std::pow(10.0f, -3.0f * len[i] / (t60 * sr));
        }
        const float fc = 16000.0f * std::pow(0.04f, clampv(damping, 0.0f, 1.0f));   // 16 kHz .. 640 Hz
        dampC = 1.0f - std::exp(-kTwoPi * fc / sr);
    }
    void process(const float* inL, const float* inR, float* outL, float* outR, int n, float preSec)
    {
        const float pd = clampv(preSec * sr, 1.0f, (float)pre.mask - 2.0f);
        float x[N];
        for (int i = 0; i < n; ++i)
        {
            pre.push(0.5f * (inL[i] + inR[i]));
            float in = pre.read(pd);
            // diffusion
            for (int a = 0; a < 4; ++a)
            {
                const float d = ap[a].read(apLen[a]);
                const float v = in + 0.6f * d;
                ap[a].push(v);
                in = d - 0.6f * v;
            }
            const float m = mod.step();
            float sum = 0.0f;
            for (int k = 0; k < N; ++k)
            {
                float d = len[k];
                if (k == 2) d += 6.0f * m; else if (k == 5) d -= 6.0f * m;
                float v = line[k].read(d) * gain[k];
                damp[k] += (v - damp[k]) * dampC;
                x[k] = damp[k];
                sum += x[k];
            }
            const float h = sum * (2.0f / N);
            float l = 0.0f, r = 0.0f;
            for (int k = 0; k < N; ++k)
            {
                const float y = x[k] - h;
                line[k].push(y + ((k & 1) ? -in : in) * 0.35f);
                if (k & 1) r += (k & 2) ? -x[k] : x[k];
                else l += (k & 2) ? -x[k] : x[k];
            }
            outL[i] = l * 0.5f;
            outR[i] = r * 0.5f;
        }
    }
};

// ---------------------------------------------------------------------------------------------------------------
struct DCBlock
{
    float x1[2] = {0, 0}, y1[2] = {0, 0};
    float R = 0.995f;
    void prepare(float sr) { R = 1.0f - kTwoPi * 12.0f / sr; reset(); }
    void reset() { x1[0] = x1[1] = y1[0] = y1[1] = 0.0f; }
    inline float tick(int c, float x) { const float y = x - x1[c] + R * y1[c]; x1[c] = x; y1[c] = y; return y; }
};

// Mid/side width: 0 = mono, 1 = as is, 2 = twice as wide
inline void applyWidth(float* L, float* R, int n, float width)
{
    if (std::fabs(width - 1.0f) < 0.005f) return;
    for (int i = 0; i < n; ++i)
    {
        const float m = 0.5f * (L[i] + R[i]), s = 0.5f * (L[i] - R[i]) * width;
        L[i] = m + s; R[i] = m - s;
    }
}

// The whole post-cloud chain, shared by both plugins.
struct PostFX
{
    StereoSVF filter;
    Drift drift;
    StereoDelay delay;
    Reverb reverb;
    DCBlock dc;
    std::vector<float> wl, wr;
    float sr = 48000.0f;
    bool reverbQuiet = false;

    void prepare(float sampleRate, int maxBlock)
    {
        sr = sampleRate;
        filter.prepare(sr); drift.prepare(sr); delay.prepare(sr); reverb.prepare(sr); dc.prepare(sr);
        wl.assign((size_t)std::max(maxBlock, 64), 0.0f); wr.assign((size_t)std::max(maxBlock, 64), 0.0f);
    }
    void reset() { filter.reset(); drift.reset(); delay.reset(); reverb.reset(); dc.reset(); }

    struct Settings
    {
        int ftype = 1; float cutoff = 18000.0f, reso = 0.1f;
        float drift = 0.0f, width = 1.0f;
        float dSec = 0.375f, dFb = 0.35f, dTone = 0.6f, dMix = 0.0f; bool ping = true;
        float rSize = 0.7f, rDecay = 4.0f, rDamp = 0.45f, rMix = 0.2f, rPre = 0.02f;
    };

    // L/R in place, n <= maxBlock. The filter is set by the caller per chunk (it may be modulated).
    void process(float* L, float* R, int n, const Settings& s)
    {
        filter.process(L, R, n);
        drift.process(L, R, n, s.drift);
        applyWidth(L, R, n, s.width);
        delay.process(L, R, n, s.dSec, s.dFb, s.dTone, s.dMix, s.ping);
        reverb.setParams(s.rSize, s.rDecay, s.rDamp);
        if (s.rMix > 0.0005f)
        {
            reverb.process(L, R, wl.data(), wr.data(), n, s.rPre);
            const float dry = 1.0f - 0.45f * s.rMix, wet = 0.9f * s.rMix;
            for (int i = 0; i < n; ++i) { L[i] = L[i] * dry + wl[(size_t)i] * wet; R[i] = R[i] * dry + wr[(size_t)i] * wet; }
        }
        else if (!reverbQuiet)
        {
            reverb.reset();   // off: no CPU spent, and it starts clean when the mix comes back up
        }
        reverbQuiet = s.rMix <= 0.0005f;
    }
};

} // namespace mm

#endif
