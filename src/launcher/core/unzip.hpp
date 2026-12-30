// unzip.hpp: the launcher's zip reader (minizip: PL1's libminizip.a on the Switch, zlib 1.3.1's contrib/minizip on the
// Mac). zip_read_entries is the one minizip read loop: ModDownloader's unzip (unzip_to) and PsxSaves' (Task 9) both call
// it.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ff7l {

struct Transfer;

struct ZipEntry {
    std::string path;   // as stored, with '\\' read as '/'
    bool dir = false;   // the name ends in '/'
    uint64_t size = 0;  // unpacked
};
// read(buf, n): the next bytes of the entry `cb` was given; 0 at its end, < 0 on a damaged entry
using ZipRead = std::function<long(void *, size_t)>;
using ZipVisit = std::function<bool(const ZipEntry &, const ZipRead &read)>;

// Calls `cb` for each entry in order. Inside `cb`, `read` streams that entry's bytes (an entry read to its end has its
// CRC checked: a mismatch is an error). `cb` returns false to stop. true when every entry was visited; false on an
// archive error (*err says what) or when `cb` stopped it (*err untouched: `cb` says why).
bool zip_read_entries(const std::string &path, const ZipVisit &cb, std::string *err);
// The same over a zip held in memory.
bool zip_read_entries(const std::vector<uint8_t> &bytes, const ZipVisit &cb, std::string *err);

// Unpacks the zip into outdir (ModDownloader.java:383-399 unzip): every entry's path goes through ModDownloader::target
// ("bad path in archive: <name>"). Refused before the first file is written when they would not fit. t->cancel or shutdown_requested() stops it between reads with "cancelled". What was
// unpacked stays: the caller deletes outdir.
bool unzip_to(const std::string &zip, const std::string &outdir, Transfer *t, std::string *err);

}  // namespace ff7l
