#include "nx_pure.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Switch 1 (S1a Task 7 ruling; docs/NX_NOTES.md "Switch 1 (S1a)"): host 2048 MB, the size every Switch 1 game run
 * used, kept for heavy mods (Mesa's GPU memory comes from this heap); keep = max(4 x the 48 MB guest peak, 256 MB);
 * min host 674 MB = the measured 449 MB host peak + 50%. On the 2977 MB handed heap the guest gets 929 MB. */
nx_heap_limits nx_heap_limits_for(int switch2)
{
    const nx_heap_limits sw2 = {3072, 2304, 1024}, sw1 = {2048, 256, 674};
    return switch2 ? sw2 : sw1;
}

nx_heap_limits nx_heap_limits_current(void)
{
#ifdef __SWITCH2__
    return nx_heap_limits_for(1);
#else
    return nx_heap_limits_for(0);
#endif
}

nx_heap_plan nx_heap_split(uint64_t override_bytes, uint64_t want_host_bytes, uint64_t granule,
                           const nx_heap_limits *lim)
{
    nx_heap_plan p = {0, 0};
    if (granule == 0) granule = 1;
    const uint64_t total = override_bytes - override_bytes % granule;
    uint64_t host = (want_host_bytes + granule - 1) / granule * granule;
    if (host > total) host = total;
    const uint64_t keep = (uint64_t)lim->keep_mb * NX_MB;
    if (total - host < keep) {
        host = total > keep ? (total - keep) / granule * granule : 0;
    }
    if (host < (uint64_t)lim->min_host_mb * NX_MB) return p;   /* refuse */
    p.host_bytes = host;
    p.give_back_bytes = override_bytes - host;
    return p;
}

/* Applet mode only. A title with no system resource memory (SystemResourceSize 0: every Switch 1 title, Q-S1-1) is
 * fine in title takeover: the guest window is heap-backed there (guest_mem_horizon.c logs which backend it took). */
const char *nx_launch_problem(const nx_launch_info *li)
{
    if (li->applet_type != 0)
        return "Launch ff7-recomp-nx by holding R while starting a game (title takeover). "
               "Applet mode does not have enough memory.";
    return NULL;
}

const char *nx_launch_refusal(const nx_launch_info *li, const char *heap_problem)
{
    const char *p = nx_launch_problem(li);
    return p ? p : heap_problem;
}

int nx_boot_failure_message(int code, char *buf, size_t n)
{
    if (!buf || n == 0) return 0;
    int len;
    switch (code) {
    /* two sentences and 200 characters at most each (tests/nx/test_nx_pure.c): what failed, then what to do */
    case NX_BOOT_ERR_GAME_DIR:
        len = snprintf(buf, n, "The game folder sdmc:/ff7-recomp-nx/game could not be opened (boot error 66). "
                               "Run the builder again to copy the game files to the SD card.");
        break;
    case NX_BOOT_ERR_MEMORY:
        len = snprintf(buf, n, "The game's memory could not be set up (boot error 70). Start ff7-recomp-nx by "
                               "holding R while starting a game (title takeover); see logs/ff7.log.");
        break;
    case NX_BOOT_ERR_EXE:
        len = snprintf(buf, n, "ff7_en.exe could not be loaded (boot error 71): it is damaged or not a Windows "
                               "program. Run the builder again to copy it to the SD card.");
        break;
    case NX_BOOT_ERR_FFNX:
        len = snprintf(buf, n, "FFNx refused ff7_en.exe (boot error 72): it is not the Steam 1.02 English (US) exe. "
                               "Run the builder again to copy that exe to the SD card; see game/FFNx.log.");
        break;
    default:
        len = snprintf(buf, n, "The game could not start (boot error %d). Details: "
                               "sdmc:/ff7-recomp-nx/logs/ff7.log and nx.log.", code);
        break;
    }
    if (len < 0) {
        buf[0] = 0;
        return 0;
    }
    return (size_t)len < n ? len : (int)(n - 1);
}

const char *nx_boot_failure_name(int code)
{
    switch (code) {
    case NX_BOOT_ERR_GAME_DIR: return "the game folder";
    case NX_BOOT_ERR_MEMORY: return "the game's memory";
    case NX_BOOT_ERR_EXE: return "loading the exe";
    case NX_BOOT_ERR_FFNX: return "FFNx refused the exe";
    default: return "unknown";
    }
}

int nx_env_load(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[1024];
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        size_t len = strlen(line);
        if (len == sizeof line - 1 && line[len - 1] != '\n') {   /* overlong line: drop the rest of it */
            int c;
            while ((c = fgetc(f)) != EOF && c != '\n') {}
            continue;
        }
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (!eq || eq == line || line[0] == '#') continue;
        *eq = 0;
        if (setenv(line, eq + 1, 1) == 0) n++;
    }
    fclose(f);
    return n;
}

int64_t nx_marker_time(const char *text)
{
    long long t = 0;
    if (!text || sscanf(text, "running %lld", &t) != 1 || t < 0) return 0;
    return (int64_t)t;
}

/* The value of `key` in "key=value; key=value" (a whole key), its length in *len; NULL when absent. */
static const char *field_value(const char *fields, const char *key, size_t *len)
{
    const size_t kl = strlen(key);
    for (const char *p = fields; p && *p;) {
        const char *end = strstr(p, "; ");
        const size_t n = end ? (size_t)(end - p) : strlen(p);
        if (n > kl && !strncmp(p, key, kl) && p[kl] == '=') {
            *len = n - kl - 1;
            return p + kl + 1;
        }
        p = end ? end + 2 : NULL;
    }
    return NULL;
}

