// test_savestate_files.cpp - save states with a mod's file open (src/host/ff7_savestate.c, R_FILES): read from its archive in
// place (iro:/...) or as its copy in the mod cache, saved and loaded in one process and in new ones, with FF7_MODS_DIRECT
// on and off, the mod switched off, its archive replaced, and with paths no game writes. And the game's own DeleteFileA and
// MoveFileA on a file read in place, which need the same mapped image.
//
// The game's image is mapped, not run: the test opens and reads through the game's own CreateFileA and ReadFile. Each step is
// a process of its own. The Mac has no iro: device for its C library: this program's fopen stands in for it, over the same
// operations as the console's device table (iro_device.hpp).
//
// usage: ff7_savestate_files_test <game dir>   (tests/headless/CMakeLists.txt; a step of tools/nx_check.sh --full)
#include <alloca.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include "ff7_savestate.h"
#include "iro_device.hpp"
#include "mods.h"
#include "write_iro.hpp"
extern "C" {
#include "recomp_types.h"
#include "win32hle.h"
#include "host.h"
#include "guest_alloc.h"
#include "ff7_hle.h"
}
namespace fs = std::filesystem;

static int g_fails;
#define CHECK(c) do { if (!(c)) { g_fails++; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// ---- the C library's side of the device
static std::string g_pretend;   // this path opens (an empty file), whatever it is: how a state with such a path is made
static int io_read(void *f, char *buf, int n) { return (int)ff7mods::iro_file_read((ff7mods::IroFile *)f, buf, (size_t)n, &errno); }
static fpos_t io_seek(void *f, fpos_t off, int whence) { return ff7mods::iro_file_seek((ff7mods::IroFile *)f, off, whence, &errno); }
static int io_close(void *f) { ff7mods::iro_file_close((ff7mods::IroFile *)f); return 0; }
extern "C" FILE *fopen(const char *path, const char *mode) {
    static FILE *(*const libc)(const char *, const char *) = (FILE * (*)(const char *, const char *)) dlsym(RTLD_NEXT, "fopen");
    if (!g_pretend.empty() && g_pretend == path) return tmpfile();
    if (std::strncmp(path, "iro:/", 5)) return libc(path, mode);
    ff7mods::IroFile *f = ff7mods::iro_file_open(path, std::strpbrk(mode, "wa+") ? O_RDWR : O_RDONLY, &errno);
    return f ? funopen(f, io_read, nullptr, io_seek, io_close) : nullptr;
}

// ---- what the player is told
static std::mutex g_lock;
static std::string g_note;
extern "C" void ff7_ss_notify(const char *msg) {
    std::lock_guard<std::mutex> lk(g_lock);
    g_note = msg;
}
static std::string note() {
    std::lock_guard<std::mutex> lk(g_lock);
    return g_note;
}

// ---- the game's side
static uint32_t g_own;                               // guest memory: the path, the bytes read, how many
static uintptr_t g_frame_at;                         // where the frames' host stack begins, whoever asks for one: a state knows its depth
__attribute__((noinline)) static void frame() {
    volatile char *pad = (volatile char *)alloca((uintptr_t)__builtin_frame_address(0) - g_frame_at);
    pad[0] = 0;
    ff7_savestate_frame();
    pad[0] = 1;                                      // (not a tail call: the pad stays for it)
}
// A save or load, to its end: what the player is told. (The one before may be about to end still: asked again.)
static std::string state(int load, const char *slot) {
    static const char *const busy = "A save or load is still working";
    for (int i = 0; i < 20000; i++) {
        std::string n = note();
        if (n.empty() || n == busy) {
            { std::lock_guard<std::mutex> lk(g_lock); g_note.clear(); }
            ff7_savestate_request(load, slot);
        }
        frame();
        n = note();
        if (n.rfind("State ", 0) == 0 || n.rfind("Cannot ", 0) == 0 || n.rfind("Could not ", 0) == 0) {
            std::lock_guard<std::mutex> lk(g_lock);
            g_note.clear();
            return n;
        }
        usleep(1000);
    }
    return "<nothing after 20 s>";
}
static bool saved(const char *slot) { return state(0, slot).rfind("State saved", 0) == 0; }
static bool loaded(const char *slot) {
    const std::string n = state(1, slot);
    if (n == "State loaded") return true;
    std::printf("slot %s: %s\n", slot, n.c_str());
    return false;
}
static uint32_t open_(const char *path) {
    std::strcpy((char *)G2H(g_own), path);
    const uint32_t a[7] = { g_own, 0x80000000u, 1, 0, 3, 0, 0 };
    return hle_call_guest(hle_resolve("CreateFileA"), 7, a);
}
static std::string read_(uint32_t h, uint32_t n) {
    const uint32_t a[5] = { h, g_own + 1024, n, g_own + 512, 0 };
    if (!hle_call_guest(hle_resolve("ReadFile"), 5, a)) return "<closed>";
    return std::string((const char *)G2H(g_own + 1024), MEM32(g_own + 512));
}
static void seek_(uint32_t h, uint32_t to) {
    const uint32_t a[4] = { h, to, 0, 0 };
    hle_call_guest(hle_resolve("SetFilePointer"), 4, a);
}
static std::string path_of(uint32_t h) {             // the first slot is 0x00F11E00 (kernel32_ext.c)
    char p[512];
    return hle_file_info((int)(h - 0x00F11E00u), p, sizeof p, nullptr, nullptr) ? p : "<closed>";
}

