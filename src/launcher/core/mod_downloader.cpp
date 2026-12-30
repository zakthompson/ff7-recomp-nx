// mod_downloader.cpp: ModDownloader.java, line for line where it matters (ModDownloader.java:53-490). The Java's regular
// expressions are hand-written matchers here (the HTML is remote: no backtracking engine on a small worker stack); each
// keeps its pattern in a comment.
#include "mod_downloader.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>
#include <vector>

#include "cache_refresh.hpp"   // set_aside
#include "cancel.hpp"
#include "fsutil.hpp"
#include "log.hpp"
#include "mod_info.hpp"   // overlay_mutex
#include "mods.h"   // ff7_mods_rescue_archive
#include "un7z.h"
#include "unzip.hpp"

#ifdef __SWITCH__
#include "nx_heap.h"   // nx_heap_log_usage
#endif

// un7z's hooks (un7z.h): free space through ff7l::free_space (M4b-R24, with its test seam), and the archive's blocks,
// size and largest dictionary at open, then each block's own dictionary as it starts, logged with the heap, which round
// 2 reads (Q-M4b-4). ModDownloader::un7z names the last block decoded when the unpack ends (L8: never an earlier
// block's or an earlier archive's numbers; one unpack at a time, so these are the running unpack's).
static std::atomic<unsigned> g_un7z_block{0}, g_un7z_blocks{0};   // g_un7z_block 0: no block decoded yet
static std::atomic<unsigned long long> g_un7z_dict{0};
extern "C" unsigned long long ff7_un7z_free_space(const char *dir) { return ff7l::free_space(dir); }
extern "C" unsigned long long ff7_un7z_free_memory(void) {
#ifdef __SWITCH__
    uint64_t total = 0, free_b = 0;
    nx_heap_stats(&total, &free_b);
    return free_b;
#else
    return 0;
#endif
}
// a file un7z is about to write from its start, `size` bytes: a big file when it cannot be a plain one on FAT32
extern "C" void ff7_un7z_before_write(const char *path, unsigned long long size) {
    if (ff7l::needs_big_file(size)) ff7l::create_big_file(path);
}
extern "C" void ff7_un7z_on_open(unsigned blocks, unsigned long long dict_bytes, unsigned long long unpacked) {
    ff7l::log("launcher: un7z: %u block(s), unpacks to %llu MB, largest dictionary %llu MB", blocks, unpacked >> 20,
              dict_bytes >> 20);
#ifdef __SWITCH__
    nx_heap_log_usage();
#endif
}
extern "C" void ff7_un7z_on_block(unsigned index, unsigned blocks, unsigned long long dict_bytes,
                                  unsigned long long unpacked) {
    g_un7z_block = index;
    g_un7z_blocks = blocks;
    g_un7z_dict = dict_bytes;
    ff7l::log("launcher: un7z: block %u of %u: dictionary %llu MB, unpacks to %llu MB", index, blocks, dict_bytes >> 20,
              unpacked >> 20);
#ifdef __SWITCH__
    nx_heap_log_usage();
#endif
}

namespace ff7l {
namespace {

bool starts(const std::string &s, const char *p) { return s.compare(0, std::char_traits<char>::length(p), p) == 0; }
bool ends(const std::string &s, const char *x) {
    const size_t k = std::char_traits<char>::length(x);
    return s.size() >= k && s.compare(s.size() - k, k, x) == 0;
}
std::string replace_all(std::string s, const std::string &from, const std::string &to) {
    size_t at = 0;
    while ((at = s.find(from, at)) != std::string::npos) { s.replace(at, from.size(), to); at += to.size(); }
    return s;
}

// URLDecoder.decode(s, "UTF-8"): '+' is a space, %XX a byte; false (the Java's IllegalArgumentException) on a bad escape
bool url_decode(const std::string &s, std::string &out) {
    auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '+') o += ' ';
        else if (s[i] == '%') {
            if (i + 2 >= s.size() || hex(s[i + 1]) < 0 || hex(s[i + 2]) < 0) return false;
            o += (char)(hex(s[i + 1]) * 16 + hex(s[i + 2]));
            i += 2;
        } else o += s[i];
    }
    out = o;
    return true;
}

// ModDownloader.host (:464-469): what the "needs a browser" message names
std::string host(const std::string &link) {
    const std::string l = lower_ascii(link);
    if (l.find("mega") != std::string::npos) return "Mega";
    if (starts(l, "iros://")) {
        const size_t slash = l.find('/', 7);
        const size_t end = slash == std::string::npos ? 7 : std::max<size_t>(7, slash);
        return l.substr(7, end - 7);
    }
    return "web page";
}

constexpr size_t MAX_PAGE = 2u << 20;   // drive_confirm reads at most this much of a page (Drive's are tens of KB)

// The last start p of `key` with lo <= p and p + strlen(key) <= hi; npos when none. Bounded to [lo, hi).
size_t rfind_in(const std::string &s, const char *key, size_t lo, size_t hi) {
    const size_t k = strlen(key);
    if (hi > s.size()) hi = s.size();
    if (hi < lo + k) return std::string::npos;
    const size_t at = std::string_view(s).substr(lo, hi - lo).rfind(key);
    return at == std::string_view::npos ? std::string::npos : lo + at;
}

