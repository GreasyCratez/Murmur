// Murmur.cpp - Murmur: a granular instrument for standalone MPCs. GreasyCratez.
//
// SPDX-License-Identifier: MIT
//
// Signal flow (per note: one cloud; up to 8 clouds):
//
//   Source A --+                       +-- grain -- grain -- grain ...  (window: Sides / Tilt / Curve)
//              +-- Blend (per grain) --+        each grain: Position + Spray, Size, Pitch + Pitch Spray (Spray Scale),
//   Source B --+   Layers Low/Body/Air          Reverse, Pan Spray, Gain Spray, its own band mix (Layer Spray)
//                                              |
//                         cloud x amp envelope x velocity  (per voice)
//                                              |
//                 Filter -> Drift -> Width -> Delay -> Reverb -> Level -> DC block / soft clip -> out
//
// Each note starts a cloud at Position (+ Key Pos); Scan moves it through the sample (0 = hold). Density sets how
// many grains a second (or, with Sync, one grain per tempo division). Two LFOs, a mod envelope, velocity, mod wheel,
// aftertouch, key and a per-note random value reach 16 destinations through a 6-slot matrix.
//
// Touch surface (CLOUD page; settings on TOUCH). 0.3.0: a touch strip over the waveform. "Strip To" picks what it
// plays (a pick-list on the page: Open List): Position (default) binds the strip to Position itself, so the knob
// follows the finger; any other target is bent by Strip (rest 0.5) times Strip Depth, and springs back if Strip Spring
// is on (Pitch can snap to the scale; Cloud 2 adds a second read position). Beside it the cloud pad: Density (up) and
// Spray (across). Flock Lag glides the cloud after the finger; Touch Play holds a note at the Root Key, so the screen
// alone plays. 0.3.1 took the ribbon and the Steer / Bow switch out (they did not work on the MPC): their parameters
// stay, hidden and ignored, so saved projects keep their place, and one saved in Bow mode just plays. The plugin
// writes where the cloud reads (Now, Win Lo / Hi, Now 2) for the markers over the waveform, and closes a pick-list
// once its choice changed (worker).
//
// Threads: process() reads parameters, plays notes and renders; it never allocates, locks, logs or touches files.
// A low-priority worker thread scans and loads samples (and splits them into layers), runs the LOAD page browser,
// fills the waveform display and tells the host about values it changed (only on events, a few at a time).
// Samples are handed to the audio thread through mm::SourceSlot, which frees old data only once no grain reads it.
//
// Parameter order is permanent (saved projects): append new parameters at the end only.

#include "mpc_plugin.h"
#include "gc_preset_report.h"   // the MPC's knobs follow a preset pick
#include "dsp/adsr.h"
#include "mm/common.h"
#include "mm/files.h"
#include "mm/fx.h"
#include "mm/grains.h"
#include "mm/mod.h"
#include "mm/source.h"
#include "mm/touch.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#if defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

using namespace mm;

