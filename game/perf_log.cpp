/* A performance log that people with other hardware can send: run/perf/perf-<date>-<time>.txt (docs/perf-test.md).
 *
 * It must not cost frames. The graphics thread calls on_frame once per shown frame, and that only adds numbers in
 * fixed memory: no lock, no allocation, no file. A thread at the lowest priority turns them into text every 10
 * seconds, and asks for the graphics card's clocks every second. NCAA_PERF_LOG=0 turns all of it off, NCAA_PERF_DIR moves the folder.
 *
 * What goes in: processor, memory, graphics card and driver, Windows version, screen, frame times, busy threads,
 * sound gaps. What never does: user or computer name, folder paths, serial numbers. Nothing is sent anywhere.
 */
#ifdef _WIN32
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <winioctl.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <intrin.h>
#include <powrprof.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tlhelp32.h>
#include <atomic>
#include <map>
#include <string>
#include <vector>
#include <algorithm>
#include "rsx_frame_stats.h"
#include "mods.h"
#ifdef NCAA_NO_MODS       /* rsx_replay, which has no mod loader */
const char* ncaa_mods_names(void) { return "none"; }
const char* ncaa_mods_recent(void) { return ""; }
#endif
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "powrprof.lib")

#ifndef NCAA_VERSION
#define NCAA_VERSION "unknown"
#endif
#ifndef NCAA_COMMIT
#define NCAA_COMMIT "unknown"
#endif

extern "C" uint8_t* vm_base;
extern "C" uint32_t g_gcm_flip_refreshes;      /* cellGcmSys.c: vblanks a VSYNC flip stands */
extern "C" std::atomic<uint64_t> ps3_fs_reads, ps3_fs_bytes, ps3_fs_us, ps3_fs_worst_us;      /* ppu_fs.cpp: the game's file reads */