// The last `key...value"` starting in [lo, hi) of `hay` (`key` ends in a quote) whose value is closed by a quote (and is
// not empty, when asked); the value is taken from `src` (same length as hay). Returns the closing quote's index, npos when
// none. Linear: only the last candidate can lack a closing quote (an earlier one closes at the next key's own quote at
// the latest).
size_t last_quoted(const std::string &hay, const std::string &src, size_t lo, size_t hi, const char *key, bool nonempty,
                   std::string &value) {
    const size_t k = strlen(key);
    for (size_t a = rfind_in(hay, key, lo, hi); a != std::string::npos; a = a > lo ? rfind_in(hay, key, lo, a + k - 1) : std::string::npos) {
        const size_t q = hay.find('"', a + k);
        if (q != std::string::npos && (!nonempty || q > a + k)) {
            value = src.substr(a + k, q - a - k);
            return q;
        }
    }
    return std::string::npos;
}

// <form[^>]*id="download-form"[^>]*action="([^"]+)"  (CASE_INSENSITIVE): the first match. [^>]* cannot pass the tag's
// first '>', so a match needs an id and, after it, a valid action, both starting before that '>'. The greedy [^>]* then
// takes the last valid action. A later <form before the same '>' sees a part of the same window: no match either.
bool form_action(const std::string &html, std::string &action) {
    const std::string low = lower_ascii(html);
    static const char *ID = "id=\"download-form\"";
    const size_t idk = strlen(ID);
    size_t id = low.find(ID);
    for (size_t f = low.find("<form"); f != std::string::npos && id != std::string::npos;) {
        const size_t gt = low.find('>', f);
        const size_t lim = gt == std::string::npos ? low.size() : gt;
        if (id < f + 5) id = low.find(ID, f + 5);
        if (id != std::string::npos && id + idk <= lim &&
            last_quoted(low, html, id + idk, lim, "action=\"", true, action) != std::string::npos)
            return true;
        if (gt == std::string::npos) break;
        f = low.find("<form", gt);
    }
    return false;
}

// <input[^>]*name="([^"]+)"[^>]*value="([^"]*)"  (case-sensitive): the next match from `from`; `from` moves past it.
// The last names in the tag are tried first (the greedy [^>]*), at most 4 of them.
bool next_input(const std::string &html, size_t &from, std::string &name, std::string &value) {
    for (size_t i = html.find("<input", from); i != std::string::npos;) {
        const size_t gt = html.find('>', i);
        const size_t lim = gt == std::string::npos ? html.size() : gt;
        size_t hi = lim;
        for (int tries = 0; tries < 4; tries++) {
            const size_t n = rfind_in(html, "name=\"", i + 6, hi);
            if (n == std::string::npos) break;
            hi = n + 5;   // the next try: a name starting before this one
            const size_t nq = html.find('"', n + 6);
            if (nq == std::string::npos || nq == n + 6) continue;
            const size_t gt2 = html.find('>', nq + 1);
            const size_t vq = last_quoted(html, html, nq + 1, gt2 == std::string::npos ? html.size() : gt2, "value=\"", false, value);
            if (vq != std::string::npos) {
                name = html.substr(n + 6, nq - n - 6);
                from = vq + 1;
                return true;
            }
        }
        if (gt == std::string::npos) break;
        i = html.find("<input", gt);
    }
    return false;
}

// href="(/uc\?export=download[^"]+)"
bool uc_href(const std::string &html, std::string &path) {
    static const char *pre = "href=\"/uc?export=download";
    for (size_t h = html.find(pre); h != std::string::npos; h = html.find(pre, h + 1)) {
        const size_t p = h + 6;
        const size_t q = html.find('"', p + 19);
        if (q == std::string::npos) return false;
        if (q > p + 19) { path = html.substr(p, q - p); return true; }
    }
    return false;
}

std::string base_name(const std::string &path) {
    const size_t s = path.find_last_of('/');
    return s == std::string::npos ? path : path.substr(s + 1);
}

std::atomic<int> g_place_crash{0};   // set_place_crash_for_tests
void crash_point(int step) {
    if (g_place_crash.load() == step) throw std::runtime_error("simulated stop after step " + std::to_string(step));
}

bool exists(const std::string &path) { return is_file(path) || is_dir(path); }

// path out of the way: a file (an .iro) deleted, one call; a folder, which can be tens of thousands of files, only moved into
// the mod cache in one rename (CacheRefresh::set_aside), to be deleted later where it can take its time and be stopped: by
// the queue's worker once the item is finished (DownloadQueue::work), or at the next Play. Deleted here only when it cannot
// be moved. True: nothing is at path any more.
bool clear_away(const Paths &p, const std::string &path) {
    if (is_dir(path) && CacheRefresh::set_aside(p, path)) return true;
    return CacheRefresh::remove_in_place(p, path);
}

std::mutex g_rename_hook_m;   // set_rename_hook_for_tests
std::function<bool(const std::string &, const std::string &)> g_rename_hook;
bool do_rename(const std::string &from, const std::string &to) {   // a plain rename: dst is never there (swap_in)
    std::function<bool(const std::string &, const std::string &)> hook;
    {
        std::lock_guard<std::mutex> l(g_rename_hook_m);
        hook = g_rename_hook;
    }
    if (hook && hook(from, to)) { errno = EIO; return false; }   // (called unlocked: a test's hook may block one thread)
    return std::rename(from.c_str(), to.c_str()) == 0;
}