namespace {

enum Param
{
    kLevel = 0,
    // cloud
    kPos, kScan, kSize, kDensity, kSpray, kJitter, kPanSpray, kGainSpray, kPitch, kPitchSpray, kScale, kReverse, kSync,
    // sources and layers
    kSmpA, kSmpB, kBlend, kRoot, kTuneA, kTuneB, kLow, kBody, kAir, kLayerSpray, kSplitLo, kSplitHi,
    // grain window, voice, amp envelope
    kSides, kTilt, kCurve, kVoiceMode, kGlide, kBend, kKeyTrack, kKeyPos, kVelocity, kFine, kAtk, kDec, kSus, kRel,
    // modulation
    kL1Rate, kL1Shape, kL1Fade, kL1Phase, kL1Sync, kL1Retrig,
    kL2Rate, kL2Shape, kL2Fade, kL2Phase, kL2Sync, kL2Retrig,
    kMAtk, kMDec, kMSus, kMRel,
    kM1Src, kM1Dst, kM1Amt, kM2Src, kM2Dst, kM2Amt, kM3Src, kM3Dst, kM3Amt,
    kM4Src, kM4Dst, kM4Amt, kM5Src, kM5Dst, kM5Amt, kM6Src, kM6Dst, kM6Amt,
    // tone and space
    kFType, kCutoff, kReso, kFEnv, kFKey, kDrift, kWidth,
    kDTime, kDSync, kDFb, kDTone, kDMix, kDPing,
    kRSize, kRDecay, kRDamp, kRMix, kRPre,
    // screen only (not automatable)
    kTarget, kBrowse, kBrL1, kBrPk1 = kBrL1 + 7, kBrBack = kBrPk1 + 7, kBrPath, kStatus, kRescan,
    kWv001,
    // touch surface (appended in 0.2.0)
    kTouchY = kWv001 + 160, kRibbon, kRibbonY, kPadMode, kPadY, kPadYDepth, kPadSpring, kLag, kBowRel,
    kRibDst, kRibDepth, kRibSpring, kSnap, kTouchPlay, kPadOn, kRibOn, kOrbPad, kMarkers,
    // touch surface, screen only: where the cloud reads now (written by the plugin)
    kNow, kWinLo, kWinHi, kNow2, kMid,
    // screen only (0.3.0): which pick-list shows (0 closed, 1 Strip To, 2 Ribbon To)
    kOpenList,
    kNumParams
};

constexpr int kWaveCols = 160;
constexpr int kWaveLevels = 24;
constexpr int kBrowseLines = 7;
constexpr int kVoices = 8;
constexpr int kFadeBus = kVoices;      // grains of a stolen voice fade out here
constexpr float kOutTrim = 2.0f;   // +6 dB: Level 60 % puts a typical cloud near -19 dBFS RMS
constexpr int kChunk = 32;             // control rate: modulation, scheduling, filter coefficients
constexpr int kNumModSlots = 6;

enum VoiceMode { kPoly = 0, kMono, kLegato, kDrone };

const char* const kNoteNames[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

std::string noteName(int n)
{
    char b[16];
    std::snprintf(b, sizeof b, "%s%d", kNoteNames[((n % 12) + 12) % 12], n / 12 - 2);   // MPC style: 60 = C3
    return b;
}

std::string fmtMs(float ms)
{
    char b[32];
    if (ms < 10.0f) std::snprintf(b, sizeof b, "%.1f ms", (double)ms);
    else if (ms < 1000.0f) std::snprintf(b, sizeof b, "%.0f ms", (double)ms);
    else std::snprintf(b, sizeof b, "%.2f s", (double)ms * 0.001);
    return b;
}

std::string fmtHz(float hz)
{
    char b[32];
    if (hz >= 1000.0f) std::snprintf(b, sizeof b, "%.1f kHz", (double)hz * 0.001);
    else std::snprintf(b, sizeof b, "%.0f Hz", (double)hz);
    return b;
}

int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

class Murmur : public mpc::Plugin
{
public:
    Murmur() : mpc::Plugin(makeInfo())
    {
        declareParams();
        if (numParams() != kNumParams) mpc::log("Murmur: parameter count mismatch (%d)", numParams());
        addPrograms();

        // not mpc::pluginFolder(): its function-local static can outlive a dlclose (HyperNova lesson)
        pluginDir_ = mpc::detail::computePluginFolder();
        userDir_ = driveOf(pluginDir_) + "/" + kUserFolder;
        samples_ = scanSamples(pluginDir_);
        // both sources load here, before any audio runs, so the first note already sounds
        for (int k = 0; k < 2; ++k)
        {
            const int idx = getInt(k == 0 ? kSmpA : kSmpB);
            if (!loadIndex(k, idx, false)) publishFallback(k);
            lastSmp_[k] = idx;
        }
        lastSplit_ = splitKey();
        lastTarget_ = getInt(kTarget);
        openFolder("", "", false);
        statusForTarget(false);
        waveTick(false);
        worker_ = std::thread([this] { workerLoop(); });
    }

    ~Murmur() override
    {
        { std::lock_guard<std::mutex> lk(wm_); quit_ = true; }
        wcv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

    // ----------------------------------------------------------------------------------------------------------
    void prepare(double sampleRate, int maxBlockSize) override
    {
        sr_ = (float)sampleRate;
        post_.prepare(sr_, std::max(maxBlockSize, kChunk));
        dc_.prepare(sr_);
        for (Voice& v : voices_) { v.amp.setSampleRate(sampleRate); v.menv.setSampleRate(sampleRate); }
        levelSm_ = kOutTrim * levelGain(get(kLevel));
    }

    void reset() override
    {
        pool_.clear();
        for (int i = 0; i < kVoices; ++i) { voices_[i].active = false; voices_[i].amp.reset(); voices_[i].menv.reset(); }
        fadeGain_ = 0.0f;
        post_.reset();
        dc_.reset();
        held_ = 0; sustain_ = false;
        wheel_ = at_ = bend_ = 0.0f;
        lastMode_ = getInt(kVoiceMode);
        for (Voice& v : voices_) v.touch = false;
        touchOn_ = false;           // Touch Play starts again in the next block if it is on
        motion_.reset();
        bowGain_ = 1.0f;
        closeLists_.store(true, std::memory_order_relaxed);   // after a load or a program: no pick-list showing
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int total = ctx.numFrames;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];

        auto inUse = [this](const SourceData* s) { return pool_.uses(s); };
        slot_[0].take(inUse);
        slot_[1].take(inUse);

        readBlockParams(ctx);
        if (bp_.touchPlay != touchOn_)
        {
            touchOn_ = bp_.touchPlay;
            if (touchOn_) touchStart(); else touchStop();
        }
        int ev = 0;
        for (int done = 0; done < total; done += kChunk)
        {
            const int m = std::min(kChunk, total - done);
            while (ev < ctx.numMidiEvents && ctx.midi[ev].sampleOffset < done + m) handleMidi(ctx.midi[ev++]);
            renderChunk(outL + done, outR != outL ? outR + done : nullptr, m);
        }
        while (ev < ctx.numMidiEvents) handleMidi(ctx.midi[ev++]);
        grainsShown_.store(pool_.active, std::memory_order_relaxed);
    }

    // ----------------------------------------------------------------------------------------------------------
    bool formatValue(int index, float v, std::string& out) override
    {
        char b[64];
        const int iv = (int)std::lround(v);
        switch (index)
        {
            case kLevel: case kSpray: case kJitter: case kPanSpray: case kGainSpray: case kReverse: case kBlend:
            case kLow: case kBody: case kAir: case kLayerSpray: case kSides: case kCurve: case kKeyTrack: case kVelocity:
            case kMSus: case kSus: case kReso: case kFKey: case kDrift: case kWidth: case kDFb: case kDTone: case kDMix:
            case kRSize: case kRDamp: case kRMix:
                std::snprintf(b, sizeof b, "%d%%", iv); out = b; return true;
            case kPos: std::snprintf(b, sizeof b, "%.1f%%", (double)v); out = b; return true;
            case kScan:
                if (std::fabs(v) < 0.01f) { out = "Hold"; return true; }
                std::snprintf(b, sizeof b, "%+.2fx", (double)v); out = b; return true;
            case kSize: out = fmtMs(v); return true;
            case kDensity:
                if (getBool(kSync)) { out = grainDivName(stepOf(getNormalised(kDensity), kNumGrainDivs)); return true; }
                std::snprintf(b, sizeof b, v < 10.0f ? "%.1f /s" : "%.0f /s", (double)v); out = b; return true;
            case kPitch: case kTuneA: case kTuneB:
                std::snprintf(b, sizeof b, iv == 0 ? "0 st" : "%+d st", iv); out = b; return true;
            case kPitchSpray: std::snprintf(b, sizeof b, "%.1f st", (double)v); out = b; return true;
            case kRoot: out = noteName(iv); return true;
            case kSmpA: case kSmpB:
            {
                std::lock_guard<std::mutex> lk(txt_);
                if (iv >= 0 && iv < (int)samples_.size()) { std::snprintf(b, sizeof b, "%d %s", iv + 1, fitText(samples_[(size_t)iv].name, 18).c_str()); out = b; }
                else { std::snprintf(b, sizeof b, "%d (empty)", iv + 1); out = b; }
                return true;
            }
            case kSplitLo: case kSplitHi: case kCutoff: out = fmtHz(v); return true;
            case kTilt:
                if (iv == 0) { out = "Even"; return true; }
                std::snprintf(b, sizeof b, iv < 0 ? "Swell %d" : "Pluck %d", std::abs(iv)); out = b; return true;
            case kGlide: if (v < 0.5f) { out = "Off"; return true; } out = fmtMs(v); return true;
            case kBend: std::snprintf(b, sizeof b, "%d st", iv); out = b; return true;
            case kKeyPos: case kFEnv: std::snprintf(b, sizeof b, "%+d%%", iv); out = b; return true;
            case kFine: std::snprintf(b, sizeof b, "%+d ct", iv); out = b; return true;
            case kAtk: case kDec: case kRel: case kMAtk: case kMDec: case kMRel: case kL1Fade: case kL2Fade: case kRPre:
                if ((index == kL1Fade || index == kL2Fade) && v < 0.5f) { out = "Off"; return true; }
                out = fmtMs(v); return true;
            case kL1Rate: case kL2Rate:
                if (getBool(index == kL1Rate ? kL1Sync : kL2Sync)) { out = lfoDivName(stepOf(getNormalised(index), kNumLfoDivs)); return true; }
                std::snprintf(b, sizeof b, v < 1.0f ? "%.2f Hz" : "%.1f Hz", (double)v); out = b; return true;
            case kL1Phase: case kL2Phase: std::snprintf(b, sizeof b, "%d deg", iv); out = b; return true;
            case kM1Amt: case kM2Amt: case kM3Amt: case kM4Amt: case kM5Amt: case kM6Amt:
                std::snprintf(b, sizeof b, "%+d%%", iv); out = b; return true;
            case kDTime:
                if (getBool(kDSync)) { out = delayDivName(stepOf(getNormalised(kDTime), kNumDelayDivs)); return true; }
                out = fmtMs(v); return true;
            case kRDecay: std::snprintf(b, sizeof b, v < 10.0f ? "%.1f s" : "%.0f s", (double)v); out = b; return true;
            case kBrowse:
            {
                std::lock_guard<std::mutex> lk(txt_);
                out = brPosText_; return true;
            }
            case kBrPath: { std::lock_guard<std::mutex> lk(txt_); out = brPathText_; return true; }
            case kStatus: { std::lock_guard<std::mutex> lk(txt_); out = status_; return true; }
            default: break;
        }
        if (index >= kBrL1 && index < kBrL1 + kBrowseLines)
        {
            std::lock_guard<std::mutex> lk(txt_);
            out = brLines_[index - kBrL1];
            return true;
        }
        if ((index >= kBrPk1 && index < kBrPk1 + kBrowseLines) || index == kBrBack || index == kRescan) { out = ""; return true; }
        if (index >= kWv001 && index < kWv001 + kWaveCols) { out = ""; return true; }
        switch (index)
        {
            case kTouchY:
                touchText(b, sizeof b, getInt(kPadY), v, get(kPadYDepth) * 0.01f, getInt(kSnap), getInt(kScale), false);
                out = b; return true;
            case kRibbon:
                touchText(b, sizeof b, getInt(kRibDst), v, get(kRibDepth) * 0.01f, getInt(kSnap), getInt(kScale), false);
                out = b; return true;
            case kPadYDepth: case kRibDepth: std::snprintf(b, sizeof b, "%+d%%", iv); out = b; return true;
            case kLag: if (v < 1.0f) { out = "Off"; return true; } out = fmtMs(v); return true;
            case kBowRel: out = fmtMs(v); return true;
            case kRibbonY: case kNow: case kWinLo: case kWinHi: case kNow2: case kMid: out = ""; return true;
            default: break;
        }
        return false;
    }

    // ----- the samples a project uses: by path and name, so they are found again if the list moved -------------
    void saveExtraState(std::vector<uint8_t>& out) override
    {
        std::lock_guard<std::mutex> lk(txt_);
        out.clear();
        out.push_back('M'); out.push_back('R'); out.push_back('M'); out.push_back('1');
        auto str = [&](const std::string& s) {
            const size_t n = std::min<size_t>(s.size(), 1000);
            out.push_back((uint8_t)(n & 255)); out.push_back((uint8_t)(n >> 8));
            out.insert(out.end(), s.begin(), s.begin() + (long)n);
        };
        for (int k = 0; k < 2; ++k) { str(curPath_[k]); str(curName_[k]); }
    }

    void loadExtraState(const uint8_t* data, size_t size) override
    {
        if (size < 4 || std::memcmp(data, "MRM1", 4) != 0) return;
        size_t pos = 4;
        auto str = [&](std::string& s) {
            if (pos + 2 > size) return false;
            const size_t n = (size_t)data[pos] | ((size_t)data[pos + 1] << 8);
            pos += 2;
            if (pos + n > size) return false;
            s.assign(reinterpret_cast<const char*>(data + pos), n);
            pos += n;
            return true;
        };
        std::string p[2], n[2];
        for (int k = 0; k < 2; ++k) if (!str(p[k]) || !str(n[k])) return;
        {
            std::lock_guard<std::mutex> lk(txt_);
            for (int k = 0; k < 2; ++k) { wantPath_[k] = p[k]; wantName_[k] = n[k]; }
        }
        haveWant_.store(true);
    }

private:
    // ==========================================================================================================
    // Parameters
    // ==========================================================================================================
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = "Murmur";
        i.vendor = "GreasyCratez";
        i.uniqueId = MPC_FOURCC('M', 'r', 'm', 'r');   // == "uid" in plugin.json
        i.version = 3040;
        i.isInstrument = true;
        i.numInputs = 0;
        i.numOutputs = 2;
        i.tailSamples = 0;
        return i;
    }

    void declareParams()
    {
        using namespace mpc;
        auto pct = [&](const char* id, const char* name, float def) { addParam(floatParam(id, name, 0.0f, 100.0f, def, "%", 0)); };
        auto bip = [&](const char* id, const char* name, float def) { addParam(floatParam(id, name, -100.0f, 100.0f, def, "%", 0)); };
        auto ms = [&](const char* id, const char* name, float lo, float hi, float def) { addParam(logParam(id, name, lo, hi, def, "ms", 1)); };
        auto ui = [&](mpc::Param p) { p.automatable = false; addParam(p); };
        auto choices = [](const char* const* n, int count) { std::vector<std::string> v; for (int i = 0; i < count; ++i) v.push_back(n[i]); return v; };

        pct("level", "Level", 60);                                          // output level (param 0: harmless)
        pct("pos", "Position", 25);                                         // where in the sample the cloud sits
        addParam(floatParam("scan", "Scan", -4.0f, 4.0f, 0.0f, "x", 2));     // cloud travel speed, 0 = hold
        ms("size", "Size", 5.0f, 2000.0f, 140.0f);                          // grain length
        addParam(logParam("density", "Density", 0.5f, 200.0f, 18.0f, "/s", 1));   // grains per second (or division)
        pct("spray", "Spray", 12);                                          // position scatter
        pct("jitter", "Time Jitter", 35);                                   // onset scatter
        pct("panspray", "Pan Spray", 45);
        pct("gainspray", "Gain Spray", 10);
        addParam(intParam("pitch", "Pitch", -24, 24, 0, "st"));
        addParam(floatParam("pspray", "Pitch Spray", 0.0f, 24.0f, 0.0f, "st", 1));
        addParam(choiceParam("scale", "Spray Scale", choices(scaleNames(), kNumScales), 0));
        pct("reverse", "Reverse", 0);                                       // chance a grain plays backwards
        addParam(boolParam("sync", "Sync", false));                         // Density in tempo divisions

        addParam(intParam("smpa", "Sample A", 0, kMaxSamples - 1, 0));
        addParam(intParam("smpb", "Sample B", 0, kMaxSamples - 1, 1));
        pct("blend", "Blend", 0);                                           // chance a grain comes from B
        addParam(intParam("root", "Root Key", 24, 96, 60));
        addParam(intParam("tunea", "Tune A", -24, 24, 0, "st"));
        addParam(intParam("tuneb", "Tune B", -24, 24, 0, "st"));
        pct("low", "Low", 100);                                             // layer levels
        pct("body", "Body", 100);
        pct("air", "Air", 100);
        pct("layerspray", "Layer Spray", 0);                                // each grain its own band mix
        addParam(logParam("splitlo", "Split Lo", 60.0f, 1000.0f, 250.0f, "Hz", 0));
        addParam(logParam("splithi", "Split Hi", 1000.0f, 12000.0f, 3500.0f, "Hz", 0));

        pct("sides", "Sides", 70);                                          // how much of a grain is fade
        bip("tilt", "Tilt", 0);                                             // swell <-> pluck
        pct("curve", "Curve", 50);                                          // soft <-> sharp fades
        addParam(choiceParam("vmode", "Voice Mode", { "Poly", "Mono", "Legato", "Drone" }, 0));
        addParam(floatParam("glide", "Glide", 0.0f, 2000.0f, 0.0f, "ms", 0, 0.4f));
        addParam(intParam("bend", "Bend Range", 0, 24, 2, "st"));
        pct("keytrack", "Key Track", 100);                                  // how much the key sets the pitch
        bip("keypos", "Key Pos", 0);                                        // how much the key moves the position
        pct("velocity", "Velocity", 60);                                    // velocity -> level
        addParam(floatParam("fine", "Fine", -100.0f, 100.0f, 0.0f, "ct", 0));
        ms("atk", "Attack", 1.0f, 10000.0f, 40.0f);
        ms("dec", "Decay", 1.0f, 10000.0f, 800.0f);
        pct("sus", "Sustain", 100);
        ms("rel", "Release", 1.0f, 15000.0f, 2200.0f);

        for (int l = 0; l < 2; ++l)
        {
            const char* ids[6][2] = { { "l1rate", "l2rate" }, { "l1shape", "l2shape" }, { "l1fade", "l2fade" }, { "l1phase", "l2phase" },
                                      { "l1sync", "l2sync" }, { "l1retrig", "l2retrig" } };
            const char* nm[6][2] = { { "LFO 1 Rate", "LFO 2 Rate" }, { "LFO 1 Shape", "LFO 2 Shape" }, { "LFO 1 Fade", "LFO 2 Fade" },
                                     { "LFO 1 Phase", "LFO 2 Phase" }, { "LFO 1 Sync", "LFO 2 Sync" }, { "LFO 1 Retrig", "LFO 2 Retrig" } };
            addParam(logParam(ids[0][l], nm[0][l], 0.01f, 20.0f, l == 0 ? 0.3f : 2.0f, "Hz", 2));
            addParam(choiceParam(ids[1][l], nm[1][l], choices(lfoShapeNames(), kNumLfoShapes), l == 0 ? kLfoSine : kLfoSmooth));
            addParam(floatParam(ids[2][l], nm[2][l], 0.0f, 5000.0f, 0.0f, "ms", 0, 0.4f));
            addParam(floatParam(ids[3][l], nm[3][l], 0.0f, 360.0f, 0.0f, "deg", 0));
            addParam(boolParam(ids[4][l], nm[4][l], false));
            addParam(boolParam(ids[5][l], nm[5][l], false));
        }
        ms("matk", "Mod Attack", 1.0f, 10000.0f, 500.0f);
        ms("mdec", "Mod Decay", 1.0f, 10000.0f, 1500.0f);
        pct("msus", "Mod Sustain", 40);
        ms("mrel", "Mod Release", 1.0f, 15000.0f, 2000.0f);
        for (int s = 0; s < kNumModSlots; ++s)
        {
            char id[16], nm[16];
            std::snprintf(id, sizeof id, "m%dsrc", s + 1); std::snprintf(nm, sizeof nm, "Mod %d Src", s + 1);
            addParam(choiceParam(id, nm, choices(modSrcNames(), kNumSrc), 0));
            std::snprintf(id, sizeof id, "m%ddst", s + 1); std::snprintf(nm, sizeof nm, "Mod %d Dest", s + 1);
            addParam(choiceParam(id, nm, choices(modDstNames(), kNumDst), 0));
            std::snprintf(id, sizeof id, "m%damt", s + 1); std::snprintf(nm, sizeof nm, "Mod %d Amt", s + 1);
            bip(id, nm, 0);
        }

        addParam(choiceParam("ftype", "Filter Type", { "Off", "Low Pass", "Band Pass", "High Pass" }, 1));
        addParam(logParam("cutoff", "Cutoff", 20.0f, 20000.0f, 20000.0f, "Hz", 0));
        pct("reso", "Resonance", 10);
        bip("fenv", "Filter Env", 0);                                       // mod envelope -> cutoff
        pct("fkey", "Filter Key", 0);                                       // key -> cutoff
        pct("drift", "Drift", 15);                                          // slow wide chorus
        addParam(floatParam("width", "Width", 0.0f, 200.0f, 100.0f, "%", 0));
        ms("dtime", "Delay Time", 1.0f, 2000.0f, 375.0f);
        addParam(boolParam("dsync", "Delay Sync", false));
        addParam(floatParam("dfb", "Delay Fdbk", 0.0f, 95.0f, 35.0f, "%", 0));
        pct("dtone", "Delay Tone", 55);
        pct("dmix", "Delay Mix", 0);
        addParam(boolParam("dping", "Ping Pong", true));
        pct("rsize", "Room Size", 70);
        addParam(logParam("rdecay", "Reverb Decay", 0.3f, 30.0f, 4.0f, "s", 1));
        pct("rdamp", "Damping", 45);
        pct("rmix", "Reverb Mix", 22);
        addParam(floatParam("rpre", "Pre-Delay", 0.0f, 250.0f, 20.0f, "ms", 0));

        ui(choiceParam("target", "Edit Source", { "A", "B" }, 0));
        ui(intParam("browse", "Browse", 0, 999, 0));
        for (int k = 0; k < kBrowseLines; ++k)
        {
            char id[16], nm[16];
            std::snprintf(id, sizeof id, "brl%d", k + 1); std::snprintf(nm, sizeof nm, "Line %d", k + 1);
            ui(intParam(id, nm, 0, 1, 0));
        }
        for (int k = 0; k < kBrowseLines; ++k)
        {
            char id[16], nm[16];
            std::snprintf(id, sizeof id, "brpk%d", k + 1); std::snprintf(nm, sizeof nm, "Pick %d", k + 1);
            ui(boolParam(id, nm, false));
        }
        ui(boolParam("brback", "Back", false));
        ui(intParam("brpath", "Path", 0, 1, 0));
        ui(intParam("status", "Status", 0, 1, 0));
        ui(boolParam("rescan", "Rescan", false));
        for (int c = 0; c < kWaveCols; ++c)
        {
            char id[16], nm[16];
            std::snprintf(id, sizeof id, "wv%03d", c + 1); std::snprintf(nm, sizeof nm, "Wave %03d", c + 1);
            ui(intParam(id, nm, 0, kWaveLevels - 1, 0));
        }

        // ---- touch surface (0.2.0; renamed for the 0.3.0 strip, ids kept). Strip and Ribbon are automatable, so a
        // touch performance can be recorded.
        const std::vector<std::string> dsts = choices(touchDstNames(false), kNumTouchDst);
        addParam(floatParam("touchy", "Strip", 0.0f, 1.0f, 0.5f, "", 3));            // the touch strip (0.5 = rest)
        // the ribbon and Pad Mode / Bow Release were removed in 0.3.1: kept (ids and order are permanent), not
        // automatable, not on any page, and never read
        ui(floatParam("ribbon", "Ribbon", 0.0f, 1.0f, 0.5f, "", 3));
        ui(floatParam("ribbony", "Ribbon Y", 0.0f, 1.0f, 0.5f, "", 3));              // the strip pads' dummy Y
        ui(choiceParam("padmode", "Pad Mode", { "Steer", "Bow" }, 0));
        addParam(choiceParam("pady", "Strip To", dsts, kTdPosition));                // Position: the strip IS Position
        bip("padydep", "Strip Depth", 60);
        addParam(boolParam("padspring", "Strip Spring", false));                     // Strip back to rest on lift
        addParam(floatParam("lag", "Flock Lag", 0.0f, 3000.0f, 120.0f, "ms", 0, 0.4f));   // the cloud glides after Position
        ui(logParam("bowrel", "Bow Release", 20.0f, 3000.0f, 300.0f, "ms", 1));
        ui(choiceParam("ribdst", "Ribbon To", dsts, kTdPitch));
        ui(floatParam("ribdep", "Ribbon Depth", -100.0f, 100.0f, 50.0f, "%", 0));
        ui(boolParam("ribspring", "Ribbon Spring", true));
        addParam(choiceParam("snap", "Pitch Snap", { "Off", "Semitones", "Scale" }, kSnapSemi));
        addParam(boolParam("touchplay", "Touch Play", false));                       // a held note at the Root Key
        addParam(boolParam("padon", "Touch Strip", true));                           // show / hide the pieces
        ui(boolParam("ribon", "Ribbon Strip", true));
        addParam(boolParam("orbpad", "Cloud Pad", true));
        ui(boolParam("markers", "Live Markers", true));                              // off: the plugin stops telling the host
        ui(floatParam("now", "Now", 0.0f, 1.0f, 0.25f, "", 3));
        ui(floatParam("winlo", "Win Lo", 0.0f, 1.0f, 0.2f, "", 3));
        ui(floatParam("winhi", "Win Hi", 0.0f, 1.0f, 0.3f, "", 3));
        ui(floatParam("now2", "Now 2", 0.0f, 1.0f, 0.5f, "", 3));
        ui(floatParam("mid", "Mid", 0.0f, 1.0f, 0.5f, "", 3));                        // a constant: the markers' height
        ui(choiceParam("uiopen", "Open List", { "Closed", "Strip To", "Ribbon To" }, 0));   // the pick-list showing
    }

    // ==========================================================================================================
    // Built-in programs. Sample numbers are the built-in sources in Content/Samples, in file order:
    //   0 Glass Pad  1 Dust Choir  2 Bowed Metal  3 Felt Piano  4 Tape Strings  5 Kalimba  6 Breath  7 Vinyl Room
    //   8 Bell Tree  9 Sub Drone  10 Vowels  11 Rain Glass  12 Organ Swell  13 Nylon Pluck  14 Drum Loop  15 Night Birds
    // ==========================================================================================================
    void addPrograms()
    {
        std::vector<float> def((size_t)numParams());
        for (int i = 0; i < numParams(); ++i) def[(size_t)i] = param(i).def;
        struct KV { int p; float v; };
        auto prog = [&](const char* name, std::initializer_list<KV> kv) {
            std::vector<float> v = def;
            for (const KV& x : kv) v[(size_t)x.p] = x.v;
            addProgram(name, v);
        };
        const float LFO1 = kSrcLfo1, LFO2 = kSrcLfo2, ENV = kSrcEnv, WHEEL = kSrcWheel, VEL = kSrcVel, RND = kSrcRandom;
        prog("Init", {});
        prog("Starling Pad", { { kLevel, 56 }, { kSmpA, 0 }, { kPos, 30 }, { kSize, 220 }, { kDensity, 24 }, { kSpray, 18 }, { kPanSpray, 70 },
                               { kScan, 0.12f }, { kDrift, 30 }, { kRMix, 30 }, { kRDecay, 6 },
                               { kM1Src, LFO1 }, { kM1Dst, kDstPos }, { kM1Amt, 12 }, { kM2Src, WHEEL }, { kM2Dst, kDstSpray }, { kM2Amt, 60 } });
        prog("Glass Rain", { { kLevel, 85 }, { kSmpA, 11 }, { kSize, 45 }, { kDensity, 70 }, { kSpray, 60 }, { kJitter, 90 }, { kPitchSpray, 12 },
                             { kScale, kScaleOct }, { kPanSpray, 90 }, { kGainSpray, 50 }, { kSides, 85 }, { kTilt, 40 },
                             { kRMix, 38 }, { kRSize, 85 }, { kRDecay, 7 }, { kAtk, 300 } });
        prog("Slow Tide", { { kLevel, 50 }, { kSmpA, 4 }, { kSize, 600 }, { kDensity, 9 }, { kScan, 0.25f }, { kSpray, 8 }, { kDrift, 45 },
                            { kAtk, 1200 }, { kRel, 4000 }, { kRMix, 35 }, { kRDecay, 8 }, { kWidth, 140 } });
        prog("Dust Choir", { { kLevel, 74 }, { kSmpA, 1 }, { kPos, 40 }, { kSize, 180 }, { kDensity, 30 }, { kSpray, 25 }, { kLayerSpray, 60 },
                             { kAir, 120 }, { kPanSpray, 60 }, { kAtk, 600 }, { kRMix, 30 }, { kDrift, 25 },
                             { kM1Src, LFO2 }, { kM1Dst, kDstAir }, { kM1Amt, 40 } });
        prog("Bowed Air", { { kLevel, 97 }, { kSmpA, 2 }, { kLow, 30 }, { kBody, 60 }, { kAir, 140 }, { kSize, 300 }, { kDensity, 20 },
                            { kScan, 0.1f }, { kSpray, 15 }, { kAtk, 900 }, { kRMix, 32 }, { kDrift, 35 } });
        prog("Frozen Bell", { { kLevel, 91 }, { kSmpA, 8 }, { kPos, 8 }, { kSize, 900 }, { kDensity, 7 }, { kSpray, 4 }, { kJitter, 60 },
                              { kSides, 95 }, { kRMix, 45 }, { kRDecay, 12 }, { kRSize, 95 }, { kAtk, 400 }, { kRel, 6000 } });
        prog("Tape Halo", { { kLevel, 59 }, { kSmpA, 4 }, { kPitchSpray, 12 }, { kScale, kScaleOct }, { kSize, 260 }, { kDensity, 22 }, { kDrift, 60 },
                            { kDMix, 25 }, { kDFb, 45 }, { kDSync, 1 }, { kDTime, 375 }, { kRMix, 28 }, { kSpray, 20 } });
        prog("Ghost Keys", { { kLevel, 69 }, { kSmpA, 3 }, { kPos, 12 }, { kReverse, 40 }, { kSize, 160 }, { kDensity, 26 }, { kSpray, 22 },
                             { kTilt, -30 }, { kRMix, 34 }, { kDMix, 18 }, { kCutoff, 7000 } });
        prog("Grain Bass", { { kLevel, 48 }, { kSmpA, 9 }, { kVoiceMode, kLegato }, { kGlide, 60 }, { kSize, 70 }, { kDensity, 60 }, { kSpray, 3 },
                             { kJitter, 5 }, { kPanSpray, 10 }, { kCutoff, 900 }, { kReso, 25 }, { kFEnv, 40 }, { kMSus, 20 },
                             { kRMix, 0 }, { kDrift, 0 }, { kAtk, 5 }, { kRel, 300 }, { kWidth, 60 } });
        prog("Murmur Lead", { { kLevel, 62 }, { kSmpA, 10 }, { kVoiceMode, kMono }, { kGlide, 120 }, { kSize, 90 }, { kDensity, 45 }, { kSpray, 10 },
                              { kM1Src, LFO1 }, { kM1Dst, kDstPos }, { kM1Amt, 35 }, { kL1Rate, 0.4f }, { kM2Src, WHEEL }, { kM2Dst, kDstPitchSpray },
                              { kM2Amt, 30 }, { kDMix, 20 }, { kRMix, 20 }, { kAtk, 10 }, { kRel, 600 } });
        prog("Shimmer Octaves", { { kLevel, 57 }, { kSmpA, 0 }, { kPitchSpray, 24 }, { kScale, kScaleOct }, { kSize, 320 }, { kDensity, 26 }, { kSpray, 30 },
                                  { kPanSpray, 85 }, { kRMix, 50 }, { kRDecay, 14 }, { kRSize, 100 }, { kAtk, 800 }, { kRel, 5000 } });
        prog("Reverse Bloom", { { kLevel, 82 }, { kSmpA, 12 }, { kReverse, 100 }, { kTilt, -80 }, { kSize, 500 }, { kDensity, 12 }, { kSpray, 20 },
                                { kAtk, 1500 }, { kRMix, 40 }, { kRDecay, 9 }, { kDrift, 30 } });
        prog("Particle Pluck", { { kLevel, 84 }, { kSmpA, 5 }, { kSync, 1 }, { kDensity, 30.0f }, { kSize, 110 }, { kTilt, 55 }, { kSpray, 25 },
                                 { kPitchSpray, 12 }, { kScale, kScalePenta }, { kAtk, 2 }, { kDec, 1400 }, { kSus, 20 }, { kRel, 900 },
                                 { kDMix, 30 }, { kDSync, 1 }, { kRMix, 25 } });
        prog("Drone Field", { { kLevel, 38 }, { kSmpA, 15 }, { kSmpB, 9 }, { kBlend, 45 }, { kVoiceMode, kDrone }, { kSize, 700 }, { kDensity, 10 },
                              { kScan, 0.05f }, { kSpray, 40 }, { kAtk, 3000 }, { kRel, 6000 }, { kRMix, 40 }, { kRDecay, 10 },
                              { kM1Src, LFO1 }, { kM1Dst, kDstBlend }, { kM1Amt, 30 }, { kL1Rate, 0.05f } });
        prog("Pulse Cloud", { { kLevel, 67 }, { kSmpA, 14 }, { kSync, 1 }, { kDensity, 25.0f }, { kSize, 110 }, { kScan, 1.0f }, { kSpray, 2 },
                              { kJitter, 0 }, { kKeyTrack, 0 }, { kPanSpray, 30 }, { kTilt, 30 }, { kRMix, 12 }, { kAtk, 1 }, { kRel, 400 } });
        prog("Layered Breath", { { kLevel, 74 }, { kSmpA, 6 }, { kLayerSpray, 85 }, { kLow, 60 }, { kAir, 130 }, { kSize, 240 }, { kDensity, 22 },
                                 { kSpray, 35 }, { kPanSpray, 80 }, { kAtk, 700 }, { kRMix, 30 },
                                 { kM1Src, LFO2 }, { kM1Dst, kDstBody }, { kM1Amt, 50 }, { kL2Rate, 0.7f } });
        prog("A > B Morph", { { kLevel, 57 }, { kSmpA, 0 }, { kSmpB, 1 }, { kBlend, 50 }, { kSize, 200 }, { kDensity, 24 }, { kSpray, 15 },
                              { kM1Src, LFO1 }, { kM1Dst, kDstBlend }, { kM1Amt, 50 }, { kL1Rate, 0.12f }, { kRMix, 30 }, { kAtk, 500 } });
        prog("Lo-Fi Ember", { { kLevel, 86 }, { kSmpA, 3 }, { kSmpB, 7 }, { kBlend, 30 }, { kFType, 1 }, { kCutoff, 2400 }, { kReso, 30 },
                              { kDrift, 55 }, { kSize, 120 }, { kDensity, 30 }, { kGainSpray, 40 }, { kRMix, 18 }, { kWidth, 80 } });
        prog("Nylon Haze", { { kLevel, 70 }, { kSmpA, 13 }, { kScan, 0.3f }, { kSize, 150 }, { kDensity, 28 }, { kSpray, 25 }, { kDMix, 28 },
                             { kDFb, 50 }, { kDPing, 1 }, { kRMix, 26 }, { kM1Src, VEL }, { kM1Dst, kDstSize }, { kM1Amt, -30 },
                             { kM2Src, RND }, { kM2Dst, kDstPos }, { kM2Amt, 20 } });
        prog("Wheel Freeze", { { kLevel, 65 }, { kSmpA, 2 }, { kScan, 0.5f }, { kSize, 260 }, { kDensity, 22 },
                               { kM1Src, WHEEL }, { kM1Dst, kDstScan }, { kM1Amt, -13 }, { kM2Src, ENV }, { kM2Dst, kDstCutoff }, { kM2Amt, 30 },
                               { kCutoff, 4000 }, { kRMix, 30 } });

        // ---- touch programs (0.2.0): made to be played on the screen
        // (0.3.1: no ribbon and no Bow any more; these play on the strip alone)
        const float TPLAY = 1;
        prog("Touch Glide", { { kLevel, 79 }, { kSmpA, 2 }, { kTouchPlay, TPLAY }, { kSize, 180 }, { kDensity, 45 },
                              { kSpray, 5 }, { kJitter, 20 }, { kPadY, kTdPosition }, { kLag, 40 }, { kRMix, 34 },
                              { kRDecay, 6 }, { kAtk, 30 }, { kRel, 1500 } });
        prog("Tape Scrub", { { kLevel, 76 }, { kSmpA, 14 }, { kTouchPlay, TPLAY }, { kSize, 70 }, { kDensity, 90 },
                             { kSpray, 0 }, { kJitter, 4 }, { kPanSpray, 15 }, { kLag, 0 }, { kPadY, kTdPosition },
                             { kRMix, 8 }, { kDrift, 0 }, { kAtk, 2 }, { kRel, 300 }, { kKeyTrack, 0 } });
        prog("Two Clouds", { { kLevel, 77 }, { kSmpA, 3 }, { kPadY, kTdCloud2 }, { kPadYDepth, 50 }, { kPadSpring, 0 }, { kTouchY, 0.75f },
                             { kPos, 20 }, { kSize, 220 }, { kDensity, 26 }, { kSpray, 10 },
                             { kRMix, 32 }, { kDrift, 25 }, { kAtk, 300 } });
        prog("Penta Choir", { { kLevel, 59 }, { kSmpA, 10 }, { kTouchPlay, TPLAY }, { kPadY, kTdPitch }, { kPadYDepth, 50 },
                              { kPadSpring, 0 }, { kSnap, kSnapScale }, { kScale, kScalePenta },
                              { kLag, 400 }, { kSize, 240 }, { kDensity, 26 }, { kSpray, 15 }, { kAtk, 400 }, { kRel, 2500 },
                              { kRMix, 36 }, { kRDecay, 7 }, { kDrift, 30 } });
        prog("Starling", { { kLevel, 64 }, { kSmpA, 15 }, { kSmpB, 6 }, { kBlend, 30 }, { kLag, 1600 }, { kPadY, kTdPosition },
                           { kSize, 260 }, { kDensity, 30 },
                           { kSpray, 20 }, { kPanSpray, 80 }, { kAtk, 500 }, { kRMix, 30 }, { kRDecay, 6 } });
    }

    // ==========================================================================================================
    // Audio thread
    // ==========================================================================================================
    struct Voice
    {
        bool active = false;
        bool keyDown = false;     // the key is held
        bool sustained = false;   // released while the sustain pedal was down
        bool drone = false;
        bool touch = false;       // the Touch Play note
        int note = 60;
        float vel = 1.0f;
        float rnd = 0.0f;         // per-note random value (mod source)
        float pitch = 0.0f;       // semitones relative to the root, gliding
        float pitchTarget = 0.0f;
        float scanOff = 0.0f;     // how far Scan has moved the cloud
        float nextOnset = 0.0f;   // samples to the next grain, from the start of the chunk
        float ampGain = 1.0f;     // last applied (for a steal fade)
        int age = 0;
        Rng rng;
        mpc::dsp::ADSR amp, menv;
    };

    struct BlockParams
    {
        float pos, scan, sizeSec, density, spray, jitter, panSpray, gainSpray, pitch, pitchSpray, reverse, blend;
        int scale, root, tuneA, tuneB;
        float low, body, air, layerSpray;
        float keyTrack, keyPos, velAmt, fine, bend;
        int mode;
        float glideSec;
        float lfoHz[2]; int lfoShape[2]; float lfoFade[2];
        int msrc[kNumModSlots], mdst[kNumModSlots]; float mamt[kNumModSlots];
        int ftype; float cutoff, reso, fenv, fkey;
        mm::PostFX::Settings fx;
        float level;
        bool anyMod;
        // touch surface
        int padMode, padY, ribDst, snap;
        float touchY, ribbon, padDepth, ribDepth, lagSec, bowRel;
        bool touchPlay;
    };

    void readBlockParams(const mpc::ProcessContext& ctx)
    {
        BlockParams& b = bp_;
        const double bpm = (ctx.transport.valid && ctx.transport.tempoValid && ctx.transport.bpm > 20.0) ? ctx.transport.bpm : 120.0;
        b.pos = get(kPos) * 0.01f;
        b.scan = get(kScan);
        if (std::fabs(b.scan) < 0.01f) b.scan = 0.0f;
        b.sizeSec = get(kSize) * 0.001f;
        b.density = getBool(kSync) ? (float)(bpm / 60.0 / grainDivBeats(stepOf(getNormalised(kDensity), kNumGrainDivs))) : get(kDensity);
        b.spray = get(kSpray) * 0.01f;
        b.jitter = get(kJitter) * 0.01f;
        b.panSpray = get(kPanSpray) * 0.01f;
        b.gainSpray = get(kGainSpray) * 0.01f;
        b.pitch = (float)getInt(kPitch);
        b.pitchSpray = get(kPitchSpray);
        b.scale = getInt(kScale);
        b.reverse = get(kReverse) * 0.01f;
        b.blend = get(kBlend) * 0.01f;
        b.root = getInt(kRoot);
        b.tuneA = getInt(kTuneA); b.tuneB = getInt(kTuneB);
        b.low = get(kLow) * 0.01f; b.body = get(kBody) * 0.01f; b.air = get(kAir) * 0.01f;
        b.layerSpray = get(kLayerSpray) * 0.01f;
        b.keyTrack = get(kKeyTrack) * 0.01f;
        b.keyPos = get(kKeyPos) * 0.01f;
        b.velAmt = get(kVelocity) * 0.01f;
        b.fine = get(kFine) * 0.01f;
        b.bend = (float)getInt(kBend);
        b.mode = getInt(kVoiceMode);
        b.glideSec = get(kGlide) * 0.001f;
        for (int l = 0; l < 2; ++l)
        {
            const int rate = l == 0 ? kL1Rate : kL2Rate;
            const bool sync = getBool(l == 0 ? kL1Sync : kL2Sync);
            b.lfoHz[l] = sync ? (float)(bpm / 60.0 / lfoDivBeats(stepOf(getNormalised(rate), kNumLfoDivs))) : get(rate);
            b.lfoShape[l] = getInt(l == 0 ? kL1Shape : kL2Shape);
            b.lfoFade[l] = get(l == 0 ? kL1Fade : kL2Fade) * 0.001f;
        }
        b.anyMod = false;
        for (int s = 0; s < kNumModSlots; ++s)
        {
            b.msrc[s] = getInt(kM1Src + 3 * s);
            b.mdst[s] = getInt(kM1Dst + 3 * s);
            b.mamt[s] = get(kM1Amt + 3 * s) * 0.01f;
            if (b.msrc[s] != kSrcNone && b.mdst[s] != kDstNone && b.mamt[s] != 0.0f) b.anyMod = true;
        }
        b.ftype = getInt(kFType);
        b.cutoff = get(kCutoff); b.reso = get(kReso) * 0.01f; b.fenv = get(kFEnv) * 0.01f; b.fkey = get(kFKey) * 0.01f;
        mm::PostFX::Settings& f = b.fx;
        f.drift = get(kDrift) * 0.01f;
        f.width = get(kWidth) * 0.01f;
        f.dSec = getBool(kDSync) ? (float)(delayDivBeats(stepOf(getNormalised(kDTime), kNumDelayDivs)) * 60.0 / bpm) : get(kDTime) * 0.001f;
        f.dFb = get(kDFb) * 0.01f; f.dTone = get(kDTone) * 0.01f; f.dMix = get(kDMix) * 0.01f; f.ping = getBool(kDPing);
        f.rSize = get(kRSize) * 0.01f; f.rDecay = get(kRDecay); f.rDamp = get(kRDamp) * 0.01f; f.rMix = get(kRMix) * 0.01f;
        f.rPre = get(kRPre) * 0.001f;
        b.level = kOutTrim * levelGain(get(kLevel));
        b.padMode = 0;                       // Bow was removed in 0.3.1: always plays
        b.padY = getInt(kPadY);
        b.ribDst = getInt(kRibDst);
        b.snap = getInt(kSnap);
        b.touchY = get(kTouchY);
        b.ribbon = get(kRibbon);
        b.padDepth = get(kPadYDepth) * 0.01f;
        b.ribDepth = get(kRibDepth) * 0.01f;
        b.lagSec = get(kLag) * 0.001f;
        b.bowRel = get(kBowRel) * 0.001f;
        b.touchPlay = getBool(kTouchPlay);

        win_.build(get(kSides) * 0.01f, get(kTilt) * 0.01f, get(kCurve) * 0.01f);
        const float atk = get(kAtk), dec = get(kDec), sus = get(kSus) * 0.01f, rel = get(kRel);
        const float matk = get(kMAtk), mdec = get(kMDec), msus = get(kMSus) * 0.01f, mrel = get(kMRel);
        for (Voice& v : voices_)
        {
            v.amp.set(atk, dec, sus, rel);
            v.menv.set(matk, mdec, msus, mrel);
        }
        if (b.mode != lastMode_) { allNotesOff(); lastMode_ = b.mode; }
    }

    // ----- MIDI ------------------------------------------------------------------------------------------------
    void handleMidi(const mpc::MidiEvent& e)
    {
        if (e.isNoteOn()) noteOn(e.note(), (float)e.velocity() / 127.0f);
        else if (e.isNoteOff()) noteOff(e.note());
        else if (e.isPitchBend()) bend_ = (float)e.pitchBend() / 8192.0f;
        else if (e.isAftertouch()) at_ = (float)e.data[1] / 127.0f;
        else if (e.isController())
        {
            const int cc = e.controller(), val = e.controllerValue();
            if (cc == 1) wheel_ = (float)val / 127.0f;
            else if (cc == 64)
            {
                const bool down = val >= 64;
                if (!down && sustain_)
                    for (Voice& v : voices_) if (v.active && v.sustained) { v.sustained = false; releaseVoice(v); }
                sustain_ = down;
            }
            else if (e.isAllNotesOff()) allNotesOff(true);
        }
    }

    void startVoice(Voice& v, int note, float vel, bool retrigger)
    {
        const bool fresh = !v.active;
        v.active = true; v.keyDown = true; v.sustained = false; v.touch = false;
        v.note = note; v.vel = vel;
        v.pitchTarget = (float)(note - bp_.root);
        if (fresh || bp_.mode == kPoly || bp_.mode == kDrone || bp_.glideSec < 0.001f) v.pitch = v.pitchTarget;
        v.age = ++ageCounter_;
        if (retrigger || fresh)
        {
            v.rng.seed(0x1234567u + (uint32_t)ageCounter_ * 2654435761u);
            v.rnd = v.rng.bi();
            v.scanOff = 0.0f;
            v.nextOnset = 0.0f;
            v.amp.noteOn();
            v.menv.noteOn();
        }
        for (int l = 0; l < 2; ++l)
            if (getBool(l == 0 ? kL1Retrig : kL2Retrig)) lfo_[l].retrigger(get(l == 0 ? kL1Phase : kL2Phase) / 360.0f);
    }

    void releaseVoice(Voice& v)
    {
        v.keyDown = false;
        v.amp.noteOff();
        v.menv.noteOff();
    }

    // a sounding voice is taken for a new note: its grains fade out on the fade bus
    void stealVoice(int vi)
    {
        Voice& v = voices_[vi];
        if (v.active)
        {
            for (int i = 0; i < kMaxGrains; ++i) if (pool_.g[i].on && pool_.g[i].voice == vi) pool_.g[i].voice = kFadeBus;
            fadeGain_ = std::max(fadeGain_, v.ampGain * v.amp.level());
            fadeStep_ = fadeGain_ / (0.02f * sr_);
        }
        v.active = false;
        v.amp.reset(); v.menv.reset();
    }

    void noteOn(int note, float vel)
    {
        const int mode = bp_.mode;
        if (mode == kMono || mode == kLegato)
        {
            pushHeld(note);
            Voice& v = voices_[0];
            const bool legato = mode == kLegato && v.active && v.keyDown;
            startVoice(v, note, vel, !legato);
            return;
        }
        if (mode == kDrone)
            for (Voice& v : voices_)
                if (v.active && v.drone && v.note == note && v.keyDown) { releaseVoice(v); v.drone = false; return; }
        int vi = -1;
        for (int i = 0; i < kVoices; ++i) if (!voices_[i].active) { vi = i; break; }
        if (vi < 0)
        {
            // steal: the oldest released voice, else the oldest
            int best = -1, bestAge = 0x7fffffff;
            for (int pass = 0; pass < 2 && best < 0; ++pass)
                for (int i = 0; i < kVoices; ++i)
                    if ((pass == 1 || !voices_[i].keyDown) && voices_[i].age < bestAge) { bestAge = voices_[i].age; best = i; }
            vi = best;
            stealVoice(vi);
        }
        Voice& v = voices_[vi];
        v.drone = mode == kDrone;
        startVoice(v, note, vel, true);
    }

    void noteOff(int note)
    {
        const int mode = bp_.mode;
        if (mode == kMono || mode == kLegato)
        {
            popHeld(note);
            Voice& v = voices_[0];
            if (!v.active || v.note != note) return;
            if (held_ > 0)
            {
                // back to the last key still held
                startVoice(v, heldNotes_[held_ - 1], v.vel, mode == kMono);
                return;
            }
            if (sustain_) { v.sustained = true; return; }
            releaseVoice(v);
            return;
        }
        for (Voice& v : voices_)
        {
            if (!v.active || !v.keyDown || v.note != note || v.drone || v.touch) continue;
            if (sustain_) v.sustained = true;
            else releaseVoice(v);
        }
    }

    void pushHeld(int note) { popHeld(note); if (held_ < 16) heldNotes_[held_++] = note; }
    void popHeld(int note)
    {
        for (int i = 0; i < held_; ++i)
            if (heldNotes_[i] == note) { for (int k = i; k < held_ - 1; ++k) heldNotes_[k] = heldNotes_[k + 1]; --held_; return; }
    }

    // touchToo: a MIDI All Notes Off (panic) also ends the Touch Play note (the worker then turns the key off)
    void allNotesOff(bool touchToo = false)
    {
        for (Voice& v : voices_)
        {
            if (!v.active) continue;
            if (v.touch)
            {
                if (!touchToo) continue;
                v.touch = false;
                touchKilled_.store(true, std::memory_order_relaxed);
            }
            v.drone = false; v.sustained = false; releaseVoice(v);
        }
        held_ = 0;
    }

    // Touch Play: a note at the Root Key on its own voice (never voice 0, which Mono and Legato use)
    void touchStart()
    {
        int vi = -1;
        for (int i = 1; i < kVoices; ++i) if (!voices_[i].active) { vi = i; break; }
        if (vi < 0)
        {
            int bestAge = 0x7fffffff;
            for (int i = 1; i < kVoices; ++i) if (voices_[i].age < bestAge) { bestAge = voices_[i].age; vi = i; }
            stealVoice(vi);
        }
        Voice& v = voices_[vi];
        v.drone = false;
        startVoice(v, bp_.root, 0.85f, true);
        v.touch = true;
    }

    void touchStop()
    {
        for (Voice& v : voices_)
            if (v.active && v.touch && v.keyDown) { v.touch = false; releaseVoice(v); }
    }

    // ----- one chunk (<= 32 frames) --------------------------------------------------------------------------
    void renderChunk(float* outL, float* outR, int m)
    {
        const BlockParams& b = bp_;
        const float dt = (float)m / sr_;
        float lfoV[2];
        for (int l = 0; l < 2; ++l) lfoV[l] = lfo_[l].step(b.lfoHz[l], b.lfoShape[l], dt, b.lfoFade[l]);

        // ---- the touch surface: the Strip and Flock Lag (the ribbon and Bow were removed in 0.3.1)
        // Strip To = Position: the skin binds the strip to Position itself, so Strip is not read (it may hold an old
        // value).
        TouchOut to;
        if (b.padY != kTdPosition) applyTouch(to, b.padY, b.touchY, b.padDepth, b.snap, b.scale);
        const float rawPos = clampv(b.pos + to.pos, 0.0f, 1.0f);
        const float basePos = motion_.follow(rawPos, b.lagSec, dt);
        const float bowOpen = motion_.bowStep(rawPos, b.bowRel, dt);
        share2_ = to.cloud2 ? to.share2 : 0.0f;
        pos2_ = to.cloud2 ? motion_.follow2(to.pos2, b.lagSec, dt) : 0.5f;
        float shownPos = basePos, shownSpray = clampv(b.spray + to.spray, 0.0f, 1.0f), shownTravel = b.sizeSec;

        for (int k = 0; k <= kFadeBus; ++k) { std::memset(vl_[k], 0, sizeof(float) * (size_t)m); std::memset(vr_[k], 0, sizeof(float) * (size_t)m); }

        // ---- per voice: modulation, then new grains
        float globalCut = 0.0f, globalDrift = 0.0f, lastEnv = 0.0f, lastKey = 0.0f;
        int newest = -1, newestAge = -1;
        for (int vi = 0; vi < kVoices; ++vi)
        {
            Voice& v = voices_[vi];
            if (!v.active) continue;
            float env = 0.0f;
            for (int i = 0; i < m; ++i) env = v.menv.process();
            float d[kNumDst] = {0};
            if (b.anyMod)
            {
                float src[kNumSrc];
                src[kSrcNone] = 0.0f; src[kSrcLfo1] = lfoV[0]; src[kSrcLfo2] = lfoV[1]; src[kSrcEnv] = env; src[kSrcVel] = v.vel;
                src[kSrcWheel] = wheel_; src[kSrcAT] = at_; src[kSrcKey] = clampv((float)(v.note - 60) / 48.0f, -1.0f, 1.0f);
                src[kSrcRandom] = v.rnd;
                for (int s = 0; s < kNumModSlots; ++s) d[b.mdst[s]] += b.mamt[s] * src[clampv(b.msrc[s], 0, kNumSrc - 1)];
            }
            d[kDstSize] += to.size; d[kDstDensity] += to.density; d[kDstSpray] += to.spray;
            d[kDstPitchSpray] += to.pitchSpray; d[kDstCutoff] += to.cutoff; d[kDstBlend] += to.blend;
            d[kDstReverse] += to.reverse; d[kDstAir] += to.tone; d[kDstLow] -= to.tone; d[kDstLevel] += to.level;
            if (v.age > newestAge) { newestAge = v.age; newest = vi; globalCut = d[kDstCutoff]; globalDrift = d[kDstDrift]; lastEnv = env; lastKey = (float)(v.note - 60); }

            // glide (mono / legato)
            if (b.glideSec > 0.001f) v.pitch += (v.pitchTarget - v.pitch) * (1.0f - std::exp(-dt / b.glideSec));
            else v.pitch = v.pitchTarget;

            CloudParams cp;
            const float keyRel = (float)(v.note - b.root);
            float pos = basePos + d[kDstPos] * 0.5f + b.keyPos * keyRel / 48.0f;
            const float scan = b.scan + d[kDstScan] * 4.0f + to.scan;
            const SourceData* sa = slot_[0].cur;
            const float frames = sa != nullptr && sa->frames > 0 ? (float)sa->frames / sa->rate : 1.0f;
            v.scanOff += scan * dt / std::max(0.05f, frames);
            if (v.scanOff != 0.0f) { pos += v.scanOff; pos -= std::floor(pos); v.scanOff -= std::floor(v.scanOff); }
            else pos = clampv(pos, 0.0f, 1.0f);
            cp.pos = pos;
            cp.sizeSec = clampv(b.sizeSec * std::exp2(d[kDstSize] * 3.0f), 0.004f, 4.0f);
            cp.density = clampv(b.density * std::exp2(d[kDstDensity] * 4.0f), 0.1f, 400.0f);
            cp.spray = clampv(b.spray + d[kDstSpray], 0.0f, 1.0f);
            cp.jitter = b.jitter;
            cp.pitch = v.pitch * b.keyTrack + b.pitch + b.fine + bend_ * b.bend + d[kDstPitch] * 24.0f + to.pitch;
            cp.pitchSpray = clampv(b.pitchSpray + d[kDstPitchSpray] * 24.0f, 0.0f, 36.0f);
            cp.scale = b.scale;
            cp.reverse = clampv(b.reverse + d[kDstReverse], 0.0f, 1.0f);
            cp.panSpray = clampv(b.panSpray + d[kDstPanSpray], 0.0f, 1.0f);
            cp.gainSpray = b.gainSpray;
            cp.gain = 0.55f;
            const float blend = clampv(b.blend + d[kDstBlend], 0.0f, 1.0f);
            const float low = clampv(b.low + d[kDstLow], 0.0f, 1.5f), body = clampv(b.body + d[kDstBody], 0.0f, 1.5f),
                        air = clampv(b.air + d[kDstAir], 0.0f, 1.5f);

            if (vi == newest)
            {
                shownPos = cp.pos;
                shownSpray = cp.spray;
                shownTravel = cp.sizeSec * semisToRatio(clampv(cp.pitch, -48.0f, 48.0f));
            }

            // voice level: velocity, Level mod; ramped per sample below
            const float velGain = 1.0f - b.velAmt * (1.0f - v.vel);
            vgain_[vi] = std::max(0.0f, velGain * (1.0f + d[kDstLevel]));

            // new grains in this chunk (only while the voice can still be heard)
            if (v.amp.isActive())
            {
                while (v.nextOnset < (float)m)
                {
                    spawn(vi, v, cp, (int)v.nextOnset, blend, low, body, air, b.layerSpray, b.tuneA, b.tuneB);
                    v.nextOnset += nextInterval(cp, v.rng, sr_);
                }
                v.nextOnset -= (float)m;
            }
        }

        // ---- where the cloud reads, for the markers over the waveform (the worker shows them)
        {
            const SourceData* sa = slot_[getInt(kTarget)].cur;
            const float secs = sa != nullptr && sa->frames > 0 ? (float)sa->frames / sa->rate : 1.0f;
            const float half = shownSpray * std::sqrt(shownSpray) * 0.5f;
            nowA_.store(shownPos, std::memory_order_relaxed);
            loA_.store(clampv(shownPos - half, 0.0f, 1.0f), std::memory_order_relaxed);
            hiA_.store(clampv(shownPos + half + shownTravel / std::max(0.05f, secs), 0.0f, 1.0f), std::memory_order_relaxed);
            now2A_.store(pos2_, std::memory_order_relaxed);
        }

        // ---- grains
        for (int i = 0; i < kMaxGrains; ++i)
        {
            Grain& g = pool_.g[i];
            if (!g.on) continue;
            renderSampleGrain(g, win_, vl_[g.voice], vr_[g.voice], m);
            if (!g.on) --pool_.active;
        }

        // ---- voices x envelopes
        float mixL[kChunk], mixR[kChunk];
        std::memset(mixL, 0, sizeof mixL); std::memset(mixR, 0, sizeof mixR);
        for (int vi = 0; vi < kVoices; ++vi)
        {
            Voice& v = voices_[vi];
            if (!v.active) continue;
            const float g0 = v.ampGain, g1 = vgain_[vi], gs = (g1 - g0) / (float)m;
            for (int i = 0; i < m; ++i)
            {
                const float e = v.amp.process() * (g0 + gs * (float)(i + 1));
                mixL[i] += vl_[vi][i] * e;
                mixR[i] += vr_[vi][i] * e;
            }
            v.ampGain = g1;
            if (!v.amp.isActive())
            {
                v.active = false;
                for (int i = 0; i < kMaxGrains; ++i) if (pool_.g[i].on && pool_.g[i].voice == vi) { pool_.g[i].on = false; --pool_.active; }
            }
        }
        if (fadeGain_ > 0.0f)
        {
            for (int i = 0; i < m; ++i)
            {
                fadeGain_ = std::max(0.0f, fadeGain_ - fadeStep_);
                mixL[i] += vl_[kFadeBus][i] * fadeGain_;
                mixR[i] += vr_[kFadeBus][i] * fadeGain_;
            }
            if (fadeGain_ <= 0.0f)
                for (int i = 0; i < kMaxGrains; ++i) if (pool_.g[i].on && pool_.g[i].voice == kFadeBus) { pool_.g[i].on = false; --pool_.active; }
        }
        else
            for (int i = 0; i < kMaxGrains; ++i) if (pool_.g[i].on && pool_.g[i].voice == kFadeBus) { pool_.g[i].on = false; --pool_.active; }

        // ---- Bow: the cloud sounds only while Position moves (the space after it rings on)
        {
            const float g1 = b.padMode == 1 ? bowOpen : 1.0f, g0 = bowGain_;
            if (g0 != 1.0f || g1 != 1.0f)
            {
                const float gs = (g1 - g0) / (float)m;
                for (int i = 0; i < m; ++i) { const float g = g0 + gs * (float)(i + 1); mixL[i] *= g; mixR[i] *= g; }
            }
            bowGain_ = g1;
        }

        // ---- after the cloud
        float hz = b.cutoff * std::exp2(globalCut * 6.0f + b.fenv * lastEnv * 6.0f + b.fkey * lastKey / 12.0f);
        (void)newest;
        post_.filter.set(b.ftype, hz, b.reso);
        mm::PostFX::Settings fs = b.fx;
        fs.drift = clampv(fs.drift + globalDrift, 0.0f, 1.0f);
        post_.process(mixL, mixR, m, fs);

        const float lg = b.level, ls = (lg - levelSm_) / (float)m;
        for (int i = 0; i < m; ++i)
        {
            levelSm_ += ls;
            const float l = softClip(dc_.tick(0, mixL[i] * levelSm_));
            const float r = softClip(dc_.tick(1, mixR[i] * levelSm_));
            if (outR) { outL[i] = l; outR[i] = r; }
            else outL[i] = 0.5f * (l + r);
        }
        levelSm_ = lg;
    }

    void spawn(int vi, Voice& v, const CloudParams& cp, int delay, float blend, float low, float body, float air, float layerSpray,
               int tuneA, int tuneB)
    {
        const bool wantB = v.rng.uni() < blend;
        const SourceData* s = wantB ? slot_[1].cur : slot_[0].cur;
        bool isB = wantB;
        if (s == nullptr || s->frames < 256) { s = wantB ? slot_[0].cur : slot_[1].cur; isB = !wantB; }
        if (s == nullptr || s->frames < 256) return;
        const float st = clampv(cp.pitch + (float)(isB ? tuneB : tuneA) + sprayPitch(cp, v.rng), -48.0f, 48.0f);
        const float inc = semisToRatio(st) * s->rate / sr_;
        const bool rev = v.rng.uni() < cp.reverse;
        float len = std::max(64.0f, cp.sizeSec * sr_);
        float travel = inc * len;
        const float maxTravel = (float)s->frames - 4.0f;
        if (travel > maxTravel) { len = maxTravel / inc; travel = maxTravel; }
        if (len < 32.0f) return;
        const float frames = (float)s->frames;
        const float sprayW = cp.spray * std::sqrt(cp.spray) * 0.5f * frames;
        const float at = (share2_ > 0.0f && v.rng.uni() < share2_) ? pos2_ : cp.pos;   // Cloud 2 takes its share
        float start = at * (frames - 1.0f) + sprayW * v.rng.bi();
        if (!rev) start = clampv(start, 1.0f, frames - 2.0f - travel);
        else start = clampv(start, 1.0f + travel, frames - 2.0f);
        Grain* g = pool_.alloc();
        if (g == nullptr) return;
        g->src = s; g->voice = vi; g->delay = delay;
        g->idx = (int32_t)start; g->frac = start - (float)g->idx;
        g->inc = rev ? -inc : inc;
        g->ph = 0.0f; g->phInc = 1.0f / len;
        float gl, gr;
        panGains(cp.pan + cp.panSpray * v.rng.bi(), gl, gr);
        float gain = cp.gain * s->autoGain * overlapNorm(cp, win_) * (1.0f - cp.gainSpray * v.rng.uni());
        float gL = low, gB = body, gA = air;
        if (layerSpray > 0.0f)
        {
            gL *= 1.0f - layerSpray * v.rng.uni();
            gB *= 1.0f - layerSpray * v.rng.uni();
            gA *= 1.0f - layerSpray * v.rng.uni();
        }
        g->cF = gB; g->cL = gL - gB; g->cA = gA - gB;
        g->bands = std::fabs(g->cL) > 1e-3f || std::fabs(g->cA) > 1e-3f;
        if (!g->bands) gain *= gB;
        g->gl = gl * gain; g->gr = gr * gain;
    }

    // ==========================================================================================================
    // Worker thread
    // ==========================================================================================================
    void workerLoop()
    {
#if defined(__linux__)
        setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 10);
#endif
        std::unique_lock<std::mutex> lk(wm_);
        while (!quit_)
        {
            wcv_.wait_for(lk, std::chrono::milliseconds(30));
            if (quit_) break;
            lk.unlock();
            workerTick();
            lk.lock();
        }
    }

