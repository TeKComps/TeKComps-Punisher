#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// TeKComps: PC words. The game's own words in memory, changed for the PC (the title's start-button prompt ->
// "Press E") without changing a game file, and changed back to the game's own while a controller is the input used last
// (tek_live lastDevice; [gameplay] pc_button_names = false keeps the game's own always).
//
// A list of "old => new" lines in tekcomps\pc-words-keys.txt (TEK_TEXT_SWAPS = another file, or 0 = off; written with
// the game's defaults when missing). An old text matches a whole string of the game's loaded text (zero bytes on both
// sides); an old text ending in "..." matches the start of a string (the rest of the string is kept after the new
// text). An old text "fnv1a64:<bytes>:<16 hex>" names the game's line by its FNV-1a 64 fingerprint instead (the
// defaults: no game text ships); the line is found once in the game's memory and then used like a typed-in one. A background thread looks for them in EE RAM every second and right after the input device changes. The
// new text must not be longer than the old: the string is rewritten in its own place, the rest filled with zero
// bytes, and the game's own text is kept to put back.
namespace ps2_text_swaps
{
    // The game's defaults (from its overrides), used when the file is missing; the file is then written with them so
    // it can be edited.
    void setDefaults(std::vector<std::pair<std::string, std::string>> swaps);

    // Called by the thread after each pass with the words in use (true = PC, false = the game's own / controller):
    // the game's overrides switch its button icons there. rdram = the 32 MB of EE RAM.
    void setModeHook(void (*hook)(uint8_t *rdram, bool pcWords));

    // Called from the game thread every frame (pad reads); starts the thread once. rdram = the 32 MB of EE RAM.
    void tick(uint8_t *rdram);

    // true = PC words are in use now (the keyboard / mouse was used last and pc_button_names is on)
    bool pcWordsWanted();
}