int nx_erpt_fields_say_crash(const char *fields, uint64_t self)
{
    if (!fields) return 0;
    size_t n = 0;
    const char *flag = field_value(fields, "CrashReportFlag", &n);
    if (!flag || n != 4 || strncmp(flag, "true", 4)) return 0;
    if (!self) return 1;
    const char *pid = field_value(fields, "ProgramId", &n);
    if (!pid || n != 16) return 0;
    char want[17];
    snprintf(want, sizeof want, "%016llx", (unsigned long long)self);
    for (size_t k = 0; k < 16; k++)
        if (tolower((unsigned char)pid[k]) != want[k]) return 0;
    return 1;
}

int nx_log_tail_exception(const char *tail)
{
    if (!tail) return 0;
    for (const char *p = tail; (p = strstr(p, "==== nx boot ====")) != NULL;) tail = p += 17;
    static const char *const lines[] = {"nx: EXCEPTION ", "nx: abort() on the main thread"};
    for (size_t k = 0; k < sizeof lines / sizeof *lines; k++)
        for (const char *p = tail; (p = strstr(p, lines[k])) != NULL; p++)
            if (p == tail || p[-1] == '\n') return 1;
    return 0;
}

int nx_marker_wrote_ff7log(const char *text)
{
    if (!text) return 0;
    for (const char *p = strchr(text, '\n'); p; p = strchr(p, '\n')) {
        p++;   /* the start of a line after the first */
        const size_t n = strcspn(p, "\r\n");
        if (n == 7 && memcmp(p, "ff7.log", 7) == 0) return 1;
    }
    return 0;
}

uint32_t nx_erpt_candidates(const uint8_t *list, int64_t from, uint32_t max, uint32_t *idx)
{
    uint32_t count = 0, n = 0;
    memcpy(&count, list, 4);
    for (uint32_t k = 0; k < count && k < 12 && n < max; k++) {
        int64_t when = 0;
        memcpy(&when, list + 8 + (size_t)k * NX_ERPT_ENTRY + NX_ERPT_WHEN, 8);
        if (from && when < from - 5) break;
        idx[n++] = k;
    }
    return n;
}

/* ---- M4b fix round 4: an erpt report's body (msgpack) ---- */

typedef enum { MP_BAD, MP_STR, MP_BIN, MP_UINT, MP_INT, MP_BOOL, MP_NIL, MP_FLOAT, MP_ARRAY, MP_MAP } mp_kind;
typedef struct {
    mp_kind kind;
    const uint8_t *data;   /* MP_STR/MP_BIN: the bytes */
    uint64_t len;          /* MP_STR/MP_BIN: their length; MP_ARRAY/MP_MAP: the element count */
    uint64_t u;            /* MP_UINT, MP_BOOL */
    int64_t i;             /* MP_INT */
} mp_val;

static uint64_t mp_be(const uint8_t *p, unsigned bytes)
{
    uint64_t v = 0;
    for (unsigned k = 0; k < bytes; k++) v = v << 8 | p[k];
    return v;
}

/* One value's head at p (at most end): its kind, and where its contents (or, for scalars, the next value) begin.
 * NULL when it runs past end or the byte is not msgpack. */
static const uint8_t *mp_head(const uint8_t *p, const uint8_t *end, mp_val *v)
{
    if (p >= end) return NULL;
    const uint8_t b = *p++;
    memset(v, 0, sizeof *v);
    unsigned n = 0;   /* length bytes (str/bin/array/map) or value bytes (numbers) */
    if (b <= 0x7F) { v->kind = MP_UINT; v->u = b; return p; }
    if (b >= 0xE0) { v->kind = MP_INT; v->i = (int8_t)b; return p; }
    if ((b & 0xF0) == 0x80) { v->kind = MP_MAP; v->len = b & 15; return p; }
    if ((b & 0xF0) == 0x90) { v->kind = MP_ARRAY; v->len = b & 15; return p; }
    if ((b & 0xE0) == 0xA0) {
        v->kind = MP_STR;
        v->len = b & 31;
    } else {
        switch (b) {
        case 0xC0: v->kind = MP_NIL; return p;
        case 0xC2: case 0xC3: v->kind = MP_BOOL; v->u = b == 0xC3; return p;
        case 0xC4: case 0xC5: case 0xC6: v->kind = MP_BIN; n = 1u << (b - 0xC4); break;
        case 0xD9: case 0xDA: case 0xDB: v->kind = MP_STR; n = 1u << (b - 0xD9); break;
        case 0xCA: case 0xCB:
            v->kind = MP_FLOAT;
            n = b == 0xCA ? 4 : 8;
            return (size_t)(end - p) < n ? NULL : p + n;
        case 0xCC: case 0xCD: case 0xCE: case 0xCF:
            v->kind = MP_UINT;
            n = 1u << (b - 0xCC);
            if ((size_t)(end - p) < n) return NULL;
            v->u = mp_be(p, n);
            return p + n;
        case 0xD0: case 0xD1: case 0xD2: case 0xD3: {
            v->kind = MP_INT;
            n = 1u << (b - 0xD0);
            if ((size_t)(end - p) < n) return NULL;
            const uint64_t raw = mp_be(p, n), sign = 1ull << (n * 8 - 1);
            v->i = n == 8 ? (int64_t)raw : (int64_t)(raw ^ sign) - (int64_t)sign;
            return p + n;
        }
        case 0xDC: case 0xDD: case 0xDE: case 0xDF:
            v->kind = b <= 0xDD ? MP_ARRAY : MP_MAP;
            n = (b == 0xDC || b == 0xDE) ? 2 : 4;
            if ((size_t)(end - p) < n) return NULL;
            v->len = mp_be(p, n);
            return p + n;
        default: return NULL;   /* ext types and the reserved byte: not in erpt's reports */
        }
        if ((size_t)(end - p) < n) return NULL;
        v->len = mp_be(p, n);
        p += n;
    }
    if ((uint64_t)(end - p) < v->len) return NULL;
    v->data = p;
    return p + v->len;
}