    bool takeKey(int p)
    {
        if (!getBool(p)) return false;
        set(p, 0.0f);
        notifyHostParameterChanged(p);
        return true;
    }

    int splitKey() const { return (int)std::lround(get(kSplitLo)) * 100000 + (int)std::lround(get(kSplitHi)); }

    void workerTick()
    {
        const int64_t t = nowMs();
        slot_[0].collect();
        slot_[1].collect();

        // ---- a project named its samples: find them again (path first, then name)
        if (haveWant_.exchange(false))
        {
            for (int k = 0; k < 2; ++k)
            {
                std::string path, name;
                { std::lock_guard<std::mutex> lk(txt_); path = wantPath_[k]; name = wantName_[k]; }
                if (path.empty() && name.empty()) continue;
                int idx = findSample(path, name);
                if (idx < 0) { rescan(); idx = findSample(path, name); }
                const int p = k == 0 ? kSmpA : kSmpB;
                if (idx >= 0)
                {
                    if (idx != getInt(p)) { set(p, (float)idx); notifyHostParameterChanged(p); }
                    std::string cur;
                    { std::lock_guard<std::mutex> lk(txt_); cur = curPath_[k]; }
                    if (cur != samples_[(size_t)idx].path) loadIndex(k, idx, true);
                    lastSmp_[k] = idx; pend_[k] = -1;
                }
                else setStatus("Missing: " + name);
            }
        }

        // ---- keys
        if (takeKey(kRescan)) { rescan(); setStatus("Found " + std::to_string(sampleCount()) + " samples"); openFolder(brDir_, "", true); }
        browserTick();

        // ---- Sample A / B moved (knob, program, automation): load once the value has settled
        for (int k = 0; k < 2; ++k)
        {
            const int sp = getInt(k == 0 ? kSmpA : kSmpB);
            if (sp == lastSmp_[k]) { pend_[k] = -1; continue; }
            if (sp != pend_[k]) { pend_[k] = sp; pendSince_[k] = t; continue; }
            if (t - pendSince_[k] < 120) continue;
            lastSmp_[k] = sp; pend_[k] = -1;
            if (!loadIndex(k, sp, true)) setStatus(sp >= sampleCount() ? "No sample in that slot" : "Cannot read that sample");
        }

        // ---- Split Lo / Hi: split both sources again (after the knob rests)
        const int sk = splitKey();
        if (sk != lastSplit_)
        {
            if (sk != pendSplit_) { pendSplit_ = sk; pendSplitSince_ = t; }
            else if (t - pendSplitSince_ >= 400)
            {
                lastSplit_ = sk; pendSplit_ = -1;
                for (int k = 0; k < 2; ++k) resplit(k);
            }
        }

        // ---- the source the hero shows
        const int tg = getInt(kTarget);
        if (tg != lastTarget_) { lastTarget_ = tg; waveDirty_ = true; statusForTarget(true); }
        waveTick(true);
        touchTick();
    }

