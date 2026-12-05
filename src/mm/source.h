// mm/source.h - a sample as Murmur holds it, and the Layers split (Low / Body / Air).
//
// SPDX-License-Identifier: MIT
//
// A WAV file is read on the worker thread (never in process()), normalised to -1 dBFS, cut to kMaxSeconds and kept
// as 16-bit, mono or stereo, at its own sample rate (grains read it at rate / host rate).
//
// Layers: the sample is split once, on the worker, into three spectral bands with zero-phase filters
// (forward-backward 2nd-order Butterworth): Low below Split Lo, Air above Split Hi, and Body = what is left.
// Only Full, Low and Air are stored; a grain that wants band gains gL, gB, gA reads
//     Full * gB + Low * (gL - gB) + Air * (gA - gB)
// so the three bands always sum back to the sample exactly, and a grain with equal gains reads Full only.
#ifndef MM_SOURCE_H
#define MM_SOURCE_H

#include "common.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace mm {

constexpr int kPad = 4;                  // silent frames before and after the data (interpolation reads past ends)
constexpr float kMaxSeconds = 20.0f;     // longest source kept

struct SourceData
{
    int frames = 0;
    int ch = 1;
    float rate = 48000.0f;
    float splitLo = 250.0f, splitHi = 3500.0f;
    float autoGain = 1.0f;                 // makes sparse sources (drips, bells, plucks) as loud in the cloud as dense pads
    std::vector<int16_t> full, low, air;   // interleaved, (kPad + frames + kPad) * ch
    std::string name, path;
    bool factory = false;
    float seconds() const { return rate > 0.0f ? (float)frames / rate : 0.0f; }
};

inline int16_t toI16(float x)
{
    const float v = clampv(x, -1.0f, 1.0f) * 32767.0f;
    return (int16_t)std::lround(v);
}

// zero-phase 2nd-order Butterworth (biquad run forward, then backward), in place, one channel
inline void filtfilt(std::vector<float>& x, float fc, float sr, bool highpass)
{
    const double w = std::tan(3.14159265358979 * clampv((double)fc, 10.0, 0.45 * sr) / sr);
    const double k = 1.41421356237;   // 1/Q
    const double n = 1.0 / (1.0 + k * w + w * w);
    double b0, b1, b2;
    if (highpass) { b0 = n; b1 = -2.0 * n; b2 = n; }
    else { b0 = w * w * n; b1 = 2.0 * b0; b2 = b0; }
    const double a1 = 2.0 * (w * w - 1.0) * n, a2 = (1.0 - k * w + w * w) * n;
    auto run = [&](bool backward) {
        double z1 = 0.0, z2 = 0.0;
        const long sz = (long)x.size();
        for (long j = 0; j < sz; ++j)
        {
            const long i = backward ? sz - 1 - j : j;
            const double in = x[(size_t)i];
            const double out = b0 * in + z1;
            z1 = b1 * in - a1 * out + z2;
            z2 = b2 * in - a2 * out;
            x[(size_t)i] = (float)out;
        }
    };
    run(false);
    run(true);
}