/* Past one whole value (arrays and maps with their elements); NULL when it runs past end or nests too deep. */
static const uint8_t *mp_skip(const uint8_t *p, const uint8_t *end, int depth)
{
    mp_val v;
    if (depth > 16 || !(p = mp_head(p, end, &v))) return NULL;
    const uint64_t items = v.kind == MP_ARRAY ? v.len : v.kind == MP_MAP ? 2 * v.len : 0;
    for (uint64_t k = 0; k < items && p; k++) p = mp_skip(p, end, depth + 1);
    return p;
}

/* Calls each(key, value, ctx) for the body's top-level fields until it returns nonzero; stops at the first field that
 * is cut off or not string-keyed. */
typedef int (*mp_field_fn)(const mp_val *key, const mp_val *val, void *ctx);
static void mp_walk(const uint8_t *p, const uint8_t *end, mp_field_fn each, void *ctx)
{
    mp_val map, key, val;
    if (!(p = mp_head(p, end, &map)) || map.kind != MP_MAP) return;
    for (uint64_t k = 0; k < map.len; k++) {
        const uint8_t *vp = mp_head(p, end, &key);
        if (!vp || key.kind != MP_STR || !mp_head(vp, end, &val)) return;
        const uint8_t *next = mp_skip(vp, end, 0);
        if (!next || each(&key, &val, ctx)) return;
        p = next;
    }
}

typedef struct { char *code; size_t cn; int found; } code_ctx;
static int find_code(const mp_val *key, const mp_val *val, void *ctx)
{
    code_ctx *c = ctx;
    if (key->len != 9 || memcmp(key->data, "ErrorCode", 9) || val->kind != MP_STR) return 0;
    const size_t k = val->len < c->cn - 1 ? (size_t)val->len : c->cn - 1;
    memcpy(c->code, val->data, k);
    c->code[k] = 0;
    c->found = 1;
    return 1;
}

int nx_erpt_error_code(const uint8_t *rep, size_t n, char *code, size_t cn)
{
    if (!code || !cn) return 0;
    code[0] = 0;
    if (!rep || !n) return 0;
    code_ctx c = {code, cn, 0};
    mp_walk(rep, rep + n, find_code, &c);
    if (c.found) return 1;
    /* not a map at the start (or no such field in it): the first reader's byte scan, "ErrorCode" then a fixstr */
    for (size_t at = 0; at + 10 < n; at++) {
        if (memcmp(rep + at, "ErrorCode", 9) || (rep[at + 9] & 0xE0) != 0xA0) continue;
        size_t len = rep[at + 9] & 31;
        if (at + 10 + len > n) len = n - at - 10;
        if (len > cn - 1) len = cn - 1;
        memcpy(code, rep + at + 10, len);
        code[len] = 0;
        return 1;
    }
    return 0;
}

typedef struct { char *out; size_t on, at; uint32_t count; } fields_ctx;
static void fields_put(fields_ctx *c, const char *s, size_t len)
{
    if (c->at + 1 >= c->on) return;
    const size_t room = c->on - 1 - c->at, k = len < room ? len : room;
    memcpy(c->out + c->at, s, k);
    c->at += k;
    c->out[c->at] = 0;
}
static int put_field(const mp_val *key, const mp_val *val, void *ctx)
{
    fields_ctx *c = ctx;
    char tmp[48];
    fields_put(c, (const char *)key->data, (size_t)key->len);
    fields_put(c, "=", 1);
    switch (val->kind) {
    case MP_STR: fields_put(c, (const char *)val->data, (size_t)val->len); break;
    case MP_UINT: fields_put(c, tmp, (size_t)snprintf(tmp, sizeof tmp, "%llu", (unsigned long long)val->u)); break;
    case MP_INT: fields_put(c, tmp, (size_t)snprintf(tmp, sizeof tmp, "%lld", (long long)val->i)); break;
    case MP_BOOL: fields_put(c, val->u ? "true" : "false", val->u ? 4 : 5); break;
    case MP_NIL: fields_put(c, "nil", 3); break;
    case MP_FLOAT: fields_put(c, "(float)", 7); break;
    case MP_BIN:
        for (uint64_t k = 0; k < val->len && k < 16; k++)
            fields_put(c, tmp, (size_t)snprintf(tmp, sizeof tmp, "%02x", val->data[k]));
        if (val->len > 16)
            fields_put(c, tmp, (size_t)snprintf(tmp, sizeof tmp, "..(%llu bytes)", (unsigned long long)val->len));
        break;
    case MP_ARRAY: case MP_MAP:
        fields_put(c, tmp, (size_t)snprintf(tmp, sizeof tmp, "[%llu]", (unsigned long long)val->len));
        break;
    default: fields_put(c, "?", 1); break;
    }
    fields_put(c, "; ", 2);
    c->count++;
    return 0;
}