    // ----- touch surface: the markers (about 16 a second, only when they moved) and the Touch Play key ---------
    void touchTick()
    {
        if (touchKilled_.exchange(false) && getBool(kTouchPlay)) { set(kTouchPlay, 0.0f); notifyHostParameterChanged(kTouchPlay); }
        if (std::fabs(get(kMid) - 0.5f) > 1e-4f) { set(kMid, 0.5f); notifyHostParameterChanged(kMid); }
        // pick-lists (drawn by the skin while Open List says which): close one once its choice changed, and after a
        // load (reset() asks). The list's own Done key and a touch outside it close it too.
        {
            const int open = getInt(kOpenList);
            const bool forced = closeLists_.exchange(false);
            const int dst = open == 1 ? kPadY : kRibDst;
            if (open != 0 && (forced || (open == listSeen_ && getInt(dst) != listValue_)))
            {
                set(kOpenList, 0.0f);
                notifyHostParameterChanged(kOpenList);
                listSeen_ = 0;
            }
            else if (open != listSeen_)
            {
                listSeen_ = open;
                if (open > 0) listValue_ = getInt(dst);
            }
        }
        if (++markerTick_ % 2 != 0 || !getBool(kMarkers)) return;
        const float v[4] = { nowA_.load(std::memory_order_relaxed), loA_.load(std::memory_order_relaxed),
                             hiA_.load(std::memory_order_relaxed), now2A_.load(std::memory_order_relaxed) };
        const int p[4] = { kNow, kWinLo, kWinHi, kNow2 };
        for (int k = 0; k < 4; ++k)
            if (std::fabs(get(p[k]) - v[k]) > 0.003f) { set(p[k], v[k]); notifyHostParameterChanged(p[k]); }
    }

