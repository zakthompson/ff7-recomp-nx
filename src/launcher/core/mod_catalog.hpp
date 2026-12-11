// mod_catalog.hpp: 7th Heaven's mod catalogs in the launcher (ModCatalog.java): subscriptions, the merged list of catalog
// mods, and which of them are installed at which version ("update available"). Catalogs are cached in catalogs/ and
// re-fetched after a day or on request; the network is the Fetcher seam (Task 7's ModDownloader::get).
//
// Threading: refresh() may run on a pool thread (it fetches, then rebuilds). rebuild() and every read of mods, subs or a
// CatalogMod * (by_id, search, latest, installed, updates, view()) belong to one thread, the main thread: rebuild() replaces
// `mods`, so every CatalogMod * taken before it dangles afterwards. Call refresh() off-thread only when nothing else touches
// the catalog until it returns, then re-read.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "catalog_mod.hpp"
#include "paths.hpp"

namespace ff7l {

// Gets a URL (already resolved) into body. false + *err on failure.
using Fetcher = std::function<bool(const std::string &url, std::string &body, std::string *err)>;

// ModDownloader::resolve (ModDownloader.java:53-76) as a string: an iros://Url/..., iros://GDrive/... or http(s) link as a
// downloadable URL; "" when it is none of those (ExternalUrl, MegaSharedFolder, ...). Defined in mod_downloader.cpp.
std::string resolve_link(const std::string &link);

struct Subscription {   // ModCatalog.java:46-51
    std::string name, url;
    long long last_check = 0;   // ms
    std::string error;          // the last refresh's problem; "" = none
    int count = 0;              // mods in it
};
struct Installed { std::string file, version, name; };   // catalog_installed.json's {id:{file,version,name}}

class ModCatalog {
public:
    static const std::vector<Subscription> &defaults();      // :36-39 Qhimm Catalog, Sega Catalog
    static const std::vector<std::string> &categories();     // :41-44 (14)
    ModCatalog(const Paths &p, Fetcher fetch);
    std::vector<Subscription> subs;
    std::vector<CatalogMod> mods;   // merged, sorted by name

    void load_subs();                                        // defaults always re-added at their built-in address
    bool save_subs(std::string *err);                        // catalogs/subscriptions.json
    std::string add_subscription(const std::string &url, const std::string &name);   // "" = added (:132)
    bool remove_subscription(const std::string &url);       // false for a default or an unknown link; deletes its cache
    // Re-fetch catalogs older than a day (or all, if forced), then rebuild. "name: error" lines joined by \n, "" = none.
    std::string refresh(bool force, long long now_ms);       // :160-184
    void rebuild();                                          // :187-209 (cached catalogs, no network)
    static bool parse(const std::string &xml, const std::string &catalog, std::vector<CatalogMod> &out, std::string *err);   // :211-246
    const CatalogMod *by_id(const std::string &id) const;    // case-insensitive
    void load_installed();
    bool save_installed(std::string *err);                   // mods/catalog_installed.json
    void mark_installed(const CatalogMod &m, const std::string &file);   // :282
    void forget(const std::string &file);                    // drops the entry installed as that library file
    void prune(const std::vector<std::string> &files);       // :299 keeps entries whose file is in `files` (the library's)
    const Installed *installed_of(const CatalogMod &m) const;
    const Installed *installed_entry_by_file(const std::string &file) const;   // ModCatalog.installedByFile
    // The catalog mod installed as that library file. The Java goes installedByFile(file).id -> byId(id); this is the same:
    // null when the file is not from a catalog or its mod has left every catalog.
    const CatalogMod *installed_by_file(const std::string &file) const;
    bool update_available(const CatalogMod &m) const;        // :320
    std::vector<const CatalogMod *> updates() const;
    // every word in name, author, category, tags or description (M4b-R26); category "" = any
    std::vector<const CatalogMod *> search(const std::string &query, const std::string &category) const;   // :343-355
    std::vector<const CatalogMod *> latest() const;          // newest release first, undated last (:338)
    std::vector<const CatalogMod *> installed() const;       // the Java's search(installedOnly), no query
    // Mods per category: the ones in categories() first (in its order, present ones only), then any other category by
    // name; a mod with no category counts under "". The counts add up to mods.size().
    std::vector<std::pair<std::string, int>> category_counts() const;
    CatalogView view() const;
    static std::string date_key(const std::string &d);       // :332
    static std::string cache_name(const std::string &sub);   // :359
    static double number(const std::string &s);              // :367

private:
    Paths p_;
    Fetcher fetch_;
    struct Entry { std::string id; Installed in; };   // id as written; matched case-insensitively (the Java's LinkedHashMap)
    std::vector<Entry> inst_;
    std::string subs_path() const;
    std::string installed_path() const;
    std::string cache_path(const Subscription &s) const;
    int inst_index(const std::string &id) const;
};

struct Rgba { int w = 0, h = 0; std::vector<uint8_t> px; };

// Preview pictures (LauncherActivity.java:1567-1593), cached under catalogs/previews/.
class PreviewCache {
public:
    PreviewCache(const Paths &p, Fetcher fetch);
    std::string file_for(const std::string &url) const;      // catalogs/previews/<hex Java hashCode>.img
    bool fetch(const std::string &url, std::string *err);    // when absent; resolves the link as the Java does
    static bool decode(const std::string &file, int max_w, Rgba &out);   // halve until w/s <= max_w (:1585); 1600 in the UI
    // decode() of a picture already read (a mod option's preview, read_mod_file)
    static bool decode_bytes(const std::string &data, int max_w, Rgba &out);
    static std::string java_hash_hex(const std::string &s);

private:
    Paths p_;
    Fetcher fetch_;
};

}  // namespace ff7l