uint32_t nx_erpt_fields(const uint8_t *rep, size_t n, char *out, size_t on)
{
    if (!out || !on) return 0;
    out[0] = 0;
    if (!rep || !n) return 0;
    fields_ctx c = {out, on, 0, 0};
    mp_walk(rep, rep + n, put_field, &c);
    return c.count;
}

typedef struct { uint64_t pid; int found; } pid_ctx;
static int find_program_id(const mp_val *key, const mp_val *val, void *ctx)
{
    pid_ctx *c = ctx;
    if (key->len != 9 || memcmp(key->data, "ProgramId", 9)) return 0;
    if (val->kind != MP_STR || val->len == 0 || val->len > 16) return 1;
    uint64_t v = 0;
    for (uint64_t k = 0; k < val->len; k++) {
        const uint8_t ch = val->data[k];
        const int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10
                    : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
        if (d < 0) return 1;
        v = v << 4 | (uint64_t)d;
    }
    c->pid = v;
    c->found = 1;
    return 1;
}

int nx_erpt_program_id(const uint8_t *rep, size_t n, uint64_t *pid)
{
    pid_ctx c = {0, 0};
    if (rep && n) mp_walk(rep, rep + n, find_program_id, &c);
    if (pid) *pid = c.found ? c.pid : 0;
    return c.found;
}

uint32_t nx_erpt_prefer(const uint64_t *pid, uint32_t n, uint64_t self, uint32_t max, uint32_t *idx)
{
    /* how many of ours fit (the newest of them), then the newest others fill what is left; kept in list order */
    uint32_t mine = 0, others = 0, got = 0;
    for (uint32_t k = 0; k < n; k++)
        if (self && pid[k] == self && mine < max) mine++;
    for (uint32_t k = 0, m = 0; k < n && got < max; k++) {
        const int is_mine = self && pid[k] == self;
        if (is_mine ? m++ < mine : others++ < max - mine) idx[got++] = k;
    }
    return got;
}

const char *nx_erpt_meaning(const char *code)
{
    if (!code) code = "";
    static const struct { const char *code, *text; } known[] = {
        {"2168-0000", "an instruction the processor doesn't know (undefined instruction)"},
        {"2168-0001", "a jump to a place with no code (instruction abort)"},
        {"2168-0002", "memory read or written where there is none (data abort)"},
        {"2168-0003", "a misaligned access"},
        {"2168-0006", "the program ended itself (a break: libnx's diagAbortWithResult, or abort)"},
        {"2168-0008", "a system call the kernel didn't allow (forbidden SVC)"},
        /* libnx's LibnxError (switch/result.h): its own start-up stops */
        {"2345-0002", "libnx: out of memory"},
        {"2345-0015", "libnx: a heap allocation failed"},
        {"2345-0030", "libnx: the start-up could not open sm (the service manager)"},
        {"2345-0031", "libnx: the start-up could not open the applet service (am: appletInitialize)"},
        {"2345-0032", "libnx: the start-up could not open hid"},
        {"2345-0033", "libnx: the start-up could not open fs"},
        {"2345-0038", "libnx: the start-up could not open time"},
        /* nx-hbloader's diagAbortWithResult codes (its loadNro as in the upstream source; the loader on the card may
         * differ) */
        {"2347-0003", "the homebrew loader (hbloader) could not open the next NRO"},
        {"2347-0009", "the homebrew loader (hbloader) could not set up its heap"},
        {"2347-0018", "the homebrew loader (hbloader) could not map the next NRO's code (svcMapProcessCodeMemory)"},
        {"2347-0024", "the homebrew loader (hbloader) could not unmap the previous NRO's .text"},
        {"2347-0025", "the homebrew loader (hbloader) could not unmap the previous NRO's .rodata"},
        {"2347-0026", "the homebrew loader (hbloader) could not unmap the previous NRO's .data/.bss"},
        {"2347-0404", "the homebrew loader (hbloader) could not mount the SD card"},
    };
    for (size_t k = 0; k < sizeof known / sizeof known[0]; k++)
        if (!strcmp(code, known[k].code)) return known[k].text;
    if (!strncmp(code, "2168-", 5)) return "a processor fault";
    if (!strncmp(code, "2345-", 5)) return "libnx (the runtime) stopped the program itself";
    if (!strncmp(code, "2347-", 5)) return "the homebrew loader (hbloader) stopped itself";
    if (!strncmp(code, "2001-", 5)) return "a kernel result";
    return "an error code this program does not know";
}

int nx_heap_restore_allowed(int release_rc) { return release_rc == 0; }

int nx_static_fatal_route(int main_started, int on_main)
{
    if (!main_started) return NX_FATAL_BEFORE_MAIN;
    return on_main ? NX_FATAL_DIALOG_NOW : NX_FATAL_HANDOFF;
}

/* ---- M4a: the process modes and the next load ---- */

nx_mode nx_mode_from_args(int argc, char *const argv[], int relaunch_on, char *why, size_t n)
{
    const char *unknown = NULL;
    for (int i = 1; i < argc && argv && argv[i]; i++) {
        if (!strcmp(argv[i], "--play")) {
            if (why && n) snprintf(why, n, "--play");
            return NX_MODE_GAME;
        }
        if (!strcmp(argv[i], "--launcher")) {
            if (why && n) snprintf(why, n, "--launcher");
            return NX_MODE_LAUNCHER;
        }
        if (!unknown) unknown = argv[i];
    }
    if (why && n) {
        if (unknown) snprintf(why, n, "unknown argument %s: as no arguments", unknown);
        else snprintf(why, n, "no arguments");
    }
    return relaunch_on ? NX_MODE_LAUNCHER : NX_MODE_GAME;
}

