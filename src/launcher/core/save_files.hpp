// save_files.hpp: the game's save files, game/save/save00.ff7 ... save09.ff7 ("Save 1" ... "Save 10" in the Continue
// menu): a short description of each, moving one to another number (swapping when that number is in use) and deleting
// one (SaveFiles.java, upstream 7d44826). A deleted file is kept as the last copy in `trash` (save-trash/saveNN.ff7).
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace ff7l::SaveFiles {

constexpr int FILES = 10;   // PsxSaves.FILES (SaveFiles.java:15)
std::string file(const std::string &save_dir, int n);   // save%02d.ff7 of n-1 (:19-21)
// "3 saves  ·  Cloud  ·  Sector 7 Slums"; nullopt when Save n does not exist (:24-40)
std::optional<std::string> describe(const std::string &save_dir, int n);
// FF7 text (0x00 = ' ', ASCII less 0x20; 0xFF ends it), printable ASCII only (:43-51)
std::string text(const uint8_t *b, size_t len, size_t at, size_t n);
// Moves Save from to Save to; when Save to exists the two swap (:54-71). false: *err says why.
// An interrupted swap's swap.tmp is the only copy of one save: it is never deleted. Before a swap it is recovered (see
// recover_swap, with `trash`); when it cannot be, the move is refused. DEPARTS FROM THE JAVA, which deletes swap.tmp.
bool move(const std::string &save_dir, int from, int to, std::string *err, const std::string &trash = "");
// Recovers an orphaned swap.tmp (a crash between the two renames of a swap): into the first free saveNN.ff7, else into
// trash as swap-<ms>.ff7 (when `trash` is not empty). true when there is none or it was recovered; false: *err. The UI
// calls this before it lists the saves, so an orphan reappears in the list (describe() itself never writes).
bool recover_swap(const std::string &save_dir, const std::string &trash, std::string *err);
// Deletes Save n, keeping it as trash/saveNN.ff7, replacing an older deleted copy (:74-85). A missing Save n is a no-op.
bool remove(const std::string &save_dir, int n, const std::string &trash, std::string *err);

}  // namespace ff7l::SaveFiles
