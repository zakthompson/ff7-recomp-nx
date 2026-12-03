// shim_ids.cpp - the same guest VA in every run for each native function FFNx hands the game
// (src/ffnx_bridge/guest_abi.h: host_pool / host_pool_this).
//
// win32hle numbers its shims in the order they are registered. FFNx makes these as the game
// runs (a battle's callbacks on the first battle, ...), and the game keeps their VAs in its
// memory. A save state brings that memory back in another run, where the same numbers mean
// other functions or none: in FF8 a battle state loaded after a fresh start had no battle windows and
// every turn chose Attack, or the game stopped at a call to a VA that was not there.
//
// So each one also gets a VA worked out from what it is: its pool's signature and the
// function's own symbol name (both the same in every build), in win32hle's fixed range
// (patches/pcrecomp/0028). A function without a symbol of its own (a static one) is named by
// its place in this library, which holds within one build. Collisions take the next free
// place. A save state lists the VAs it uses with what they are, and a load puts any this run has
// not made yet (or made at another place) where the state has them.
//
// Base-symbol keys (FF7_SHIM_BASE_SYMBOL; M3 Task 6): Horizon has no dladdr (static libounce) and
// the NRO's symbol table is not at hand, so a function is keyed by its offset from a linker
// symbol at the start of the image, "off:<offset>@<build id>": __start__ (libounce's switch.ld)
// on the Switch. Such a key holds within one build only, which is enough: a state from another
// build is refused before it is applied (ff7_savestate.c, build id = FF7NX_VERSION + a hash of
// the code). The Mac's headless build sets FF7_SHIM_BASE_SYMBOL=_mh_execute_header (cmake/ffnx.cmake)
// so this code runs in its save-state tests too; only __start__ itself is the console's.
// A state's key is never turned back into an address (M3-R19: a state file is untrusted, and a
// crafted one can copy the build id): it is looked up among the functions this run has made
// (made()), and a key that is not there refuses the whole state at the load's validation
// (ss_check). So with these keys a state loads only once this run has made every function it
// uses; one taken where the game had made more (a battle's callbacks) is refused, not crashed.
#if defined(__SWITCH__) && !defined(FF7_SHIM_BASE_SYMBOL)
/* PROVISIONAL until Q-M3-4: that __start__ is the NRO's load base (libounce's switch.ld), so an offset from it is the
 * same launch to launch; the console's cross-launch load confirms it. */
#define FF7_SHIM_BASE_SYMBOL __start__
#endif
#ifndef FF7_SHIM_BASE_SYMBOL
#include <dlfcn.h>   // static libounce has no dladdr
#endif
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
extern "C" {
#include "recomp_types.h"
#include "win32hle.h"
}
#include "ff7_savestate.h"

#define FF7_SHIM_STR2(x) #x
#define FF7_SHIM_STR(x) FF7_SHIM_STR2(x)

namespace guest {
uint32_t stable_shim_va(const char *kind, void *fn, recomp_func_t thunk, uint32_t want);
bool stable_shim_pool(const char *kind, uint32_t (*reg)(void *fn, uint32_t want));
}