const char *nx_self_path_why(int argc, char *const argv[], char *why, size_t n)
{
    const char *a = argc > 0 && argv ? argv[0] : NULL;
    if (!a) {
        if (why && n) snprintf(why, n, "no argv[0]: the default");
        return NX_NRO_PATH;
    }
    const size_t len = strlen(a);
    if (len >= NX_NEXT_LOAD_PATH_MAX) {
        if (why && n) snprintf(why, n, "argv[0] is %zu bytes, over the loader's %u: the default", len,
                               NX_NEXT_LOAD_PATH_MAX - 1);
        return NX_NRO_PATH;
    }
    if (strncmp(a, "sdmc:/", 6) != 0 || len < 6 + 4 || strcmp(a + len - 4, ".nro") != 0) {
        if (why && n) snprintf(why, n, "argv[0] \"%s\" is not an sdmc:/ .nro path: the default", a);
        return NX_NRO_PATH;
    }
    if (why && n) snprintf(why, n, "argv[0]");
    return a;
}

const char *nx_self_path(int argc, char *const argv[])
{
    return nx_self_path_why(argc, argv, NULL, 0);
}

int nx_next_load_argv(nx_next next, const char *self, char *out, size_t n)
{
    if (out && n) out[0] = 0;
    if (!out || !n || !self || (next != NX_NEXT_PLAY && next != NX_NEXT_LAUNCHER)) return -1;
    const int len = snprintf(out, n, "\"%s\" %s", self, next == NX_NEXT_PLAY ? "--play" : "--launcher");
    if (len < 0 || (size_t)len >= n) {
        out[0] = 0;
        return -1;
    }
    return 0;
}

nx_next nx_exit_target(nx_mode mode, nx_next requested, int relaunch_on)
{
    if (!relaunch_on) return NX_NEXT_NONE;
    if (requested != NX_NEXT_NONE) return requested;
    return mode == NX_MODE_GAME ? NX_NEXT_LAUNCHER : NX_NEXT_NONE;
}

int nx_nextload_format(char *out, size_t n, uint64_t tick, nx_next t, int64_t when)
{
    if (out && n) out[0] = 0;
    if (!out || !n || (t != NX_NEXT_PLAY && t != NX_NEXT_LAUNCHER)) return -1;
    const int len = snprintf(out, n, "tick=%llu target=%s time=%lld\n", (unsigned long long)tick, nx_next_name(t),
                             (long long)when);
    if (len < 0 || (size_t)len >= n) {
        out[0] = 0;
        return -1;
    }
    return 0;
}

int nx_nextload_parse_ex(const char *text, uint64_t *tick, nx_next *t, int64_t *when)
{
    unsigned long long v = 0;
    long long w = 0;
    char name[16];
    if (!text) return -1;
    const int got = sscanf(text, "tick=%llu target=%15s time=%lld", &v, name, &w);
    if (got < 2) return -1;
    nx_next which;
    if (!strcmp(name, "play")) which = NX_NEXT_PLAY;
    else if (!strcmp(name, "launcher")) which = NX_NEXT_LAUNCHER;
    else return -1;
    if (tick) *tick = (uint64_t)v;
    if (t) *t = which;
    if (when) *when = got == 3 && w > 0 ? (int64_t)w : 0;
    return 0;
}

int nx_nextload_parse(const char *text, uint64_t *tick, nx_next *t) { return nx_nextload_parse_ex(text, tick, t, NULL); }

static int nx_fm_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

int nx_nextload_format_note(char *out, size_t n, uint64_t tick, nx_next t, int64_t when, const nx_nextload_note *note)
{
    if (nx_nextload_format(out, n, tick, t, when) != 0) return -1;
    if (!note) return 0;
    const size_t at = strlen(out) - 1;   /* over the newline */
    /* fm is written only when it is a short word of the characters the reader takes (round 8) */
    size_t fl = 0;
    while (fl < sizeof note->fm && note->fm[fl] && nx_fm_char(note->fm[fl])) fl++;
    const int fm_ok = fl > 0 && fl < sizeof note->fm && !note->fm[fl];
    const int len = snprintf(out + at, n - at, " la=%u focus_ms=%llu msgs=%u%s%s\n", note->la,
                             (unsigned long long)note->focus_ms, note->msgs, fm_ok ? " fm=" : "", fm_ok ? note->fm : "");
    if (len < 0 || (size_t)len >= n - at) {
        out[0] = 0;
        return -1;
    }
    return 0;
}

int nx_nextload_parse_note(const char *text, nx_nextload_note *note)
{
    if (note) memset(note, 0, sizeof *note);
    if (nx_nextload_parse_ex(text, NULL, NULL, NULL) != 0) return -1;
    unsigned long long tick = 0, focus = 0;
    long long when = 0;
    unsigned la = 0, msgs = 0;
    char name[16];
    if (sscanf(text, "tick=%llu target=%15s time=%lld la=%u focus_ms=%llu msgs=%u", &tick, name, &when, &la, &focus,
               &msgs) != 6)
        return 0;
    if (note) {
        note->la = la;
        note->focus_ms = (uint64_t)focus;
        note->msgs = msgs;
        const char *fm = strstr(text, " fm=");
        if (fm) {
            size_t i = 0;
            for (fm += 4; i < sizeof note->fm - 1 && nx_fm_char(fm[i]); i++) note->fm[i] = fm[i];
            note->fm[i] = 0;
        }
    }
    return 1;
}

