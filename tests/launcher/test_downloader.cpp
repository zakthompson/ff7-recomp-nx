// ModDownloader (ModDownloader.java:53-300, 459-490) and http (M4b-R23) against tests/launcher/http_fixture.py: a local
// server on 127.0.0.1 and an ephemeral port, started here through popen. No outside network.
#include "check.hpp"

#include <chrono>
#include <csignal>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include <curl/curl.h>   // CURLPROTO_*: the redirect rule

#include "cancel.hpp"
#include "fsutil.hpp"
#include "http.hpp"
#include "log.hpp"
#include "mod_downloader.hpp"

// the Mac's rename replaces, as ff7_rename_replace wants (tools/test_launcher.sh: -DFF7_RENAME_IMPL)
extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

using namespace ff7l;

namespace {

std::string payload(size_t n) {   // the fixture's /f/<n>
    std::string s(n, '\0');
    for (size_t i = 0; i < n; i++) s[i] = (char)((i * 7 + 3) & 255);
    return s;
}

struct CurlOnce {   // curl's global state, once per binary (M4b-R5: the main thread)
    CurlOnce() { http::global_init(); }
    ~CurlOnce() { http::global_cleanup(); }
} g_curl;

class Fixture {
public:
    ~Fixture() {
        if (pid_ > 0) kill(pid_, SIGTERM);
        if (pipe_) pclose(pipe_);
    }
    const std::string &base() {
        if (base_.empty()) start();
        return base_;
    }

private:
    FILE *pipe_ = nullptr;
    int pid_ = 0;
    std::string base_;
    void start() {
        const char *py = std::getenv("FF7L_TEST_PY");
        const char *dir = std::getenv("FF7L_TEST_SRC");
        const std::string cmd = std::string(py ? py : "python3") + " -I '" + (dir ? dir : "tests/launcher") + "/http_fixture.py'";
        pipe_ = popen(cmd.c_str(), "r");
        int port = 0;
        if (!pipe_ || fscanf(pipe_, "%d %d", &port, &pid_) != 2 || port <= 0) {
            std::fprintf(stderr, "test_downloader: the HTTP fixture did not start (%s)\n", cmd.c_str());
            std::exit(1);
        }
        base_ = "http://127.0.0.1:" + std::to_string(port);
    }
} g_fx;

std::string url(const std::string &path) { return g_fx.base() + path; }

std::mutex g_log_m;
std::vector<std::string> g_log;
void hook(const char *line) {
    std::lock_guard<std::mutex> l(g_log_m);
    g_log.push_back(line);
}
std::vector<std::string> logs_with(const std::string &needle) {
    std::lock_guard<std::mutex> l(g_log_m);
    std::vector<std::string> v;
    for (auto &s : g_log) if (s.find(needle) != std::string::npos) v.push_back(s);
    return v;
}
struct LogCapture {
    LogCapture() { { std::lock_guard<std::mutex> l(g_log_m); g_log.clear(); } set_log_hook_for_tests(hook); }
    ~LogCapture() { set_log_hook_for_tests(nullptr); }
};

// the fixture's /seen lines for one path ("<path> <Range or ->")
std::vector<std::string> seen(const std::string &path) {
    std::string body, err;
    CHECK(ModDownloader::get(url("/seen"), body, &err));
    std::vector<std::string> v;
    size_t at = 0;
    while (at < body.size()) {
        size_t nl = body.find('\n', at);
        if (nl == std::string::npos) nl = body.size();
        const std::string line = body.substr(at, nl - at);
        if (line.compare(0, path.size() + 1, path + " ") == 0) v.push_back(line);
        at = nl + 1;
    }
    return v;
}

std::string fetch_err(ModDownloader &dl, const std::string &u, const std::string &part) {
    Transfer t;
    try {
        dl.fetch(u, part, t);
    } catch (const DlError &e) {
        return e.what();
    }
    return "(no error)";
}

Paths paths_in(const ff7l_test::TempDir &d) { return Paths{d.path()}; }

void write_file(const std::string &path, const std::string &data) { CHECK(write_atomic(path, data, nullptr)); }

}  // namespace