// ---- the mods: top.iro (a small stored file, one above the size the device fetches whole, a compressed one), low.iro
static std::string g_root;
static const std::string kLzs("\x07" "ABC\xEE\xF3", 6);   // unpacks to ABCABCABC
static std::string bytes(size_t n, unsigned seed) {
    std::string s(n, '\0');
    for (size_t i = 0; i < n; i++) s[i] = (char)((i * 31 + i / 251 + seed) & 0xFF);
    return s;
}
static const std::string kA = bytes(200000, 1), kBig = bytes(1500000, 2);
constexpr uint32_t A_AT = 100001, BIG_AT = 1300003;
static void mods_top() {
    write_iro(g_root + "/mods/Top.iro", { { "Field\\A.bin", 0, kA }, { "field\\big.bin", 0, kBig }, { "field\\z.bin", 1, kLzs } });
}
static void mods_load(const char *direct, bool top_on = true) {
    std::ofstream(g_root + "/mods/profile.xml") << "<Profile Language=\"en\"><Mod Path=\"Top.iro\"" << (top_on ? "" : " Enabled=\"false\"")
                                                << "/><Mod Path=\"low.iro\"/></Profile>";
    setenv("FF7_MODS_DIRECT", direct, 1);
    CHECK(ff7_mods_load((g_root + "/mods/profile.xml").c_str(), (g_root + "/modcache").c_str()) == 0);
}
static void no_copies() { fs::remove_all(g_root + "/modcache"); }
static std::string copy_of(const char *entry) { return g_root + "/modcache/top.iro/" + entry; }

// The three files as every state here has them open: slots 0-2, the first two in the middle.
constexpr uint32_t H0 = 0x00F11E00u;
static void open_three() {
    CHECK(open_("data\\field\\a.bin") == H0 && open_("data\\field\\big.bin") == H0 + 1 && open_("data\\field\\z.bin") == H0 + 2);
    seek_(H0, A_AT - 7);
    CHECK(read_(H0, 7) == kA.substr(A_AT - 7, 7));
    seek_(H0 + 1, BIG_AT);
    CHECK(read_(H0 + 2, 4) == "ABCA");
}
static bool reads_on() {
    return read_(H0, 9) == kA.substr(A_AT, 9) && read_(H0 + 1, 3000) == kBig.substr(BIG_AT, 3000) && read_(H0 + 2, 100) == "BCABC";
}
static bool in_place() { return path_of(H0) == "iro:/top.iro/Field/A.bin" && path_of(H0 + 1) == "iro:/top.iro/field/big.bin"; }
static bool copies() { return path_of(H0) == copy_of("Field/A.bin") && path_of(H0 + 1) == copy_of("field/big.bin"); }