namespace {

/* The game's 30 FPS limit, v1.02. Its graphics object holds the screen refreshes per frame (00F32B90 sets it): 1 in plays,
 * 2 in cutscenes. With 2, the game sets a word to 2 with every frame, its vblank handler (00F3361C) counts that down, and
 * the graphics chip waits for 0. */
constexpr uint32_t DEVICE = 0x01C8B21C, REFRESHES = 0x13AC;      /* holds the object's address */
constexpr uint32_t LIMIT = 0x01CB0C08;      /* holds the word's address */
constexpr int BINS = 512, SLOW = 24, SECONDS = 10, EVERY_MS = SECONDS * 1000;
enum Scene { MENU, PLAY, CUTSCENE, SCENES };
const char* const SCENE[SCENES] = { "menu", "play", "cutscene" };

struct Sums {
    unsigned frames, over25, over38, over50, over100, compiles;
    double ms, worst, draws, render, gpuwait, nextwait, compile, gpu, hold;
    unsigned batches, gpus;        /* gpu is the sum of gpus measured batches */
    unsigned bin[BINS];            /* 0.25 ms wide up to 64 ms, 2 ms after that */
};
struct SlowFrame { double at, ms, render, gpuwait, compile, hold, disk; unsigned draws, compiles; int scene; };
struct Second { unsigned frames, gpus; double gpu, gpuwait; };
struct Page { Sums s[SCENES]; SlowFrame slow[SLOW]; Second sec[SECONDS]; unsigned slows, frames; uint64_t cost; };

Page s_page[2];
std::atomic<int> s_now{0};        /* the page the graphics thread adds to */
std::atomic<int> s_busy{-1};      /* the page it is in the middle of */
std::atomic<int> s_second{0};     /* which of the page's seconds it is; the writer counts them */
std::atomic<void*> s_device{nullptr};
double s_first;
std::atomic<int> s_scene{-1}; std::atomic<unsigned> s_draws{0};      /* of the last frame, for reports */
bool s_cutscene60;
HANDLE s_file = INVALID_HANDLE_VALUE;

int bin_of(double ms) { return ms < 64 ? (int)(ms * 4) : std::min(BINS - 1, 256 + (int)((ms - 64) / 2)); }
double bin_ms(int b) { return b < 256 ? (b + 1) / 4.0 : 64 + (b - 255) * 2.0; }

uint32_t guest32(uint32_t a) { uint32_t v; memcpy(&v, vm_base + a, 4); return _byteswap_ulong(v); }

bool limited_to_30()
{
    /* A test, NCAA_CUTSCENE_FPS=60: one tick per frame instead of two (docs/history/60fps-roadmap.md, T4). The count is
     * read by this thread and by the vblank handler, which it also runs. */
    const uint32_t word = s_cutscene60 ? guest32(LIMIT) : 0;
    if (word && guest32(word) == 2) { const uint32_t one = _byteswap_ulong(1); memcpy(vm_base + word, &one, 4); }
    const uint32_t device = guest32(DEVICE);
    return device && guest32(device + REFRESHES) == 2;
}

/* ---- plays at a steady 30 (NCAA_PLAY_FPS, docs/older-pcs.md) ----
 * In plays the game asks for a frame at every screen refresh. A PC that needs longer for some of them shows those for two
 * refreshes and the others for one, and that mix of 17 and 33 ms judders more than an even 30 does. So the frame can be held
 * for two refreshes, as the game itself holds it in cutscenes. In plays the game is paced by its flips: each waits for the
 * next refresh (cellGcmSys.c, GCM_FLIP_VSYNC). While a play is on screen that wait is made two refreshes
 * (g_gcm_flip_refreshes). Nothing in the game's memory is touched, and the game goes on at the same speed, since it runs by
 * the clock. (The game's own count of refreshes per frame is no handle for this: the game sets it again with every frame,
 * and in plays its countdown word is not used at all.)
 * NCAA_PLAY_FPS=30 does that from the first play; =auto only once the PC has shown that it cannot keep up, and then until
 * the game is closed; 60 or nothing leaves the game alone. NCAA_PLAY_AUTO=<percent> is how many late frames auto accepts
 * (15). The game's own 30 in cutscenes is not touched, and menus keep their 60: a scene counts as a play by its number of
 * draws (HEAVY), so a menu screen as heavy as a stadium scene would be held too. None was seen. */
enum { RATE_60, RATE_30, RATE_AUTO };
/* Draws of a scene in the stadium: 647 and more in the test matches, where the heaviest menu screens stay at 512 to 585.
 * Frames in one look by auto. */
constexpr unsigned HEAVY = 620, AUTO_FRAMES = 240;
int s_play_rate = RATE_60; unsigned s_auto_late = 15;
std::atomic<int> s_auto_slow{0};

/* What auto does with one more play frame at the game's own rate: 1 once the PC is too slow. A look is 240 frames, 4 to
 * 8 seconds of plays. It is a bad one when 15% of its frames missed their refresh, or when one of them stood for more than
 * 100 ms; two bad looks in a row decide. The second test is for a PC that holds 60 most of the time and then stops for a
 * third of a second every few seconds, as three slowed cores did. Replayed over 14 recorded matches: every match on three
 * slowed cores switches after 30 to 50 seconds of the match, and no match on four slowed cores or on the whole PC does, not
 * even a first start with an empty shader cache. With looks of 600 frames a bad match went on for 50 seconds first. */
int play_rate_auto(double ms)
{
    static unsigned frames, late, stalls, strikes;
    frames++; late += ms > 20; stalls += ms > 100;
    if (frames < AUTO_FRAMES) return 0;
    strikes = late * 100 >= s_auto_late * frames || stalls ? strikes + 1 : 0;
    frames = late = stalls = 0;
    return strikes >= 2;
}

void play_rate(unsigned draws, double ms, bool game_30)
{
    static unsigned light;      /* frames in a row that are no stadium scene: a menu */
    light = draws < HEAVY ? light + 1 : 0;
    const bool slow = s_auto_slow.load(std::memory_order_relaxed);
    if (s_play_rate == RATE_AUTO && !slow && !game_30 && !light && play_rate_auto(ms)) s_auto_slow.store(1);
    const bool want = s_play_rate == RATE_30 || slow;
    if (want && !light) g_gcm_flip_refreshes = 2;       /* this is the thread that reads it */
    else if (!want || light >= 30) g_gcm_flip_refreshes = 1;
}

void on_frame(const rsx_frame_stats* f)
{
    const uint64_t c0 = __rdtsc();
    static double last;
    const double ms = f->t - last;
    if (!last) { s_first = last = f->t; s_device.store(f->device); return; }
    last = f->t;
    const bool slow30 = limited_to_30();
    if (s_play_rate != RATE_60) play_rate(f->draws, ms, slow30);
    if (s_file == INVALID_HANDLE_VALUE) return;      /* NCAA_PERF_LOG=0 with NCAA_PLAY_FPS set */
    int p;
    do { p = s_now.load(); s_busy.store(p); } while (p != s_now.load());
    Page& g = s_page[p];
    const int scene = f->draws < 500 ? MENU : slow30 ? CUTSCENE : PLAY;
    s_scene.store(scene, std::memory_order_relaxed); s_draws.store(f->draws, std::memory_order_relaxed);
    Sums& s = g.s[scene];
    s.frames++; s.ms += ms; s.bin[bin_of(ms)]++;
    s.over25 += ms > 25; s.over38 += ms > 38; s.over50 += ms > 50; s.over100 += ms > 100;
    if (ms > s.worst) s.worst = ms;
    s.draws += f->draws; s.render += f->render; s.gpuwait += f->gpuwait; s.nextwait += f->nextwait + f->present;
    s.compiles += f->compiles; s.compile += f->compile; s.hold += f->hold;
    s.batches += f->batches; if (f->gpu > 0) { s.gpu += f->gpu; s.gpus++; }
    Second& q = g.sec[s_second.load(std::memory_order_relaxed)];
    q.frames++; q.gpuwait += f->gpuwait; if (f->gpu > 0) { q.gpu += f->gpu; q.gpus++; }
    static uint64_t disk0;
    const uint64_t disk = ps3_fs_us.load(std::memory_order_relaxed);
    if (ms > 50 && g.slows < SLOW)
        g.slow[g.slows++] = { (f->t - s_first) / 1000, ms, f->render, f->gpuwait, f->compile, f->hold, (disk - disk0) / 1000.0, f->draws, f->compiles, scene };
    disk0 = disk;
    g.frames++; g.cost += __rdtsc() - c0;
    s_busy.store(-1);
}

void put(const char* fmt, ...)
{
    char line[2048];
    va_list ap; va_start(ap, fmt);
    int n = _vsnprintf_s(line, sizeof line, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)strlen(line);
    DWORD wrote; WriteFile(s_file, line, (DWORD)n, &wrote, NULL);
}

double at_bin(const Sums& s, double share)
{
    unsigned left = (unsigned)(s.frames * share);
    for (int b = 0; b < BINS; b++) { if (s.bin[b] > left) return bin_ms(b); left -= s.bin[b]; }
    return s.worst;
}

/* FPS of the slowest 1% of the frames. */
double low1(const Sums& s)
{
    unsigned want = std::max(1u, s.frames / 100), left = want; double ms = 0;
    for (int b = BINS - 1; b >= 0 && left; b--) { const unsigned n = std::min(left, s.bin[b]); ms += n * std::min(bin_ms(b), s.worst); left -= n; }
    return ms > 0 ? 1000.0 * want / ms : 0;
}

void add(Sums& a, const Sums& b)
{
    a.frames += b.frames; a.over25 += b.over25; a.over38 += b.over38; a.over50 += b.over50; a.over100 += b.over100;
    a.compiles += b.compiles; a.ms += b.ms; a.worst = std::max(a.worst, b.worst); a.draws += b.draws; a.render += b.render;
    a.gpuwait += b.gpuwait; a.nextwait += b.nextwait; a.compile += b.compile; a.gpu += b.gpu; a.hold += b.hold;
    a.batches += b.batches; a.gpus += b.gpus;
    for (int i = 0; i < BINS; i++) a.bin[i] += b.bin[i];
}

void put_sums(const char* what, double at, const char* scene, const Sums& s)
{
    const double n = s.frames;
    put("%s at=%.0f scene=%s frames=%u fps=%.1f low1=%.1f p50=%.2f p95=%.2f p99=%.2f worst=%.0f over25=%u over38=%u over50=%u over100=%u "
        "draws=%.0f render=%.2f gpuwait=%.2f present=%.2f hold=%.2f gpu=%.2f shaders=%u shader_ms=%.0f\r\n",
        what, at, scene, s.frames, 1000 * n / s.ms, low1(s), at_bin(s, .5), at_bin(s, .95), at_bin(s, .99), s.worst,
        s.over25, s.over38, s.over50, s.over100, s.draws / n, s.render / n, s.gpuwait / n, s.nextwait / n, s.hold / n, s.gpus ? s.gpu / s.gpus * s.batches / n : 0,
        s.compiles, s.compile);
}

/* ---- the computer ---- */

std::string processor()
{
    char line[512]; std::string out;
    char name[49] = {}; int r[4];
    for (int i = 0; i < 3; i++) { __cpuid(r, 0x80000002 + i); memcpy(name + i * 16, r, 16); }
    std::string cpu(name); cpu.erase(0, cpu.find_first_not_of(' ')); cpu.erase(cpu.find_last_not_of(' ') + 1);
    DWORD size = 0; GetLogicalProcessorInformationEx(RelationProcessorCore, NULL, &size);
    std::vector<char> room(size); unsigned cores = 0, threads = 0; std::map<int, unsigned> kinds;
    if (size && GetLogicalProcessorInformationEx(RelationProcessorCore, (SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*)room.data(), &size))
        for (DWORD o = 0; o < size;) {
            auto* e = (SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*)(room.data() + o);
            cores++; kinds[e->Processor.EfficiencyClass]++;
            for (WORD g = 0; g < e->Processor.GroupCount; g++) threads += (unsigned)__popcnt64(e->Processor.GroupMask[g].Mask);
            o += e->Size;
        }
    DWORD_PTR mine = 0, all = 0; GetProcessAffinityMask(GetCurrentProcess(), &mine, &all);
    _snprintf_s(line, sizeof line, _TRUNCATE, "cpu: %s, %u cores, %u threads, usable %u", cpu.c_str(), cores, threads, (unsigned)__popcnt64(mine)); out = line;
    if (kinds.size() > 1) for (auto& k : kinds) { _snprintf_s(line, sizeof line, _TRUNCATE, ", class %d: %u cores", k.first, k.second); out += line; }
    __cpuidex(r, 7, 0);
    return out + (r[1] & (1 << 5) ? ", avx2 yes\r\n" : ", avx2 no\r\n");
}

IDXGIAdapter3* put_graphics()
{
    IDXGIFactory4* fac = NULL; IDXGIAdapter3* used = NULL;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&fac)))) { put("gpu: unknown\r\n"); return NULL; }
    LUID id = {}; bool known = false;
    if (auto* d = (ID3D12Device*)s_device.load()) { id = d->GetAdapterLuid(); known = true; }
    IDXGIAdapter1* a = NULL;
    for (UINT i = 0; fac->EnumAdapters1(i, &a) == S_OK; i++) {
        DXGI_ADAPTER_DESC1 d; a->GetDesc1(&d);
        const bool is = known && d.AdapterLuid.LowPart == id.LowPart && d.AdapterLuid.HighPart == id.HighPart;
        LARGE_INTEGER v = {}; a->CheckInterfaceSupport(__uuidof(IDXGIDevice), &v);
        char name[256]; WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, name, sizeof name, NULL, NULL);
        if (is || !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            put("gpu%s: %s, %llu MB, driver %u.%u.%u.%u, vendor %04X device %04X\r\n", is ? " in use" : "", name,
                (unsigned long long)(d.DedicatedVideoMemory >> 20), HIWORD(v.HighPart), LOWORD(v.HighPart), HIWORD(v.LowPart), LOWORD(v.LowPart), d.VendorId, d.DeviceId);
        if (is) a->QueryInterface(IID_PPV_ARGS(&used));
        a->Release();
    }
    fac->Release();
    return used;
}