TEST(resolve_cases) {   // ModDownloader.java:53-76
    CHECK_EQ(ModDownloader::resolve("https://a b").value_or("(none)"), std::string("https://a%20b"));
    CHECK_EQ(ModDownloader::resolve("iros://Url/https$x.org/a [1].7z").value_or("(none)"), std::string("https://x.org/a%20%5B1%5D.7z"));
    CHECK_EQ(ModDownloader::resolve("iros://url/x.org/p?a=1&amp;b=2").value_or("(none)"), std::string("https://x.org/p?a=1&b=2"));
    CHECK_EQ(ModDownloader::resolve("iros://GDrive/ABC").value_or("(none)"), std::string("https://docs.google.com/uc?id=ABC&export=download"));
    CHECK(!ModDownloader::resolve("iros://mega/abc#key").has_value());
    CHECK(!ModDownloader::resolve("iros://ExternalUrl/https$x.org/page").has_value());
    CHECK(!ModDownloader::resolve("ftp://x.org/a").has_value());
}

TEST(safe_rule) {   // :459-462
    CHECK_EQ(ModDownloader::safe("a/b:c*?"), std::string("a_b_c__"));
    CHECK_EQ(ModDownloader::safe("   "), std::string("mod"));
    CHECK_EQ(ModDownloader::safe(std::string(100, 'x')).size(), (size_t)80);
    CHECK_EQ(ModDownloader::safe(" a\tb "), std::string("a_b"));
}

TEST(human_format) {   // :471-475, Java's HALF_UP
    CHECK_EQ(ModDownloader::human(1536), std::string("2 KB"));
    CHECK_EQ(ModDownloader::human(5LL << 20), std::string("5 MB"));
    CHECK_EQ(ModDownloader::human(3LL << 30), std::string("3.0 GB"));
    CHECK_EQ(ModDownloader::human(2560), std::string("3 KB"));                         // 2.5 rounds up, as Java's
    CHECK_EQ(ModDownloader::human((2LL << 30) + (1LL << 28)), std::string("2.3 GB"));   // 2.25
}

TEST(file_name_disposition) {   // :286-301
    CHECK_EQ(ModDownloader::file_name("attachment; filename*=UTF-8''Mod%20%C3%A9.7z", "http://h/x"), std::string("Mod \xC3\xA9.7z"));
    CHECK_EQ(ModDownloader::file_name("attachment; filename=\"x.zip\"", "http://h/x"), std::string("x.zip"));
    CHECK_EQ(ModDownloader::file_name("", "http://h/a/b%20c.7z?x=1#f"), std::string("b c.7z"));
    CHECK_EQ(ModDownloader::file_name("inline", "http://h/a/"), std::string("mod"));
    CHECK_EQ(ModDownloader::guess_name("http://h/"), std::string("mod"));
    // through curl: the header is read off the answer
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    Transfer t;
    CHECK_EQ(dl.fetch(url("/cd"), dl.part_path("cd"), t), std::string("Mod \xC3\xA9.7z"));
    CHECK_EQ(file_size(dl.part_path("cd")), (int64_t)100);
}

TEST(fetch_full) {
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    Transfer t;
    LogCapture lc;
    const std::string part = dl.part_path("full");
    CHECK_EQ(dl.fetch(url("/f/300000"), part, t), std::string("300000"));
    CHECK(read_file(part) == payload(300000));
    CHECK_EQ(logs_with("launcher: fetch full: HTTP 200 from 0").size(), (size_t)1);
    CHECK_EQ(t.total.load(), 0LL);   // progress only past 1 MB
}

