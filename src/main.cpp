// RoboCopStutterFix - dsound.dll proxy for RoboCop: Rogue City (UE 5.2, Steam)
// Engine-side stutter reduction: runtime console variables on the game thread, adaptive
// streaming budget, thread priorities, timer resolution, deferred VirtualFree, frame stats.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <cmath>
#include <string>
#include <vector>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <deque>
#include "MinHook.h"
#include "default_ini.h"

#define FIX_NAME L"RoboCopStutterFix"
#define FIX_VER  "2.1"

// ---------------------------------------------------------------- utils / log
static HMODULE g_self;
static void CheckSCSKiller();
static void CheckUltraPlus();
static bool g_uplus = false;   // Ultra+ (UE4SS mod) present: it owns image / lighting / LOD settings
static bool YieldToUltraPlus(const std::wstring& n);
static bool g_scsk = false;   // SCSKiller recorder present: PSOs come precompiled
static std::wstring g_dir;          // folder of this dll
static std::wstring g_ini;
static FILE* g_log;
static std::mutex g_logm;
static LARGE_INTEGER g_qpf, g_qp0;

static double NowMs() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return (t.QuadPart - g_qp0.QuadPart) * 1000.0 / g_qpf.QuadPart; }

static void Log(const char* fmt, ...) {
    std::lock_guard<std::mutex> l(g_logm);
    if (!g_log) return;
    va_list a; va_start(a, fmt);
    fprintf(g_log, "[%9.1fs] ", NowMs() / 1000.0);
    vfprintf(g_log, fmt, a);
    fputc('\n', g_log);
    fflush(g_log);
    va_end(a);
}

