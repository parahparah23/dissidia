// Host test of the rollback tracker's tables and start copy (runtime/rb_tables.h, psp_memory_touched): the plain way (vectors, calloc,
// every page read) and the one in use must give the same shadow copy, the same hashes and the same undo bytes over random pages, frames and
// fights, also when a thread made the copy ahead while the memory was still changing. "time" as the first argument: a fight's page counts, both
// ways timed and their memory. Build: tests/run_rb_tables_test.sh
#include "../runtime/rb_tables.h"

#include "psp_mem_report.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <utility>

namespace {
constexpr uint32_t LINE = 64, PAGES = PSP_MEM_SIZE >> 12, LINES = PSP_MEM_SIZE / LINE;
int fails = 0;
void check(bool ok, const std::string& what) { if (!ok) { fails++; std::printf("FAIL %s\n", what.c_str()); } }
double now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// ---- the plain way ----
uint32_t plain_contrib(uint32_t line, const uint8_t* p) {
    if (line == psp_off(0x09AFB89Cu) / 64u) return 0;
    uint32_t h = 2166136261u; uint32_t any = 0;
    for (int i = 0; i < 64; i += 4) {
        uint32_t w; std::memcpy(&w, p + i, 4);
        if (w >= 0x08800000u && w < PSP_XHI_END) w = 0;
        any |= w;
        h = (h ^ w) * 16777619u; h ^= h >> 15;
    }
    if (!any) return 0;
    h ^= (line + 1u) * 0x9E3779B1u; h *= 0x85EBCA6Bu; h ^= h >> 13;
    return h ? h : 1u;
}
struct Undo { std::vector<std::pair<uint32_t, uint32_t>> r; std::vector<uint8_t> b; };   // (offset, length), the old bytes

struct Plain {
    uint8_t* shadow = nullptr;
    std::vector<uint32_t> lhash, phash, stamp;
    std::vector<uint64_t> foreign;
    uint32_t h_all = 0, h_fg = 0;
    static uint32_t contrib(uint32_t line, const uint8_t* p) { return plain_contrib(line, p); }
    bool is_foreign(uint32_t l) const { return foreign[l >> 6] >> (l & 63) & 1; }
    void start(const uint8_t* ram, const std::vector<uint32_t>& elig, const std::vector<uint32_t>& others) {
        shadow = static_cast<uint8_t*>(std::calloc(PSP_MEM_SIZE, 1));
        foreign.assign(LINES / 64, 0); stamp.assign(LINES, 0); lhash.assign(LINES, 0); phash.assign(PAGES, 0); h_all = h_fg = 0;
        for (uint32_t l : others) foreign[l >> 6] |= 1ull << (l & 63);
        static uint8_t zero[4096];
        for (uint32_t p : elig) {
            const uint8_t* a = ram + (static_cast<size_t>(p) << 12);
            if (std::memcmp(a, zero, 4096)) {
                std::memcpy(shadow + (static_cast<size_t>(p) << 12), a, 4096);
                for (uint32_t l = 0; l < 64; l++) { const uint32_t line = p * 64 + l; const uint32_t c = plain_contrib(line, a + l * LINE); lhash[line] = c; h_all ^= c; phash[p] ^= c; }
            }
        }
    }
    void stop() { std::free(shadow); shadow = nullptr; lhash.clear(); phash.clear(); stamp.clear(); foreign.clear(); }
};

// ---- the way in use ----
struct Used : rbt::Copy {
    rbt::ZeroTable<uint32_t> stamp;
    rbt::ZeroTable<uint64_t> foreign;
    uint32_t h_all = 0, h_fg = 0;
    Stats cs; double ask_ms = 0, copy_ms = 0; bool known = false;
    std::thread worker; std::atomic<bool> stop_ahead{false}; Stats ahead_cs;
    static uint32_t contrib(uint32_t line, const uint8_t* p) { return rbt::line_contrib(line, p); }
    bool is_foreign(uint32_t l) const { return foreign[l >> 6] >> (l & 63) & 1; }
    void ahead(const uint8_t* ram, const std::vector<uint32_t>& pages) {
        check(make(), "copy allocated"); stop_ahead = false;
        worker = std::thread([this, ram, pages] { std::vector<uint64_t> t; const bool k = psp_memory_touched(ram, &t); ahead_cs = update(ram, pages, k ? &t : nullptr, 1, &stop_ahead); });
    }
    void start(const uint8_t* ram, const std::vector<uint32_t>& elig, const std::vector<uint32_t>& others, int threads) {
        if (worker.joinable()) { stop_ahead = true; worker.join(); }
        check((shadow || make()) && foreign.make(LINES / 64) && stamp.make(LINES), "tables allocated");
        for (uint32_t l : others) foreign[l >> 6] |= 1ull << (l & 63);
        std::vector<uint64_t> touched;
        const double t0 = now_ms();
        keep_only(elig);
        known = psp_memory_touched(ram, &touched);
        const double t1 = now_ms();
        cs = update(ram, elig, known ? &touched : nullptr, threads);
        h_all = hash(); h_fg = 0;
        ask_ms = t1 - t0; copy_ms = now_ms() - t1;
    }
    void stop() { std::vector<rbt::Block> b{stamp.take(), foreign.take()}; take(&b); for (const rbt::Block& x : b) if (x.p) psp_plat::free_pages(x.p, x.n); }
};

// What the tracker does with its tables in a fight (rollback.cpp journal_scan, apply_undo, h_set), over either kind of table.
template <class T> void h_set(T& t, uint32_t line, const uint8_t* b) {
    const uint32_t c = T::contrib(line, b), o = t.lhash[line];
    if (c == o) return;
    t.lhash[line] = c; t.h_all ^= o ^ c; t.phash[line >> 6] ^= o ^ c;
    if (t.is_foreign(line)) t.h_fg ^= o ^ c;
}
template <class T> void scan(T& t, const uint8_t* ram, const std::vector<uint32_t>& lines, uint32_t age, Undo* u) {
    for (uint32_t l : lines) {
        const size_t off = static_cast<size_t>(l) * LINE;
        uint8_t* sh = t.shadow + off; const uint8_t* a = ram + off;
        if (!std::memcmp(a, sh, LINE)) continue;
        t.stamp[l] = age;
        if (!t.is_foreign(l)) {
            if (!u->r.empty() && u->r.back().first + u->r.back().second == off) u->r.back().second += LINE; else u->r.push_back({static_cast<uint32_t>(off), LINE});
            u->b.insert(u->b.end(), sh, sh + LINE);
        }
        std::memcpy(sh, a, LINE); h_set(t, l, a);
    }
}
template <class T> void undo(T& t, uint8_t* ram, const Undo& u) {
    size_t at = u.b.size();
    for (size_t i = u.r.size(); i-- > 0;) {
        const auto [off, len] = u.r[i];
        at -= len;
        std::memcpy(ram + off, u.b.data() + at, len); std::memcpy(t.shadow + off, u.b.data() + at, len);
        for (uint32_t k = 0; k < len; k += LINE) h_set(t, (off + k) / LINE, u.b.data() + at + k);
    }
}

std::mt19937 rng(20240607);
uint32_t rnd(uint32_t n) { return static_cast<uint32_t>(rng() % n); }
uint32_t some_word() {   // plain values, zeros, guest pointers and the edges of the range that counts as one
    static const uint32_t edge[] = {0, 1, 0x087FFFFFu, 0x08800000u, 0x08800001u, PSP_XHI_END - 1, PSP_XHI_END, 0x7FFFFFFFu, 0x80000000u, 0x88800000u, 0xFFFFFFFFu};
    switch (rnd(4)) { case 0: return 0; case 1: return edge[rnd(sizeof edge / sizeof *edge)]; case 2: return 0x08800000u + rnd(PSP_XHI_END - 0x08800000u); default: return rng(); }
}
void fill_words(uint8_t* p, size_t n) { for (size_t i = 0; i < n; i += 4) { const uint32_t w = some_word(); std::memcpy(p + i, &w, 4); } }

struct DataFile {   // a file of random bytes, read into guest pages the way the game's loads are
    std::string path; int fd = -1;
#ifdef _WIN32
    HANDLE raw = INVALID_HANDLE_VALUE;
#endif
    explicit DataFile(const std::string& p) : path(p) {
        std::vector<uint8_t> b(1u << 20); for (size_t i = 0; i < b.size(); i += 4) { const uint32_t w = rng(); std::memcpy(&b[i], &w, 4); }
        if (FILE* f = std::fopen(path.c_str(), "wb")) { std::fwrite(b.data(), 1, b.size(), f); std::fclose(f); }
        fd = ::open(path.c_str(), O_RDONLY | O_BINARY);
#ifdef _WIN32
        raw = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING | FILE_FLAG_OVERLAPPED, nullptr);
#endif
    }
    ~DataFile() {
        ::close(fd);
#ifdef _WIN32
        if (raw != INVALID_HANDLE_VALUE) CloseHandle(raw);
#endif
        std::remove(path.c_str());
    }
    bool read(uint8_t* to, uint32_t page, bool direct) {   // direct: the disk writes the memory, no copy by the processor
#ifdef _WIN32
        if (direct && raw != INVALID_HANDLE_VALUE) {
            OVERLAPPED ov{}; ov.Offset = (page % 256) << 12; ov.hEvent = CreateEventA(nullptr, TRUE, FALSE, nullptr);
            DWORD got = 0;
            const bool ok = (ReadFile(raw, to, 4096, nullptr, &ov) || GetLastError() == ERROR_IO_PENDING) && GetOverlappedResult(raw, &ov, &got, TRUE) && got == 4096;
            CloseHandle(ov.hEvent);
            return ok;
        }
#endif
        (void)direct;
        return psp_plat::pread_(fd, to, 4096, (page % 256) << 12) == 4096;
    }
};