namespace {

struct Known { std::string kind, fkey; };

// function-local statics: pools register themselves while the library's constructors run
std::map<uint32_t, Known> &known() { static std::map<uint32_t, Known> m; return m; }
std::map<std::string, uint32_t (*)(void *, uint32_t)> &pools() { static std::map<std::string, uint32_t (*)(void *, uint32_t)> m; return m; }
// Every function this run has handed out, by "<kind>|<key>" (M3-R19): a state's key is resolved only through this
// table, never by turning the file's number into a pointer (a state file is untrusted: shared, editable).
std::map<std::string, void *> &made() { static std::map<std::string, void *> m; return m; }
void *made_fn(const std::string &kind, const std::string &fkey) {
    auto f = made().find(kind + "|" + fkey);
    return f == made().end() ? nullptr : f->second;
}

#ifdef FF7_SHIM_BASE_SYMBOL
}  // namespace
extern "C" const char FF7_SHIM_BASE_SYMBOL[] __attribute__((visibility("hidden")));   // the image's first byte
namespace {

uintptr_t image_base() { return reinterpret_cast<uintptr_t>(FF7_SHIM_BASE_SYMBOL); }

// fn is in this image's code (ff7_savestate_image_text): only those have an offset that holds
bool in_image(void *fn) {
    static const void *lo;
    static size_t n;
    static const bool known_text = [] {
        const bool ok = ff7_savestate_image_text(&lo, &n) != 0;
        std::fprintf(stderr, "[shims] keys are offsets from %s (0x%llx)%s\n", FF7_SHIM_STR(FF7_SHIM_BASE_SYMBOL),
                     (unsigned long long)image_base(), ok ? "" : "; the code's range is not known: every function is taken as the image's");
        return ok;
    }();
    if (!known_text) return reinterpret_cast<uintptr_t>(fn) >= image_base();
    return reinterpret_cast<uintptr_t>(fn) >= reinterpret_cast<uintptr_t>(lo) &&
           reinterpret_cast<uintptr_t>(fn) < reinterpret_cast<uintptr_t>(lo) + n;
}

std::string fkey_of(void *fn) {
    char b[160];
    if (in_image(fn)) {
        std::snprintf(b, sizeof b, "off:%llx@%s", (unsigned long long)(reinterpret_cast<uintptr_t>(fn) - image_base()), ff7_savestate_build_id());
        return b;
    }
    std::snprintf(b, sizeof b, "abs:%p", fn);   // not in this image: this run only
    return b;
}

// a state's function: only one this run has made under that kind and key (M3-R19)
void *fn_of(const std::string &kind, const std::string &fkey) { return made_fn(kind, fkey); }

#else  // dladdr: names from the library's symbol table where it has them (Android)

const char *build_tag() { return __DATE__ " " __TIME__; }

void self_anchor() {}
const Dl_info &self() {
    static Dl_info me = [] { Dl_info i{}; dladdr(reinterpret_cast<void *>(&self_anchor), &i); return i; }();
    return me;
}

// The library's own symbol table (.symtab: the link keeps it, but exports none of FFNx's names,
// --exclude-libs ALL): function names by offset and back, for names that hold across builds.
// A name more than one function has (a static function in two files) is left out.
struct Symbols {
    std::map<uint64_t, std::string> by_off;
    std::map<std::string, uint64_t> by_name;
    bool loaded = false;
};
Symbols &symbols() {
    static Symbols s;
    if (s.loaded) return s;
    s.loaded = true;
    const char *path = self().dli_fname;
    FILE *f = path ? fopen(path, "rb") : nullptr;
    if (!f) return s;
    auto rd = [&](uint64_t off, void *dst, size_t n) { return fseek(f, (long)off, SEEK_SET) == 0 && fread(dst, 1, n, f) == n; };
    struct Shdr { uint32_t name, type; uint64_t flags, addr, offset, size; uint32_t link, info; uint64_t align, entsize; };
    struct Sym { uint32_t name; uint8_t info, other; uint16_t shndx; uint64_t value, size; };
    uint8_t eh[64];
    if (rd(0, eh, sizeof eh) && !std::memcmp(eh, "\x7f" "ELF", 4) && eh[4] == 2) {
        uint64_t shoff; uint16_t shentsize, shnum;
        std::memcpy(&shoff, eh + 0x28, 8); std::memcpy(&shentsize, eh + 0x3A, 2); std::memcpy(&shnum, eh + 0x3C, 2);
        std::vector<Shdr> sh(shnum);
        bool ok = shentsize == sizeof(Shdr);
        for (uint16_t i = 0; ok && i < shnum; i++) ok = rd(shoff + (uint64_t)i * shentsize, &sh[i], sizeof(Shdr));
        for (uint16_t i = 0; ok && i < shnum; i++) {
            if (sh[i].type != 2 /* SHT_SYMTAB */ || sh[i].link >= shnum) continue;
            const Shdr &st = sh[sh[i].link];
            std::vector<char> str(st.size + 1, 0);
            std::vector<Sym> syms(sh[i].size / sizeof(Sym));
            if (!rd(st.offset, str.data(), st.size) || !rd(sh[i].offset, syms.data(), syms.size() * sizeof(Sym))) break;
            std::map<std::string, int> seen;
            for (const Sym &y : syms)
                if ((y.info & 0xF) == 2 /* STT_FUNC */ && y.value && y.name < st.size) seen[str.data() + y.name]++;
            for (const Sym &y : syms) {
                if ((y.info & 0xF) != 2 || !y.value || y.name >= st.size) continue;
                const char *n = str.data() + y.name;
                if (!*n || seen[n] != 1 || !std::strncmp(n, "sub_", 4)) continue;   // the game's own (lifted) functions are not handed out
                s.by_off[y.value] = n;
                s.by_name[n] = y.value;
            }
            break;
        }
    }
    fclose(f);
    std::fprintf(stderr, "[shims] %zu function names from %s\n", s.by_off.size(), path);
    return s;
}

std::string fkey_of(void *fn) {
    Dl_info i{};
    char b[96];
    if (dladdr(fn, &i) && i.dli_fbase == self().dli_fbase) {
        const uint64_t off = (uintptr_t)fn - (uintptr_t)i.dli_fbase;
        auto n = symbols().by_off.find(off);
        if (n != symbols().by_off.end()) return "sym:" + n->second;
        std::snprintf(b, sizeof b, "off:%llx@%s", (unsigned long long)off, build_tag());
        return b;
    }
    std::snprintf(b, sizeof b, "abs:%p", fn);   // not in this library: this run only
    return b;
}

// a state's function: one this run has made under that kind and key (M3-R19); a "sym:" name may also be a function
// this run has not made yet, found by name in the library's own symbol table (never an address from the file).
// "off:" keys resolve through the table alone.
void *fn_of(const std::string &kind, const std::string &fkey) {
    if (void *f = made_fn(kind, fkey)) return f;
    if (fkey.compare(0, 4, "sym:") == 0) {
        auto n = symbols().by_name.find(fkey.substr(4));
        return n == symbols().by_name.end() ? nullptr : reinterpret_cast<void *>((uintptr_t)self().dli_fbase + n->second);   /* host-only */
    }
    return nullptr;
}

#endif  // FF7_SHIM_BASE_SYMBOL

uint32_t home_of(const std::string &key) {
    uint64_t h = 1469598103934665603ull;   // FNV-1a
    for (unsigned char c : key) { h ^= c; h *= 1099511628211ull; }
    const uint32_t slots = (WIN32HLE_FIXED_HI - WIN32HLE_FIXED_LO) / 4;
    return WIN32HLE_FIXED_LO + 4 * (uint32_t)(h % slots);
}

}  // namespace