TEST(fetch_progress_every_mb) {
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    Transfer t;
    int updates = 0;
    t.on_update = [&] { updates++; };
    dl.fetch(url("/f/3500000"), dl.part_path("p"), t);
    CHECK(updates >= 2 && updates <= 3);
    CHECK_EQ(t.phase_now(), std::string("Downloading"));
    CHECK_EQ(t.total.load(), 3500000LL);
    CHECK(t.have.load() > (1LL << 20));
}

TEST(fetch_cut_resumes) {
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    Transfer t;
    LogCapture lc;
    const std::string part = dl.part_path("cut");
    dl.fetch(url("/cut/300000"), part, t);
    CHECK(read_file(part) == payload(300000));
    CHECK_EQ(seen("/cut/300000"), (std::vector<std::string>{"/cut/300000 -", "/cut/300000 bytes=150000-"}));
    CHECK_EQ(logs_with("launcher: fetch cut: HTTP 200 from 0").size(), (size_t)1);
    CHECK_EQ(logs_with("launcher: fetch cut: HTTP 206 from 150000").size(), (size_t)1);
}

TEST(download_resume_after_cut) {   // a .part left by an earlier run
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    Transfer t;
    LogCapture lc;
    const std::string part = dl.part_path("resume");
    write_file(part, payload(310000).substr(0, 100000));
    dl.fetch(url("/f/310000"), part, t);
    CHECK(read_file(part) == payload(310000));
    CHECK_EQ(seen("/f/310000"), (std::vector<std::string>{"/f/310000 bytes=100000-"}));
    CHECK_EQ(logs_with("launcher: fetch resume: HTTP 206 from 100000").size(), (size_t)1);
}

TEST(fetch_416_complete) {
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    Transfer t;
    const std::string part = dl.part_path("done");
    write_file(part, payload(5001));
    CHECK_EQ(dl.fetch(url("/f/5001"), part, t), std::string("5001"));   // guessName: the 416 names nothing
    CHECK(read_file(part) == payload(5001));
}

TEST(fetch_200_restarts) {
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    Transfer t;
    const std::string part = dl.part_path("restart");
    write_file(part, std::string(7000, 'x'));
    dl.fetch(url("/range-ignored/20000"), part, t);
    CHECK(read_file(part) == payload(20000));
}

TEST(fetch_redirect_loop) {
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    CHECK_EQ(fetch_err(dl, url("/loop"), dl.part_path("loop")), std::string("too many redirects"));
    CHECK_EQ(fetch_err(dl, url("/redir/9"), dl.part_path("r9")), std::string("too many redirects"));
    Transfer t;
    CHECK_EQ(dl.fetch(url("/redir/8"), dl.part_path("r8"), t), std::string("1000"));
    CHECK(read_file(dl.part_path("r8")) == payload(1000));
}

TEST(fetch_refuses_other_protocols) {   // CURLOPT_PROTOCOLS / CURLOPT_REDIR_PROTOCOLS = HTTP|HTTPS
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    const std::string secret = d.at("secret.txt");
    write_file(secret, "SECRET");
    const std::string part = dl.part_path("proto");
    for (const std::string &to : {"file://" + secret, std::string("ftp://127.0.0.1:9/x")}) {
        const std::string e = fetch_err(dl, url("/to?u=" + to), part);
        CHECK(e.rfind("download failed: ", 0) == 0);
        CHECK(e.find("HTTP 302") == std::string::npos);   // curl's refusal, not the redirect's code
        CHECK(read_file(part).find("SECRET") == std::string::npos);
    }
    CHECK(fetch_err(dl, "file://" + secret, part).rfind("download failed: ", 0) == 0);
    CHECK(read_file(part).find("SECRET") == std::string::npos);
    std::string body, err;
    CHECK(!ModDownloader::get(url("/to?u=file://" + secret), body, &err));
    CHECK(body.find("SECRET") == std::string::npos);
}