// ---- the steps, in this order, each in a new process
// Slot 1: the files in the archive. Loaded in the same run, over other files and places.
static void step_save_direct() {
    mods_load("1");
    open_three();
    CHECK(in_place() && path_of(H0 + 2) == copy_of("field/z.bin"));
    CHECK(saved("1"));
    CHECK(reads_on() && !reads_on());
    CHECK(loaded("1") && in_place() && reads_on());
    CHECK(hle_file_reopen(0, nullptr, nullptr, 0) && open_("data\\field\\low.bin") == H0 && read_(H0, 3) == "low");
    CHECK(loaded("1") && in_place() && reads_on());
}
static void step_load_direct() {
    no_copies();
    mods_load("1");
    CHECK(loaded("1") && in_place() && path_of(H0 + 2) == copy_of("field/z.bin") && reads_on());
    CHECK(!fs::exists(copy_of("Field/A.bin")));
}
// With FF7_MODS_DIRECT=0 the same state gets the copies, made for it, then found.
static void step_load_direct_knob_off() {
    no_copies();
    mods_load("0");
    CHECK(loaded("1") && copies() && reads_on());
    CHECK(loaded("1") && copies() && reads_on());
}
static void step_load_direct_no_room() {              // no copy can be made (a full card; here something in its way)
    no_copies();
    mods_load("0");
    CHECK(open_("data\\field\\low.bin") == H0 && read_(H0, 2) == "lo");
    std::ofstream(copy_of("Field").c_str()) << "in the way";
    CHECK(fs::exists(copy_of("Field")));
    const std::string n = state(1, "1");
    std::printf("%s\n", n.c_str());
    CHECK(n.rfind("Cannot load the state: it uses a file of the mod \"top.iro\"", 0) == 0);
    CHECK(ff7_savestate_loads_applied() == 0 && read_(H0, 9) == "w");
}
// A name that fits in the state as iro:/... and not as its copy: refused for that, not for the mod being off.
static const std::string kLong = "long/" + std::string(230, 'a') + "/" + std::string(230, 'b') + ".bin";
static void step_copy_path_too_long() {
    mods_load("1");
    CHECK(open_(("data/" + kLong).c_str()) == H0 && read_(H0, 2) == "fa" && path_of(H0) == "iro:/low.iro/" + kLong);
    CHECK(saved("4") && loaded("4") && read_(H0, 9) == "r");
    mods_load("0");
    const std::string n = state(1, "4");
    std::printf("%s\n", n.c_str());
    CHECK(n == "Cannot load the state: it uses a file of the mod \"low.iro\", whose path is too long as a copy on the SD card");
    CHECK(ff7_savestate_loads_applied() == 1);
}
// Slot 2: made with FF7_MODS_DIRECT=0, so it names the copies.
static void step_save_copies() {
    no_copies();
    mods_load("0");
    open_three();
    CHECK(copies() && saved("2"));
}
static void step_load_copies() {                      // the copies there, then not, on the device and without it
    mods_load("1");
    CHECK(fs::exists(copy_of("Field/A.bin")));
    CHECK(loaded("2") && in_place() && reads_on());
    no_copies();
    CHECK(loaded("2") && in_place() && reads_on() && !fs::exists(copy_of("Field/A.bin")));
}
static void step_load_copies_knob_off() {
    mods_load("0");
    CHECK(!fs::exists(copy_of("Field/A.bin")));
    CHECK(loaded("2") && copies() && reads_on());
    CHECK(loaded("2") && copies() && reads_on());
}
// The mod switched off: a state that reads its archive is refused, and the game goes on; one that names the copies loads with them.
static void step_mod_off() {
    mods_load("1", false);
    CHECK(open_("data\\field\\low.bin") == H0 && read_(H0, 2) == "lo");
    MEM32(g_own + 2048) = 0x12345678u;
    const std::string n = state(1, "1");
    std::printf("%s\n", n.c_str());
    CHECK(n == "Cannot load the state: it uses a file of the mod \"top.iro\", which is off, gone or changed (or the SD card is full)");
    CHECK(ff7_savestate_loads_applied() == 0 && MEM32(g_own + 2048) == 0x12345678u);
    CHECK(path_of(H0) == "iro:/low.iro/field/low.bin" && read_(H0, 9) == "w");
    CHECK(fs::exists(copy_of("Field/A.bin")));
    CHECK(loaded("2") && copies() && reads_on());
}
// The archive replaced: a shorter file is read at its end; one that is gone refuses the state.
static void step_archive_replaced() {
    write_iro(g_root + "/mods/Top.iro", { { "Field\\A.bin", 0, "short" }, { "field\\big.bin", 0, kBig }, { "field\\z.bin", 1, kLzs } });
    mods_load("1");
    CHECK(loaded("1") && in_place());
    CHECK(read_(H0, 9).empty() && read_(H0 + 1, 3000) == kBig.substr(BIG_AT, 3000));
    seek_(H0, 1);
    CHECK(read_(H0, 9) == "hort");
    write_iro(g_root + "/mods/Top.iro", { { "field\\big.bin", 0, kBig }, { "field\\z.bin", 1, kLzs } });
    mods_load("1");
    CHECK(state(1, "1").rfind("Cannot load the state: it uses a file of the mod \"top.iro\"", 0) == 0);
    mods_top();
}
// Paths and modes the game never has open.
static void step_refused() {
    mods_load("1");
    static const char *const out = "R_FILES: names a path outside the game and save-state folders", *const up = "R_FILES: names a path through \"..\"",
                      *const dev = "R_FILES: names a path with a device (':') inside", *const mod = "it uses a file of the mod \"";
    static const struct { const char *path, *mode, *why; } bad[] = {
        { "iro:/top.iro/Field/A.bin", "rb+", out }, { "iro:/top.iro/Field/A.bin", "wb+", out },
        { "iro:/top.iro/../low.iro/field/low.bin", "rb", up }, { "iro:/../top.iro/Field/A.bin", "rb", up }, { "iro:/top.iro/x/..", "rb", up },
        { "iro:/top.iro/./Field/A.bin", "rb", out }, { "iro:/./Field/A.bin", "rb", out }, { "iro:/top.iro//Field/A.bin", "rb", out },
        { "iro://top.iro/Field/A.bin", "rb", out }, { "iro:/top.iro/Field/", "rb", out }, { "iro:/top.iro/", "rb", out },
        { "iro:/top.iro", "rb", out }, { "iro:/", "rb", out }, { "iro:/top.iro/Field\\A.bin", "rb", out }, { "IRO:/top.iro/Field/A.bin", "rb", out },
        { "iro:/top.iro/Field/A.bin:x", "rb", dev }, { "iro:/iro:/top.iro/Field/A.bin", "rb", dev }, { "sdmc:/iro:/top.iro/Field/A.bin", "rb", dev },
        { "iro:top.iro/Field/A.bin", "rb", dev }, { "iro2:/top.iro/Field/A.bin", "rb", out },
        { "iro:/gone.iro/Field/A.bin", "rb", mod }, { "iro:/top.iro/Field/none.bin", "rb", mod }, { "iro:/top.iro/.ff7r-stamp", "rb", mod } };
    for (const auto &b : bad) {
        g_pretend = b.path;
        CHECK(hle_file_reopen(5, b.path, b.mode, 0) && saved("3"));
        g_pretend.clear();
        CHECK(hle_file_reopen(5, nullptr, nullptr, 0));
        const std::string n = state(1, "3");
        if (n.find(b.why) == std::string::npos) { g_fails++; std::printf("FAIL %s (%s): %s\n", b.path, b.mode, n.c_str()); }
    }
    CHECK(ff7_savestate_loads_applied() == 0);
}