nx_settle nx_play_settle(uint64_t now_ms, uint64_t last_change_ms, int focus, int la_open, unsigned settle_ms,
                         unsigned *wait_left_ms)
{
    unsigned sink;
    if (!wait_left_ms) wait_left_ms = &sink;
    *wait_left_ms = 0;
    if (la_open) return NX_SETTLE_REFUSE;
    if (focus != 1) {   /* AppletFocusState_InFocus */
        *wait_left_ms = settle_ms;
        return NX_SETTLE_WAIT;
    }
    if (settle_ms == 0 || last_change_ms == 0) return NX_SETTLE_GO;
    if (last_change_ms > now_ms) {
        *wait_left_ms = settle_ms;
        return NX_SETTLE_WAIT;
    }
    const uint64_t held = now_ms - last_change_ms;
    if (held < settle_ms) {
        *wait_left_ms = (unsigned)(settle_ms - held);
        return NX_SETTLE_WAIT;
    }
    return NX_SETTLE_GO;
}

const char *nx_play_settle_name(nx_settle s)
{
    switch (s) {
    case NX_SETTLE_GO: return "go";
    case NX_SETTLE_WAIT: return "wait";
    case NX_SETTLE_REFUSE: return "refuse";
    default: return "?";
    }
}

nx_next nx_start_target(int argc, char *const argv[])
{
    for (int i = 1; i < argc && argv && argv[i]; i++) {
        if (!strcmp(argv[i], "--play")) return NX_NEXT_PLAY;
        if (!strcmp(argv[i], "--launcher")) return NX_NEXT_LAUNCHER;
    }
    return NX_NEXT_NONE;
}

nx_relaunch nx_relaunch_check(const char *text, nx_next started_as, uint64_t now_tick, uint64_t freq, int64_t now_time,
                              nx_next *target, uint64_t *ms, int64_t *set_time)
{
    uint64_t tick = 0;
    nx_next t = NX_NEXT_NONE;
    int64_t when = 0;
    if (target) *target = NX_NEXT_NONE;
    if (ms) *ms = 0;
    if (set_time) *set_time = 0;
    if (nx_nextload_parse_ex(text, &tick, &t, &when) != 0) return NX_RELAUNCH_BAD;
    if (target) *target = t;
    if (tick > now_tick) {   /* the tick counts from the console's boot: this one is from an earlier boot */
        if (set_time) *set_time = when;
        return NX_RELAUNCH_STALE;
    }
    const uint64_t elapsed_ms = freq ? (now_tick - tick) * 1000 / freq : 0;
    if (ms) *ms = elapsed_ms;
    if (set_time) *set_time = when ? when : (now_time > 0 ? now_time - (int64_t)(elapsed_ms / 1000) : 0);
    return t == started_as ? NX_RELAUNCH_OK : NX_RELAUNCH_FAILED;
}

/* ---- M4b fix round 4: the boot stages (logs/boot_stage.txt) ---- */

int nx_boot_stage_format(char *out, size_t n, uint64_t ms, const char *stage)
{
    if (!out || !n) return -1;
    const int len = snprintf(out, n, "t=%llu %s\n", (unsigned long long)ms, stage ? stage : "?");
    if (len < 0 || (size_t)len >= n) {
        out[0] = 0;
        return -1;
    }
    return 0;
}

int nx_boot_trail_last_before(const char *text, uint64_t before_ms, char *out, size_t n)
{
    int found = 0;
    if (out && n) out[0] = 0;
    for (const char *p = text; p && *p;) {
        const char *end = strchr(p, '\n');
        const size_t len = end ? (size_t)(end - p) : strlen(p);
        unsigned long long t = 0;
        if (!strncmp(p, "t=", 2) && sscanf(p, "t=%llu", &t) == 1 && t < before_ms) {
            found = 1;
            if (out && n) {
                const size_t k = len < n - 1 ? len : n - 1;
                memcpy(out, p, k);
                out[k] = 0;
            }
        }
        p = end ? end + 1 : p + len;
    }
    return found;
}

/* ---- M4b fix round 5: memory still lent at the launcher's exit (nx_pure.h) ---- */

unsigned nx_lease_kinds(uint32_t type, uint32_t attr, uint32_t perm)
{
    if (type != 0x05) return 0;   /* MemType_Heap only: the arena is heap; anything else there is not ours to judge */
    unsigned k = 0;
    if (attr & 0x1) k |= NX_LEASE_LENT;     /* MemAttr_IsBorrowed */
    if (attr & 0x2) k |= NX_LEASE_IPC;      /* MemAttr_IsIpcMapped */
    if (attr & 0x4) k |= NX_LEASE_DEVICE;   /* MemAttr_IsDeviceMapped */
    if (!(attr & 0x1) && (perm & 0x3) != 0x3) k |= NX_LEASE_PERM;   /* Perm_Rw */
    return k;
}

int nx_lease_must_wait(unsigned kinds) { return (kinds & (NX_LEASE_LENT | NX_LEASE_IPC)) != 0; }

const char *nx_lease_name(unsigned kinds, char *out, size_t n)
{
    static const struct { unsigned bit; const char *name; } names[] = {
        {NX_LEASE_LENT, "lent"}, {NX_LEASE_IPC, "ipc"}, {NX_LEASE_DEVICE, "device"}, {NX_LEASE_PERM, "perm"},
    };
    if (!out || !n) return "";
    out[0] = 0;
    size_t at = 0;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (!(kinds & names[i].bit)) continue;
        const int w = snprintf(out + at, n - at, "%s%s", at ? "+" : "", names[i].name);
        if (w < 0 || (size_t)w >= n - at) break;
        at += (size_t)w;
    }
    if (!at) snprintf(out, n, "none");
    return out;
}