// One page: untouched, read, zeroed, random, one word, pointers only, a file read (two kinds), another thread's write, mixed words.
constexpr int KINDS = 10;
void make_page(uint8_t* p, uint32_t page, int kind, DataFile& f, volatile uint8_t* sink) {
    switch (kind) {
        case 0: break;
        case 1: *sink = *sink + p[rnd(4096)]; break;
        case 2: std::memset(p, 0, 4096); break;
        case 3: for (size_t i = 0; i < 4096; i += 4) { const uint32_t w = rng(); std::memcpy(p + i, &w, 4); } break;
        case 4: { const uint32_t w = rng() | 1u; std::memcpy(p + rnd(1024) * 4, &w, 4); break; }
        case 5: for (size_t i = 0; i < 4096; i += 4) { const uint32_t w = 0x08800000u + rnd(PSP_XHI_END - 0x08800000u); std::memcpy(p + i, &w, 4); } break;
        case 6: check(f.read(p, page, false), "file read"); break;
        case 7: check(f.read(p, page, true), "direct file read"); break;
        case 8: { const uint32_t seed = rng(); std::thread([p, seed] { std::mt19937 r(seed); for (size_t i = 0; i < 4096; i += 64) { const uint32_t w = static_cast<uint32_t>(r()); std::memcpy(p + i, &w, 4); } }).join(); break; }
        default: fill_words(p, 4096); break;
    }
}

