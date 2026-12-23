// mod_downloader.hpp: ModDownloader.java's network half (ModDownloader.java:53-300, 459-490): a catalog mod's links
// resolved and fetched into downloads/<id>.part over curl (http.hpp), resuming with Range, through Google Drive's
// virus-scan page, checked against the free space; then placed into mods/ (ModDownloader.java:306-378): an .iro as it
// is, a .zip through minizip (unzip.hpp), a .7z through un7z (un7z.h), each through a <name>.old swap (M4b-R14).
#pragma once
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "http.hpp"
#include "paths.hpp"

namespace ff7l {

struct DlError : std::runtime_error { using std::runtime_error::runtime_error; };   // the Java's IOException

// What a download is, from its first bytes (ModDownloader.java:308-319). NONE: fewer than 4 bytes (or unreadable).
enum class Kind { NONE, IRO, ZIP, SEVENZ, RAR, HTML, OTHER };
Kind sniff(const std::string &file);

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
    // The download into mods/ (unpacking archives through downloads/<base>.unpack) (:306-344). Returns the mod's name
    // there; throws DlError (CANCELLED when t.cancel or shutdown_requested() stopped the unpack). The old copy of a folder
    // mod and the unpack folder are only moved into the mod cache here (CacheRefresh::set_aside): the caller, or the next
    // Play, deletes them (CacheRefresh::remove_set_aside).
    std::string place(const std::string &part, const std::string &server_name, const std::string &base, Transfer &t);
    // src renamed to mods/<base>.iro, the one there first set aside as <base>.iro.old until it is in (:362-370)
    std::string place_iro(const std::string &src, const std::string &base);
    // A mod file the player picked (:350-360): the name without .iro/.zip/.7z/.rar and Nexus Mods' "-<id>-<version>-<time>"
    // tail ((-\d+){3,}$) is the base. The file is deleted afterwards, placed or not.
    std::string install_local(const std::string &file);
    // root/entry, entry's '\' read as '/'; throws "bad path in archive: <entry>" when it is absolute or leaves root
    // (:372-376)
    static std::string target(const std::string &root, const std::string &entry);
    // At start (M4b-R14): for each placement journal left in downloads/ (<name>.placing), mods/<name>.old is renamed back
    // when mods/<name> is missing, else deleted (a folder: moved into the mod cache, as place). A mod named "*.old" with no journal is not touched.
    static void recover_old(const Paths &p);
    // A placed mod's name never ends in ".old": such a base gets "_" appended (.old is the swap's)
    static std::string reserve_old(const std::string &base);
    // tests: place_iro and place's folder swap stop (throw) after step 1 (the old one renamed .old), 5 (the new one in),
    // 2 (the journal says so), 3 (.old gone, or moved into the mod cache) or 4 (the journal gone); 0 = off
    static void set_place_crash_for_tests(int after_step);
    // tests: the swap's renames fail (as Horizon's would) when fail_if(from, to) is true; null = off
    static void set_rename_hook_for_tests(std::function<bool(const std::string &, const std::string &)> fail_if);
    static std::optional<std::string> resolve(const std::string &link);   // :53-76; nullopt: needs a browser
    static std::string host(const std::string &link);   // :464-469: what the "needs a browser" message names
    static bool get(const std::string &url, std::string &body, std::string *err);   // :477 (200 only); ModCatalog's Fetcher
    static std::string drive_confirm(const std::string &html, const std::string &page_url);   // :268-284; "" = none
    // "" when a confirm URL may be followed from that page; else why not (an https page never leads to plain http)
    static std::string downgrade_error(const std::string &page_url, const std::string &next);
    static std::string file_name(const std::string &disposition, const std::string &url);     // :286-294
    static std::string guess_name(const std::string &url);                                    // :296-301
    static std::string safe(const std::string &s);                                            // :459
    static std::string human(long long bytes);                                                // :471
    // FAT32 fix: a .part written from its start (not append) is made a big file (create_big_file) when its length is
    // unknown (total <= 0) or past FAT32's limit (needs_big_file); a resumed one never is
    static bool part_wants_big_file(bool append, long long total);
    // A .part whose write failed within FAT32_STUCK_MARGIN under FAT32's limit (and not past it: a plain exFAT file can
    // be), for a download past that limit (total < 0: unknown, the size alone decides): a plain file that can never grow.
    // fetch restarts a resumed one from 0 as a big file. (The FS service shows a big file as a plain one: its size is
    // the only cheap tell.)
    static constexpr long long FAT32_STUCK_MARGIN = 16LL << 20;
    static bool part_stuck_at_fat32(long long size, long long total);
    std::string part_path(const std::string &id) const;     // downloads/<safe(id)>.part
    std::string marker_path(const std::string &id) const;   // downloads/<safe(id)>.installing (:150)
    // At start-up, before any download: the .part of ids not queued are deleted, *.unpack folders moved into the mod cache
    // (as place) (:155). Returns the bytes freed by the former.
    long long sweep(const std::vector<std::string> &queued_ids);
    void discard(const std::string &id);   // :180

private:
    Paths p_;
    std::string downloads_;
    std::string swap_in(const std::string &src, const std::string &dst, const char *move_failed);
    static bool settle(const Paths &p, const std::string &name);
    void un7z(const std::string &archive, const std::string &into, Transfer &t);
};

}  // namespace ff7l