/* SSD or hard disk, from the drive of a folder. The folder itself is not logged. */
const char* drive_kind(const char* dir)
{
    char vol[1024];
    if (!dir || !*dir) return "unknown";
    HANDLE h = CreateFileA(dir, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return "unknown";
    const DWORD len = GetFinalPathNameByHandleA(h, vol, sizeof vol, VOLUME_NAME_GUID);      /* where a link leads */
    CloseHandle(h);
    char* const end = len && len < sizeof vol ? strchr(vol, '}') : NULL;
    if (!end) return "unknown";
    end[1] = 0;                    /* the device, not a folder on it */
    h = CreateFileA(vol, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return "unknown";
    STORAGE_PROPERTY_QUERY q = {}; q.PropertyId = StorageDeviceSeekPenaltyProperty; q.QueryType = PropertyStandardQuery;
    DEVICE_SEEK_PENALTY_DESCRIPTOR d = {}; DWORD n = 0;
    const BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, &d, sizeof d, &n, NULL);
    CloseHandle(h);
    return !ok ? "unknown" : d.IncursSeekPenalty ? "hard disk" : "SSD";
}

/* The disc folder can be made of links to files on another drive: ask where the data is. */
const char* game_drive()
{
    const char* const disc = getenv("NCAA14_DISC");
    if (!disc) return "unknown";
    const std::string data = std::string(disc) + "\\PS3_GAME\\USRDIR\\data";
    return drive_kind(GetFileAttributesA(data.c_str()) == INVALID_FILE_ATTRIBUTES ? disc : data.c_str());
}

IDXGIAdapter3* put_computer()
{
    put("NCAA Football 14 recompilation, performance log 1\r\nbuild: %s, commit %s\r\nmods: %s\r\n", NCAA_VERSION, NCAA_COMMIT, ncaa_mods_names());
    put("%s", processor().c_str());
    MEMORYSTATUSEX m = { sizeof m }; GlobalMemoryStatusEx(&m);
    put("memory: %llu MB, %llu MB free at the start\r\n", m.ullTotalPhys >> 20, m.ullAvailPhys >> 20);
    IDXGIAdapter3* a = put_graphics();
    OSVERSIONINFOW v = { sizeof v };
    if (auto f = (LONG(WINAPI*)(OSVERSIONINFOW*))GetProcAddress(GetModuleHandleA("ntdll"), "RtlGetVersion")) f(&v);
    DEVMODEA dm = {}; dm.dmSize = sizeof dm; EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &dm);
    SYSTEM_POWER_STATUS ps = {}; GetSystemPowerStatus(&ps);
    put("windows: %lu.%lu.%lu\r\nscreen: %lux%lu at %lu Hz\r\npower: %s, battery %s\r\n", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber,
        dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency, ps.ACLineStatus == 0 ? "on battery" : "plugged in", ps.BatteryFlag & 128 ? "none" : "present");
    put("game files on: %s, shader cache on: %s\r\n", game_drive(), drive_kind(getenv("RSX_FP_CACHE_DIR")));
    put("settings:");
    for (const char* n : { "GCM_SEMA_ACQUIRE", "GCM_FLIP_VSYNC", "GCM_FLIP_AT", "D3D12_VSYNC", "GPU_OVERLAP", "RSX_LIVE_DRAW", "MESH_CACHE", "SHADER_READ_AHEAD",
                           "AUDIO_HOLD", "NCAA_CUTSCENE_FPS", "NCAA_SPU_IDLE", "NCAA_FACES", "NCAA_DLL_AHEAD", "NCAA_KEEP_YIELD", "NCAA_RESV_SCAN", "PPU_ICALL_FAST", "SPU_DMA_FAST", "FP_RING", "FP_LATCH", "RT_FILL_SIMD", "LOAD_SLEEP", "PART_RING", "INLINE_RUN", "FIFO_FAST", "FIFO_AHEAD", "VC_DEDUP", "VC_ROWS", "SRV_VCACHE", "FP_REUSE", "MESH_MEMO", "TEX_SAME", "VTX_RUN", "VTX_BLOCK", "INLINE_PLAN", "MESH_WATCH", "TEX_WATCH", "RSX_JOBS", "RSX_RECORD_THREAD", "RSX_TEX_BLOCKS", "PS3_MUTE", "PS3_NO_AUDIO", "PS3_VERBOSE",
                           "RSX_SCALE", "RSX_UPSCALE", "RSX_AA", "RSX_ANISO", "RSX_SHARPEN", "RSX_SHADOWS", "RSX_AO", "RSX_VOLUMETRIC", "RSX_GRASS", "RSX_BLOOM", "RSX_GLARE",
                           "RSX_DOF", "RSX_BRIGHTNESS", "RSX_CONTRAST", "RSX_SATURATION", "RSX_HDR", "RSX_HDR_WHITE", "RSX_HDR_PEAK",
                           "RSX_FPS", "NCAA_EVEN_STEPS", "NCAA_LOOP_REST", "NCAA_DRAIN_REST", "NCAA_PLAY_FPS", "NCAA_PLAY_AUTO", "NCAA_PRIORITY",
                           "RSX_FULLSCREEN", "NATIVE_GCM", "GPU_VTX", "MESH_RAW", "GVF_MERGE", "GVF_RING_MB", "GFX_THREAD", "RSX_RECORD_THREAD" })
        if (const char* e = getenv(n)) if (strlen(e) <= 7 && !strpbrk(e, "/\\:")) put(" %s=%s", n, e);
    if (const char* e = getenv("RSX_ASPECT")) if (strlen(e) <= 9 && !strpbrk(e, "/\\")) put(" RSX_ASPECT=%s", e);
    put("\r\ntimes in ms per frame. render: graphics thread, with gpuwait and present in it. hold: the game's own frame limit. gpu: graphics card.\r\nclock: a value for each second, the card's MHz.\r\n\r\n");
    return a;
}

