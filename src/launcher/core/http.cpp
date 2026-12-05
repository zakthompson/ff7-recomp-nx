// http.cpp: libcurl for the launcher, with M4b-R23's options. The Java's HttpURLConnection settings
// (ModDownloader.java:237-255) map onto curl's; only names in PL1 curl 7.69.1's curl.h are used
// (tests/launcher/test_curl_options_in_pl1.py).
//
// 7.69.1 has no _STR protocol options, so the bitmask forms are used; the Mac's newer curl marks those deprecated, and
// that warning is silenced here (no behaviour change).
#define CURL_DISABLE_DEPRECATION 1
#include "http.hpp"

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <curl/curl.h>
#include <unistd.h>

#include "cancel.hpp"
#include "log.hpp"

namespace ff7l {

void Transfer::update(const char *ph, long long h, long long tot) {
    {
        std::lock_guard<std::mutex> l(m);
        phase = ph;
    }
    if (h > 0) have = h;
    if (tot > 0) total = tot;
    if (on_update) on_update();
}

std::string Transfer::phase_now() {
    std::lock_guard<std::mutex> l(m);
    return phase;
}

namespace http {
namespace {

constexpr long long SYNC_EVERY = 8LL << 20;      // fsync the .part every 8 MB: a power cut loses little
constexpr long long PROGRESS_EVERY = 1LL << 20;  // ModDownloader.java:226
constexpr size_t MAX_STRING_BODY = 32u << 20;    // an in-memory body (a catalog, a GDrive page) is never bigger

bool g_inited = false;   // main thread only (M4b-R5)
std::atomic<long long> g_write_limit{-1};

bool istarts(const std::string &s, const char *lower_prefix) {
    const size_t k = strlen(lower_prefix);
    if (s.size() < k) return false;
    for (size_t i = 0; i < k; i++)
        if (tolower((unsigned char)s[i]) != lower_prefix[i]) return false;
    return true;
}
std::string trim(std::string v) {
    while (!v.empty() && (v.back() == '\r' || v.back() == '\n' || v.back() == ' ' || v.back() == '\t')) v.pop_back();
    size_t a = 0;
    while (a < v.size() && (v[a] == ' ' || v[a] == '\t')) a++;
    return v.substr(a);
}

struct State {
    CURL *h = nullptr;
    Sink to;
    Transfer *t = nullptr;
    Response *r = nullptr;
    const OnHeaders *on_headers = nullptr;
    bool keep = false;        // this response's body is kept (a 200/206 that on_headers accepted)
    bool started = false;     // on_headers accepted a body
    bool stopped = false;     // t->cancel or the shutdown token stopped it
    bool discarded = false;   // a body we do not keep (an error page) ended the transfer early
    bool too_big = false;
    bool write_failed = false;
    long long written = 0;    // into the file sink, this transfer
    std::string fail;         // on_headers' or the writer's reason
    long long since_sync = 0, last_shown = 0;
};

bool stop_now(const State &s) { return (s.t && s.t->cancel.load()) || shutdown_requested(); }

size_t on_header(char *buf, size_t size, size_t n, void *ud) {
    State &s = *(State *)ud;
    const size_t len = size * n;
    const std::string line(buf, len);
    if (line.compare(0, 5, "HTTP/") == 0) {   // a new response (a redirect hop): its own headers from here
        const size_t sp = line.find(' ');
        s.r->code = sp == std::string::npos ? 0 : strtol(line.c_str() + sp + 1, nullptr, 10);
        s.r->content_type.clear();
        s.r->disposition.clear();
        s.r->length = -1;
        s.keep = false;
        return len;
    }
    const size_t colon = line.find(':');
    if (colon != std::string::npos) {
        const std::string v = trim(line.substr(colon + 1));
        if (istarts(line, "content-type:")) s.r->content_type = v;
        else if (istarts(line, "content-disposition:")) s.r->disposition = v;
        else if (istarts(line, "content-length:")) {
            char *end = nullptr;
            const long long cl = strtoll(v.c_str(), &end, 10);
            s.r->length = end != v.c_str() && cl >= 0 ? cl : -1;
        }
        return len;
    }
    if (trim(line).empty() && (s.r->code == 200 || s.r->code == 206)) {   // the end of a 200/206's headers
        char *eff = nullptr;
        if (curl_easy_getinfo(s.h, CURLINFO_EFFECTIVE_URL, &eff) == CURLE_OK && eff) s.r->effective_url = eff;
        if (s.on_headers && *s.on_headers) {
            std::string why;
            if (!(*s.on_headers)(*s.r, s.to, &why)) {
                s.fail = why.empty() ? "download refused" : why;
                return 0;   // stops the transfer
            }
        }
        s.keep = true;
        s.started = true;
    }
    return len;
}

size_t on_body(char *buf, size_t size, size_t n, void *ud) {
    State &s = *(State *)ud;
    const size_t len = size * n;
    if (stop_now(s)) { s.stopped = true; return 0; }
    if (!s.keep) { s.discarded = true; return 0; }   // only a 200/206 body is kept
    if (s.to.file) {
        const long long limit = g_write_limit.load();
        if (limit >= 0 && s.written + (long long)len > limit) errno = EFBIG;
        if ((limit >= 0 && s.written + (long long)len > limit) || fwrite(buf, 1, len, s.to.file) != len) {
            s.fail = std::string("cannot write the download: ") + strerror(errno);
            s.write_failed = true;
            return 0;
        }
        s.written += (long long)len;
        s.since_sync += (long long)len;
        if (s.since_sync >= SYNC_EVERY) {
            fflush(s.to.file);
            fsync(fileno(s.to.file));
            s.since_sync = 0;
        }
    } else if (s.to.str) {
        if (s.to.str->size() + len > MAX_STRING_BODY) { s.too_big = true; return 0; }
        s.to.str->append(buf, len);
    }
    s.to.done += (long long)len;
    if (s.t && s.to.done - s.last_shown > PROGRESS_EVERY) {   // ModDownloader.java:226
        s.t->update("Downloading", s.to.done, s.to.total);
        s.last_shown = s.to.done;
    }
    return len;
}

int on_progress(void *ud, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    State &s = *(State *)ud;
    if (stop_now(s)) { s.stopped = true; return 1; }   // CURLE_ABORTED_BY_CALLBACK
    return 0;
}

}  // namespace

long redirect_protocols(const std::string &url) {
    const bool https = url.size() >= 8 && istarts(url, "https://");
    return https ? (long)CURLPROTO_HTTPS : (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS);
}

void set_write_limit_for_tests(long long bytes) { g_write_limit = bytes; }

bool global_init() {
    if (g_inited) return true;
    const CURLcode c = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (c != CURLE_OK) {
        log("launcher: curl_global_init failed: %s", curl_easy_strerror(c));
        return false;
    }
    g_inited = true;
    return true;
}

void global_cleanup() {
    if (!g_inited) return;
    curl_global_cleanup();
    g_inited = false;
}

bool get(const std::string &url, long long resume_from, FILE *sink, std::string *body, Transfer *t, Response &r,
         std::string *err) {
    Sink to;
    to.file = sink;
    to.str = sink ? nullptr : body;
    return get(url, resume_from, to, t, r, err, OnHeaders(), nullptr);
}

bool get(const std::string &url, long long resume_from, Sink to, Transfer *t, Response &r, std::string *err,
         const OnHeaders &on_headers, bool *started) {
    r = Response();
    if (started) *started = false;
    auto fail = [&](const std::string &why) {
        if (err) *err = why;
        return false;
    };
    State s;
    s.to = to;
    s.t = t;
    s.r = &r;
    s.on_headers = &on_headers;
    if (stop_now(s)) return fail("cancelled");
    CURL *h = curl_easy_init();
    if (!h) return fail("cannot start a download (curl)");
    s.h = h;
    char ebuf[CURL_ERROR_SIZE] = {0};
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_PROTOCOLS, (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));   // first request and every hop
    // no downgrade: an https request follows https redirects only (the Java's open() follows any scheme)
    curl_easy_setopt(h, CURLOPT_REDIR_PROTOCOLS, redirect_protocols(url));
    curl_easy_setopt(h, CURLOPT_USERAGENT, "FF7Recomp-Launcher");   // ModDownloader.java:244
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, 8L);                     // :239
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, 20000L);         // :241
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1L);               // :242's 60 s read timeout
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, 60L);
    if (resume_from > 0) curl_easy_setopt(h, CURLOPT_RESUME_FROM_LARGE, (curl_off_t)resume_from);   // :245's Range
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_COOKIEFILE, "");   // an in-memory cookie engine: GDrive's download_warning cookie
    curl_easy_setopt(h, CURLOPT_ERRORBUFFER, ebuf);
    curl_easy_setopt(h, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(h, CURLOPT_HEADERDATA, &s);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &s);
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, on_progress);
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, &s);
    const CURLcode c = curl_easy_perform(h);
    char *eff = nullptr;
    if (curl_easy_getinfo(h, CURLINFO_EFFECTIVE_URL, &eff) == CURLE_OK && eff) r.effective_url = eff;
    long code = 0;
    if (curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code) == CURLE_OK && code) r.code = code;
    curl_easy_cleanup(h);
    if (s.to.file) {   // what came is on the card before the caller looks at it
        fflush(s.to.file);
        fsync(fileno(s.to.file));
    }
    if (started) *started = s.started;
    if (s.stopped || stop_now(s)) return fail("cancelled");
    r.write_failed = s.write_failed;
    if (!s.fail.empty()) return fail(s.fail);
    if (s.too_big) return fail("the answer is too big");
    if (c == CURLE_OK || (c == CURLE_WRITE_ERROR && s.discarded)) return true;
    if (c == CURLE_TOO_MANY_REDIRECTS) return fail("too many redirects");   // ModDownloader.java:254
    r.cut = s.started && (c == CURLE_PARTIAL_FILE || c == CURLE_RECV_ERROR || c == CURLE_OPERATION_TIMEDOUT ||
                          c == CURLE_RANGE_ERROR);
    return fail(ebuf[0] ? std::string(ebuf) : std::string(curl_easy_strerror(c)));
}

}  // namespace http
}  // namespace ff7l
