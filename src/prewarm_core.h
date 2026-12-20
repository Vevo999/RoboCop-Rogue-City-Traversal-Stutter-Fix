// prewarm_core.h - reads the game's IoStore files (.utoc/.ucas) and builds, for every mission (Lnn_*
// maps), the list of .ucas byte ranges its levels and everything they import need.
// Portable C++ (no Windows calls) so it can be tested off the game.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include <algorithm>
#include <functional>

namespace pw {

struct Range { uint16_t file; uint64_t off; uint64_t len; };

struct Toc {
    std::string name;                 // "pakchunk9-windows" (lower case, no extension)
    uint32_t blockSize = 0;
    std::vector<uint64_t> blockOff;   // offset in .ucas
    std::vector<uint32_t> blockCs;    // compressed size
    std::vector<uint32_t> blockUs;
};

struct Package {
    std::vector<Range> ranges;        // all its chunks (exports, bulk data)
    std::vector<uint64_t> imports;
};

struct Group {                        // one mission: L03, L19...
    std::string name;
    std::vector<uint64_t> roots;      // its .umap packages
    std::vector<uint64_t> persistent; // its Maps/Lnn_*_ALL.umap (what the game opens to start the mission)
    std::vector<Range> ranges;        // closure, in import (priority) order, merged later
    uint64_t bytes = 0;
    size_t packages = 0;
};

struct Trigger { uint64_t start, end; int group; };

struct Index {
    std::vector<Toc> tocs;
    std::unordered_map<uint64_t, Package> pkgs;
    std::vector<Group> groups;
    std::vector<std::vector<Trigger>> triggers;   // per toc, sorted by start
    std::string error;
    size_t headersRead = 0, importLinks = 0;
};

static inline uint64_t be40(const uint8_t* p) { uint64_t v = 0; for (int i = 0; i < 5; i++) v = (v << 8) | p[i]; return v; }
static inline uint64_t le(const uint8_t* p, int n) { uint64_t v = 0; for (int i = n - 1; i >= 0; i--) v = (v << 8) | p[i]; return v; }
static inline uint32_t u32(const uint8_t* p) { return (uint32_t)le(p, 4); }

static bool ReadFString(const std::vector<uint8_t>& d, size_t& q, std::string& out) {
    if (q + 4 > d.size()) return false;
    int32_t n = (int32_t)u32(&d[q]); q += 4; out.clear();
    if (n == 0) return true;
    if (n > 0) { if (q + n > d.size()) return false; out.assign((const char*)&d[q], n - 1); q += n; return true; }
    n = -n; if (q + 2ull * n > d.size()) return false;
    for (int i = 0; i < n - 1; i++) out.push_back((char)d[q + 2 * i]);
    q += 2ull * n; return true;
}

static std::string Lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }

// readUcas(tocIndex, offset, size, out) reads raw bytes of the matching .ucas
using UcasReader = std::function<bool(int, uint64_t, uint64_t, std::vector<uint8_t>&)>;

struct ParsedToc {
    uint8_t version = 0, flags = 0;
    uint32_t entries = 0;
    std::vector<uint64_t> chunkPkg; std::vector<uint8_t> chunkType;
    std::vector<uint64_t> chunkOff, chunkLen;
    std::unordered_map<uint32_t, std::string> names;   // toc entry -> path
};