// Build a SourceData from float channels (1 or 2 used). Normalises, cuts, splits. Worker thread only.
inline std::unique_ptr<SourceData> makeSource(const std::vector<std::vector<float>>& chans, float rate, float splitLo,
                                              float splitHi, const std::string& name, const std::string& path)
{
    std::unique_ptr<SourceData> s(new SourceData());
    if (chans.empty() || chans[0].empty() || rate < 1000.0f) return s;
    const int ch = chans.size() >= 2 ? 2 : 1;
    int frames = (int)chans[0].size();
    const int maxFrames = (int)(kMaxSeconds * rate);
    if (frames > maxFrames) frames = maxFrames;
    s->frames = frames; s->ch = ch; s->rate = rate; s->name = name; s->path = path;
    s->splitLo = splitLo; s->splitHi = splitHi;
    float peak = 0.0f;
    for (int c = 0; c < ch; ++c)
        for (int i = 0; i < frames; ++i) peak = std::fmax(peak, std::fabs(chans[(size_t)c][(size_t)i]));
    const float g = peak > 1e-6f ? 0.89f / peak : 1.0f;
    const size_t total = (size_t)(frames + 2 * kPad) * ch;
    s->full.assign(total, 0); s->low.assign(total, 0); s->air.assign(total, 0);
    std::vector<float> x((size_t)frames), lo, hi;
    for (int c = 0; c < ch; ++c)
    {
        for (int i = 0; i < frames; ++i) x[(size_t)i] = chans[(size_t)c][(size_t)i] * g;
        // short fades at the very ends, so a grain that reaches the edge stays smooth
        const int f = std::min(frames / 4, (int)(0.002f * rate));
        for (int i = 0; i < f; ++i) { const float t = (float)i / (float)f; x[(size_t)i] *= t; x[(size_t)(frames - 1 - i)] *= t; }
        lo = x; hi = x;
        filtfilt(lo, splitLo, rate, false);
        filtfilt(hi, splitHi, rate, true);
        for (int i = 0; i < frames; ++i)
        {
            const size_t o = (size_t)(i + kPad) * ch + c;
            s->full[o] = toI16(x[(size_t)i]);
            s->low[o] = toI16(lo[(size_t)i]);
            s->air[o] = toI16(hi[(size_t)i]);
        }
    }
    // loudness of the busy parts: the 80th percentile of 50 ms window levels (silent gaps do not count against it)
    const int win = std::max(64, (int)(0.05f * rate));
    std::vector<float> lv;
    for (int a = 0; a + win <= frames; a += win)
    {
        double e = 0.0;
        for (int i = a; i < a + win; ++i)
            for (int c = 0; c < ch; ++c) { const double v = s->full[(size_t)(i + kPad) * ch + c] * (1.0 / 32768.0); e += v * v; }
        lv.push_back((float)std::sqrt(e / (double)(win * ch)));
    }
    if (!lv.empty())
    {
        std::sort(lv.begin(), lv.end());
        const float loud = lv[(size_t)((lv.size() - 1) * 8 / 10)];
        s->autoGain = loud > 1e-4f ? clampv(0.16f / loud, 1.0f, 4.0f) : 1.0f;
    }
    return s;
}

// Peak per column for the waveform display: values 0..levels-1 (square-root scaled so quiet parts still show).
inline void overview(const SourceData* s, int cols, int levels, int* out)
{
    for (int c = 0; c < cols; ++c) out[c] = 0;
    if (s == nullptr || s->frames <= 0) return;
    for (int c = 0; c < cols; ++c)
    {
        const int a = (int)((int64_t)s->frames * c / cols), b = std::max(a + 1, (int)((int64_t)s->frames * (c + 1) / cols));
        int pk = 0;
        const int step = std::max(1, (b - a) / 256);
        for (int i = a; i < b; i += step)
            for (int k = 0; k < s->ch; ++k) pk = std::max(pk, std::abs((int)s->full[(size_t)(i + kPad) * s->ch + k]));
        const float v = std::sqrt((float)pk / 29163.0f);   // 0.89 full scale
        out[c] = clampv((int)std::lround(v * (float)(levels - 1)), 0, levels - 1);
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Handing a new source to the audio thread
// ---------------------------------------------------------------------------------------------------------------
// The worker publishes a new SourceData; the audio thread picks it up at the start of a block and keeps playing the
// grains it already started from the old one. Once none of them is left it acknowledges, and only then the worker
// frees the old data. One slot per source (A, B).
struct SourceSlot
{
    std::atomic<SourceData*> pub{nullptr};    // newest (worker writes)
    std::atomic<SourceData*> ack{nullptr};    // what the audio thread has fully moved to (audio writes)
    SourceData* cur = nullptr;                // audio thread: grains start from this
    SourceData* prev = nullptr;               // audio thread: older data still read by running grains
    std::unique_ptr<SourceData> live;                  // worker: the published data
    std::vector<std::unique_ptr<SourceData>> retired;  // worker: older data, freed once the audio thread let go

    // audio thread, start of a block. `inUse(p)` tells whether a running grain still reads p.
    // A newer source is taken only when no grain reads the one before the current one, so at most two are in play.
    template <typename InUse> void take(InUse inUse)
    {
        if (prev != nullptr && !inUse(prev)) prev = nullptr;
        SourceData* p = pub.load(std::memory_order_acquire);
        if (p != cur && prev == nullptr)
        {
            prev = cur;
            cur = p;
            if (prev != nullptr && !inUse(prev)) prev = nullptr;
        }
        if (prev == nullptr) ack.store(cur, std::memory_order_release);
    }
    // worker: hand over a new source
    void publish(std::unique_ptr<SourceData> d)
    {
        if (live) retired.push_back(std::move(live));
        live = std::move(d);
        pub.store(live.get(), std::memory_order_release);
    }
    // worker: free what the audio thread can no longer be reading
    void collect()
    {
        if (!retired.empty() && ack.load(std::memory_order_acquire) == pub.load(std::memory_order_acquire)) retired.clear();
    }
    const SourceData* published() const { return live.get(); }
};

} // namespace mm

#endif
