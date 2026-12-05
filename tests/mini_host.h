// mini_host.h - a tiny in-process VST2 host for offline renders of Murmur and Murmur FX (tests only).
//
// SPDX-License-Identifier: MIT
//
// Include the plugin's .cpp first, then this. It talks to the plugin through the same AEffect calls as the MPC
// (setProgram, setParameter, processEvents, processReplacing) and varies the block size between 32 and 512 frames
// like the MPC does, so the renders exercise the real code paths.
#pragma once

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace mh {

inline VstTimeInfo& timeInfo() { static VstTimeInfo ti; return ti; }

inline VstIntPtr hostCallback(AEffect*, VstInt32 op, VstInt32, VstIntPtr, void*, float)
{
    if (op == audioMasterVersion) return 2400;
    if (op == audioMasterGetTime) return (VstIntPtr)&timeInfo();
    return 0;
}

struct Note { double at; int note; int vel; double len; };

struct Host
{
    AEffect* e = nullptr;
    mpc::Plugin* p = nullptr;
    double sr = 44100.0;
    double bpm = 92.0;
    bool playing = true;
    uint32_t rng = 0x1234567u;
    double pos = 0.0;
    std::vector<float> outL, outR;
    std::function<void(int64_t)> before;   // called before every block with its first frame (simulated touches)

    explicit Host(mpc::Plugin* plugin, double sampleRate = 44100.0) : sr(sampleRate)
    {
        p = plugin;
        e = mpc::detail::createEffect(plugin, &hostCallback);
        e->dispatcher(e, effOpen, 0, 0, nullptr, 0.0f);
        e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, (float)sr);
        e->dispatcher(e, effSetBlockSize, 0, 512, nullptr, 0.0f);
        e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0.0f);
        e->dispatcher(e, effStartProcess, 0, 0, nullptr, 0.0f);
    }
    ~Host()
    {
        e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0.0f);
        e->dispatcher(e, effClose, 0, 0, nullptr, 0.0f);
    }

    int programs() const { return e->numPrograms; }
    std::string programName(int i)
    {
        char b[128] = {0};
        e->dispatcher(e, effGetProgramNameIndexed, i, 0, b, 0.0f);
        return b;
    }
    void program(int i) { e->dispatcher(e, effSetProgram, 0, i, nullptr, 0.0f); }
    void setPlain(int i, float plain) { e->setParameter(e, i, p->param(i).toNormalised(plain)); }
    float getPlain(int i) const { return p->get(i); }
    std::string display(int i)
    {
        char b[256] = {0};
        e->dispatcher(e, effGetParamDisplay, i, 0, b, 0.0f);
        return b;
    }

    int nextBlock()
    {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        static const int sizes[] = { 32, 64, 128, 128, 128, 160, 256, 333, 512 };
        return sizes[rng % 9];
    }

    // Runs n frames. in(i) gives the input for absolute frame i (effects); notes are played at their times
    // (instruments). keep=false: run without recording (warm-up, waiting for the worker).
    template <class In>
    void run(int n, In in, const std::vector<Note>& notes = {}, bool keep = true)
    {
        std::vector<float> iL(512), iR(512), oL(512), oR(512);
        float* ins[2] = { iL.data(), iR.data() };
        float* outs[2] = { oL.data(), oR.data() };
        struct Ev { VstInt32 numEvents; VstIntPtr reserved; VstEvent* events[256]; } evs;
        std::vector<VstMidiEvent> mev(256);
        const int64_t start = (int64_t)pos;
        for (int done = 0; done < n;)
        {
            const int k = std::min(nextBlock(), n - done);
            const int64_t b0 = start + done, b1 = b0 + k;
            if (before) before(b0);
            int ne = 0;
            for (const Note& nt : notes)
            {
                const int64_t on = (int64_t)(nt.at * sr), off = (int64_t)((nt.at + nt.len) * sr);
                for (int pass = 0; pass < 2 && ne < 255; ++pass)
                {
                    const int64_t at = pass == 0 ? on : off;
                    if (at < b0 || at >= b1) continue;
                    VstMidiEvent& m = mev[(size_t)ne];
                    std::memset(&m, 0, sizeof m);
                    m.type = kVstMidiType; m.byteSize = sizeof m; m.deltaFrames = (VstInt32)(at - b0);
                    m.midiData[0] = (char)(pass == 0 ? 0x90 : 0x80);
                    m.midiData[1] = (char)nt.note;
                    m.midiData[2] = (char)(pass == 0 ? nt.vel : 0);
                    evs.events[ne] = (VstEvent*)&m;
                    ++ne;
                }
            }
            if (ne > 0)
            {
                evs.numEvents = ne; evs.reserved = 0;
                e->dispatcher(e, effProcessEvents, 0, 0, &evs, 0.0f);
            }
            for (int i = 0; i < k; ++i) { const float v = in(b0 + i); iL[(size_t)i] = v; iR[(size_t)i] = v; }
            VstTimeInfo& ti = timeInfo();
            ti.samplePos = (double)b0; ti.sampleRate = sr; ti.tempo = bpm; ti.ppqPos = (double)b0 / sr * bpm / 60.0;
            ti.timeSigNumerator = 4; ti.timeSigDenominator = 4;
            ti.flags = kVstTempoValid | kVstPpqPosValid | kVstTimeSigValid | (playing ? kVstTransportPlaying : 0);
            e->processReplacing(e, ins, outs, k);
            if (keep)
            {
                outL.insert(outL.end(), oL.begin(), oL.begin() + k);
                outR.insert(outR.end(), oR.begin(), oR.begin() + k);
            }
            done += k;
        }
        pos += n;
    }
    template <class In> void stereoRun(int n, In in) { run(n, in); }

    // Lets the plugin's worker thread finish (sample loads are debounced): runs silent blocks in real time.
    void settle(int ms)
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < until)
        {
            run(256, [](int64_t) { return 0.0f; }, {}, false);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    void clear() { outL.clear(); outR.clear(); }
};

