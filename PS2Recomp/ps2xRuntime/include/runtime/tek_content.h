#pragma once
// TeKComps (Dec 7, TeK's feature batch): the player's version choice and the Extras changes, done on the game's own
// data as it is read from the disc (nothing on the disc or in the save changes).
//
// - The version (tek_live contentVersion: Standard / Original, chosen on the first start, F1 > Gameplay): the game's own
//   switch for the black-and-white filter in special interrogations is one byte (the debug console's
//   Env_kill_black_and_white at 0x4344F0, 1 on the disc). punisher_overrides.cpp writes it: 1 Standard, 0 Original.
//   With 0 the game also loads the 15 extra blood / hit effects its env_kills.tbl marks "+Pal" (read once when the
//   tables load, so a change there needs a restart).
// - Extras (the game's own Extras menu, extras.tbl in DATA\TABLES.VPP): the cut and left-over movies the disc still
//   holds are added to its Movies and Trailers lists (the gory early credits only in Original), the two trailers the
//   disc doesn't have (fsw.bik, stalker.bik) are left out, and with unlock_all_extras every "$Unlocked" rule is
//   dropped. The table keeps its exact size (spaces fill the rest), so the archive's layout is untouched.
//   TEK_EXTRAS_PATCH=0 serves the disc's own table.
#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace tek_content
{
    // the disc lookup (CD.cpp): where a file is (TABLES.VPP's place in a disc image)
    void noteFileRange(const char *upperPath, uint32_t firstSector, uint32_t sectors);
    // every read from the disc (Support.h readHostRange), after the bytes are in dst: puts the changed table in
    // (test: TEK_EXTRAS_DUMP=<file> writes the served table out when it is first built)
    void patchRead(const std::filesystem::path &file, uint64_t offsetBytes, uint8_t *dst, size_t byteCount);
    // how many trailers the served table lists (0 while the disc's own table is served). The game's Trailers screen
    // was hard-wired to one row (the THQ trailers were cut): punisher_overrides.cpp gives it this many rows (Dec 7)
    int servedTrailerCount();
}
