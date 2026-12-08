#pragma once
// TeKComps: the in-game settings menu (F1; Back + Start on a controller), drawn with Dear ImGui over the game in the
// NerdyTeK look. The game holds still while it is open (tek_live::menuOpen -> EeScheduler::setPaused). Each change is
// applied at once where the game allows it and saved to settings.toml straight away; the others say "restart to
// apply". PS2DebugPanel owns the ImGui context and calls these each window frame.
//
// Test switches: TEK_MENU_OPEN_AT=<s> opens it that many seconds after the first frame, TEK_MENU_CLOSE_AT=<s> closes
// it, TEK_MENU_TAB=<Display|Performance|Graphics|Controls|Audio|Gameplay|Achievements> picks the page,
// TEK_MENU_SHOT=<file.png> saves a picture of it 1 s after it opens (drawn off-screen: a test window behind others
// can't be captured).

namespace tek_settings_menu
{
    void initialize();      // once the ImGui context exists
    bool update();          // each window frame, before the ImGui frame: the open / close keys; true = draw it
    void draw();            // inside the ImGui frame
    const char *shotPath(); // non-null once: draw this frame's ImGui into the test picture at that path

    // An achievement's toast (tek_achievements.h): toastWanted() each window frame, before the ImGui frame (true = an
    // ImGui frame is needed for it); drawToast() inside the frame.
    bool toastWanted();
    void drawToast();

    // The TeKComps settings program (the game started with --settings): the same menu in its own window, with PLAY
    // (starts this program again without --settings, then ends) and Quit. Returns the exit code. Test switch:
    // TEK_SETTINGS_APP_SECONDS=<s> quits by itself after that long (with TEK_SETTINGS_APP_PLAY=1: as if PLAY
    // were clicked; TEK_MENU_SHOT works here too).
    int runSettingsApp(const char *argv0);
}