void same(const Plain& a, const Used& b, const std::vector<uint32_t>& elig, const std::string& when) {
    check(a.h_all == b.h_all && a.h_fg == b.h_fg, when + ": state hash");
    check(a.phash == b.phash, when + ": page hashes");
    size_t sh = 0;
    for (uint32_t p : elig) sh += std::memcmp(a.shadow + (static_cast<size_t>(p) << 12), b.shadow + (static_cast<size_t>(p) << 12), 4096) != 0;
    check(!sh, when + ": " + std::to_string(sh) + " pages of the shadow differ");
    size_t lh = 0, st = 0;
    for (uint32_t l = 0; l < LINES; l++) { lh += a.lhash[l] != b.lhash[l]; st += a.stamp[l] != b.stamp[l]; }
    check(!lh && !st, when + ": " + std::to_string(lh) + " line hashes, " + std::to_string(st) + " line stamps differ");
}

void test_hash() {
    std::vector<uint8_t> p(4096 + 1);
    uint32_t c[64]; size_t bad = 0, n = 0;
    for (int k = 0; k < 4000; k++) {
        const uint32_t page = k % 5 == 0 ? rbt::LCG_LINE / 64 : rnd(PAGES);
        uint8_t* q = p.data() + (k & 1);
        std::memset(q, 0, 4096);
        for (uint32_t l = 0; l < 64; l++) switch (rnd(5)) {
            case 0: break;
            case 1: for (int i = 0; i < 64; i += 4) { const uint32_t w = 0x08800000u + rnd(PSP_XHI_END - 0x08800000u); std::memcpy(q + l * 64 + i, &w, 4); } break;
            case 2: { const uint32_t w = rng(); std::memcpy(q + l * 64 + rnd(16) * 4, &w, 4); break; }
            default: fill_words(q + l * 64, 64);
        }
        rbt::page_contrib(page, q, c);
        for (uint32_t l = 0; l < 64; l++, n++) bad += c[l] != plain_contrib(page * 64 + l, q + l * 64) || rbt::line_contrib(page * 64 + l, q + l * 64) != c[l];
    }
    check(!bad, "line hashes: " + std::to_string(bad) + " wrong");
    std::printf("line hash: %zu lines, %zu wrong\n", n, bad);
}