/* ---- M4b fix round 6: the launcher's Play fail-safe (nx_pure.h) ---- */

size_t nx_range_residual(uint64_t addr, uint64_t size, const nx_range *ex, size_t nex, nx_range *out, size_t max,
                         uint64_t *bytes)
{
    const uint64_t end = addr + size;
    uint64_t cur = addr, total = 0;
    size_t parts = 0;
    while (cur < end) {
        /* past every exclusion that covers cur (they may chain) */
        int moved = 1;
        while (moved && cur < end) {
            moved = 0;
            for (size_t i = 0; i < nex; i++) {
                const uint64_t a = ex[i].addr, b = ex[i].addr + ex[i].size;
                if (a <= cur && cur < b) {
                    cur = b;
                    moved = 1;
                }
            }
        }
        if (cur >= end) break;
        /* cur is uncovered: the part runs to the next exclusion's start, or to the end */
        uint64_t stop = end;
        for (size_t i = 0; i < nex; i++)
            if (ex[i].size && ex[i].addr > cur && ex[i].addr < stop) stop = ex[i].addr;
        if (parts < max && out) {
            out[parts].addr = cur;
            out[parts].size = stop - cur;
        }
        parts++;
        total += stop - cur;
        cur = stop;
    }
    if (bytes) *bytes = total;
    return parts;
}

int nx_range_overlaps(uint64_t addr, uint64_t size, const nx_range *r, size_t n)
{
    if (!size) return 0;
    for (size_t i = 0; i < n; i++)
        if (r[i].size && r[i].addr < addr + size && addr < r[i].addr + r[i].size) return 1;
    return 0;
}

nx_fs_action nx_failsafe_action(nx_fs_stage stage, int checked, unsigned still, nx_next target, int failsafe_on,
                                int exit_requested)
{
    if (!failsafe_on) return NX_FS_PROCEED;
    if (stage == NX_FS_AFTER_TEARDOWN && exit_requested && (target == NX_NEXT_PLAY || target == NX_NEXT_LAUNCHER))
        return NX_FS_NO_NEXT_LOAD_EXIT;
    if (!checked || !still) return NX_FS_PROCEED;
    if (stage == NX_FS_AT_PLAY) return target == NX_NEXT_PLAY ? NX_FS_DIALOG_STAY : NX_FS_PROCEED;
    if (stage == NX_FS_AFTER_TEARDOWN)
        return (target == NX_NEXT_PLAY || target == NX_NEXT_LAUNCHER) ? NX_FS_NO_NEXT_LOAD_WAIT : NX_FS_PROCEED;
    return NX_FS_PROCEED;
}

const char *nx_failsafe_action_name(nx_fs_action a)
{
    switch (a) {
    case NX_FS_PROCEED: return "proceed";
    case NX_FS_DIALOG_STAY: return "dialog-and-stay";
    case NX_FS_NO_NEXT_LOAD_WAIT: return "no-next-load-and-wait";
    case NX_FS_NO_NEXT_LOAD_EXIT: return "no-next-load-exit";
    default: return "?";
    }
}

nx_reopen_action nx_reopen_sockets_action(int sockets_open, int exit_chosen, int exit_requested, int socket_lease_held)
{
    if (sockets_open) return NX_REOPEN_ALREADY_OPEN;
    if (exit_chosen) return NX_REOPEN_SKIP_EXIT_CHOSEN;
    if (exit_requested) return NX_REOPEN_SKIP_EXIT_REQUESTED;
    if (socket_lease_held > 0) return NX_REOPEN_SKIP_SOCKET_LEASE;
    return NX_REOPEN_YES;
}

const char *nx_reopen_sockets_action_name(nx_reopen_action a)
{
    switch (a) {
    case NX_REOPEN_YES: return "reopened";
    case NX_REOPEN_ALREADY_OPEN: return "still open";
    case NX_REOPEN_SKIP_SOCKET_LEASE: return "kept closed: the socket's lease is still held";
    case NX_REOPEN_SKIP_EXIT_REQUESTED: return "kept closed: the system asked the program to exit";
    case NX_REOPEN_SKIP_EXIT_CHOSEN: return "kept closed: an exit is chosen";
    default: return "?";
    }
}

int nx_reopen_sockets_online(nx_reopen_action a) { return a == NX_REOPEN_YES || a == NX_REOPEN_ALREADY_OPEN; }

const char *nx_next_name(nx_next t)
{
    switch (t) {
    case NX_NEXT_NONE: return "none";
    case NX_NEXT_LAUNCHER: return "launcher";
    case NX_NEXT_PLAY: return "play";
    case NX_NEXT_HBMENU: return "hbmenu";
    default: return "?";
    }
}

/* ---- M4a: the TLS spike's verdict on one GET ---- */
#define NX_CURLE_SSL_CONNECT_ERROR 35
#define NX_CURLE_PEER_FAILED_VERIFICATION 60

/* The body's first bytes for the log, printable: at most 5, anything else shown as '.'. */
static void tls_head_text(const nx_tls_result *r, char out[6])
{
    size_t len = strnlen(r->head, sizeof r->head);
    if (len > r->bytes) len = r->bytes;
    if (len > 5) len = 5;
    for (size_t i = 0; i < len; i++) {
        const unsigned char c = (unsigned char)r->head[i];
        out[i] = c >= 0x20 && c < 0x7f ? (char)c : '.';
    }
    out[len] = 0;
}

