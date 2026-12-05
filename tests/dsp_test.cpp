// dsp_test.cpp - offline checks of Murmur's engine headers (src/mm/*.h), no plugin framework.
//
// SPDX-License-Identifier: MIT
//
// Build and run (from the project folder):  python tools/run_tests.py

#include "../src/mm/common.h"
#include "../src/mm/source.h"
#include "../src/mm/grains.h"
#include "../src/mm/fx.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace mm;

static int g_fail = 0;
#define CHECK(cond, ...) do { if (!(cond)) { std::printf("FAIL  " __VA_ARGS__); std::printf("\n"); ++g_fail; } else { std::printf("ok    " __VA_ARGS__); std::printf("\n"); } } while (0)

constexpr float SR = 44100.0f;

static double bandRms(const std::vector<int16_t>& v, int ch)
{
    double a = 0; size_t n = 0;
    for (size_t i = (size_t)(kPad * ch); i + (size_t)(kPad * ch) < v.size(); ++i) { a += (double)v[i] * v[i]; ++n; }
    return n ? std::sqrt(a / (double)n) / 32768.0 : 0.0;
}

int main()
{
    // ------------------------------------------------------------------------------------------- window
    {
        bool endsZero = true, bounded = true, smooth = true;
        float worstStep = 0;
        const float sides[] = { 0.0f, 0.3f, 0.7f, 1.0f }, tilts[] = { -1.0f, 0.0f, 1.0f }, curves[] = { 0.0f, 0.5f, 1.0f };
        for (float s : sides) for (float t : tilts) for (float c : curves)
        {
            Window w;
            w.build(s, t, c);
            endsZero &= w.t[0] == 0.0f && w.t[kWinSize] == 0.0f && w.at(0.0f) == 0.0f && w.at(0.99999f) < 0.01f;
            for (int i = 0; i <= kWinSize; ++i) bounded &= w.t[i] >= 0.0f && w.t[i] <= 1.0f;
            for (int i = 0; i < kWinSize; ++i) worstStep = std::max(worstStep, std::fabs(w.t[i + 1] - w.t[i]));
            bounded &= w.meanSq > 0.0f && w.meanSq <= 1.0f;
        }
        smooth = worstStep < 0.1f;
        CHECK(endsZero, "window: every shape starts and ends at zero (36 shapes)");
        CHECK(bounded, "window: values and mean square stay in 0..1");
        CHECK(smooth, "window: no step larger than %.3f in the table (worst %.3f)", 0.1, worstStep);
    }

    // ------------------------------------------------------------------------------------------- band split
    {
        auto tone = [](float hz, int n) { std::vector<float> v((size_t)n); for (int i = 0; i < n; ++i) v[(size_t)i] = 0.5f * std::sin(2.0f * 3.14159265f * hz * (float)i / SR); return v; };
        const int n = (int)SR;
        struct T { float hz; const char* band; } tones[] = { { 80.0f, "low" }, { 1000.0f, "body" }, { 9000.0f, "air" } };
        for (const T& t : tones)
        {
            std::unique_ptr<SourceData> s = makeSource({ tone(t.hz, n) }, SR, 250.0f, 3500.0f, "t", "");
            const double f = bandRms(s->full, 1), lo = bandRms(s->low, 1), air = bandRms(s->air, 1);
            // body is what remains: full - low - air (as the engine mixes it)
            double b2 = 0; size_t cnt = 0;
            for (size_t i = kPad; i + kPad < s->full.size(); ++i) { const double b = (double)s->full[i] - s->low[i] - s->air[i]; b2 += b * b; ++cnt; }
            const double bodyRms = std::sqrt(b2 / (double)cnt) / 32768.0;
            const double share = std::string(t.band) == "low" ? lo / f : std::string(t.band) == "air" ? air / f : bodyRms / f;
            CHECK(share > 0.8, "band split: %.0f Hz lands in %s (%.0f%% of its level)", (double)t.hz, t.band, share * 100.0);
        }
        std::unique_ptr<SourceData> s = makeSource({ tone(440.0f, n), tone(440.0f, n) }, SR, 250.0f, 3500.0f, "st", "");
        CHECK(s->ch == 2 && s->frames == n && (int)s->full.size() == (n + 2 * kPad) * 2, "source: stereo source keeps %d frames plus padding", n);
        int16_t mx = 0;
        for (int16_t v : s->full) mx = std::max<int16_t>(mx, (int16_t)std::abs(v));
        CHECK(mx > 28000 && mx < 29500, "source: peak normalised to 0.89 (%d)", (int)mx);
        CHECK(std::abs(s->full[(size_t)kPad * 2]) < 40 && std::abs(s->full[s->full.size() - (size_t)kPad * 2 - 2]) < 40, "source: ends faded to zero");
    }

    // ------------------------------------------------------------------------------------------- grain pool
    {
        GrainPool pool;
        int got = 0;
        for (int i = 0; i < kMaxGrains + 20; ++i) if (Grain* g = pool.alloc()) { g->on = true; ++got; }
        CHECK(got == kMaxGrains && pool.count() == kMaxGrains, "pool: holds exactly %d grains, then refuses", kMaxGrains);
        pool.clear();
        CHECK(pool.count() == 0, "pool: clear empties it");
    }

    // ------------------------------------------------------------------------------------------- grain reads stay inside
    {
        std::vector<float> v(2000);
        for (size_t i = 0; i < v.size(); ++i) v[i] = std::sin((float)i * 0.05f);
        std::unique_ptr<SourceData> s = makeSource({ v }, SR, 250.0f, 3500.0f, "short", "");
        Window w;
        bool ok = true;
        const float incs[] = { 4.0f, 1.0f, 0.25f, -1.0f, -4.0f };
        const int starts[] = { 0, 1, 1000, 1990, 1998 };
        for (float inc : incs) for (int st : starts)
        {
            Grain g; g.on = true; g.src = s.get(); g.idx = st; g.frac = 0.3f; g.inc = inc; g.ph = 0; g.phInc = 1.0f / 8000.0f;
            g.gl = g.gr = 1.0f;
            float L[512] = {0}, R[512] = {0};
            bool fine = true;
            for (int b = 0; b < 40 && g.on; ++b) { std::fill(L, L + 512, 0.0f); renderSampleGrain(g, w, L, R, 512); for (int i = 0; i < 512; ++i) fine &= std::isfinite(L[i]) && std::fabs(L[i]) < 2.0f; }
            if (!fine || g.on) std::printf("      inc %.2f start %d: %s\n", (double)inc, st, g.on ? "still running" : "bad output");
            ok &= fine && !g.on;
        }
        CHECK(ok, "grain: reads near both ends at +-4x stop cleanly (25 cases)");
    }

    // ------------------------------------------------------------------------------------------- scales
    {
        bool ok = true;
        for (float x = -24.0f; x <= 24.0f; x += 0.37f)
        {
            const int o = (int)quantizeToScale(x, kScaleOct);
            ok &= ((o % 12) + 12) % 12 == 0 && std::fabs((float)o - x) <= 6.0f;
            const int m = (int)quantizeToScale(x, kScaleMajTriad);
            const int pc = ((m % 12) + 12) % 12;
            ok &= pc == 0 || pc == 4 || pc == 7;
        }
        CHECK(ok, "scale: octave and chord quantising land on allowed notes");
    }

    // ------------------------------------------------------------------------------------------- post FX
    {
        PostFX fx;
        fx.prepare(SR, 512);
        fx.filter.set(2, 1200.0f, 1.0f);       // band pass, full resonance
        PostFX::Settings st;
        st.dMix = 0.4f; st.rMix = 0.5f; st.rDecay = 30.0f; st.dFb = 0.95f; st.drift = 1.0f; st.ftype = 2; st.reso = 1.0f;
        std::vector<float> L(512), R(512);
        float peak = 0; bool fin = true;
        for (int b = 0; b < 200; ++b)
        {
            std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
            fx.process(L.data(), R.data(), 512, st);
            for (int i = 0; i < 512; ++i) { peak = std::max(peak, std::fabs(L[i])); fin &= std::isfinite(L[i]) && std::isfinite(R[i]); }
        }
        CHECK(fin && peak < 1e-6f, "post fx: silence in, silence out (worst-case settings)");
        // a loud burst into max feedback and a 30 s room: stays finite and bounded
        peak = 0;
        for (int b = 0; b < 2000; ++b)
        {
            for (int i = 0; i < 512; ++i) { L[(size_t)i] = b < 20 ? ((i * 7919 % 113) / 56.0f - 1.0f) : 0.0f; R[(size_t)i] = -L[(size_t)i]; }
            fx.process(L.data(), R.data(), 512, st);
            for (int i = 0; i < 512; ++i) { peak = std::max(peak, std::fabs(L[i])); fin &= std::isfinite(L[i]) && std::isfinite(R[i]); }
        }
        CHECK(fin && peak < 4.0f, "post fx: noise burst into 95%% delay feedback and a 30 s room stays bounded (peak %.2f)", peak);
        // short decay settles
        st.dMix = 0; st.rDecay = 1.0f; fx.reset(); fx.filter.set(0, 18000.0f, 0.1f);
        float tail = 0;
        for (int b = 0; b < 400; ++b)
        {
            for (int i = 0; i < 512; ++i) L[(size_t)i] = R[(size_t)i] = (b == 0 && i == 0) ? 1.0f : 0.0f;
            fx.process(L.data(), R.data(), 512, st);
            if (b >= 340) for (int i = 0; i < 512; ++i) tail = std::max(tail, std::fabs(L[i]));
        }
        CHECK(tail < 1e-3f, "post fx: a 1 s reverb has died away 4 s after an impulse (%.1f dB)", 20.0 * std::log10(std::max(tail, 1e-9f)));
    }

    // ------------------------------------------------------------------------------------------- CPU bench
    {
        std::vector<float> a((size_t)(SR * 8)), b((size_t)(SR * 8));
        Rng rng; rng.seed(7);
        for (size_t i = 0; i < a.size(); ++i) { a[i] = std::sin((float)i * 0.031f) * 0.5f + rng.bi() * 0.1f; b[i] = a[i] * 0.8f; }
        std::unique_ptr<SourceData> s = makeSource({ a, b }, SR, 250.0f, 3500.0f, "bench", "");
        Window w;
        GrainPool pool;
        const int grains = 48;
        const int blocks = (int)(SR * 10 / 128);
        std::vector<float> L(128), R(128);
        auto t0 = std::chrono::steady_clock::now();
        for (int bl = 0; bl < blocks; ++bl)
        {
            for (int k = 0; k < kMaxGrains && pool.count() < grains; ++k)
                if (Grain* g = pool.alloc())
                {
                    *g = Grain(); g->on = true; g->src = s.get(); g->idx = (int32_t)(rng.uni() * (float)(s->frames - 50000)); g->inc = 0.5f + rng.uni() * 1.5f;
                    g->ph = 0; g->phInc = 1.0f / (0.2f * SR); g->gl = g->gr = 0.1f; g->bands = true; g->cF = 0.5f; g->cL = 0.3f; g->cA = 0.2f;
                }
            std::fill(L.begin(), L.end(), 0.0f); std::fill(R.begin(), R.end(), 0.0f);
            for (int k = 0; k < kMaxGrains; ++k) if (pool.g[k].on) renderSampleGrain(pool.g[k], w, L.data(), R.data(), 128);
        }
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("info  bench: %d stereo layered grains for 10 s of audio took %.1f ms (%.2f%% of real time, desktop)\n",
                    grains, sec * 1000.0, sec / 10.0 * 100.0);
    }

    std::printf("dsp_test: %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
