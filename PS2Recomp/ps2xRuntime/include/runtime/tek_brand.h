#pragma once
// TeKComps branding on the title screen (TeK, Dec 5 night: "a small TeKComps Edition logo in a corner, plus the
// version number"; nothing during normal gameplay). The game's front end loads its Extras files (\DATA\EXTRAS\...)
// right before the title screen; the tag fades in then, in the window's lower right corner, and fades out at the
// first button press after it (Press Start), or when a level's files are looked up (\DATA\SHIPPING\...). Only the
// first title screen of a run (not after quitting back to it). TEK_TITLE_TAG=0 turns it off.
#include <cstdint>

namespace tek_brand
{
    // the disc file the game looks up / opens (called from tek_achievements::noteFile)
    void noteFile(const char *upperPath);
    // the first pad's buttons as the game reads them (active-low: 0xFFFF = none), keyboard / controller / pad script
    void notePadButtons(uint16_t buttonsActiveLow);
    // the window's thread, after the game's picture: draws the tag while it shows
    void drawTitleTag(float screenWidth, float screenHeight);
    // test: TEK_TITLE_TAG_SHOT=<file.png> saves the window's picture once 1.5 s after the tag appeared

    // ---- the loading spinner (TeK: "a small animated TeKComps logo in a corner while loading; nothing during
    // normal gameplay"). A level's files are \DATA\SHIPPING\<LEVEL>\*.VPP; while the game reads them in bulk (at
    // least kLoadBytes in the last second; the sound streams it plays from other files don't count) the lower right
    // corner shows the TEK mark with a turning ring, from 0.5 s of loading on, until 0.8 s after the reads stop.
    // TEK_LOAD_SPINNER=0 turns it off. Logs "[brand] loading ... (n MB)" each time.
    // the disc lookup (CD.cpp): where the file is on the disc
    void noteFileRange(const char *upperPath, uint32_t firstSector, uint32_t sectors);
    // every disc read (Support.h): first sector and bytes
    void noteDiscRead(uint64_t firstSector, uint64_t bytes);
    void drawLoadSpinner(float screenWidth, float screenHeight);

    // ---- the credits card (Dec 7; TeK's branding list: "a credits card after the game's credits"). When the game's
    // credits movie (\DATA\MOVIES\CREDIT*) has ended (the game's per-frame movie calls stop for 1 s while the game is not
    // paused, or another movie starts) a card fades in over the picture for 9 s: the TEK mark, "TeKComps Edition",
    // the version, "PC version by TeK, built with Claude", the original game's makers and "Thanks for playing".
    // Any button after 1.5 s closes it. Once per credits. TEK_CREDITS_CARD=0 turns it off.
    // Tests: TEK_CREDITS_CARD_AT=<s> shows it that many seconds after the first frame (no credits needed);
    // TEK_CREDITS_CARD_SHOT=<file.png> saves the card alone (see-through background) 2 s after it appears.
    void drawCreditsCard(float screenWidth, float screenHeight);
    // each frame a movie plays (the game's per-frame movie function 0x31FCF0, punisher_overrides.cpp): the credits have
    // ended when these calls stop for 1 s while the game is not paused (tested Dec 7: the 6-minute credits ending on
    // their own and skipped with Start both bring the card)
    void noteMovieFrame();
}