int nx_tls_verdict(const nx_tls_result *r, const char *expect_first, int expect_refused, char *why, size_t n)
{
    char sink[8], head[6];
    if (!why || n == 0) why = sink, n = sizeof sink;   /* the verdict alone is wanted */
    if (!r) {
        snprintf(why, n, "no result");
        return 0;
    }
    if (expect_refused) {
        if (r->curl_code == NX_CURLE_PEER_FAILED_VERIFICATION || r->curl_code == NX_CURLE_SSL_CONNECT_ERROR) {
            snprintf(why, n, "the certificate was refused as expected (curl %d)", r->curl_code);
            return 1;
        }
        if (r->curl_code == 0) {
            /* the caller's line names the check the GET tests (date, chain, host name) */
            snprintf(why, n, "certificate verification is off: a certificate that must be refused was accepted "
                             "(http %ld)", r->http);
            return 0;
        }
        snprintf(why, n, "expected a refusal (curl 60 or 35), got curl %d: the handshake was never judged",
                 r->curl_code);
        return 0;
    }
    if (r->curl_code != 0) {
        snprintf(why, n, "curl %d, expected 0", r->curl_code);
        return 0;
    }
    if (r->http != 200) {
        snprintf(why, n, "http %ld, expected 200", r->http);
        return 0;
    }
    if (r->bytes == 0) {
        snprintf(why, n, "empty body");
        return 0;
    }
    if (r->head[0] == 0) {   /* strchr would match the set's terminator */
        snprintf(why, n, "the body starts with a NUL byte");
        return 0;
    }
    tls_head_text(r, head);
    if (expect_first && expect_first[0] && !strchr(expect_first, r->head[0])) {
        snprintf(why, n, "the body starts \"%s\", expected one of \"%s\" first", head, expect_first);
        return 0;
    }
    snprintf(why, n, "the body starts \"%s\"", head);
    return 1;
}

int nx_mem_block_odd(uint32_t type, uint32_t attr, uint32_t perm)
{
    if (type == 0) return 0;                          /* unmapped */
    return !(type == 5 && attr == 0 && perm == 3);    /* plain heap: Heap, no attribute, RW */
}

int nx_heap_place(uint64_t addr, uint64_t size, uint64_t lo, uint64_t hi)
{
    if (size == 0) return NX_HEAP_PLACE_BELOW;
    if (hi <= lo) return NX_HEAP_PLACE_OWN;
    const uint64_t end = size > UINT64_MAX - addr ? UINT64_MAX : addr + size;
    if (end <= lo) return NX_HEAP_PLACE_BELOW;
    if (addr >= hi) return NX_HEAP_PLACE_ABOVE;
    return NX_HEAP_PLACE_OWN;
}

const char *nx_mem_attr_text(uint32_t attr, char *buf, size_t n)
{
    static const char *const names[] = {"borrowed", "ipc", "device", "uncached", "permlocked"};
    if (!buf || n == 0) return buf;
    buf[0] = 0;
    if (attr == 0) {
        snprintf(buf, n, "none");
        return buf;
    }
    size_t used = 0;
    for (unsigned i = 0; i < sizeof names / sizeof names[0] && used < n; i++)
        if (attr & (1u << i)) {
            const int w = snprintf(buf + used, n - used, "%s%s", used ? "," : "", names[i]);
            if (w < 0) break;
            used += (size_t)w;
        }
    const uint32_t rest = attr & ~0x1fu;
    if (rest && used < n) snprintf(buf + used, n - used, "%s0x%x", used ? "," : "", (unsigned)rest);
    return buf;
}

unsigned nx_test_crash_seconds(const char *text, size_t n)
{
    size_t i = 0;
    while (i < n && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n')) i++;
    unsigned long v = 0;
    size_t digits = 0;
    while (i < n && text[i] >= '0' && text[i] <= '9' && digits < 6) v = v * 10 + (unsigned long)(text[i++] - '0'), digits++;
    while (i < n && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n')) i++;
    if (!digits || i != n || v < 1 || v > 3600) return NX_TEST_CRASH_DEFAULT_S;
    return (unsigned)v;
}

/* ---- newlib's free chunks (nx_heap.c) ---- */
typedef struct nl_chunk { size_t prev_size, size; struct nl_chunk *fd, *bk; } nl_chunk;   /* size's low bits are flags */

uint64_t nx_newlib_free(void *const *bins, uint64_t enough, unsigned most, unsigned *seen)
{
    uint64_t sum = ((const nl_chunk *)bins[2])->size & ~(uint64_t)3;
    unsigned n = 1;
    for (int k = 0; k < 127 && sum < enough; k++) {   /* bin 1, then 127 down to 2 */
        const nl_chunk *bin = (const nl_chunk *)&bins[2 * (k ? 128 - k : 1)];
        for (const nl_chunk *c = bin->fd; c != bin && sum < enough; c = c->fd) {
            if (n == most) { *seen = n; return sum; }
            sum += c->size & ~(uint64_t)3;
            n++;
        }
    }
    *seen = n;
    return sum;
}

uint64_t nx_newlib_look(const nx_newlib *h, uint64_t enough, unsigned most)
{
    unsigned seen;
    h->lock();
    const char *end = h->heap_end();
    uint64_t sum = end != (const char *)-1 && end <= h->limit ? (uint64_t)(h->limit - end) : 0;
    if (sum < enough && h->bins) sum += nx_newlib_free(h->bins, enough - sum, most, &seen);
    h->unlock();
    return sum;
}