// The game deletes or moves a mod's file that is read in place: that happens to its copy, and the next open has the mod's file again.
static bool delete_(const char *path) {
    std::strcpy((char *)G2H(g_own), path);
    return hle_call_guest(hle_resolve("DeleteFileA"), 1, &g_own) != 0;
}
static bool move_(const char *from, const char *to) {
    std::strcpy((char *)G2H(g_own), from);
    std::strcpy((char *)G2H(g_own + 1024), to);
    const uint32_t a[2] = { g_own, g_own + 1024 };
    return hle_call_guest(hle_resolve("MoveFileA"), 2, a) != 0;
}
static void step_delete_and_move() {
    const std::string copy = copy_of("Field/A.bin"), moved = g_root + "/game/data/field/moved.bin";
    no_copies();
    fs::create_directories(g_root + "/game/data/field");
    mods_load("1");
    CHECK(open_("data\\field\\a.bin") == H0 && path_of(H0) == "iro:/top.iro/Field/A.bin");
    CHECK(delete_("data\\field\\a.bin") && !fs::exists(copy) && read_(H0, 9) == kA.substr(0, 9));
    CHECK(open_("data\\field\\a.bin") == H0 + 1 && path_of(H0 + 1) == copy && read_(H0 + 1, 9) == kA.substr(0, 9));
    CHECK(!delete_("data\\field\\none.bin"));
    no_copies();
    mods_load("1");
    CHECK(move_("data\\field\\a.bin", "data\\field\\moved.bin") && !fs::exists(copy) && fs::file_size(moved) == kA.size());
    CHECK(open_("data\\field\\moved.bin") == H0 + 2 && read_(H0 + 2, 9) == kA.substr(0, 9));
    CHECK(open_("data\\field\\a.bin") == H0 + 3 && path_of(H0 + 3) == copy && read_(H0 + 3, 9) == kA.substr(0, 9));
    fs::remove_all(g_root + "/game/data");
}

