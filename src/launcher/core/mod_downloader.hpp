// mod_downloader.hpp: ModDownloader.java's network half (ModDownloader.java:53-300, 459-490): a catalog mod's links
// resolved and fetched into downloads/<id>.part over curl (http.hpp), resuming with Range, through Google Drive's
// virus-scan page, checked against the free space. `place` (the unpack into mods/) is Task 8's.
#pragma once
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "http.hpp"
#include "paths.hpp"

namespace ff7l {

struct DlError : std::runtime_error { using std::runtime_error::runtime_error; };   // the Java's IOException

class ModDownloader {
public:
    static constexpr const char *CANCELLED = "cancelled", *PAUSED = "paused";   // :43
    explicit ModDownloader(const Paths &p);   // makes downloads/
    struct Result { std::string file, error; };   // error "" = installed as file
    // The first link that works, installed as `base` (no extension) (:100-134). t.cancel stops it: CANCELLED, the .part
    // deleted; with t.pausing (or at exit, shutdown_requested()) PAUSED, the .part kept for a Range resume.
    Result install(const std::string &id, const std::string &base, const std::vector<std::string> &links,
                   long long expected_size, Transfer &t);
    // url into the file `part`, resuming what is there (:188-235). Returns the server's file name; throws DlError.
    std::string fetch(const std::string &url, const std::string &part, Transfer &t);
    // The download into mods/ (unpacking archives) (:306-344). Returns the mod's name there; throws DlError. Task 8.
    std::string place(const std::string &part, const std::string &server_name, const std::string &base, Transfer &t);
    static std::optional<std::string> resolve(const std::string &link);   // :53-76; nullopt: needs a browser
    static bool get(const std::string &url, std::string &body, std::string *err);   // :477 (200 only); ModCatalog's Fetcher
    static std::string drive_confirm(const std::string &html, const std::string &page_url);   // :268-284; "" = none
    // "" when a confirm URL may be followed from that page; else why not (an https page never leads to plain http)
    static std::string downgrade_error(const std::string &page_url, const std::string &next);
    static std::string file_name(const std::string &disposition, const std::string &url);     // :286-294
    static std::string guess_name(const std::string &url);                                    // :296-301
    static std::string safe(const std::string &s);                                            // :459
    static std::string human(long long bytes);                                                // :471
    std::string part_path(const std::string &id) const;     // downloads/<safe(id)>.part
    std::string marker_path(const std::string &id) const;   // downloads/<safe(id)>.installing (:150)
    // At start-up, before any download: *.unpack folders and the .part of ids not queued are deleted (:155). Returns the
    // bytes freed.
    long long sweep(const std::vector<std::string> &queued_ids);
    void discard(const std::string &id);   // :180

private:
    Paths p_;
    std::string downloads_;
};

}  // namespace ff7l