    int sampleCount() { std::lock_guard<std::mutex> lk(txt_); return (int)samples_.size(); }

    void setStatus(const std::string& s)
    {
        { std::lock_guard<std::mutex> lk(txt_); status_ = fitText(s, 40); }
        notifyHostParameterChanged(kStatus);
    }

    void statusForTarget(bool notify)
    {
        const int k = getInt(kTarget);
        const SourceData* s = slot_[k].published();
        char b[96];
        if (s == nullptr || s->frames <= 0) std::snprintf(b, sizeof b, "%s: no sample", k == 0 ? "A" : "B");
        else std::snprintf(b, sizeof b, "%s: %s   %.2f s  %s  %.1f kHz", k == 0 ? "A" : "B", fitText(s->name, 22).c_str(),
                           (double)s->seconds(), s->ch == 2 ? "stereo" : "mono", (double)s->rate * 0.001);
        { std::lock_guard<std::mutex> lk(txt_); status_ = b; }
        if (notify) notifyHostParameterChanged(kStatus);
    }

    void rescan()
    {
        std::vector<SampleEntry> list = scanSamples(pluginDir_);
        std::lock_guard<std::mutex> lk(txt_);
        samples_ = list;
    }

    int findSample(const std::string& path, const std::string& name)
    {
        std::lock_guard<std::mutex> lk(txt_);
        for (size_t i = 0; i < samples_.size(); ++i) if (!path.empty() && samples_[i].path == path) return (int)i;
        for (size_t i = 0; i < samples_.size(); ++i) if (!name.empty() && samples_[i].name == name) return (int)i;
        return -1;
    }