void test_tables() {
    rbt::ZeroTable<uint32_t> t;
    check(t.empty() && t.size() == 0 && t[12345] == 0 && t.begin() == t.end(), "no table: empty, reads zero");
    check(!t.make(0) && !t.make(1000) && t.empty(), "only powers of two");
    check(t.make(1u << 20) && t.size() == 1u << 20, "made");
    uint64_t o = 0; for (uint32_t v : t) o |= v;
    check(!o, "zeroed"); t[77] = 5; t[(1u << 20) - 1] = 6;
    check(t[77] == 5 && t[(1u << 20) - 1] == 6, "holds values");
    t[99] = 1; t.release();
    check(t.empty() && t[77] == 0 && t[99] == 0, "released: reads zero");
    t[5] = 9; check(t.make(1u << 20) && t[5] == 0 && t[77] == 0, "made again: zeroed");
}

void test_marks() {   // the write journal's collector: what it returns, and that dropping marks (no list) leaves nothing behind
    std::vector<uint8_t> map(PSP_WMAP_BYTES);
    for (int k = 0; k < 40; k++) {
        std::vector<uint32_t> want, got;
        for (int i = 0; i < 3000; i++) want.push_back(rnd(4) ? rnd(LINES) : 0x20000u + rnd(5000));
        for (uint32_t l : want) psp_wmap_mark_line(map.data(), l);
        std::sort(want.begin(), want.end()); want.erase(std::unique(want.begin(), want.end()), want.end());
        const bool drop = k & 1, atomic = k & 2;
        const size_t n = psp_wmap_take(map.data(), 0, PSP_MEM_SIZE, drop ? nullptr : &got, atomic);
        check(drop ? n == 0 : n == want.size() && got == want, "marks taken");
        got.clear();
        check(psp_wmap_take(map.data(), 0, PSP_MEM_SIZE, &got, atomic) == 0 && got.empty(), "no marks left");
        size_t left = 0; for (size_t i = 0; i < PSP_WMAP_LINES; i++) left += map[i] != 0;
        check(!left, "the line map is clear");
    }
}

void test_list() {   // a list of written pages without their bits: pages copied before are still compared, a page of zeros is not looked at
    uint8_t* ram = psp_memory_init();
    check(ram != nullptr, "guest memory");
    if (!ram) return;
    const std::vector<uint32_t> pages{0x900, 0x901, 0x902, 0x903};
    const std::vector<uint64_t> none(PAGES / 64, 0);
    const auto at = [&](uint32_t p) { return ram + (static_cast<size_t>(p) << 12); };
    for (uint32_t p = 0x900; p < 0x903; p++) for (size_t i = 0; i < 4096; i += 4) { const uint32_t w = rng() | 1u; std::memcpy(at(p) + i, &w, 4); }
    rbt::Copy c;
    check(c.make(), "copy allocated");
    c.update(ram, pages, nullptr, 2);
    std::memset(at(0x900), 0, 4096); at(0x901)[5] ^= 1;
    const rbt::Copy::Stats s = c.update(ram, pages, &none, 2);
    check(s.looked == 3 && s.copied == 2, "copied pages are compared again: " + std::to_string(s.looked) + " looked at, " + std::to_string(s.copied) + " copied");
    uint32_t h = 0; size_t bad = 0;
    for (uint32_t p : pages) { bad += std::memcmp(at(p), c.shadow + (static_cast<size_t>(p) << 12), 4096) != 0; for (uint32_t l = 0; l < 64; l++) h ^= plain_contrib(p * 64 + l, at(p) + l * LINE); }
    check(!bad && c.hash() == h, "copied pages: bytes and hash");
    std::vector<rbt::Block> b; c.take(&b); for (const rbt::Block& x : b) if (x.p) psp_plat::free_pages(x.p, x.n);
    psp_memory_cleanup(ram);
}

