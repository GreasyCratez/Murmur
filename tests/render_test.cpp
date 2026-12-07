// render_test.cpp - plays every Murmur program through the real plugin code (in-process host) and writes
// build/renders/NN Name.wav, then stress-tests sample switching, voice stealing and the grain pool.
//
// SPDX-License-Identifier: MIT
//
// Build and run (from the project folder):  python tools/run_tests.py

#include "../src/Murmur.cpp"
#include "mini_host.h"

#include <cstdlib>
#include <functional>
#include <memory>

static int g_fail = 0;
#define CHECK(cond, ...) do { if (!(cond)) { std::printf("FAIL  " __VA_ARGS__); std::printf("\n"); ++g_fail; } } while (0)

static float zeroIn(int64_t) { return 0.0f; }

// a finger dragging Position back and forth: centre c, swing a, f sweeps a second, 30 screen updates a second
static std::function<void(int64_t)> bowFinger(mh::Host& h, float c, float a, double f)
{
    mh::Host* hp = &h;
    auto last = std::make_shared<int64_t>(-1);
    return [hp, c, a, f, last](int64_t at) {
        const int64_t step = (int64_t)(hp->sr / 30.0);
        if (*last >= 0 && at - *last < step) return;
        *last = at;
        const double t = (double)at / hp->sr;
        hp->setPlain(kPos, 100.0f * (c + a * (float)std::sin(2.0 * 3.14159265358979 * f * t)));
    };
}