// soleChild (:372-376): an archive that is one folder holding everything gives that folder
std::string sole_child(const std::string &dir) {
    const std::vector<std::string> names = list_dir(dir);
    return names.size() == 1 && is_dir(dir + "/" + names[0]) ? dir + "/" + names[0] : dir;
}

constexpr const char *JOURNAL_IN = "in";   // downloads/<name>.placing once the new copy is in (L2 fix round 1)

// L3: one placement per name, whoever places it (the queue's worker, install_local on another thread). A claim is a key
// in g_in_flight: "unpack:<base>" for place's downloads/<base>.unpack, "swap:<name>" for swap_in's journal and <name>.old,
// lower-cased (FAT matches names in any case). A second placement of a claimed name waits for the first, so it never
// takes the first one's journal for a stop's leftovers; recover_old leaves a claimed name alone. Keys are always taken
// unpack first, then swap, so two placements cannot wait on each other. The set is made at first use and never freed:
// nothing of it runs at exit.
std::mutex g_in_flight_m;
std::set<std::string> *g_in_flight = nullptr;   // under g_in_flight_m

bool try_claim(const std::string &key) {
    std::lock_guard<std::mutex> l(g_in_flight_m);
    if (!g_in_flight) g_in_flight = new std::set<std::string>;
    return g_in_flight->insert(key).second;
}

class NameClaim {
public:
    // waits, in 50 ms steps, until key is free; stop() true ends the wait with DlError(CANCELLED)
    NameClaim(const char *kind, const std::string &name, const std::function<bool()> &stop)
        : key_(lower_ascii(kind + (":" + name))) {
        if (try_claim(key_)) return;
        log("launcher: mods: %s is being placed: waiting for it", name.c_str());
        while (!try_claim(key_)) {
            if (stop && stop()) throw DlError(ModDownloader::CANCELLED);   // (no claim: no destructor runs)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
    NameClaim(const char *kind, const std::string &name)   // one try: held() says whether it got the name
        : key_(lower_ascii(kind + (":" + name))), held_(try_claim(key_)) {}
    ~NameClaim() {
        if (!held_) return;
        std::lock_guard<std::mutex> l(g_in_flight_m);
        g_in_flight->erase(key_);
    }
    bool held() const { return held_; }
    NameClaim(const NameClaim &) = delete;
    NameClaim &operator=(const NameClaim &) = delete;

private:
    std::string key_;
    bool held_ = true;
};

}  // namespace

Kind sniff(const std::string &file) {   // :308-319
    unsigned char sig[6] = {0};
    FILE *f = std::fopen(file.c_str(), "rb");
    if (!f) return Kind::NONE;
    const size_t n = std::fread(sig, 1, sizeof sig, f);
    std::fclose(f);
    if (n < 4) return Kind::NONE;
    if (sig[0] == 'I' && sig[1] == 'R' && sig[2] == 'O' && sig[3] == 'S') return Kind::IRO;
    if (sig[0] == 'P' && sig[1] == 'K' && sig[2] == 3 && sig[3] == 4) return Kind::ZIP;
    if (sig[0] == 0x37 && sig[1] == 0x7A && sig[2] == 0xBC && sig[3] == 0xAF) return Kind::SEVENZ;
    if (sig[0] == 'R' && sig[1] == 'a' && sig[2] == 'r' && sig[3] == '!') return Kind::RAR;
    // new String(sig, ISO_8859_1).toLowerCase(): the bytes read (Java's array keeps zeros past them)
    const std::string head = lower_ascii(std::string((const char *)sig, sizeof sig));
    if (head.compare(0, 5, "<!doc") == 0 || head.compare(0, 5, "<html") == 0) return Kind::HTML;
    return Kind::OTHER;
}

// ModCatalog and the preview cache resolve catalog links through the downloader (mod_catalog.hpp)
std::string resolve_link(const std::string &link) { return ModDownloader::resolve(link).value_or(std::string()); }

std::string ModDownloader::host(const std::string &link) { return ff7l::host(link); }   // the helper above, for install_plan

ModDownloader::ModDownloader(const Paths &p) : p_(p), downloads_(p.downloads()) { make_dirs(downloads_); }

std::optional<std::string> ModDownloader::resolve(const std::string &link) {   // :53-76
    const std::string l = jtrim(link);
    const std::string lower = lower_ascii(l);
    if (starts(lower, "http://") || starts(lower, "https://")) return replace_all(l, " ", "%20");
    if (starts(lower, "iros://url/")) {
        const std::string rest = l.substr(11);
        const std::string rl = lower_ascii(rest);
        std::string u;   // scheme$host/path, or (some catalog entries) a plain scheme://host/path
        if (starts(rl, "http://") || starts(rl, "https://")) u = rest;
        else if (starts(rl, "http$") || starts(rl, "https$")) {
            const size_t d = rest.find('$');
            u = rest.substr(0, d) + "://" + rest.substr(d + 1);
        } else u = "https://" + rest;
        // catalog URLs can hold raw spaces and brackets
        return replace_all(replace_all(replace_all(replace_all(u, " ", "%20"), "[", "%5B"), "]", "%5D"), "&amp;", "&");
    }
    if (starts(lower, "iros://gdrive/")) return "https://docs.google.com/uc?id=" + l.substr(14) + "&export=download";
    return std::nullopt;   // ExternalUrl, MegaSharedFolder, ...
}

std::string ModDownloader::safe(const std::string &s) {   // :459-462
    std::string t;
    for (unsigned char c : s) t += (c < 32 || c == 127 || std::string("\\/:*?\"<>|").find((char)c) != std::string::npos) ? '_' : (char)c;
    t = jtrim(t);
    if (t.empty()) return "mod";
    if (t.size() > 80) {
        size_t n = 80;
        while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) n--;   // not in the middle of a UTF-8 sequence
        t.resize(n);
    }
    return t;
}

