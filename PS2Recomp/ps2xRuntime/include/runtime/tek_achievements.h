#pragma once
// TeKComps: local achievements. Nothing online: they are kept in tekcomps\achievements.txt beside the game
// (TEK_ACHIEVEMENTS_FILE=<file> for tests), one line each: id, a tab, the time it was earned (seconds since 1970).
//
// What earns them is seen from outside the game's code, by the files it opens on the disc and the movies it plays (no
// guessing at game memory): each level's own files (\DATA\SHIPPING\<LEVEL>\...) = "reached that level"; the credits
// movie = the game finished (it also plays from Extras; a hidden one); all 16 levels = one more.
// When one is earned: a toast slides in at the top right of the picture (its icon, the name, "3 / 18"), with a short
// chime mixed into the game's sound (tek_settings_menu.cpp draws it; in direct present mode it goes in the window title).

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace tek_achievements
{
    enum Icon
    {
        IconLevel,     // a badge with the level's number (Entry::number)
        IconAllLevels, // a star
        IconCredits,   // a film strip
    };

    struct Entry
    {
        const char *id;
        const char *title;
        const char *description;
        int64_t earnedAt; // seconds since 1970, 0 = not yet
        bool hidden;      // name and text kept secret until earned
        int progress;     // toward goal (Every level: levels reached)
        int goal;         // 1 for most
        Icon icon;
        int number;       // the level's number (1-16), for IconLevel
    };

    void noteFile(const char *path);    // every file the game opens or looks up on the disc (any thread)
    void noteMovie(const char *name);   // every movie the game plays (its file name)
    std::vector<Entry> list();          // all of them, in order (for the F1 menu)
    int earnedCount();
    int totalCount();

    // The toast to show now, if any: which entry (index into list()) and how long it has been showing (seconds).
    // Call once a frame: it also moves the queue on (two earned at once show one after the other) and starts the chime.
    constexpr double kToastSeconds = 5.0;
    bool toastNow(int &index, double &age);
    bool toast(std::string &title, float &alpha); // older form: the name and a 0..1 fade (window title in direct mode)

    // The unlock chime (0.5 s, two soft notes), added to the sound going to the speakers (ps2_audio.cpp; muting and
    // the volume apply to it like the game's own sound). TEK_ACHIEVEMENT_SOUND=0 = no chime.
    void mixChime(int16_t *stereo, size_t frames, int rate);
}

// TeKComps: skip the intro movie at start (settings.toml [gameplay] skip_intro = true, or TEK_SKIP_INTRO=1): the
// game's first call to play INTRO.BIK / PINTRO.BIK returns at once (from Extras it plays). Also logs each movie ([movies]).
namespace tek_intro
{
    bool onMovie(const char *name); // the game is about to play this movie; true = skip it
}