int main(int argc, char** argv)
{
    const std::string out = argc > 1 ? argv[1] : "build/renders";
    const double sr = 44100.0;

    // ---------------------------------------------------------------- every program, a held chord then release
    int nProg = 0;
    {
        mh::Host h(new Murmur(), sr);
        nProg = h.programs();
    }
    std::printf("Murmur: %d programs -> %s\n", nProg, out.c_str());
    std::printf("  %-18s %-34s %8s %8s %8s %8s %7s %6s %6s\n", "program", "status (source A)", "peak", "rms", "tail", "dc", "d2",
                "level", "->-19");
    for (int pi = 0; pi < nProg; ++pi)
    {
        mh::Host h(new Murmur(), sr);
        h.settle(150);
        h.program(pi);
        h.setPlain(kTarget, 0.0f);
        h.settle(900);
        const std::string name = h.programName(pi), status = h.display(kStatus);
        if (name == "Tape Scrub") h.before = bowFinger(h, 0.3f, 0.2f, 0.4);
        h.clear();
        const double t0 = h.pos / sr;
        std::vector<mh::Note> chord;
        const bool low = name.find("Bass") != std::string::npos;
        const int notes[4] = { 48, 55, 60, 64 };
        // Touch Play programs are played on the screen: their own note (and a finger on Tape Scrub), no chord
        const bool touchPlay = h.p->getBool(kTouchPlay);
        if (!touchPlay)
            for (int k = 0; k < 4; ++k) chord.push_back({ t0 + 0.05 + 0.03 * k, notes[k] - (low ? 24 : 0), 100 - 8 * k, 4.0 });
        h.run((int)(7.0 * sr), zeroIn, chord);
        // loudness while the chord is held: the loudest 0.5 s window (plucks decay, pads swell)
        mh::Stats on;
        for (double w0 = 0.0; w0 < 4.0; w0 += 0.25)
        {
            const mh::Stats w = mh::measure(h.outL, h.outR, (size_t)(w0 * sr), (size_t)((w0 + 0.5) * sr));
            if (w.rms > on.rms) on = w;
        }
        const float level = h.getPlain(kLevel);
        const float suggest = std::min(100.0f, level * std::pow(10.0f, (-19.0f - mh::dB(on.rms)) / 40.0f));
        const mh::Stats all = mh::measure(h.outL, h.outR, 0, h.outL.size());
        const mh::Stats tail = mh::measure(h.outL, h.outR, (size_t)(6.5 * sr), (size_t)(7.0 * sr));
        std::printf("  %-18s %-34.34s %6.1fdB %6.1fdB %6.1fdB %+8.4f %7.3f %6.0f %6.0f\n", name.c_str(), status.c_str(),
                    mh::dB(all.peak), mh::dB(on.rms), mh::dB(tail.rms), all.dc, all.d2, level, suggest);
        CHECK(all.finite, "%s: NaN/Inf in the output", name.c_str());
        CHECK(all.peak < 0.995f, "%s: peak %.3f clips", name.c_str(), all.peak);
        CHECK(on.rms > 0.03f, "%s: too quiet while notes are held (%.1f dB)", name.c_str(), mh::dB(on.rms));
        CHECK(std::fabs(all.dc) < 0.01f, "%s: DC offset %.4f", name.c_str(), all.dc);
        CHECK(status.rfind("A: ", 0) == 0 && status.find("no sample") == std::string::npos,
              "%s: source A did not load (status '%s')", name.c_str(), status.c_str());
        char fn[512];
        std::snprintf(fn, sizeof fn, "%s/%02d %s.wav", out.c_str(), pi + 1, name.c_str());
        for (char* c = fn + out.size() + 1; *c; ++c) if (*c == '>' || *c == '<' || *c == ':' || *c == '/') *c = '-';
        mh::writeWav(fn, h.outL, h.outR, (int)sr);
    }

    // ---------------------------------------------------------------- stress: sample switching while playing
    {
        mh::Host h(new Murmur(), sr);
        h.settle(150);
        h.program(0);
        h.setPlain(kDensity, 200.0f);
        h.setPlain(kSize, 400.0f);
        h.setPlain(kBlend, 50.0f);
        h.settle(400);
        h.clear();
        std::vector<mh::Note> held;
        for (int k = 0; k < 8; ++k) held.push_back({ h.pos / sr + 0.01 * k, 48 + 3 * k, 110, 30.0 });
        for (int i = 0; i < 40; ++i)
        {
            h.setPlain(i % 2 ? kSmpB : kSmpA, (float)((i * 7) % 16));
            if (i % 5 == 0) h.setPlain(kSplitLo, 100.0f + 40.0f * (float)i);
            h.run(4096, zeroIn, held);
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
        }
        const mh::Stats s = mh::measure(h.outL, h.outR, 0, h.outL.size());
        std::printf("stress: 40 source changes under 8 held voices at 200 grains/s: peak %.1f dB, rms %.1f dB\n",
                    mh::dB(s.peak), mh::dB(s.rms));
        CHECK(s.finite, "stress: NaN/Inf while switching samples");
        CHECK(s.peak < 1.0f, "stress: clipped while switching samples (%.3f)", s.peak);
    }

    // ---------------------------------------------------------------- stress: note flood (stealing, pool limit)
    {
        mh::Host h(new Murmur(), sr);
        h.settle(150);
        h.program(0);
        h.setPlain(kDensity, 200.0f);
        h.setPlain(kSize, 2000.0f);
        h.settle(400);
        h.clear();
        std::vector<mh::Note> flood;
        for (int k = 0; k < 64; ++k) flood.push_back({ h.pos / sr + 0.031 * k, 36 + (k * 5) % 48, 30 + (k * 13) % 97, 0.4 + 0.02 * (k % 7) });
        h.run((int)(5.0 * sr), zeroIn, flood);
        const mh::Stats s = mh::measure(h.outL, h.outR, 0, h.outL.size());
        const mh::Stats end = mh::measure(h.outL, h.outR, h.outL.size() - 4410, h.outL.size());
        std::printf("flood: 64 notes in 2 s with 2 s grains at 200/s: peak %.1f dB, last 100 ms %.1f dB\n",
                    mh::dB(s.peak), mh::dB(end.rms));
        CHECK(s.finite, "flood: NaN/Inf");
        CHECK(s.peak < 1.0f, "flood: clipped (%.3f)", s.peak);
    }

    // ---------------------------------------------------------------- touch surface
    {
        // 0.3.1: Bow is gone. A project saved in Bow mode plays at rest, and moving Position still sounds
        mh::Host h(new Murmur(), sr);
        h.settle(150);
        h.program(0);
        h.setPlain(kPadMode, 1.0f);
        h.setPlain(kBowRel, 200.0f);
        h.setPlain(kRMix, 0.0f);
        h.settle(300);
        h.clear();
        std::vector<mh::Note> n1 = { { h.pos / sr + 0.01, 60, 100, 6.0 } };
        h.run((int)(1.5 * sr), zeroIn, n1);                 // held, finger still
        h.before = bowFinger(h, 0.4f, 0.2f, 0.5);
        h.run((int)(2.0 * sr), zeroIn, n1);                 // moving
        h.before = nullptr;
        const mh::Stats still = mh::measure(h.outL, h.outR, (size_t)(0.5 * sr), (size_t)(1.5 * sr));
        const mh::Stats moving = mh::measure(h.outL, h.outR, (size_t)(2.0 * sr), (size_t)(3.5 * sr));
        std::printf("touch: old Bow setting: still %.1f dB, moving %.1f dB, d2 %.3f\n", mh::dB(still.rms),
                    mh::dB(moving.rms), mh::measure(h.outL, h.outR, 0, h.outL.size()).d2);
        CHECK(still.rms > 0.03f, "touch: a project saved in Bow mode is silent at rest (%.1f dB)", mh::dB(still.rms));
        CHECK(moving.rms > 0.03f, "touch: too quiet while Position moves (%.1f dB)", mh::dB(moving.rms));
    }
    {
        // Touch Play: sound with no MIDI at all; off releases it; a MIDI All Notes Off turns the key off
        mh::Host h(new Murmur(), sr);
        h.settle(150);
        h.program(0);
        h.setPlain(kRMix, 0.0f);
        h.setPlain(kRel, 300.0f);
        h.settle(300);
        h.clear();
        h.setPlain(kTouchPlay, 1.0f);
        h.run((int)(1.5 * sr), zeroIn);
        h.setPlain(kTouchPlay, 0.0f);
        h.run((int)(1.5 * sr), zeroIn);
        const mh::Stats on = mh::measure(h.outL, h.outR, (size_t)(0.5 * sr), (size_t)(1.5 * sr));
        const mh::Stats off = mh::measure(h.outL, h.outR, (size_t)(2.5 * sr), (size_t)(3.0 * sr));
        std::printf("touch: Touch Play on %.1f dB, off %.1f dB\n", mh::dB(on.rms), mh::dB(off.rms));
        CHECK(on.rms > 0.03f, "touch: Touch Play is silent (%.1f dB)", mh::dB(on.rms));
        CHECK(off.rms < 0.003f, "touch: Touch Play does not stop (%.1f dB)", mh::dB(off.rms));

        h.setPlain(kTouchPlay, 1.0f);
        h.run(8192, zeroIn);
        VstMidiEvent m;
        std::memset(&m, 0, sizeof m);
        m.type = kVstMidiType; m.byteSize = sizeof m;
        m.midiData[0] = (char)0xB0; m.midiData[1] = 123; m.midiData[2] = 0;
        struct { VstInt32 n; VstIntPtr r; VstEvent* e[2]; } ev = { 1, 0, { (VstEvent*)&m, nullptr } };
        h.e->dispatcher(h.e, effProcessEvents, 0, 0, &ev, 0.0f);
        h.settle(200);
        CHECK(!h.p->getBool(kTouchPlay), "touch: All Notes Off left the Touch Play key on");
    }
    {
        // Strip -> Pitch: 50 % depth is +-12 st, snapped; the readout says so. Markers follow Flock Lag.
        mh::Host h(new Murmur(), sr);
        h.settle(150);
        h.program(0);
        CHECK(h.p->getInt(kPadY) == kTdPosition, "touch: Strip To starts at %d, not Position", h.p->getInt(kPadY));
        CHECK(h.p->getInt(kOpenList) == 0, "touch: a pick-list is open at start");
        h.setPlain(kPadY, (float)kTdPitch); h.setPlain(kPadYDepth, 50.0f);
        h.setPlain(kTouchY, 1.0f);
        const std::string top = h.display(kTouchY);
        h.setPlain(kTouchY, 0.5f + 7.0f / 24.0f);
        const std::string fifth = h.display(kTouchY);
        std::printf("touch: strip top '%s', a fifth up '%s'\n", top.c_str(), fifth.c_str());
        CHECK(top == "Pitch +12 st", "touch: strip top reads '%s'", top.c_str());
        CHECK(fifth == "Pitch +7 st", "touch: strip fifth reads '%s'", fifth.c_str());
        h.setPlain(kTouchY, 0.5f); h.setPlain(kPadY, (float)kTdPosition);
        // the removed ribbon is ignored: a saved ribbon on Cloud 2 makes no second cloud
        h.setPlain(kRibDst, (float)kTdCloud2); h.setPlain(kRibbon, 0.3f);

        h.setPlain(kLag, 1000.0f);
        h.setPlain(kPos, 10.0f);
        h.settle(1500);
        std::vector<mh::Note> n1 = { { h.pos / sr + 0.01, 60, 100, 6.0 } };
        h.run(4096, zeroIn, n1);
        h.setPlain(kPos, 90.0f);                            // a jump: the flock follows over about a second
        h.run((int)(0.25 * sr), zeroIn, n1);
        h.settle(80);
        const float mid = h.getPlain(kNow);
        h.run((int)(4.0 * sr), zeroIn, n1);
        h.settle(80);
        const float end = h.getPlain(kNow);
        std::printf("touch: Flock Lag 1 s, Position 10 -> 90 %%: Now %.2f after 0.25 s, %.2f after 4 s\n", mid, end);
        CHECK(mid > 0.12f && mid < 0.7f, "touch: Flock Lag did not glide (Now %.2f after 0.25 s)", mid);
        CHECK(end > 0.85f, "touch: the cloud did not arrive (Now %.2f)", end);
        CHECK(h.getPlain(kWinLo) <= end && h.getPlain(kWinHi) >= end, "touch: the window does not hold the cloud");

        CHECK(std::fabs(h.getPlain(kNow2) - 0.3f) > 0.05f, "touch: the removed ribbon still moves Now 2 (%.2f)", h.getPlain(kNow2));

        // Cloud 2 on the strip: Now 2 follows it
        h.setPlain(kLag, 0.0f);
        h.setPlain(kPadY, (float)kTdCloud2);
        h.setPlain(kTouchY, 0.3f);
        h.run(8192, zeroIn, n1);
        h.settle(100);
        CHECK(std::fabs(h.getPlain(kNow2) - 0.3f) < 0.01f, "touch: Now 2 is %.2f, not 0.30", h.getPlain(kNow2));
        const mh::Stats s = mh::measure(h.outL, h.outR, 0, h.outL.size());
        CHECK(s.finite && s.peak < 1.0f, "touch: Cloud 2 clipped or broke (%.3f)", s.peak);
    }

    std::printf("render_test: %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