static std::string W2U(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
static std::wstring U2W(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}
static std::wstring Trim(std::wstring s) {
    size_t a = s.find_first_not_of(L" \t\r\n"), b = s.find_last_not_of(L" \t\r\n");
    return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}

static int IniInt(const wchar_t* sec, const wchar_t* key, int def) { return (int)GetPrivateProfileIntW(sec, key, def, g_ini.c_str()); }
static double IniF(const wchar_t* sec, const wchar_t* key, double def) {
    wchar_t b[64]; GetPrivateProfileStringW(sec, key, L"", b, 64, g_ini.c_str());
    if (!b[0]) return def;
    return _wtof(b);
}
static std::vector<std::pair<std::wstring, std::wstring>> IniSection(const wchar_t* sec) {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    std::vector<wchar_t> buf(65536);
    DWORD n = GetPrivateProfileSectionW(sec, buf.data(), (DWORD)buf.size(), g_ini.c_str());
    for (const wchar_t* p = buf.data(); p < buf.data() + n && *p; p += wcslen(p) + 1) {
        std::wstring line = Trim(p);
        if (line.empty() || line[0] == L';' || line[0] == L'#') continue;
        size_t e = line.find(L'=');
        if (e == std::wstring::npos) continue;
        std::wstring k = Trim(line.substr(0, e)), v = Trim(line.substr(e + 1));
        if (!k.empty()) out.push_back({k, v});
    }
    return out;
}

// ---------------------------------------------------------------- module / signatures
static uint8_t* g_base; static size_t g_textBeg, g_textEnd;

static bool InitImage() {
    g_base = (uint8_t*)GetModuleHandleW(nullptr);
    auto dos = (IMAGE_DOS_HEADER*)g_base;
    auto nt = (IMAGE_NT_HEADERS64*)(g_base + dos->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++)
        if (!memcmp(sec[i].Name, ".text", 5)) { g_textBeg = sec[i].VirtualAddress; g_textEnd = g_textBeg + sec[i].Misc.VirtualSize; return true; }
    return false;
}
static bool InText(const void* p) { auto a = (const uint8_t*)p; return a >= g_base + g_textBeg && a < g_base + g_textEnd; }

struct Sig { std::vector<int> b; };
static Sig ParseSig(const char* s) {
    Sig r; while (*s) { while (*s == ' ') s++; if (!*s) break;
        if (s[0] == '?') { r.b.push_back(-1); s += (s[1] == '?') ? 2 : 1; }
        else { r.b.push_back((int)strtol(std::string(s, 2).c_str(), nullptr, 16)); s += 2; } }
    return r;
}
static bool MatchAt(const uint8_t* p, const Sig& s, size_t from = 0) {
    for (size_t i = from; i < s.b.size(); i++) if (s.b[i] >= 0 && p[i] != (uint8_t)s.b[i]) return false;
    return true;
}
static std::vector<uint8_t*> FindSig(const char* str, size_t maxHits = 4) {
    Sig s = ParseSig(str); std::vector<uint8_t*> hits;
    uint8_t* p = g_base + g_textBeg; uint8_t* e = g_base + g_textEnd - s.b.size();
    int first = s.b[0];
    for (; p < e; p++) {
        if (first >= 0 && *p != first) continue;
        if (MatchAt(p, s)) { hits.push_back(p); if (hits.size() >= maxHits) break; }
    }
    return hits;
}
static uint8_t* Rip(uint8_t* instr, int dispOff, int instrLen) { return instr + instrLen + *(int32_t*)(instr + dispOff); }

// ---------------------------------------------------------------- UE console manager (vtable layout verified on 5.2 build)
// IConsoleManager: +0xB8 FindConsoleVariable(const TCHAR*, bool)
// IConsoleVariable: +0x18 GetFlags, +0x80 Set(const TCHAR*, uint32 SetBy), +0x98 GetFloat
static const uint32_t ECVF_SetByConsole = 0x0A000000;
static void*** g_cmSingleton;   // address of IConsoleManager::Singleton

typedef void* (*FindCVar_t)(void* cm, const wchar_t* name, bool track);
typedef void  (*CVarSet_t)(void* v, const wchar_t* val, uint32_t flags);
typedef float (*CVarGetF_t)(void* v);
typedef uint32_t (*CVarGetFlags_t)(void* v);

static void* FindCVar(const wchar_t* name) {
    void** cm = *g_cmSingleton; if (!cm) return nullptr;
    void** vt = *(void***)cm; if (!InText(vt[0xB8 / 8])) return nullptr;
    void* v = ((FindCVar_t)vt[0xB8 / 8])(cm, name, false);
    if (!v) return nullptr;
    void** vvt = *(void***)v;
    if (!InText(vvt[0x80 / 8]) || !InText(vvt[0x98 / 8])) return nullptr;
    return v;
}
static float CVarGet(void* v) { return ((CVarGetF_t)(*(void***)v)[0x98 / 8])(v); }
static uint32_t CVarFlags(void* v) { return ((CVarGetFlags_t)(*(void***)v)[0x18 / 8])(v); }
static void CVarSet(void* v, const wchar_t* val) { ((CVarSet_t)(*(void***)v)[0x80 / 8])(v, val, ECVF_SetByConsole); }

static bool SetCVar(const wchar_t* name, const wchar_t* val, bool quiet = false) {
    void* v = FindCVar(name);
    if (!v) { if (!quiet) Log("cvar %s: not in this game version, skipped", W2U(name).c_str()); return false; }
    float before = CVarGet(v);
    CVarSet(v, val);
    float after = CVarGet(v);
    if (!quiet) {
        bool num = val[0] && (iswdigit(val[0]) || val[0] == L'-' || val[0] == L'.');
        if (num && fabsf(after - (float)_wtof(val)) > 0.001f && (CVarFlags(v) & 0x4))
            Log("cvar %s=%s: read-only at runtime (stays %g); put it in [StartupCVars]", W2U(name).c_str(), W2U(val).c_str(), after);
        else
            Log("cvar %s: %g -> %g", W2U(name).c_str(), before, after);
    }
    return true;
}

// ---------------------------------------------------------------- settings
struct Cfg {
    int summarySec = 60; double hitchMs = 25; int maxHitchLines = 300;
    bool engine = true, engineIni = true;
    bool adaptive = true; double targetMs = 0, minMs = 1.0, maxMs = 8.0;
    bool threads = true; int procPrio = 1;
    bool timer = true;
    bool freeAsync = true; size_t freeMin = 2u << 20; size_t freeMaxPending = 1024ull << 20;
    bool pace = true; double paceMaxWait = 1.0;
} C;

static void LoadCfg() {
    C.summarySec = IniInt(L"Log", L"SummarySec", 60);
    C.hitchMs = IniF(L"Log", L"HitchMs", 25);
    C.maxHitchLines = IniInt(L"Log", L"MaxHitchLines", 300);
    C.engine = IniInt(L"Engine", L"Enable", 1) != 0;
    C.engineIni = IniInt(L"EngineIni", L"Enable", 1) != 0;
    C.adaptive = IniInt(L"AdaptiveStreaming", L"Enable", 1) != 0;
    C.targetMs = IniF(L"AdaptiveStreaming", L"TargetMs", 0);
    C.minMs = std::max(0.25, IniF(L"AdaptiveStreaming", L"MinMs", 1.0));
    C.maxMs = std::max(C.minMs, IniF(L"AdaptiveStreaming", L"MaxMs", 8.0));
    C.threads = IniInt(L"Threads", L"Enable", 1) != 0;
    C.procPrio = IniInt(L"Threads", L"ProcessPriority", 1);
    C.timer = IniInt(L"Timer", L"Enable", 1) != 0;
    C.freeAsync = IniInt(L"FreeAsync", L"Enable", 1) != 0;
    C.freeMin = (size_t)std::max(1, IniInt(L"FreeAsync", L"MinMB", 2)) << 20;
    C.freeMaxPending = (size_t)std::max(64, IniInt(L"FreeAsync", L"MaxPendingMB", 1024)) << 20;
    C.pace = IniInt(L"FramePace", L"Enable", 1) != 0;
    C.paceMaxWait = std::min(4.0, std::max(0.0, IniF(L"FramePace", L"MaxWaitMs", 1.0)));
}

#include "prewarm_win.h"

// ---------------------------------------------------------------- Engine.ini (startup-only cvars)
static void WriteEngineIni() {
    auto items = IniSection(L"StartupCVars");
    wchar_t lad[MAX_PATH]; if (!GetEnvironmentVariableW(L"LOCALAPPDATA", lad, MAX_PATH)) { Log("engine.ini: LOCALAPPDATA not set"); return; }
    std::wstring dir = std::wstring(lad) + L"\\RoboCop\\Saved\\Config\\Windows";
    std::wstring path = dir + L"\\Engine.ini";
    CreateDirectoryW((std::wstring(lad) + L"\\RoboCop").c_str(), nullptr);
    CreateDirectoryW((std::wstring(lad) + L"\\RoboCop\\Saved").c_str(), nullptr);
    CreateDirectoryW((std::wstring(lad) + L"\\RoboCop\\Saved\\Config").c_str(), nullptr);
    CreateDirectoryW(dir.c_str(), nullptr);

    // read existing
    std::string raw; bool utf16 = false;
    if (FILE* f = _wfopen(path.c_str(), L"rb")) {
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        raw.resize(n > 0 ? n : 0); if (n > 0) fread(&raw[0], 1, n, f); fclose(f);
        std::wstring bak = path + L".rcfix.bak";
        if (GetFileAttributesW(bak.c_str()) == INVALID_FILE_ATTRIBUTES) CopyFileW(path.c_str(), bak.c_str(), TRUE);
    }
    std::wstring text;
    if (raw.size() >= 2 && (uint8_t)raw[0] == 0xFF && (uint8_t)raw[1] == 0xFE) { utf16 = true; text.assign((const wchar_t*)(raw.data() + 2), (raw.size() - 2) / 2); }
    else if (raw.size() >= 3 && (uint8_t)raw[0] == 0xEF && (uint8_t)raw[1] == 0xBB && (uint8_t)raw[2] == 0xBF) text = U2W(raw.substr(3));
    else text = U2W(raw);

    // remove previous block(s)
    const std::wstring B = L"; RoboCopStutterFix begin", E = L"; RoboCopStutterFix end";
    for (;;) {
        size_t b = text.find(B); if (b == std::wstring::npos) break;
        size_t e = text.find(E, b); if (e == std::wstring::npos) { text.erase(b); break; }
        e += E.size(); while (e < text.size() && (text[e] == L'\r' || text[e] == L'\n')) e++;
        text.erase(b, e - b);
    }
    // the game rewrites Engine.ini on exit and drops the markers: remove every line of a key we manage
    // (current list + keys older versions wrote), wherever it is, so values never pile up
    {
        std::vector<std::wstring> keys; for (auto& kv : items) keys.push_back(kv.first);
        keys.push_back(L"r.CreateShadersOnLoad");   // 1.0: crashes this game (ShaderCodeLibrary.cpp 1188)
        keys.push_back(L"r.PSOPrecache.ProxyCreationWhenPSOReady");
        std::wstring out; size_t pos = 0; int dropped = 0;
        while (pos < text.size()) {
            size_t nl = text.find(L'\n', pos); size_t end = nl == std::wstring::npos ? text.size() : nl + 1;
            std::wstring line = text.substr(pos, end - pos), t = Trim(line);
            bool drop = false;
            for (auto& k : keys) if (t.size() > k.size() && t[k.size()] == L'=' && _wcsnicmp(t.c_str(), k.c_str(), k.size()) == 0) { drop = true; break; }
            if (drop) dropped++; else out += line;
            pos = end;
        }
        text.swap(out);
        if (dropped) Log("engine.ini: %d old lines of managed settings removed", dropped);
    }
    while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r')) text.pop_back();
    if (!items.empty()) {
        if (!text.empty()) text += L"\r\n\r\n";
        text += B + L" (written at each start by dsound.dll; delete the block to undo)\r\n[SystemSettings]\r\n";
        for (auto& kv : items) {
            std::wstring v = kv.second;
            if (_wcsicmp(v.c_str(), L"auto") == 0 && kv.first == L"r.PSOPrecache.ProxyCreationWhenPSOReady") {
                v = g_scsk ? L"0" : L"1";   // with SCSKiller the PSO is ready: draw at once (less pop-in); without it wait (no compile in the frame)
                Log("engine.ini: %s=%s (%s)", W2U(kv.first).c_str(), W2U(v).c_str(), g_scsk ? "SCSKiller has the shaders ready: no waiting, less pop-in" : "no SCSKiller: objects wait for their shader, no compile hitch");
            }
            text += kv.first + L"=" + v + L"\r\n";
        }
        text += E + L"\r\n";
    } else text += L"\r\n";

    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) { Log("engine.ini: cannot write %s", W2U(path).c_str()); return; }
    if (utf16) { uint16_t bom = 0xFEFF; fwrite(&bom, 2, 1, f); fwrite(text.data(), 2, text.size(), f); }
    else { std::string u = W2U(text); fwrite(u.data(), 1, u.size(), f); }
    fclose(f);
    Log("engine.ini: %zu startup settings written to %s", items.size(), W2U(path).c_str());
}