static bool ParseToc(const std::vector<uint8_t>& b, Toc& toc, ParsedToc& pt, std::string& err) {
    if (b.size() < 144 || memcmp(b.data(), "-==--==--==--==-", 16) != 0) { err = "bad utoc magic"; return false; }
    pt.version = b[16];
    uint32_t hs = u32(&b[20]), ec = u32(&b[24]), cbc = u32(&b[28]), cmc = u32(&b[36]), cml = u32(&b[40]);
    toc.blockSize = u32(&b[44]);
    uint32_t dis = u32(&b[48]);
    pt.flags = b[80];
    uint32_t seeds = u32(&b[84]), nophc = u32(&b[96]);
    pt.entries = ec;
    size_t p = hs;
    auto need = [&](size_t n) { return p + n <= b.size(); };
    if (!need(12ull * ec + 10ull * ec)) { err = "utoc truncated"; return false; }
    pt.chunkPkg.resize(ec); pt.chunkType.resize(ec); pt.chunkOff.resize(ec); pt.chunkLen.resize(ec);
    for (uint32_t i = 0; i < ec; i++) { pt.chunkPkg[i] = le(&b[p + 12ull * i], 8); pt.chunkType[i] = b[p + 12ull * i + 11]; }
    p += 12ull * ec;
    for (uint32_t i = 0; i < ec; i++) { pt.chunkOff[i] = be40(&b[p + 10ull * i]); pt.chunkLen[i] = be40(&b[p + 10ull * i + 5]); }
    p += 10ull * ec;
    if (pt.version >= 4) p += 4ull * seeds;
    if (pt.version >= 5) p += 4ull * nophc;
    if (!need(12ull * cbc)) { err = "utoc blocks truncated"; return false; }
    toc.blockOff.resize(cbc); toc.blockCs.resize(cbc); toc.blockUs.resize(cbc);
    for (uint32_t i = 0; i < cbc; i++) {
        const uint8_t* e = &b[p + 12ull * i];
        toc.blockOff[i] = le(e, 5); toc.blockCs[i] = (uint32_t)le(e + 5, 3); toc.blockUs[i] = (uint32_t)le(e + 8, 3);
    }
    p += 12ull * cbc;
    p += (size_t)cmc * cml;
    if (pt.flags & 4) { if (!need(4)) { err = "sig"; return false; } int32_t hsz = (int32_t)u32(&b[p]); p += 4 + 2ull * hsz + 20ull * cbc; }
    if ((pt.flags & 8) && !(pt.flags & 2) && dis && p + dis <= b.size()) {
        std::vector<uint8_t> d(b.begin() + p, b.begin() + p + dis);
        size_t q = 0; std::string mount;
        if (!ReadFString(d, q, mount)) return true;
        if (q + 4 > d.size()) return true;
        uint32_t nd = u32(&d[q]); q += 4; if (q + 16ull * nd > d.size()) return true;
        std::vector<uint32_t> dn(nd), dc(nd), ds(nd), df(nd);
        for (uint32_t i = 0; i < nd; i++) { dn[i] = u32(&d[q]); dc[i] = u32(&d[q + 4]); ds[i] = u32(&d[q + 8]); df[i] = u32(&d[q + 12]); q += 16; }
        uint32_t nf = u32(&d[q]); q += 4; if (q + 12ull * nf > d.size()) return true;
        std::vector<uint32_t> fn(nf), fx(nf), fu(nf);
        for (uint32_t i = 0; i < nf; i++) { fn[i] = u32(&d[q]); fx[i] = u32(&d[q + 4]); fu[i] = u32(&d[q + 8]); q += 12; }
        uint32_t ns = u32(&d[q]); q += 4;
        std::vector<std::string> st(ns);
        for (uint32_t i = 0; i < ns; i++) if (!ReadFString(d, q, st[i])) return true;
        const uint32_t NONE = 0xffffffffu;
        std::vector<std::pair<uint32_t, std::string>> stack{ {0u, mount} };
        while (!stack.empty()) {
            auto [di, path] = stack.back(); stack.pop_back();
            if (di >= nd) continue;
            std::string pth = path + (dn[di] != NONE && dn[di] < ns ? st[dn[di]] + "/" : "");
            for (uint32_t f = df[di], guard = 0; f != NONE && f < nf && guard < nf; f = fx[f], guard++)
                if (fn[f] < ns) pt.names[fu[f]] = pth + st[fn[f]];
            for (uint32_t c = dc[di], guard = 0; c != NONE && c < nd && guard < nd; c = ds[c], guard++) stack.push_back({ c, pth });
        }
    }
    return true;
}

static bool UcasRange(const Toc& t, uint64_t off, uint64_t len, uint64_t& start, uint64_t& end) {
    if (!t.blockSize || !len) return false;
    uint64_t a = off / t.blockSize, z = (off + len - 1) / t.blockSize;
    if (z >= t.blockOff.size()) return false;
    start = t.blockOff[a];
    end = t.blockOff[z] + ((t.blockCs[z] + 15ull) & ~15ull);
    return end > start;
}