// String.format(Locale.US, "%.1f GB" / "%.0f MB" / "%.0f KB"): Java's Formatter rounds HALF_UP, so the halves are
// rounded in integers (printf would round them to even)
std::string ModDownloader::human(long long bytes) {   // :471-475
    if (bytes < 0) bytes = 0;
    if (bytes >= 1LL << 30) {
        const long long tenths = (bytes * 10 + (1LL << 29)) >> 30;
        return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " GB";
    }
    if (bytes >= 1LL << 20) return std::to_string((bytes + (1LL << 19)) >> 20) + " MB";
    return std::to_string((bytes + 512) >> 10) + " KB";
}

std::string ModDownloader::guess_name(const std::string &url) {   // :296-301
    const std::string path = url.substr(0, url.find_first_of("?#"));
    std::string n = path.substr(path.find_last_of('/') == std::string::npos ? 0 : path.find_last_of('/') + 1);
    std::string d;
    if (url_decode(n, d)) n = d;
    return n.empty() ? "mod" : n;
}

std::string ModDownloader::file_name(const std::string &disposition, const std::string &url) {   // :286-294
    const std::string low = lower_ascii(disposition);
    // filename\*=UTF-8''([^;]+)  (CASE_INSENSITIVE)
    for (size_t at = low.find("filename*=utf-8''"); at != std::string::npos; at = low.find("filename*=utf-8''", at + 1)) {
        const size_t v = at + 17;
        const size_t end = disposition.find(';', v);
        const std::string raw = disposition.substr(v, end == std::string::npos ? std::string::npos : end - v);
        if (raw.empty()) continue;
        std::string d;
        if (url_decode(raw, d)) return d;
        break;   // m.find() matched; the decode failed: on to the next pattern
    }
    // filename="?([^";]+)"?  (CASE_INSENSITIVE)
    for (size_t at = low.find("filename="); at != std::string::npos; at = low.find("filename=", at + 1)) {
        size_t v = at + 9;
        if (v < disposition.size() && disposition[v] == '"') v++;
        const size_t end = disposition.find_first_of("\";", v);
        const std::string g = disposition.substr(v, end == std::string::npos ? std::string::npos : end - v);
        if (!g.empty()) return jtrim(g);
    }
    return guess_name(url);
}

std::string ModDownloader::drive_confirm(const std::string &page, const std::string &page_url) {   // :268-284
    const std::string html = page.size() > MAX_PAGE ? page.substr(0, MAX_PAGE) : page;
    std::string base;
    const bool has_base = form_action(html, base);
    if (has_base) base = replace_all(base, "&amp;", "&");
    std::string q, name, value;
    bool confirm = false;
    for (size_t from = 0; next_input(html, from, name, value);) {
        if (!has_base && name != "confirm" && name != "uuid") continue;
        if (name == "confirm") confirm = true;
        q += "&" + name + "=" + value;
    }
    if (has_base) {
        const bool has_q = base.find('?') != std::string::npos;
        // the Java's q.substring(1) throws on a form with no inputs; the bare action is the useful answer there
        return base + (has_q ? "" : "?") + (has_q || q.empty() ? q : q.substr(1));
    }
    if (confirm) return page_url + q;
    std::string path;
    if (uc_href(html, path)) return "https://drive.google.com" + replace_all(path, "&amp;", "&");
    return std::string();
}

// The confirm URL comes from the page itself (its form action, or the page's own URL). A page fetched over https may
// not send the download to plain http. A departure from the Java, which follows any scheme (ModDownloader.java:204-206,
// open()): a download is never moved off TLS, as http::redirect_protocols keeps redirects on it.
std::string ModDownloader::downgrade_error(const std::string &page_url, const std::string &next) {
    if (starts(lower_ascii(page_url), "https://") && !starts(lower_ascii(next), "https://"))
        return "Google Drive offered the file without https; not downloaded";
    return std::string();
}

bool ModDownloader::part_wants_big_file(bool append, long long total) {
    return !append && (total <= 0 || needs_big_file((uint64_t)total));
}

bool ModDownloader::part_stuck_at_fat32(long long size, long long total) {
    const long long limit = (long long)big_file_limit();
    if (size < 0 || size > limit || size + FAT32_STUCK_MARGIN < limit) return false;   // not at the limit (exFAT: past it)
    return total < 0 || total > limit;   // total < 0: unknown, the size alone says it
}

std::string ModDownloader::part_path(const std::string &id) const { return downloads_ + "/" + safe(id) + ".part"; }
std::string ModDownloader::marker_path(const std::string &id) const { return downloads_ + "/" + safe(id) + ".installing"; }

void ModDownloader::discard(const std::string &id) {   // :180-183
    std::remove(part_path(id).c_str());
    std::remove(marker_path(id).c_str());
}