/* ---- the graphics card's clocks ---- */

/* A card that is kept lightly busy lowers its clocks, and then every frame takes it several times longer. Without the clock
 * that looks like a heavier picture. This is what Task Manager reads too; it needs no rights. 0: the driver does not say. */
struct Clock { unsigned core, memory; };
Clock gpu_clock()
{
    static D3DKMT_HANDLE h; static bool tried;
    if (!tried) {
        tried = true;
        D3DKMT_OPENADAPTERFROMLUID o = {}; o.AdapterLuid = ((ID3D12Device*)s_device.load())->GetAdapterLuid();
        if (D3DKMTOpenAdapterFromLuid(&o) == 0) h = o.hAdapter;
    }
    Clock c = {};
    if (!h) return c;
    D3DKMT_NODE_PERFDATA n = {}; D3DKMT_ADAPTER_PERFDATA a = {};
    D3DKMT_QUERYADAPTERINFO q = { h, KMTQAITYPE_NODEPERFDATA, &n, sizeof n };
    if (D3DKMTQueryAdapterInfo(&q) == 0) c.core = (unsigned)(n.Frequency / 1000000);
    q = { h, KMTQAITYPE_ADAPTERPERFDATA, &a, sizeof a };
    if (D3DKMTQueryAdapterInfo(&q) == 0) c.memory = (unsigned)(a.MemoryFrequency / 1000000);
    return c;
}