// ---- measurements -------------------------------------------------------------------------------------------
struct Stats { float peak = 0, rms = 0, dc = 0, d2 = 0; bool finite = true; };

inline Stats measure(const std::vector<float>& L, const std::vector<float>& R, size_t from, size_t to)
{
    Stats s;
    to = std::min(to, L.size());
    if (to <= from + 2) return s;
    double a = 0, m = 0;
    for (size_t i = from; i < to; ++i)
    {
        if (!std::isfinite(L[i]) || !std::isfinite(R[i])) { s.finite = false; continue; }
        s.peak = std::max(s.peak, std::max(std::fabs(L[i]), std::fabs(R[i])));
        a += 0.5 * ((double)L[i] * L[i] + (double)R[i] * R[i]);
        m += 0.5 * ((double)L[i] + R[i]);
        if (i >= from + 2)
        {
            const float d = std::fabs(L[i] - 2.0f * L[i - 1] + L[i - 2]);
            if (d > s.d2) s.d2 = d;
        }
    }
    s.rms = (float)std::sqrt(a / (double)(to - from));
    s.dc = (float)(m / (double)(to - from));
    return s;
}

inline float dB(float x) { return 20.0f * std::log10(std::max(x, 1e-10f)); }

inline void writeWav(const std::string& path, const std::vector<float>& L, const std::vector<float>& R, int sr)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::printf("cannot write %s\n", path.c_str()); return; }
    const uint32_t n = (uint32_t)L.size(), bytes = n * 4;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16); u16(1); u16(2); u32((uint32_t)sr); u32((uint32_t)sr * 4); u16(4); u16(16);
    std::fwrite("data", 1, 4, f); u32(bytes);
    std::vector<int16_t> buf((size_t)n * 2);
    for (uint32_t i = 0; i < n; ++i)
    {
        buf[2 * i] = (int16_t)std::lround(std::max(-1.0f, std::min(1.0f, L[i])) * 32767.0f);
        buf[2 * i + 1] = (int16_t)std::lround(std::max(-1.0f, std::min(1.0f, R[i])) * 32767.0f);
    }
    std::fwrite(buf.data(), 2, buf.size(), f);
    std::fclose(f);
}

// 16-bit PCM WAV reader for test inputs (mono or stereo; returns mono mix)
inline std::vector<float> readWavMono(const std::string& path)
{
    std::vector<float> out;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return out;
    std::vector<uint8_t> d;
    uint8_t b[65536];
    size_t r;
    while ((r = std::fread(b, 1, sizeof b, f)) > 0) d.insert(d.end(), b, b + r);
    std::fclose(f);
    int ch = 1;
    for (size_t i = 12; i + 8 <= d.size();)
    {
        uint32_t sz; std::memcpy(&sz, &d[i + 4], 4);
        if (std::memcmp(&d[i], "fmt ", 4) == 0) { uint16_t c; std::memcpy(&c, &d[i + 10], 2); ch = c; }
        if (std::memcmp(&d[i], "data", 4) == 0)
        {
            const size_t frames = std::min<size_t>(sz, d.size() - i - 8) / (2 * (size_t)ch);
            const int16_t* s = (const int16_t*)&d[i + 8];
            out.resize(frames);
            for (size_t k = 0; k < frames; ++k)
            {
                float a = 0;
                for (int c = 0; c < ch; ++c) a += (float)s[k * (size_t)ch + (size_t)c];
                out[k] = a / (32768.0f * (float)ch);
            }
            break;
        }
        i += 8 + sz + (sz & 1);
    }
    return out;
}

} // namespace mh
