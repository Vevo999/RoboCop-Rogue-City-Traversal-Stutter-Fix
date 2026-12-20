// prewarm_win.h - runs the traversal pre-warm inside the game (Windows side of prewarm_core.h).
// When the game starts reading a mission's level (.umap) from the .ucas files, a low-priority
// background thread reads, ahead of the player, every byte that mission's levels and the assets
// they import live in, so Windows already has them in RAM (standby cache) when a new area streams in.
#pragma once
#include "prewarm_core.h"

static pw::Index g_pw;
static std::atomic<bool> g_pwReady{ false };
static std::atomic<int> g_pwWant{ -1 };
static HANDLE g_pwEvent;
static std::vector<std::wstring> g_pwPaths;           // .ucas path per toc
static std::vector<std::vector<uint8_t>> g_pwWarm;     // per toc: 1 MB pages already read
static thread_local bool t_pwOwn = false;
struct PwHandle { std::atomic<HANDLE> h{ nullptr }; std::atomic<int> file{ -1 }; wchar_t name[64]{}; };
static PwHandle g_pwH[32];
static std::atomic<uint64_t> g_pwReads{ 0 }, g_pwBytes{ 0 }, g_pwHitBytes{ 0 };
static std::atomic<long long> g_pwLastGame{ 0 };
static struct { bool enable = true, startup = true; double maxGB = 0, reserveGB = 6, startupSec = 5, mbps = 150; int sharedMax = 3; } PW;
static std::atomic<bool> g_pwStartupRun{ false };

static HANDLE(WINAPI* oCreateFileW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static BOOL(WINAPI* oReadFile)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);

static int PwFileIndex(const wchar_t* name) {             // name: "pakchunk9-Windows.ucas"
    std::string n; for (const wchar_t* p = name; *p && *p != L'.'; p++) n.push_back((char)towlower(*p));
    for (size_t i = 0; i < g_pw.tocs.size(); i++) if (g_pw.tocs[i].name == n) return (int)i;
    return -1;
}
static void PwRegister(HANDLE h, const wchar_t* path) {
    const wchar_t* base = wcsrchr(path, L'\\'); const wchar_t* b2 = wcsrchr(path, L'/');
    if (b2 > base) base = b2;
    base = base ? base + 1 : path;
    for (auto& s : g_pwH) {
        HANDLE z = nullptr;
        if (s.h.load() == h) return;
        if (s.h.load() == nullptr) {
            wcsncpy(s.name, base, 63);
            s.file = g_pwReady ? PwFileIndex(s.name) : -1;
            if (s.h.compare_exchange_strong(z, h)) return;
        }
    }
}
static bool EndsWithUcas(const wchar_t* p) {
    size_t n = wcslen(p); return n > 5 && _wcsicmp(p + n - 5, L".ucas") == 0;
}
static HANDLE WINAPI hkCreateFileW(LPCWSTR fn, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD fl, HANDLE tpl) {
    HANDLE h = oCreateFileW(fn, acc, share, sa, disp, fl, tpl);
    if (h != INVALID_HANDLE_VALUE && fn && !t_pwOwn && EndsWithUcas(fn)) PwRegister(h, fn);
    return h;
}
static BOOL WINAPI hkReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD rd, LPOVERLAPPED ov) {
    if (ov && g_pwReady && !t_pwOwn) {
        for (auto& s : g_pwH) {
            HANDLE sh = s.h.load(std::memory_order_relaxed);
            if (!sh) break;
            if (sh != h) continue;
            int f = s.file.load(std::memory_order_relaxed);
            if (f >= 0) {
                uint64_t off = ov->Offset | ((uint64_t)ov->OffsetHigh << 32);
                g_pwReads++; g_pwBytes += n;
                { LARGE_INTEGER q; QueryPerformanceCounter(&q); g_pwLastGame.store(q.QuadPart, std::memory_order_relaxed); }
                size_t pg = (size_t)(off >> 20);
                if (pg < g_pwWarm[f].size() && g_pwWarm[f][pg]) g_pwHitBytes += n;
                int g = pw::FindTrigger(g_pw, f, off);
                if (g >= 0 && g_pwWant.load(std::memory_order_relaxed) != g) { g_pwWant = g; SetEvent(g_pwEvent); }
            }
            break;
        }
    }
    return oReadFile(h, buf, n, rd, ov);
}