/* A value for each of the last seconds: MHz, and ms per frame. */
void put_clocks(double at, const Clock* c, const Second* s)
{
    put("clock at=%.0f core=", at);
    for (int i = 0; i < SECONDS; i++) put("%s%u", i ? "," : "", c[i].core);
    put(" memory=");
    for (int i = 0; i < SECONDS; i++) put("%s%u", i ? "," : "", c[i].memory);
    put(" gpu=");
    for (int i = 0; i < SECONDS; i++) put("%s%.1f", i ? "," : "", s[i].gpus ? s[i].gpu / s[i].gpus : 0);
    put(" gpuwait=");
    for (int i = 0; i < SECONDS; i++) put("%s%.1f", i ? "," : "", s[i].frames ? s[i].gpuwait / s[i].frames : 0);
    put(" frames=");
    for (int i = 0; i < SECONDS; i++) put("%s%u", i ? "," : "", s[i].frames);
    put("\r\n");
}

/* ---- every 10 seconds ---- */

uint64_t ticks(const FILETIME& f) { return ((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime; }

double process_seconds()
{
    FILETIME a, b, k, u; GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u);
    return (ticks(k) + ticks(u)) * 1e-7;
}

/* The busiest threads since the last call, by the names the runtime gives them. */
void put_threads(double at, double secs)
{
    static std::map<DWORD, uint64_t> before;
    std::map<DWORD, uint64_t> now; std::vector<std::pair<double, DWORD>> top;
    HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 e = { sizeof e };
    for (BOOL ok = Thread32First(h, &e); ok; ok = Thread32Next(h, &e)) {
        if (e.th32OwnerProcessID != GetCurrentProcessId()) continue;
        if (HANDLE t = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, e.th32ThreadID)) {
            FILETIME a, b, k, u;
            if (GetThreadTimes(t, &a, &b, &k, &u)) {
                const uint64_t used = ticks(k) + ticks(u); now[e.th32ThreadID] = used;
                auto old = before.find(e.th32ThreadID);
                if (old != before.end() && used > old->second) top.push_back({ (used - old->second) * 1e-7 / secs, e.th32ThreadID });
            }
            CloseHandle(t);
        }
    }
    CloseHandle(h);
    const bool first = before.empty();
    before.swap(now);
    if (first) return;
    std::sort(top.rbegin(), top.rend());
    put("threads at=%.0f count=%zu", at, before.size());
    for (size_t i = 0; i < top.size() && i < 12 && top[i].first >= 0.02; i++) {
        char name[64] = "?";
        if (HANDLE t = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, top[i].second)) {
            PWSTR w = NULL;
            if (SUCCEEDED(GetThreadDescription(t, &w)) && w) { if (*w) WideCharToMultiByte(CP_UTF8, 0, w, -1, name, sizeof name, NULL, NULL); LocalFree(w); }
            CloseHandle(t);
        }
        name[sizeof name - 1] = 0;
        for (char* c = name; *c; c++) if (*c == '"' || *c == '/' || *c == '\\') *c = '_';
        put(" \"%s\"=%.0f%%", name, top[i].first * 100);
    }
    put("\r\n");
}

