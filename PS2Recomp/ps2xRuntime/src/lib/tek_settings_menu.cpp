#include "tek_settings_menu.h"

#include "imgui.h"
#include "rlImGui.h"
#include "raylib.h"
#include "ps2_host_input.h"
#include "runtime/ps2_host_settings.h"
#include "runtime/tek_pad_map.h"
#include "runtime/tek_live_settings.h"
#include "runtime/tek_achievements.h"
#include "runtime/tek_direct_present.h"
#include "runtime/tek_vk_output.h"
#include "runtime/tek_version.h"
#include "runtime/tek_pc_check.h"
#include "runtime/tek_movies.h"
#include "runtime/ps2_pad_rumble.h"
#include "runtime/tek_restart.h"
#include <ctime>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>
#if defined(_WIN32)
#include <process.h>
#endif

// Win32 ShowWindow (windows.h is not included here: its names clash with raylib's)
extern "C" __declspec(dllimport) int __stdcall ShowWindow(void *window, int how);
namespace
{
    void tekShowNoActivate(void *window)
    {
        if (window)
            ShowWindow(window, 4); // SW_SHOWNOACTIVATE
    }
}
namespace tek_settings_menu
{
    namespace
    {
        // ---- the NerdyTeK look (NerdyTeK.Shared.ps1: bg, card, text, dim, accent) ------------------------------------
        ImVec4 rgb(int r, int g, int b, float a = 1.0f) { return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a); }
        const ImVec4 kBg = rgb(0x12, 0x12, 0x14, 0.97f);
        const ImVec4 kCard = rgb(0x25, 0x26, 0x2B);
        const ImVec4 kCardHover = rgb(0x30, 0x31, 0x38);
        const ImVec4 kCardActive = rgb(0x3A, 0x3B, 0x44);
        const ImVec4 kText = rgb(0xF2, 0xF4, 0xFA);
        const ImVec4 kDim = rgb(0xB3, 0xB5, 0xC2);
        const ImVec4 kAccent = rgb(0x5B, 0x9B, 0xFF);
        const ImVec4 kAccentSoft = rgb(0x5B, 0x9B, 0xFF, 0.28f);
        const ImVec4 kAmber = rgb(0xFF, 0xB4, 0x5B);
        const ImVec4 kGreen = rgb(0x78, 0xE6, 0x78);

        enum Page { Display, Performance, Graphics, Controls, Audio, Gameplay, Achievements, About, PageCount };
        const char *const kPageNames[PageCount] = {"Display", "Performance", "Graphics", "Controls", "Audio", "Gameplay",
                                                   "Achievements", "About"};
        const char *const kPageHints[PageCount] = {"Shape, field of view, window", "Frame rate and smoothness",
                                                   "PCSX2's renderer", "Mouse, keys, controller", "Volume",
                                                   "Pausing, the game's words", "Local achievements",
                                                   "Version, credits, licenses"};

        // ---- state ----------------------------------------------------------------------------------------------------
        bool g_ready = false;
        bool g_open = false;
        bool g_appMode = false; // TeKComps settings program (runSettingsApp): the whole window, PLAY / Quit
        int g_appAction = 0;    // 1 PLAY, 2 Quit
        int g_page = Display;
        bool g_focusPage = false; // put the controller / keyboard cursor on the page after a change of page
        ImFont *g_regular = nullptr;
        ImFont *g_semibold = nullptr;
        ImFont *g_icons = nullptr; // Segoe MDL2 Assets (the NerdyTeK apps' icons)
        // each page's icon in Segoe MDL2 Assets: monitor, speed, color, game pad, volume, play, star, info
        const unsigned kPageIcons[PageCount] = {0xE7F4, 0xEC4A, 0xE790, 0xE7FC, 0xE767, 0xE768, 0xE734, 0xE946};

        // TeK's logo (tekcomps\brand\, tools\branding\make-brand-assets.ps1): the rounded tile in the header, the
        // see-through mark on the About page. Loaded the first time the menu draws (the window's GL context).
        Texture2D g_logoTile{}, g_logoMark{};
        bool g_logosTried = false;
        void loadLogos()
        {
            if (g_logosTried)
                return;
            g_logosTried = true;
            auto load = [](const char *file, Texture2D &tex)
            {
                const std::filesystem::path p = std::filesystem::path("tekcomps") / "brand" / file;
                std::error_code ec;
                if (!std::filesystem::exists(p, ec))
                    return;
                tex = LoadTexture(p.string().c_str());
                if (tex.id != 0)
                {
                    GenTextureMipmaps(&tex);
                    SetTextureFilter(tex, TEXTURE_FILTER_TRILINEAR);
                }
            };
            load("tek-tile-256.png", g_logoTile);
            load("tek-mark-512.png", g_logoMark);
            std::fprintf(stderr, "[menu] logo: %s\n", g_logoTile.id ? "tekcomps\\brand\\tek-tile-256.png" : "none (no tekcomps\\brand)");
        }
        std::string utf8(unsigned cp)
        {
            std::string out;
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
            return out;
        }
        std::string g_status;     // "Saved" / an error, under the page
        double g_statusAt = -10.0;
        bool g_statusError = false;
        bool g_padChordBefore = false;
        double g_firstFrame = -1.0;
        double g_openedAt = -1.0;
        bool g_shotTaken = false;
        bool g_testOpened = false, g_testClosed = false;

        // the values at start, for "restart to apply"
        struct StartValues
        {
            int mode = 1;          // 0 window, 1 borderless
            int monitor = 0;       // TeKComps (Dec 7): [display] monitor - 1 (0 = the main one)
            bool vsync = true;
            int refresh = 0;       // 0 automatic, 1 smoothest, 2 the screen's own, 3 a fixed rate
            int refreshHz = 0;
            bool splash = true;
            bool skipIntro = false;
            int clockHz = 60;
            int backend = 0;       // 0 d3d11, 1 vulkan
            int present = 0;       // 0 copy, 1 direct (TEK_DIRECT_PRESENT)
            int resolution = 3;    // 2-8
            bool hdTextures = true; // textures-hd\ (HD pack) or textures\ (TEK_HD_TEXTURES=0)
            bool hdLevel = true;    // the level textures too (TEK_HD_LEVEL_TEXTURES=0 turns them off)
            int achievementSound = 0; // 0 game, 1 chime, 2 off (TEK_ACHIEVEMENT_SOUND)
            int mouseLook = 0;     // 0 camera, 1 stick
            int keyboardPlayer = 1;
            bool pcButtonNames = true;
            int output = 0;        // 0 normal, 1 Vulkan output (TEK_VK_OUTPUT)
            bool fsr4 = false;     // TEK_FSR4
            int fsrQuality = 0;    // TEK_FSR4_QUALITY 0-4
            bool frameGen = false; // TEK_FRAMEGEN
            bool safeMode = false; // v1.0.6: TEK_SAFE_MODE_ON (ps2_host_settings.cpp sets it when Safe mode is on)
            int contentVersion = 0; // 0 not chosen, 1 Standard, 2 Original (TEK_CONTENT_VERSION; tek_content.h)
            bool unlockExtras = false; // TEK_UNLOCK_EXTRAS
        } g_start;
        StartValues g_now; // what the menu has chosen for those

        // v1.0.11 item 21: a change that only a new start uses (the footer's Restart now shows then)
        bool restartPending()
        {
            const StartValues &a = g_start, &b = g_now;
            const bool fullscreenStart = ps2_host_settings::get().mode == ps2_host_settings::WindowMode::Fullscreen;
            return a.backend != b.backend || a.present != b.present || a.safeMode != b.safeMode || a.resolution != b.resolution ||
                   a.hdTextures != b.hdTextures || a.hdLevel != b.hdLevel || a.output != b.output || a.fsr4 != b.fsr4 ||
                   a.fsrQuality != b.fsrQuality || a.frameGen != b.frameGen || a.contentVersion != b.contentVersion ||
                   a.unlockExtras != b.unlockExtras || (a.present == 1 && a.vsync != b.vsync) ||
                   (fullscreenStart && (a.mode != b.mode || a.monitor != b.monitor || a.refresh != b.refresh));
        }
        bool g_restartAsk = false, g_restartAskFocus = false;

        // the key capture (Controls)
        int g_captureAction = -1;
        int g_padCapture = -1;           // v1.0.11 item 20: game button being set (index into tek_pad_map::kGame)
        bool g_padCaptureArmed = false;  // every controller button was let go since Set was pressed
        bool g_padNavHeld = false;       // ImGui's controller navigation off until all buttons are up after a capture
        bool g_captureAdd = false;
        int g_captureFrames = 0;

        struct ActionRow { const char *id; const char *name; const char *defaults; };
        const ActionRow kActions[] = {
            {"R1", "Fire (R1)", "MOUSE_LEFT"},
            {"R3", "Aim (R3)", "MOUSE_RIGHT"},
            {"CROSS", "Use / grab / reload (Cross)", "E, R"},
            {"SQUARE", "Quick kill (Square)", "F"},
            {"TRIANGLE", "Slaughter (Triangle)", "Q"},
            {"CIRCLE", "Pick up / swap weapon (Circle)", "X"},
            {"L1", "Second gun / grenade (L1)", "G"}, // Dec 14: the 2nd gun when dual wielding (a player didn't find it)
            {"L2", "Crouch (L2)", "C"},
            {"R2", "Dive (R2)", "SPACE"},
            {"L3", "Crouch (L3)", "LEFT_SHIFT, MOUSE_MIDDLE"}, // the game's own 2nd crouch button; it has no lock-on (v1.0.11, item 28)
            {"START", "Pause (Start)", "ENTER, ESCAPE"},
            {"SELECT", "Select", "TAB"},
            {"MOVE_FORWARD", "Move forward", "W"},
            {"MOVE_BACK", "Move back", "S"},
            {"MOVE_LEFT", "Move left", "A"},
            {"MOVE_RIGHT", "Move right", "D"},
            {"LOOK_UP", "Look up", "UP"},
            {"LOOK_DOWN", "Look down", "DOWN"},
            {"LOOK_LEFT", "Look left", "LEFT"},
            {"LOOK_RIGHT", "Look right", "RIGHT"},
            {"UP", "D-pad up", "1, WHEEL_UP"},
            {"DOWN", "D-pad down", "2, WHEEL_DOWN"},
            {"LEFT", "D-pad left", "3"},
            {"RIGHT", "D-pad right", "4"},
        };
        constexpr int kActionCount = static_cast<int>(sizeof(kActions) / sizeof(kActions[0]));

        // ---- helpers --------------------------------------------------------------------------------------------------
        const char *env(const char *name)
        {
            const char *v = std::getenv(name);
            return (v && *v) ? v : nullptr;
        }

        double envSeconds(const char *name)
        {
            const char *v = env(name);
            return v ? std::atof(v) : -1.0;
        }

        float uiScale()
        {
            return std::clamp(static_cast<float>(GetScreenHeight()) / 1080.0f, 0.75f, 3.0f);
        }

        void setStatus(const std::string &text, bool error)
        {
            g_status = text;
            g_statusError = error;
            g_statusAt = GetTime();
        }

        void saveValues(const std::vector<ps2_host_settings::Change> &changes)
        {
            std::string error;
            if (ps2_host_settings::save(changes, &error))
                setStatus("Saved to settings.toml", false);
            else
                setStatus("Not saved: " + error, true);
        }

        void saveValue(const char *section, const char *key, const std::string &value)
        {
            saveValues({{section, key, value}});
        }

        std::string quoted(const std::string &s) { return "\"" + s + "\""; }

        std::string number(float v, const char *format = "%.2f")
        {
            char text[32];
            std::snprintf(text, sizeof(text), format, v);
            return text;
        }

        // the current page's rows: a two-column table, the setting's name and what it does on the left, its control on
        // the right
        bool g_inTable = false;
        // The click-through test (Dec 7 night, settings program only: TEK_MENU_CLICKS, see clickTestStep): where each
        // named control was drawn, so the test mouse (rlImGui.h) can click it like a real one
        bool g_clickTest = false;
        std::map<std::string, std::pair<ImVec2, ImVec2>> g_itemRects;
        void noteItem(const std::string &name, ImVec2 min, ImVec2 max)
        {
            if (g_clickTest)
                g_itemRects[name] = {min, max};
        }
        void noteItem(const std::string &name) { noteItem(name, ImGui::GetItemRectMin(), ImGui::GetItemRectMax()); }