// ---------------------------------------------------------------- deferred VirtualFree
typedef BOOL (WINAPI* VirtualFree_t)(LPVOID, SIZE_T, DWORD);
static VirtualFree_t oVirtualFree;
static std::mutex g_fm; static std::deque<std::pair<void*, size_t>> g_fq; static size_t g_fpending;
static HANDLE g_fev; static std::atomic<uint64_t> g_fcount{0}, g_fbytes{0};

static BOOL WINAPI hkVirtualFree(LPVOID addr, SIZE_T size, DWORD type) {
    if (type == MEM_RELEASE && size == 0 && addr) {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery(addr, &mbi, sizeof mbi) && mbi.AllocationBase == addr && mbi.State != MEM_FREE) {
            // size of the whole allocation
            size_t total = 0; uint8_t* p = (uint8_t*)addr;
            while (VirtualQuery(p, &mbi, sizeof mbi) && mbi.AllocationBase == addr && total < C.freeMaxPending) { total += mbi.RegionSize; p += mbi.RegionSize; }
            if (total >= C.freeMin) {
                std::lock_guard<std::mutex> l(g_fm);
                if (g_fpending + total <= C.freeMaxPending) {
                    g_fq.push_back({addr, total}); g_fpending += total;
                    SetEvent(g_fev);
                    return TRUE;
                }
            }
        }
    }
    return oVirtualFree(addr, size, type);
}
// an allocation at a fixed address inside a block still waiting to be freed (aligned-reserve trick):
// free that block now so the address is available
typedef LPVOID (WINAPI* VirtualAlloc_t)(LPVOID, SIZE_T, DWORD, DWORD);
static VirtualAlloc_t oVirtualAlloc;
static LPVOID WINAPI hkVirtualAlloc(LPVOID addr, SIZE_T size, DWORD type, DWORD prot) {
    if (addr) {
        std::vector<std::pair<void*, size_t>> now;
        {
            std::lock_guard<std::mutex> l(g_fm);
            uint8_t* a = (uint8_t*)addr; uint8_t* e = a + (size ? size : 1);
            for (auto it = g_fq.begin(); it != g_fq.end();) {
                uint8_t* b = (uint8_t*)it->first; uint8_t* be = b + it->second;
                if (a < be && b < e) { now.push_back(*it); g_fpending -= it->second; it = g_fq.erase(it); } else ++it;
            }
        }
        for (auto& f : now) oVirtualFree(f.first, 0, MEM_RELEASE);
    }
    return oVirtualAlloc(addr, size, type, prot);
}
static DWORD WINAPI FreeWorker(LPVOID) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        WaitForSingleObject(g_fev, INFINITE);
        for (;;) {
            std::pair<void*, size_t> it;
            { std::lock_guard<std::mutex> l(g_fm); if (g_fq.empty()) break; it = g_fq.front(); g_fq.pop_front(); }
            oVirtualFree(it.first, 0, MEM_RELEASE);
            { std::lock_guard<std::mutex> l(g_fm); g_fpending -= it.second; }
            g_fcount++; g_fbytes += it.second;
        }
    }
}