    void publish(int k, std::unique_ptr<SourceData> s)
    {
        {
            std::lock_guard<std::mutex> lk(txt_);
            curPath_[k] = s->path; curName_[k] = s->name;
        }
        slot_[k].publish(std::move(s));
        if (k == getInt(kTarget)) { waveDirty_ = true; statusForTarget(host_ != nullptr); }
    }

    bool loadIndex(int k, int idx, bool notify)
    {
        SampleEntry e;
        {
            std::lock_guard<std::mutex> lk(txt_);
            if (idx < 0 || idx >= (int)samples_.size()) return false;
            e = samples_[(size_t)idx];
        }
        std::string err;
        std::unique_ptr<SourceData> s = loadSource(e.path, e.name, get(kSplitLo), get(kSplitHi), err);
        if (!s) { if (notify) setStatus(err + ": " + e.name); return false; }
        s->factory = e.factory;
        publish(k, std::move(s));
        return true;
    }

    void resplit(int k)
    {
        const SourceData* cur = slot_[k].published();
        if (cur == nullptr || cur->path.empty()) return;
        std::string err;
        std::unique_ptr<SourceData> s = loadSource(cur->path, cur->name, get(kSplitLo), get(kSplitHi), err);
        if (s) { s->factory = cur->factory; publish(k, std::move(s)); }
    }