/* ... and what this log costs: per frame on the graphics thread, and its own thread. */
void put_system(double at, double secs, IDXGIAdapter3* gpu, double frame_us)
{
    static double cpu0 = 0; static unsigned long long gaps0, dry0;
    const double cpu = process_seconds();
    unsigned long long gaps, dry; cellAudio_counters(&gaps, &dry);
    MEMORYSTATUSEX m = { sizeof m }; GlobalMemoryStatusEx(&m);
    put("system at=%.0f cores_busy=%.1f memory_free=%llu sound_gaps=%llu sound_dry=%llu", at, (cpu - cpu0) / secs, m.ullAvailPhys >> 20, gaps - gaps0, dry - dry0);
    cpu0 = cpu; gaps0 = gaps; dry0 = dry;
    /* The game's file reads, all its threads together. */
    static uint64_t reads0, bytes0, us0; const uint64_t reads = ps3_fs_reads, bytes = ps3_fs_bytes, us = ps3_fs_us;
    put(" disk_reads=%llu disk_mb=%.1f disk_ms=%.0f disk_worst=%.1f", (unsigned long long)(reads - reads0), (bytes - bytes0) / 1048576.0, (us - us0) / 1000.0, ps3_fs_worst_us.exchange(0) / 1000.0);
    reads0 = reads; bytes0 = bytes; us0 = us;
    struct { ULONG n, max, now, limit, a, b; } pp[256] = {};      /* PROCESSOR_POWER_INFORMATION, which no header has */
    SYSTEM_INFO si; GetSystemInfo(&si);
    const DWORD n = std::min<DWORD>(256, si.dwNumberOfProcessors);
    if (CallNtPowerInformation(ProcessorInformation, NULL, 0, pp, n * sizeof pp[0]) == 0) {
        unsigned long long now = 0; ULONG lim = 0, mx = 0;
        for (DWORD i = 0; i < n; i++) { now += pp[i].now; lim = std::max(lim, pp[i].limit); mx = std::max(mx, pp[i].max); }
        put(" cpu_mhz=%llu cpu_limit=%lu cpu_base=%lu", now / n, lim, mx);
    }
    DXGI_QUERY_VIDEO_MEMORY_INFO v = {};
    if (gpu && SUCCEEDED(gpu->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &v)))
        put(" gpu_memory=%llu gpu_budget=%llu", v.CurrentUsage >> 20, v.Budget >> 20);
    SYSTEM_POWER_STATUS ps = {}; if (GetSystemPowerStatus(&ps) && ps.ACLineStatus == 0) put(" on_battery=1");
    static uint64_t mine0; FILETIME fa, fb, fk, fu; GetThreadTimes(GetCurrentThread(), &fa, &fb, &fk, &fu);
    const uint64_t mine = ticks(fk) + ticks(fu);
    put(" log_us_per_frame=%.2f log_thread_ms=%.1f\r\n", frame_us, (mine - mine0) * 1e-4);
    mine0 = mine;
}