// Container header: package ids and the packages each one imports.
static bool ParseContainerHeader(const std::vector<uint8_t>& h, Index& ix, std::string& err) {
    if (h.size() < 24) { err = "header too small"; return false; }
    size_t p = 0;
    uint32_t sig = u32(&h[0]);
    if (sig == 0x496f436eu) p = 8; // signature + version (UE 5.1+)
    p += 8; // container id
    if (p + 4 > h.size()) { err = "header"; return false; }
    uint32_t n = u32(&h[p]); p += 4;
    if (p + 8ull * n + 4 > h.size()) { err = "package ids"; return false; }
    std::vector<uint64_t> ids(n);
    for (uint32_t i = 0; i < n; i++) ids[i] = le(&h[p + 8ull * i], 8);
    p += 8ull * n;
    uint32_t sb = u32(&h[p]); p += 4;
    if (p + sb > h.size()) { err = "store entries"; return false; }
    const uint8_t* s = &h[p];
    // entry layout: 16 bytes (5.2+: imports view, shader maps view) or 24 (5.0/5.1: export count,
    // bundle count, imports view, shader maps view). Pick the one whose views all point inside.
    int pick = -1;
    for (int es : { 16, 24, 32 }) {
        int impAt = es - 16;
        if ((uint64_t)es * n > sb) continue;
        bool ok = true;
        for (uint32_t i = 0; i < n && ok; i++) {
            size_t v = (size_t)es * i + impAt;
            uint32_t num = u32(s + v), ofs = u32(s + v + 4);
            if (num == 0) continue;
            uint64_t at = v + (uint64_t)ofs;
            if (num > 100000 || at < (uint64_t)es * n || at + 8ull * num > sb) ok = false;
        }
        if (ok) { pick = es; break; }
    }
    if (pick < 0) { err = "unknown store entry layout"; return false; }
    for (uint32_t i = 0; i < n; i++) {
        size_t v = (size_t)pick * i + (pick - 16);
        uint32_t num = u32(s + v), ofs = u32(s + v + 4);
        auto& pk = ix.pkgs[ids[i]];
        for (uint32_t k = 0; k < num; k++) pk.imports.push_back(le(s + v + ofs + 8ull * k, 8));
        ix.importLinks += num;
    }
    ix.headersRead++;
    return true;
}

static std::string MissionOf(const std::string& path) {
    // ../../../Game/Content/Maps/L03_OpenCity/x.umap  or  .../Maps/L03_OpenCity_ALL.umap -> "L03"
    size_t m = path.find("/Content/Maps/");
    if (m == std::string::npos) return {};
    std::string rest = path.substr(m + 14);
    if (rest.size() < 3 || (rest[0] != 'L' && rest[0] != 'l') || !isdigit((unsigned char)rest[1]) || !isdigit((unsigned char)rest[2])) return {};
    return "L" + rest.substr(1, 2);
}