long long ModDownloader::sweep(const std::vector<std::string> &queued_ids) {   // :155-169
    std::vector<std::string> keep;
    for (const std::string &id : queued_ids) keep.push_back(safe(id) + ".part");
    long long freed = 0;
    for (const std::string &n : list_dir(downloads_)) {
        const bool unpack = ends(n, ".unpack");
        const bool stale = unpack || (ends(n, ".part") && std::find(keep.begin(), keep.end(), n) == keep.end());
        if (!stale) continue;
        // L3 fix round 1: an unpack folder whose placement runs (install_local beside a restore) is not a leftover
        std::optional<NameClaim> claim;
        if (unpack) claim.emplace("unpack", n.substr(0, n.size() - 7));
        if (claim && !claim->held()) {
            log("launcher: queue: %s is being unpacked: left alone", n.c_str());
            continue;
        }
        const std::string f = downloads_ + "/" + n;
        if (!unpack) freed += std::max<long long>(0, file_size(f));   // (an unpack folder is not walked here: the UI thread, at the start)
        clear_away(p_, f);
    }
    return freed;
}

bool ModDownloader::get(const std::string &url, std::string &body, std::string *err) {   // :477-491
    body.clear();
    http::Response r;
    std::string e;
    if (!http::get(url, 0, nullptr, &body, nullptr, r, &e)) {
        body.clear();
        if (err) *err = e;
        return false;
    }
    if (r.code != 200) {
        body.clear();
        if (err) *err = "HTTP " + std::to_string(r.code);
        return false;
    }
    return true;
}

std::string ModDownloader::fetch(const std::string &url0, const std::string &part, Transfer &t) {   // :188-235
    std::string url = url0, name;
    bool named = false;
    std::string tag = base_name(part);
    if (ends(tag, ".part")) tag.resize(tag.size() - 5);
    const std::string space_at = is_dir(p_.mods()) ? p_.mods() : p_.root;   // modsDir.getUsableSpace()
    for (int attempt = 0; attempt < 4; attempt++) {
        const int64_t sz = file_size(part);
        const long long have = sz > 0 ? sz : 0;
        FILE *f = nullptr;
        std::string html, refused;
        bool is_html = false, appended = false, big_failed = false;
        long long total = -1;
        const http::OnHeaders on_headers = [&](const http::Response &r, http::Sink &to, std::string *err) {
            const std::string type = lower_ascii(r.content_type);
            if (!named) { name = file_name(r.disposition, r.effective_url); named = true; }
            if (starts(type, "text/html") &&
                (url.find("drive.google.com") != std::string::npos || url.find("docs.google.com") != std::string::npos)) {
                // Google Drive's "can't scan this file for viruses" page: read it, then follow its download form
                is_html = true;
                to.file = nullptr;
                to.str = &html;
                return true;
            }
            const bool append = r.code == 206 && have > 0;
            total = r.length;
            if (total > 0 && append) total += have;
            if (total > 0) {
                const uint64_t free = free_space(space_at);
                if (free == 0) log("launcher: fetch %s: free space unknown; not checked", tag.c_str());
                else if ((long long)free < (total - (append ? have : 0)) * 2) {
                    refused = "not enough free space for " + human(total);
                    *err = refused;
                    return false;
                }
            }
            // a .part written from its start that can pass FAT32's 4 GB is a big file on the Switch; a resumed one is
            // appended to as it is (part_stuck_at_fat32 below restarts a plain one that stops at the limit)
            appended = append;
            if (part_wants_big_file(append, total)) big_failed = !create_big_file(part);
            f = std::fopen(part.c_str(), append ? "ab" : "wb");
            if (!f) {
                refused = "cannot write the download " + part + ": " + strerror(errno);
                *err = refused;
                return false;
            }
            to.file = f;
            to.str = nullptr;
            to.done = append ? have : 0;
            to.total = total;
            return true;
        };
        http::Response r;
        std::string err;
        bool started = false;
        const bool ok = http::get(url, have, http::Sink(), &t, r, &err, on_headers, &started);
        if (f) std::fclose(f);   // http::get flushed and synced it
        log("launcher: fetch %s: HTTP %ld from %lld", tag.c_str(), r.code, have);
        if (t.cancel || shutdown_requested()) throw DlError(CANCELLED);
        if (!refused.empty()) throw DlError(refused);
        // no answer to keep (a network error, a refused redirect): the Java's IOException from open()
        if (!ok && !started) throw DlError(err == "too many redirects" ? err : "download failed: " + err);
        if (r.code == 416) return named ? name : guess_name(url);   // already complete
        if (r.code != 200 && r.code != 206) throw DlError("download failed: HTTP " + std::to_string(r.code));
        if (is_html) {
            if (!ok && have > 0) {
                // a resumed GDrive download: Google answers the Range with the page (200), which curl will not take
                // as a resume. The Java reads the page and deletes the .part; here the .part goes and the page is
                // asked for again, whole
                std::remove(part.c_str());
                continue;
            }
            if (!ok) throw DlError("download failed: " + err);
            if (html.find("Quota exceeded") != std::string::npos)
                throw DlError("Google Drive: this file's download quota is used up for today; try later");
            const std::string page = r.effective_url.empty() ? url : r.effective_url;
            const std::string next = drive_confirm(html, page);
            if (next.empty()) throw DlError("Google Drive did not offer the file (permissions)");
            const std::string down = downgrade_error(page, next);
            if (!down.empty()) throw DlError(down);
            url = next;
            std::remove(part.c_str());
            continue;
        }
        const int64_t got = file_size(part);
        if (!ok && r.write_failed) {
            // a resumed .part that is a plain file stopped at FAT32's limit (one from before big files, or the Retry of
            // one): it can never grow, so it goes and the download starts again from 0, as a big file
            if (appended && part_stuck_at_fat32(got, total)) {
                log("launcher: fetch %s: the .part stopped at FAT32's 4 GB limit (%lld bytes of %lld): starting again "
                    "as a big file", tag.c_str(), (long long)got, total);
                std::remove(part.c_str());
                continue;
            }
            // the big-file create failed and the plain .part met FAT32's limit: said as such, not as a bare I/O error
            if (big_failed && (total > 0 ? needs_big_file((uint64_t)total) : part_stuck_at_fat32(got, -1)))
                throw DlError("cannot write the download past 4 GB: the SD card's FAT32 format holds no file over 4 GB, "
                              "and a larger one could not be made (" + err + ")");
        }
        // only a cut-off transfer is resumed; a write failure (a full card, FAT32's 4 GB limit) or any other error is
        // reported as itself, not as "download kept stopping"
        if (!ok && !r.cut) throw DlError(r.write_failed ? err : "download failed: " + err);
        const long long done = got > 0 ? got : 0;
        // cut off: resume. Also a 200 to a Range request: curl stops it after the headers (it will not resume onto a
        // whole body), the .part was emptied by then, so the next attempt starts from 0, as the Java's restart does
        if (total > 0 && done < total) continue;
        if (!ok) throw DlError("download failed: " + err);
        return named ? name : guess_name(url);
    }
    throw DlError("download kept stopping; try again to resume");
}