// ---------------------------------------------------------------- threads / timer
typedef HRESULT (WINAPI* GetThreadDescription_t)(HANDLE, PWSTR*);
static DWORD g_gameTid;
static void BoostThreads(bool logIt) {
    static GetThreadDescription_t gtd = (GetThreadDescription_t)GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "GetThreadDescription");
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 te{ sizeof te }; DWORD pid = GetCurrentProcessId(); int boosted = 0;
    std::string names;
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid) continue;
        HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION | THREAD_SET_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
        if (!h) continue;
        bool hit = te.th32ThreadID == g_gameTid;
        PWSTR d = nullptr;
        if (!hit && gtd && SUCCEEDED(gtd(h, &d)) && d) {
            std::wstring n = d;
            if (n.rfind(L"RenderThread", 0) == 0 || n.rfind(L"RHIThread", 0) == 0 || n == L"GameThread" || n.rfind(L"RHISubmissionThread", 0) == 0) { hit = true; names += W2U(n) + " "; }
            LocalFree(d);
        }
        if (hit && GetThreadPriority(h) < THREAD_PRIORITY_ABOVE_NORMAL) { SetThreadPriority(h, THREAD_PRIORITY_ABOVE_NORMAL); boosted++; }
        CloseHandle(h);
    }
    CloseHandle(snap);
    if (logIt || boosted) Log("threads: %d raised to above normal (game thread %lu %s)", boosted, g_gameTid, names.c_str());
}
static void SetTimerRes() {
    typedef LONG (NTAPI* NtSetTimerResolution_t)(ULONG, BOOLEAN, PULONG);
    auto f = (NtSetTimerResolution_t)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtSetTimerResolution");
    ULONG cur = 0; if (f && f(5000, TRUE, &cur) == 0) Log("timer: resolution %.2f ms", cur / 10000.0);
    // keep timers precise even when the window is not in focus (Win11 power throttling)
    PROCESS_POWER_THROTTLING_STATE s{}; s.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    s.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | 0x4 /*IGNORE_TIMER_RESOLUTION*/; s.StateMask = 0;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &s, sizeof s);
}

// ---------------------------------------------------------------- VRAM
static uint64_t DedicatedVramMB() {
    uint64_t best = 0; HKEY cls;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}", 0, KEY_READ, &cls)) return 0;
    for (DWORD i = 0;; i++) {
        wchar_t sub[64]; DWORD n = 64; if (RegEnumKeyExW(cls, i, sub, &n, nullptr, nullptr, nullptr, nullptr)) break;
        HKEY k; if (RegOpenKeyExW(cls, sub, 0, KEY_READ, &k)) continue;
        uint64_t q = 0; DWORD sz = sizeof q, t = 0;
        if (!RegQueryValueExW(k, L"HardwareInformation.qwMemorySize", nullptr, &t, (BYTE*)&q, &sz) && t == REG_QWORD) best = std::max(best, q);
        else { DWORD d = 0; sz = sizeof d; if (!RegQueryValueExW(k, L"HardwareInformation.MemorySize", nullptr, &t, (BYTE*)&d, &sz) && sz == 4) best = std::max<uint64_t>(best, d); }
        RegCloseKey(k);
    }
    RegCloseKey(cls);
    return best >> 20;
}

// ---------------------------------------------------------------- game tick hook
typedef void (*Tick_t)(void* self, float dt, bool idle);
static Tick_t oTick;
static uint64_t g_frames; static double g_lastTick = -1;
static std::vector<float> g_win; static int g_hitchLines; static double g_sumStart;
static int g_hitches; static double g_worst;
static std::vector<std::pair<std::wstring, std::wstring>> g_cvars;
static double g_targetMs; static int g_hz = 60; static double g_curLimit = -1; static double g_ema = 0;
static void* g_cvLoadLimit; static void* g_cvActorsLimit;
static double g_paceEma = 0;


