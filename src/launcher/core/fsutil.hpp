// fsutil.hpp: the launcher's file helpers. Every file the launcher writes goes through write_atomic (M4b-R19).
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ff7l {
// <path>.part, fsync, then ff7_rename_replace (Horizon's rename never replaces). Parent folders are made.
bool write_atomic(const std::string &path, std::string_view data, std::string *err);
// rename that replaces an existing target (ff7_rename_replace), for the .bad and .old moves
bool rename_replace(const std::string &from, const std::string &to);
// tmp in place of path, the old path kept as bak (put back if tmp cannot go in): the target is never lost for a moment
// (ff7_replace_keep_bak). false leaves the old file at path, or at bak when even the put-back failed.
bool replace_keep_bak(const std::string &tmp, const std::string &path, const std::string &bak);
std::string read_file(const std::string &path, bool *ok = nullptr);
bool make_dirs(const std::string &dir);
bool remove_tree(const std::string &path);   // file or folder; true when gone
uint64_t tree_bytes(const std::string &path);
bool is_file(const std::string &);
bool is_dir(const std::string &);
std::vector<std::string> list_dir(const std::string &dir);   // names, sorted, no "." / ".."
int64_t mtime_ms(const std::string &path);   // -1 when absent (whole seconds: the SD card's resolution)
int64_t file_size(const std::string &path);  // -1 when absent
uint64_t free_space(const std::string &path);   // M4b-R24; 0 when unknown
void set_free_space_for_tests(std::function<uint64_t(const std::string &)> f);   // null restores the real one
std::string lower_ascii(std::string s);
std::string jtrim(const std::string &s);          // Java's String.trim(): every char <= ' '
bool jparse_int(const std::string &s, int *out);   // Integer.parseInt: sign, digits, fits an int
}  // namespace ff7l