// tocs: list of (name, utoc bytes). Builds everything.
static bool Build(Index& ix, const std::vector<std::pair<std::string, std::vector<uint8_t>>>& tocs, const UcasReader& read, int sharedMax = 3) {
    std::map<std::string, int> gid;
    std::vector<std::vector<std::pair<int, uint64_t>>> rootsPerGroup;  // toc, pkg
    for (size_t ti = 0; ti < tocs.size(); ti++) {
        Toc t; t.name = Lower(tocs[ti].first);
        ParsedToc pt; std::string err;
        if (!ParseToc(tocs[ti].second, t, pt, err)) { ix.error += t.name + ": " + err + "; "; ix.tocs.push_back(t); continue; }
        ix.tocs.push_back(t);
        const Toc& T = ix.tocs.back();
        for (uint32_t i = 0; i < pt.entries; i++) {
            uint8_t ty = pt.chunkType[i];
            if (ty >= 1 && ty <= 4) {
                uint64_t a, z;
                if (UcasRange(T, pt.chunkOff[i], pt.chunkLen[i], a, z)) ix.pkgs[pt.chunkPkg[i]].ranges.push_back({ (uint16_t)ti, a, z - a });
            } else if (ty == 6) {
                // container header: read raw if stored uncompressed
                uint64_t a, z; if (!UcasRange(T, pt.chunkOff[i], pt.chunkLen[i], a, z)) continue;
                uint64_t bs = T.blockSize, b0 = pt.chunkOff[i] / bs, b1 = (pt.chunkOff[i] + pt.chunkLen[i] - 1) / bs;
                bool raw = true; for (uint64_t k = b0; k <= b1; k++) if (T.blockCs[k] != T.blockUs[k]) raw = false;
                if (!raw) { ix.error += t.name + ": container header compressed; "; continue; }
                std::vector<uint8_t> h;
                if (!read((int)ti, a, z - a, h)) { ix.error += t.name + ": header read failed; "; continue; }
                // blocks are 16-aligned in the .ucas; rebuild the plain bytes
                std::vector<uint8_t> plain; plain.reserve(pt.chunkLen[i]);
                for (uint64_t k = b0; k <= b1; k++) {
                    uint64_t at = T.blockOff[k] - a; uint32_t us = T.blockUs[k];
                    if (at + us > h.size()) break;
                    plain.insert(plain.end(), h.begin() + at, h.begin() + at + us);
                }
                uint64_t skip = pt.chunkOff[i] % bs;
                if (skip < plain.size()) plain.erase(plain.begin(), plain.begin() + skip);
                if (plain.size() > pt.chunkLen[i]) plain.resize(pt.chunkLen[i]);
                std::string e2; if (!ParseContainerHeader(plain, ix, e2)) ix.error += t.name + ": " + e2 + "; ";
            }
        }
        for (auto& [entry, path] : pt.names) {
            if (path.size() < 5 || path.compare(path.size() - 5, 5, ".umap") != 0 || entry >= pt.entries) continue;
            std::string ms = MissionOf(path); if (ms.empty()) continue;
            auto it = gid.find(ms); int g;
            if (it == gid.end()) { g = (int)ix.groups.size(); gid[ms] = g; ix.groups.push_back({}); ix.groups.back().name = ms; rootsPerGroup.push_back({}); }
            else g = it->second;
            ix.groups[g].roots.push_back(pt.chunkPkg[entry]);
            {   size_t m = path.find("/Content/Maps/"); std::string rest = path.substr(m + 14);
                if (rest.find('/') == std::string::npos) ix.groups[g].persistent.push_back(pt.chunkPkg[entry]); }
            rootsPerGroup[g].push_back({ (int)ti, pt.chunkPkg[entry] });
        }
    }
    // closure per mission, breadth first (the level first, then what it uses)
    ix.triggers.assign(ix.tocs.size(), {});
    std::vector<std::vector<uint64_t>> orders(ix.groups.size());
    std::unordered_map<uint64_t, uint16_t> share;   // in how many missions a package is used
    for (size_t g = 0; g < ix.groups.size(); g++) {
        Group& G = ix.groups[g];
        std::unordered_set<uint64_t> seen; std::vector<uint64_t>& order = orders[g];
        order.assign(G.roots.begin(), G.roots.end());
        for (auto r : G.roots) seen.insert(r);
        for (size_t k = 0; k < order.size(); k++) {
            auto it = ix.pkgs.find(order[k]); if (it == ix.pkgs.end()) continue;
            for (auto imp : it->second.imports) if (seen.insert(imp).second) order.push_back(imp);
        }
        for (auto pid : order) share[pid]++;
    }
    // keep only what is particular to the mission: packages used by many missions (characters,
    // weapons, UI, shared props) are loaded with the game already and would only waste disk time.
    for (size_t g = 0; g < ix.groups.size(); g++) {
        Group& G = ix.groups[g];
        for (auto pid : orders[g]) {
            if (sharedMax > 0 && share[pid] > (uint16_t)sharedMax) continue;
            auto it = ix.pkgs.find(pid); if (it == ix.pkgs.end()) continue;
            G.packages++;
            for (auto& r : it->second.ranges) { G.ranges.push_back(r); G.bytes += r.len; }
        }
        for (auto pid : G.persistent) {
            auto it = ix.pkgs.find(pid); if (it == ix.pkgs.end()) continue;
            for (auto& r : it->second.ranges) ix.triggers[r.file].push_back({ r.off, r.off + r.len, (int)g });
        }
    }
    for (auto& v : ix.triggers) std::sort(v.begin(), v.end(), [](const Trigger& a, const Trigger& b) { return a.start < b.start; });
    return !ix.groups.empty();
}

static int FindTrigger(const Index& ix, int file, uint64_t off) {
    if (file < 0 || (size_t)file >= ix.triggers.size()) return -1;
    const auto& v = ix.triggers[file];
    size_t lo = 0, hi = v.size();
    while (lo < hi) { size_t m = (lo + hi) / 2; if (v[m].start <= off) lo = m + 1; else hi = m; }
    if (lo == 0) return -1;
    const Trigger& t = v[lo - 1];
    return off < t.end ? t.group : -1;
}

// Take ranges in priority order up to budget, then sort by file/offset and merge (gap <= 512 KB)
static std::vector<Range> Plan(const std::vector<Range>& pri, uint64_t budget, uint64_t& planned) {
    std::vector<Range> sel; planned = 0;
    for (auto& r : pri) { if (planned + r.len > budget) break; sel.push_back(r); planned += r.len; }
    std::sort(sel.begin(), sel.end(), [](const Range& a, const Range& b) { return a.file != b.file ? a.file < b.file : a.off < b.off; });
    std::vector<Range> out;
    for (auto& r : sel) {
        if (!out.empty() && out.back().file == r.file && r.off <= out.back().off + out.back().len + (512u << 10)) {
            uint64_t e = std::max(out.back().off + out.back().len, r.off + r.len); out.back().len = e - out.back().off;
        } else out.push_back(r);
    }
    return out;
}

} // namespace pw