// The game (menus, map loads, cutscenes) can set some settings back: every ~2 s check the numeric ones
// and put back any that changed. Only touches a setting when its value differs.
static std::vector<std::pair<void*, std::wstring>> g_guard;
static int g_guardLines = 0;
static void GuardInit() {
    for (auto& kv : g_cvars) {
        const std::wstring& v = kv.second;
        if (v.empty() || !(iswdigit(v[0]) || v[0] == L'-' || v[0] == L'.')) continue;
        // these two are driven every frame by the adaptive streaming: never guard them
        if (kv.first == L"s.LevelStreamingActorsUpdateTimeLimit" || kv.first == L"s.AsyncLoadingTimeLimit") continue;
        if (void* p = FindCVar(kv.first.c_str())) if (!(CVarFlags(p) & 0x4)) g_guard.push_back({ p, kv.first + L"=" + v });
    }
}
struct GuardHit { double t0 = 0; int n = 0; bool off = false; };
static std::vector<GuardHit> g_guardHits;
static void GuardCheck() {
    if (g_guardHits.size() != g_guard.size()) g_guardHits.resize(g_guard.size());
    double now_ms = NowMs();
    for (size_t i = 0; i < g_guard.size(); i++) {
        auto& g = g_guard[i]; auto& h = g_guardHits[i];
        if (h.off) continue;
        size_t eq = g.second.find(L'=');
        std::wstring name = g.second.substr(0, eq), val = g.second.substr(eq + 1);
        float want = (float)_wtof(val.c_str()), now = CVarGet(g.first);
        if (fabsf(now - want) <= 0.001f) continue;
        // another mod (Ultra+ dynamic quality, etc.) keeps driving this setting: stop fighting it
        if (now_ms - h.t0 > 60000.0) { h.t0 = now_ms; h.n = 0; }
        if (++h.n >= 3) {
            h.off = true;
            Log("guard: %s keeps being changed (now %g) by the game or another mod: left to it, no longer guarded", W2U(name).c_str(), now);
            continue;
        }
        CVarSet(g.first, val.c_str());
        if (g_guardLines < 50) { g_guardLines++; Log("guard: the game changed %s to %g, set back to %s", W2U(name).c_str(), now, W2U(val).c_str()); }
    }
}
static void ApplyCVars() {
    int ok = 0;
    for (auto& kv : g_cvars) {
        std::wstring v = kv.second;
        if (kv.first == L"r.Streaming.PoolSize" && _wcsicmp(v.c_str(), L"auto") == 0) {
            uint64_t vram = DedicatedVramMB();
            uint64_t pool = vram ? std::min<uint64_t>(16000, std::max<uint64_t>(3000, vram / 2)) : 0;
            if (!pool) { Log("cvar r.Streaming.PoolSize=auto: VRAM unknown, left as the game has it"); continue; }
            Log("vram: %llu MB -> texture pool %llu MB", (unsigned long long)vram, (unsigned long long)pool);
            v = std::to_wstring(pool);
        }
        ok += SetCVar(kv.first.c_str(), v.c_str());
    }
    Log("engine: %d of %zu settings applied", ok, g_cvars.size());
    if (g_guard.empty()) GuardInit();
    // VRR (G-Sync / FreeSync): keep the frame rate inside the VRR range, just under the refresh rate
    // refresh rate of the monitor the game window is on (any monitor, any refresh rate)
    {
        struct Ctx { DWORD pid; HWND best; LONG area; } c{ GetCurrentProcessId(), nullptr, 0 };
        EnumWindows([](HWND h, LPARAM lp) -> BOOL {
            auto* c = (Ctx*)lp; DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
            if (pid != c->pid || !IsWindowVisible(h)) return TRUE;
            RECT r; GetWindowRect(h, &r); LONG a = (r.right - r.left) * (r.bottom - r.top);
            if (a > c->area) { c->area = a; c->best = h; }
            return TRUE; }, (LPARAM)&c);
        HMONITOR mon = c.best ? MonitorFromWindow(c.best, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFOEXW mi{}; mi.cbSize = sizeof mi;
        DEVMODEW dm{}; dm.dmSize = sizeof dm;
        if (GetMonitorInfoW(mon, &mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) {
            g_hz = (int)dm.dmDisplayFrequency;
            if (C.targetMs <= 0) g_targetMs = 1000.0 / g_hz;
        }
    }
    int cap = IniInt(L"VRR", L"FpsCap", 0);
    if (IniInt(L"VRR", L"Enable", 1) && cap >= 0) {
        if (cap == 0) cap = (int)floor(g_hz - (double)g_hz * g_hz / 3600.0);   // same formula NVIDIA Reflex uses (240 Hz -> 224)
        wchar_t b[32]; swprintf(b, 32, L"%d", cap);
        // the Reflex limiter needs an NVIDIA card with Reflex; on AMD/Intel the engine's limiter is used
        bool nvidia = GetModuleHandleW(L"nvapi64.dll") != nullptr;
        bool reflex = IniInt(L"VRR", L"ReflexLimiter", 1) != 0 && nvidia;
        if (reflex) SetCVar(L"t.Streamline.Reflex.HandleMaxTickRate", L"1", true);
        SetCVar(L"t.MaxFPS", b, true);
        Log("vrr: game monitor %d Hz -> frame cap %d fps (%s)", g_hz, cap, reflex ? "NVIDIA Reflex limiter, low latency" : "engine limiter");
    }
}

static uint64_t g_lastSpike;
static void Adaptive(double frameMs) {
    if (!g_cvLoadLimit) return;
    if (frameMs > 250) return;                       // loading/pause frames don't count
    if (g_ema > 0 && frameMs > g_ema * 1.8 && frameMs > g_ema + 4) g_lastSpike = g_frames;
    g_ema = g_ema == 0 ? frameMs : g_ema * 0.9 + frameMs * 0.1;
    if (g_frames % 15) return;
    // loading may use a share of the real frame time (the game thread waits on the GPU/render
    // thread for most of it); right after a spike it backs off to the minimum for one second
    double lim = (g_frames - g_lastSpike < 120) ? C.minMs : std::min(C.maxMs, std::max(C.minMs, g_ema * 0.45));
    if (g_targetMs > 0 && g_ema > g_targetMs * 2.5) lim = C.minMs;   // already far over the target: no extra work
    lim = std::round(lim * 4) / 4;                   // 0.25 ms steps
    if (fabs(lim - g_curLimit) < 0.25) return;
    g_curLimit = lim;
    wchar_t b[32]; swprintf(b, 32, L"%.2f", lim);
    CVarSet(g_cvLoadLimit, b);
    if (g_cvActorsLimit) { swprintf(b, 32, L"%.2f", std::max(1.0, lim * 0.66)); CVarSet(g_cvActorsLimit, b); }
}

static void Stats(double frameMs) {
    if (frameMs >= 1000) {   // the game thread was blocked (loading screen, door, blocking load)
        if (g_hitchLines < C.maxHitchLines) { g_hitchLines++; Log("blocked: %.2f s without a frame (frame %llu): loading screen or blocking load", frameMs / 1000.0, (unsigned long long)g_frames); }
        return;
    }
    g_win.push_back((float)frameMs);
    if (frameMs >= C.hitchMs) {
        g_hitches++; g_worst = std::max(g_worst, frameMs);
        if (g_hitchLines < C.maxHitchLines) { g_hitchLines++; Log("hitch: %.1f ms (frame %llu, loading budget %.2f ms)", frameMs, (unsigned long long)g_frames, g_curLimit); }
    }
    double now = NowMs();
    if (now - g_sumStart >= C.summarySec * 1000.0 && g_win.size() > 10) {
        std::vector<float> s = g_win; std::sort(s.begin(), s.end());
        double sum = 0; for (float f : s) sum += f;
        size_t n1 = std::max<size_t>(1, s.size() / 100); double low = 0; for (size_t i = s.size() - n1; i < s.size(); i++) low += s[i]; low /= n1;
        Log("summary: %zu frames, avg %.2f ms (%.0f fps), 1%% low %.2f ms, p99 %.2f ms, hitches %d (worst %.1f ms), async frees %llu (%llu MB)",
            s.size(), sum / s.size(), 1000.0 / (sum / s.size()), low, s[s.size() * 99 / 100], g_hitches, g_worst,
            (unsigned long long)g_fcount.load(), (unsigned long long)(g_fbytes.load() >> 20));
        PwSummary();
        g_win.clear(); g_hitches = 0; g_worst = 0; g_sumStart = now;
    }
}

static void hkTick(void* self, float dt, bool idle) {
    double now = NowMs();
    g_frames++;
    if (g_frames == 1) {
        g_gameTid = GetCurrentThreadId();
        Log("game: first engine tick on thread %lu", g_gameTid);
        if (C.engine) ApplyCVars();
        if (C.adaptive) {
            g_cvLoadLimit = FindCVar(L"s.AsyncLoadingTimeLimit");
            g_cvActorsLimit = FindCVar(L"s.LevelStreamingActorsUpdateTimeLimit");
            Log("adaptive streaming: target %.2f ms, loading budget %.2f..%.2f ms%s", g_targetMs, C.minMs, C.maxMs, g_cvLoadLimit ? "" : " (cvar missing: off)");
        }
        if (C.threads) CloseHandle(CreateThread(nullptr, 0, [](LPVOID) -> DWORD {
            BoostThreads(true);
            for (;;) { Sleep(10000); BoostThreads(false); }   // new render/RHI threads after a mode change
        }, nullptr, 0, nullptr));
        g_sumStart = now;
    } else if (g_frames == 600 && C.engine) {
        // plugins and the game's own settings menu may (re)register or reset cvars after the first frames
        for (auto& kv : g_cvars) if (kv.first != L"r.Streaming.PoolSize") SetCVar(kv.first.c_str(), kv.second.c_str(), true);
        Log("engine: settings re-applied after startup");
    } else if (C.engine && g_frames > 600 && g_frames % 300 == 0) {
        GuardCheck();
    }

    if (g_lastTick >= 0) {
        double frameMs = now - g_lastTick;
        if (C.adaptive) Adaptive(frameMs);
        Stats(frameMs);
        if (C.pace && frameMs < 250) {
            g_paceEma = g_paceEma == 0 ? frameMs : g_paceEma * 0.95 + frameMs * 0.05;
            double early = g_paceEma - frameMs;
            if (early > 0.05) {
                double until = now + std::min(early, C.paceMaxWait);
                while (NowMs() < until) YieldProcessor();
                now = NowMs();
            }
        }
    }
    g_lastTick = now;
    oTick(self, dt, idle);
}

// ---------------------------------------------------------------- init
static const char* SIG_TICK = "48 8B C4 44 88 40 18 53 57 41 54 41 56 48 81 EC B8 00 00 00 0F 29 70 B8 0F 57 C0 0F 28 F1 45 0F B6 F0 0F 2F F0 4C 8B E1";
static const char* SIG_CMSETUP = "48 83 EC 38 48 83 3D ?? ?? ?? ?? 00 0F 85 ?? ?? ?? ?? B9 10 01 00 00";
static const uint32_t RVA_TICK = 0x433CE60;

static DWORD WINAPI InitThread(LPVOID) {
    // target frame time from the display refresh rate
    g_targetMs = C.targetMs;
    if (g_targetMs <= 0) {
        DEVMODEW dm{}; dm.dmSize = sizeof dm;
        int hz = EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1 ? (int)dm.dmDisplayFrequency : 60;
        g_targetMs = 1000.0 / hz;
    }
    {
        DEVMODEW dm{}; dm.dmSize = sizeof dm;
        if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) g_hz = (int)dm.dmDisplayFrequency;
    }

    MH_Initialize();
    PwStart();
    if (C.freeAsync) {
        g_fev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        void* vf = (void*)GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "VirtualFree");
        if (vf && MH_CreateHook(vf, (void*)hkVirtualFree, (void**)&oVirtualFree) == MH_OK && MH_EnableHook(vf) == MH_OK) {
            void* va = (void*)GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "VirtualAlloc");
            if (va && MH_CreateHook(va, (void*)hkVirtualAlloc, (void**)&oVirtualAlloc) == MH_OK) MH_EnableHook(va);
            CloseHandle(CreateThread(nullptr, 0, FreeWorker, nullptr, 0, nullptr));
            Log("free async: blocks of %zu MB and more freed in the background", C.freeMin >> 20);
        } else Log("free async: hook failed, off");
    }
    if (!InitImage()) { Log("init: no .text section, nothing done"); return 0; }
    // console manager singleton
    auto cm = FindSig(SIG_CMSETUP, 2);
    if (cm.size() == 1) g_cmSingleton = (void***)Rip(cm[0] + 4, 3, 8);
    Log("init: console manager %s", g_cmSingleton ? "found" : "NOT found (engine settings off)");
    if (!g_cmSingleton) C.engine = C.adaptive = false;

    // engine tick
    uint8_t* tick = nullptr;
    auto t = FindSig(SIG_TICK, 2);
    if (t.size() == 1) tick = t[0];
    else {   // another mod (UE4SS) may already have patched the first bytes: check the rest at the known address
        uint8_t* p = g_base + RVA_TICK; Sig s = ParseSig(SIG_TICK);
        if (InText(p) && (p[0] == 0xE9 || p[0] == 0xFF || p[0] == 0x48) && MatchAt(p, s, 16)) tick = p;
    }
    // wait for static init (and any packer) to finish before touching code
    for (int i = 0; i < 6000 && g_cmSingleton && !*g_cmSingleton; i++) Sleep(10);
    if (tick) {
        if (MH_CreateHook(tick, (void*)hkTick, (void**)&oTick) == MH_OK && MH_EnableHook(tick) == MH_OK) Log("init: engine tick hooked at +0x%llx", (unsigned long long)(tick - g_base));
        else { Log("init: engine tick hook FAILED"); tick = nullptr; }
    } else Log("init: engine tick NOT found (game updated?): engine settings, adaptive streaming and stats off");
    return 0;
}