static std::wstring PwPaksDir() {
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring d = exe; d = d.substr(0, d.find_last_of(L"\\/"));          // ...\Game\Binaries\Win64
    for (int i = 0; i < 2; i++) d = d.substr(0, d.find_last_of(L"\\/"));    // ...\Game
    return d + L"\\Content\\Paks";
}
static bool PwReadAll(const std::wstring& p, std::vector<uint8_t>& out) {
    t_pwOwn = true;
    HANDLE h = (oCreateFileW ? oCreateFileW : CreateFileW)(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz; GetFileSizeEx(h, &sz); out.resize((size_t)sz.QuadPart);
    DWORD got = 0; size_t at = 0; bool ok = true;
    while (at < out.size()) { DWORD want = (DWORD)std::min<size_t>(out.size() - at, 64u << 20); if (!ReadFile(h, out.data() + at, want, &got, nullptr) || !got) { ok = false; break; } at += got; }
    CloseHandle(h); return ok;
}
static bool PwReadAt(HANDLE h, uint64_t off, void* buf, DWORD n, DWORD& got) {
    OVERLAPPED o{}; o.Offset = (DWORD)off; o.OffsetHigh = (DWORD)(off >> 32);
    got = 0; return ReadFile(h, buf, n, &got, &o) || GetLastError() == ERROR_HANDLE_EOF;
}
static std::wstring PwStateFile() { return g_dir + L"\\" FIX_NAME L".prewarm.txt"; }

static bool PwWarmGroup(int g, std::vector<HANDLE>& hs, std::vector<uint8_t>& buf, double maxSec) {
    const pw::Group& G = g_pw.groups[g];
    MEMORYSTATUSEX ms{ sizeof ms }; GlobalMemoryStatusEx(&ms);
    double avail = (double)ms.ullAvailPhys - PW.reserveGB * 1073741824.0;
    double cap = PW.maxGB > 0 ? PW.maxGB * 1073741824.0 : (double)ms.ullTotalPhys * 0.40;
    uint64_t budget = (uint64_t)std::max(0.0, std::min(avail, cap));
    if (budget < (64ull << 20)) { Log("prewarm: %s skipped: only %.1f GB of free RAM", G.name.c_str(), ms.ullAvailPhys / 1073741824.0); return true; }
    uint64_t planned = 0; auto plan = pw::Plan(G.ranges, budget, planned);
    LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0);
    uint64_t readB = 0, skipped = 0; bool full = true, timeUp = false;
    for (auto& r : plan) {
        if (timeUp) break;
        if (g_pwWant.load() != g && g_pwWant.load() >= 0) { full = false; break; }   // player moved to another mission
        if (r.file >= hs.size() || hs[r.file] == INVALID_HANDLE_VALUE) continue;
        auto& warm = g_pwWarm[r.file];
        for (uint64_t at = r.off & ~((1ull << 20) - 1); at < r.off + r.len; at += 1ull << 20) {
            size_t pg = (size_t)(at >> 20);
            if (pg < warm.size() && warm[pg]) { skipped += 1ull << 20; continue; }
            if (maxSec > 0) { LARGE_INTEGER tn; QueryPerformanceCounter(&tn); if ((double)(tn.QuadPart - t0.QuadPart) / g_qpf.QuadPart >= maxSec) { timeUp = true; full = false; break; } }
            // never compete with the game: wait while it is reading its own files, and cap our speed
            for (int w = 0; w < 100; w++) {                              // up to 5 s
                LARGE_INTEGER tn; QueryPerformanceCounter(&tn);
                if ((tn.QuadPart - g_pwLastGame.load()) * 1000 / g_qpf.QuadPart >= 250) break;   // game quiet for 250 ms
                Sleep(50); t0.QuadPart += (LONGLONG)(g_qpf.QuadPart / 20);   // waiting doesn't count for the speed cap
            }
            if (PW.mbps > 0) {
                LARGE_INTEGER tn; QueryPerformanceCounter(&tn);
                double el = (double)(tn.QuadPart - t0.QuadPart) / g_qpf.QuadPart, should = readB / (PW.mbps * 1048576.0);
                if (should > el) Sleep((DWORD)((should - el) * 1000));
            }
            DWORD got; if (!PwReadAt(hs[r.file], at, buf.data(), 1u << 20, got)) break;
            readB += got;
            if (pg < warm.size()) warm[pg] = 1;
        }
    }
    QueryPerformanceCounter(&t1);
    double sec = (double)(t1.QuadPart - t0.QuadPart) / g_qpf.QuadPart;
    Log("prewarm: mission %s%s: %zu packages, %.0f MB planned (of %.0f MB, budget %.0f MB): read %.0f MB in %.1f s (%.0f MB/s), %.0f MB already warm",
        G.name.c_str(), full ? "" : (timeUp ? " (menu time limit reached, rest when the mission loads)" : " (stopped: another mission started)"), G.packages, planned / 1048576.0, G.bytes / 1048576.0, budget / 1048576.0, readB / 1048576.0, sec, sec > 0 ? readB / 1048576.0 / sec : 0.0, skipped / 1048576.0);
    return full;
}

