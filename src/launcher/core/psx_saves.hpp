// psx_saves.hpp: imports FINAL FANTASY VII saves from a PlayStation memory card (DuckStation .mcd, ePSXe .mcr, RetroArch
// .srm and other raw 128 KiB cards, DexDrive .gme, PSP .vmp, VGS), a single exported save block, or a PC save file
// (saveNN.ff7, copied as is), into a new PC save file (game/save/saveNN.ff7, "Save N" in the Continue menu): PsxSaves.java.
// Zips of any of these are opened (through zip_read_entries, the shared minizip loop) and each file imported in name order.
// Layout as in ff7tk (Black Chocobo): a card is 16 blocks of 0x2000, block 0 the directory (frame i at 0x80*i: 0x51 = first
// block of a file, the name at +0x0A); an FF7 save block is a 0x200 header, 0x10F4 bytes of slot data and padding. The PC
// file is a 9-byte header and 15 slots of the same 0x10F4 bytes. On the way to PC the "custom controls" option bit is
// cleared and the slot CRC recomputed, as Black Chocobo does.
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace ff7l {

// PsxSaves' IOException: what() is the sentence shown to the player
struct ImportError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

namespace PsxSaves {

constexpr int SLOT = 0x10F4, PC_HEADER = 9, PC_SIZE = PC_HEADER + 15 * SLOT, FILES = 10;   // PsxSaves.java:34
constexpr int MAX_FILE = 1 << 20, MAX_ZIP = 32 << 20, MAX_ENTRIES = 64;                    // :42

struct Result {
    int saves = 0;        // FF7 saves found
    int game_number = 0;  // the "Save N" they went to (1-based)
    std::string name;     // the zip entry it came from ("" for a picked file itself)
};
struct Entry {
    std::string name;
    std::optional<std::vector<uint8_t>> data;   // nullopt: too big to be a save
};

bool is_pc_save(const std::vector<uint8_t> &d);   // :135-137
bool is_zip(const std::vector<uint8_t> &d);       // :44-46
bool slot_used(const uint8_t *pc, int slot);      // :204-210 (a whole PC_SIZE file)
// FF7's slot checksum: CRC-16/CCITT over bytes 4..0x10F4 of the slot, inverted (:213-221)
uint16_t crc(const uint8_t *b, size_t slot_start);
// A PC save or a memory card, whichever `data` is, into the first free save file in save_dir (:40-42). Throws ImportError.
Result import_any(const std::vector<uint8_t> &data, const std::string &save_dir);
// The files in a zip held in memory, by name (ignoring case), at most MAX_ENTRIES of them, each at most MAX_FILE
// (:56-78). Throws ImportError.
std::vector<Entry> unzip(const std::vector<uint8_t> &zip);
// A name a save or a memory card would have (anything else in a zip is passed over quietly) (:81-86)
bool save_name(const std::string &name);
// LauncherActivity.importOne's line (:3133-3135), prefixed "<name>: " for a zip's entry (importPsx, :3117):
// "3 saves imported into Save 2. In game: Continue, then pick Save 2."
std::string import_line(const Result &r);
// One picked file (LauncherActivity.importPsx, java:2706-2760): a zip's saves each, else the file itself. One Result per
// save file made; *errors gets one line per failure, as the Java's: "Not imported: ..." (entries are prefixed "<name>: ").
std::vector<Result> import_file(const std::string &path, const std::string &save_dir, std::vector<std::string> *errors);

}  // namespace PsxSaves
}  // namespace ff7l