        std::string g_fgNote; // Graphics page: why the picture output changed by itself (frame generation, Dec 7 night)
        // Dec 7 night (TeK): frame generation uses the Vulkan output, so turning it on turns that on (with the Copy
        // picture path it needs), and turning the output back to Normal turns frame generation off; each says so. The
        // menu rows and the self-test (TEK_SETTINGS_SELFTEST=fg_on / output_normal) both go through these two.
        void setFrameGen(bool on)
        {
            g_now.frameGen = on;
            saveValue("graphics", "frame_generation", on ? "true" : "false");
            if (on && (g_now.output != 1 || g_now.present != 0))
            {
                if (g_now.output != 1)
                {
                    g_now.output = 1;
                    saveValue("graphics", "output", quoted("vulkan"));
                }
                if (g_now.present != 0)
                {
                    g_now.present = 0;
                    saveValue("graphics", "present", quoted("copy"));
                }
                g_fgNote = "Frame generation uses Vulkan: Picture output turned on (Vulkan, Copy path).";
                std::fprintf(stderr, "[menu] frame generation on: picture output Vulkan turned on\n");
            }
            else if (!on)
                g_fgNote.clear();
        }
        void setOutput(int output)
        {
            g_now.output = output;
            saveValue("graphics", "output", quoted(output ? "vulkan" : "normal"));
            if (output == 0 && g_now.frameGen)
            {
                g_now.frameGen = false;
                saveValue("graphics", "frame_generation", "false");
                g_fgNote = "Frame generation uses Vulkan: turned off with it.";
                std::fprintf(stderr, "[menu] picture output normal: frame generation turned off\n");
            }
            else if (output == 1 && !g_now.frameGen)
                g_fgNote.clear();
        }
        void beginRows()
        {
            const float s = uiScale();
            g_inTable = ImGui::BeginTable("rows", 2, ImGuiTableFlags_PadOuterX | ImGuiTableFlags_RowBg);
            if (g_inTable)
            {
                ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthFixed, 340.0f * s);
            }
        }

        void endRows()
        {
            if (g_inTable)
                ImGui::EndTable();
            g_inTable = false;
        }

        void row(const char *label, const char *help, bool restartPending = false)
        {
            const float s = uiScale();
            ImGui::TableNextRow(ImGuiTableRowFlags_None, 58.0f * s);
            ImGui::TableSetColumnIndex(0);
            ImGui::Dummy(ImVec2(0.0f, 4.0f * s));
            ImGui::PushFont(g_semibold, 0.0f);
            ImGui::TextUnformatted(label);
            ImGui::PopFont();
            if (restartPending)
            {
                ImGui::SameLine(0.0f, 10.0f * s);
                ImGui::PushStyleColor(ImGuiCol_Text, kAmber);
                ImGui::TextUnformatted("restart to apply");
                ImGui::PopStyleColor();
            }
            if (help && *help)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, kDim);
                ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 0.86f);
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted(help);
                ImGui::PopTextWrapPos();
                ImGui::PopFont();
                ImGui::PopStyleColor();
            }
            ImGui::Dummy(ImVec2(0.0f, 4.0f * s));
            ImGui::TableSetColumnIndex(1);
            ImGui::Dummy(ImVec2(0.0f, 6.0f * s));
            ImGui::SetNextItemWidth(-FLT_MIN);
        }

        // An on / off switch (NerdyTeK style): click, Enter / Space or the controller's A flips it
        bool toggle(const char *id, bool *value)
        {
            const float s = uiScale();
            const float h = ImGui::GetFrameHeight();
            const float w = h * 1.9f;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const bool pressed = ImGui::InvisibleButton(id, ImVec2(w, h));
            noteItem(id);
            if (pressed)
                *value = !*value;
            const bool hovered = ImGui::IsItemHovered();
            ImDrawList *dl = ImGui::GetWindowDrawList();
            const ImU32 track = ImGui::GetColorU32(*value ? kAccent : (hovered ? kCardActive : kCardHover));
            dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), track, h * 0.5f);
            const float r = h * 0.5f - 3.0f * s;
            const float cx = *value ? p.x + w - h * 0.5f : p.x + h * 0.5f;
            dl->AddCircleFilled(ImVec2(cx, p.y + h * 0.5f), r, ImGui::GetColorU32(kText));
            ImGui::SameLine(0.0f, 12.0f * s);
            ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, kDim);
            ImGui::TextUnformatted(*value ? "On" : "Off");
            ImGui::PopStyleColor();
            return pressed;
        }

        bool combo(const char *id, int *index, const std::vector<const char *> &items)
        {
            bool changed = false;
            const int count = static_cast<int>(items.size());
            if (*index < 0 || *index >= count)
                *index = 0;
            if (g_clickTest)
            {
                const ImVec2 p = ImGui::GetCursorScreenPos();
                noteItem(id, p, ImVec2(p.x + ImGui::CalcItemWidth(), p.y + ImGui::GetFrameHeight()));
            }
            if (ImGui::BeginCombo(id, items[static_cast<size_t>(*index)]))
            {
                for (int i = 0; i < count; ++i)
                {
                    const bool selected = i == *index;
                    const bool picked = ImGui::Selectable(items[static_cast<size_t>(i)], selected);
                    noteItem(std::string(id) + "/" + items[static_cast<size_t>(i)]);
                    if (picked)
                    {
                        changed = *index != i;
                        *index = i;
                    }
                    if (selected)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            return changed;
        }

        // ---- reading the start values ---------------------------------------------------------------------------------
        void readStartValues()
        {
            // v1.0.12 item 3: with Safe mode on, the rows Safe mode overrides show the player's saved value
            // (ps2_host_settings keeps it as TEK_SAVED_<name>), not Safe mode's, so a change there sticks visibly.
            auto saved = [](const char *name) -> const char *
            {
                const std::string key = std::string("TEK_SAVED_") + name;
                const char *s = std::getenv(key.c_str());
                return (s && *s) ? s : env(name);
            };
            const ps2_host_settings::Settings &st = ps2_host_settings::get();
            StartValues &v = g_start;
            v.mode = st.mode == ps2_host_settings::WindowMode::Window ? 0 : 1;
            v.monitor = std::max(0, st.screen - 1);
            v.vsync = st.vsync;
            v.refreshHz = 0;
            if (st.refreshRate == ps2_host_settings::kRefreshAutomatic)
                v.refresh = 0;
            else if (st.refreshRate == ps2_host_settings::kRefreshSmoothest)
                v.refresh = 1;
            else if (st.refreshRate == 0)
                v.refresh = 2;
            else
            {
                v.refresh = 3;
                v.refreshHz = st.refreshRate;
            }
            v.splash = !(env("TEK_SPLASH") && std::strcmp(env("TEK_SPLASH"), "0") == 0);
            v.skipIntro = env("TEK_SKIP_INTRO") && std::strcmp(env("TEK_SKIP_INTRO"), "0") != 0;
            v.clockHz = env("TEK_VBLANK_HZ") ? std::atoi(env("TEK_VBLANK_HZ")) : 60;
            if (const char *r = saved("TEK_PCSX2_RENDERER"))
                v.backend = (std::strcmp(r, "vulkan") == 0 || std::atoi(r) == 3 || std::atoi(r) == 4) ? 1 : 0;
            v.present = (saved("TEK_DIRECT_PRESENT") && std::strcmp(saved("TEK_DIRECT_PRESENT"), "0") != 0) ? 1 : 0;
            v.resolution = saved("TEK_PCSX2_SCALE") ? std::clamp(std::atoi(saved("TEK_PCSX2_SCALE")), 2, 8) : 3;
            v.hdTextures = !(saved("TEK_HD_TEXTURES") && saved("TEK_HD_TEXTURES")[0] == '0');
            v.hdLevel = !(saved("TEK_HD_LEVEL_TEXTURES") && saved("TEK_HD_LEVEL_TEXTURES")[0] == '0');
            if (const char *a = env("TEK_ACHIEVEMENT_SOUND"))
                v.achievementSound = std::strcmp(a, "chime") == 0 ? 1 : (a[0] == '0' || std::strcmp(a, "off") == 0) ? 2 : 0;
            v.mouseLook = (env("TEK_MOUSE_LOOK") && std::strcmp(env("TEK_MOUSE_LOOK"), "stick") == 0) ? 1 : 0;
            v.keyboardPlayer = env("VENDETTA_KEYBOARD") ? std::clamp(std::atoi(env("VENDETTA_KEYBOARD")), 0, 4) : 1;
            v.pcButtonNames = !(env("TEK_PC_WORDS") && std::strcmp(env("TEK_PC_WORDS"), "0") == 0);
            auto on = [](const char *n) { const char *e = std::getenv(n); return e && *e && *e != '0'; };
            auto onSaved = [&saved](const char *n) { const char *e = saved(n); return e && *e && *e != '0'; };
            v.output = onSaved("TEK_VK_OUTPUT") ? 1 : 0;
            v.fsr4 = onSaved("TEK_FSR4");
            v.fsrQuality = env("TEK_FSR4_QUALITY") ? std::clamp(std::atoi(env("TEK_FSR4_QUALITY")), 0, 4) : 0;
            v.frameGen = onSaved("TEK_FRAMEGEN");
            v.safeMode = on("TEK_SAFE_MODE_ON");
            v.contentVersion = tek_live::values().contentVersion.load();
            v.unlockExtras = tek_live::values().unlockExtras.load();
            g_now = g_start;
        }

        // ---- key names (as ps2_pad.cpp's [keys] reader takes them) ----------------------------------------------------
        std::string keyName(int key)
        {
            if (key >= KEY_A && key <= KEY_Z)
                return std::string(1, static_cast<char>('A' + (key - KEY_A)));
            if (key >= KEY_ZERO && key <= KEY_NINE)
                return std::string(1, static_cast<char>('0' + (key - KEY_ZERO)));
            if (key >= KEY_F2 && key <= KEY_F12) // F1 opens this menu
                return "F" + std::to_string(key - KEY_F1 + 1);
            switch (key)
            {
            case KEY_SPACE: return "SPACE";
            case KEY_ENTER: return "ENTER";
            case KEY_TAB: return "TAB";
            case KEY_CAPS_LOCK: return "CAPS_LOCK";
            case KEY_LEFT_SHIFT: return "LEFT_SHIFT";
            case KEY_RIGHT_SHIFT: return "RIGHT_SHIFT";
            case KEY_LEFT_CONTROL: return "LEFT_CONTROL";
            case KEY_RIGHT_CONTROL: return "RIGHT_CONTROL";
            case KEY_LEFT_ALT: return "LEFT_ALT";
            case KEY_RIGHT_ALT: return "RIGHT_ALT";
            case KEY_UP: return "UP";
            case KEY_DOWN: return "DOWN";
            case KEY_LEFT: return "LEFT";
            case KEY_RIGHT: return "RIGHT";
            case KEY_INSERT: return "INSERT";
            case KEY_DELETE: return "DELETE";
            case KEY_HOME: return "HOME";
            case KEY_END: return "END";
            case KEY_PAGE_UP: return "PAGE_UP";
            case KEY_PAGE_DOWN: return "PAGE_DOWN";
            case KEY_GRAVE: return "GRAVE";
            case KEY_MINUS: return "MINUS";
            case KEY_EQUAL: return "EQUAL";
            default: return {};
            }
        }

        // "E, R" as shown: "E  R", mouse buttons spelled out
        std::string shownBinding(const std::string &text)
        {
            if (text.empty())
                return "(none)";
            std::string out;
            size_t start = 0;
            while (start <= text.size())
            {
                size_t end = text.find_first_of(",+", start);
                if (end == std::string::npos)
                    end = text.size();
                std::string item = text.substr(start, end - start);
                item.erase(0, item.find_first_not_of(" \t\""));
                item.erase(item.find_last_not_of(" \t\"") + 1);
                if (!item.empty())
                {
                    for (auto &c : item)
                        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                    if (item == "MOUSE_LEFT") item = "Left click";
                    else if (item == "MOUSE_RIGHT") item = "Right click";
                    else if (item == "MOUSE_MIDDLE") item = "Middle click";
                    else if (item == "WHEEL_UP") item = "Wheel up";
                    else if (item == "WHEEL_DOWN") item = "Wheel down";
                    else if (item == "LEFT_SHIFT" || item == "SHIFT") item = "Shift";
                    else if (item == "LEFT_CONTROL" || item == "CTRL") item = "Ctrl";
                    else if (item == "LEFT_ALT" || item == "ALT") item = "Alt";
                    else if (item == "SPACE") item = "Space";
                    else if (item == "ENTER") item = "Enter";
                    else if (item == "ESCAPE" || item == "ESC") item = "Esc";
                    else if (item == "TAB") item = "Tab";
                    else if (item == "NONE") item.clear();
                    if (!item.empty())
                        out += (out.empty() ? "" : "  /  ") + item;
                }
                start = end + 1;
            }
            return out.empty() ? "(none)" : out;
        }

        std::string currentBinding(int action)
        {
            const std::string text = tek_live::binding(kActions[action].id);
            return text.empty() ? kActions[action].defaults : text;
        }

        // v1.0.11 item 20: a controller button for a game button; the game button that had it gets this one's old one
        void setPadButton(int game, int phys)
        {
            const tek_pad_map::Map map = tek_pad_map::current();
            auto put = [](int g, int p)
            {
                const std::string key = tek_pad_map::kGame[g];
                tek_live::setBinding(("PAD_" + key).c_str(), g == p ? std::string() : std::string(tek_pad_map::kPhys[p].id));
                std::string low = key;
                for (auto &c : low)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                saveValue("controller", low.c_str(), quoted(tek_pad_map::kPhys[p].id));
            };
            for (int other = 0; other < tek_pad_map::kCount; ++other)
                if (other != game && map[other] == phys)
                    put(other, map[game]);
            put(game, phys);
        }

        const char *padButtonName(int phys) // the controller button's name, PlayStation words in PlayStation mode
        {
            static const char *const kPs[tek_pad_map::kCount] = {"D-pad up", "D-pad down", "D-pad right", "D-pad left", "Cross",
                                                                  "Square", "Triangle", "Circle", "L1", "L2", "L3", "R1", "R2", "R3"};
            return tek_live::playStationIcons() ? kPs[phys] : tek_pad_map::kPhys[phys].label;
        }

        void setBinding(int action, const std::string &text)
        {
            tek_live::setBinding(kActions[action].id, text == kActions[action].defaults ? std::string() : text);
            std::string key = kActions[action].id;
            for (auto &c : key)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            saveValue("keys", key.c_str(), quoted(text));
        }

        void open(bool on, const char *why)
        {
            if (g_open == on)
                return;
            g_open = on;
            g_captureAction = -1;
            g_padCapture = -1;
            g_restartAsk = false;
            tek_live::menuOpen().store(on, std::memory_order_relaxed);
            host_input::setMenuOpen(on);
            if (on)
            {
                g_openedAt = GetTime();
                g_focusPage = true;
            }
            std::fprintf(stderr, "[menu] %s (%s)\n", on ? "open: the game holds still" : "closed", why);
        }

        // ---- the pages ------------------------------------------------------------------------------------------------
        void pageDisplay()
        {
            tek_live::Values &live = tek_live::values();
            beginRows();

            row("Shape", "Gameplay and cutscenes at 16:9 or 21:9 show more at the sides (menus and movies stay 4:3). "
                         "Stretch fills the window.");
            {
                int shape = live.stretch.load() ? 3 : live.wideAspect.load() > 2.0f ? 2 : live.wideAspect.load() > 1.4f ? 1 : 0;
                if (combo("##shape", &shape, {"4:3 (as on the PS2)", "Widescreen 16:9", "Ultrawide 21:9", "Stretch to the window"}))
                {
                    live.stretch = shape == 3;
                    live.wideAspect = shape == 1 ? 16.0f / 9.0f : shape == 2 ? 21.0f / 9.0f : 0.0f;
                    saveValue("display", "shape", quoted(shape == 0 ? "4:3" : shape == 1 ? "widescreen" : shape == 2 ? "ultrawide" : "stretch"));
                }
            }

            row("Field of view", "How wide the view is, in percent of the game's own (higher sees more).");
            {
                int fov = live.fov.load();
                if (ImGui::SliderInt("##fov", &fov, 80, 130, "%d%%"))
                    live.fov = fov;
                if (ImGui::IsItemDeactivatedAfterEdit())
                    saveValue("display", "fov", std::to_string(live.fov.load()));
            }

            row("HUD position", "Widescreen: 0% keeps the health bar and the rest at the screen's edges, 100% puts them where "
                                  "they are on a 4:3 screen (nearer the middle; handy on very wide screens).");
            {
                int inset = live.hudInset.load();
                if (ImGui::SliderInt("##hudinset", &inset, 0, 100, "%d%%"))
                    live.hudInset = inset;
                if (ImGui::IsItemDeactivatedAfterEdit())
                    saveValue("display", "hud_inset", std::to_string(live.hudInset.load()));
            }
            row("HUD size", "The health bar, ammo and score: smaller or bigger, each from its own corner.");
            {
                int scale = live.hudScale.load();
                if (ImGui::SliderInt("##hudscale", &scale, 50, 150, "%d%%"))
                    live.hudScale = scale;
                if (ImGui::IsItemDeactivatedAfterEdit())
                    saveValue("display", "hud_scale", std::to_string(live.hudScale.load()));
            }
            row("HUD opacity", "The same parts: lower lets you see more of the game through them.");
            {
                int opacity = live.hudOpacity.load();
                if (ImGui::SliderInt("##hudopacity", &opacity, 20, 100, "%d%%"))
                    live.hudOpacity = opacity;
                if (ImGui::IsItemDeactivatedAfterEdit())
                    saveValue("display", "hud_opacity", std::to_string(live.hudOpacity.load()));
            }
            row("Show the HUD", "Off hides the health bar, ammo and score (prompts, the pause menu and subtitles stay).");
            {
                bool shown = live.hudVisible.load();
                if (toggle("##hudshown", &shown))
                {
                    live.hudVisible = shown;
                    saveValue("display", "hud", shown ? "true" : "false");
                }
            }
            row("Screenshot key (F12)", "F12 saves a picture of the screen in the Screenshots folder beside the game.");
            {
                bool on = live.screenshotKey.load();
                if (toggle("##shotkey", &on))
                {
                    live.screenshotKey = on;
                    saveValue("display", "screenshot_key", on ? "true" : "false");
                }
            }

            row("Blurred sides", "The title, menus, loading screens and movies are 4:3. On: a blurred copy of the picture fills the "
                                 "sides. Off: black.");
            {
                bool on = live.blurSides.load();
                if (toggle("##blursides", &on))
                {
                    live.blurSides = on;
                    saveValue("display", "blur_sides", on ? "true" : "false");
                }
            }

            row("Picture filter", "CRT: the lines of an old TV. Color help: shifts the colors you see less well into ones you see "
                                    "better. (Picture path Copy only.)");
            {
                int filter = live.pictureFilter.load();
                if (combo("##pfilter", &filter, {"None", "CRT (TV lines)", "Color help: red-weak", "Color help: green-weak", "Color help: blue-weak"}))
                {
                    live.pictureFilter = filter;
                    const char *names[] = {"none", "crt", "red_weak", "green_weak", "blue_weak"};
                    saveValue("display", "picture_filter", quoted(names[filter]));
                }
            }
            row("FPS counter", "Frames per second in the top-left corner.");
            {
                bool on = live.fpsCounter.load();
                if (toggle("##fps", &on))
                {
                    live.fpsCounter = on;
                    saveValue("display", "fps_counter", on ? "true" : "false");
                }
            }

            // v1.0.11 item 21: Window, Monitor and VSync change at once (the window's thread applies them, applyWindowLive);
            // a fullscreen start keeps the tag (its screen mode is set at start)
            const bool fullscreenStart = ps2_host_settings::get().mode == ps2_host_settings::WindowMode::Fullscreen;
            row("Window", "Borderless: a frameless window the size of the screen.", fullscreenStart && g_now.mode != g_start.mode);
            if (combo("##mode", &g_now.mode, {"Window", "Borderless"}))
            {
                saveValue("display", "mode", quoted(g_now.mode == 0 ? "window" : "borderless"));
                if (!g_appMode)
                    live.wantMode = g_now.mode;
            }

            // TeKComps (Dec 7, TeK: "players can pick their monitor"): which monitor the game opens on, next start
            row("Monitor", "Which monitor the game is on. If it isn't plugged in, the game opens on the main one.",
                fullscreenStart && g_now.monitor != g_start.monitor);
            {
                const int count = std::max(1, GetMonitorCount());
                std::vector<std::string> names;
                for (int i = 0; i < std::max(count, g_now.monitor + 1); ++i)
                {
                    char text[160];
                    if (i < count)
                        std::snprintf(text, sizeof(text), "%d%s: %dx%d, %d Hz", i + 1, i == 0 ? " (main)" : "", GetMonitorWidth(i),
                                      GetMonitorHeight(i), GetMonitorRefreshRate(i));
                    else
                        std::snprintf(text, sizeof(text), "%d: not plugged in (the main one is used)", i + 1);
                    names.push_back(text);
                }
                std::vector<const char *> items;
                for (const std::string &n : names)
                    items.push_back(n.c_str());
                if (combo("##monitor", &g_now.monitor, items))
                {
                    saveValue("display", "monitor", std::to_string(g_now.monitor + 1));
                    if (!g_appMode)
                        live.wantMonitor = g_now.monitor;
                    std::fprintf(stderr, "[menu] monitor: %d\n", g_now.monitor + 1);
                }
            }

            // Direct present: PCSX2 owns that picture's swapchain, so its vsync waits for the next start
            row("VSync", "Wait for the screen before showing each picture (no tearing).", g_start.present == 1 && g_now.vsync != g_start.vsync);
            if (toggle("##vsync", &g_now.vsync))
            {
                saveValue("display", "vsync", g_now.vsync ? "true" : "false");
                if (!g_appMode)
                    live.wantVsync = g_now.vsync ? 1 : 0;
            }

            // the refresh rate is used only by Fullscreen (Window and Borderless keep the desktop's): shown only there
            if (fullscreenStart)
            {
            row("Refresh rate", "Automatic: the screen's rate when it suits the game's 60 frames a second.",
                g_now.refresh != g_start.refresh);
            {
                std::vector<const char *> items = {"Automatic", "Smoothest (a multiple of 60 Hz)", "The screen's own"};
                std::string fixed;
                if (g_start.refresh == 3)
                {
                    fixed = std::to_string(g_start.refreshHz) + " Hz";
                    items.push_back(fixed.c_str());
                }
                if (combo("##refresh", &g_now.refresh, items))
                    saveValue("display", "refresh_rate",
                              g_now.refresh == 0 ? quoted("automatic") : g_now.refresh == 1 ? quoted("smoothest")
                                               : g_now.refresh == 2 ? std::string("0") : std::to_string(g_start.refreshHz));
            }
            }

            row("TeK splash", "The TeK logo while the game starts (any key skips it). Next start.");
            if (toggle("##splash", &g_now.splash))
                saveValue("display", "splash", g_now.splash ? "true" : "false");

            endRows();
        }

        void pagePerformance()
        {
            tek_live::Values &live = tek_live::values();
            const float s = uiScale();
            {
                // the measurements, as a card
                const int fps = live.measuredFps.load();
                ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard);
                ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 13.0f * s);
                ImGui::BeginChild("now", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY);
                ImGui::PushStyleColor(ImGuiCol_Text, kDim);
                ImGui::TextUnformatted("LAST SECOND BEFORE THIS MENU OPENED");
                ImGui::PopStyleColor();
                ImGui::PushFont(g_semibold, ImGui::GetStyle().FontSizeBase * 1.6f);
                ImGui::PushStyleColor(ImGuiCol_Text, fps >= 58 ? kGreen : kAmber);
                ImGui::Text("%d FPS", fps);
                ImGui::PopStyleColor();
                ImGui::SameLine(0.0f, 40.0f * s);
                ImGui::PushStyleColor(ImGuiCol_Text, kText);
                ImGui::Text("%.1f ms average", live.frameMsAverage.load());
                ImGui::SameLine(0.0f, 40.0f * s);
                ImGui::Text("%.1f ms slowest", live.frameMsWorst.load());
                ImGui::PopStyleColor();
                ImGui::PopFont();
                ImGui::EndChild();
                ImGui::PopStyleVar();
                ImGui::PopStyleColor();
                ImGui::Dummy(ImVec2(0.0f, 6.0f * s));
            }
            beginRows();
            row("Frame rate lock", "30: a new picture every 1/30 s, evenly spaced (steadier when the game can't hold 60).");
            {
                int lock = live.fpsLock.load() == 30 ? 1 : 0;
                if (combo("##lock", &lock, {"Off (up to 60)", "30 frames a second"}))
                {
                    live.fpsLock = lock ? 30 : 0;
                    saveValue("display", "fps_lock", lock ? "30" : "0");
                }
            }
            row("Game clock", "120 Hz lets the game draw up to 120 frames a second; gameplay can't hold it yet (a test).");
            {
                int clock = g_now.clockHz >= 120 ? 1 : 0;
                if (combo("##clock", &clock, {"60 Hz (normal)", "120 Hz (test)"}))
                {
                    g_now.clockHz = clock ? 120 : 60;
                    live.clockHz = g_now.clockHz; // live (v1.0.11 item 21)
                    saveValue("performance", "game_clock_hz", std::to_string(g_now.clockHz));
                }
            }
            endRows();
        }

        void pageGraphics()
        {
            // v1.0.7 (TeK, Dec 10: "EXPLAIN WHY THE SETTINGS ARE SET AND HOW THEY CAN CHANGE AND WHAT CAN HAPPEN")
            {
                const float s = uiScale();
                ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard);
                ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 13.0f * s);
                ImGui::BeginChild("gfxwhy", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY);
                ImGui::PushFont(g_semibold, 19.0f * s);
                ImGui::TextUnformatted("Why these settings, and what changing them does");
                ImGui::PopFont();
                ImGui::PushStyleColor(ImGuiCol_Text, kDim);
                ImGui::TextWrapped("They were set for your kind of graphics card at the first start (the \"Your graphics card\" "
                                   "screen): what was tested to work on it. AMD: tested on a Radeon RX 9070 XT. NVIDIA and Intel: "
                                   "the safest settings (Direct3D 11, Copy, 3x or 2x), and on NVIDIA HD textures are OFF for now "
                                   "because they break most textures there.");
                ImGui::TextWrapped("Change any of them below. Most need a restart: \"restart to apply\" shows after a change, and Restart now at the bottom does it. If the picture "
                                   "breaks, the game crashes or runs slowly after a change: turn Safe mode on (or the setting "
                                   "back), then restart. Higher resolution and HD textures cost more of your graphics card. "
                                   "Your settings are kept when you update.");
                ImGui::PopStyleColor();
                ImGui::EndChild();
                ImGui::PopStyleVar();
                ImGui::PopStyleColor();
                ImGui::Dummy(ImVec2(0.0f, 6.0f * s));
            }
            beginRows();
            row("Graphics API", "PCSX2's renderer on Direct3D 11 or Vulkan (both look and run the same here).",
                g_now.backend != g_start.backend);
            if (combo("##api", &g_now.backend, {"Direct3D 11", "Vulkan"}))
                saveValue("graphics", "backend", quoted(g_now.backend ? "vulkan" : "d3d11"));

            row("Picture path", "Direct: PCSX2 shows the picture itself (less work each frame, less lag; new). Copy: through the CPU (tested longest).",
                g_now.present != g_start.present);
            if (combo("##present", &g_now.present, {"Copy (as before)", "Direct (faster, new)"}))
                saveValue("graphics", "present", quoted(g_now.present ? "direct" : "copy"));

            // v1.0.6 (NVIDIA glitch study): Safe mode without editing settings.toml. On: [graphics] safe_mode = true,
            // the next starts use the simplest graphics (ps2_host_settings.cpp) until it's turned off; the other
            // settings stay in the file as they are.
            row("Safe mode", "The simplest graphics, for when the picture looks broken or the game crashes: Direct3D 11, Copy, "
                             "2x, no HD textures, no extras. Your other settings are kept: turn it off to use them again.",
                g_now.safeMode != g_start.safeMode);
            if (toggle("##safemode", &g_now.safeMode))
                saveValue("graphics", "safe_mode", g_now.safeMode ? "true" : "false");
            if (g_start.safeMode && g_now.safeMode)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, kAmber);
                ImGui::TextWrapped("Safe mode is on: the game uses Direct3D 11, Copy, 2x and no HD right now. The settings below "
                                   "are your saved ones: changes are kept and used when you turn Safe mode off.");
                ImGui::PopStyleColor();
            }

            row("Internal resolution", "How sharp the 3-D is: times the PS2's 640 x 448. Higher costs more each frame. For 5x and up set Picture path to Direct.",
                g_now.resolution != g_start.resolution);
            {
                char shown[48];
                std::snprintf(shown, sizeof(shown), "%dx  (%d x %d)", g_now.resolution, 640 * g_now.resolution, 448 * g_now.resolution);
                if (ImGui::SliderInt("##res", &g_now.resolution, 2, 8, shown))
                    g_now.resolution = std::clamp(g_now.resolution, 2, 8);
                if (ImGui::IsItemDeactivatedAfterEdit())
                    saveValue("graphics", "internal_resolution", std::to_string(g_now.resolution));
                if (g_now.resolution >= 5 && g_now.present == 0 && !g_now.frameGen) // v1.0.11 item 17 (frame generation needs Copy)
                {
                    ImGui::PushStyleColor(ImGuiCol_Text, kAmber);
                    ImGui::TextUnformatted("Set Picture path to Direct for this size (Copy moves every big picture through memory).");
                    ImGui::PopStyleColor();
                }
            }

            row("HD textures", "Redrawn sharp fonts and HUD. Off: the game's own textures (with the PC key prompts). Next start. "
                         "NVIDIA cards: known to break textures for now, keep it off.",
                g_now.hdTextures != g_start.hdTextures);
            if (toggle("##hdtex", &g_now.hdTextures))
                saveValue("graphics", "hd_textures", g_now.hdTextures ? "true" : "false");

            row("HD level textures", "Also the sharper walls, signs and floors (4,588 pictures), from the GPU-ready pack "
                                     "(textures-hd-bc7). Without that folder the PNG pack is used, which costs input lag "
                                     "(220 ms instead of 70 measured). Next start.",
                g_now.hdLevel != g_start.hdLevel);
            if (toggle("##hdlevel", &g_now.hdLevel))
                saveValue("graphics", "hd_level_textures", g_now.hdLevel ? "true" : "false");

            row("Low latency", "At most one frame waits for the screen, so the game answers your mouse and keys sooner. "
                               "Leave on unless the picture stutters.");
            {
                tek_live::Values &live = tek_live::values();
                bool on = live.lowLatency.load();
                if (toggle("##lowlat", &on))
                {
                    live.lowLatency = on;
                    saveValue("graphics", "low_latency", on ? "true" : "false");
                }
            }

            // AMD FSR 4 / frame generation: only through the Vulkan output (tek_vk_output.h); off by default (TeK, Dec 5)
            const std::string fgBlock = tek_vkout::frameGenUnavailable();
            row("Picture output", "Vulkan: TeKComps' own output, needed for AMD FSR 4 and frame generation (newer, off by "
                                  "default). Normal: as before. Next start.",
                g_now.output != g_start.output);
            {
                int output = g_now.output;
                if (combo("##output", &output, {"Normal", "Vulkan (for FSR 4)"}))
                    setOutput(output);
            }
            const bool vk = g_now.output == 1 && g_now.present == 0;
            // v1.0.6: FSR 4 is AMD's (its DLLs never load on NVIDIA / Intel)
            const std::string amdBlock = tek_vkout::amdOnlyUnavailable();
            ImGui::BeginDisabled(!vk || !amdBlock.empty());
            const std::string fsrLabel = !amdBlock.empty() ? "FSR 4 upscaling (" + amdBlock + ")"
                                         : vk ? std::string("FSR 4 upscaling")
                                              : std::string("FSR 4 upscaling (needs Picture output: Vulkan, Picture path: Copy)");
            row(fsrLabel.c_str(),
                "AMD's AI upscaler sharpens the picture to your screen. Best on Radeon RX 7000 / 9000 (others get FSR 3.1). "
                "The mode sets how sharp the game draws before it. Next start.",
                g_now.fsr4 != g_start.fsr4 || g_now.fsrQuality != g_start.fsrQuality);
            if (toggle("##fsr4", &g_now.fsr4))
                saveValue("graphics", "fsr4", g_now.fsr4 ? "true" : "false");
            ImGui::SameLine(0.0f, 14.0f * uiScale());
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (combo("##fsrq", &g_now.fsrQuality, {"Native AA", "Quality", "Balanced", "Performance", "Ultra performance"}))
            {
                const char *q[] = {"native", "quality", "balanced", "performance", "ultra_performance"};
                saveValue("graphics", "fsr4_quality", quoted(q[g_now.fsrQuality]));
            }
            ImGui::EndDisabled();
            // Dec 7 night (TeK): frame generation can be turned on from any output: it switches the Vulkan output on
            // (and the Copy picture path it needs) and says so. Greyed out, with the reason, only when Vulkan can't
            // start on this PC or frame generation can't run here.
            const std::string vkBlock = tek_vkout::vulkanUnavailable();
            const std::string fgWhy = !vkBlock.empty() ? vkBlock : fgBlock;
            const bool fgOk = fgWhy.empty();
            ImGui::BeginDisabled(!fgOk);
            const std::string fgLabel = !fgWhy.empty() ? "Frame generation (" + fgWhy + ")" : std::string("Frame generation");
            row(fgLabel.c_str(), "AMD makes a picture between each two of the game's: smoother motion (120 pictures a second "
                                 "from the game's 60), about 3 ms more lag (AMD Anti-Lag 2 turns on with it). It uses the "
                                 "Vulkan picture output, which turns on with it. Next start.",
                g_now.frameGen != g_start.frameGen);
            {
                bool fg = g_now.frameGen;
                if (toggle("##fg", &fg))
                    setFrameGen(fg);
            }
            ImGui::EndDisabled();
            endRows();
            ImGui::Dummy(ImVec2(0.0f, 8.0f * uiScale()));
            if (!g_fgNote.empty())
            {
                ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted(g_fgNote.c_str());
                ImGui::PopTextWrapPos();
                ImGui::PopStyleColor();
            }
            ImGui::PushStyleColor(ImGuiCol_Text, kDim);
            ImGui::PushTextWrapPos(0.0f);
            const std::string status = "Now: " + tek_vkout::statusLine();
            ImGui::TextUnformatted(status.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        }

        void pageControls()
        {
            tek_live::Values &live = tek_live::values();
            const float s = uiScale();
            beginRows();
            row("Mouse sensitivity", "How far the view turns for the same mouse move.");
            {
                float v = live.mouseSens.load();
                if (ImGui::SliderFloat("##sens", &v, 0.1f, 5.0f, "%.2f"))
                    live.mouseSens = std::clamp(v, 0.05f, 20.0f);
                if (ImGui::IsItemDeactivatedAfterEdit())
                    saveValue("controls", "mouse_sensitivity", number(live.mouseSens.load()));
            }
            row("Aim sensitivity", "While aiming (right click): this times the mouse sensitivity.");
            {
                float v = live.aimSens.load();
                if (ImGui::SliderFloat("##aim", &v, 0.1f, 2.0f, "%.2f"))
                    live.aimSens = std::clamp(v, 0.05f, 5.0f);
                if (ImGui::IsItemDeactivatedAfterEdit())
                    saveValue("controls", "mouse_aim_sensitivity", number(live.aimSens.load()));
            }
            row("Invert mouse Y", "Moving the mouse forward looks down.");
            {
                bool on = live.invertY.load();
                if (toggle("##invert", &on))
                {
                    live.invertY = on;
                    saveValue("controls", "mouse_invert_y", on ? "true" : "false");
                }
            }
            row("Aim", "Toggle: a click of the aim key turns aiming on or off (the game's own way). Hold: aim only while "
                       "the key is held.");
            {
                int hold = live.aimHold.load() ? 1 : 0;
                if (combo("##aimhold", &hold, {"Toggle", "Hold"}))
                {
                    live.aimHold = hold == 1;
                    saveValue("controls", "aim_hold", hold ? "true" : "false");
                }
            }
            row("Mouse acceleration", "Off: the mouse is read raw, so the same move always turns the same amount.");
            ImGui::PushStyleColor(ImGuiCol_Text, kDim);
            ImGui::TextUnformatted("Off (raw mouse input)");
            ImGui::PopStyleColor();
            // v1.0.10: both take effect at once (they needed a restart before)
            row("Mouse look", "Camera: the mouse turns Frank's own aim, 1:1. Stick: the mouse acts as the right stick.");
            if (combo("##look", &g_now.mouseLook, {"Camera (1:1)", "Stick"}))
            {
                live.mouseLookStick = g_now.mouseLook == 1;
                saveValue("controls", "mouse_look", quoted(g_now.mouseLook ? "stick" : "camera"));
            }
            // controller-only: shown only while a controller is plugged in (TeK, Dec 5 night)
            if (live.controllerConnected.load(std::memory_order_relaxed))
            {
                row("Controller vibration", "Player 1's controller vibrates.");
                bool on = ps2_host_settings::get().vibration[0];
                if (toggle("##rumble", &on))
                {
                    ps2_host_settings::edit().vibration[0] = on;
                    saveValue("controls", "vibration_1", on ? "true" : "false");
                    if (!on)
                        ps2_pad_rumble::stopAll(); // Dec 9 (v1.0.3): off at once, not at the game's next motor change
                }
            }
            row("Keyboard plays as", "Which player the keyboard and mouse control.");
            if (combo("##kbplayer", &g_now.keyboardPlayer, {"Nobody", "Player 1", "Player 2", "Player 3", "Player 4"}))
            {
                live.keyboardPlayer = g_now.keyboardPlayer;
                saveValue("controls", "keyboard", std::to_string(g_now.keyboardPlayer));
            }
            endRows();

            // the keys
            ImGui::Dummy(ImVec2(0.0f, 10.0f * s));
            ImGui::PushFont(g_semibold, ImGui::GetStyle().FontSizeBase * 1.15f);
            ImGui::TextUnformatted("Keys");
            ImGui::PopFont();
            ImGui::PushStyleColor(ImGuiCol_Text, kDim);
            ImGui::TextUnformatted("Set replaces, Add keeps the old one too. Changes work at once.");
            ImGui::PopStyleColor();
            ImGui::Dummy(ImVec2(0.0f, 4.0f * s));
            if (ImGui::BeginTable("keys", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX))
            {
                ImGui::TableSetupColumn("action", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("bound", ImGuiTableColumnFlags_WidthStretch, 1.1f);
                ImGui::TableSetupColumn("buttons", ImGuiTableColumnFlags_WidthFixed, 250.0f * s);
                for (int a = 0; a < kActionCount; ++a)
                {
                    ImGui::PushID(a);
                    ImGui::TableNextRow(ImGuiTableRowFlags_None, 40.0f * s);
                    ImGui::TableSetColumnIndex(0);
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(kActions[a].name);
                    ImGui::TableSetColumnIndex(1);
                    ImGui::AlignTextToFramePadding();
                    const std::string bound = currentBinding(a);
                    if (g_captureAction == a)
                    {
                        ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
                        ImGui::TextUnformatted(g_captureAdd ? "Press a key to add...  (Esc: cancel)" : "Press a key...  (Esc: cancel)");
                        ImGui::PopStyleColor();
                    }
                    else
                    {
                        ImGui::PushStyleColor(ImGuiCol_Text, bound == kActions[a].defaults ? kDim : kText);
                        ImGui::TextUnformatted(shownBinding(bound).c_str());
                        ImGui::PopStyleColor();
                    }
                    ImGui::TableSetColumnIndex(2);
                    if (ImGui::SmallButton("Set"))
                    {
                        g_captureAction = a;
                        g_captureAdd = false;
                        g_captureFrames = 0;
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Add"))
                    {
                        g_captureAction = a;
                        g_captureAdd = true;
                        g_captureFrames = 0;
                    }
                    ImGui::SameLine();
                    ImGui::BeginDisabled(bound == kActions[a].defaults);
                    if (ImGui::SmallButton("Default"))
                        setBinding(a, kActions[a].defaults);
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::Dummy(ImVec2(0.0f, 6.0f * s));
            if (ImGui::Button("All keys to default"))
                for (int a = 0; a < kActionCount; ++a)
                    if (currentBinding(a) != kActions[a].defaults)
                        setBinding(a, kActions[a].defaults);

            // v1.0.11 item 20: the controller's buttons
            ImGui::Dummy(ImVec2(0.0f, 14.0f * s));
            ImGui::PushFont(g_semibold, ImGui::GetStyle().FontSizeBase * 1.15f);
            ImGui::TextUnformatted("Controller buttons");
            ImGui::PopFont();
            ImGui::PushStyleColor(ImGuiCol_Text, kDim);
            ImGui::TextUnformatted("Set, then press the controller button. A button in use swaps with it. Start and Select "
                                   "stay as they are. Changes work at once.");
            ImGui::PopStyleColor();
            ImGui::Dummy(ImVec2(0.0f, 4.0f * s));
            const tek_pad_map::Map padMap = tek_pad_map::current();
            if (ImGui::BeginTable("padbuttons", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX))
            {
                ImGui::TableSetupColumn("action", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("bound", ImGuiTableColumnFlags_WidthStretch, 1.1f);
                ImGui::TableSetupColumn("buttons", ImGuiTableColumnFlags_WidthFixed, 250.0f * s);
                for (int g = 0; g < tek_pad_map::kCount; ++g)
                {
                    // the game button's name from the Keys table ("Fire (R1)"), else its PS2 name
                    std::string name = tek_pad_map::kGame[g];
                    for (int a = 0; a < kActionCount; ++a)
                        if (std::strcmp(kActions[a].id, tek_pad_map::kGame[g]) == 0)
                            name = kActions[a].name;
                    if (name == "UP" || name == "DOWN" || name == "LEFT" || name == "RIGHT")
                        name = "D-pad " + std::string(name == "UP" ? "up" : name == "DOWN" ? "down" : name == "LEFT" ? "left" : "right");
                    ImGui::PushID(1000 + g);
                    ImGui::TableNextRow(ImGuiTableRowFlags_None, 40.0f * s);
                    ImGui::TableSetColumnIndex(0);
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(name.c_str());
                    ImGui::TableSetColumnIndex(1);
                    ImGui::AlignTextToFramePadding();
                    if (g_padCapture == g)
                    {
                        ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
                        ImGui::TextUnformatted("Press a controller button...  (Esc: cancel)");
                        ImGui::PopStyleColor();
                    }
                    else
                    {
                        ImGui::PushStyleColor(ImGuiCol_Text, padMap[g] == g ? kDim : kText);
                        ImGui::TextUnformatted(padButtonName(padMap[g]));
                        ImGui::PopStyleColor();
                    }
                    ImGui::TableSetColumnIndex(2);
                    if (ImGui::SmallButton("Set"))
                    {
                        g_padCapture = g;
                        g_padCaptureArmed = false;
                        g_padNavHeld = true;
                    }
                    ImGui::SameLine();
                    ImGui::BeginDisabled(padMap[g] == g);
                    if (ImGui::SmallButton("Default"))
                        setPadButton(g, g);
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::Dummy(ImVec2(0.0f, 6.0f * s));
            if (ImGui::Button("All buttons to default"))
                for (int g = 0; g < tek_pad_map::kCount; ++g)
                    if (tek_pad_map::current()[g] != g)
                        setPadButton(g, g);
        }

        void pageAudio()
        {
            tek_live::Values &live = tek_live::values();
            beginRows();
            row("Volume", "The game's own volume (not Windows').");
            {
                int v = live.volume.load();
                if (ImGui::SliderInt("##volume", &v, 0, 100, "%d%%"))
                    live.volume = std::clamp(v, 0, 100);
                if (ImGui::IsItemDeactivatedAfterEdit())
                    saveValue("sound", "volume", std::to_string(live.volume.load()));
            }
            row("Mute in background", "Silent while another window is in front.");
            {
                bool on = live.muteInBackground.load();
                if (toggle("##mutebg", &on))
                {
                    live.muteInBackground = on;
                    saveValue("sound", "mute_in_background", on ? "true" : "false");
                }
            }
            row("Achievement sound", "The sound when you earn an achievement: the game's own popup sound, a soft chime, or "
                "none.");
            if (combo("##achsound", &g_now.achievementSound, {"Game sound", "Chime", "Off"}))
            {
                live.achievementSound = g_now.achievementSound; // live (v1.0.11 item 21)
                saveValue("sound", "achievement_sound",
                          quoted(g_now.achievementSound == 1 ? "chime" : g_now.achievementSound == 2 ? "off" : "game"));
            }
            endRows();
        }

        void pageGameplay()
        {
            tek_live::Values &live = tek_live::values();
            beginRows();
            row("Pause in background", "The game holds still while another window is in front.");
            {
                bool on = live.pauseInBackground.load();
                if (toggle("##pausebg", &on))
                {
                    live.pauseInBackground = on;
                    saveValue("gameplay", "pause_in_background", on ? "true" : "false");
                }
            }
            row("PC words and key icons",
                "While you use the keyboard and mouse, the game's words and button icons name your PC keys (Press E, "
                "W A S D ...); a controller brings back the controller's. Off: always the controller's. The words are in "
                "tekcomps\\pc-words.txt.");
            {
                bool on = live.pcWords.load();
                if (toggle("##pcnames", &on))
                {
                    live.pcWords = on;
                    g_now.pcButtonNames = on;
                    saveValue("gameplay", "pc_button_names", on ? "true" : "false");
                }
            }
            // TeKComps (Dec 7): PlayStation or Xbox button icons for a controller (TeK: "auto-detect + manual override")
            row("Controller button icons",
                "Which button icons the game shows while you play with a controller. Automatic: PlayStation icons for a "
                "PlayStation controller (DualShock, DualSense), Xbox icons for the others.");
            {
                int index = tek_live::values().padIcons.load();
                if (combo("##padicons", &index, {"Automatic", "Xbox", "PlayStation"}))
                {
                    tek_live::values().padIcons = index;
                    saveValue("gameplay", "controller_icons", quoted(index == 1 ? "xbox" : index == 2 ? "playstation" : "auto"));
                    std::fprintf(stderr, "[menu] controller icons: %s\n", index == 1 ? "Xbox" : index == 2 ? "PlayStation" : "automatic");
                }
            }
            row("Skip the intro movie", "The game starts at its title screen (the movie still plays from Extras). Next start.");
            if (toggle("##skipintro", &g_now.skipIntro))
                saveValue("gameplay", "skip_intro", g_now.skipIntro ? "true" : "false");
            // TeKComps (Dec 7): the version chosen on the first start, changeable here (tek_content.h)
            row("Version",
                "Original (uncensored): full color, no black-and-white filter in special interrogation kills, and their "
                "extra blood effects. Standard (as released): the black-and-white filter. The filter changes at once; "
                "the blood effects and the gory Extras video follow at the next start. Contains graphic violence.",
                g_now.contentVersion != g_start.contentVersion);
            {
                int index = tek_live::values().contentVersion.load() == 2 ? 0 : 1;
                if (combo("##version", &index, {"Original (uncensored)", "Standard (as released)"}))
                {
                    const int version = index == 0 ? 2 : 1;
                    tek_live::values().contentVersion = version;
                    g_now.contentVersion = version;
                    saveValue("gameplay", "content_version", quoted(version == 2 ? "original" : "standard"));
                    std::fprintf(stderr, "[menu] version: %s\n", version == 2 ? "Original" : "Standard");
                }
            }
            row("Unlock all bonus content",
                "Every Extras item is open: comics, concept art, criminals, the armory, movies and trailers (with the cut "
                "videos the disc still has). Cheats stay as you earned them (the game keeps those in your save). Your "
                "save is not changed. Next start.",
                g_now.unlockExtras != g_start.unlockExtras);
            if (toggle("##unlockextras", &g_now.unlockExtras))
            {
                tek_live::values().unlockExtras = g_now.unlockExtras;
                saveValue("gameplay", "unlock_all_extras", g_now.unlockExtras ? "true" : "false");
            }
            endRows();
        }

        // ---- the first start's version choice (TeK, Dec 7) -------------------------------------------------------------
        // A content warning and two cards, Original and Standard, nothing chosen until the player picks one; then
        // Continue. The game waits meanwhile (tek_live::choiceOpen, and the game's tables wait in punisher_overrides).
        // Saved as [gameplay] content_version; F1 > Gameplay changes it later.
        // Tests: TEK_CHOICE_SHOT=<file.png> saves a picture 1.5 s after it appears (TEK_CHOICE_SHOT_PICKED=<file.png> one
        // with a card picked), TEK_CHOICE_PICK_AT=<s>:original|standard picks and continues that many seconds in.
        int g_choicePicked = 0;      // 0 none yet, 1 Standard, 2 Original
        double g_choiceShownAt = -1.0;
        bool g_choiceShot = false, g_choicePickedShot = false;
        double g_choicePickedAt = -1.0;

        // v1.0.6: the graphics card screen comes first when the launcher asks for it (see "graphics card choice" below)
        bool g_gpuNeeded = false;
        double g_skipAge = -1.0; // the movie skip hint (see "the achievement toast" below): seconds since it may show

        bool versionNeeded()
        {
            return !g_appMode && tek_live::values().contentVersion.load(std::memory_order_relaxed) == 0;
        }

        // a first-start screen is up (the graphics card, then the version): the game waits
        bool choiceNeeded() { return g_gpuNeeded || versionNeeded(); }

        void chooseVersion(int version, const char *why)
        {
            tek_live::values().contentVersion = version;
            g_start.contentVersion = g_now.contentVersion = version;
            saveValue("gameplay", "content_version", quoted(version == 2 ? "original" : "standard"));
            tek_live::choiceOpen().store(false, std::memory_order_relaxed);
            host_input::setMenuOpen(false);
            std::fprintf(stderr, "[menu] version chosen: %s (%s)\n", version == 2 ? "Original" : "Standard", why);
        }

        // one big card: its name, what it is, picked or not
        bool versionCard(const char *id, const char *title, const char *tag, const char *text, bool picked, float w, float h)
        {
            const float s = uiScale();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const bool pressed = ImGui::InvisibleButton(id, ImVec2(w, h));
            const bool hovered = ImGui::IsItemHovered() || ImGui::IsItemFocused();
            ImDrawList *dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(picked ? kCardActive : hovered ? kCardHover : kCard), 16.0f * s);
            dl->AddRect(p, ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(picked ? kAccent : kAccentSoft), 16.0f * s, 0,
                        picked ? 3.0f * s : 1.0f * s);
            const float pad = 22.0f * s;
            // the round mark: filled when picked
            const ImVec2 dot(p.x + w - pad - 12.0f * s, p.y + pad + 12.0f * s);
            dl->AddCircle(dot, 12.0f * s, ImGui::GetColorU32(picked ? kAccent : kDim), 0, 2.0f * s);
            if (picked)
                dl->AddCircleFilled(dot, 7.0f * s, ImGui::GetColorU32(kAccent));
            dl->AddText(g_semibold, 30.0f * s, ImVec2(p.x + pad, p.y + pad), ImGui::GetColorU32(kText), title);
            dl->AddText(g_regular, 17.0f * s, ImVec2(p.x + pad, p.y + pad + 38.0f * s), ImGui::GetColorU32(kAccent), tag);
            dl->AddText(g_regular, 18.0f * s, ImVec2(p.x + pad, p.y + pad + 72.0f * s), ImGui::GetColorU32(kDim), text, nullptr,
                        w - pad * 2.0f);
            return pressed;
        }

        void drawChoice()
        {
            const ImGuiIO &io = ImGui::GetIO();
            const float s = uiScale();
            if (g_choiceShownAt < 0.0)
                g_choiceShownAt = GetTime();
            ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(8, 8, 10, 245));
            const ImVec2 size(std::min(io.DisplaySize.x * 0.9f, 1120.0f * s), std::min(io.DisplaySize.y * 0.9f, 610.0f * s));
            ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            ImGui::SetNextWindowSize(size, ImGuiCond_Always);
            const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                           ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                           ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
            if (ImGui::Begin("TeKComps version", nullptr, flags))
            {
                loadLogos();
                if (g_logoTile.id != 0)
                {
                    const int px = static_cast<int>(56.0f * s);
                    rlImGuiImageSize(&g_logoTile, px, px);
                    ImGui::SameLine(0.0f, 14.0f * s);
                }
                ImGui::BeginGroup();
                ImGui::PushFont(g_semibold, 30.0f * s);
                ImGui::TextUnformatted("Choose your version");
                ImGui::PopFont();
                ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
                ImGui::PushFont(nullptr, 15.0f * s);
                ImGui::TextUnformatted("TEKCOMPS: THE PUNISHER");
                ImGui::PopFont();
                ImGui::PopStyleColor();
                ImGui::EndGroup();
                ImGui::Dummy(ImVec2(0.0f, 8.0f * s));
                // the content warning
                {
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    const float w = ImGui::GetContentRegionAvail().x;
                    const float h = 76.0f * s;
                    ImDrawList *dl = ImGui::GetWindowDrawList();
                    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(rgb(0x3A, 0x26, 0x12)), 12.0f * s);
                    dl->AddRectFilled(p, ImVec2(p.x + 5.0f * s, p.y + h), ImGui::GetColorU32(kAmber), 3.0f * s);
                    dl->AddText(g_semibold, 19.0f * s, ImVec2(p.x + 20.0f * s, p.y + 12.0f * s), ImGui::GetColorU32(kAmber),
                                "CONTENT WARNING");
                    dl->AddText(g_regular, 18.0f * s, ImVec2(p.x + 20.0f * s, p.y + 40.0f * s), ImGui::GetColorU32(kText),
                                "This game shows strong, bloody violence, torture and executions. It is meant for adults.",
                                nullptr, w - 40.0f * s);
                    ImGui::Dummy(ImVec2(w, h));
                }
                ImGui::Dummy(ImVec2(0.0f, 6.0f * s));
                ImGui::PushStyleColor(ImGuiCol_Text, kDim);
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted(
                    "When The Punisher came out in 2005, its most brutal kills (the special interrogations) were turned black "
                    "and white so the game could be sold as Mature instead of Adults Only. The full-color version is still "
                    "inside the game. Pick the one you want to play. You can change it any time in F1 > Gameplay.");
                ImGui::PopTextWrapPos();
                ImGui::PopStyleColor();
                ImGui::Dummy(ImVec2(0.0f, 10.0f * s));

                const float gap = 20.0f * s;
                const float cardW = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
                const float cardH = 230.0f * s;
                if (versionCard("##original", "Original", "UNCENSORED",
                                "Full color during the special interrogation kills (no black-and-white filter), with their "
                                "extra blood effects. The early credits video with cut executions is in Extras.",
                                g_choicePicked == 2, cardW, cardH))
                {
                    g_choicePicked = 2;
                    g_choicePickedAt = GetTime();
                }
                ImGui::SameLine(0.0f, gap);
                if (versionCard("##standard", "Standard", "AS RELEASED",
                                "The game as it was sold: the special interrogation kills fade to a black-and-white picture. "
                                "Everything else is the same.",
                                g_choicePicked == 1, cardW, cardH))
                {
                    g_choicePicked = 1;
                    g_choicePickedAt = GetTime();
                }
                ImGui::Dummy(ImVec2(0.0f, 10.0f * s));
                // Continue: only once a card is picked
                const float bw = 220.0f * s;
                ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - bw);
                ImGui::BeginDisabled(g_choicePicked == 0);
                ImGui::PushStyleColor(ImGuiCol_Button, kAccent);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(kAccent.x * 1.12f, kAccent.y * 1.12f, kAccent.z * 1.12f, 1.0f));
                ImGui::PushFont(g_semibold, 21.0f * s);
                const bool go = ImGui::Button(g_choicePicked == 2 ? "Play Original" : g_choicePicked == 1 ? "Play Standard" : "Pick one",
                                              ImVec2(bw, 50.0f * s));
                ImGui::PopFont();
                ImGui::PopStyleColor(2);
                ImGui::EndDisabled();
                if (go && g_choicePicked != 0)
                    chooseVersion(g_choicePicked, "Continue");
            }
            ImGui::End();
        }

        // ---- the graphics card choice (v1.0.6, TeK, Dec 10: "asking if they got amd or nvidia and set it up best for
        // that system"; in this screen's look, and it says the settings take effect at the next start) ---------------
        // The launcher sets TEK_GPU_ASK=<install>\gpu-presets.txt, TEK_GPU_REMEMBER=<data>\gpu-preset.txt and
        // TEK_GPU_ID=<its card ID> at the first start and when the graphics card changes. One card per [amd] / [nvidia]
        // / [intel] section of that file (tested =, summary =, "section.key = value" lines), the one in this PC picked;
        // or "Keep my settings". The pick is written into settings.toml with F1's own writer; every one of those
        // settings is a next-start setting, so they're used from the next start (the screen says so). Shown before the
        // version choice; the game waits meanwhile (choiceOpen: the first movie waits, punisher_overrides.cpp).
        // Tests: TEK_GPU_PICK_AT=<s>:amd|nvidia|intel|keep picks and continues that many seconds in; TEK_GPU_SHOT=
        // <file.png> a picture 1.5 s after it shows (TEK_GPU_SHOT_PICKED=<file.png> one with a card picked).
        struct GpuPreset
        {
            std::string tested, summary;
            std::vector<ps2_host_settings::Change> values;
        };
        GpuPreset g_gpuPresets[3];                        // AMD, NVIDIA, Intel
        int g_gpuPicked = -1, g_gpuFound = -1;            // 0 AMD, 1 NVIDIA, 2 Intel
        // v1.0.11 item 17: on a screen over 1440 high, AMD / NVIDIA can pick "Sharper (4K)": 5x, Direct picture path
        bool g_gpuSharper = false;
        int gameScreenHeight()
        {
            if (const char *t = env("TEK_TEST_SCREEN_HEIGHT")) // stand-in test: a 4K screen
                return std::atoi(t);
            return GetMonitorHeight(GetCurrentMonitor());
        }
        double g_gpuShownAt = -1.0, g_gpuPickedAt = -1.0;
        bool g_gpuShot = false, g_gpuPickedShot = false;
        const char *const kGpuKeys[3] = {"amd", "nvidia", "intel"};
        const char *const kGpuNames[3] = {"AMD", "NVIDIA", "Intel"};

        void loadGpuChoice()
        {
            const char *file = env("TEK_GPU_ASK");
            if (g_appMode || !file)
                return;
            std::ifstream in(std::filesystem::u8path(file), std::ios::binary);
            if (!in)
            {
                std::fprintf(stderr, "[menu] graphics card choice: can't read %s, not shown\n", file);
                if (!versionNeeded())
                    tek_live::choiceOpen().store(false, std::memory_order_relaxed);
                return;
            }
            auto trimmed = [](std::string t)
            {
                while (!t.empty() && (t.back() == '\r' || t.back() == ' ' || t.back() == '\t'))
                    t.pop_back();
                while (!t.empty() && (t.front() == ' ' || t.front() == '\t'))
                    t.erase(t.begin());
                return t;
            };
            int section = -1;
            std::string line;
            while (std::getline(in, line))
            {
                line = trimmed(line);
                if (line.empty() || line[0] == '#')
                    continue;
                if (line[0] == '[')
                {
                    section = line == "[amd]" ? 0 : line == "[nvidia]" ? 1 : line == "[intel]" ? 2 : -1;
                    continue;
                }
                if (section < 0)
                    continue;
                GpuPreset &p = g_gpuPresets[section];
                if (line.rfind("tested =", 0) == 0)
                    p.tested = trimmed(line.substr(8));
                else if (line.rfind("summary =", 0) == 0)
                    p.summary = trimmed(line.substr(9));
                else
                {
                    const size_t dot = line.find('.'), eq = line.find('=');
                    if (dot != std::string::npos && eq != std::string::npos && dot < eq)
                        p.values.push_back({trimmed(line.substr(0, dot)), trimmed(line.substr(dot + 1, eq - dot - 1)),
                                            trimmed(line.substr(eq + 1))});
                }
            }
            const tek_pc::Gpu &gpu = tek_pc::mainGpu();
            g_gpuFound = gpu.vendor == 0x1002 ? 0 : gpu.vendor == 0x10DE ? 1 : gpu.vendor == 0x8086 ? 2 : -1;
            int cards = 0;
            for (const GpuPreset &p : g_gpuPresets)
                cards += p.values.empty() ? 0 : 1;
            if (cards == 0)
            {
                std::fprintf(stderr, "[menu] graphics card choice: no presets in %s, not shown\n", file);
                if (!versionNeeded())
                    tek_live::choiceOpen().store(false, std::memory_order_relaxed);
                return;
            }
            g_gpuPicked = g_gpuFound >= 0 && !g_gpuPresets[g_gpuFound].values.empty() ? g_gpuFound : -1;
            g_gpuNeeded = true;
            tek_live::choiceOpen().store(true, std::memory_order_relaxed);
            std::fprintf(stderr, "[menu] graphics card choice shown (first start or a new card): this PC has %s (%s), %d cards to pick from\n",
                         gpu.name.c_str(), g_gpuFound >= 0 ? kGpuNames[g_gpuFound] : "unknown", cards);
        }

        // pick: 0-2 a card's settings, -1 keep the settings as they are
        void chooseGpu(int pick, const char *why)
        {
            std::string result;
            if (pick >= 0 && pick < 3 && !g_gpuPresets[pick].values.empty())
            {
                saveValues(g_gpuPresets[pick].values);
                result = std::string("the ") + kGpuKeys[pick] + " preset (player picked " + kGpuNames[pick] +
                         (g_gpuPresets[pick].tested.empty() ? "; not played on that kind of card yet)" : "; tested)");
                if (g_gpuSharper && pick < 2 && gameScreenHeight() > 1440)
                {
                    saveValues({{"graphics", "internal_resolution", "5"}, {"graphics", "present", "\"direct\""},
                                {"graphics", "output", "\"normal\""}, {"graphics", "frame_generation", "false"}});
                    result += "; Sharper (4K): 5x, Direct";
                }
                if (pick != g_gpuFound)
                    result += std::string("; this PC has ") + (g_gpuFound >= 0 ? kGpuNames[g_gpuFound] : "an unknown card");
            }
            else
                result = "settings kept as they are (player chose that)";
            // remembered for the launcher, which asks again only when the graphics card changes
            if (const char *remember = env("TEK_GPU_REMEMBER"))
            {
                const char *id = env("TEK_GPU_ID");
                std::ofstream out(std::filesystem::u8path(remember), std::ios::binary | std::ios::trunc);
                out << (id ? id : "0000:0000") << "\r\n" << tek_pc::mainGpu().name << "\r\n" << result << "\r\n";
            }
            g_gpuNeeded = false;
            if (!versionNeeded())
            {
                tek_live::choiceOpen().store(false, std::memory_order_relaxed);
                host_input::setMenuOpen(false);
            }
            std::fprintf(stderr, "[menu] graphics card choice: %s (%s)\n", result.c_str(), why);
            // v1.0.11 item 21: a card's settings are used at once: the game starts again (nothing to lose yet: the first
            // movie is still waiting)
            if (pick >= 0 && pick < 3 && !g_gpuPresets[pick].values.empty())
                tek_restart::request();
        }

        void drawGpuChoice()
        {
            const ImGuiIO &io = ImGui::GetIO();
            const float s = uiScale();
            if (g_gpuShownAt < 0.0)
                g_gpuShownAt = GetTime();
            ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(8, 8, 10, 245));
            // the window fits its content (a line more when the driver warning shows)
            const float tall = 640.0f + (tek_pc::driverWarning().empty() ? 0.0f : 34.0f) +
                               ((gameScreenHeight() > 1440 && (g_gpuPicked == 0 || g_gpuPicked == 1)) ? 90.0f : 0.0f); // the 4K box
            const ImVec2 size(std::min(io.DisplaySize.x * 0.92f, 1180.0f * s), std::min(io.DisplaySize.y * 0.92f, tall * s));
            ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            ImGui::SetNextWindowSize(size, ImGuiCond_Always);
            const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                           ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                           ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
            if (ImGui::Begin("TeKComps graphics card", nullptr, flags))
            {
                loadLogos();
                if (g_logoTile.id != 0)
                {
                    const int px = static_cast<int>(56.0f * s);
                    rlImGuiImageSize(&g_logoTile, px, px);
                    ImGui::SameLine(0.0f, 14.0f * s);
                }
                ImGui::BeginGroup();
                ImGui::PushFont(g_semibold, 30.0f * s);
                ImGui::TextUnformatted("Your graphics card");
                ImGui::PopFont();
                ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
                ImGui::PushFont(nullptr, 15.0f * s);
                ImGui::TextUnformatted("TEKCOMPS: THE PUNISHER");
                ImGui::PopFont();
                ImGui::PopStyleColor();
                ImGui::EndGroup();
                ImGui::Dummy(ImVec2(0.0f, 8.0f * s));
                // the next-start notice (TeK: "tell the user that")
                {
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    const float w = ImGui::GetContentRegionAvail().x;
                    const float h = 76.0f * s;
                    ImDrawList *dl = ImGui::GetWindowDrawList();
                    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(rgb(0x14, 0x24, 0x3D)), 12.0f * s);
                    dl->AddRectFilled(p, ImVec2(p.x + 5.0f * s, p.y + h), ImGui::GetColorU32(kAccent), 3.0f * s);
                    dl->AddText(g_semibold, 19.0f * s, ImVec2(p.x + 20.0f * s, p.y + 12.0f * s), ImGui::GetColorU32(kAccent),
                                "THE GAME RESTARTS ONCE TO USE THEM");
                    dl->AddText(g_regular, 18.0f * s, ImVec2(p.x + 20.0f * s, p.y + 40.0f * s), ImGui::GetColorU32(kText),
                                "After you pick, the game closes and starts again by itself (a few seconds) with these "
                                "graphics settings. Keep my settings: no restart.",
                                nullptr, w - 40.0f * s);
                    ImGui::Dummy(ImVec2(w, h));
                }
                ImGui::Dummy(ImVec2(0.0f, 6.0f * s));
                {
                    const tek_pc::Gpu &gpu = tek_pc::mainGpu();
                    std::string found = "Found on this PC: " + (gpu.name.empty() ? std::string("an unknown graphics card") : gpu.name) +
                                        (gpu.driver.empty() ? "" : " (driver " + gpu.driver + ")") +
                                        ". Pick your graphics card and the game is set up with the settings that work best "
                                        "on that kind of card. You can change every setting any time in F1 > Graphics (controller: Back + "
                                        "Start). If the picture breaks or the game crashes, turn on Safe mode there. All of it is "
                                        "explained in HOW TO PLAY - settings and F1.txt beside the game.";
                    ImGui::PushStyleColor(ImGuiCol_Text, kDim);
                    ImGui::PushTextWrapPos(0.0f);
                    ImGui::TextUnformatted(found.c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::PopStyleColor();
                    // a driver with known picture problems (tek_pc::driverWarning: NVIDIA 621.01 - 621.11)
                    if (const std::string warn = tek_pc::driverWarning(); !warn.empty())
                    {
                        ImGui::PushStyleColor(ImGuiCol_Text, kAmber);
                        ImGui::PushTextWrapPos(0.0f);
                        ImGui::TextUnformatted(("Your " + warn + ".").c_str());
                        ImGui::PopTextWrapPos();
                        ImGui::PopStyleColor();
                    }
                }
                ImGui::Dummy(ImVec2(0.0f, 10.0f * s));

                int cards = 0;
                for (const GpuPreset &p : g_gpuPresets)
                    cards += p.values.empty() ? 0 : 1;
                const float gap = 20.0f * s;
                const float cardW = (ImGui::GetContentRegionAvail().x - gap * (cards - 1)) / std::max(1, cards);
                const float cardH = 280.0f * s;
                bool first = true;
                for (int i = 0; i < 3; ++i)
                {
                    const GpuPreset &p = g_gpuPresets[i];
                    if (p.values.empty())
                        continue;
                    if (!first)
                        ImGui::SameLine(0.0f, gap);
                    first = false;
                    std::string tag = p.tested.empty() ? "SAFEST SETTINGS" : "TESTED";
                    if (i == g_gpuFound)
                        tag = "THIS PC  \xC2\xB7  " + tag;
                    const std::string text = p.summary + (p.tested.empty() ? std::string("\n\nNot played on a real ") + kGpuNames[i] +
                                                                                 " card yet: the safest settings for it."
                                                                           : "\n\nTested on " + p.tested + ".");
                    const std::string id = std::string("##gpu") + kGpuKeys[i];
                    if (versionCard(id.c_str(), kGpuNames[i], tag.c_str(), text.c_str(), g_gpuPicked == i, cardW, cardH))
                    {
                        g_gpuPicked = i;
                        g_gpuPickedAt = GetTime();
                    }
                }
                if (gameScreenHeight() > 1440 && (g_gpuPicked == 0 || g_gpuPicked == 1))
                {
                    ImGui::Dummy(ImVec2(0.0f, 4.0f * s));
                    ImGui::Checkbox("Sharper for this 4K screen: 5x resolution (3200 x 2240), Direct picture path "
                                    "(no frame generation). Needs a fast graphics card.", &g_gpuSharper);
                }
                if (const char *t = env("TEK_TEST_GPU_SHARPER"); t && *t == '1')
                    g_gpuSharper = true;
                ImGui::Dummy(ImVec2(0.0f, 10.0f * s));
                // Keep my settings (left), Use <card> settings (right)
                ImGui::PushFont(g_semibold, 19.0f * s);
                const bool keep = ImGui::Button("Keep my settings", ImVec2(240.0f * s, 50.0f * s));
                ImGui::PopFont();
                const float bw = 300.0f * s;
                ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - bw);
                ImGui::BeginDisabled(g_gpuPicked < 0);
                ImGui::PushStyleColor(ImGuiCol_Button, kAccent);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(kAccent.x * 1.12f, kAccent.y * 1.12f, kAccent.z * 1.12f, 1.0f));
                ImGui::PushFont(g_semibold, 21.0f * s);
                const std::string use = g_gpuPicked >= 0 ? std::string("Use the ") + kGpuNames[g_gpuPicked] + " settings" : "Pick one";
                const bool go = ImGui::Button(use.c_str(), ImVec2(bw, 50.0f * s));
                ImGui::PopFont();
                ImGui::PopStyleColor(2);
                ImGui::EndDisabled();
                if (go && g_gpuPicked >= 0)
                    chooseGpu(g_gpuPicked, "Use");
                else if (keep)
                    chooseGpu(-1, "Keep my settings");
            }
            ImGui::End();
        }

        // ---- achievements: icons, the page, the toast ---------------------------------------------------------------
        ImU32 col(const ImVec4 &c, float alpha) { return ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, c.w * alpha)); }

        // A clean badge in the NerdyTeK look, drawn (sharp at any size): a rounded tile, the level's number / a star /
        // a film strip; not earned = grey with a small lock; hidden and not earned = "?".
        // The achievement pictures: tekcomps\achievements\<id>.png (square, made from TeK's own disc by
        // tools\achievements\make-achievement-assets.ps1: the game's concept art for each level; never in git). Loaded
        // once on first use; none (or direct present, whose menu draws through Vulkan) = the drawn badge.
        const Texture2D *achievementPicture(const char *id)
        {
            if (!id || tek_direct::active())
                return nullptr;
            struct Slot
            {
                std::string id;
                Texture2D tex{};
                bool ok = false;
            };
            static std::vector<Slot> slots;
            for (const Slot &s : slots)
                if (s.id == id)
                    return s.ok ? &s.tex : nullptr;
            Slot s;
            s.id = id;
            const std::filesystem::path file = std::filesystem::path("tekcomps") / "achievements" / (std::string(id) + ".png");
            std::error_code ec;
            if (std::filesystem::exists(file, ec))
            {
                s.tex = LoadTexture(file.string().c_str());
                s.ok = s.tex.id != 0;
                if (s.ok)
                {
                    GenTextureMipmaps(&s.tex); // drawn small: smooth, not shimmering
                    SetTextureFilter(s.tex, TEXTURE_FILTER_TRILINEAR);
                }
            }
            slots.push_back(s);
            return slots.back().ok ? &slots.back().tex : nullptr;
        }

        void drawAchievementIcon(ImDrawList *dl, ImVec2 c, float size, const tek_achievements::Entry &e, float alpha)
        {
            const bool got = e.earnedAt != 0;
            const float h = size * 0.5f, r = size * 0.24f;
            const ImVec2 a(c.x - h, c.y - h), b(c.x + h, c.y + h);
            if (!(e.hidden && !got))
                if (const Texture2D *pic = achievementPicture(e.id))
                {
                    // the picture in a rounded tile: full color when earned (with the accent edge), dimmed with a
                    // lock when not
                    const float shade = got ? 1.0f : 0.32f;
                    dl->AddRectFilled(a, b, col(rgb(0x14, 0x15, 0x19), alpha), r);
                    dl->AddImageRounded(ImTextureID(pic->id), a, b, ImVec2(0, 0), ImVec2(1, 1),
                                        ImGui::GetColorU32(ImVec4(shade, shade, shade, alpha)), r);
                    if (got)
                        dl->AddRect(a, b, col(rgb(0x7F, 0xB3, 0xFF, 0.95f), alpha), r, 0, std::max(1.5f, size * 0.04f));
                    else
                    {
                        dl->AddRect(a, b, col(rgb(0xFF, 0xFF, 0xFF, 0.12f), alpha), r, 0, std::max(1.0f, size * 0.03f));
                        const float L = size * 0.30f;
                        const ImVec2 lc(b.x - L * 0.45f, b.y - L * 0.45f);
                        dl->AddCircleFilled(lc, L * 0.62f, col(rgb(0x1B, 0x1C, 0x20), alpha));
                        const float bw = L * 0.44f, bh = L * 0.34f;
                        dl->AddRectFilled(ImVec2(lc.x - bw * 0.5f, lc.y - bh * 0.15f), ImVec2(lc.x + bw * 0.5f, lc.y + bh * 0.85f),
                                          col(rgb(0x8A, 0x8C, 0x98), alpha), L * 0.06f);
                        dl->PathArcTo(ImVec2(lc.x, lc.y - bh * 0.15f), bw * 0.32f, 3.14159f, 6.28318f, 10);
                        dl->PathStroke(col(rgb(0x8A, 0x8C, 0x98), alpha), 0, std::max(1.0f, L * 0.09f));
                    }
                    return;
                }
            if (got)
            {
                dl->AddRectFilled(a, b, col(rgb(0x3D, 0x7B, 0xF0), alpha), r);
                dl->AddRectFilled(a, ImVec2(b.x, c.y), col(rgb(0x7F, 0xB3, 0xFF, 0.55f), alpha), r, ImDrawFlags_RoundCornersTop);
                dl->AddRect(a, b, col(rgb(0xC8, 0xDC, 0xFF, 0.85f), alpha), r, 0, std::max(1.0f, size * 0.03f));
            }
            else
            {
                dl->AddRectFilled(a, b, col(rgb(0x2E, 0x2F, 0x36), alpha), r);
                dl->AddRect(a, b, col(rgb(0xFF, 0xFF, 0xFF, 0.10f), alpha), r, 0, std::max(1.0f, size * 0.03f));
            }
            const ImU32 ink = got ? col(kText, alpha) : col(rgb(0x8A, 0x8C, 0x98), alpha);
            auto centredText = [&](const char *text, float fs)
            {
                const ImVec2 ts = g_semibold->CalcTextSizeA(fs, FLT_MAX, 0.0f, text);
                dl->AddText(g_semibold, fs, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), ink, text);
            };
            if (e.hidden && !got)
                centredText("?", size * 0.56f);
            else if (e.icon == tek_achievements::IconLevel)
            {
                char number[8];
                std::snprintf(number, sizeof(number), "%d", e.number);
                centredText(number, size * (e.number >= 10 ? 0.46f : 0.52f));
            }
            else if (e.icon == tek_achievements::IconAllLevels)
            {
                ImVec2 pts[10];
                for (int i = 0; i < 10; ++i)
                {
                    const float ang = -1.5707963f + i * 0.62831853f, rad = (i % 2 == 0 ? 0.34f : 0.15f) * size;
                    pts[i] = ImVec2(c.x + std::cos(ang) * rad, c.y + 0.02f * size + std::sin(ang) * rad);
                }
                dl->AddConcavePolyFilled(pts, 10, ink);
            }
            else // the credits: a strip of film
            {
                const float w = size * 0.56f, hh = size * 0.40f;
                const ImVec2 fa(c.x - w * 0.5f, c.y - hh * 0.5f), fb(c.x + w * 0.5f, c.y + hh * 0.5f);
                dl->AddRectFilled(fa, fb, ink, size * 0.05f);
                const ImU32 hole = got ? col(rgb(0x3D, 0x7B, 0xF0), alpha) : col(rgb(0x2E, 0x2F, 0x36), alpha);
                for (int i = 0; i < 4; ++i)
                {
                    const float x = fa.x + w * (0.14f + i * 0.24f), d = size * 0.05f;
                    dl->AddRectFilled(ImVec2(x - d, fa.y + d * 0.6f), ImVec2(x + d, fa.y + d * 2.2f), hole, d * 0.4f);
                    dl->AddRectFilled(ImVec2(x - d, fb.y - d * 2.2f), ImVec2(x + d, fb.y - d * 0.6f), hole, d * 0.4f);
                }
                dl->AddRectFilled(ImVec2(fa.x + w * 0.12f, c.y - hh * 0.17f), ImVec2(fb.x - w * 0.12f, c.y + hh * 0.17f), hole,
                                  size * 0.02f);
            }
            if (!got) // a small lock at the bottom right
            {
                const float L = size * 0.30f;
                const ImVec2 lc(b.x - L * 0.45f, b.y - L * 0.45f);
                dl->AddCircleFilled(lc, L * 0.62f, col(rgb(0x1B, 0x1C, 0x20), alpha));
                dl->AddRectFilled(ImVec2(lc.x - L * 0.30f, lc.y - L * 0.06f), ImVec2(lc.x + L * 0.30f, lc.y + L * 0.34f),
                                  col(kDim, alpha), L * 0.06f);
                dl->PathArcTo(ImVec2(lc.x, lc.y - L * 0.06f), L * 0.19f, 3.14159265f, 6.2831853f, 10);
                dl->PathStroke(col(kDim, alpha), 0, std::max(1.0f, L * 0.10f));
            }
        }

        // a thin rounded bar, 0..1
        void drawBar(ImDrawList *dl, ImVec2 a, ImVec2 b, float fraction, float alpha)
        {
            const float r = (b.y - a.y) * 0.5f;
            dl->AddRectFilled(a, b, col(rgb(0xFF, 0xFF, 0xFF, 0.10f), alpha), r);
            if (fraction > 0.0f)
                dl->AddRectFilled(a, ImVec2(a.x + std::max(b.y - a.y, (b.x - a.x) * std::clamp(fraction, 0.0f, 1.0f)), b.y),
                                  col(kAccent, alpha), r);
        }

        // About (TeK, Dec 5 night): who made this version, the version, the original game's owners, the open-source
        // parts and their licenses (the same as NOTICES.md / LICENSES AND CREDITS.txt next to the game).
        void pageAbout()
        {
            const float s = uiScale();
            ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard);
            ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 13.0f * s);
            ImGui::BeginChild("aboutcard", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY);
            if (g_logoMark.id != 0)
            {
                const int px = static_cast<int>(112.0f * s);
                rlImGuiImageSize(&g_logoMark, px, px);
                ImGui::SameLine(0.0f, 18.0f * s);
            }
            ImGui::BeginGroup();
            ImGui::Dummy(ImVec2(0.0f, 10.0f * s));
            ImGui::PushFont(g_semibold, 26.0f * s);
            ImGui::TextUnformatted(tek_version::kName);
            ImGui::PopFont();
            ImGui::TextUnformatted("PC version by TeK, built with Claude");
            ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
            ImGui::Text("Version %s", tek_version::kVersion);
            ImGui::PopStyleColor();
            // v1.0.7 (TeK, Dec 10): where the real one comes from
            ImGui::PushStyleColor(ImGuiCol_Text, kDim);
            ImGui::TextUnformatted("Made by TeKComps. Official downloads only from GitHub (TeKComps/TeKComps-Punisher)");
            ImGui::TextUnformatted("and the RecompLauncher store.");
            ImGui::PopStyleColor();
            ImGui::EndGroup();
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();

            ImGui::Dummy(ImVec2(0.0f, 8.0f * s));
            ImGui::PushFont(g_semibold, 20.0f * s);
            ImGui::TextUnformatted("The original game");
            ImGui::PopFont();
            ImGui::PushStyleColor(ImGuiCol_Text, kDim);
            ImGui::TextWrapped("The Punisher (PlayStation 2, 2005), made by Volition and published by THQ. The Punisher is a "
                               "Marvel character. All rights to the game, its story, characters, pictures, music and movies "
                               "belong to their owners; this PC version is not made or endorsed by them. It contains no game "
                               "files: it runs from your own copy of the game disc.");
            ImGui::PopStyleColor();

            ImGui::Dummy(ImVec2(0.0f, 8.0f * s));
            ImGui::PushFont(g_semibold, 20.0f * s);
            ImGui::TextUnformatted("Built with open-source software");
            ImGui::PopFont();
            struct Part { const char *name, *what, *license; };
            static const Part kParts[] = {
                {"PS2Recomp (ran-j and contributors)", "the recompiler and runtime", "GPL-3.0"},
                {"PCSX2 2.8.2 (GS renderer, as a DLL)", "draws the game's graphics", "GPL-3.0+"},
                {"kzvu (Killzone Recomp's microVU)", "the PS2's VU1 vector unit", "GPL-3.0+"},
                {"raylib and GLFW", "window, input, sound output", "zlib"},
                {"Dear ImGui / rlImGui", "this menu", "MIT / zlib"},
                {"toml11, {fmt}, ELFIO, rabbitizer", "settings, text, program loading", "MIT"},
                {"paraLLEl-GS / Granite", "optional Vulkan renderer", "LGPL-3.0 / MIT"},
                {"AMD FidelityFX SDK 2.4 (FSR)", "FSR 4 upscaling (optional)", "AMD SDK license"},
                {"AMD Anti-Lag 2 SDK", "lower input lag (optional)", "MIT"},
                {"PCSX2's bundled libraries", "SDL3, FreeType, libpng, zstd, ...", "see the file"},
            };
            if (ImGui::BeginTable("parts", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
            {
                ImGui::TableSetupColumn("Part", ImGuiTableColumnFlags_WidthStretch, 1.25f);
                ImGui::TableSetupColumn("What it does", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("License", ImGuiTableColumnFlags_WidthStretch, 0.55f);
                for (const Part &p : kParts)
                {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextUnformatted(p.name);
                    ImGui::TableSetColumnIndex(1);
                    ImGui::PushStyleColor(ImGuiCol_Text, kDim);
                    ImGui::TextUnformatted(p.what);
                    ImGui::PopStyleColor();
                    ImGui::TableSetColumnIndex(2);
                    ImGui::TextUnformatted(p.license);
                }
                ImGui::EndTable();
            }
            ImGui::PushStyleColor(ImGuiCol_Text, kDim);
            ImGui::TextWrapped("The program as a whole is under the GNU GPL version 3. The full list and license texts: "
                               "\"LICENSES AND CREDITS.txt\" next to the game. TeKComps changes: TeK and Claude "
                               "(Anthropic's AI), 2026.");
            ImGui::PopStyleColor();
        }

        void pageAchievements()
        {
            const float s = uiScale();
            const std::vector<tek_achievements::Entry> all = tek_achievements::list();
            int earned = 0;
            for (const tek_achievements::Entry &e : all)
                earned += e.earnedAt != 0;
            const int total = static_cast<int>(all.size());
            const int percent = total ? earned * 100 / total : 0;

            // the total: earned, percent, a bar
            ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard);
            ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 13.0f * s);
            ImGui::BeginChild("achtotal", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY);
            {
                ImGui::PushFont(g_semibold, 30.0f * s);
                ImGui::Text("%d%%", percent);
                ImGui::PopFont();
                ImGui::SameLine(0.0f, 14.0f * s);
                ImGui::BeginGroup();
                ImGui::PushFont(g_semibold, 0.0f);
                ImGui::Text("%d of %d earned", earned, total);
                ImGui::PopFont();
                ImGui::PushStyleColor(ImGuiCol_Text, kDim);
                ImGui::TextUnformatted("Kept on this PC only (tekcomps\\achievements.txt; delete it to start over).");
                ImGui::PopStyleColor();
                ImGui::EndGroup();
                const ImVec2 at = ImGui::GetCursorScreenPos();
                const float w = ImGui::GetContentRegionAvail().x;
                ImGui::Dummy(ImVec2(w, 10.0f * s));
                drawBar(ImGui::GetWindowDrawList(), ImVec2(at.x, at.y + 2.0f * s), ImVec2(at.x + w, at.y + 10.0f * s),
                        total ? static_cast<float>(earned) / total : 0.0f, 1.0f);
            }
            ImGui::EndChild();
            ImGui::Dummy(ImVec2(0.0f, 6.0f * s));

            // each one: icon, name, what earns it, the date or its progress
            ImGui::BeginChild("achlist", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY);
            const float icon = 52.0f * s, rowH = 68.0f * s;
            for (const tek_achievements::Entry &e : all)
            {
                const bool got = e.earnedAt != 0;
                const bool secret = e.hidden && !got;
                ImGui::PushID(e.id);
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                const float w = ImGui::GetContentRegionAvail().x;
                ImGui::Dummy(ImVec2(w, rowH));
                ImDrawList *dl = ImGui::GetWindowDrawList();
                dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + rowH - 6.0f * s), ImGui::GetColorU32(got ? kCardHover : kCard),
                                  12.0f * s);
                drawAchievementIcon(dl, ImVec2(pos.x + 12.0f * s + icon * 0.5f, pos.y + (rowH - 6.0f * s) * 0.5f), icon, e, 1.0f);
                const float tx = pos.x + 24.0f * s + icon;
                dl->AddText(g_semibold, 19.0f * s, ImVec2(tx, pos.y + 9.0f * s), ImGui::GetColorU32(got ? kText : kDim),
                            secret ? "Hidden achievement" : e.title);
                dl->AddText(g_regular, 15.0f * s, ImVec2(tx, pos.y + 34.0f * s), ImGui::GetColorU32(kDim),
                            secret ? "Keep playing to find it." : e.description);
                // right side: the date earned, or the progress toward it
                const float right = pos.x + w - 16.0f * s;
                if (got)
                {
                    char date[64] = "Earned";
                    if (e.earnedAt > 1)
                    {
                        const std::time_t when = static_cast<std::time_t>(e.earnedAt);
                        if (const std::tm *local = std::localtime(&when))
                            std::strftime(date, sizeof(date), "Earned %b %d, %Y", local);
                    }
                    const ImVec2 ts = g_regular->CalcTextSizeA(15.0f * s, FLT_MAX, 0.0f, date);
                    dl->AddText(g_regular, 15.0f * s, ImVec2(right - ts.x, pos.y + 12.0f * s), ImGui::GetColorU32(kGreen), date);
                }
                if (e.goal > 1)
                {
                    char text[32];
                    std::snprintf(text, sizeof(text), "%d / %d", e.progress, e.goal);
                    const float bw = 150.0f * s;
                    const ImVec2 ts = g_regular->CalcTextSizeA(15.0f * s, FLT_MAX, 0.0f, text);
                    const float y = pos.y + (got ? 34.0f : 16.0f) * s;
                    dl->AddText(g_regular, 15.0f * s, ImVec2(right - bw - 10.0f * s - ts.x, y - 4.0f * s), ImGui::GetColorU32(kDim), text);
                    drawBar(dl, ImVec2(right - bw, y + 2.0f * s), ImVec2(right, y + 9.0f * s),
                            static_cast<float>(e.progress) / e.goal, 1.0f);
                }
                ImGui::PopID();
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
        }

        // ---- v1.0.11 item 20: the controller button capture --------------------------------------------------------
        bool anyPadButtonDown(int *which)
        {
            for (int pad = 0; pad < 4; ++pad)
                for (int p = 0; p < tek_pad_map::kCount; ++p)
                    if (IsGamepadAvailable(pad) && IsGamepadButtonDown(pad, tek_pad_map::kPhys[p].button))
                    {
                        if (which)
                            *which = p;
                        return true;
                    }
            return false;
        }

        void runPadCapture()
        {
            ImGuiIO &io = ImGui::GetIO();
            if (g_padCapture >= 0)
            {
                if (IsKeyPressed(KEY_ESCAPE))
                    g_padCapture = -1;
                else
                {
                    int down = -1;
                    if (!anyPadButtonDown(&down))
                        g_padCaptureArmed = true; // the press that chose Set is over
                    else if (g_padCaptureArmed)
                    {
                        setPadButton(g_padCapture, down);
                        g_padCapture = -1;
                    }
                }
            }
            // ImGui's controller navigation stays off from Set until the capture is over and every button is up again,
            // so the captured button doesn't also press Set (or Back) in the menu
            if (g_padCapture < 0 && g_padNavHeld && !anyPadButtonDown(nullptr))
                g_padNavHeld = false;
            if (g_padCapture >= 0 || g_padNavHeld)
                io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;
            else
                io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
        }

        // ---- the key capture ------------------------------------------------------------------------------------------
        void runCapture()
        {
            if (g_captureAction < 0)
                return;
            // the click / key that started it is not the new binding
            if (++g_captureFrames < 3 || (IsMouseButtonDown(MOUSE_BUTTON_LEFT) && g_captureFrames < 6))
            {
                (void)GetKeyPressed();
                return;
            }
            std::string got;
            if (IsKeyPressed(KEY_ESCAPE))
            {
                g_captureAction = -1;
                return;
            }
            for (int key = GetKeyPressed(); key != 0; key = GetKeyPressed())
            {
                got = keyName(key);
                if (!got.empty())
                    break;
            }
            if (got.empty())
            {
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) got = "MOUSE_LEFT";
                else if (IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) got = "MOUSE_RIGHT";
                else if (IsMouseButtonPressed(MOUSE_BUTTON_MIDDLE)) got = "MOUSE_MIDDLE";
                else if (GetMouseWheelMove() > 0.0f) got = "WHEEL_UP";
                else if (GetMouseWheelMove() < 0.0f) got = "WHEEL_DOWN";
            }
            if (got.empty())
                return;
            const int action = g_captureAction;
            g_captureAction = -1;
            std::string text = got;
            if (g_captureAdd)
            {
                const std::string old = currentBinding(action);
                text = old.empty() ? got : old + ", " + got;
            }
            setBinding(action, text);
        }

        // ---- the style ------------------------------------------------------------------------------------------------
        void applyStyle(ImGuiStyle &st, float s)
        {
            st.WindowRounding = 18.0f * s;
            st.ChildRounding = 13.0f * s;
            st.FrameRounding = 10.0f * s;
            st.PopupRounding = 12.0f * s;
            st.GrabRounding = 10.0f * s;
            st.TabRounding = 10.0f * s;
            st.ScrollbarRounding = 10.0f * s;
            st.WindowPadding = ImVec2(22.0f * s, 20.0f * s);
            st.FramePadding = ImVec2(12.0f * s, 7.0f * s);
            st.ItemSpacing = ImVec2(10.0f * s, 8.0f * s);
            st.CellPadding = ImVec2(10.0f * s, 4.0f * s);
            st.ScrollbarSize = 12.0f * s;
            st.GrabMinSize = 14.0f * s;
            st.WindowBorderSize = 1.0f;
            st.FrameBorderSize = 0.0f;
            st.ChildBorderSize = 0.0f;
            st.PopupBorderSize = 1.0f;
            ImVec4 *c = st.Colors;
            c[ImGuiCol_Text] = kText;
            c[ImGuiCol_TextDisabled] = rgb(0x70, 0x72, 0x7E);
            c[ImGuiCol_WindowBg] = kBg;
            c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
            c[ImGuiCol_PopupBg] = rgb(0x1B, 0x1C, 0x20, 0.99f);
            c[ImGuiCol_Border] = kAccentSoft;
            c[ImGuiCol_FrameBg] = kCard;
            c[ImGuiCol_FrameBgHovered] = kCardHover;
            c[ImGuiCol_FrameBgActive] = kCardActive;
            c[ImGuiCol_Button] = kCard;
            c[ImGuiCol_ButtonHovered] = kCardHover;
            c[ImGuiCol_ButtonActive] = kAccentSoft;
            c[ImGuiCol_Header] = kAccentSoft;
            c[ImGuiCol_HeaderHovered] = kCardHover;
            c[ImGuiCol_HeaderActive] = kAccentSoft;
            c[ImGuiCol_SliderGrab] = kAccent;
            c[ImGuiCol_SliderGrabActive] = rgb(0x8A, 0xB8, 0xFF);
            c[ImGuiCol_CheckMark] = kAccent;
            c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
            c[ImGuiCol_ScrollbarGrab] = kCardHover;
            c[ImGuiCol_ScrollbarGrabHovered] = kCardActive;
            c[ImGuiCol_ScrollbarGrabActive] = kAccentSoft;
            c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
            c[ImGuiCol_TableRowBgAlt] = rgb(0xFF, 0xFF, 0xFF, 0.025f);
            c[ImGuiCol_Separator] = rgb(0xFF, 0xFF, 0xFF, 0.08f);
            c[ImGuiCol_NavCursor] = kAccent;
            c[ImGuiCol_ModalWindowDimBg] = rgb(0, 0, 0, 0.5f);
        }

        void loadFonts()
        {
            ImGuiIO &io = ImGui::GetIO();
            auto tryFont = [&](const char *path) -> ImFont *
            {
                std::error_code ec;
                if (!std::filesystem::exists(path, ec))
                    return nullptr;
                ImFontConfig cfg;
                cfg.OversampleH = 2;
                return io.Fonts->AddFontFromFileTTF(path, 20.0f, &cfg);
            };
            // Segoe UI (the NerdyTeK apps' font family), then PCSX2's Roboto next to the bridge, then ImGui's own
            g_regular = tryFont("C:\\Windows\\Fonts\\segoeui.ttf");
            g_semibold = tryFont("C:\\Windows\\Fonts\\seguisb.ttf");
            g_icons = tryFont("C:\\Windows\\Fonts\\segmdl2.ttf");
            if (!g_regular)
                g_regular = tryFont("pcsx2-gs-bridge\\resources\\fonts\\Roboto-Regular.ttf");
            if (!g_regular)
                g_regular = io.Fonts->Fonts.empty() ? io.Fonts->AddFontDefault() : io.Fonts->Fonts[0];
            if (!g_semibold)
                g_semibold = g_regular;
            std::fprintf(stderr, "[menu] fonts: %s\n", g_regular && g_regular != io.Fonts->Fonts[0] ? "Segoe UI / Roboto" : "ImGui's own");
        }
    }

    void initialize()
    {
        if (g_ready)
            return;
        g_ready = true;
        ImGuiIO &io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
        loadFonts();
        readStartValues();
        loadGpuChoice(); // v1.0.6: the graphics card screen, when the launcher asks for it
        if (const char *tab = env("TEK_MENU_TAB"))
            for (int p = 0; p < PageCount; ++p)
                if (std::strcmp(tab, kPageNames[p]) == 0)
                    g_page = p;
    }

    bool update()
    {
        if (!g_ready)
            return false;
        const double now = GetTime();
        if (g_firstFrame < 0.0)
            g_firstFrame = now;
        // test switches
        if (!g_testOpened && envSeconds("TEK_MENU_OPEN_AT") >= 0.0 && now - g_firstFrame >= envSeconds("TEK_MENU_OPEN_AT"))
        {
            g_testOpened = true;
            open(true, "TEK_MENU_OPEN_AT");
        }
        if (!g_testClosed && envSeconds("TEK_MENU_CLOSE_AT") >= 0.0 && now - g_firstFrame >= envSeconds("TEK_MENU_CLOSE_AT"))
        {
            g_testClosed = true;
            open(false, "TEK_MENU_CLOSE_AT");
        }

        // the first start's screens: the graphics card (when the launcher asks), then the version; shown (and the game
        // held) until the player picks
        if (choiceNeeded())
        {
            static int shownScreen = 0; // 1 the graphics card, 2 the version: each said once
            const int screen = g_gpuNeeded ? 1 : 2;
            if (shownScreen != screen)
            {
                shownScreen = screen;
                tek_live::choiceOpen().store(true, std::memory_order_relaxed);
                host_input::setMenuOpen(true);
                std::fprintf(stderr, "[menu] %s shown: the game waits\n", g_gpuNeeded ? "graphics card choice" : "version choice (first start)");
            }
            if (g_gpuNeeded)
            {
                if (const char *pick = env("TEK_GPU_PICK_AT"))
                {
                    const double at = std::atof(pick);
                    const char *colon = std::strchr(pick, ':');
                    int card = -1;
                    for (int i = 0; colon && i < 3; ++i)
                        if (std::strcmp(colon + 1, kGpuKeys[i]) == 0 && !g_gpuPresets[i].values.empty())
                            card = i;
                    if (card >= 0 && g_gpuPickedAt < 0.0 && now - g_firstFrame >= at - 1.5)
                    {
                        g_gpuPicked = card; // shown picked for a moment (the picture with a card picked)
                        g_gpuPickedAt = now;
                    }
                    if (now - g_firstFrame >= at)
                        chooseGpu(card, "TEK_GPU_PICK_AT");
                }
            }
            else if (const char *pick = env("TEK_CHOICE_PICK_AT"))
            {
                const double at = std::atof(pick);
                const char *colon = std::strchr(pick, ':');
                const int version = (colon && std::strcmp(colon + 1, "original") == 0) ? 2 : 1;
                if (g_choicePicked == 0 && now - g_firstFrame >= at - 1.5)
                {
                    g_choicePicked = version; // shown picked for a moment (the picture with a card picked)
                    g_choicePickedAt = now;
                }
                if (now - g_firstFrame >= at)
                    chooseVersion(version, "TEK_CHOICE_PICK_AT");
            }
            if (choiceNeeded())
                return true;
        }

        if (g_appMode) // the settings program: always open; Esc quits (unless a list or a key capture is open)
        {
            if (g_captureAction < 0 && g_padCapture < 0 && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
                IsKeyPressed(KEY_ESCAPE))
                g_appAction = 2;
            return true;
        }
        // F1 opens and closes it; Esc and the controller's B close it; Back + Start together opens and closes it
        const bool chord = IsGamepadAvailable(0) && IsGamepadButtonDown(0, GAMEPAD_BUTTON_MIDDLE_LEFT) &&
                           IsGamepadButtonDown(0, GAMEPAD_BUTTON_MIDDLE_RIGHT);
        const bool chordPressed = chord && !g_padChordBefore;
        g_padChordBefore = chord;
        if (IsKeyPressed(KEY_F1))
            open(!g_open, "F1");
        else if (chordPressed)
            open(!g_open, "Back + Start");
        else if (g_open && g_captureAction < 0 && g_padCapture < 0 && !g_padNavHeld &&
                 !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
                 (IsKeyPressed(KEY_ESCAPE) || (IsGamepadAvailable(0) && IsGamepadButtonPressed(0, GAMEPAD_BUTTON_RIGHT_FACE_RIGHT))))
            open(false, IsKeyPressed(KEY_ESCAPE) ? "Esc" : "B");
        return g_open;
    }

    void draw()
    {
        const bool choice = g_ready && choiceNeeded();
        if (!g_ready || (!g_open && !choice))
            return;
        ImGuiStyle &style = ImGui::GetStyle();
        const ImGuiStyle saved = style; // the debug panel keeps its own look
        const float s = uiScale();
        applyStyle(style, s);
        ImGui::PushFont(g_regular, 20.0f * s);
        if (choice)
        {
            if (g_gpuNeeded)
                drawGpuChoice();
            else
                drawChoice();
            ImGui::PopFont();
            style = saved;
            return;
        }

        const ImGuiIO &io = ImGui::GetIO();
        // the game, dimmed, behind the menu (the settings program: the window's own background)
        if (!g_appMode)
            ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, 150));

        const ImVec2 size = g_appMode ? ImVec2(io.DisplaySize.x - 24.0f * s, io.DisplaySize.y - 24.0f * s)
                                      : ImVec2(std::min(io.DisplaySize.x * 0.86f, 1180.0f * s), std::min(io.DisplaySize.y * 0.86f, 780.0f * s));
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(size, ImGuiCond_Always);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
        if (ImGui::Begin("TeKComps settings", nullptr, flags))
        {
            // header: TeK's logo tile, the name with SETTINGS under it, the hint on the right
            loadLogos();
            if (g_logoTile.id != 0)
            {
                const int px = static_cast<int>(56.0f * s);
                rlImGuiImageSize(&g_logoTile, px, px);
                ImGui::SameLine(0.0f, 14.0f * s);
            }
            ImGui::BeginGroup();
            ImGui::PushFont(g_semibold, 28.0f * s);
            ImGui::TextUnformatted("TeKComps: The Punisher");
            ImGui::PopFont();
            ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
            ImGui::PushFont(nullptr, 15.0f * s);
            ImGui::TextUnformatted("SETTINGS");
            ImGui::PopFont();
            ImGui::PopStyleColor();
            ImGui::EndGroup();
            ImGui::SameLine();
            {
                const char *hint = g_appMode ? "Changes are used the next time the game starts" : "Game paused   F1 / Esc / B to close";
                ImGui::PushFont(nullptr, 16.0f * s);
                const float w = ImGui::CalcTextSize(hint).x;
                ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - w);
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 8.0f * s);
                ImGui::PushStyleColor(ImGuiCol_Text, kDim);
                ImGui::TextUnformatted(hint);
                ImGui::PopStyleColor();
                ImGui::PopFont();
            }
            ImGui::Dummy(ImVec2(0.0f, 6.0f * s));

            // L1 / R1 (and Page Up / Page Down) change the page
            if (g_captureAction < 0 && g_padCapture < 0 && !g_padNavHeld)
            {
                const bool prev = IsKeyPressed(KEY_PAGE_UP) || (IsGamepadAvailable(0) && IsGamepadButtonPressed(0, GAMEPAD_BUTTON_LEFT_TRIGGER_1));
                const bool next = IsKeyPressed(KEY_PAGE_DOWN) || (IsGamepadAvailable(0) && IsGamepadButtonPressed(0, GAMEPAD_BUTTON_RIGHT_TRIGGER_1));
                if (prev || next)
                {
                    g_page = (g_page + (next ? 1 : PageCount - 1)) % PageCount;
                    g_focusPage = true;
                }
            }

            const float footer = 40.0f * s;
            const float bodyH = ImGui::GetContentRegionAvail().y - footer;
            // the pages, down the left (NerdyTeK's tiles)
            ImGui::BeginChild("pages", ImVec2(230.0f * s, bodyH), ImGuiChildFlags_None);
            for (int p = 0; p < PageCount; ++p)
            {
                ImGui::PushID(p);
                const bool selected = p == g_page;
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                const float w = ImGui::GetContentRegionAvail().x, h = 56.0f * s;
                const bool pagePressed = ImGui::InvisibleButton("page", ImVec2(w, h));
                noteItem(std::string("page:") + kPageNames[p]);
                if (pagePressed)
                {
                    g_page = p;
                    g_focusPage = true;
                }
                const bool hovered = ImGui::IsItemHovered();
                ImDrawList *dl = ImGui::GetWindowDrawList();
                if (selected || hovered)
                    dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), ImGui::GetColorU32(selected ? kCard : kCardHover), 13.0f * s);
                if (selected)
                    dl->AddRectFilled(ImVec2(pos.x, pos.y + 12.0f * s), ImVec2(pos.x + 4.0f * s, pos.y + h - 12.0f * s),
                                      ImGui::GetColorU32(kAccent), 2.0f * s);
                // a round tile with the page's first letter, then its name and what is on it
                const ImVec2 tile(pos.x + 16.0f * s + 16.0f * s, pos.y + h * 0.5f);
                dl->AddCircleFilled(tile, 16.0f * s, ImGui::GetColorU32(selected ? kAccent : kCardActive));
                {
                    const std::string icon = g_icons ? utf8(kPageIcons[p]) : std::string(1, kPageNames[p][0]);
                    ImFont *font = g_icons ? g_icons : g_semibold;
                    const float fs = 16.0f * s;
                    const ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, icon.c_str());
                    dl->AddText(font, fs, ImVec2(tile.x - ts.x * 0.5f, tile.y - ts.y * 0.5f), ImGui::GetColorU32(kText), icon.c_str());
                }
                dl->AddText(g_semibold, 18.0f * s, ImVec2(pos.x + 60.0f * s, pos.y + 8.0f * s), ImGui::GetColorU32(kText), kPageNames[p]);
                dl->AddText(g_regular, 14.0f * s, ImVec2(pos.x + 60.0f * s, pos.y + 30.0f * s), ImGui::GetColorU32(kDim), kPageHints[p]);
                ImGui::PopID();
            }
            ImGui::EndChild();
            ImGui::SameLine(0.0f, 18.0f * s);

            // the page
            ImGui::BeginChild("page", ImVec2(0.0f, bodyH), ImGuiChildFlags_NavFlattened);
            // test switch (v1.0.11): TEK_MENU_SCROLL=<0-1> scrolls the page that far down (pictures of the lower parts)
            if (const char *scroll = env("TEK_MENU_SCROLL"))
                ImGui::SetScrollY(ImGui::GetScrollMaxY() * std::clamp(static_cast<float>(std::atof(scroll)), 0.0f, 1.0f));
            if (g_focusPage)
            {
                ImGui::SetKeyboardFocusHere();
                g_focusPage = false;
            }
            ImGui::PushFont(g_semibold, 24.0f * s);
            ImGui::TextUnformatted(kPageNames[g_page]);
            ImGui::PopFont();
            ImGui::Separator();
            ImGui::Dummy(ImVec2(0.0f, 4.0f * s));
            switch (g_page)
            {
            case Display: pageDisplay(); break;
            case Performance: pagePerformance(); break;
            case Graphics: pageGraphics(); break;
            case Controls: pageControls(); break;
            case Audio: pageAudio(); break;
            case Gameplay: pageGameplay(); break;
            case About: pageAbout(); break;
            default: pageAchievements(); break;
            }
            ImGui::EndChild();

            // footer: what happened to the last change, and Close
            ImGui::Separator();
            ImGui::AlignTextToFramePadding();
            if (GetTime() - g_statusAt < 4.0)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, g_statusError ? kAmber : kDim);
                ImGui::TextUnformatted(g_status.c_str());
                ImGui::PopStyleColor();
            }
            else
            {
                ImGui::PushStyleColor(ImGuiCol_Text, kDim);
                ImGui::TextUnformatted("Changes save to settings.toml at once.   L1 / R1: change page");
                ImGui::PopStyleColor();
            }
            ImGui::SameLine();
            if (g_appMode)
            {
                // the settings program: PLAY starts the game, Quit closes the program
                ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - 290.0f * s);
                ImGui::PushStyleColor(ImGuiCol_Button, kAccent);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(kAccent.x * 1.12f, kAccent.y * 1.12f, kAccent.z * 1.12f, 1.0f));
                ImGui::PushFont(g_semibold, 20.0f * s);
                if (ImGui::Button("PLAY", ImVec2(160.0f * s, 0.0f)))
                    g_appAction = 1;
                ImGui::PopFont();
                ImGui::PopStyleColor(2);
                ImGui::SameLine();
                if (ImGui::Button("Quit", ImVec2(120.0f * s, 0.0f)))
                    g_appAction = 2;
            }
            else if (g_restartAsk)
            {
                // "Not now" has the focus, so a double press of A can't lose the player's progress
                ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - 700.0f * s);
                ImGui::PushStyleColor(ImGuiCol_Text, kAmber);
                ImGui::TextUnformatted("Restart the game now? Anything since your last save is lost.");
                ImGui::PopStyleColor();
                ImGui::SameLine();
                ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - 250.0f * s);
                if (g_restartAskFocus)
                {
                    ImGui::SetKeyboardFocusHere();
                    g_restartAskFocus = false;
                }
                if (ImGui::Button("Not now", ImVec2(120.0f * s, 0.0f)))
                    g_restartAsk = false;
                ImGui::SameLine();
                ImGui::PushStyleColor(ImGuiCol_Button, kAmber);
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.0f, 0.0f, 0.0f, 1.0f));
                if (ImGui::Button("Restart", ImVec2(120.0f * s, 0.0f)))
                {
                    g_restartAsk = false;
                    tek_restart::request();
                    open(false, "Restart now");
                }
                ImGui::PopStyleColor(2);
            }
            else
            {
                if (restartPending())
                {
                    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - 290.0f * s);
                    ImGui::PushStyleColor(ImGuiCol_Button, kAmber);
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.0f, 0.0f, 0.0f, 1.0f));
                    if (ImGui::Button("Restart now", ImVec2(160.0f * s, 0.0f)))
                    {
                        g_restartAsk = true;
                        g_restartAskFocus = true;
                    }
                    ImGui::PopStyleColor(2);
                    ImGui::SameLine();
                }
                ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - 120.0f * s);
                if (ImGui::Button("Close", ImVec2(120.0f * s, 0.0f)))
                    open(false, "Close button");
            }
        }
        ImGui::End();
        runCapture();
        runPadCapture();

        ImGui::PopFont();
        style = saved;
    }

    // TEK_MENU_SHOT=<file.png>: one picture 1 s after the menu opens; with a * in the name, one picture of each page,
    // a second apart (the * becomes the page's name)
    const char *shotPath()
    {
        // the movie skip hint's test picture (TEK_SKIP_SHOT=<file.png>: 1 s after it starts to show)
        if (const char *skipShot = env("TEK_SKIP_SHOT"); skipShot && g_ready && g_skipAge >= 1.0 && g_skipAge < 4.0)
        {
            static bool taken = false;
            if (!taken)
            {
                taken = true;
                return skipShot;
            }
        }
        // the graphics card screen's test pictures (TEK_GPU_SHOT, TEK_GPU_SHOT_PICKED)
        if (g_ready && g_gpuNeeded && g_gpuShownAt >= 0.0)
        {
            const char *first = env("TEK_GPU_SHOT");
            if (first && !g_gpuShot && GetTime() - g_gpuShownAt >= 1.5)
            {
                g_gpuShot = true;
                return first;
            }
            const char *picked = env("TEK_GPU_SHOT_PICKED");
            if (picked && !g_gpuPickedShot && g_gpuPickedAt >= 0.0 && GetTime() - g_gpuPickedAt >= 0.5)
            {
                g_gpuPickedShot = true;
                return picked;
            }
        }
        // the version choice's test pictures (TEK_CHOICE_SHOT, TEK_CHOICE_SHOT_PICKED)
        if (g_ready && versionNeeded() && !g_gpuNeeded && g_choiceShownAt >= 0.0)
        {
            const char *first = env("TEK_CHOICE_SHOT");
            if (first && !g_choiceShot && GetTime() - g_choiceShownAt >= 1.5 && g_choicePicked == 0)
            {
                g_choiceShot = true;
                return first;
            }
            const char *picked = env("TEK_CHOICE_SHOT_PICKED");
            if (picked && !g_choicePickedShot && g_choicePicked != 0 && GetTime() - g_choicePickedAt >= 0.5)
            {
                g_choicePickedShot = true;
                return picked;
            }
        }
        const char *path = env("TEK_MENU_SHOT");
        if (!path || g_shotTaken || !g_open || g_openedAt < 0.0)
            return nullptr;
        static int index = 0;
        static std::string out;
        const std::string pattern = path;
        const size_t star = pattern.find('*');
        const int total = star == std::string::npos ? 1 : PageCount;
        if (star != std::string::npos)
            g_page = std::min(index, PageCount - 1); // the page the next picture shows
        if (GetTime() - g_openedAt < 1.0 + index)
            return nullptr;
        out = star == std::string::npos ? pattern : pattern.substr(0, star) + kPageNames[g_page] + pattern.substr(star + 1);
        if (++index >= total)
            g_shotTaken = true;
        return out.c_str();
    }

    // ---- the achievement toast ----------------------------------------------------------------------------------------
    // Slides in at the top right (0.35 s), stays, slides back out (0.35 s): the badge, "ACHIEVEMENT UNLOCKED", the name,
    // and how many of all are earned now with a bar. The chime plays from the sound code at the same moment.
    namespace
    {
        int g_toastIndex = -1;
        double g_toastAge = 0.0;
        // v1.0.6 (TeK, Dec 10: "make the intro skippable but make sure it plays ... make it nicer"): while a game movie
        // plays and can be skipped (the intro after 3 s, others after 1 s: Pad.cpp), a small "Enter  Skip" pill fades
        // in at the bottom right, stays 4 s and fades out (pressing still skips after that). Seconds since it may
        // show; < 0 = no movie or not yet.
        bool g_skipSaid = false;

        // a small pill at the bottom right: a key cap and a word; fades in, stays kStay s, fades out (t = seconds since
        // it may show). pad = the round green cap of the controller's A.
        void drawKeyPill(double t, double kStay, const char *key, const char *label, bool pad)
        {
            constexpr double kIn = 0.4, kOut = 0.6;
            if (t < 0.0 || t > kIn + kStay + kOut)
                return;
            const float alpha = static_cast<float>(std::clamp(t < kIn ? t / kIn : t > kIn + kStay ? 1.0 - (t - kIn - kStay) / kOut : 1.0, 0.0, 1.0));
            const ImGuiIO &io = ImGui::GetIO();
            const float s = uiScale();
            const float keySize = 17.0f * s, labelSize = 18.0f * s;
            const ImVec2 keyText = g_semibold->CalcTextSizeA(keySize, FLT_MAX, 0.0f, key);
            const ImVec2 labelText = g_regular->CalcTextSizeA(labelSize, FLT_MAX, 0.0f, label);
            const float padX = 14.0f * s, gap = 10.0f * s, h = 44.0f * s;
            const float capW = std::max(keyText.x + 18.0f * s, 30.0f * s), capH = 28.0f * s;
            const float w = padX + capW + gap + labelText.x + padX;
            const float margin = 28.0f * s;
            const float rise = (1.0f - alpha) * 8.0f * s; // floats up a little as it fades in
            const float x = io.DisplaySize.x - margin - w, y = io.DisplaySize.y - margin - h + rise;
            ImDrawList *dl = ImGui::GetForegroundDrawList();
            dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), col(rgb(0x10, 0x11, 0x14, 0.72f), alpha), h * 0.5f);
            dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), col(rgb(0xFF, 0xFF, 0xFF, 0.14f), alpha), h * 0.5f, 0, 1.0f * s);
            // the key cap (round for the controller's A)
            const float cx = x + padX, cy = y + (h - capH) * 0.5f;
            if (pad)
            {
                const ImVec2 c(cx + capW * 0.5f, y + h * 0.5f);
                dl->AddCircleFilled(c, capH * 0.5f, col(rgb(0x3C, 0xB3, 0x71), alpha));
            }
            else
            {
                dl->AddRectFilled(ImVec2(cx, cy), ImVec2(cx + capW, cy + capH), col(rgb(0xF2, 0xF4, 0xFA, 0.92f), alpha), 6.0f * s);
                dl->AddRectFilled(ImVec2(cx, cy + capH - 3.0f * s), ImVec2(cx + capW, cy + capH), col(rgb(0x9A, 0x9C, 0xA6, 0.9f), alpha), 6.0f * s,
                                  ImDrawFlags_RoundCornersBottom);
            }
            dl->AddText(g_semibold, keySize, ImVec2(cx + (capW - keyText.x) * 0.5f, cy + (capH - keyText.y) * 0.5f - 1.0f * s),
                        col(pad ? kText : rgb(0x14, 0x15, 0x19), alpha), key);
            dl->AddText(g_regular, labelSize, ImVec2(cx + capW + gap, y + (h - labelText.y) * 0.5f), col(kText, alpha), label);
        }

        void drawSkipHint()
        {
            const bool pad = IsGamepadAvailable(0);
            drawKeyPill(g_skipAge, 4.0, pad ? "A" : "Enter", "Skip", pad);
        }

        // v1.0.7 (TeK, Dec 10: "PUT IT EVERY WHERE U CAN FOR USERS HOW TO DO IT AND HOW THE F1 WORKS"): once each start,
        // when the game is first running without a movie or a choice screen (10 s after the first frame at the
        // earliest), "F1  Settings" fades in at the bottom right for 7 s. Gone for that start once the menu was opened.
        double g_f1HintStart = -1.0;
        bool g_f1HintDone = false;
        double f1HintAge()
        {
            if (g_f1HintDone || g_f1HintStart < 0.0)
                return -1.0;
            const double age = GetTime() - g_f1HintStart;
            if (age > 8.5 || g_open)
            {
                g_f1HintDone = true;
                return -1.0;
            }
            return age;
        }
        void drawF1Hint()
        {
            const double age = f1HintAge();
            if (age < 0.0)
                return;
            drawKeyPill(age, 7.0, "F1", IsGamepadAvailable(0) ? "Settings  (controller: Back + Start)" : "Settings", false);
        }
    }

    bool toastWanted()
    {
        if (!g_ready || g_appMode)
            return false;
        double movieIn = 0.0;
        bool intro = false;
        const bool moviePlaying = tek_movies::gameMoviePlaying(movieIn, intro);
        g_skipAge = moviePlaying ? movieIn - (intro ? 3.0 : 1.0) : -1.0;
        if (!g_f1HintDone && g_f1HintStart < 0.0 && !moviePlaying && !g_open && !choiceNeeded() && g_firstFrame >= 0.0 &&
            GetTime() - g_firstFrame >= 10.0)
        {
            g_f1HintStart = GetTime();
            std::fprintf(stderr, "[menu] F1 hint shown (%.0f s after the first frame)\n", g_f1HintStart - g_firstFrame);
        }
        const bool f1Hint = f1HintAge() >= 0.0;
        if (g_skipAge >= 0.0 && !g_skipSaid)
        {
            g_skipSaid = true;
            std::fprintf(stderr, "[movies] skip hint shown (%s, %.1f s in)\n", intro ? "the intro" : "a game movie", movieIn);
        }
        const bool toast = tek_achievements::toastNow(g_toastIndex, g_toastAge);
        if (!toast)
            g_toastIndex = -1;
        if (!toast && !f1Hint && (g_skipAge < 0.0 || g_skipAge > 5.0))
            return false;
        // direct present: PCSX2's picture covers raylib's drawing (the window title says it instead, ps2_runtime.cpp)
        return !tek_direct::active();
    }

    void drawToast()
    {
        if (!g_ready)
            return;
        drawSkipHint();
        drawF1Hint();
        if (g_toastIndex < 0)
            return;
        const std::vector<tek_achievements::Entry> all = tek_achievements::list();
        if (g_toastIndex >= static_cast<int>(all.size()))
            return;
        const tek_achievements::Entry &e = all[static_cast<size_t>(g_toastIndex)];
        int earned = 0;
        for (const tek_achievements::Entry &x : all)
            earned += x.earnedAt != 0;
        const ImGuiIO &io = ImGui::GetIO();
        const float s = uiScale();
        constexpr double kSlide = 0.35;
        const double t = g_toastAge;
        double in = t < kSlide ? t / kSlide : t > tek_achievements::kToastSeconds - kSlide ? (tek_achievements::kToastSeconds - t) / kSlide : 1.0;
        in = std::clamp(in, 0.0, 1.0);
        const float ease = static_cast<float>(1.0 - std::pow(1.0 - in, 3.0)); // ease-out cubic
        const float w = 430.0f * s, h = 104.0f * s, margin = 24.0f * s;
        const float x = io.DisplaySize.x - margin - w + (1.0f - ease) * (w + margin * 2.0f), y = margin;
        const float alpha = std::clamp(ease * 1.2f, 0.0f, 1.0f);
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        // a soft shadow, the card, a thin accent edge
        dl->AddRectFilled(ImVec2(x + 4.0f * s, y + 6.0f * s), ImVec2(x + w + 4.0f * s, y + h + 6.0f * s),
                          col(rgb(0, 0, 0, 0.35f), alpha), 18.0f * s);
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), col(rgb(0x16, 0x17, 0x1B, 0.96f), alpha), 18.0f * s);
        dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), col(kAccentSoft, alpha), 18.0f * s, 0, 1.5f * s);
        const float icon = 64.0f * s;
        drawAchievementIcon(dl, ImVec2(x + 20.0f * s + icon * 0.5f, y + h * 0.5f), icon, e, alpha);
        const float tx = x + 36.0f * s + icon;
        // TeKComps: the small see-through TEK mark in front of "ACHIEVEMENT UNLOCKED" (TeK, Dec 5: not on the picture)
        loadLogos();
        float labelX = tx;
        if (g_logoMark.id != 0)
        {
            const float m = 20.0f * s;
            dl->AddImage(ImTextureID(g_logoMark.id), ImVec2(tx, y + 11.0f * s), ImVec2(tx + m, y + 11.0f * s + m), ImVec2(0, 0),
                         ImVec2(1, 1), IM_COL32(255, 255, 255, static_cast<int>(255.0f * alpha)));
            labelX = tx + m + 6.0f * s;
        }
        dl->AddText(g_semibold, 14.0f * s, ImVec2(labelX, y + 14.0f * s), col(kAccent, alpha), "ACHIEVEMENT UNLOCKED");
        dl->AddText(g_semibold, 22.0f * s, ImVec2(tx, y + 32.0f * s), col(kText, alpha), e.title);
        char count[32];
        std::snprintf(count, sizeof(count), "%d / %d", earned, static_cast<int>(all.size()));
        const ImVec2 cs = g_regular->CalcTextSizeA(14.0f * s, FLT_MAX, 0.0f, count);
        const float barRight = x + w - 22.0f * s - cs.x - 10.0f * s;
        drawBar(dl, ImVec2(tx, y + 74.0f * s), ImVec2(barRight, y + 81.0f * s),
                all.empty() ? 0.0f : static_cast<float>(earned) / static_cast<float>(all.size()), alpha);
        dl->AddText(g_regular, 14.0f * s, ImVec2(x + w - 22.0f * s - cs.x, y + 70.0f * s), col(kDim, alpha), count);
    }

    // The click-through test (Dec 7 night), settings program only. TEK_MENU_CLICKS = steps separated by ';':
    // "page:Graphics" (the page tile), "##fg" (a toggle or a list, by its id), "##output/Normal" (an item of an open
    // list), "shot:<name>" (a picture into TEK_MENU_CLICK_DIR). From 1.5 s after the window opens, one step every
    // 0.6 s. A click = the test mouse (rlImGui.h) moves to the control's middle, presses, releases, a frame apart: the
    // same input events a real mouse makes. After each click a [clicktest] line says what the menu now holds; after
    // the last step the program closes.
    namespace
    {
        const char *clickTestStep()
        {
            static const char *script = env("TEK_MENU_CLICKS");
            if (!script)
                return nullptr;
            static std::vector<std::string> steps = []
            {
                std::vector<std::string> v;
                std::string s = env("TEK_MENU_CLICKS");
                for (size_t a = 0; a <= s.size();)
                {
                    size_t b = s.find(';', a);
                    if (b == std::string::npos)
                        b = s.size();
                    if (b > a)
                        v.push_back(s.substr(a, b - a));
                    a = b + 1;
                }
                return v;
            }();
            static size_t next = 0;
            static double nextAt = -1.0;
            static int phase = 0;
            static std::string out;
            rlImGuiTestMouse.on = true;
            if (phase == 1)
            {
                rlImGuiTestMouse.down = true;
                phase = 2;
                return nullptr;
            }
            if (phase == 2)
            {
                rlImGuiTestMouse.down = false;
                phase = 3;
                return nullptr;
            }
            if (phase == 3)
            {
                phase = 0;
                std::fprintf(stderr, "[clicktest] after %s: page=%s output=%d present=%d frame_generation=%d note=\"%s\"\n",
                             steps[next - 1].c_str(), kPageNames[g_page], g_now.output, g_now.present, g_now.frameGen ? 1 : 0,
                             g_fgNote.c_str());
                return nullptr;
            }
            if (nextAt < 0.0)
                nextAt = GetTime() + 1.5;
            if (GetTime() < nextAt)
                return nullptr;
            if (next >= steps.size())
            {
                std::fprintf(stderr, "[clicktest] done (%zu steps)\n", steps.size());
                g_appAction = 2;
                return nullptr;
            }
            const std::string step = steps[next++];
            nextAt = GetTime() + 0.6;
            if (step.rfind("shot:", 0) == 0)
            {
                const char *dir = env("TEK_MENU_CLICK_DIR");
                out = std::string(dir ? dir : ".") + "\\" + step.substr(5) + ".png";
                return out.c_str();
            }
            const auto it = g_itemRects.find(step);
            if (it == g_itemRects.end())
            {
                std::fprintf(stderr, "[clicktest] %s: NOT ON SCREEN\n", step.c_str());
                return nullptr;
            }
            rlImGuiTestMouse.x = (it->second.first.x + it->second.second.x) * 0.5f;
            rlImGuiTestMouse.y = (it->second.first.y + it->second.second.y) * 0.5f;
            rlImGuiTestMouse.down = false;
            phase = 1;
            std::fprintf(stderr, "[clicktest] click %s at %.0f,%.0f\n", step.c_str(), rlImGuiTestMouse.x, rlImGuiTestMouse.y);
            return nullptr;
        }
    }

    int runSettingsApp(const char *argv0)
    {
        // test: TEK_SETTINGS_SELFTEST=save writes a changed value for every option through the menu's own save call, and
        // ends; =show prints what this start read back for each of them ([selftest] line), and ends (no window)
        if (const char *selftest = env("TEK_SETTINGS_SELFTEST"))
        {
            readStartValues();
            if (std::strcmp(selftest, "save") == 0)
            {
                const std::vector<ps2_host_settings::Change> changes = {
                    {"display", "shape", quoted("ultrawide")}, {"display", "fov", "115"}, {"display", "fps_counter", "true"},
                    {"display", "mode", quoted("window")}, {"display", "vsync", "false"}, {"display", "refresh_rate", "120"},
                    {"display", "splash", "false"}, {"display", "fps_lock", "30"}, {"display", "picture_filter", quoted("green_weak")},
                    {"display", "hud_inset", "40"}, {"performance", "game_clock_hz", "120"}, {"graphics", "backend", quoted("vulkan")},
                    {"graphics", "present", quoted("direct")}, {"graphics", "internal_resolution", "4"},
                    {"controls", "mouse_sensitivity", "2.5"}, {"controls", "mouse_aim_sensitivity", "0.8"},
                    {"controls", "mouse_invert_y", "true"}, {"controls", "mouse_look", quoted("stick")},
                    {"controls", "vibration_1", "false"}, {"controls", "keyboard", "2"}, {"sound", "volume", "55"},
                    {"sound", "mute_in_background", "true"}, {"gameplay", "pause_in_background", "true"},
                    {"gameplay", "pc_button_names", "false"}, {"gameplay", "skip_intro", "true"}, {"keys", "cross", quoted("SPACE")},
                    {"display", "hud_scale", "125"}, {"display", "hud_opacity", "60"}, {"display", "hud", "false"},
                    {"display", "screenshot_key", "false"}, {"controls", "aim_hold", "true"}, {"graphics", "hd_textures", "false"}, {"graphics", "hd_level_textures", "true"}, {"sound", "achievement_sound", quoted("chime")},
                    // Dec 7 night: the 9 options added since (now all 42 the menu saves, + a key)
                    {"display", "monitor", "2"}, {"gameplay", "content_version", quoted("original")},
                    {"gameplay", "controller_icons", quoted("playstation")}, {"gameplay", "unlock_all_extras", "true"},
                    {"graphics", "frame_generation", "true"}, {"graphics", "fsr4", "true"},
                    {"graphics", "fsr4_quality", quoted("balanced")}, {"graphics", "low_latency", "false"},
                    {"graphics", "output", quoted("vulkan")}};
                saveValues(changes);
                std::fprintf(stderr, "[selftest] saved %zu values\n", changes.size());
            }
            else if (std::strcmp(selftest, "fg_on") == 0 || std::strcmp(selftest, "output_normal") == 0)
            {
                // the frame generation <-> Vulkan output rule (Dec 7 night), through the menu's own two functions
                const bool fgOn = std::strcmp(selftest, "fg_on") == 0;
                const std::string vkWhy = tek_vkout::vulkanUnavailable();
                const std::string fgWhy = !vkWhy.empty() ? vkWhy : tek_vkout::frameGenUnavailable();
                if (fgOn && !fgWhy.empty())
                    std::fprintf(stderr, "[selftest] fg_on: frame generation greyed out (%s): not turned on\n", fgWhy.c_str());
                else if (fgOn)
                    setFrameGen(true);
                else
                    setOutput(0);
                std::fprintf(stderr, "[selftest] %s: output=%d present=%d frame_generation=%d note=\"%s\"\n", selftest,
                             g_now.output, g_now.present, g_now.frameGen ? 1 : 0, g_fgNote.c_str());
            }
            else
            {
                {
                    const std::string vkWhy = tek_vkout::vulkanUnavailable();
                    std::fprintf(stderr, "[selftest] vulkan=%s frame_generation_row=%s\n",
                                 vkWhy.empty() ? "can start" : vkWhy.c_str(),
                                 (!vkWhy.empty() || !tek_vkout::frameGenUnavailable().empty()) ? "greyed" : "on/off");
                }
                const tek_live::Values &live = tek_live::values();
                const ps2_host_settings::Settings &st = ps2_host_settings::get();
                const StartValues &v = g_start;
                std::fprintf(stderr,
                             "[selftest] wide=%.3f stretch=%d fov=%d fps_counter=%d mode=%d vsync=%d refresh=%d/%d splash=%d "
                             "fps_lock=%d filter=%d hud_inset=%d clock=%d backend=%d present=%d resolution=%d sens=%.2f "
                             "aim=%.2f invert=%d look=%d vibration1=%d keyboard=%d volume=%d mute_bg=%d pause_bg=%d "
                             "pc_words=%d skip_intro=%d cross=%s hud_scale=%d hud_opacity=%d hud=%d screenshot_key=%d aim_hold=%d hd_textures=%d hd_level_textures=%d achievement_sound=%d "
                             "monitor=%d version=%d icons=%d unlock_extras=%d frame_generation=%d fsr4=%d fsr4_quality=%d "
                             "low_latency=%d output=%d\n",
                             live.wideAspect.load(), live.stretch.load() ? 1 : 0, live.fov.load(), live.fpsCounter.load() ? 1 : 0,
                             v.mode, v.vsync ? 1 : 0, v.refresh, v.refreshHz, v.splash ? 1 : 0, live.fpsLock.load(),
                             live.pictureFilter.load(), live.hudInset.load(), v.clockHz, v.backend, v.present, v.resolution,
                             live.mouseSens.load(), live.aimSens.load(), live.invertY.load() ? 1 : 0, v.mouseLook,
                             st.vibration[0] ? 1 : 0, v.keyboardPlayer, live.volume.load(), live.muteInBackground.load() ? 1 : 0,
                             live.pauseInBackground.load() ? 1 : 0, live.pcWords.load() ? 1 : 0, v.skipIntro ? 1 : 0,
                             tek_live::binding("CROSS").c_str(), live.hudScale.load(), live.hudOpacity.load(),
                             live.hudVisible.load() ? 1 : 0, live.screenshotKey.load() ? 1 : 0, live.aimHold.load() ? 1 : 0,
                             v.hdTextures ? 1 : 0, v.hdLevel ? 1 : 0, v.achievementSound, v.monitor + 1,
                             v.contentVersion, live.padIcons.load(), v.unlockExtras ? 1 : 0, v.frameGen ? 1 : 0,
                             v.fsr4 ? 1 : 0, v.fsrQuality, live.lowLatency.load() ? 1 : 0, v.output);
            }
            return 0;
        }
        g_appMode = true;
        // tests: TEK_WINDOW_NO_FOCUS=1 shows the window without taking the front, TEK_MONITOR=<n> puts it on screen n (the
        // same two switches as the game's window), so a click-through runs on the test screen while the PC is in use
        const char *noFocusEnv = env("TEK_WINDOW_NO_FOCUS");
        const bool noFocus = noFocusEnv && noFocusEnv[0] != '0';
        SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT | FLAG_MSAA_4X_HINT |
                       (noFocus ? (FLAG_WINDOW_HIDDEN | FLAG_WINDOW_UNFOCUSED) : 0u));
        InitWindow(1280, 800, "TeKComps: The Punisher - Settings");
        if (!IsWindowReady())
            return 1;
        if (const char *screen = env("TEK_MONITOR"))
        {
            const int m = std::atoi(screen) - 1;
            if (m >= 0 && m < GetMonitorCount())
            {
                const Vector2 at = GetMonitorPosition(m);
                SetWindowPosition(static_cast<int>(at.x) + (GetMonitorWidth(m) - 1280) / 2,
                                  static_cast<int>(at.y) + (GetMonitorHeight(m) - 800) / 2);
            }
        }
        if (noFocus)
        {
            tekShowNoActivate(GetWindowHandle());
            std::fprintf(stderr, "[settings app] shown without focus (test)\n");
        }
        SetExitKey(KEY_NULL); // Esc is ours (it closes a list first)
        SetTargetFPS(60);
        rlImGuiSetup(true);
        initialize();
        open(true, "settings program");
        std::fprintf(stderr, "[settings app] open\n");
        const double quitAfter = envSeconds("TEK_SETTINGS_APP_SECONDS");
        const double started = GetTime();
        // test: TEK_TOAST_TEST=1 earns "Roll the credits" (use a test TEK_ACHIEVEMENTS_FILE) and draws its toast over
        // the menu, so TEK_MENU_SHOT shows it (the game draws the same toast over the game)
        const bool toastTest = env("TEK_TOAST_TEST") != nullptr;
        if (toastTest)
            tek_achievements::noteMovie("\\MOVIES\\CREDITS.BIK;1");
        g_clickTest = env("TEK_MENU_CLICKS") != nullptr;
        while (!WindowShouldClose() && g_appAction == 0)
        {
            update();
            BeginDrawing();
            ClearBackground(Color{0x12, 0x14, 0x18, 0xFF});
            rlImGuiBegin();
            if (g_clickTest)
                g_itemRects.clear(); // only what this frame draws can be clicked
            draw();
            if (toastTest && tek_achievements::toastNow(g_toastIndex, g_toastAge))
                drawToast();
            rlImGuiEnd();
            EndDrawing();
            const char *clickShot = clickTestStep();
            if (clickShot)
            {
                Image picture = LoadImageFromScreen();
                ExportImage(picture, clickShot);
                UnloadImage(picture);
                std::fprintf(stderr, "[clicktest] picture %s\n", clickShot);
            }
            if (const char *shot = shotPath())
            {
                Image picture = LoadImageFromScreen(); // (TakeScreenshot would drop the folder)
                ExportImage(picture, shot);
                UnloadImage(picture);
                std::fprintf(stderr, "[settings app] picture %s\n", shot);
            }
            if (quitAfter >= 0.0 && GetTime() - started >= quitAfter)
                g_appAction = env("TEK_SETTINGS_APP_PLAY") ? 1 : 2; // test: as if PLAY / Quit were clicked
        }
        const int action = g_appAction;
        rlImGuiShutdown();
        CloseWindow();
        if (action != 1)
        {
            std::fprintf(stderr, "[settings app] closed\n");
            return 0;
        }
#if defined(_WIN32)
        // PLAY: this same program again, without --settings (it reads the settings just saved)
        std::error_code error;
        const std::filesystem::path self = std::filesystem::absolute(argv0 ? argv0 : "", error);
        const std::wstring quoted = L"\"" + self.wstring() + L"\"";
        const wchar_t *args[] = {quoted.c_str(), nullptr};
        const intptr_t child = _wspawnv(_P_NOWAIT, self.c_str(), args);
        std::fprintf(stderr, "[settings app] PLAY: %s\n", child == -1 ? "could not start the game" : "game started");
        return child == -1 ? 1 : 0;
#else
        return 0;
#endif
    }
}