static void Startup() {
    QueryPerformanceFrequency(&g_qpf); QueryPerformanceCounter(&g_qp0);
    wchar_t p[MAX_PATH]; GetModuleFileNameW(g_self, p, MAX_PATH);
    g_dir = p; g_dir = g_dir.substr(0, g_dir.find_last_of(L"\\/"));
    g_ini = g_dir + L"\\" FIX_NAME L".ini";
    std::wstring log = g_dir + L"\\" FIX_NAME L".log", prev = g_dir + L"\\" FIX_NAME L".prev.log";
    MoveFileExW(log.c_str(), prev.c_str(), MOVEFILE_REPLACE_EXISTING);
    g_log = _wfopen(log.c_str(), L"w");
    if (!g_log) { wchar_t lad[MAX_PATH]; if (GetEnvironmentVariableW(L"LOCALAPPDATA", lad, MAX_PATH)) {
        std::wstring d = std::wstring(lad) + L"\\" FIX_NAME; CreateDirectoryW(d.c_str(), nullptr); g_log = _wfopen((d + L"\\" FIX_NAME L".log").c_str(), L"w"); } }
    if (GetFileAttributesW(g_ini.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (FILE* f = _wfopen(g_ini.c_str(), L"wb")) { fwrite(DEFAULT_INI, 1, sizeof(DEFAULT_INI) - 1, f); fclose(f); }
    }
    Log("RoboCopStutterFix " FIX_VER " - %s", W2U(g_ini).c_str());
    LoadCfg();
    g_cvars = IniSection(L"CVars");
    CheckSCSKiller();
    CheckUltraPlus();
    if (g_uplus) {
        std::vector<std::pair<std::wstring, std::wstring>> keep; std::string left;
        for (auto& kv : g_cvars) { if (YieldToUltraPlus(kv.first)) { if (!left.empty()) left += ", "; left += W2U(kv.first); } else keep.push_back(kv); }
        if (!left.empty()) Log("ultra+: %zu image/lighting settings left to Ultra+ (set them in UltraPlusConfig.ini): %s", g_cvars.size() - keep.size(), left.c_str());
        g_cvars.swap(keep);
    }

    if (C.engineIni) WriteEngineIni();
    if (C.timer) SetTimerRes();
    if (C.procPrio == 1) SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
    else if (C.procPrio == 2) SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);

    CloseHandle(CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr));
}