void test_fights(const std::string& tmp, int fights, int frames, uint32_t pages) {
    uint8_t* ram = psp_memory_init();
    check(ram != nullptr, "guest memory");
    if (!ram) return;
    DataFile file(tmp + "/rb_tables_test.bin");
    volatile uint8_t sink = 0;
    size_t undo_lines = 0, undos = 0;
    Plain a; Used b;
    std::vector<uint8_t> is_elig;
    for (int fight = 0; fight < fights; fight++) {
        is_elig.assign(PAGES, 0);
        std::vector<uint32_t> elig, others;
        for (uint32_t k = 0; k < pages; k++) is_elig[k % 3 ? rnd(PAGES) : 0x800u + rnd(0x3600u)] = 1;   // (a third of them in user RAM)
        is_elig[rbt::LCG_LINE / 64] = 1;
        for (uint32_t p = 0; p < PAGES; p++) if (is_elig[p]) elig.push_back(p);
        for (uint32_t p : elig) if (rnd(3)) make_page(ram + (static_cast<size_t>(p) << 12), p, static_cast<int>(rnd(KINDS)), file, &sink);
        for (uint32_t k = 0; k < pages / 8; k++) { const uint32_t p = rnd(PAGES); if (!is_elig[p]) make_page(ram + (static_cast<size_t>(p) << 12), p, 9, file, &sink); }   // (pages the tracker leaves alone)
        for (int k = 0; k < 2000; k++) others.push_back(elig[rnd(static_cast<uint32_t>(elig.size()))] * 64 + rnd(64));
        const std::string f = "fight " + std::to_string(fight);
        if (fight & 1) {   // a copy made ahead, of slightly other pages, while the memory changes; the last ones are cut short
            std::vector<uint32_t> early;
            for (uint32_t p = 0; p < PAGES; p++) if (is_elig[p] ? rnd(20) != 0 : rnd(200) == 0) early.push_back(p);
            b.ahead(ram, early);
            const double until = now_ms() + (fight > 5 ? 1 : 150);
            do {
                for (int k = 0; k < 50; k++) make_page(ram + (static_cast<size_t>(elig[rnd(static_cast<uint32_t>(elig.size()))]) << 12), 0, k % 5 ? 4 : k % 10 ? 9 : 2, file, &sink);
            } while (now_ms() < until);
        }
        b.start(ram, elig, others, 1 + fight % 4);
        a.start(ram, elig, others);
        std::printf("%s: %zu pages, %zu looked at, %zu copied, %d thread(s)%s", f.c_str(), elig.size(), b.cs.looked, b.cs.copied, b.cs.threads, b.known ? "" : " (every page: this system does not say which were written)");
        if (fight & 1) std::printf(", %zu copied ahead", b.ahead_cs.copied);
        std::printf("\n");
        same(a, b, elig, f + " start");
        std::vector<std::pair<Undo, Undo>> recs;
        for (int fr = 0; fr < frames; fr++) {
            std::vector<uint32_t> lines;
            for (int k = 0; k < 600; k++) {   // runs of lines, some in pages nothing was ever written to
                uint32_t l = elig[rnd(static_cast<uint32_t>(elig.size()))] * 64 + rnd(64);
                for (uint32_t n = 1 + rnd(4); n-- && is_elig[l >> 6]; l++) {
                    uint8_t* p = ram + static_cast<size_t>(l) * 64;
                    if (rnd(5) == 0) std::memset(p, 0, 64); else if (rnd(4)) { const uint32_t w = some_word(); std::memcpy(p + rnd(16) * 4, &w, 4); } else fill_words(p, 64);
                    lines.push_back(l);
                }
            }
            std::sort(lines.begin(), lines.end()); lines.erase(std::unique(lines.begin(), lines.end()), lines.end());
            recs.emplace_back();
            scan(a, ram, lines, static_cast<uint32_t>(fr), &recs.back().first); scan(b, ram, lines, static_cast<uint32_t>(fr), &recs.back().second);
            check(recs.back().first.r == recs.back().second.r && recs.back().first.b == recs.back().second.b, f + " frame " + std::to_string(fr) + ": undo bytes");
            check(a.h_all == b.h_all && a.h_fg == b.h_fg && a.phash == b.phash, f + " frame " + std::to_string(fr) + ": hashes");
            undo_lines += recs.back().first.b.size() / 64;
            if (rnd(6) == 0) for (uint32_t n = std::min<uint32_t>(1 + rnd(8), static_cast<uint32_t>(recs.size())); n--;) {   // a rollback
                undo(a, ram, recs.back().first); undo(b, ram, recs.back().second); recs.pop_back(); undos++;
                check(a.h_all == b.h_all && a.phash == b.phash, f + ": hashes after an undo");
            }
        }
        same(a, b, elig, f + " end");
        uint32_t h = 0; for (uint32_t p : elig) for (uint32_t l = 0; l < 64; l++) h ^= plain_contrib(p * 64 + l, ram + (static_cast<size_t>(p) << 12) + l * 64);
        check(h == b.h_all, f + " end: the hash is that of the memory");
        a.stop(); b.stop();
    }
    std::printf("%d fights of %d frames: %zu undo lines, %zu frames undone\n", fights, frames, undo_lines, undos);
    psp_memory_cleanup(ram);
}

