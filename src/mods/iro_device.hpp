// iro_device.hpp - a mod archive's stored entries as files, read from the .iro in place: "iro:/<folder>/<entry>", with
// folder the mod's name in the mod cache. On the consoles this is a newlib device of its own beside "sdmc:", so fopen,
// open, std::ifstream and stat all take such a path. Small files cost several times less this way than as files of
// their own on the card: no search of a big folder, and one request instead of several.
// Read-only. Compressed entries are not served; the mod overlay unpacks those into the mod cache.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include "iro.hpp"
#if !defined(_WIN32)
#include <sys/stat.h>
#include <sys/types.h>
#endif

namespace ff7mods {

constexpr char kIroPrefix[] = "iro:/";

// The longest path served, with its NUL: a save state holds an open file's path in 512 bytes (ff7_savestate.c), the
// smallest buffer such a path goes through.
constexpr size_t kIroPathMax = 512;

// Before the game's threads start (ff7_mods_load). mtime: the archive's, as stat'ed at load; a file's own time is that
// less its place in the archive's list, in seconds, so no two entries of an archive have the same. False: not served, the
// caller extracts (no device, the archive cannot be opened again, a folder name already added or not a single name).
// Entries left out, which iro_device_path answers "" for: compressed ones, those past the end of a cut archive, those
// below a folder "save" (the game writes there), and names that are no plain path ("..", ':', an empty part).
bool iro_device_add(const std::string &folder, const IroArchive &a, int64_t mtime);
// A new ff7_mods_load: every archive is forgotten. Files still open stay readable; their archive closes with the last.
void iro_device_clear();
// The device exists and is registered (the first call on a console registers it). False on the PC and the Mac unless a
// test turned it on.
bool iro_device_ready();
// "iro:/<folder>/<entry with '/'>" for a stored entry of an added archive, "" when it cannot be served. Any case,
// either slash, as IroArchive::find.
std::string iro_device_path(const std::string &folder, const std::string &entry);

// Since the start; iro_device_clear does not reset them. reads: requests to the card. ns: the time in them, added up
// over the threads.
struct IroDeviceStats { uint64_t opens = 0, reads = 0, bytes = 0, ns = 0; };
IroDeviceStats iro_device_stats();

#if !defined(_WIN32)
// The device's operations; its newlib table only wraps them (*err is an errno value, set only on a failure). Two
// threads that use one IroFile at once wait for each other (each call is whole; which goes first is not said); two
// IroFiles of one archive, or of one entry, are independent: neither waits for the other's read of the card.
struct IroFile;
IroFile *iro_file_open(const char *path, int flags, int *err);          // null: EROFS, ENOENT, ENAMETOOLONG, ENOMEM
ssize_t iro_file_read(IroFile *f, void *buf, size_t n, int *err);       // 0 at the end; -1: EIO, ENOMEM
int64_t iro_file_seek(IroFile *f, int64_t off, int whence, int *err);   // the new position; -1: EINVAL, EOVERFLOW
void iro_file_stat(const IroFile *f, struct stat *st);
void iro_file_close(IroFile *f);
int iro_path_stat(const char *path, struct stat *st, int *err);         // from memory, no card access; -1: as open

#if !defined(__SWITCH__)
// Tests: the device on or off without newlib. before_read (may be null) is called before each request to the card with
// its place in the archive, its buffer and its length; what it returns, if not 0, is the errno the request fails with.
// Also before an archive is opened, with a null buffer: not 0, it cannot be.
void iro_device_test(bool on, int (*before_read)(uint64_t off, void *buf, size_t n) = nullptr);
#endif
#endif

}  // namespace ff7mods
