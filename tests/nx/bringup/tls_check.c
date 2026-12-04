/* The bring-up's HTTPS check (M4a Task 3): HTTPS with certificate checks inside our libounce NRO on Switch 2, by the
 * route Q-M4a-2 chose (ruling M4a-R4; NX_NOTES "TLS (M4a)"): devkitPro's switch-curl 7.69.1 (Switch 1 portlibs),
 * whose TLS is the system's ssl service (Curl_ssl_libnx), verified against the system's CA store. Its
 * curl_global_init opens ssl, csrng and nifm itself. Built in with FF7NX_TLS=libnx (src/nx/CMakeLists.txt).
 * Five GETs, each with VERIFYPEER 1 and VERIFYHOST 2: two must succeed and three must be refused, one for each part of
 * certificate checking (in libnx's ssl service, SslVerifyOption's DateCheck, PeerCa and HostName are separate bits,
 * so each is proven on its own): an expired certificate, a chain to an untrusted root, and a name that is not the
 * host's. A refusal is curl 60 or 35 (curl reports a host-name mismatch as 60 too).
 * No network (nifm's status known and not Connected): the GETs are not run, one FAIL line each, so nothing stalls.
 * With a network, each GET is bounded by CURLOPT_TIMEOUT (30 s); the name lookup before it is synchronous (no threaded
 * resolver) and bounded only by the system resolver, since CURLOPT_NOSIGNAL is set (Horizon has no SIGALRM).
 * Each logs one line, "[check] PASS|FAIL tls <name>: curl <code> http <status> <bytes> bytes in <ms> ms (<why>)",
 * judged by nx_tls_verdict (src/nx/nx_pure.c); a refusal GET's why starts with the check it tests ("date check: ").
 * A "bringup: tls <name>:" detail line follows (curl's error text, redirects, the last URL, the first bytes). */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include <switch.h>
#include <curl/curl.h>

#include "nx_log.h"
#include "nx_pure.h"
#include "tls_check.h"

#define TLS_ROUTE "libnx-ssl"
#ifndef FF7NX_VERSION
#define FF7NX_VERSION "unknown"
#endif
#define TLS_UA "ff7-recomp-nx-bringup"

typedef struct {
    const char *name, *url;
    const char *expect_first;   /* accepted first characters of the body (nx_tls_verdict) */
    int expect_refused;
    const char *check;          /* a refusal GET: the part of certificate checking it tests */
} tls_get_spec;

static const tls_get_spec kGets[] = {
    {"catalog", "https://github.com/tsunamods-codes/7th-Heaven-Catalogs/releases/download/canary/qhimm.xml", "<", 0,
     NULL},
    {"setups", "https://raw.githubusercontent.com/bhuiyah/ff7-recomp-android/main/setups/setups.json", "{[", 0, NULL},
    {"expired", "https://expired.badssl.com/", NULL, 1, "date check"},
    {"untrusted", "https://untrusted-root.badssl.com/", NULL, 1, "chain check"},
    {"wronghost", "https://wrong.host.badssl.com/", NULL, 1, "host-name check"},
};
#define TLS_GET_TIMEOUT_S 30L

/* The body is counted, not kept: only its first bytes are. */
typedef struct {
    size_t bytes;
    char head[16];   /* NUL-ended: at most 15 bytes copied */
} tls_sink;

static size_t on_body(char *p, size_t size, size_t nmemb, void *user)
{
    tls_sink *s = (tls_sink *)user;
    const size_t n = size * nmemb;
    if (s->bytes < sizeof s->head - 1) {
        size_t take = sizeof s->head - 1 - s->bytes;
        if (take > n) take = n;
        memcpy(s->head + s->bytes, p, take);
    }
    s->bytes += n;
    return n;
}

static uint64_t ms_since(uint64_t t0) { return (armGetSystemTick() - t0) * 1000 / armGetSystemTickFreq(); }