DWORD WINAPI writer(LPVOID)
{
    SetThreadDescription(GetCurrentThread(), L"perf log");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    while (!s_device.load()) Sleep(200);
    IDXGIAdapter3* gpu = put_computer();
    static Sums total[SCENES]; static Page g; unsigned long long slows = 0;
    LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a); const LARGE_INTEGER t0 = a; uint64_t c = __rdtsc();
    process_seconds(); put_threads(0, 1);
    for (unsigned round = 1;; round++) {
        Clock clock[SECONDS];
        for (int i = 0; i < SECONDS; i++) { s_second.store(i); Sleep(EVERY_MS / SECONDS); clock[i] = gpu_clock(); }
        const int old = s_now.load(); s_now.store(old ^ 1);
        while (s_busy.load() == old) Sleep(1);
        memcpy(&g, &s_page[old], sizeof g); memset(&s_page[old], 0, sizeof g);
        QueryPerformanceCounter(&b);
        const double at = (double)(b.QuadPart - t0.QuadPart) / f.QuadPart, secs = (double)(b.QuadPart - a.QuadPart) / f.QuadPart;
        a = b;
        const uint64_t c1 = __rdtsc(); const double us_per_tick = secs * 1e6 / (double)(c1 - c); c = c1;
        for (int s = 0; s < SCENES; s++) if (g.s[s].frames) { put_sums("frames", at, SCENE[s], g.s[s]); add(total[s], g.s[s]); }
        for (unsigned i = 0; i < g.slows && slows < 2000; i++, slows++) {
            const SlowFrame& x = g.slow[i];
            put("slow at=%.1f scene=%s ms=%.0f render=%.1f gpuwait=%.1f hold=%.1f shaders=%u shader_ms=%.1f disk_ms=%.1f draws=%u\r\n",
                x.at, SCENE[x.scene], x.ms, x.render, x.gpuwait, x.hold, x.compiles, x.compile, x.disk, x.draws);
        }
        static bool said_slow;
        if (!said_slow && s_auto_slow.load()) { said_slow = true; put("event play_fps=30 at=%.0f too many late frames or stops at 60\r\n", at); }
        put_clocks(at, clock, g.sec);
        put_system(at, secs, gpu, g.frames ? g.cost * us_per_tick / g.frames : 0);
        if (round % 6 == 0) {
            put_threads(at, 6 * EVERY_MS / 1000.0);
            for (int s = 0; s < SCENES; s++) if (total[s].frames) put_sums("total", at, SCENE[s], total[s]);
        }
    }
}

}  /* namespace */