static DWORD WINAPI PrewarmThread(LPVOID) {
    t_pwOwn = true;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);   // low CPU; its file handles get low disk priority
    LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0);
    std::wstring dir = PwPaksDir();
    std::vector<std::pair<std::string, std::vector<uint8_t>>> tocs;
    WIN32_FIND_DATAW fd; HANDLE fh = FindFirstFileW((dir + L"\\*.utoc").c_str(), &fd);
    if (fh == INVALID_HANDLE_VALUE) { Log("prewarm: no .utoc in %s, off", W2U(dir).c_str()); return 0; }
    do {
        std::wstring n = fd.cFileName, p = dir + L"\\" + n;
        std::vector<uint8_t> b; if (!PwReadAll(p, b)) continue;
        std::string a = W2U(n.substr(0, n.size() - 5));
        tocs.push_back({ a, std::move(b) });
        g_pwPaths.push_back(dir + L"\\" + n.substr(0, n.size() - 5) + L".ucas");
    } while (FindNextFileW(fh, &fd));
    FindClose(fh);
    std::vector<HANDLE> hs;
    for (auto& p : g_pwPaths) {
        HANDLE h = (oCreateFileW ? oCreateFileW : CreateFileW)(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) { FILE_IO_PRIORITY_HINT_INFO io{}; io.PriorityHint = IoPriorityHintLow; SetFileInformationByHandle(h, FileIoPriorityHintInfo, &io, sizeof io); }
        hs.push_back(h);
    }
    auto reader = [&](int ti, uint64_t off, uint64_t len, std::vector<uint8_t>& out) {
        if (ti < 0 || (size_t)ti >= hs.size() || hs[ti] == INVALID_HANDLE_VALUE || len > (256ull << 20)) return false;
        out.resize((size_t)len); DWORD got = 0; uint64_t at = 0;
        while (at < len) { if (!PwReadAt(hs[ti], off + at, out.data() + at, (DWORD)std::min<uint64_t>(len - at, 16u << 20), got) || !got) return false; at += got; }
        return true;
    };
    bool ok = pw::Build(g_pw, tocs, reader, PW.sharedMax);
    tocs.clear(); tocs.shrink_to_fit();
    QueryPerformanceCounter(&t1);
    if (!ok) { Log("prewarm: no missions found in the game files (%s), off", g_pw.error.c_str()); return 0; }
    g_pwWarm.resize(g_pw.tocs.size());
    for (size_t i = 0; i < hs.size(); i++) {
        LARGE_INTEGER sz{}; if (hs[i] != INVALID_HANDLE_VALUE) GetFileSizeEx(hs[i], &sz);
        g_pwWarm[i].assign((size_t)(sz.QuadPart >> 20) + 1, 0);
    }
    uint64_t total = 0; for (auto& g : g_pw.groups) total += g.bytes;
    Log("prewarm: game files read in %.2f s: %zu containers, %zu packages, %llu import links, %zu missions (%.1f GB of mission data)%s%s",
        (double)(t1.QuadPart - t0.QuadPart) / g_qpf.QuadPart, g_pw.tocs.size(), g_pw.pkgs.size(), (unsigned long long)g_pw.importLinks,
        g_pw.groups.size(), total / 1073741824.0, g_pw.error.empty() ? "" : " - notes: ", g_pw.error.c_str());
    if (!g_pw.importLinks) Log("prewarm: package imports not readable: only the levels themselves are pre-warmed");
    // handles the game opened before our hook
    for (auto& s : g_pwH) if (s.h.load()) s.file = PwFileIndex(s.name);
    for (uintptr_t v = 4; v < 0x20000; v += 4) {
        HANDLE h = (HANDLE)v;
        if (GetFileType(h) != FILE_TYPE_DISK) continue;
        wchar_t p[MAX_PATH]; DWORD n = GetFinalPathNameByHandleW(h, p, MAX_PATH, 0);
        if (n && n < MAX_PATH && EndsWithUcas(p) && std::find(hs.begin(), hs.end(), h) == hs.end()) PwRegister(h, p);
    }
    for (auto& s : g_pwH) if (s.h.load() && s.file < 0) s.file = PwFileIndex(s.name);
    int known = 0; for (auto& s : g_pwH) if (s.h.load() && s.file >= 0) known++;
    g_pwReady = true;
    Log("prewarm: watching %d game file handles for level loads", known);
    for (auto& G : g_pw.groups) Log("prewarm: mission %s: %zu packages only it uses, %.0f MB", G.name.c_str(), G.packages, G.bytes / 1048576.0);
    if (PW.startup) {
        if (FILE* f = _wfopen(PwStateFile().c_str(), L"r")) {
            char line[32] = {}; if (fgets(line, sizeof line, f)) {
                std::string m(line); while (!m.empty() && (m.back() == '\n' || m.back() == '\r')) m.pop_back();
                for (size_t g = 0; g < g_pw.groups.size(); g++) if (g_pw.groups[g].name == m && g_pwWant.load() < 0) { g_pwStartupRun = true; g_pwWant = (int)g; Log("prewarm: last session was in mission %s, warming it now", m.c_str()); SetEvent(g_pwEvent); }
            }
            fclose(f);
        }
    }
    std::vector<uint8_t> buf(1u << 20);
    std::vector<char> done(g_pw.groups.size(), 0);
    for (;;) {
        WaitForSingleObject(g_pwEvent, INFINITE);
        int g = g_pwWant.load();
        if (g < 0 || (size_t)g >= done.size() || done[g]) continue;
        bool startupRun = g_pwStartupRun.exchange(false);
        if (!startupRun) if (FILE* f = _wfopen(PwStateFile().c_str(), L"w")) { fprintf(f, "%s\n", g_pw.groups[g].name.c_str()); fclose(f); }
        done[g] = PwWarmGroup(g, hs, buf, startupRun ? PW.startupSec : 0) ? 1 : 0;
        if (!done[g] && startupRun) g_pwWant = -1;   // the real level load warms the rest
    }
}