static void tls_get(const tls_get_spec *g)
{
    CURL *c = curl_easy_init();
    if (!c) {
        bringup_check(0, "tls %s: curl_easy_init failed: not run", g->name);
        return;
    }
    tls_sink sink;
    memset(&sink, 0, sizeof sink);
    char err[CURL_ERROR_SIZE];
    err[0] = 0;
    CURLcode bad = CURLE_OK;
    const char *bad_opt = "";
#define TLS_SET(opt, val)                                                                                              \
    do {                                                                                                               \
        const CURLcode e_ = curl_easy_setopt(c, opt, val);                                                             \
        if (e_ != CURLE_OK && bad == CURLE_OK) bad = e_, bad_opt = #opt;                                               \
    } while (0)
    TLS_SET(CURLOPT_ERRORBUFFER, err);
    TLS_SET(CURLOPT_URL, g->url);
    TLS_SET(CURLOPT_SSL_VERIFYPEER, 1L);
    TLS_SET(CURLOPT_SSL_VERIFYHOST, 2L);
    TLS_SET(CURLOPT_FOLLOWLOCATION, 1L);
    TLS_SET(CURLOPT_MAXREDIRS, 8L);
    TLS_SET(CURLOPT_TIMEOUT, TLS_GET_TIMEOUT_S);
    TLS_SET(CURLOPT_NOSIGNAL, 1L);   /* no SIGALRM around the synchronous name lookup (none on Horizon) */
    TLS_SET(CURLOPT_USERAGENT, TLS_UA);
    TLS_SET(CURLOPT_WRITEFUNCTION, on_body);
    TLS_SET(CURLOPT_WRITEDATA, &sink);
#undef TLS_SET
    if (bad != CURLE_OK) {
        bringup_check(0, "tls %s: curl_easy_setopt(%s) failed: curl %d (%s): not run", g->name, bad_opt, (int)bad,
                      curl_easy_strerror(bad));
        curl_easy_cleanup(c);
        return;
    }

    const uint64_t t0 = armGetSystemTick();
    const CURLcode rc = curl_easy_perform(c);
    const uint64_t ms = ms_since(t0);
    long http = 0, redirects = 0, verify = 0;
    char *last = NULL;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &http);
    curl_easy_getinfo(c, CURLINFO_REDIRECT_COUNT, &redirects);
    curl_easy_getinfo(c, CURLINFO_EFFECTIVE_URL, &last);
    curl_easy_getinfo(c, CURLINFO_SSL_VERIFYRESULT, &verify);

    nx_tls_result r;
    memset(&r, 0, sizeof r);
    r.curl_code = (int)rc, r.http = http, r.bytes = sink.bytes;
    memcpy(r.head, sink.head, sizeof r.head);
    char why[200];
    const int ok = nx_tls_verdict(&r, g->expect_first, g->expect_refused, why, sizeof why);
    bringup_check(ok, "tls %s: curl %d http %ld %zu bytes in %" PRIu64 " ms (%s%s%s)", g->name, (int)rc, http,
                  sink.bytes, ms, g->check ? g->check : "", g->check ? ": " : "", why);

    char first[6];   /* the first 5 bytes, printable */
    size_t k = 0;
    for (; k < 5 && k < sink.bytes && sink.head[k]; k++)
        first[k] = sink.head[k] >= 0x20 && sink.head[k] < 0x7f ? sink.head[k] : '.';
    first[k] = 0;
    const char *shown = last ? last : "?";
    const int shown_len = (int)strcspn(shown, "?");   /* a release asset's last URL carries a long signed query: cut */
    nx_logf("bringup: tls %s: %s%s%s; %ld redirect(s), last URL %.*s; ssl verify result %ld; first bytes \"%s\"",
            g->name, curl_easy_strerror(rc), err[0] ? ": " : "", err, redirects, shown_len, shown, verify, first);
    curl_easy_cleanup(c);
}

void bringup_tls_check(void)
{
    const uint64_t t0 = armGetSystemTick();
    bringup_info("tls: route " TLS_ROUTE ", %s", curl_version());
    nx_logf("bringup: tls: build %s; %u GETs, VERIFYPEER 1, VERIFYHOST 2, NOSIGNAL 1, up to 8 redirects, %ld s each, "
            "user agent " TLS_UA ", the system's CA store (ssl service)", FF7NX_VERSION,
            (unsigned)(sizeof kGets / sizeof kGets[0]), TLS_GET_TIMEOUT_S);

    const Result rc_sock = socketInitializeDefault();
    bringup_info("tls: socketInitializeDefault rc 0x%x", (unsigned)rc_sock);
    const Result rc_nifm = nifmInitialize(NifmServiceType_User);
    bringup_info("tls: nifmInitialize(NifmServiceType_User) rc 0x%x", (unsigned)rc_nifm);
    /* the network: known down means the GETs are not run (each FAILs at once); unknown (nifm or its status call
     * failed) means they run anyway, and the log says so */
    int net_down = 0;
    if (R_SUCCEEDED(rc_nifm)) {
        NifmInternetConnectionType type = (NifmInternetConnectionType)0;
        NifmInternetConnectionStatus status = (NifmInternetConnectionStatus)0;
        u32 strength = 0;
        const Result rs = nifmGetInternetConnectionStatus(&type, &strength, &status);
        net_down = R_SUCCEEDED(rs) && status != NifmInternetConnectionStatus_Connected;
        nx_logf("bringup: tls: internet connection rc 0x%x: type %d (1 Wi-Fi, 2 Ethernet), strength %u, status %d "
                "(4 connected)%s", (unsigned)rs, (int)type, (unsigned)strength, (int)status,
                R_FAILED(rs) ? ": status unknown, the GETs run anyway" : net_down ? ": no network" : "");
    } else {
        nx_logf("bringup: tls: nifm did not open: the network's status is unknown, the GETs run anyway");
    }
    const CURLcode rc_curl = curl_global_init(CURL_GLOBAL_DEFAULT);
    bringup_info("tls: curl_global_init(CURL_GLOBAL_DEFAULT) rc %d (%s; its libnx backend opens ssl, csrng and nifm)",
                 (int)rc_curl, curl_easy_strerror(rc_curl));

    const unsigned n = (unsigned)(sizeof kGets / sizeof kGets[0]);
    if (R_FAILED(rc_sock) || rc_curl != CURLE_OK || net_down) {
        const char *why = net_down ? "no network: GETs not run (nifm's status is not connected)"
                          : R_FAILED(rc_sock) ? "not run (socketInitializeDefault failed)"
                                              : "not run (curl_global_init failed)";
        for (unsigned i = 0; i < n; i++) bringup_check(0, "tls %s: %s", kGets[i].name, why);
    } else {
        for (unsigned i = 0; i < n; i++) tls_get(&kGets[i]);
    }

    if (rc_curl == CURLE_OK) curl_global_cleanup();
    if (R_SUCCEEDED(rc_nifm)) nifmExit();
    if (R_SUCCEEDED(rc_sock)) socketExit();
    nx_logf("bringup: tls: done in %" PRIu64 " ms; curl, nifm and sockets closed again", ms_since(t0));
}