// ---------------------------------------------------------------- SCSKiller
// SCSKiller (d3d12.dll) and this fix split the work: SCSKiller owns shaders/PSOs and D3D12
// memory (its traversal pool); this fix owns the engine (streaming, GC, loading budget,
// threads, timer, VRR). scskiller.cfg is signed by SCSKiller, so it is only read here, never written.
static void CheckSCSKiller() {
    std::wstring cfg = g_dir + L"\\scskiller.cfg";
    FILE* f = _wfopen(cfg.c_str(), L"rb");
    if (!f) { Log("scskiller: not installed in this folder (this fix works alone)"); return; }
    g_scsk = true;
    char line[512]; std::string mode = "?", sub = "0", uav = "0", pool = "?";
    while (fgets(line, sizeof line, f)) {
        std::string l(line); while (!l.empty() && (l.back() == '\n' || l.back() == '\r' || l.back() == ' ')) l.pop_back();
        auto val = [&](const char* k) { size_t n = strlen(k); return l.compare(0, n, k) == 0 ? l.substr(n) : std::string(); };
        std::string v;
        if (!(v = val("mode=")).empty()) mode = v;
        else if (!(v = val("traversal_suballocate=")).empty()) sub = v;
        else if (!(v = val("traversal_uav_buffers=")).empty()) uav = v;
        else if (!(v = val("traversal_max_pool_mb=")).empty()) pool = v;
    }
    fclose(f);
    bool loaded = GetModuleHandleW(L"d3d12.dll") != nullptr;
    Log("scskiller: found (mode %s, traversal fix %s, UAV buffers %s, pool up to %s MB): it handles shaders and D3D12 memory, this fix handles the engine side",
        mode.c_str(), sub == "1" ? "ON" : "OFF", uav == "1" ? "on" : "off", pool.c_str());
    if (sub != "1") Log("scskiller: its traversal stutter fix is OFF: D3D12 memory stays with the game's own pools (set by this fix), SCSKiller only does shaders");
    (void)loaded;
}