// A fight's page counts: 13,824 pages of user RAM, 75,220 of the model pool, 5,037 others; 23,146 hold data, 4,603 more were written with zeros.
void time_start(int threads, bool plain, bool ahead) {
    uint8_t* ram = psp_memory_init();
    if (!ram) return;
    std::vector<uint32_t> elig, all;
    for (uint32_t p = 0x800; p < 0x3E00; p++) elig.push_back(p);
    for (uint32_t p = 0x4800; elig.size() < 94081; p++) elig.push_back(p);
    all = elig; std::shuffle(all.begin(), all.end(), rng);
    const double f0 = now_ms();
    for (size_t k = 0; k < 23146 + 4603; k++) { uint8_t* p = ram + (static_cast<size_t>(all[k]) << 12); if (k < 23146) for (size_t i = 0; i < 4096; i += 4) { const uint32_t w = rng(); std::memcpy(p + i, &w, 4); } else std::memset(p, 0, 4096); }
    const double f1 = now_ms();
    const psp_mem::Use u0 = psp_mem::use();
    if (plain) {
        Plain a; const double t0 = now_ms(); a.start(ram, elig, {}); const double t1 = now_ms();
        const psp_mem::Use u1 = psp_mem::use(); a.stop(); const psp_mem::Use u2 = psp_mem::use();
        std::printf("plain:                            %6.1f ms, resident +%lld MB, after the fight +%lld MB (hash %08X)\n", t1 - t0, (long long)(u1.resident - u0.resident) >> 20, (long long)(u2.resident - u0.resident) >> 20, a.h_all);
    } else {
        Used b;
        if (ahead) {   // made ahead, then 2,000 pages changed
            b.ahead(ram, elig); b.worker.join();
            for (int k = 0; k < 2000; k++) ram[(static_cast<size_t>(all[rnd(23146)]) << 12) + rnd(4096)] ^= 1;
        }
        const double t0 = now_ms(); b.start(ram, elig, {}, threads); const double t1 = now_ms();
        const psp_mem::Use u1 = psp_mem::use(); b.stop(); const psp_mem::Use u2 = psp_mem::use();
        std::printf("in use, %d thread%s%s:  %6.1f ms (which pages %.2f ms, copy %.1f ms, %zu pages looked at, %zu copied), resident +%lld MB, after the fight +%lld MB (hash %08X)\n", b.cs.threads, b.cs.threads > 1 ? "s" : " ", ahead ? ", copied ahead" : "              ", t1 - t0, b.ask_ms, b.copy_ms, b.cs.looked, b.cs.copied,
                    (long long)(u1.resident - u0.resident) >> 20, (long long)(u2.resident - u0.resident) >> 20, b.h_all);
    }
    std::printf("  (first write of %d pages with their data: %.1f ms)\n", 23146 + 4603, f1 - f0);
    psp_memory_cleanup(ram);
}
}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "time")) {
        for (int k = 0; k < 2; k++) for (int t : {0, 1, 2, 4, -1, -2, -4}) { rng.seed(7); time_start(std::abs(t), t == 0, t < 0); }
        return 0;
    }
    test_hash();
    test_tables();
    test_marks();
    test_list();
    test_fights(argc > 1 ? argv[1] : ".", 8, 60, 9000);
    std::printf(fails ? "rb_tables: %d FAILED\n" : "rb_tables: all checks passed\n", fails);
    return fails != 0;
}
