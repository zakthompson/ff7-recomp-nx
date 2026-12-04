/* The bring-up's TLS spike (M4a Task 3, ruling M4a-R4): does HTTPS with certificate checks work inside our libounce
 * NRO on Switch 2, and by which route? One NRO per route (src/nx/CMakeLists.txt, FF7NX_TLS):
 *   libnx    route 1: devkitPro's switch-curl 7.69.1 (Switch 1 portlibs), whose TLS is the system's ssl service
 *            (Curl_ssl_libnx): the system's CA store verifies. Its curl_global_init opens ssl, csrng and nifm itself.
 *   mbedtls  route 2: curl 8.14.1 over mbedTLS 2.28.10 (tools/build_curl_switch2.sh), entropy from csrng, verified
 *            against curl.se's CA bundle in the NRO's romfs (CURLOPT_CAINFO romfs:/cacert.pem).
 * Three GETs, each with VERIFYPEER 1 and VERIFYHOST 2: two must succeed, one (an expired certificate) must be refused.
 * Each logs one line, "[check] PASS|FAIL tls <name>: curl <code> http <status> <bytes> bytes in <ms> ms (<why>)",
 * judged by nx_tls_verdict (src/nx/nx_pure.c), and a "bringup: tls <name>:" detail line (curl's error text, redirects,
 * the last URL, the first bytes). The route is chosen from Q-M4a-2's lines (docs/NX_CONSOLE_QUEUE.md). */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <switch.h>
#include <curl/curl.h>

#include "nx_log.h"
#include "nx_pure.h"
#include "tls_check.h"

#if defined(FF7NX_TLS_ROUTE_LIBNX) == defined(FF7NX_TLS_ROUTE_MBEDTLS)
#error "tls_check.c needs exactly one of FF7NX_TLS_ROUTE_LIBNX and FF7NX_TLS_ROUTE_MBEDTLS (FF7NX_TLS in CMake)"
#endif
#ifdef FF7NX_TLS_ROUTE_MBEDTLS
#define TLS_ROUTE "mbedtls"
#define TLS_CAINFO "romfs:/cacert.pem"
#else
#define TLS_ROUTE "libnx-ssl"
#endif
#ifndef FF7NX_VERSION
#define FF7NX_VERSION "unknown"
#endif
#define TLS_UA "ff7-recomp-nx-bringup"

typedef struct {
    const char *name, *url;
    const char *expect_first;   /* accepted first characters of the body (nx_tls_verdict) */
    int expect_refused;
} tls_get_spec;

static const tls_get_spec kGets[] = {
    {"catalog", "https://github.com/tsunamods-codes/7th-Heaven-Catalogs/releases/download/canary/qhimm.xml", "<", 0},
    {"setups", "https://raw.githubusercontent.com/bhuiyah/ff7-recomp-android/main/setups/setups.json", "{[", 0},
    {"expired", "https://expired.badssl.com/", NULL, 1},
};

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
    TLS_SET(CURLOPT_TIMEOUT, 30L);
    TLS_SET(CURLOPT_USERAGENT, TLS_UA);
    TLS_SET(CURLOPT_WRITEFUNCTION, on_body);
    TLS_SET(CURLOPT_WRITEDATA, &sink);
#ifdef TLS_CAINFO
    TLS_SET(CURLOPT_CAINFO, TLS_CAINFO);
#endif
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
    bringup_check(ok, "tls %s: curl %d http %ld %zu bytes in %" PRIu64 " ms (%s)", g->name, (int)rc, http, sink.bytes,
                  ms, why);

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
#ifdef TLS_CAINFO
    nx_logf("bringup: tls: build %s; %u GETs, VERIFYPEER 1, VERIFYHOST 2, up to 8 redirects, 30 s each, user agent "
            TLS_UA ", CA bundle " TLS_CAINFO, FF7NX_VERSION, (unsigned)(sizeof kGets / sizeof kGets[0]));
#else
    nx_logf("bringup: tls: build %s; %u GETs, VERIFYPEER 1, VERIFYHOST 2, up to 8 redirects, 30 s each, user agent "
            TLS_UA ", the system's CA store (ssl service)", FF7NX_VERSION, (unsigned)(sizeof kGets / sizeof kGets[0]));
#endif

    const Result rc_sock = socketInitializeDefault();
    bringup_info("tls: socketInitializeDefault rc 0x%x", (unsigned)rc_sock);
    const Result rc_nifm = nifmInitialize(NifmServiceType_User);
    bringup_info("tls: nifmInitialize(NifmServiceType_User) rc 0x%x", (unsigned)rc_nifm);
    if (R_SUCCEEDED(rc_nifm)) {
        NifmInternetConnectionType type = (NifmInternetConnectionType)0;
        NifmInternetConnectionStatus status = (NifmInternetConnectionStatus)0;
        u32 strength = 0;
        const Result rs = nifmGetInternetConnectionStatus(&type, &strength, &status);
        nx_logf("bringup: tls: internet connection rc 0x%x: type %d (1 Wi-Fi, 2 Ethernet), strength %u, status %d "
                "(4 connected)", (unsigned)rs, (int)type, (unsigned)strength, (int)status);
    }
#ifdef FF7NX_TLS_ROUTE_MBEDTLS
    const Result rc_romfs = romfsInit();
    bringup_info("tls: romfsInit rc 0x%x", (unsigned)rc_romfs);
    struct stat st;
    if (stat(TLS_CAINFO, &st) == 0)
        nx_logf("bringup: tls: " TLS_CAINFO ": %lld bytes", (long long)st.st_size);
    else
        nx_logf("bringup: tls: " TLS_CAINFO " is missing: every GET will fail (curl 77)");
    const Result rc_csrng = csrngInitialize();   /* mbedTLS's entropy source (its poll opens it too: counted) */
    bringup_info("tls: csrngInitialize rc 0x%x", (unsigned)rc_csrng);
#endif
    const CURLcode rc_curl = curl_global_init(CURL_GLOBAL_DEFAULT);
#ifdef FF7NX_TLS_ROUTE_LIBNX
    bringup_info("tls: curl_global_init(CURL_GLOBAL_DEFAULT) rc %d (%s; its libnx backend opens ssl, csrng and nifm)",
                 (int)rc_curl, curl_easy_strerror(rc_curl));
#else
    bringup_info("tls: curl_global_init(CURL_GLOBAL_DEFAULT) rc %d (%s)", (int)rc_curl, curl_easy_strerror(rc_curl));
#endif

    const unsigned n = (unsigned)(sizeof kGets / sizeof kGets[0]);
    if (R_FAILED(rc_sock) || rc_curl != CURLE_OK) {
        for (unsigned i = 0; i < n; i++)
            bringup_check(0, "tls %s: not run (%s failed)", kGets[i].name,
                          R_FAILED(rc_sock) ? "socketInitializeDefault" : "curl_global_init");
    } else {
        for (unsigned i = 0; i < n; i++) tls_get(&kGets[i]);
    }

    if (rc_curl == CURLE_OK) curl_global_cleanup();
#ifdef FF7NX_TLS_ROUTE_MBEDTLS
    if (R_SUCCEEDED(rc_csrng)) csrngExit();
    if (R_SUCCEEDED(rc_romfs)) romfsExit();
#endif
    if (R_SUCCEEDED(rc_nifm)) nifmExit();
    if (R_SUCCEEDED(rc_sock)) socketExit();
    nx_logf("bringup: tls: done in %" PRIu64 " ms; curl, nifm and sockets closed again", ms_since(t0));
}
