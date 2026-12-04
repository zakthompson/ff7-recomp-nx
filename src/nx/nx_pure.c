#include "nx_pure.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

nx_heap_plan nx_heap_split(uint64_t override_bytes, uint64_t want_host_bytes, uint64_t granule)
{
    nx_heap_plan p = {0, 0};
    if (granule == 0) granule = 1;
    const uint64_t total = override_bytes - override_bytes % granule;
    uint64_t host = (want_host_bytes + granule - 1) / granule * granule;
    if (host > total) host = total;
    const uint64_t keep = (uint64_t)NX_HEAP_KEEP_MB * NX_MB;
    if (total - host < keep) {
        host = total > keep ? (total - keep) / granule * granule : 0;
    }
    if (host < (uint64_t)NX_HEAP_MIN_HOST_MB * NX_MB) return p;   /* refuse */
    p.host_bytes = host;
    p.give_back_bytes = override_bytes - host;
    return p;
}

const char *nx_launch_problem(const nx_launch_info *li)
{
    if (li->applet_type != 0 || li->sys_resource == 0)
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

int nx_nextload_format(char *out, size_t n, uint64_t tick, nx_next t)
{
    if (out && n) out[0] = 0;
    if (!out || !n || (t != NX_NEXT_PLAY && t != NX_NEXT_LAUNCHER)) return -1;
    const int len = snprintf(out, n, "tick=%llu target=%s\n", (unsigned long long)tick, nx_next_name(t));
    if (len < 0 || (size_t)len >= n) {
        out[0] = 0;
        return -1;
    }
    return 0;
}

int nx_nextload_parse(const char *text, uint64_t *tick, nx_next *t)
{
    unsigned long long v = 0;
    char name[16];
    if (!text || sscanf(text, "tick=%llu target=%15s", &v, name) != 2) return -1;
    nx_next which;
    if (!strcmp(name, "play")) which = NX_NEXT_PLAY;
    else if (!strcmp(name, "launcher")) which = NX_NEXT_LAUNCHER;
    else return -1;
    if (tick) *tick = (uint64_t)v;
    if (t) *t = which;
    return 0;
}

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