static const struct { const char *name; void (*fn)(); } kSteps[] = {
#define STEP(n) { #n, step_##n }
    STEP(save_direct), STEP(load_direct), STEP(load_direct_knob_off), STEP(load_direct_no_room), STEP(copy_path_too_long), STEP(save_copies),
    STEP(load_copies), STEP(load_copies_knob_off), STEP(mod_off), STEP(archive_replaced), STEP(refused),
    STEP(delete_and_move),
};

int main(int argc, char **argv) {
    if (argc == 4 && !std::strcmp(argv[1], "--step")) {
        g_root = argv[3];
        ff7_savestate_set_stack_top(__builtin_frame_address(0));
        g_frame_at = ((uintptr_t)__builtin_frame_address(0) - 65536) & ~(uintptr_t)15;
        if (chdir((g_root + "/game").c_str()) || guest_mem_init(GUEST_WINDOW_SIZE, 0) || guest_alloc_init(FF7_ARENA_LO, FF7_ARENA_HI) ||
            ff7_virtual_init(FF7_VM_LO, FF7_VM_HI)) return 70;
        ff7_hle_register();
        recomp_host_init();
        if (recomp_host_boot_permissive("ff7_en.exe")) return 71;
        mach_enter();                                // first: it gives the thread its guest stack
        g_own = H2G(guest_calloc(1, 0x20000));
        g_esp = g_own + 0x1F000u;
        ff7mods::iro_device_test(true);
        for (const auto &s : kSteps) if (!std::strcmp(s.name, argv[2])) s.fn();
        std::fflush(stdout);
        ff7_savestate_shutdown();
        _exit(g_fails != 0);
    }
    if (argc != 2) { std::fprintf(stderr, "usage: %s <game dir>\n", argv[0]); return 64; }
    char dir[] = "/tmp/ff7-savestate-files-XXXXXX";
    if (!mkdtemp(dir)) return 70;
    g_root = fs::canonical(dir).string();
    for (const char *d : { "/game", "/mods" }) fs::create_directory(g_root + d);
    fs::create_symlink(fs::canonical(std::string(argv[1]) + "/ff7_en.exe"), g_root + "/game/ff7_en.exe");
    mods_top();
    write_iro(g_root + "/mods/low.iro", { { "field\\low.bin", 0, "low" }, { kLong, 0, "far" } });
    int failed = 0;
    for (const auto &s : kSteps) {
        std::printf("%s\n", s.name);
        std::fflush(stdout);
        const std::string log = g_root + "/" + s.name + ".log";
        const pid_t pid = fork();
        if (pid == 0) {
            const int fd = open(log.c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0644);
            dup2(fd, 2);
            execl(argv[0], argv[0], "--step", s.name, g_root.c_str(), (char *)nullptr);
            _exit(127);
        }
        int st = 0;
        waitpid(pid, &st, 0);
        if (st) { failed++; std::printf("%s FAILED (status 0x%X; %s)\n", s.name, st, log.c_str()); }
    }
    if (!failed) fs::remove_all(g_root);
    std::printf("%s: %zu steps, %d failed\n", failed ? "FAILED" : "ok", sizeof kSteps / sizeof kSteps[0], failed);
    return failed != 0;
}
