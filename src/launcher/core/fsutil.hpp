// fsutil.hpp: the launcher's file helpers. Every file the launcher writes goes through write_atomic (M4b-R19).
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ff7mods { class PaceGate; }   // src/mods/pace_gate.hpp

namespace ff7l {
// <path>.part, fsync, then ff7_rename_replace (Horizon's rename never replaces). Parent folders are made.
bool write_atomic(const std::string &path, std::string_view data, std::string *err);
// rename that replaces an existing target (ff7_rename_replace), for the .bad and .old moves
bool rename_replace(const std::string &from, const std::string &to);
// rename(2) and nothing else, for a player's save: never an unlink of what is at `to`. Horizon's refuses a taken name; the
// Mac's replaces, so the caller looks first. false: errno
bool rename_plain(const std::string &from, const std::string &to);
// tmp in place of path, the old path kept as bak (put back if tmp cannot go in): the target is never lost for a moment
// (ff7_replace_keep_bak). false leaves the old file at path, or at bak when even the put-back failed.
bool replace_keep_bak(const std::string &tmp, const std::string &path, const std::string &bak);
// Why the last file operation on this thread failed: errno's text and, on the Switch, the file system's own result (0xe02: open)
std::string fs_error();
std::string read_file(const std::string &path, bool *ok = nullptr);
bool make_dirs(const std::string &dir);
bool remove_tree(const std::string &path);   // file or folder, paced (pace_gate.hpp); true when gone
bool is_file(const std::string &);
bool is_dir(const std::string &);
std::vector<std::string> list_dir(const std::string &dir);   // names, sorted, no "." / ".."
// A folder's entries with their type and size, in the listing's order, no "." / "..". For a walk of folders with thousands
// of files: on the Switch both come from the listing itself, with no lookup per file (a lookup makes the console's file
// system service walk the folder again; thousands with no gap froze the console). Elsewhere: one lstat each. gate (may be
// null): each request to the file system is one of its operations. each returns false: no more (Stopped). Failed: the
// folder could not be opened, or not read to its end.
struct DirEntry {
    std::string name;
    char type;       // 'd' a folder, 'f' a file, 0 something else (a link: never followed)
    uint64_t size;   // a file's, whole (a "big file" of over 4 GB too)
};
enum class Listed { Whole, Stopped, Failed };
using EachEntry = std::function<bool(const DirEntry &)>;
// A Failed one logs a line, at most one every 10 s (a failing card has thousands of folders); _quiet: the caller says it.
Listed list_entries(const std::string &dir, ff7mods::PaceGate *gate, const EachEntry &each);
Listed list_entries_quiet(const std::string &dir, ff7mods::PaceGate *gate, const EachEntry &each);
std::vector<DirEntry> sorted_entries(const std::string &dir, ff7mods::PaceGate *gate);   // all of them, by name
// The first file below dir whose lower-case name says yes, by name, a folder's files before its subfolders; "" when none.
// Paced, at the background file priority (an unpacked mod can be tens of thousands of files).
std::string find_file(const std::string &dir, const std::function<bool(const std::string &lower_name)> &yes);
// tests: called in place of the platform's listing (null restores it)
void set_dir_lister_for_tests(std::function<Listed(const std::string &dir, const EachEntry &each)> f);
int64_t mtime_ms(const std::string &path);   // -1 when absent (whole seconds: the SD card's resolution)
int64_t file_size(const std::string &path);  // -1 when absent
uint64_t free_space(const std::string &path);   // M4b-R24; 0 when unknown
void set_free_space_for_tests(std::function<uint64_t(const std::string &)> f);   // null restores the real one
// FAT32's largest file is 4 GB - 1 byte; a mod can be bigger (Echo-S). On the Switch, a file that can pass that limit is
// made a concatenation file ("big file": a folder with the archive bit whose numbered parts the FS service presents as
// one file, as games over 4 GB lie on FAT32 cards) before it is first opened for writing.
// For a file about to be written from its start: on the Switch, a file at path is deleted (the caller's open would have
// emptied it) and path made an empty big file (fsdevCreateFile with FsCreateOption_BigFile: fsdev's own path translation
// and session; exFAT as well), which the caller then opens ("wb", O_TRUNC) and writes as usual. A failed create logs one
// line, the first time in the process, with its rc, and returns false: the caller's open then makes a plain file, as
// before. Elsewhere (the Mac) nothing is done (false). Never called for a resumed .part: an ordinary one stays ordinary.
bool create_big_file(const std::string &path);
// a file of `size` bytes cannot be a plain file on FAT32 (size > 4 GB - 1; tests: set_big_file_limit_for_tests)
bool needs_big_file(uint64_t size);
uint64_t big_file_limit();   // 4 GB - 1 (tests: set_big_file_limit_for_tests)
// tests: called in place of the platform's create (null restores it); sizes over `bytes` need a big file (0 restores
// FAT32's 4 GB - 1)
void set_big_file_hook_for_tests(std::function<bool(const std::string &)> f);
void set_big_file_limit_for_tests(uint64_t bytes);
std::string lower_ascii(std::string s);
std::string jtrim(const std::string &s);          // Java's String.trim(): every char <= ' '
bool jparse_int(const std::string &s, int *out);   // Integer.parseInt: sign, digits, fits an int
}  // namespace ff7l