// ---------------------------------------------------------------- Ultra+
// Ultra+ (UE4SS + ~UltraPlus pak) sets image, Lumen, reflection and LOD settings, some of them
// changed at runtime by its dynamic FPS manager. With Ultra+ installed this fix leaves those to it
// and keeps the engine side (streaming, loading, GC, threads, timer, VRR, Reflex).
// [Compat] UltraPlus = auto (detect) / 1 (always yield) / 0 (never yield: this fix sets everything)
static bool DirExists(const std::wstring& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
static void CheckUltraPlus() {
    wchar_t mode[16] = L"auto"; GetPrivateProfileStringW(L"Compat", L"UltraPlus", L"auto", mode, 16, g_ini.c_str());
    bool ue4ss = DirExists(g_dir + L"\\ue4ss\\Mods\\UltraPlusExtensions") || DirExists(g_dir + L"\\Mods\\UltraPlusExtensions");
    bool pak = false;
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((g_dir + L"\\..\\..\\Content\\Paks\\~mods\\*UltraPlus*.pak").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) { pak = true; FindClose(h); }
    bool found = ue4ss || pak;
    if (_wcsicmp(mode, L"0") == 0) g_uplus = false;
    else if (_wcsicmp(mode, L"1") == 0) g_uplus = true;
    else g_uplus = found;
    if (found) Log("ultra+: found (%s%s%s)%s", ue4ss ? "UE4SS mod" : "", ue4ss && pak ? " + " : "", pak ? "pak" : "",
                   g_uplus ? ": it handles image/lighting, this fix handles streaming, loading, GC, threads, VRR" : ": [Compat] UltraPlus=0, this fix sets everything");
    else Log("ultra+: not installed%s", g_uplus ? " ([Compat] UltraPlus=1: yielding anyway)" : "");
}
static bool YieldToUltraPlus(const std::wstring& n) {
    static const wchar_t* P[] = { L"r.FilmGrain", L"r.Tonemapper.", L"r.MotionBlur", L"r.DefaultFeature.MotionBlur", L"r.SceneColorFringe",
        L"r.DepthOfField", L"r.ReflectionMethod", L"r.Lumen.", L"r.Bloom", L"r.LensFlare", L"r.VolumetricFog" };
    // LOD / view distance (less pop-in) stays with this fix: Ultra+ leaves them at "game" by default,
    // and if it does set them the guard notices and stops after a few tries.
    for (auto p : P) if (_wcsnicmp(n.c_str(), p, wcslen(p)) == 0) return true;
    return false;
}

// ---------------------------------------------------------------- dsound proxy
static HMODULE g_real;
static FARPROC Real(const char* name) {
    if (!g_real) {
        wchar_t sys[MAX_PATH]; GetSystemDirectoryW(sys, MAX_PATH);
        g_real = LoadLibraryW((std::wstring(sys) + L"\\dsound.dll").c_str());
    }
    return g_real ? GetProcAddress(g_real, name) : nullptr;
}
#define FWD(name, ...) auto f = (HRESULT(WINAPI*)(__VA_ARGS__))Real(name); if (!f) return E_FAIL;
extern "C" {
HRESULT WINAPI P_DirectSoundCreate(void* a, void* b, void* c) { FWD("DirectSoundCreate", void*, void*, void*) return f(a, b, c); }
HRESULT WINAPI P_DirectSoundCreate8(void* a, void* b, void* c) { FWD("DirectSoundCreate8", void*, void*, void*) return f(a, b, c); }
HRESULT WINAPI P_DirectSoundCaptureCreate(void* a, void* b, void* c) { FWD("DirectSoundCaptureCreate", void*, void*, void*) return f(a, b, c); }
HRESULT WINAPI P_DirectSoundCaptureCreate8(void* a, void* b, void* c) { FWD("DirectSoundCaptureCreate8", void*, void*, void*) return f(a, b, c); }
HRESULT WINAPI P_DirectSoundEnumerateA(void* a, void* b) { FWD("DirectSoundEnumerateA", void*, void*) return f(a, b); }
HRESULT WINAPI P_DirectSoundEnumerateW(void* a, void* b) { FWD("DirectSoundEnumerateW", void*, void*) return f(a, b); }
HRESULT WINAPI P_DirectSoundCaptureEnumerateA(void* a, void* b) { FWD("DirectSoundCaptureEnumerateA", void*, void*) return f(a, b); }
HRESULT WINAPI P_DirectSoundCaptureEnumerateW(void* a, void* b) { FWD("DirectSoundCaptureEnumerateW", void*, void*) return f(a, b); }
HRESULT WINAPI P_GetDeviceID(void* a, void* b) { FWD("GetDeviceID", void*, void*) return f(a, b); }
HRESULT WINAPI P_DllGetClassObject(void* a, void* b, void* c) { FWD("DllGetClassObject", void*, void*, void*) return f(a, b, c); }
HRESULT WINAPI P_DllCanUnloadNow() { return S_FALSE; }
HRESULT WINAPI P_DirectSoundFullDuplexCreate(void* a, void* b, void* c, void* d, void* e, DWORD g, void* h, void* i, void* j, void* k) {
    FWD("DirectSoundFullDuplexCreate", void*, void*, void*, void*, void*, DWORD, void*, void*, void*, void*) return f(a, b, c, d, e, g, h, i, j, k); }
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h; DisableThreadLibraryCalls(h);
        // only inside the game itself
        wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
        const wchar_t* n = wcsrchr(exe, L'\\'); n = n ? n + 1 : exe;
        if (_wcsnicmp(n, L"RoboCop", 7) == 0) Startup();
    }
    return TRUE;
}
