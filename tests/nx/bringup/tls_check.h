/* The bring-up's TLS spike (M4a Task 3, ruling M4a-R4): tls_check.c, built in when FF7NX_TLS is libnx or mbedtls
 * (src/nx/CMakeLists.txt; main.cpp then defines FF7NX_TLS_CHECK). */
#ifndef FF7NX_BRINGUP_TLS_CHECK_H
#define FF7NX_BRINGUP_TLS_CHECK_H
#ifdef __cplusplus
extern "C" {
#endif

/* Brings up sockets, nifm and curl (and, for route 2, romfs and csrng), logs each rc, then makes three HTTPS GETs
 * with certificate checks on and logs one [check] PASS/FAIL line for each: two that must succeed (the 7th Heaven
 * catalog's qhimm.xml on github.com, setups.json on raw.githubusercontent.com) and three that must be refused
 * (expired.badssl.com, untrusted-root.badssl.com, wrong.host.badssl.com). Everything it brought up is closed again
 * before it returns. It runs on the main thread, so the applet pump waits meanwhile: normally a few seconds; at most
 * 5 x 30 s (CURLOPT_TIMEOUT) plus each name lookup, which only the system resolver bounds. With no network (nifm
 * says not connected) the GETs are skipped at once, one FAIL line each. */
void bringup_tls_check(void);

/* main.cpp's [check] helpers, for tls_check.c: one "[check] PASS|FAIL <text>" line counted in the summary, and one
 * "[check] INFO <text>" line. */
int bringup_check(int ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void bringup_info(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#ifdef __cplusplus
}
#endif
#endif
