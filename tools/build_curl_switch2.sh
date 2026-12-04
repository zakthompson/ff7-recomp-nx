#!/usr/bin/env bash
# TLS route 2 of the M4a spike (ruling M4a-R4): curl 8.14.1 over mbedTLS 2.28.10 and zlib 1.3.1, built for Switch 2
# with devkitA64 + libounce, and curl.se's CA bundle for the bring-up NRO's romfs (CURLOPT_CAINFO).
# PROVISIONAL until Q-M4a-2 (docs/NX_CONSOLE_QUEUE.md) picks the route: if route 1 wins, this script is deleted.
# Recipe: Moonlight-Switch's scripts/switch2/dependencies.sh (~/repos/Moonlight-Switch, 841fc35), its
# sources.sha256 hashes and its mbedtls_entropy.c: mbedTLS with MBEDTLS_NO_PLATFORM_ENTROPY and
# MBEDTLS_ENTROPY_HARDWARE_ALT over the system's csrng service, TIMING/HAVEGE/NET off; curl with mbedTLS, no threaded
# resolver. Unlike Moonlight, curl is pointed at this prefix's mbedTLS and zlib by path: the toolchain also searches
# the Switch 1 portlibs, which hold another mbedTLS and zlib.
# Every download is pinned by SHA-256 (below) and checked before use.
# Runs under the back-burner caps (tools/caps.sh: FF7NX_JOBS jobs, background QoS). Run it alone.
# Sources: external/deps/curl-switch2/ (downloads in dl/; git-ignored). Output: build/curl-switch2/{include,lib}
# (static libraries) and build/curl-switch2/romfs/cacert.pem. A finished library is not rebuilt (work/<name>.done);
# delete build/curl-switch2 to start again.
# usage: bash tools/build_curl_switch2.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$ROOT/tools/caps.sh"
[ $# -eq 0 ] || { echo "usage: $0" >&2; exit 64; }
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
TC="$DEVKITPRO/libounce/cmake/Switch2.cmake"
[ -f "$TC" ] || { echo "error: $TC not found (install devkitPro with libounce; set DEVKITPRO)" >&2; exit 1; }
command -v cmake >/dev/null && command -v ninja >/dev/null || { echo "error: needs cmake and ninja" >&2; exit 1; }
SRC="$ROOT/external/deps/curl-switch2"
DL="$SRC/dl"
OUT="$ROOT/build/curl-switch2"
WORK="$OUT/work"
JOBS="${FF7NX_JOBS:-3}"
mkdir -p "$DL" "$WORK" "$OUT/romfs"

# name  file  sha256  url (the three source hashes are Moonlight's sources.sha256)
ZLIB=(zlib zlib-1.3.1.tar.gz 9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23
      https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz)
MBEDTLS=(mbedtls mbedtls-2.28.10.tar.gz 0f2e0525903a89ae1d39ce439d858be66933bda54c5b6102b72a29ed8fe7c088
         https://github.com/Mbed-TLS/mbedtls/archive/refs/tags/v2.28.10.tar.gz)
CURL=(curl curl-8.14.1.tar.xz f4619a1e2474c4bbfedc88a7c2191209c8334b48fa1f4e53fd584cc12e9120dd
      https://curl.se/download/curl-8.14.1.tar.xz)
# curl.se's dated bundle (Mozilla's roots as of 2026-12-03; MPL 2.0): a dated file never changes, so its hash holds
CACERT=(cacert cacert-2026-12-03.pem e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12
        https://curl.se/ca/cacert-2026-12-03.pem)

# fetch NAME FILE SHA URL: downloads FILE into dl/ unless a copy with the right hash is there; a wrong hash is an error.
fetch() {
  local name=$1 file=$2 sha=$3 url=$4 tmp
  if [ -f "$DL/$file" ] && printf '%s  %s\n' "$sha" "$DL/$file" | shasum -a 256 -c --status; then
    return 0
  fi
  tmp="$(mktemp "$DL/$file.XXXXXX")"
  echo "== $name: downloading $url"
  curl --fail --location --retry 3 --silent --show-error "$url" -o "$tmp" || { rm -f "$tmp"; return 1; }
  if ! printf '%s  %s\n' "$sha" "$tmp" | shasum -a 256 -c --status; then
    echo "error: SHA-256 mismatch for $file from $url (expected $sha, got $(shasum -a 256 "$tmp" | cut -d' ' -f1))" >&2
    rm -f "$tmp"
    return 1
  fi
  mv -f "$tmp" "$DL/$file"
}
# unpack NAME FILE: the archive's top folder becomes SRC/NAME (once).
unpack() {
  local name=$1 file=$2
  [ -d "$SRC/$name" ] && return 0
  mkdir -p "$SRC/$name.tmp"
  tar -xf "$DL/$file" -C "$SRC/$name.tmp" --strip-components=1
  mv "$SRC/$name.tmp" "$SRC/$name"
}
# lib NAME CMAKE_ARGS...: configure, build and install SRC/NAME into OUT (once; logs in work/NAME.log).
lib() {
  local name=$1
  shift
  if [ -f "$WORK/$name.done" ]; then
    echo "== $name: already built (work/$name.done)"
    return 0
  fi
  echo "== $name: building with $JOBS jobs (log: $WORK/$name.log)"
  cmake -S "$SRC/$name" -B "$WORK/$name" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$OUT" -DCMAKE_PREFIX_PATH="$OUT" -DCMAKE_FIND_ROOT_PATH="$OUT" \
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DBUILD_SHARED_LIBS=OFF "$@" >"$WORK/$name.log" 2>&1 \
    || { tail -n 40 "$WORK/$name.log" >&2; return 1; }
  cmake --build "$WORK/$name" --target install -j "$JOBS" >>"$WORK/$name.log" 2>&1 \
    || { tail -n 40 "$WORK/$name.log" >&2; return 1; }
  touch "$WORK/$name.done"
}

fetch "${ZLIB[@]}"; fetch "${MBEDTLS[@]}"; fetch "${CURL[@]}"; fetch "${CACERT[@]}"
unpack zlib "${ZLIB[1]}"; unpack mbedtls "${MBEDTLS[1]}"; unpack curl "${CURL[1]}"

lib zlib -DZLIB_BUILD_EXAMPLES=OFF
# zlib's CMake names its library z only where CMake sets UNIX, which the Switch platform does not: libzlibstatic.a
[ -f "$OUT/lib/libz.a" ] || cp "$OUT/lib/libzlibstatic.a" "$OUT/lib/libz.a"

# mbedTLS for Horizon (Moonlight's changes): no platform entropy (no /dev/urandom), the hardware source is csrng;
# no TIMING (its alarm code wants signals), HAVEGE or NET (BSD sockets differ; curl does its own I/O).
CFG="$SRC/mbedtls/include/mbedtls/config.h"
if [ ! -f "$SRC/mbedtls/.ff7nx-switch2" ]; then
  printf '\n#define MBEDTLS_NO_PLATFORM_ENTROPY\n#define MBEDTLS_ENTROPY_HARDWARE_ALT\n' >>"$CFG"
  sed -i.bak -E 's@^#define (MBEDTLS_TIMING_C|MBEDTLS_HAVEGE_C|MBEDTLS_NET_C)$@// #define \1@' "$CFG" && rm -f "$CFG.bak"
  cat >"$SRC/mbedtls/library/ff7nx_entropy_switch2.c" <<'EOF'
/* ff7-recomp-nx (tools/build_curl_switch2.sh): mbedTLS's entropy on Switch 2 (MBEDTLS_ENTROPY_HARDWARE_ALT) is the
 * system's csrng service, as in Moonlight-Switch's mbedtls_entropy.c. Initialised and closed per call: libnx counts
 * its users, so a caller's own csrngInitialize stays open. */
#include <mbedtls/entropy.h>
#include <mbedtls/entropy_poll.h>
#include <switch.h>

int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen)
{
    (void)data;
    *olen = 0;
    if (R_FAILED(csrngInitialize())) return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    const Result rc = csrngGetRandomBytes(output, len);
    csrngExit();
    if (R_FAILED(rc)) return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    *olen = len;
    return 0;
}
EOF
  printf '\ntarget_sources(mbedcrypto PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/ff7nx_entropy_switch2.c")\n' \
    >>"$SRC/mbedtls/library/CMakeLists.txt"
  touch "$SRC/mbedtls/.ff7nx-switch2"
fi
# the expired-certificate refusal rests on mbedTLS checking validity dates
for d in MBEDTLS_HAVE_TIME_DATE MBEDTLS_ENTROPY_HARDWARE_ALT MBEDTLS_NO_PLATFORM_ENTROPY MBEDTLS_FS_IO; do
  grep -qE "^#define $d\$" "$CFG" || { echo "error: $CFG lacks #define $d" >&2; exit 1; }
done
for d in MBEDTLS_TIMING_C MBEDTLS_HAVEGE_C MBEDTLS_NET_C; do
  grep -qE "^#define $d\$" "$CFG" && { echo "error: $CFG still defines $d" >&2; exit 1; }
done
lib mbedtls -DENABLE_PROGRAMS=OFF -DENABLE_TESTING=OFF

# curl: Moonlight's options, plus the mbedTLS and zlib above by path, no CA path compiled in (the caller gives
# CURLOPT_CAINFO), and no pkg-config or nghttp2 lookups that could find the Switch 1 portlibs.
lib curl -DBUILD_CURL_EXE=OFF -DBUILD_TESTING=OFF -DCURL_USE_MBEDTLS=ON \
  -DCURL_USE_OPENSSL=OFF -DCURL_USE_LIBPSL=OFF -DCURL_USE_LIBSSH2=OFF \
  -DCURL_ZSTD=OFF -DCURL_BROTLI=OFF -DUSE_LIBIDN2=OFF -DUSE_NGHTTP2=OFF -DCURL_USE_PKGCONFIG=OFF \
  -DENABLE_THREADED_RESOLVER=OFF -DENABLE_ARES=OFF -DCURL_DISABLE_LDAP=ON \
  -DENABLE_UNIX_SOCKETS=OFF -DHAVE_SOCKETPAIR=OFF -DHAVE_BASENAME=OFF \
  -DBUILD_LIBCURL_DOCS=OFF -DBUILD_MISC_DOCS=OFF -DENABLE_CURL_MANUAL=OFF \
  -DCURL_CA_BUNDLE=none -DCURL_CA_PATH=none -DCURL_CA_FALLBACK=OFF \
  -DMBEDTLS_INCLUDE_DIR="$OUT/include" -DMBEDTLS_LIBRARY="$OUT/lib/libmbedtls.a" \
  -DMBEDX509_LIBRARY="$OUT/lib/libmbedx509.a" -DMBEDCRYPTO_LIBRARY="$OUT/lib/libmbedcrypto.a" \
  -DZLIB_INCLUDE_DIR="$OUT/include" -DZLIB_LIBRARY="$OUT/lib/libz.a"

# curl took this prefix's libraries, not the Switch 1 portlibs' (its cache says which it found)
for v in MBEDTLS_LIBRARY MBEDX509_LIBRARY MBEDCRYPTO_LIBRARY ZLIB_LIBRARY; do
  got="$(sed -n "s/^$v:[A-Z]*=//p" "$WORK/curl/CMakeCache.txt")"
  case "$got" in
    "$OUT"/lib/*) ;;
    *) echo "error: curl's $v is '$got', not under $OUT/lib" >&2; exit 1 ;;
  esac
done
cp "$DL/${CACERT[1]}" "$OUT/romfs/cacert.pem"

NM="$DEVKITPRO/devkitA64/bin/aarch64-none-elf-nm"
for l in libcurl libmbedtls libmbedx509 libmbedcrypto libz; do
  [ -f "$OUT/lib/$l.a" ] || { echo "error: $OUT/lib/$l.a was not made" >&2; exit 1; }
done
# (grep reads all of nm's output, not -q: under pipefail an early exit would fail nm with SIGPIPE)
"$NM" -A "$OUT/lib/libcurl.a" 2>/dev/null | grep ' U mbedtls_ssl_handshake$' >/dev/null \
  || { echo "error: libcurl.a does not call mbedtls_ssl_handshake (not the mbedTLS backend?)" >&2; exit 1; }
"$NM" -A "$OUT/lib/libmbedcrypto.a" 2>/dev/null | grep ' T mbedtls_hardware_poll$' >/dev/null \
  || { echo "error: libmbedcrypto.a has no mbedtls_hardware_poll (the csrng entropy source)" >&2; exit 1; }
echo "== curl-switch2: curl 8.14.1, mbedTLS 2.28.10, zlib 1.3.1 in $OUT/lib; CA bundle ${CACERT[1]} ($(grep -c 'BEGIN CERTIFICATE' "$OUT/romfs/cacert.pem") certificates) at $OUT/romfs/cacert.pem"
