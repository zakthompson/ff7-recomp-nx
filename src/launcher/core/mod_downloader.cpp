// mod_downloader.cpp: ModDownloader.java's network half, line for line where it matters (ModDownloader.java:53-300,
// 459-490). The Java's regular expressions are hand-written matchers here (the HTML is remote: no backtracking engine
// on a small worker stack); each keeps its pattern in a comment.
#include "mod_downloader.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <vector>

#include "cancel.hpp"
#include "fsutil.hpp"
#include "log.hpp"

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

}  // namespace

// ModCatalog and the preview cache resolve catalog links through the downloader (mod_catalog.hpp)
std::string resolve_link(const std::string &link) { return ModDownloader::resolve(link).value_or(std::string()); }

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
        const bool stale = ends(n, ".unpack") ||
                           (ends(n, ".part") && std::find(keep.begin(), keep.end(), n) == keep.end());
        if (!stale) continue;
        const std::string f = downloads_ + "/" + n;
        freed += (long long)tree_bytes(f);
        remove_tree(f);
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
        bool is_html = false;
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
        // only a cut-off transfer is resumed; a write failure (a full card, FAT32's 4 GB limit) or any other error is
        // reported as itself, not as "download kept stopping"
        if (!ok && !r.cut) throw DlError(r.write_failed ? err : "download failed: " + err);
        const int64_t got = file_size(part);
        const long long done = got > 0 ? got : 0;
        // cut off: resume. Also a 200 to a Range request: curl stops it after the headers (it will not resume onto a
        // whole body), the .part was emptied by then, so the next attempt starts from 0, as the Java's restart does
        if (total > 0 && done < total) continue;
        if (!ok) throw DlError("download failed: " + err);
        return named ? name : guess_name(url);
    }
    throw DlError("download kept stopping; try again to resume");
}

std::string ModDownloader::place(const std::string &, const std::string &, const std::string &, Transfer &) {
    throw DlError("unpacking comes in Task 8");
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