namespace guest {

bool stable_shim_pool(const char *kind, uint32_t (*reg)(void *fn, uint32_t want)) {
    pools()[kind] = reg;
    return true;
}

// fn's stable VA (0 when the fixed range is full); with `want`, fn is also put at that VA
uint32_t stable_shim_va(const char *kind, void *fn, recomp_func_t thunk, uint32_t want) {
    // FF7_STABLE_SHIMS=0: every shim keeps its sequential VA (as on Horizon before M3 Task 6); save states then only
    // load in the run that made them
    static const bool off = [] {
        const char *e = std::getenv("FF7_STABLE_SHIMS");
        const bool o = e && !std::strcmp(e, "0");
        if (o) std::fprintf(stderr, "[shims] FF7_STABLE_SHIMS=0: stable shim VAs are off (sequential VAs, as before)\n");
        return o;
    }();
    if (off) return 0;
    const std::string fkey = fkey_of(fn);
    made()[std::string(kind) + "|" + fkey] = fn;
    const char *name = strdup(fkey.c_str());
    if (want) {
        if (win32hle_register_at(want, name, thunk) == 0) known()[want] = { kind, fkey };
        else std::fprintf(stderr, "[shims] 0x%08X is taken: %s stays elsewhere\n", want, name);
    }
    const std::string key = std::string(kind) + "|" + fkey;
    uint32_t va = home_of(key);
    for (int tries = 0; tries < 64; tries++, va = va + 4 >= WIN32HLE_FIXED_HI ? WIN32HLE_FIXED_LO : va + 4) {
        const int r = win32hle_register_at(va, name, thunk);
        if (r == 0) { known()[va] = { kind, fkey }; return va; }
        if (r == -2) break;
    }
    std::fprintf(stderr, "[shims] no stable VA for %s\n", name);
    return 0;
}

}  // namespace guest