TEST(fetch_http_404) {
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    CHECK_EQ(fetch_err(dl, url("/404"), dl.part_path("nf")), std::string("download failed: HTTP 404"));
    std::string body, err;
    CHECK(!ModDownloader::get(url("/404"), body, &err));
    CHECK_EQ(err, std::string("HTTP 404"));
    CHECK(ModDownloader::get(url("/f/777"), body, &err));
    CHECK(body == payload(777));
}

TEST(gdrive_confirm_form) {   // :268-284
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    std::string html, err;
    CHECK(ModDownloader::get(url("/gd/confirm"), html, &err));
    CHECK_EQ(ModDownloader::drive_confirm(html, url("/gd/confirm")),
             url("/f/5000?id=ABC&export=download&confirm=t&uuid=u-1"));
    // the older page: no form, the page's own URL plus confirm and uuid
    CHECK_EQ(ModDownloader::drive_confirm("<input name=\"confirm\" value=\"X1\"><input name=\"id\" value=\"no\">"
                                          "<input name=\"uuid\" value=\"U\">", "https://docs.google.com/uc?id=Q"),
             std::string("https://docs.google.com/uc?id=Q&confirm=X1&uuid=U"));
    CHECK_EQ(ModDownloader::drive_confirm("<a href=\"/uc?export=download&amp;id=Z\">", "p"),
             std::string("https://drive.google.com/uc?export=download&id=Z"));
    CHECK_EQ(ModDownloader::drive_confirm("<html>nothing</html>", "p"), std::string());
    // the fetch takes the GDrive branch for a docs.google.com URL (here only in the query: no outside network)
    Transfer t;
    const std::string part = dl.part_path("gd");
    dl.fetch(url("/gd/confirm?docs.google.com"), part, t);
    CHECK(read_file(part) == payload(5000));
}

TEST(gdrive_page_scan_bounded) {   // a hostile page cannot pin the worker (an exit must still join it)
    std::string forms, inputs, ids;
    for (int i = 0; i < 200000; i++) forms += "<form ";
    for (int i = 0; i < 100000; i++) inputs += "<input name=\"x\" ";
    ids = "<form ";
    for (int i = 0; i < 100000; i++) ids += "id=\"download-form\" action=\"";
    const auto t0 = std::chrono::steady_clock::now();
    CHECK_EQ(ModDownloader::drive_confirm(forms, "p"), std::string());
    CHECK_EQ(ModDownloader::drive_confirm(inputs, "p"), std::string());
    CHECK(!ModDownloader::drive_confirm(ids, "p").empty());
    CHECK_EQ(ModDownloader::drive_confirm(std::string(8u << 20, '<'), "p"), std::string());
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK(ms < 1000);
}

TEST(redirects_never_leave_https) {   // the controller's no-downgrade ruling (I1): http -> https stays allowed
    CHECK_EQ(http::redirect_protocols("https://x.org/a"), (long)CURLPROTO_HTTPS);
    CHECK_EQ(http::redirect_protocols("HTTPS://x.org/a"), (long)CURLPROTO_HTTPS);   // resolve() keeps the link's case
    CHECK_EQ(http::redirect_protocols("http://x.org/a"), (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));
    CHECK_EQ(http::redirect_protocols("HTTP://x.org/a"), (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));
}

TEST(gdrive_confirm_downgrade_refused) {
    CHECK_EQ(ModDownloader::downgrade_error("https://docs.google.com/uc?id=A", "http://drive.usercontent.google.com/x?id=A"),
             std::string("Google Drive offered the file without https; not downloaded"));
    CHECK_EQ(ModDownloader::downgrade_error("HTTPS://docs.google.com/uc?id=A", "HtTp://evil/x"),
             std::string("Google Drive offered the file without https; not downloaded"));
    CHECK_EQ(ModDownloader::downgrade_error("https://docs.google.com/uc?id=A", "HTTPS://drive.usercontent.google.com/x"), std::string());
    CHECK_EQ(ModDownloader::downgrade_error("http://127.0.0.1:1/gd/confirm", "http://127.0.0.1:1/f/5000"), std::string());
}

