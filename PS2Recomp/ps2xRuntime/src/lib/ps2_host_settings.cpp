#include "runtime/ps2_host_settings.h"
#include "runtime/tek_live_settings.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ps2_host_settings
{
    namespace
    {
        Settings g_settings;
        bool g_fullscreenInFile = false; // the file's mode line said "fullscreen" (no longer offered)

        // What a missing file is replaced by: every setting, at its default, with what it does.
        const char *kDefaultFile =
            "# The game's settings. A settings program writes this file; you can also edit it by hand.\n"
            "# A VENDETTA_* switch set in the environment wins over a line here.\n"
            "\n"
            "[display]\n"
            "mode = \"borderless\"      # \"window\" or \"borderless\" (a frameless window the size of the screen)\n"
            "monitor = 1              # which monitor the game opens on: 1 = the main one, 2 = the second, ... (the main\n"
            "                         # one when that monitor isn't plugged in). Also in F1 > Display. Next start.\n"
            "maximised = true         # start maximised (window only)\n"
            "fullscreen_width = 0     # these three: only with the test switch VENDETTA_WINDOW=fullscreen\n"
            "fullscreen_height = 0\n"
            "refresh_rate = \"automatic\" # \"automatic\" (the screen's rate when it suits the game's 60 frames a\n"
            "                         # second, else the smoothest rate it has), \"smoothest\" (the highest multiple of 60 Hz),\n"
            "                         # 0 = the screen's own (no switch), or a number such as 60 or 120\n"
            "vsync = true             # wait for the screen before showing each picture (no tearing)\n"
            "fps_lock = 0             # 0 = off (each picture as soon as the game finishes it); 30 = a new picture\n"
            "                         # every 1/30 s, evenly spaced (steadier when the game can't hold 60)\n"
            "shape = \"widescreen\"     # \"widescreen\" (play and cutscenes at 16:9, seeing more at the sides; menus and\n"
            "                         # movies 4:3), \"ultrawide\" (the same at 21:9), \"4:3\" (as on the PS2, bars at the\n"
            "                         # sides) or \"stretch\" (fill the window)\n"
            "hud_inset = 0            # widescreen: 0 = the HUD at the screen's edges, 100 = where it is in 4:3 (nearer the middle)\n"
            "hud_scale = 100          # the HUD's corner parts (health, ammo, score): 50-150 percent of their size\n"
            "hud_opacity = 100        # the same parts: 20-100 percent (lower = see more of the game through them)\n"
            "hud = true               # false = those parts hidden (prompts, pause menu and subtitles stay)\n"
            "screenshot_key = true    # F12 saves a screenshot in the Screenshots folder beside the game\n"
            "fov = 100                # field of view in percent of the game's own: 80-130 (higher = see more)\n"
            "fps_counter = false      # true = frames per second in the top-left corner\n"
            "picture_filter = \"none\"  # \"none\", \"crt\" (TV lines), or color help: \"red_weak\", \"green_weak\", \"blue_weak\"\n"
            "                         # (with present = \"copy\")\n"
            "blur_sides = true        # widescreen: title, menus, loading and movies get blurred sides; false = black\n"
            "splash = true            # the TeK logo while the game starts (tekcomps\\splash.png); any key skips it\n"
            "\n"
            "[performance]\n"
            "game_clock_hz = 60       # the game's frame clock: 60, or 120 (a test: gameplay can't hold 120 yet)\n"
            "\n"
            "[graphics]\n"
            "renderer = \"gpu\"         # \"gpu\" (the graphics card) or \"cpu\"\n"
            "backend = \"d3d11\"        # the graphics card's API: \"d3d11\" or \"vulkan\" (both look and run the same here)\n"
            "present = \"copy\"         # \"copy\" or \"direct\" (PCSX2 shows the picture itself: less work, less lag; new)\n"
            "internal_resolution = 3  # PCSX2's renderer: 2-8 times the PS2's resolution (3 = 1920x1344)\n"
            "scale = 16               # how much sharper than the PS2: 1, 2, 4, 8 or 16 (16: four times its detail)\n"
            "filter = \"fsr\"           # scaling to the window: \"fsr\", \"smooth\" or \"blocky\"\n"
            "sharpening = 75          # 0-100, with \"fsr\"\n"
            "sharp_2d = true          # the HUD, text and menus in the same detail as the 3-D (as PCSX2 upscales them); false = as on the PS2\n"
            "hd_textures = true       # the HD fonts and HUD (textures-hud folder); false = the game's own look (textures folder)\n"
            "hd_level_textures = true # also the HD level textures (textures-hd-bc7 folder, GPU-ready; textures-hd without it)\n"
            "hd_movies = true         # HD movies from the movies folder, where a replacement exists (needs the ffmpeg folder)\n"

            "\n"
            "[sound]\n"
            "volume = 100             # 0-100\n"
            "mute_in_background = false # true = silent while another window is in front\n"
            "achievement_sound = \"game\" # an achievement's sound: \"game\" (the game's own popup sound), \"chime\" or \"off\"\n"

            "\n"
            "[controls]\n"
            "multitap = true          # up to 4 players (a multitap in port 2, as on the PS2); false = 2 controllers\n"
            "vibration_1 = true       # each player's controller vibrates (Xbox-style / XInput controllers)\n"
            "vibration_2 = true\n"
            "vibration_3 = true\n"
            "vibration_4 = true\n"
            "keyboard = 1             # which player the keyboard plays as (with their controller): 1-4, 0 = nobody\n"
            "mouse = true             # the mouse looks around (right stick), left click R1, right click R3 (keyboard player)\n"
            "mouse_sensitivity = 1.25 # 0.05-20: higher = the view turns faster for the same mouse move\n"
            "mouse_aim_sensitivity = 0.6 # while aiming (right click): this times mouse_sensitivity (0.05-5)\n"
            "mouse_invert_y = false   # true = moving the mouse forward looks down\n"
            "aim_hold = false         # true = aim (right click) only while held; false = a click turns aiming on / off\n"
            "mouse_look = \"camera\"    # \"camera\" (the mouse turns the game's own aim, 1:1) or \"stick\" (the mouse acts\n"
            "                         # as the right stick)\n"
            "\n"
            "[keys]\n"
            "# Keyboard and mouse for each PS2 button (the keyboard player). A missing line keeps the default shown.\n"
            "# Several inputs: \"E, R\". Names: A-Z 0-9 F1-F12 SPACE ENTER ESCAPE TAB SHIFT CTRL ALT UP DOWN LEFT RIGHT ...,\n"
            "# MOUSE_LEFT MOUSE_RIGHT MOUSE_MIDDLE WHEEL_UP WHEEL_DOWN, or NONE.\n"
            "# cross = \"E, R\"          square = \"F\"     triangle = \"Q\"    circle = \"X\"\n"
            "# r1 = \"MOUSE_LEFT\"       r2 = \"SPACE\"     l1 = \"G\"          l2 = \"C\"\n"
            "# r3 = \"MOUSE_RIGHT\"      l3 = \"LEFT_SHIFT, MOUSE_MIDDLE\"\n"
            "# start = \"ENTER, ESCAPE\"  select = \"TAB\"\n"
            "# up = \"1, WHEEL_UP\"      down = \"2, WHEEL_DOWN\"  left = \"3\"  right = \"4\"\n"
            "# move_forward = \"W\"  move_back = \"S\"  move_left = \"A\"  move_right = \"D\"\n"
            "# look_up = \"UP\"  look_down = \"DOWN\"  look_left = \"LEFT\"  look_right = \"RIGHT\"\n"
            "\n"
            "[controller]\n"
            "# Which controller button is each PS2 button (F1 > Controls). A missing line keeps the default shown.\n"
            "# Names: A B X Y LB RB LT RT LS RS (stick presses) DPAD_UP DPAD_DOWN DPAD_LEFT DPAD_RIGHT. Start and Select are fixed.\n"
            "# cross = \"A\"  circle = \"B\"  square = \"X\"  triangle = \"Y\"  l1 = \"LB\"  r1 = \"RB\"  l2 = \"LT\"  r2 = \"RT\"\n"
            "# l3 = \"LS\"  r3 = \"RS\"  up = \"DPAD_UP\"  down = \"DPAD_DOWN\"  left = \"DPAD_LEFT\"  right = \"DPAD_RIGHT\"\n"
            "\n"
            "[gameplay]\n"
            "pause_in_background = false # true = the game holds still while another window is in front\n"
            "pc_button_names = true   # PC words and key icons while you use the keyboard / mouse; the game's own\n"
            "                         # (controller) words when a controller was used last. tekcomps\\text-swaps.txt\n"
            "controller_icons = \"auto\" # a controller's button icons: \"auto\" (PlayStation icons for a PlayStation\n"
            "                         # controller, Xbox icons for the others), \"xbox\" or \"playstation\"\n"
            "skip_intro = false       # true = the intro movie is skipped when the game starts (it still plays from Extras)\n"
            "content_version = \"\"     # \"original\" (uncensored: full color in special interrogations) or \"standard\" (as\n"
            "                         # released: black-and-white filter); empty = asked on the first start\n"
            "unlock_all_extras = false # true = every Extras item (comics, art, movies, criminals, armory) is open (next start)\n"
            "\n"
            "[updates]\n"
            "check_on_open = true     # check for a new version when the game or the settings program starts\n";

        std::string trim(const std::string &text)
        {
            size_t begin = 0;
            size_t end = text.size();
            while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])))
                ++begin;
            while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])))
                --end;
            return text.substr(begin, end - begin);
        }

        std::string lower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        // [display]'s mode = "fullscreen" rewritten as "borderless" in the file, the rest of it (spacing, comments, line
        // endings) as it was; false when nothing was changed (the game still plays borderless)
        bool rewriteFullscreenAsBorderless(const std::filesystem::path &file)
        {
            std::string text;
            {
                std::ifstream in(file, std::ios::binary);
                if (!in)
                    return false;
                std::ostringstream content;
                content << in.rdbuf();
                text = content.str();
            }
            std::string section;
            bool changed = false;
            for (size_t begin = 0; begin < text.size();)
            {
                size_t end = text.find('\n', begin);
                if (end == std::string::npos)
                    end = text.size();
                const std::string line = text.substr(begin, end - begin);
                const std::string body = line.substr(0, line.find('#'));
                const std::string trimmed = trim(body);
                if (!trimmed.empty() && trimmed.front() == '[' && trimmed.back() == ']')
                    section = lower(trim(trimmed.substr(1, trimmed.size() - 2)));
                else if (section == "display")
                {
                    const size_t equals = body.find('=');
                    if (equals != std::string::npos && lower(trim(body.substr(0, equals))) == "mode")
                    {
                        const size_t word = lower(body).find("fullscreen", equals);
                        if (word != std::string::npos)
                        {
                            text.replace(begin + word, 10, "borderless"); // the same length: nothing else moves
                            changed = true;
                        }
                    }
                }
                begin = end + 1;
            }
            if (!changed)
                return false;
            std::filesystem::path temp = file;
            temp += ".new";
            {
                std::ofstream out(temp, std::ios::binary);
                if (!out || !(out << text) || !out.flush())
                    return false;
            }
            std::error_code error;
            std::filesystem::rename(temp, file, error);
            if (error)
                std::filesystem::remove(temp, error);
            return !error;
        }

        // The TOML this file needs: [section], key = "string" | number | true / false, # comments. Values come back
        // unquoted, keyed "section.key".
        std::map<std::string, std::string> parse(std::istream &in, const std::filesystem::path &file)
        {
            std::map<std::string, std::string> values;
            std::string section;
            std::string line;
            int lineNumber = 0;
            while (std::getline(in, line))
            {
                ++lineNumber;
                // v1.0.9: a file saved as "UTF-8 with BOM" (Notepad, PowerShell) starts with EF BB BF; it made the
                // first line "not key = value" and lost that setting
                if (lineNumber == 1 && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
                    static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF)
                    line.erase(0, 3);
                bool inString = false;
                for (size_t i = 0; i < line.size(); ++i)
                {
                    if (line[i] == '"')
                        inString = !inString;
                    else if (line[i] == '#' && !inString)
                    {
                        line.resize(i);
                        break;
                    }
                }
                line = trim(line);
                if (line.empty())
                    continue;
                if (line.front() == '[' && line.back() == ']')
                {
                    section = lower(trim(line.substr(1, line.size() - 2)));
                    continue;
                }
                const size_t equals = line.find('=');
                if (equals == std::string::npos)
                {
                    std::cerr << "[settings] " << file.string() << ":" << lineNumber << ": not \"key = value\": " << line
                              << std::endl;
                    continue;
                }
                std::string key = lower(trim(line.substr(0, equals)));
                std::string value = trim(line.substr(equals + 1));
                if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
                    value = value.substr(1, value.size() - 2);
                values[section.empty() ? key : section + "." + key] = value;
            }
            return values;
        }

        std::filesystem::path programDirectory(const char *programPath)
        {
#if defined(_WIN32)
            wchar_t buffer[MAX_PATH];
            const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
            if (length > 0 && length < MAX_PATH)
                return std::filesystem::path(buffer).parent_path();
#endif
            if (programPath && *programPath)
            {
                std::error_code error;
                const std::filesystem::path path = std::filesystem::absolute(programPath, error);
                if (!error)
                    return path.parent_path();
            }
            return {};
        }

        bool environmentSet(const char *name)
        {
            const char *value = std::getenv(name);
            return value && *value;
        }

        // A setting fills in a switch only when the environment doesn't set it.
        void fillSwitch(const char *name, const std::string &value)
        {
            if (environmentSet(name))
            {
                // v1.0.12 item 3: Safe mode set this switch first; keep the file's own value as TEK_SAVED_<name> so F1
                // shows the player's saved setting (not Safe mode's) and a change there no longer looks lost.
                if (environmentSet("TEK_SAFE_MODE_ON"))
                {
                    const std::string saved = std::string("TEK_SAVED_") + name;
#if defined(_WIN32)
                    _putenv_s(saved.c_str(), value.c_str());
#else
                    setenv(saved.c_str(), value.c_str(), 1);
#endif
                }
                return;
            }
#if defined(_WIN32)
            _putenv_s(name, value.c_str());
#else
            setenv(name, value.c_str(), 0);
#endif
        }

        class Reader
        {
        public:
            Reader(std::map<std::string, std::string> values, std::filesystem::path file)
                : m_values(std::move(values)), m_file(std::move(file)) {}

            bool peek(const std::string &key, std::string &out) const
            {
                const auto it = m_values.find(key);
                if (it == m_values.end())
                    return false;
                out = it->second;
                return true;
            }

            // the raw value (removed from the map, so what is left at the end was not understood)
            bool take(const std::string &key, std::string &out)
            {
                const auto it = m_values.find(key);
                if (it == m_values.end())
                    return false;
                out = it->second;
                m_values.erase(it);
                return true;
            }

            void integer(const std::string &key, int &out, int minimum, int maximum)
            {
                std::string text;
                if (!take(key, text))
                    return;
                char *end = nullptr;
                const long value = std::strtol(text.c_str(), &end, 10);
                if (end == text.c_str() || *end != '\0' || value < minimum || value > maximum)
                {
                    warn(key, text, "a whole number from " + std::to_string(minimum) + " to " + std::to_string(maximum));
                    return;
                }
                out = static_cast<int>(value);
            }

            void boolean(const std::string &key, bool &out)
            {
                std::string text;
                if (!take(key, text))
                    return;
                const std::string value = lower(text);
                if (value == "true")
                    out = true;
                else if (value == "false")
                    out = false;
                else
                    warn(key, text, "true or false");
            }

            // one of the given words; returns its index or -1 (absent or not understood)
            int choice(const std::string &key, std::initializer_list<const char *> words)
            {
                std::string text;
                if (!take(key, text))
                    return -1;
                const std::string value = lower(text);
                int index = 0;
                std::string list;
                for (const char *word : words)
                {
                    if (value == word)
                        return index;
                    list += (index ? ", " : "") + std::string("\"") + word + "\"";
                    ++index;
                }
                warn(key, text, list);
                return -1;
            }

            void reportLeftovers() const
            {
                for (const auto &[key, value] : m_values)
                {
                    if (key.rfind("updates.", 0) == 0)
                        continue; // [updates]: the settings program may keep more of its own there
                    std::cerr << "[settings] " << m_file.string() << ": " << key << " is not a setting (ignored)" << std::endl;
                }
            }

        private:
            void warn(const std::string &key, const std::string &text, const std::string &expected) const
            {
                std::cerr << "[settings] " << m_file.string() << ": " << key << " = " << text << " is not " << expected
                          << "; the default is used" << std::endl;
            }

            std::map<std::string, std::string> m_values;
            std::filesystem::path m_file;
        };

        void apply(Reader &reader)
        {
            Settings &s = g_settings;
            switch (reader.choice("display.mode", {"window", "borderless", "fullscreen"}))
            {
            case 1:
                s.mode = WindowMode::Borderless;
                break;
            case 2: // fullscreen is no longer offered (borderless does the same): borderless, and
                    // load() rewrites the line. The fullscreen code stays, for VENDETTA_WINDOW=fullscreen.
                s.mode = WindowMode::Borderless;
                g_fullscreenInFile = true;
                break;
            case 0:
                s.mode = WindowMode::Window;
                break;
            default: // no mode line: borderless, the default (no settings file at all, as in test runs: a window)
                s.mode = WindowMode::Borderless;
                break;
            }
            // TeKComps (Dec 7): "monitor" (TeK's word; F1 > Display); "screen", its older name, still read
            reader.integer("display.screen", s.screen, 1, 16);
            reader.integer("display.monitor", s.screen, 1, 16);
            reader.boolean("display.maximised", s.maximised);
            reader.integer("display.fullscreen_width", s.fullscreenWidth, 0, 16384);
            reader.integer("display.fullscreen_height", s.fullscreenHeight, 0, 16384);
            // "automatic" (the default, also when the line is missing: the screen's rate when it suits 60 pictures a
            // second, else the smoothest it has, worked out at each start), "smoothest", 0 = the screen's own, or Hz
            std::string refresh;
            s.refreshRate = kRefreshAutomatic;
            if (reader.peek("display.refresh_rate", refresh) && (lower(refresh) == "smoothest" || lower(refresh) == "automatic"))
            {
                reader.take("display.refresh_rate", refresh);
                s.refreshRate = lower(refresh) == "smoothest" ? kRefreshSmoothest : kRefreshAutomatic;
            }
            else
                reader.integer("display.refresh_rate", s.refreshRate, 0, 1000);
            reader.boolean("display.vsync", s.vsync);
            // TeKComps: display.fps_lock = 30 shows a new picture every 1/30 s (TEK_FPS_LOCK, ps2_runtime.cpp's window
            // loop); 0 or a missing line = off
            {
                int fpsLock = 0;
                reader.integer("display.fps_lock", fpsLock, 0, 1000);
                if (fpsLock == 30)
                    fillSwitch("TEK_FPS_LOCK", "30");
                else if (fpsLock != 0)
                    std::cerr << "[settings] display.fps_lock = " << fpsLock << ": only 0 (off) or 30; off" << std::endl;
            }
            // "widescreen" (the default, also when the line is missing): matches at 16:9 with more of the arena (menus
            // and movies stay 4:3) — the game's widescreen switch, VENDETTA_WIDESCREEN (runtime/ps2_widescreen.h),
            // filled in like the other switches. No settings file at all (VENDETTA_SETTINGS=none, test runs): off.
            const int shape = reader.choice("display.shape", {"4:3", "stretch", "widescreen", "ultrawide"});
            s.stretch = shape == 1;
            if (shape == 2 || shape < 0)
                fillSwitch("VENDETTA_WIDESCREEN", "16:9");
            else if (shape == 3)
                fillSwitch("VENDETTA_WIDESCREEN", "21:9");
            // TeKComps: fov (TEK_FOV), the view's width in percent of the game's own (80-130; the game's overrides use it)
            {
                int fov = 100;
                reader.integer("display.fov", fov, 80, 130);
                if (fov != 100)
                    fillSwitch("TEK_FOV", std::to_string(fov));
            }
            // TeKComps: an FPS counter in the picture's corner (TEK_FPS_COUNTER) and silence while another window has the
            // focus (TEK_MUTE_IN_BACKGROUND); both off by default, also when the line is missing
            {
                // the TeK splash at start (ps2_splash.h): on by default; false = TEK_SPLASH=0
                bool splash = true;
                reader.boolean("display.splash", splash);
                if (!splash)
                    fillSwitch("TEK_SPLASH", "0");
                // the picture filter (copy mode; ps2_runtime.cpp): none, crt, or color help for red / green / blue-weak sight
                bool blurSides = true; // v1.0.11 item 18 (tek_blur_sides.h)
                reader.boolean("display.blur_sides", blurSides);
                if (!blurSides)
                    fillSwitch("TEK_BLUR_SIDES", "0");
                if (const int filter = reader.choice("display.picture_filter", {"none", "crt", "red_weak", "green_weak", "blue_weak"}); filter > 0)
                    fillSwitch("TEK_PICTURE_FILTER", std::to_string(filter));
                int hudScale = 100, hudOpacity = 100; // the HUD's corner parts (gs_frontend.cpp)
                reader.integer("display.hud_scale", hudScale, 50, 150);
                if (hudScale != 100)
                    fillSwitch("TEK_HUD_SCALE", std::to_string(hudScale));
                reader.integer("display.hud_opacity", hudOpacity, 20, 100);
                if (hudOpacity != 100)
                    fillSwitch("TEK_HUD_OPACITY", std::to_string(hudOpacity));
                bool hudShown = true, screenshotKey = true;
                reader.boolean("display.hud", hudShown);
                if (!hudShown)
                    fillSwitch("TEK_HUD", "0");
                reader.boolean("display.screenshot_key", screenshotKey);
                if (!screenshotKey)
                    fillSwitch("TEK_SCREENSHOT_KEY", "0");
                int hudInset = 0; // widescreen HUD place (gs_frontend.cpp)
                reader.integer("display.hud_inset", hudInset, 0, 100);
                if (hudInset > 0)
                    fillSwitch("TEK_HUD_INSET", std::to_string(hudInset));
                bool fpsCounter = false;
                reader.boolean("display.fps_counter", fpsCounter);
                if (fpsCounter)
                    fillSwitch("TEK_FPS_COUNTER", "1");
                bool muteInBackground = false;
                reader.boolean("sound.mute_in_background", muteInBackground);
                if (muteInBackground)
                    fillSwitch("TEK_MUTE_IN_BACKGROUND", "1");
                // [sound] achievement_sound (tek_achievements.cpp): "game" (the game's own popup sound from
                // tekcomps\sounds\achievement.wav, else the chime), "chime" or "off"
                if (const int sound = reader.choice("sound.achievement_sound", {"game", "chime", "off"}); sound == 1)
                    fillSwitch("TEK_ACHIEVEMENT_SOUND", "chime");
                else if (sound == 2)
                    fillSwitch("TEK_ACHIEVEMENT_SOUND", "off");
            }
            // TeKComps (Dec 5 night, the F1 menu): [gameplay] pause_in_background (TEK_PAUSE_IN_BACKGROUND, off by
            // default), pc_button_names (the game's words for the PC while the keyboard / mouse is used, TEK_PC_WORDS=0
            // when false: always the game's own words; on by default, live in the F1 menu),
            // [graphics] internal_resolution (TEK_PCSX2_SCALE, 2-8, default 3), [performance] game_clock_hz
            // (TEK_VBLANK_HZ, 60 by default; 120 is a test: gameplay can't hold it yet)
            {
                bool pauseInBackground = false;
                reader.boolean("gameplay.pause_in_background", pauseInBackground);
                if (pauseInBackground)
                    fillSwitch("TEK_PAUSE_IN_BACKGROUND", "1");
                bool pcButtonNames = true;
                reader.boolean("gameplay.pc_button_names", pcButtonNames);
                if (!pcButtonNames)
                    fillSwitch("TEK_PC_WORDS", "0");
                // TeKComps (Dec 7): controller_icons "auto" / "xbox" / "playstation" (TEK_PAD_ICONS)
                {
                    std::string icons;
                    if (reader.take("gameplay.controller_icons", icons))
                    {
                        icons = lower(trim(icons));
                        if (icons.size() >= 2 && icons.front() == '"' && icons.back() == '"')
                            icons = icons.substr(1, icons.size() - 2);
                        if (icons == "xbox" || icons == "playstation")
                            fillSwitch("TEK_PAD_ICONS", icons);
                        else if (!icons.empty() && icons != "auto")
                            std::cerr << "[settings] gameplay.controller_icons = " << icons
                                      << ": not auto, xbox or playstation" << std::endl;
                    }
                }
                bool skipIntro = false; // tek_intro (tek_achievements.cpp)
                reader.boolean("gameplay.skip_intro", skipIntro);
                if (skipIntro)
                    fillSwitch("TEK_SKIP_INTRO", "1");
                // TeKComps (Dec 7): content_version "original" / "standard" (TEK_CONTENT_VERSION; empty or absent = the
                // first start's choice screen), unlock_all_extras (TEK_UNLOCK_EXTRAS=1)
                {
                    std::string version;
                    if (reader.take("gameplay.content_version", version))
                    {
                        version = lower(trim(version));
                        if (version.size() >= 2 && version.front() == '"' && version.back() == '"')
                            version = version.substr(1, version.size() - 2);
                        if (version == "original" || version == "standard")
                            fillSwitch("TEK_CONTENT_VERSION", version);
                        else if (!version.empty())
                            std::cerr << "[settings] gameplay.content_version = " << version
                                      << " is not \"original\" or \"standard\" (asked at start)" << std::endl;
                    }
                    bool unlockExtras = false;
                    reader.boolean("gameplay.unlock_all_extras", unlockExtras);
                    if (unlockExtras)
                        fillSwitch("TEK_UNLOCK_EXTRAS", "1");
                }
                int internalResolution = 3;
                reader.integer("graphics.internal_resolution", internalResolution, 2, 8);
                fillSwitch("TEK_PCSX2_SCALE", std::to_string(internalResolution));
                int gameClock = 60;
                reader.integer("performance.game_clock_hz", gameClock, 30, 240);
                if (gameClock != 60)
                    fillSwitch("TEK_VBLANK_HZ", std::to_string(gameClock));
                bool hdTextures = true; // [graphics] hd_textures: textures-hd\ (HD pack) or textures\ (restart)
                reader.boolean("graphics.hd_textures", hdTextures);
                if (!hdTextures)
                    fillSwitch("TEK_HD_TEXTURES", "0");
                else if (environmentSet("TEK_SAFE_MODE_ON"))
                    fillSwitch("TEK_HD_TEXTURES", "1"); // F1 shows the saved setting, not Safe mode's Off (v1.0.12)
                // [graphics] hd_level_textures: the 4,588 level textures too. On by default since Dec 7 night (TeK fix 1):
                // the GPU-ready BC7 pack (textures-hd-bc7\) keeps the input lag near 70 ms
                bool hdLevel = true;
                reader.boolean("graphics.hd_level_textures", hdLevel);
                fillSwitch("TEK_HD_LEVEL_TEXTURES", hdLevel ? "1" : "0");
                bool hdMovies = true; // [graphics] hd_movies: replacements in movies\ over the game's own (tek_movies.h)
                reader.boolean("graphics.hd_movies", hdMovies);
                if (!hdMovies)
                    fillSwitch("TEK_HD_MOVIES", "0");
            }
            reader.integer("sound.volume", s.volume, 0, 100);
            bool multitap = s.multitapPort >= 0;
            reader.boolean("controls.multitap", multitap);
            s.multitapPort = multitap ? 1 : -1;
            for (int player = 0; player < 4; ++player)
                reader.boolean("controls.vibration_" + std::to_string(player + 1), s.vibration[player]);
            // which player the keyboard plays as (ps2_pad.cpp, VENDETTA_KEYBOARD): 1-4, 0 = nobody. Player 1 is the
            // default (also when the line is missing, as with no settings file at all; v1.0.0 had 0 = nobody here)
            int keyboard = 1;
            reader.integer("controls.keyboard", keyboard, 0, 4);
            fillSwitch("VENDETTA_KEYBOARD", std::to_string(keyboard));
            // TeKComps: the mouse (ps2_pad.cpp's FPS layout, ps2_host_input.cpp): mouse = false leaves the cursor alone
            // (TEK_MOUSE=0); mouse_sensitivity (TEK_MOUSE_SENS, 0.05-20, default 1.25); mouse_invert_y (TEK_MOUSE_INVERT)
            {
                bool mouse = true;
                reader.boolean("controls.mouse", mouse);
                if (!mouse)
                    fillSwitch("TEK_MOUSE", "0");
                std::string text;
                if (reader.take("controls.mouse_sensitivity", text))
                {
                    char *end = nullptr;
                    const double value = std::strtod(text.c_str(), &end);
                    if (end != text.c_str() && *end == '\0' && value >= 0.05 && value <= 20.0)
                        fillSwitch("TEK_MOUSE_SENS", text);
                    else
                        std::cerr << "[settings] controls.mouse_sensitivity = " << text
                                  << " is not a number from 0.05 to 20; the default (1.25) is used" << std::endl;
                }
                // mouse_aim_sensitivity (TEK_MOUSE_AIM_SENS, 0.05-5, default 0.6): times mouse_sensitivity while aiming
                if (reader.take("controls.mouse_aim_sensitivity", text))
                {
                    char *end = nullptr;
                    const double value = std::strtod(text.c_str(), &end);
                    if (end != text.c_str() && *end == '\0' && value >= 0.05 && value <= 5.0)
                        fillSwitch("TEK_MOUSE_AIM_SENS", text);
                    else
                        std::cerr << "[settings] controls.mouse_aim_sensitivity = " << text
                                  << " is not a number from 0.05 to 5; the default (0.6) is used" << std::endl;
                }
                bool invert = false;
                bool aimHold = false;
                reader.boolean("controls.aim_hold", aimHold);
                if (aimHold)
                    fillSwitch("TEK_AIM_HOLD", "1");
                reader.boolean("controls.mouse_invert_y", invert);
                if (invert)
                    fillSwitch("TEK_MOUSE_INVERT", "1");
                // mouse_look (TEK_MOUSE_LOOK, ps2_mouse_look.h): "camera" (the mouse turns the game's own aim; the
                // default, also when the line is missing) or "stick" (the mouse acts as the right stick)
                if (reader.choice("controls.mouse_look", {"camera", "stick"}) == 1)
                    fillSwitch("TEK_MOUSE_LOOK", "stick");
            }
            // TeKComps: [keys] rebinding (ps2_pad.cpp): cross = "E, R" etc. -> TEK_BIND_CROSS. Missing lines keep the
            // default layout; "none" unbinds.
            for (const char *action : {"up", "down", "left", "right", "cross", "square", "triangle", "circle", "l1", "l2",
                                       "r1", "r2", "l3", "r3", "start", "select", "move_forward", "move_back", "move_left",
                                       "move_right", "look_up", "look_down", "look_left", "look_right"})
            {
                std::string text;
                if (reader.take(std::string("keys.") + action, text))
                {
                    std::string env = std::string("TEK_BIND_") + action;
                    for (auto &c : env)
                        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                    fillSwitch(env.c_str(), text);
                }
            }
            // v1.0.11 item 20: [controller] cross = "A" etc. -> TEK_BIND_PAD_CROSS (ps2_pad.cpp, tek_pad_map)
            for (const char *button : {"up", "down", "left", "right", "cross", "square", "triangle", "circle", "l1", "l2",
                                       "l3", "r1", "r2", "r3"})
            {
                std::string text;
                if (reader.take(std::string("controller.") + button, text))
                {
                    std::string env = std::string("TEK_BIND_PAD_") + button;
                    for (auto &c : env)
                        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                    fillSwitch(env.c_str(), text);
                }
            }
            // unlock everything (vendetta_unlocks.cpp, VENDETTA_UNLOCKALL): off by default, also when the line is missing
            bool unlockAll = false;
            reader.boolean("gameplay.unlock_all", unlockAll);
            fillSwitch("VENDETTA_UNLOCKALL", unlockAll ? "1" : "0");
            // the fight's speed (vendetta_matchspeed.cpp, VENDETTA_MATCH_SPEED): the preset "vendetta" (1.0, the game's
            // own, also when the line is missing) or "nomercy" (0.86, WWF No Mercy's pace); custom_speed = true takes
            // custom_match_speed instead (0.75-1.25)
            double speed = reader.choice("gameplay.match_speed", {"vendetta", "nomercy"}) == 1 ? 0.86 : 1.0;
            bool customSpeed = false;
            reader.boolean("gameplay.custom_speed", customSpeed);
            std::string customText;
            if (reader.take("gameplay.custom_match_speed", customText) && customSpeed)
            {
                char *end = nullptr;
                const double custom = std::strtod(customText.c_str(), &end);
                if (end != customText.c_str() && custom >= 0.75 && custom <= 1.25)
                    speed = custom;
                else
                    std::cerr << "[settings] gameplay.custom_match_speed = " << customText
                              << " is not a speed from 0.750 to 1.250; the preset is used" << std::endl;
            }
            {
                std::ostringstream text;
                text << speed;
                fillSwitch("VENDETTA_MATCH_SPEED", text.str());
            }
            // the update check when the game starts (ps2_host_update.cpp, VENDETTA_UPDATE_CHECK): the same switch as
            // the settings program's own check, on by default, also when the line is missing
            bool checkUpdates = true;
            reader.boolean("updates.check_on_open", checkUpdates);
            fillSwitch("VENDETTA_UPDATE_CHECK", checkUpdates ? "1" : "0");

            // the ones the runtime already reads as switches
            if (const int renderer = reader.choice("graphics.renderer", {"gpu", "cpu"}); renderer >= 0)
                fillSwitch("VENDETTA_GS", renderer == 0 ? "gpu" : "cpu");
            // TeKComps: the PCSX2 renderer's graphics API (gs_gpu_pcsx2bridge.cpp, TEK_PCSX2_RENDERER): "d3d11" (the
            // default, also when the line is missing) or "vulkan". The bridge has no Direct3D 12. Measured the same in
            // the Punisher alley (60 fps, same picture, same costs).
            if (const int backend = reader.choice("graphics.backend", {"d3d11", "vulkan"}); backend == 1)
                fillSwitch("TEK_PCSX2_RENDERER", "vulkan");
            // TeKComps (Dec 5 late night): [graphics] present = "direct": PCSX2 shows the picture itself (no copy
            // through the CPU; tek_direct_present.h). "copy" (the default, also when the line is missing) = as before.
            if (const int present = reader.choice("graphics.present", {"copy", "direct"}); present == 1)
                fillSwitch("TEK_DIRECT_PRESENT", "1");
            // TeKComps (Dec 5): [graphics] low_latency = true (the default, also when the line is missing): at most one
            // frame waits for the screen (tek_low_latency.h). false = TEK_LOW_LATENCY=0.
            {
                bool safeModeLine = false; // v1.0.6: [graphics] safe_mode, read in load() before everything else
                reader.boolean("graphics.safe_mode", safeModeLine);
                bool lowLatency = true;
                reader.boolean("graphics.low_latency", lowLatency);
                if (!lowLatency)
                    fillSwitch("TEK_LOW_LATENCY", "0");
            }
            // TeKComps (Dec 7 night; the F1 menu saved these but nothing read them back, so they were lost at the next
            // start; found by the menu self-test): [graphics] output = "vulkan" (TEK_VK_OUTPUT, tek_vk_output.h; "normal"
            // the default), frame_generation (TEK_FRAMEGEN, needs the Vulkan output), fsr4 (TEK_FSR4) and fsr4_quality
            // (TEK_FSR4_QUALITY 0-4), all off / "native" when the line is missing.
            if (reader.choice("graphics.output", {"normal", "vulkan"}) == 1)
                fillSwitch("TEK_VK_OUTPUT", "1");
            {
                bool frameGen = false;
                reader.boolean("graphics.frame_generation", frameGen);
                if (frameGen)
                    fillSwitch("TEK_FRAMEGEN", "1");
                bool fsr4 = false;
                reader.boolean("graphics.fsr4", fsr4);
                if (fsr4)
                    fillSwitch("TEK_FSR4", "1");
                if (const int quality = reader.choice("graphics.fsr4_quality",
                                                      {"native", "quality", "balanced", "performance", "ultra_performance"});
                    quality > 0)
                    fillSwitch("TEK_FSR4_QUALITY", std::to_string(quality));
            }
            // 16 (the default, also when the line is missing): sharp 2-D and a 4x picture; no settings file at all
            // (test runs): the runtime's own 8
            int scale = 16;
            reader.integer("graphics.scale", scale, 1, 16);
            if (scale != 1 && scale != 2 && scale != 4 && scale != 8 && scale != 16)
            {
                std::cerr << "[settings] graphics.scale = " << scale << " is not 1, 2, 4, 8 or 16; 16 is used" << std::endl;
                scale = 16;
            }
            fillSwitch("VENDETTA_SSAA", std::to_string(scale));
            if (const int filter = reader.choice("graphics.filter", {"fsr", "smooth", "blocky"}); filter >= 0)
                fillSwitch("VENDETTA_FILTER", filter == 0 ? "fsr" : (filter == 1 ? "bilinear" : "nearest"));
            int sharpening = -1;
            reader.integer("graphics.sharpening", sharpening, 0, 100);
            if (sharpening >= 0)
            {
                // FSR's sharpening is in stops, 0 = the most: 100% = 0 stops, 0% = 2 stops
                std::ostringstream stops;
                stops << 2.0 * (100 - sharpening) / 100.0;
                fillSwitch("VENDETTA_SHARPEN", stops.str());
            }
            // true (the default, also when the line is missing): the game's High Poly switch, VENDETTA_HIGHPOLY. No
            // settings file at all (test runs): off, as on the PS2.
            bool highPoly = true;
            reader.boolean("graphics.high_poly", highPoly);
            fillSwitch("VENDETTA_HIGHPOLY", highPoly ? "1" : "0");
            // the fight camera (vendetta_camera.cpp): "vendetta" (the game's own, also when the line is missing),
            // "nomercy" (in the style of WWF No Mercy) or "wk2" (in the style of Wrestle Kingdom 2)
            if (const int camera = reader.choice("graphics.camera", {"vendetta", "nomercy", "wk2"}); camera >= 0)
                fillSwitch("VENDETTA_CAMERA", camera == 0 ? "vendetta" : (camera == 1 ? "nomercy" : "wk2"));
            // the 2-D (sprites: HUD, text, menus) super-sampled like the 3-D (gs_gpu_parallel.cpp, paraLLEl-GS's
            // Hacks::upscale_sprites); true also when the line is missing; no settings file at all: off
            bool sharp2d = true;
            reader.boolean("graphics.sharp_2d", sharp2d);
            fillSwitch("VENDETTA_UPSCALE_SPRITES", sharp2d ? "1" : "0");
            std::string reverbText;
            if (reader.take("sound.reverb", reverbText))
            {
                const std::string value = lower(reverbText);
                if (value == "false")
                    fillSwitch("VENDETTA_REVERB", "0");
                else if (value != "true")
                    std::cerr << "[settings] sound.reverb = " << reverbText << " is not true or false; the default is used"
                              << std::endl;
            }
        }

        // The switches for the new settings, for tests and debugging (they win over the file, like the others)
        void applyEnvironment()
        {
            Settings &s = g_settings;
            if (const char *mode = std::getenv("VENDETTA_WINDOW"); mode && *mode)
            {
                const std::string value = lower(mode);
                if (value == "window")
                    s.mode = WindowMode::Window;
                else if (value == "borderless")
                    s.mode = WindowMode::Borderless;
                else if (value == "fullscreen")
                    s.mode = WindowMode::Fullscreen;
                else
                    std::cerr << "[settings] VENDETTA_WINDOW=" << mode << " not understood (window, borderless or fullscreen)"
                              << std::endl;
            }
            if (const char *value = std::getenv("VENDETTA_SCREEN"); value && *value)
                s.screen = std::clamp(std::atoi(value), 1, 16);
            if (const char *value = std::getenv("TEK_MONITOR"); value && *value) // the same, TeK's word (test bats)
                s.screen = std::clamp(std::atoi(value), 1, 16);
            if (const char *value = std::getenv("VENDETTA_MAXIMISED"); value && *value)
                s.maximised = std::string(value) != "0";
            if (const char *value = std::getenv("VENDETTA_FULLSCREEN_SIZE"); value && *value) // e.g. 1920x1080
            {
                int width = 0;
                int height = 0;
                if (std::sscanf(value, "%dx%d", &width, &height) == 2 && width > 0 && height > 0)
                {
                    s.fullscreenWidth = width;
                    s.fullscreenHeight = height;
                }
            }
            if (const char *value = std::getenv("VENDETTA_REFRESH"); value && *value)
                s.refreshRate = lower(value) == "smoothest"   ? kRefreshSmoothest
                                : lower(value) == "automatic" ? kRefreshAutomatic
                                                              : std::clamp(std::atoi(value), 0, 1000);
            if (const char *value = std::getenv("VENDETTA_VSYNC"); value && *value)
                s.vsync = std::string(value) != "0";
            if (const char *value = std::getenv("VENDETTA_VOLUME"); value && *value)
                s.volume = std::clamp(std::atoi(value), 0, 100);
            if (const char *value = std::getenv("VENDETTA_ASPECT"); value && *value)
                s.stretch = std::string(value) == "fill";
            // VENDETTA_MULTITAP=0 (none) / 1 (port 1) / 2 (port 2); VENDETTA_VIBRATION=0 / 1 (every player)
            if (const char *value = std::getenv("VENDETTA_MULTITAP"); value && *value)
                s.multitapPort = std::clamp(std::atoi(value), 0, 2) - 1;
            if (const char *value = std::getenv("VENDETTA_VIBRATION"); value && *value)
                for (bool &on : s.vibration)
                    on = std::string(value) != "0";
        }
    }

    void load(const char *programPath)
    {
        g_settings = Settings{};
        std::filesystem::path file;
        std::error_code error;
        const char *chosen = std::getenv("VENDETTA_SETTINGS");
        if (chosen && *chosen)
        {
            if (lower(chosen) != "none")
                file = chosen;
        }
        else
        {
            const std::filesystem::path besideProgram = programDirectory(programPath) / "settings.toml";
            if (std::filesystem::exists(besideProgram, error))
                file = besideProgram;
            else
            {
                const std::filesystem::path folder = std::filesystem::current_path(error);
                if (!error)
                    file = folder / "settings.toml";
            }
        }
        // v1.0.6 (Dec 10): Safe mode, the simplest graphics for when the game crashed or the picture is broken. On when
        // TEK_SAFE_MODE=1 (the launcher sets it after a crash, if the player says yes) or [graphics] safe_mode = true
        // (TEK_SAFE_MODE=0 forces it off). It sets the switches before the settings do (fillSwitch never overwrites),
        // for this start only: settings.toml is not changed.
        auto safeMode = [](const char *why)
        {
            static bool done = false;
            if (done)
                return;
            done = true;
            const std::pair<const char *, const char *> safe[] = {
                {"TEK_PCSX2_RENDERER", "d3d11"}, {"TEK_DIRECT_PRESENT", "0"}, {"TEK_PCSX2_SCALE", "2"},
                {"TEK_HD_TEXTURES", "0"}, {"TEK_HD_LEVEL_TEXTURES", "0"}, {"TEK_HD_MOVIES", "0"},
                {"TEK_HD_COLLECT", "0"}, {"TEK_SHADER_SEED", "0"}, {"TEK_VK_OUTPUT", "0"},
                {"TEK_FSR4", "0"}, {"TEK_FRAMEGEN", "0"}, {"TEK_HDR", "0"},
                {"RRV_PCSX2_GS_ANISO", "0"}, {"TEK_PICTURE_FILTER", "0"}, {"TEK_SAFE_MODE_ON", "1"},
                // Dec 14 (v1.0.10): plain scaling too (the window's "fsr" sharpening filter, not FSR 4)
                {"VENDETTA_FILTER", "bilinear"}};
            for (const auto &[name, value] : safe)
            {
#if defined(_WIN32)
                _putenv_s(name, value);
#else
                setenv(name, value, 1);
#endif
            }
            std::cerr << "[settings] SAFE MODE (" << why << "): Direct3D 11, Copy, 2x, no HD textures or HD movies, "
                         "no shader seed, no Vulkan output / FSR 4 / frame generation / HDR, no anisotropic filtering, "
                         "no picture filter, plain scaling (no sharpening). For this start only; settings.toml is unchanged."
                      << std::endl;
        };
        const char *safeEnv = std::getenv("TEK_SAFE_MODE");
        const bool safeOff = safeEnv && *safeEnv == '0';
        if (safeEnv && *safeEnv == '1')
            safeMode(std::getenv("TEK_SAFE_MODE_WHY") && *std::getenv("TEK_SAFE_MODE_WHY") ? std::getenv("TEK_SAFE_MODE_WHY")
                                                                                          : "TEK_SAFE_MODE=1");

        const bool writeDefault = !file.empty() && !std::filesystem::exists(file, error);

        if (writeDefault)
        {
            std::ofstream out(file, std::ios::binary);
            if (out && (out << kDefaultFile))
                std::cerr << "[settings] wrote the default settings to " << file.string() << std::endl;
            else
                file.clear(); // a folder we can't write to: the defaults
        }

        // v1.0.6 (TeK, Dec 10): a graphics card preset the player chose at the first start (the launcher asks, only for
        // presets tested on that kind of card: gpu-presets.txt). TEK_APPLY_PRESET=<file> with "section.key = value"
        // lines: written into settings.toml once, before it is read, the same way the F1 menu saves (changeable in F1).
        if (const char *preset = std::getenv("TEK_APPLY_PRESET"); preset && *preset && !file.empty())
        {
            std::ifstream pin(std::filesystem::u8path(preset), std::ios::binary);
            std::vector<Change> changes;
            std::string line;
            while (pin && std::getline(pin, line))
            {
                while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                    line.pop_back();
                const size_t dot = line.find('.'), eq = line.find('=');
                if (line.empty() || line[0] == '#' || dot == std::string::npos || eq == std::string::npos || dot > eq)
                    continue;
                auto trim = [](std::string t)
                {
                    while (!t.empty() && t.front() == ' ')
                        t.erase(t.begin());
                    while (!t.empty() && t.back() == ' ')
                        t.pop_back();
                    return t;
                };
                changes.push_back({trim(line.substr(0, dot)), trim(line.substr(dot + 1, eq - dot - 1)), trim(line.substr(eq + 1))});
            }
            g_settings.file = file;
            if (!changes.empty() && save(changes))
                std::cerr << "[settings] graphics card preset: " << changes.size() << " values written to " << file.string()
                          << std::endl;
            else
                std::cerr << "[settings] graphics card preset " << preset << ": nothing written" << std::endl;
        }

        if (!file.empty())
        {
            std::ifstream in(file, std::ios::binary);
            if (in)
            {
                Reader reader(parse(in, file), file);
                if (std::string safeText; !safeOff && reader.peek("graphics.safe_mode", safeText) && lower(safeText) == "true")
                    safeMode("[graphics] safe_mode = true");
                g_fullscreenInFile = false;
                apply(reader);
                reader.reportLeftovers();
                g_settings.file = file;
                in.close();
                if (g_fullscreenInFile)
                    std::cerr << "[settings] mode = \"fullscreen\" is no longer offered: borderless"
                              << (rewriteFullscreenAsBorderless(file) ? " (the file now says so)" : " (the file couldn't be changed)")
                              << std::endl;
            }
            else
                std::cerr << "[settings] can't read " << file.string() << "; the defaults are used" << std::endl;
        }
        applyEnvironment();

        // TeKComps: the settings the F1 menu changes live, from the switches just filled in
        {
            tek_live::Values &live = tek_live::values();
            live.volume = g_settings.volume;
            if (g_settings.stretch)
                live.stretch = true;
        }

        // v1.0.12 item 6 (GitHub #5, screen tearing): with [graphics] present = "direct" PCSX2 shows the picture itself and
        // its own vsync is off unless this switch is set. Nothing set it, so the player's vsync = true did nothing there.
        // Its own second wait per picture stays off (our clock already spaces the pictures): once the renderer fell behind,
        // it kept a queue and the pictures came 10 to 28 ms late for 10 to 20 s (Chop Shop, 144 Hz); without it under 1 ms.
        // Not with Vulkan: there the same switch puts the wait for the next picture on PCSX2's drawing thread (bridge.cpp).
        const char *renderer = std::getenv("TEK_PCSX2_RENDERER");
        if (!environmentSet("RRV_PCSX2_GS_PRESENT_PACING") && !(renderer && std::string(renderer) == "vulkan"))
#if defined(_WIN32)
            _putenv_s("RRV_PCSX2_GS_PRESENT_PACING", "0");
#else
            setenv("RRV_PCSX2_GS_PRESENT_PACING", "0", 1);
#endif
        if (!environmentSet("RRV_PCSX2_GS_VSYNC"))
        {
#if defined(_WIN32)
            _putenv_s("RRV_PCSX2_GS_VSYNC", g_settings.vsync ? "1" : "0");
#else
            setenv("RRV_PCSX2_GS_VSYNC", g_settings.vsync ? "1" : "0", 1);
#endif
        }

        const Settings &s = g_settings;
        std::cerr << "[settings] " << (s.file.empty() ? std::string("defaults") : s.file.string()) << ": "
                  << windowModeName(s.mode) << ", screen " << s.screen
                  << (s.mode == WindowMode::Window ? (s.maximised ? ", maximised" : "") : "")
                  << (s.mode == WindowMode::Fullscreen
                          ? ", " + (s.fullscreenWidth ? std::to_string(s.fullscreenWidth) + "x" + std::to_string(s.fullscreenHeight)
                                                      : std::string("screen's resolution")) +
                                (s.refreshRate > 0 ? " at " + std::to_string(s.refreshRate) + " Hz"
                                                   : std::string(s.refreshRate == kRefreshSmoothest   ? " at the smoothest rate"
                                                                 : s.refreshRate == kRefreshAutomatic ? " at the automatic rate"
                                                                                                      : " at the screen's rate"))
                          : std::string(""))
                  << ", vsync " << (s.vsync ? "on" : "off") << ", "
                  << (s.stretch ? std::string("stretched") : std::getenv("VENDETTA_WIDESCREEN") && *std::getenv("VENDETTA_WIDESCREEN") && std::string(std::getenv("VENDETTA_WIDESCREEN")) != "0" ? "widescreen " + std::string(std::getenv("VENDETTA_WIDESCREEN")) + " in gameplay" : std::string("4:3"))
                  << ", volume " << s.volume << "%"
                  << (s.multitapPort >= 0 ? ", multitap in port " + std::to_string(s.multitapPort + 1) : std::string(", no multitap"))
                  << ", vibration " << s.vibration[0] << s.vibration[1] << s.vibration[2] << s.vibration[3] << std::endl;
    }

    const Settings &get()
    {
        return g_settings;
    }

    Settings &edit()
    {
        return g_settings;
    }

    // TeKComps (the F1 menu): each change's value replaces the value on its "key = " line in its [section], the rest
    // of the line (spacing, the comment) and of the file as they were; a missing key is added at the end of its
    // section, a missing section at the end of the file. Written to <file>.new, then renamed over the file.
    bool save(const std::vector<Change> &changes, std::string *error)
    {
        auto fail = [&](const std::string &why)
        {
            if (error)
                *error = why;
            std::cerr << "[settings] not saved: " << why << std::endl;
            return false;
        };
        const std::filesystem::path file = g_settings.file;
        if (file.empty())
            return fail("no settings file (a test run)");
        std::string text;
        {
            std::ifstream in(file, std::ios::binary);
            if (!in)
                return fail("can't read " + file.string());
            std::ostringstream content;
            content << in.rdbuf();
            text = content.str();
        }
        const std::string nl = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";

        // the file as lines (without their line ends)
        std::vector<std::string> lines;
        for (size_t begin = 0; begin <= text.size();)
        {
            size_t end = text.find('\n', begin);
            if (end == std::string::npos)
            {
                if (begin < text.size())
                    lines.push_back(text.substr(begin));
                break;
            }
            std::string line = text.substr(begin, end - begin);
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            lines.push_back(line);
            begin = end + 1;
        }

        auto sectionOf = [](const std::string &line, std::string &out)
        {
            const std::string t = trim(line.substr(0, line.find('#')));
            if (t.size() >= 2 && t.front() == '[' && t.back() == ']')
            {
                out = lower(trim(t.substr(1, t.size() - 2)));
                return true;
            }
            return false;
        };

        for (const Change &change : changes)
        {
            const std::string section = lower(change.section);
            const std::string key = lower(change.key);
            std::string current;
            bool replaced = false;
            int sectionHeader = -1, lastInSection = -1;
            for (size_t i = 0; i < lines.size() && !replaced; ++i)
            {
                std::string s;
                if (sectionOf(lines[i], s))
                {
                    current = s;
                    if (current == section)
                        sectionHeader = lastInSection = static_cast<int>(i);
                    continue;
                }
                if (current != section)
                    continue;
                const std::string &line = lines[i];
                const size_t hash = line.find('#');
                const size_t equals = line.find('=');
                if (equals == std::string::npos || (hash != std::string::npos && hash < equals))
                {
                    // an indented comment line goes on with the line above's comment: a new key goes after it
                    if (lastInSection > sectionHeader && hash != std::string::npos && !line.empty() &&
                        (line[0] == ' ' || line[0] == '\t') && trim(line.substr(0, hash)).empty())
                        lastInSection = static_cast<int>(i);
                    continue;
                }
                lastInSection = static_cast<int>(i);
                if (lower(trim(line.substr(0, equals))) != key)
                    continue;
                // the old value: a quoted string, or up to the spaces / comment after it
                size_t v = equals + 1;
                while (v < line.size() && (line[v] == ' ' || line[v] == '\t'))
                    ++v;
                size_t vEnd = v;
                if (vEnd < line.size() && line[vEnd] == '"')
                {
                    const size_t close = line.find('"', vEnd + 1);
                    vEnd = close == std::string::npos ? line.size() : close + 1;
                }
                else
                    while (vEnd < line.size() && line[vEnd] != ' ' && line[vEnd] != '\t' && line[vEnd] != '#')
                        ++vEnd;
                std::string rest = line.substr(vEnd);
                // keep the comment where it was when the value's length changes (if there is room)
                const size_t oldLen = vEnd - v, newLen = change.value.size();
                if (!rest.empty() && rest.find_first_not_of(" \t") != std::string::npos)
                {
                    const size_t spaces = rest.find_first_not_of(" \t");
                    size_t wanted = spaces;
                    if (newLen > oldLen)
                        wanted = spaces > newLen - oldLen ? spaces - (newLen - oldLen) : 1;
                    else
                        wanted = spaces + (oldLen - newLen);
                    rest = std::string(std::max<size_t>(1, wanted), ' ') + rest.substr(spaces);
                }
                lines[i] = line.substr(0, v) + change.value + rest;
                replaced = true;
            }
            if (replaced)
                continue;
            const std::string added = change.key + " = " + change.value;
            if (sectionHeader >= 0)
                lines.insert(lines.begin() + (lastInSection + 1), added);
            else
            {
                if (!lines.empty() && !trim(lines.back()).empty())
                    lines.push_back("");
                lines.push_back("[" + change.section + "]");
                lines.push_back(added);
            }
        }

        std::string out;
        for (size_t i = 0; i < lines.size(); ++i)
            out += lines[i] + nl;
        std::filesystem::path temp = file;
        temp += ".new";
        {
            std::ofstream o(temp, std::ios::binary);
            if (!o || !(o << out) || !o.flush())
                return fail("can't write " + temp.string());
        }
        std::error_code ec;
        std::filesystem::rename(temp, file, ec);
        if (ec)
        {
            std::filesystem::remove(temp, ec);
            return fail("can't replace " + file.string());
        }
        std::cerr << "[settings] saved " << changes.size() << " change(s) to " << file.string() << std::endl;
        return true;
    }

    const char *windowModeName(WindowMode mode)
    {
        switch (mode)
        {
        case WindowMode::Borderless:
            return "borderless";
        case WindowMode::Fullscreen:
            return "fullscreen";
        default:
            return "window";
        }
    }
}