namespace {

void put_str(std::vector<uint8_t> &v, const std::string &s) {
    const uint32_t n = (uint32_t)s.size();
    v.insert(v.end(), (const uint8_t *)&n, (const uint8_t *)&n + 4);
    v.insert(v.end(), s.begin(), s.end());
}

int ss_save(void *, ff7_ss_writer put, void *buf) {
    std::vector<uint8_t> v;
    const uint32_t n = (uint32_t)known().size();
    v.insert(v.end(), (const uint8_t *)&n, (const uint8_t *)&n + 4);
    for (auto &kv : known()) {
        v.insert(v.end(), (const uint8_t *)&kv.first, (const uint8_t *)&kv.first + 4);
        put_str(v, kv.second.kind);
        put_str(v, kv.second.fkey);
    }
    return put(buf, v.data(), v.size());
}

struct Entry { uint32_t va; Known k; };

// the record ss_save writes: count, then (va, kind, key) each; false when it is cut short
bool parse(const void *data, size_t n, std::vector<Entry> &out) {
    const uint8_t *p = (const uint8_t *)data, *end = p + n;
    auto get32 = [&](uint32_t &x) { if (end - p < 4) return false; std::memcpy(&x, p, 4); p += 4; return true; };
    auto get_str = [&](std::string &s) {
        uint32_t len;
        if (!get32(len) || (size_t)(end - p) < len) return false;
        s.assign((const char *)p, len);
        p += len;
        return true;
    };
    uint32_t count;
    if (!get32(count)) return false;
    for (uint32_t i = 0; i < count; i++) {
        Entry e;
        if (!get32(e.va) || !get_str(e.k.kind) || !get_str(e.k.fkey)) return false;
        out.push_back(std::move(e));
    }
    return true;
}

// what an entry is in this run: 1 already at its VA, 2 placeable (*fn made by this run, *pool its pool), 0 unknown
int resolve(const Entry &e, void **fn, uint32_t (**pool)(void *, uint32_t)) {
    auto have = known().find(e.va);
    if (have != known().end() && have->second.kind == e.k.kind && have->second.fkey == e.k.fkey) return 1;
    auto pl = pools().find(e.k.kind);
    *fn = fn_of(e.k.kind, e.k.fkey);
    if (pl == pools().end() || !*fn) return 0;
    *pool = pl->second;
    return 2;
}

// at the load's validation (M3-R19): a key this run does not know refuses the whole state, before anything is touched
int ss_check(void *, const void *data, size_t n, const char **why) {
    std::vector<Entry> es;
    if (!parse(data, n, es)) { *why = "damaged (its list of host functions)"; return -1; }
    std::fprintf(stderr, "[shims] made %zu (at the load's check; the state lists %zu)\n", made().size(), es.size());
    for (const Entry &e : es) {
        void *fn;
        uint32_t (*pool)(void *, uint32_t);
        if (resolve(e, &fn, &pool)) continue;
        std::fprintf(stderr, "[savestate] refused: unknown shim key \"%s\" at 0x%08X (no function this run made has it)\n", e.k.fkey.c_str(), e.va);
        *why = "it calls a host function this run does not know (an unknown shim key)";
        return -1;
    }
    return 0;
}

// at a load: every stable VA the state's memory may hold calls what it called when it was saved
void ss_restore(void *, const void *data, size_t n) {
    std::vector<Entry> es;
    const bool whole = parse(data, n, es);
    int placed = 0, missing = 0;
    for (const Entry &e : es) {
        void *fn;
        uint32_t (*pool)(void *, uint32_t);
        const int r = resolve(e, &fn, &pool);
        if (r == 1) continue;
        if (r == 0) {   // ss_check refused such a state; kept for a hook that is restored without it
            std::fprintf(stderr, "[shims] the state calls %s at 0x%08X, which this build does not have\n", e.k.fkey.c_str(), e.va);
            missing++;
            continue;
        }
        pool(fn, e.va);
        std::fprintf(stderr, "[shims] placed %s at 0x%08X\n", e.k.fkey.c_str(), e.va);
        placed++;
    }
    std::fprintf(stderr, "[shims] state: %zu functions%s, %d placed now, %d missing\n", es.size(), whole ? "" : " (list cut short)", placed, missing);
}

const ff7_savestate_hook g_hook = { "ffnx-shims", nullptr, ss_save, nullptr, ss_restore, nullptr, ss_check };
struct Register { Register() { ff7_savestate_register(&g_hook); } } g_register;

}  // namespace

// M3-R23: how many host functions this run has made so far (the cross-launch gap: a state lists the ones its run made;
// a run that has made fewer refuses it). Logged by tests as "[shims] made N".
extern "C" size_t ff7_shims_made(void) { return made().size(); }