void ModDownloader::set_place_crash_for_tests(int after_step) { g_place_crash = after_step; }
void ModDownloader::set_rename_hook_for_tests(std::function<bool(const std::string &, const std::string &)> fail_if) {
    std::lock_guard<std::mutex> l(g_rename_hook_m);
    g_rename_hook = std::move(fail_if);
}

// <dst>.old is reserved for the swap below: a placed mod's name never ends in ".old" (any case); such a base gets a "_"
// (a departure from the Java, which has no .old for folders: M4b-R14). The .iro placement's dst ends in ".iro", so its
// <dst>.old, "<base>.iro.old", is reserved by the same rule.
std::string ModDownloader::reserve_old(const std::string &base) {
    return ends(lower_ascii(base), ".old") ? base + "_" : base;
}

// A stopped swap's leftovers for one mod name: <name>.old goes back when <name> is missing, else it is deleted. Only a
// name with a journal entry (downloads/<name>.placing, written before the swap's first rename) is touched, so a mod the
// player named "*.old" is never moved. false (journal and .old kept) when the rename back or the delete fails (L2: the
// journal is what lets a later settle finish it; without it the name would be refused for good, ".old is in the way").
bool ModDownloader::settle(const Paths &p, const std::string &name) {
    const std::string journal = p.downloads() + "/" + name + ".placing";
    const std::string dst = p.mods() + "/" + name, old = dst + ".old";
    // L2 fix round 1: "in" (written once the new copy went in) means .old only waits to be deleted, even with <name>
    // gone since (the player removed it): it never comes back. An empty journal is a stop between the renames.
    const bool new_was_in = read_file(journal) == JOURNAL_IN;
    if (exists(old)) {
        if (exists(dst) || new_was_in) {
            if (!clear_away(p, old)) {
                log("launcher: mods: cannot delete %s.old yet: kept for the next start", name.c_str());
                return false;
            }
            log("launcher: mods: %s.old, left by a placement that finished, is out of the way", name.c_str());
        } else if (do_rename(old, dst)) {
            log("launcher: mods: put %s.old back (a placement stopped before the new copy was in)", name.c_str());
        } else {
            log("launcher: mods: cannot put %s.old back: %s", name.c_str(), strerror(errno));
            return false;
        }
    }
    std::remove(journal.c_str());
    return true;
}