/* crash_report.cpp: one line about a crash, a freeze or a lost graphics device. No paths. */
extern "C" void ncaa_perf_note(const char* what) { if (s_file != INVALID_HANDLE_VALUE) put("event %s\r\n", what); }

/* crash_report.cpp: the head of a report. The scene is a guess from the last frame, and needs the performance log. */
extern "C" void ncaa_describe_run(char* to, size_t size)
{
    static const std::string cpu = processor();      /* made at the start: a crashed program may have no heap left */
    const int scene = s_scene.load();
    const char* const last = ncaa_mods_recent();
    _snprintf_s(to, size, _TRUNCATE, "build: %s, commit %s\r\nmods: %s\r\n%s%s%s%sscene: %s, %u draws in the last frame\r\n", NCAA_VERSION, NCAA_COMMIT, ncaa_mods_names(),
                *last ? "files of mods read last: " : "", last, *last ? "\r\n" : "", cpu.c_str(), scene < 0 ? "unknown" : scene == MENU ? "menu or loading" : SCENE[scene], s_draws.load());
}

extern "C" void ncaa_perf_start(void)
{
    if (const char* r = getenv("NCAA_PLAY_FPS")) s_play_rate = !strcmp(r, "auto") ? RATE_AUTO : atoi(r) == 30 ? RATE_30 : RATE_60;
    if (const char* a = getenv("NCAA_PLAY_AUTO")) if (atoi(a) > 0) s_auto_late = (unsigned)atoi(a);
    if (s_play_rate != RATE_60) g_rsx_frame_hook = on_frame;
    const char* e = getenv("NCAA_PERF_LOG");
    if (e && e[0] == '0') return;
    const char* d = getenv("NCAA_PERF_DIR");
    char dir[MAX_PATH], path[MAX_PATH];
    if (!GetFullPathNameA(d && *d ? d : "run\\perf", sizeof dir, dir, NULL)) return;
    for (char* p = dir + 3; *p; p++) if (*p == '\\' || *p == '/') { const char c = *p; *p = 0; CreateDirectoryA(dir, NULL); *p = c; }
    CreateDirectoryA(dir, NULL);
    SYSTEMTIME t; GetLocalTime(&t);
    _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\perf-%04u%02u%02u-%02u%02u%02u.txt", dir, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    s_file = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (s_file == INVALID_HANDLE_VALUE) return;
    printf("[perf] performance log: %s\n", path);
    if (const char* c = getenv("NCAA_CUTSCENE_FPS")) s_cutscene60 = atoi(c) == 60;
    g_rsx_frame_hook = on_frame;
    CloseHandle(CreateThread(NULL, 0, writer, NULL, 0, NULL));
}
#else
extern "C" void ncaa_perf_note(const char*) {}
extern "C" void ncaa_perf_start(void) {}
#endif
