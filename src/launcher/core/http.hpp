// http.hpp: the launcher's HTTP, one curl easy handle per transfer (M4b-R23), and the progress record a download
// shares with the UI. Only http and https are allowed, on the first request and on every redirect.
#pragma once
#include <atomic>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>

namespace ff7l {

// One install's progress (ModDownloader.Progress) and its stop flags. The worker writes it; the UI and DownloadQueue read
// it, and set cancel / pausing from any thread.
struct Transfer {
    std::atomic<long long> have{0}, total{0};
    std::atomic<bool> cancel{false}, pausing{false};
    std::mutex m;
    std::string phase;   // "Starting", "Downloading", "Installing", ...
    // DownloadQueue's hook, run on the updating thread after each update (null: none)
    std::function<void()> on_update;
    // p.update(phase, have, total), with DownloadQueue's lambda (DownloadQueue.java:239-244): a zero have or total
    // leaves the last one in place
    void update(const char *phase, long long have, long long total);
    std::string phase_now();
};

namespace http {

// CURLOPT_REDIR_PROTOCOLS for a request to `url`: HTTP|HTTPS, but HTTPS alone when `url` is https (any case), so a
// redirect never drops TLS. A departure from the Java, whose open() follows a Location to any scheme.
long redirect_protocols(const std::string &url);
// tests: a file sink fails (EFBIG) once a transfer has written this many bytes into it; < 0 = off
void set_write_limit_for_tests(long long bytes);

bool global_init();      // curl_global_init, on the main thread, after the launcher services (M4b-R5)
void global_cleanup();   // after DownloadQueue::shutdown and Application::exit, before the services close (M4b-R5)

struct Response {
    long code = 0;
    std::string content_type, disposition, effective_url;
    long long length = -1;   // the final response's Content-Length; -1 when it sent none
    // when get() returns false after the body began: `cut` = it broke off in a way a Range retry resumes (the
    // connection closed early, a receive error, the 60 s stall, a 200 answered to a Range request); `write_failed` = the
    // file sink could not take the bytes (*err says why: a full card, FAT32's 4 GB limit)
    bool cut = false, write_failed = false;
};

// Where a response's body goes: appended to `file` (opened for append; fsync'd every 8 MB), or to `str` (capped at
// 32 MB). done/total feed Transfer progress ("Downloading" every 1 MB) when a Transfer is given.
struct Sink {
    FILE *file = nullptr;
    std::string *str = nullptr;
    long long done = 0, total = 0;
};
// Runs once for a 200 or 206 response, when its headers are in and before its first body byte. It may point `to`
// elsewhere (ModDownloader opens the .part there, appending or not). false stops the transfer with *err.
using OnHeaders = std::function<bool(const Response &r, Sink &to, std::string *err)>;

// GET url, following up to 8 redirects. resume_from > 0 sends "Range: bytes=<resume_from>-". Only a 200 or 206 body is
// kept: it goes to `sink` (a file opened for append) or `body`. true when an answer came (any HTTP code: see r.code);
// false with *err on a network error, a refused protocol, too many redirects ("too many redirects"), a write error, or a
// stop: t->cancel, ff7l::shutdown_requested() ("cancelled").
bool get(const std::string &url, long long resume_from, FILE *sink, std::string *body, Transfer *t, Response &r,
         std::string *err);
// The same with the OnHeaders seam (ModDownloader::fetch). `started` is set when on_headers ran and accepted the body.
bool get(const std::string &url, long long resume_from, Sink to, Transfer *t, Response &r, std::string *err,
         const OnHeaders &on_headers, bool *started);

}  // namespace http
}  // namespace ff7l