TEST(gdrive_resumed_part_rereads_page) {   // I2: a .part from an earlier try, and Google answers the Range with the page
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    Transfer t;
    const std::string part = dl.part_path("gdr");
    write_file(part, std::string(1000, 'x'));
    dl.fetch(url("/gd/confirm?docs.google.com&resumed"), part, t);
    CHECK(read_file(part) == payload(5000));
}

TEST(fetch_write_failure_reported) {   // I3: the card refusing bytes is said as such, and not retried
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    http::set_write_limit_for_tests(100000);
    const std::string e = fetch_err(dl, url("/f/300001"), dl.part_path("wf"));
    http::set_write_limit_for_tests(-1);
    CHECK_EQ(e, std::string("cannot write the download: ") + strerror(EFBIG));
    CHECK_EQ(seen("/f/300001").size(), (size_t)1);
    // the .part's place taken by a folder: it cannot be opened
    const std::string part = dl.part_path("dir");
    CHECK(make_dirs(part));
    const std::string e2 = fetch_err(dl, url("/f/1000"), part);
    CHECK(e2.rfind("cannot write the download " + part + ": ", 0) == 0);
}

TEST(gdrive_quota_message) {
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    CHECK_EQ(fetch_err(dl, url("/gd/quota?drive.google.com"), dl.part_path("q")),
             std::string("Google Drive: this file's download quota is used up for today; try later"));
}

TEST(install_free_space_message) {   // :104-108
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    set_free_space_for_tests([](const std::string &) { return (uint64_t)10 << 20; });
    Transfer t;
    auto r = dl.install("m", "M", {url("/f/10")}, 20LL << 20, t);
    set_free_space_for_tests(nullptr);
    CHECK_EQ(r.error, std::string("Not enough free space: needs about 40 MB, 10 MB free"));
    CHECK_EQ(r.file, std::string());
}

TEST(fetch_free_space_message) {   // :213-216
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    set_free_space_for_tests([](const std::string &) { return (uint64_t)500000; });
    const std::string e = fetch_err(dl, url("/f/300000"), dl.part_path("s"));
    set_free_space_for_tests(nullptr);
    CHECK_EQ(e, std::string("not enough free space for 293 KB"));
    CHECK(file_size(dl.part_path("s")) <= 0);
}

TEST(install_browser_link) {
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    Transfer t;
    auto r = dl.install("m", "M", {"iros://MegaSharedFolder/abc"}, 0, t);
    CHECK_EQ(r.error, std::string("this mod's download needs a browser (Mega)"));   // host() (:464-469)
    r = dl.install("m", "M", {"iros://ExternalUrl/https$x.org/page"}, 0, t);
    CHECK_EQ(r.error, std::string("this mod's download needs a browser (externalurl)"));
    r = dl.install("m", "M", {}, 0, t);
    CHECK_EQ(r.error, std::string("no usable download link"));
}

TEST(install_place_failure_keeps_part) {   // :126-131: a download place() refuses keeps its .part; the marker goes
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    Transfer t;
    auto r = dl.install("stub", "Stub", {"iros://mega/x", url("/f/1000")}, 0, t);
    CHECK_EQ(r.error, std::string("1000: not an .iro, .zip or .7z file"));
    CHECK(read_file(dl.part_path("stub")) == payload(1000));
    CHECK(!is_file(dl.marker_path("stub")));
    CHECK_EQ(t.phase_now(), std::string("Installing"));
}