static void PwLoadCfg() {
    PW.enable = IniInt(L"Prewarm", L"Enable", 0) != 0;
    PW.startup = IniInt(L"Prewarm", L"Startup", 1) != 0;
    PW.maxGB = IniF(L"Prewarm", L"MaxGB", 0);
    PW.reserveGB = IniF(L"Prewarm", L"ReserveGB", 6);
    PW.startupSec = IniF(L"Prewarm", L"StartupMaxSec", 5);
    PW.mbps = IniF(L"Prewarm", L"MaxMBps", 150);
    PW.sharedMax = IniInt(L"Prewarm", L"SharedMax", 3);
}
static void PwStart() {
    PwLoadCfg();
    if (!PW.enable) { Log("prewarm: off"); return; }
    g_pwEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
    void* cf = (void*)GetProcAddress(kb, "CreateFileW");
    void* rf = (void*)GetProcAddress(kb, "ReadFile");
    bool a = cf && MH_CreateHook(cf, (void*)hkCreateFileW, (void**)&oCreateFileW) == MH_OK && MH_EnableHook(cf) == MH_OK;
    bool b = rf && MH_CreateHook(rf, (void*)hkReadFile, (void**)&oReadFile) == MH_OK && MH_EnableHook(rf) == MH_OK;
    if (!b) { Log("prewarm: read hook failed, off"); return; }
    if (!a) Log("prewarm: open hook failed (open files found by scan only)");
    CloseHandle(CreateThread(nullptr, 0, PrewarmThread, nullptr, 0, nullptr));
}
static void PwSummary() {
    if (!g_pwReady || !g_pwBytes) return;
    Log("prewarm: game read %llu MB from its .ucas files in %llu reads, %.0f%% of it from pre-warmed areas",
        (unsigned long long)(g_pwBytes >> 20), (unsigned long long)g_pwReads.load(), 100.0 * g_pwHitBytes / g_pwBytes);
}