    // no Content folder (or nothing readable): a soft chord made here, so the plugin still sounds
    void publishFallback(int k)
    {
        const float rate = 44100.0f;
        const int n = (int)(3.0f * rate);
        std::vector<std::vector<float>> ch(2, std::vector<float>((size_t)n));
        const float f[4] = { 261.63f, 329.63f, 392.0f, 523.25f };
        for (int i = 0; i < n; ++i)
        {
            const float t = (float)i / rate;
            float a = 0.0f, b = 0.0f;
            for (int h = 0; h < 4; ++h)
            {
                a += std::sin(kTwoPi * f[h] * t * (1.0f + 0.002f * (float)h)) / (float)(h + 1);
                b += std::sin(kTwoPi * f[h] * t * (1.0f - 0.002f * (float)h)) / (float)(h + 1);
            }
            ch[0][(size_t)i] = a; ch[1][(size_t)i] = b;
        }
        publish(k, makeSource(ch, rate, get(kSplitLo), get(kSplitHi), "Built-in Chord", ""));
    }

    // ----- LOAD page browser -----------------------------------------------------------------------------------
    void setCursor(int c)
    {
        const int n = (int)brList_.size();
        brCursor_ = clampv(c, 0, n > 0 ? n - 1 : 0);
        const int v = n <= 1 ? 0 : (int)std::lround((double)brCursor_ * 999.0 / (double)(n - 1));
        lastBrPos_ = v;
        if (getInt(kBrowse) != v) set(kBrowse, (float)v);
    }