TEST(cancel_token_aborts_curl) {   // M4b-R5, M4b-R25
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    const std::string part = dl.part_path("big");
    std::string e;
    std::thread th([&] { e = fetch_err(dl, url("/f/50000000?throttle=1"), part); });
    for (int i = 0; i < 500 && file_size(part) <= 0; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(file_size(part) > 0);
    const auto t0 = std::chrono::steady_clock::now();
    request_shutdown();
    th.join();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    reset_shutdown_for_tests();
    CHECK(ms < 1000);
    CHECK_EQ(e, std::string(ModDownloader::CANCELLED));
    CHECK(file_size(part) < 50000000);
}

TEST(pause_keeps_part_cancel_deletes) {   // :118-125
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    for (bool pause : {true, false}) {
        Transfer t;
        const std::string id = pause ? "paused" : "cancelled";
        const std::string part = dl.part_path(id);
        ModDownloader::Result r;
        std::thread th([&] { r = dl.install(id, "PC", {url("/f/50000000?throttle=1")}, 0, t); });
        for (int i = 0; i < 500 && file_size(part) <= 0; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK(file_size(part) > 0);
        if (pause) t.pausing = true;
        t.cancel = true;
        th.join();
        CHECK_EQ(r.error, std::string(pause ? ModDownloader::PAUSED : ModDownloader::CANCELLED));
        CHECK_EQ(is_file(part), pause);
        CHECK(!is_file(dl.marker_path(id)));
    }
}

TEST(shutdown_during_install_keeps_part) {   // an exit mid-download resumes next start: PAUSED, not CANCELLED
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    Transfer t;
    const std::string part = dl.part_path("sd");
    ModDownloader::Result r;
    std::thread th([&] { r = dl.install("sd", "SD", {url("/f/50000000?throttle=1")}, 0, t); });
    for (int i = 0; i < 500 && file_size(part) <= 0; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    request_shutdown();
    th.join();
    reset_shutdown_for_tests();
    CHECK_EQ(r.error, std::string(ModDownloader::PAUSED));
    CHECK(file_size(part) > 0);
}

TEST(part_and_marker_paths) {
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    CHECK_EQ(dl.part_path("a/b"), d.at("downloads/a_b.part"));
    CHECK_EQ(dl.marker_path("a/b"), d.at("downloads/a_b.installing"));
    CHECK(is_dir(d.at("downloads")));
    write_file(dl.part_path("x"), "1");
    write_file(dl.marker_path("x"), "");
    dl.discard("x");
    CHECK(!is_file(dl.part_path("x")));
    CHECK(!is_file(dl.marker_path("x")));
}

namespace {
// create_big_file's seam: the paths it was asked to make big files, in order (the Mac's own create does nothing). `then`
// runs inside the create (before the caller's open), and its result is the create's.
struct BigFiles {
    std::mutex m;
    std::vector<std::string> made;
    std::function<bool(const std::string &)> then;
    explicit BigFiles(uint64_t limit = 0) {
        set_big_file_limit_for_tests(limit);
        set_big_file_hook_for_tests([this](const std::string &p) {
            std::lock_guard<std::mutex> l(m);
            made.push_back(p);
            return then ? then(p) : true;
        });
    }
    ~BigFiles() {
        set_big_file_hook_for_tests(nullptr);
        set_big_file_limit_for_tests(0);
        http::set_write_limit_for_tests(-1);
    }
    std::vector<std::string> take() {
        std::lock_guard<std::mutex> l(m);
        std::vector<std::string> v;
        v.swap(made);
        return v;
    }
};
}  // namespace

TEST(big_file_limit_is_fat32s) {   // FAT32's largest file is 4 GB - 1
    CHECK(!needs_big_file(0));
    CHECK(!needs_big_file(0xFFFFFFFFull));
    CHECK(needs_big_file(0x100000000ull));
    CHECK_EQ(big_file_limit(), (uint64_t)0xFFFFFFFFull);
    set_big_file_limit_for_tests(1000);
    CHECK(!needs_big_file(1000));
    CHECK(needs_big_file(1001));
    set_big_file_limit_for_tests(0);
    CHECK(!needs_big_file(0xFFFFFFFFull));
    // the Mac: no create, nothing made, and the caller's own open goes on as before
    ff7l_test::TempDir d;
    CHECK(!create_big_file(d.at("x.part")));
    CHECK(!is_file(d.at("x.part")) && !is_dir(d.at("x.part")));
}

TEST(big_file_rules_for_a_part) {   // fix round 1: only a .part that can pass 4 GB; a stuck plain one is restarted
    const long long G4 = 0xFFFFFFFFLL, echo_s = 4294966692LL, M16 = 16LL << 20;
    CHECK(!ModDownloader::part_wants_big_file(false, 300000));      // known, small: plain
    CHECK(!ModDownloader::part_wants_big_file(false, G4));          // exactly FAT32's largest: plain
    CHECK(ModDownloader::part_wants_big_file(false, G4 + 1));       // known, past it: big
    CHECK(ModDownloader::part_wants_big_file(false, 6000000000LL));
    CHECK(ModDownloader::part_wants_big_file(false, -1));           // unknown (no Content-Length): big
    CHECK(ModDownloader::part_wants_big_file(false, 0));
    CHECK(!ModDownloader::part_wants_big_file(true, -1));           // a resume never creates
    CHECK(!ModDownloader::part_wants_big_file(true, 6000000000LL));
    CHECK(ModDownloader::part_stuck_at_fat32(echo_s, 6000000000LL));   // the console's Echo-S .part
    CHECK(ModDownloader::part_stuck_at_fat32(G4, 6000000000LL));
    CHECK(ModDownloader::part_stuck_at_fat32(G4 - M16, 6000000000LL));
    CHECK(!ModDownloader::part_stuck_at_fat32(G4 - M16 - 1, 6000000000LL));   // a write failure well under the limit
    CHECK(!ModDownloader::part_stuck_at_fat32(2000000000LL, 6000000000LL));
    CHECK(!ModDownloader::part_stuck_at_fat32(G4 + 1, 6000000000LL));   // past the limit: exFAT, not stuck
    CHECK(!ModDownloader::part_stuck_at_fat32(echo_s, G4));             // the download fits: something else failed
    CHECK(ModDownloader::part_stuck_at_fat32(echo_s, -1));              // unknown total: the size says it
    CHECK(!ModDownloader::part_stuck_at_fat32(-1, 6000000000LL));
}

TEST(big_file_for_a_part_that_can_pass_the_limit) {   // FAT32 fix: made before its first write, only when it may pass 4 GB
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    {   // a known length under the limit: a plain .part, as before
        BigFiles big;
        Transfer t;
        const std::string part = dl.part_path("small");
        dl.fetch(url("/f/300000"), part, t);
        CHECK(read_file(part) == payload(300000));
        CHECK(big.take().empty());
    }
    {   // an unknown length: big
        BigFiles big;
        Transfer t;
        const std::string part = dl.part_path("nolen");
        CHECK_EQ(dl.fetch(url("/nolen/300000"), part, t), std::string("300000"));
        CHECK(read_file(part) == payload(300000));
        CHECK_EQ(big.take(), std::vector<std::string>{part});
    }
    BigFiles big(1000);   // a known length past the (test) limit: big, asked before the open makes the file
    big.then = [](const std::string &p) {
        CHECK(!is_file(p));
        return true;
    };
    Transfer t;
    const std::string part = dl.part_path("fresh");
    dl.fetch(url("/f/300000"), part, t);
    CHECK(read_file(part) == payload(300000));
    CHECK_EQ(big.take(), std::vector<std::string>{part});
    // a 200 to a Range request over an old .part: written from its start again, so made again (twice: curl stops that
    // 200 after its headers, which emptied the .part, and the next attempt starts it from 0). The first ask comes while
    // the old 7000 bytes are still there: before "wb" empties them.
    const std::string restart = dl.part_path("restart");
    write_file(restart, std::string(7000, 'x'));
    int asked = 0;
    big.then = [&](const std::string &p) {
        if (asked++ == 0) CHECK_EQ(file_size(p), (int64_t)7000);
        return true;
    };
    Transfer t2;
    dl.fetch(url("/range-ignored/20000"), restart, t2);
    CHECK(read_file(restart) == payload(20000));
    CHECK_EQ(big.take(), (std::vector<std::string>{restart, restart}));
}

TEST(big_file_never_for_a_resumed_part) {   // an existing .part (an ordinary one, from before the fix) is appended to
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    BigFiles big(1000);
    Transfer t;
    const std::string part = dl.part_path("resume");
    write_file(part, payload(310000).substr(0, 100000));
    dl.fetch(url("/f/310000"), part, t);
    CHECK(read_file(part) == payload(310000));
    CHECK(big.take().empty());
    // cut off mid-way: the first attempt starts the .part (made), the Range retry appends (not made again)
    Transfer t2;
    const std::string cut = dl.part_path("cut");
    dl.fetch(url("/cut/300000"), cut, t2);
    CHECK(read_file(cut) == payload(300000));
    CHECK_EQ(big.take(), std::vector<std::string>{cut});
}

TEST(stuck_plain_part_restarts_as_a_big_file) {   // fix round 1: the console's stuck Retry (a plain .part at 4 GB)
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    LogCapture lc;
    BigFiles big(200000);   // "FAT32's limit" at 200000 bytes; the .part stopped 500 bytes under it
    const std::string part = dl.part_path("stuck");
    write_file(part, payload(300004).substr(0, 199500));
    http::set_write_limit_for_tests(0);   // the plain .part takes no more bytes
    big.then = [](const std::string &) {  // the restart's big file takes them all
        http::set_write_limit_for_tests(-1);
        return true;
    };
    Transfer t;
    dl.fetch(url("/f/300004"), part, t);
    CHECK(read_file(part) == payload(300004));
    CHECK_EQ(big.take(), std::vector<std::string>{part});
    CHECK_EQ(seen("/f/300004"), (std::vector<std::string>{"/f/300004 bytes=199500-", "/f/300004 -"}));
    CHECK_EQ(logs_with("launcher: fetch stuck: the .part stopped at FAT32's 4 GB limit (199500 bytes of 300004): "
                       "starting again as a big file").size(), (size_t)1);
}

TEST(stuck_check_leaves_other_write_failures) {   // a resume's write failure that is not FAT32's limit: reported, kept
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    BigFiles big(1000000);   // the download (310001 bytes) fits under the limit
    const std::string part = dl.part_path("full");
    write_file(part, payload(310001).substr(0, 100000));
    http::set_write_limit_for_tests(0);
    const std::string e = fetch_err(dl, url("/f/310001"), part);
    CHECK_EQ(e, std::string("cannot write the download: ") + strerror(EFBIG));
    CHECK_EQ(seen("/f/310001").size(), (size_t)1);
    CHECK_EQ(file_size(part), (int64_t)100000);
    CHECK(big.take().empty());
}

TEST(fat32_message_when_the_big_file_cannot_be_made) {   // fix round 1: not a bare I/O error
    ff7l_test::TempDir d;
    ModDownloader dl(paths_in(d));
    BigFiles big(200000);
    big.then = [](const std::string &) { return false; };   // the create failed: the .part is a plain file
    http::set_write_limit_for_tests(200000);                // which FAT32 stops at its limit
    const std::string part = dl.part_path("nobig");
    const std::string e = fetch_err(dl, url("/f/300002"), part);
    CHECK_EQ(e, std::string("cannot write the download past 4 GB: the SD card's FAT32 format holds no file over 4 GB, "
                            "and a larger one could not be made (cannot write the download: ") + strerror(EFBIG) + ")");
    CHECK_EQ(big.take(), std::vector<std::string>{part});
    CHECK_EQ(seen("/f/300002").size(), (size_t)1);   // not restarted: it would only fail again
    // a known-small download whose write fails says what it said before
    BigFiles small;
    http::set_write_limit_for_tests(1000);
    CHECK_EQ(fetch_err(dl, url("/f/300003"), dl.part_path("small")), std::string("cannot write the download: ") + strerror(EFBIG));
}
