// mm/files.h - finding, reading and writing samples on the MPC's drives (worker thread only, never process()).
//
// SPDX-License-Identifier: MIT
//
// The sample list Murmur's Sample A / Sample B knobs step through:
//   1. the built-in sources in <plugin folder>/Content/Samples (their order never changes, so programs can name them
//      by number; a leading "NN " in the file name sets the order and is not shown),
//   2. "Murmur Samples" at the top of the drive the plugin is installed on,
//   3. "Murmur Samples" at the top of every other drive (/media/*).
// The LOAD page browses all drives for any WAV; a file from outside those folders is copied into "Murmur Samples"
// (16-bit, as Murmur holds it) so the project can always find it again.
#ifndef MM_FILES_H
#define MM_FILES_H

#include "common.h"
#include "source.h"
#include "mpc_resources.h"
#include "dsp/wav.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
  #include <direct.h>
#else
  #include <dirent.h>
  #include <sys/stat.h>
  #include <sys/types.h>
#endif

namespace mm {

constexpr int kMaxSamples = 256;
constexpr const char* kUserFolder = "Murmur Samples";

struct SampleEntry
{
    std::string name, path;
    bool factory = false;
    bool operator==(const SampleEntry& o) const { return name == o.name && path == o.path && factory == o.factory; }
};

struct DirEntry
{
    std::string name;
    bool dir = false;
};

inline std::string lowerOf(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a'); return s; }
inline bool endsWithCI(const std::string& s, const char* suf)
{
    const std::string f = suf;
    return s.size() >= f.size() && lowerOf(s.substr(s.size() - f.size())) == lowerOf(f);
}
inline std::string baseName(const std::string& p)
{
    const size_t k = p.find_last_of('/');
    return k == std::string::npos ? p : p.substr(k + 1);
}
inline std::string stem(const std::string& p)
{
    std::string b = baseName(p);
    const size_t k = b.find_last_of('.');
    return k == std::string::npos ? b : b.substr(0, k);
}
// "03 Glass Pad" -> "Glass Pad"
inline std::string displayName(const std::string& fileStem)
{
    if (fileStem.size() > 3 && fileStem[0] >= '0' && fileStem[0] <= '9' && fileStem[1] >= '0' && fileStem[1] <= '9' && fileStem[2] == ' ')
        return fileStem.substr(3);
    return fileStem;
}
// The drive a plugin folder sits on: <drive>/VST2 Plugins/<plugin folder>
// (Windows: the user's Documents folder, because the plugin sits in Program Files, which cannot be written)
inline std::string driveOf(const std::string& pluginFolder)
{
#if defined(_WIN32)
    char t[MAX_PATH];                                                // tests (host_sim) keep out of the real Documents
    const DWORD n = ::GetEnvironmentVariableA("MPC_USER_FOLDER", t, MAX_PATH);
    if (n > 0 && n < MAX_PATH) return mpc::detail::normaliseSlashes(t);
    if (HMODULE m = ::LoadLibraryA("shell32.dll"))
    {
        typedef HRESULT (WINAPI *Fn)(HWND, int, HANDLE, DWORD, LPSTR);
        char buf[MAX_PATH] = { 0 };
        Fn fn = (Fn)(void*)::GetProcAddress(m, "SHGetFolderPathA");
        const bool ok = fn && fn(nullptr, 0x05 /* Documents */, nullptr, 0, buf) == 0;
        ::FreeLibrary(m);
        if (ok) return mpc::detail::normaliseSlashes(buf);
    }
#endif
    std::string d = pluginFolder;
    for (int up = 0; up < 2; ++up) { const size_t k = d.find_last_of('/'); if (k != std::string::npos && k > 0) d.resize(k); }
    return d;
}

inline std::vector<DirEntry> listDir(const std::string& dir)
{
    std::vector<DirEntry> out;
#if defined(_WIN32)
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "/*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do
    {
        std::string n = fd.cFileName;
        if (n.empty() || n[0] == '.') continue;
        DirEntry e; e.name = n; e.dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        out.push_back(e);
    } while (FindNextFileA(h, &fd) && out.size() < 4000);
    FindClose(h);
#else
    DIR* d = opendir(dir.c_str());
    if (!d) return out;
    while (dirent* e = readdir(d))
    {
        std::string n = e->d_name;
        if (n.empty() || n[0] == '.') continue;
        DirEntry de; de.name = n;
        bool isDir = e->d_type == DT_DIR;
        if (e->d_type == DT_UNKNOWN || e->d_type == DT_LNK)
        {
            const std::string p = dir + "/" + n;
            if (DIR* t = opendir(p.c_str())) { closedir(t); isDir = true; }
        }
        de.dir = isDir;
        out.push_back(de);
        if (out.size() >= 4000) break;
    }
    closedir(d);
#endif
    return out;
}

inline bool isDirectory(const std::string& p)
{
#if defined(_WIN32)
    const DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
    if (DIR* t = opendir(p.c_str())) { closedir(t); return true; }
    return false;
#endif
}

inline bool makeDir(const std::string& p)
{
    if (isDirectory(p)) return true;
#if defined(_WIN32)
    return _mkdir(p.c_str()) == 0;
#else
    return mkdir(p.c_str(), 0775) == 0;
#endif
}

inline bool fileExists(const std::string& p)
{
    std::FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

inline long fileSize(const std::string& p)
{
    std::FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return -1;
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fclose(f);
    return n;
}

inline void addWavs(const std::string& dir, bool factory, std::vector<SampleEntry>& out)
{
    std::vector<SampleEntry> found;
    for (const DirEntry& e : listDir(dir))
    {
        if (e.dir || !endsWithCI(e.name, ".wav")) continue;
        SampleEntry s;
        s.path = dir + "/" + e.name;
        s.name = displayName(stem(e.name));
        s.factory = factory;
        found.push_back(s);
    }
    std::sort(found.begin(), found.end(), [](const SampleEntry& a, const SampleEntry& b) { return lowerOf(baseName(a.path)) < lowerOf(baseName(b.path)); });
    for (const SampleEntry& s : found)
    {
        if ((int)out.size() >= kMaxSamples) break;
        bool dup = false;
        for (const SampleEntry& o : out) if (o.path == s.path) { dup = true; break; }
        if (!dup) out.push_back(s);
    }
}

inline std::vector<std::string> otherDrives()
{
    std::vector<std::string> out;
#if !defined(_WIN32)
    std::vector<DirEntry> m = listDir("/media");
    std::sort(m.begin(), m.end(), [](const DirEntry& a, const DirEntry& b) { return a.name < b.name; });
    for (const DirEntry& e : m) if (e.dir) out.push_back("/media/" + e.name);
#else
    if (const char* home = std::getenv("USERPROFILE"))
        for (const char* sub : { "Music", "Desktop", "Downloads" }) out.push_back(mpc::detail::normaliseSlashes(home) + "/" + sub);
    const DWORD mask = ::GetLogicalDrives();
    for (int i = 0; i < 26; ++i)
    {
        const std::string d = std::string(1, (char)('A' + i)) + ":";
        if ((mask & (1u << i)) && ::GetDriveTypeA((d + "/").c_str()) == DRIVE_FIXED) out.push_back(d);
    }
#endif
    return out;
}

inline std::vector<SampleEntry> scanSamples(const std::string& pluginFolder)
{
    std::vector<SampleEntry> out;
    addWavs(pluginFolder + "/Content/Samples", true, out);
    const std::string drive = driveOf(pluginFolder);
    addWavs(drive + "/" + kUserFolder, false, out);
    for (const std::string& d : otherDrives()) if (d != drive) addWavs(d + "/" + kUserFolder, false, out);
    return out;
}

// Read a WAV into a Source (normalised, cut to kMaxSeconds, split into layers). Empty result = could not read.
inline std::unique_ptr<SourceData> loadSource(const std::string& path, const std::string& name, float splitLo, float splitHi, std::string& err)
{
    const long sz = fileSize(path);
    if (sz < 0) { err = "Cannot open"; return nullptr; }
    if (sz > 160L * 1024L * 1024L) { err = "File too big"; return nullptr; }
    dsp::WavData w;
    if (!dsp::loadWav(path, w) || w.numFrames() == 0) { err = "Not a WAV it can read"; return nullptr; }
    std::vector<std::vector<float>> ch;
    ch.push_back(std::move(w.channels[0]));
    if (w.numChannels() >= 2)
    {
        // a stereo file whose sides are identical is kept as mono (half the memory and CPU)
        bool same = true;
        const std::vector<float>& r = w.channels[1];
        for (size_t i = 0; i < r.size() && i < ch[0].size() && same; i += 7) if (std::fabs(r[i] - ch[0][i]) > 1e-4f) same = false;
        if (!same) ch.push_back(std::move(w.channels[1]));
    }
    std::unique_ptr<SourceData> s = makeSource(ch, (float)w.sampleRate, splitLo, splitHi, name, path);
    if (!s || s->frames <= 0) { err = "Empty file"; return nullptr; }
    return s;
}

// 16-bit WAV from a SourceData's full band (what Murmur holds), for copies into "Murmur Samples"
inline bool writeWav16(const std::string& path, const SourceData& s)
{
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const uint32_t ch = (uint32_t)s.ch, rate = (uint32_t)std::lround(s.rate), frames = (uint32_t)s.frames;
    const uint32_t dataLen = frames * ch * 2u;
    auto u32 = [&](uint32_t v) { uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) }; std::fwrite(b, 1, 4, f); };
    auto u16 = [&](uint32_t v) { uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; std::fwrite(b, 1, 2, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + dataLen); std::fwrite("WAVE", 1, 4, f);
    std::fwrite("fmt ", 1, 4, f); u32(16); u16(1); u16(ch); u32(rate); u32(rate * ch * 2u); u16(ch * 2u); u16(16);
    std::fwrite("data", 1, 4, f); u32(dataLen);
    const bool ok = std::fwrite(s.full.data() + (size_t)kPad * ch, 2, (size_t)frames * ch, f) == (size_t)frames * ch;   // little-endian hosts
    std::fclose(f);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------
// The LOAD page browser: places, then folders and WAV files
// ---------------------------------------------------------------------------------------------------------------
struct BrowseEntry
{
    std::string name, path;
    bool dir = false;
};

inline std::vector<BrowseEntry> browseFolder(const std::string& dir)
{
    std::vector<BrowseEntry> out;
    for (const DirEntry& e : listDir(dir))
    {
        if (!e.dir && !endsWithCI(e.name, ".wav")) continue;
        BrowseEntry b; b.name = e.name; b.path = dir + "/" + e.name; b.dir = e.dir;
        out.push_back(b);
    }
    std::sort(out.begin(), out.end(), [](const BrowseEntry& a, const BrowseEntry& b) {
        if (a.dir != b.dir) return a.dir;
        return lowerOf(a.name) < lowerOf(b.name);
    });
    if (out.size() > 1500) out.resize(1500);
    return out;
}

inline std::vector<BrowseEntry> browsePlaces(const std::string& pluginFolder)
{
    std::vector<BrowseEntry> out;
    auto add = [&](const std::string& name, const std::string& path) {
        for (const BrowseEntry& o : out) if (o.path == path) return;
        if (!isDirectory(path)) return;
        BrowseEntry b; b.name = name; b.path = path; b.dir = true;
        out.push_back(b);
    };
    const std::string drive = driveOf(pluginFolder);
    add(kUserFolder, drive + "/" + kUserFolder);
    add("Built-in Sources", pluginFolder + "/Content/Samples");
    add(baseName(drive), drive);
    for (const std::string& d : otherDrives()) add(baseName(d), d);
    return out;
}

// a name cut to fit a display line: the start and the end of it
inline std::string fitText(const std::string& s, size_t maxLen)
{
    if (s.size() <= maxLen) return s;
    const size_t tail = maxLen / 3;
    return s.substr(0, maxLen - tail - 2) + ".." + s.substr(s.size() - tail);
}

} // namespace mm

#endif