    void openFolder(const std::string& dir, const std::string& select, bool notify)
    {
        brDir_ = dir;
        brList_ = dir.empty() ? browsePlaces(pluginDir_) : browseFolder(dir);
        int c = 0;
        for (size_t i = 0; i < brList_.size(); ++i) if (brList_[i].path == select) c = (int)i;
        setCursor(c);
        browserText(notify);
        if (notify) notifyHostParameterChanged(kBrowse);
    }

    void browserText(bool notify)
    {
        {
            std::lock_guard<std::mutex> lk(txt_);
            const int n = (int)brList_.size();
            for (int k = 0; k < kBrowseLines; ++k)
            {
                const int i = brCursor_ + k - kBrowseLines / 2;
                if (i < 0 || i >= n) brLines_[k].clear();
                else brLines_[k] = brList_[(size_t)i].dir ? "[ " + fitText(brList_[(size_t)i].name, 34) + " ]" : fitText(brList_[(size_t)i].name, 38);
            }
            if (n == 0) brLines_[kBrowseLines / 2] = brDir_.empty() ? "(no drives found)" : "(no folders or WAV files here)";
            char b[48];
            std::snprintf(b, sizeof b, "%d / %d", n > 0 ? brCursor_ + 1 : 0, n);
            brPosText_ = b;
            brPathText_ = brDir_.empty() ? std::string("Places") : fitText(brDir_, 48);
        }
        if (!notify) return;
        for (int k = 0; k < kBrowseLines; ++k) notifyHostParameterChanged(kBrL1 + k);
        notifyHostParameterChanged(kBrPath);
    }

    void browserOpen()
    {
        if (brCursor_ < 0 || brCursor_ >= (int)brList_.size()) return;
        const BrowseEntry e = brList_[(size_t)brCursor_];
        if (e.dir) openFolder(e.path, "", true);
        else importFile(e.path);
    }

    void browserBack()
    {
        if (brDir_.empty()) return;
        const std::string from = brDir_;
        for (const BrowseEntry& pl : browsePlaces(pluginDir_)) if (pl.path == from) { openFolder("", from, true); return; }
        const size_t k = from.find_last_of('/');
        openFolder(k == std::string::npos || k == 0 ? std::string() : from.substr(0, k), from, true);
    }

    void browserTick()
    {
        if (takeKey(kBrBack)) browserBack();
        for (int k = 0; k < kBrowseLines; ++k)
            if (takeKey(kBrPk1 + k))
            {
                // touching a line: the middle one opens / loads, any other moves the cursor there
                if (k == kBrowseLines / 2) browserOpen();
                else
                {
                    const int c = brCursor_ + k - kBrowseLines / 2;
                    if (c >= 0 && c < (int)brList_.size()) { setCursor(c); notifyHostParameterChanged(kBrowse); browserText(true); }
                }
            }
        const int v = getInt(kBrowse);
        if (v != lastBrPos_)
        {
            lastBrPos_ = v;
            const int n = (int)brList_.size();
            brCursor_ = n <= 1 ? 0 : clampv((int)std::lround((double)v * (double)(n - 1) / 999.0), 0, n - 1);
            browserText(true);
        }
    }

    // A WAV from anywhere: into the Edit Source slot. Files outside the sample folders are copied into
    // "Murmur Samples" so the project can find them again.
    void importFile(const std::string& path)
    {
        const int k = getInt(kTarget);
        const int p = k == 0 ? kSmpA : kSmpB;
        const std::string nm = stem(path);
        int idx = findSample(path, "");
        if (idx < 0) { rescan(); idx = findSample(path, ""); }
        if (idx >= 0)
        {
            setStatus("Loading " + nm);
            if (loadIndex(k, idx, true)) { set(p, (float)idx); lastSmp_[k] = idx; pend_[k] = -1; notifyHostParameterChanged(p); }
            return;
        }
        setStatus("Loading " + nm);
        std::string err;
        std::unique_ptr<SourceData> s = loadSource(path, nm, get(kSplitLo), get(kSplitHi), err);
        if (!s) { setStatus(err + ": " + nm); return; }
        std::string dest;
        bool saved = false;
        if (makeDir(userDir_))
        {
            for (int i = 1; i < 200; ++i)
            {
                dest = userDir_ + "/" + (i == 1 ? nm : nm + " " + std::to_string(i)) + ".wav";
                if (!fileExists(dest)) break;
            }
            saved = writeWav16(dest, *s);
        }
        if (saved)
        {
            s->path = dest; s->name = stem(dest);
            rescan();
            idx = findSample(dest, "");
        }
        const float secs = s->seconds();
        publish(k, std::move(s));
        if (idx >= 0) { set(p, (float)idx); lastSmp_[k] = idx; pend_[k] = -1; notifyHostParameterChanged(p); }
        char b[96];
        std::snprintf(b, sizeof b, "%s %.1f s%s", fitText(nm, 20).c_str(), (double)secs, saved ? " (copied to Murmur Samples)" : " (not saved)");
        setStatus(b);
    }

    // ----- waveform: the Edit Source, as 160 columns; a few columns per tick (bursts disturb the MPC's audio) ----
    void waveTick(bool notify)
    {
        if (waveDirty_)
        {
            overview(slot_[getInt(kTarget)].published(), kWaveCols, kWaveLevels, wvTarget_);
            waveDirty_ = false;
        }
        int budget = notify ? 24 : kWaveCols;
        for (int c = 0; c < kWaveCols && budget > 0; ++c)
        {
            const int col = (wvNext_ + c) % kWaveCols;
            if (getInt(kWv001 + col) == wvTarget_[col]) continue;
            set(kWv001 + col, (float)wvTarget_[col]);
            if (notify) notifyHostParameterChanged(kWv001 + col);
            if (--budget == 0) wvNext_ = (col + 1) % kWaveCols;
        }
    }

    // ==========================================================================================================
    // state
    // ==========================================================================================================
    float sr_ = 44100.0f;
    BlockParams bp_{};
    Voice voices_[kVoices];
    float vgain_[kVoices] = {0};
    float vl_[kVoices + 1][kChunk], vr_[kVoices + 1][kChunk];
    float fadeGain_ = 0.0f, fadeStep_ = 0.0f;
    int ageCounter_ = 0;
    int heldNotes_[16] = {0};
    int held_ = 0;
    bool sustain_ = false;
    float wheel_ = 0.0f, at_ = 0.0f, bend_ = 0.0f;
    int lastMode_ = 0;
    float levelSm_ = 0.5f;
    Lfo lfo_[2];
    GrainPool pool_;
    Window win_;
    PostFX post_;
    DCBlock dc_;
    SourceSlot slot_[2];
    std::atomic<int> grainsShown_{0};
    TouchMotion motion_;
    float bowGain_ = 1.0f;
    float share2_ = 0.0f, pos2_ = 0.5f;
    bool touchOn_ = false;
    std::atomic<bool> touchKilled_{false};
    std::atomic<float> nowA_{0.25f}, loA_{0.2f}, hiA_{0.3f}, now2A_{0.5f};
    int markerTick_ = 0;
    int listSeen_ = 0, listValue_ = 0;                  // the pick-list the worker last saw open, and its value then
    std::atomic<bool> closeLists_{true};

    // worker
    std::string pluginDir_, userDir_;
    std::thread worker_;
    std::mutex wm_;
    std::condition_variable wcv_;
    bool quit_ = false;
    int lastSmp_[2] = {-1, -1}, pend_[2] = {-1, -1};
    int64_t pendSince_[2] = {0, 0};
    int lastSplit_ = 0, pendSplit_ = -1;
    int64_t pendSplitSince_ = 0;
    int lastTarget_ = 0;
    std::atomic<bool> haveWant_{false};
    std::vector<BrowseEntry> brList_;
    std::string brDir_;
    int brCursor_ = 0, lastBrPos_ = -1;
    bool waveDirty_ = true;
    int wvTarget_[kWaveCols] = {0};
    int wvNext_ = 0;

    // shared with the UI thread (formatValue, state) under txt_
    std::mutex txt_;
    std::vector<SampleEntry> samples_;
    std::string curPath_[2], curName_[2], wantPath_[2], wantName_[2];
    std::string status_, brLines_[kBrowseLines], brPosText_, brPathText_;
};

GC_PLUGIN_ENTRY(Murmur)