// The installed mod out of the way. A page or a picture of it can have it open for a moment on another thread, and Horizon
// does not rename an open file (busy.hpp): tried again for about two seconds.
static bool rename_when_closed(const std::string &from, const std::string &to) {
    for (int i = 0;; i++) {
        if (do_rename(from, to)) return true;
        if (i == 20 || shutdown_requested()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    log("launcher: mods: cannot move %s out of the way (%s)", from.c_str(), fs_error().c_str());
    return false;
}

// src in as dst, the one there first set aside as dst.old (placeIro :362-370; M4b-R14 for a folder: the Java deletes the
// old tree first, which leaves a window with no mod). The journal downloads/<name>.placing exists from before the first
// rename until dst.old is gone (a folder: moved into the mod cache, clear_away): a stop between the steps leaves both, which recover_old settles at the next start (or the
// next placement of the same name, here). No toggle: only what a stop leaves behind changes (design §4's anti-goal).
std::string ModDownloader::swap_in(const std::string &src, const std::string &dst, const char *move_failed) {
    make_dirs(p_.mods());
    const std::string name = base_name(dst), old = dst + ".old", journal = downloads_ + "/" + name + ".placing";
    const std::string cannot_replace = "cannot replace " + name;
    const NameClaim claim("swap", name, nullptr);   // L3: after another placement of this name, never beside it
    const std::lock_guard<std::mutex> closed(overlay_mutex());   // no load of the mods has the archive open
    if (is_file(journal) && !settle(p_, name)) throw DlError(cannot_replace);   // an earlier stop's, not settled yet
    if (exists(old)) throw DlError(cannot_replace + ": " + name + ".old is in the way");   // not ours: left alone
    if (!write_atomic(journal, "", nullptr)) throw DlError(cannot_replace);
    const bool had = exists(dst);
    if (is_file(dst)) ff7_mods_rescue_archive(dst.c_str(), p_.root.c_str());   // while its own saves can still be told from progress
    if (had && !rename_when_closed(dst, old)) {
        std::remove(journal.c_str());
        throw DlError(cannot_replace);
    }
    crash_point(1);
    if (!do_rename(src, dst)) {
        // the old one back; if even that fails, it stays as .old with the journal, for recover_old
        if (had && !do_rename(old, dst)) throw DlError(cannot_replace);
        std::remove(journal.c_str());
        throw DlError(move_failed);
    }
    crash_point(5);
    // L2 fix round 1: the journal says the new copy is in, for a settle after a failed .old delete (if this write
    // fails, uninstall still clears the .old and the journal: a remove never brings the old copy back)
    if (!write_atomic(journal, JOURNAL_IN, nullptr))
        log("launcher: mods: %s: cannot mark the placement journal (the new copy is in)", name.c_str());
    crash_point(2);
    // L2: the new copy is in; a .old that cannot be deleted now keeps its journal, for recover_old (or the next placement
    // of this name) to finish
    const bool gone = clear_away(p_, old);
    crash_point(3);
    if (!gone) log("launcher: mods: cannot delete %s.old yet: kept for the next start", name.c_str());
    else std::remove(journal.c_str());
    crash_point(4);
    return name;
}

std::string ModDownloader::place_iro(const std::string &src, const std::string &base) {   // :362-370
    return swap_in(src, p_.mods() + "/" + reserve_old(base) + ".iro", "cannot move the mod into the mod folder");
}

void ModDownloader::recover_old(const Paths &p) {   // M4b-R14, through the journal
    for (const std::string &n : list_dir(p.downloads())) {
        if (!ends(n, ".placing") || n.size() <= 8) continue;
        const std::string name = n.substr(0, n.size() - 8);
        const NameClaim claim("swap", name);
        if (!claim.held()) {   // L3: a placement's own journal, in flight: not a stop's leftovers
            log("launcher: mods: %s is being placed: left alone", name.c_str());
            continue;
        }
        settle(p, name);
    }
}

std::string ModDownloader::target(const std::string &root, const std::string &entry) {   // :372-376
    // new File(root, name).getCanonicalPath() must stay under root: ".." may not climb out, and the entry may not name
    // root itself. Refused as well (departures; no mod archive needs them): an absolute entry (Java would read it under
    // root), a ':' (a device on Horizon, "sdmc:") and a NUL (the C path would end there).
    std::string name = entry;
    for (char &c : name) if (c == '\\') c = '/';
    std::vector<std::string> parts;
    bool bad = (!name.empty() && name[0] == '/') || name.find(':') != std::string::npos || name.find('\0') != std::string::npos;
    for (size_t at = 0; !bad && at <= name.size();) {
        size_t slash = name.find('/', at);
        if (slash == std::string::npos) slash = name.size();
        const std::string c = name.substr(at, slash - at);
        if (c == "..") {
            if (parts.empty()) bad = true;
            else parts.pop_back();
        } else if (!c.empty() && c != ".") {
            parts.push_back(c);
        }
        at = slash + 1;
    }
    if (bad || parts.empty()) throw DlError("bad path in archive: " + entry);
    std::string out = root;
    for (const std::string &c : parts) out += "/" + c;
    return out;
}

// un7z (:410-434): ff7_un7z on this thread, with the Java's poller beside it: progress once a second ("Installing"), and
// here also the stop flags (t.cancel, shutdown_requested()) passed on to ff7_un7z_cancel every 50 ms (M4b-R25).
// One unpack at a time: un7z's cancel flag and progress are process-wide (un7z.h), so a second unpack (install_local
// while the queue's worker unpacks) waits here, in 50 ms steps, and its own stop flags end the wait with CANCELLED. The
// lock is held until the poller has been joined, so no poller can reach another unpack's ff7_un7z_cancel.
void ModDownloader::un7z(const std::string &archive, const std::string &into, Transfer &t) {
    static std::timed_mutex one_at_a_time;
    std::unique_lock<std::timed_mutex> lock(one_at_a_time, std::defer_lock);
    while (!lock.try_lock_for(std::chrono::milliseconds(50)))
        if (t.cancel || shutdown_requested()) throw DlError(CANCELLED);
    g_un7z_block = 0;   // L8: this unpack's blocks only
    std::atomic<bool> running{true};
    std::thread poll([&] {
        for (int tick = 1; running.load(); tick++) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            if (t.cancel || shutdown_requested()) ff7_un7z_cancel();
            if (tick % 20 == 0) {
                unsigned long long done = 0, total = 0;
                ff7_un7z_progress(&done, &total);
                if (total > 0) t.update("Installing", (long long)done, (long long)total);
            }
        }
    });
    char err[512];
    const int rc = ff7_un7z(archive.c_str(), into.c_str(), err, sizeof err);
    running = false;
    poll.join();
    // the heap again, at the end (Q-M4b-4), with the block it ended at
    if (g_un7z_block == 0) log("launcher: un7z: ended before any block");
    else log("launcher: un7z: ended at block %u of %u: dictionary %llu MB", g_un7z_block.load(), g_un7z_blocks.load(),
             g_un7z_dict.load() >> 20);
#ifdef __SWITCH__
    nx_heap_log_usage();
#endif
    if (rc != 0) throw DlError(err);
}

std::string ModDownloader::place(const std::string &part, const std::string &server_name, const std::string &base_name_,
                                 Transfer &t) {   // :306-344
    const std::string base = reserve_old(safe(base_name_));
    const Kind kind = sniff(part);
    switch (kind) {
    case Kind::NONE: throw DlError("empty download");
    case Kind::IRO: return place_iro(part, base);
    case Kind::RAR: throw DlError(server_name + ": RAR archives are not supported yet");
    case Kind::HTML: throw DlError("the download link gave a web page, not the mod");
    case Kind::OTHER: throw DlError(server_name + ": not an .iro, .zip or .7z file");
    case Kind::ZIP:
    case Kind::SEVENZ: break;
    }
    // L3: one unpack per base name (the second would delete the first one's folder)
    const NameClaim claim("unpack", base, [&] { return t.cancel || shutdown_requested(); });
    const std::string tmp = downloads_ + "/" + base + ".unpack";
    clear_away(p_, tmp);
    make_dirs(tmp);
    try {
        if (kind == Kind::ZIP) {
            std::string err;
            if (!unzip_to(part, tmp, &t, &err)) throw DlError(err);
        } else {
            un7z(part, tmp, t);
        }
    } catch (const DlError &) {
        clear_away(p_, tmp);   // a half-unpacked mod can be gigabytes
        if (t.cancel || shutdown_requested()) throw DlError(CANCELLED);
        throw;
    }
    std::string result;
    const std::string iro = find_file(tmp, [](const std::string &n) { return ends(n, ".iro"); });   // findFirst (:436-442)
    if (!iro.empty()) {
        result = place_iro(iro, base);
    } else {
        const std::string mod_xml = find_file(tmp, [](const std::string &n) { return n == "mod.xml"; });   // :444-450
        const std::string root = !mod_xml.empty() ? mod_xml.substr(0, mod_xml.find_last_of('/')) : sole_child(tmp);
        result = swap_in(root, p_.mods() + "/" + base, "cannot move the mod folder into place");
    }
    clear_away(p_, tmp);
    return result;
}

std::string ModDownloader::install_local(const std::string &file) {   // :350-360
    std::string base = base_name(file);
    const std::string low = lower_ascii(base);
    for (const char *x : {".iro", ".zip", ".7z", ".rar"})   // replaceFirst("(?i)\\.(iro|zip|7z|rar)$", "")
        if (ends(low, x)) { base.resize(base.size() - strlen(x)); break; }
    // Nexus Mods names files "<name>-<mod id>-<version>-<upload time>": keep the name. replaceFirst("(-\\d+){3,}$", "")
    size_t cut = base.size();
    int groups = 0;
    for (size_t i = base.size(); i > 0;) {
        size_t j = i;
        while (j > 0 && base[j - 1] >= '0' && base[j - 1] <= '9') j--;
        if (j == i || j == 0 || base[j - 1] != '-') break;
        i = j - 1;
        groups++;
        if (groups >= 3) cut = i;
    }
    if (cut > 0) base.resize(cut);   // if (!plain.isEmpty()) base = plain
    Transfer t;
    try {
        const std::string r = place(file, base_name(file), base, t);
        std::remove(file.c_str());
        return r;
    } catch (...) {
        std::remove(file.c_str());
        throw;
    }
}

ModDownloader::Result ModDownloader::install(const std::string &id, const std::string &base,
                                             const std::vector<std::string> &links, long long expected_size,
                                             Transfer &t) {   // :100-134
    Result r;
    const uint64_t free = free_space(is_dir(p_.mods()) ? p_.mods() : p_.root);
    if (expected_size > 0 && free == 0) log("launcher: install %s: free space unknown; not checked", base.c_str());
    else if (expected_size > 0 && (long long)free < expected_size * 2 + (64LL << 20)) {
        r.error = "Not enough free space: needs about " + human(expected_size * 2) + ", " + human((long long)free) + " free";
        return r;
    }
    std::string last = "no usable download link";
    for (const std::string &link : links) {
        const std::optional<std::string> url = resolve(link);
        if (!url) { last = "this mod's download needs a browser (" + host(link) + ")"; continue; }
        const std::string part = part_path(id), marker = marker_path(id);
        try {
            const std::string name = fetch(*url, part, t);
            t.update("Installing", 0, 0);
            // left behind only if the launcher dies while unpacking (DownloadQueue::restore)
            write_atomic(marker, "", nullptr);
            r.file = place(part, name, base, t);
            std::remove(part.c_str());
            std::remove(marker.c_str());
            return r;
        } catch (const std::exception &e) {
            std::remove(marker.c_str());
            // Pause keeps the partial download (it resumes with a Range request); Cancel deletes it. An exit
            // (shutdown_requested) is a pause: the queue carries on from the .part at the next start.
            if (t.cancel || shutdown_requested()) {
                const bool keep = t.pausing || shutdown_requested();
                if (!keep) std::remove(part.c_str());
                r.error = keep ? PAUSED : CANCELLED;
                return r;
            }
            log("launcher: install %s: %s", base.c_str(), e.what());
            last = e.what();
        }
    }
    r.error = last;
    return r;
}

}  // namespace ff7l
