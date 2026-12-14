#include "runtime/ps2_host_window.h"

#if defined(PS2X_HAS_GLFW)
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <iostream>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>

#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#endif

namespace ps2_host_window
{
    namespace
    {
        GLFWwindowfocusfun g_previous = nullptr;

        // Did the player cause the focus loss? A key Windows switches with (Alt, Tab, Ctrl, the Windows keys) or a mouse
        // button is down, or the player's last keyboard / mouse input was just now (the Windows key opens Start when it
        // is let go). A program taking the front by itself comes with neither.
        bool playerSwitchedAway()
        {
#if defined(_WIN32)
            for (int key : {VK_MENU, VK_TAB, VK_CONTROL, VK_LWIN, VK_RWIN, VK_LBUTTON, VK_RBUTTON, VK_MBUTTON})
                if (GetAsyncKeyState(key) & 0x8000)
                    return true;
            LASTINPUTINFO last{};
            last.cbSize = sizeof(last);
            if (GetLastInputInfo(&last) && GetTickCount() - last.dwTime < 1000u)
                return true;
            return false;
#else
            return true;
#endif
        }

#if defined(_WIN32)
        // Taking the front back: only just after the game took it (the window opened, or came back from the taskbar),
        // which is when the screen switches mode and a program such as Microsoft Copilot's Quick View answers by taking
        // the front; at most twice each time, so the game never fights a program the player wants.
        constexpr auto kTakeBackWindow = std::chrono::seconds(10);
        constexpr int kTakeBacks = 2;
        std::chrono::steady_clock::time_point g_armedAt{};
        int g_takeBacks = 0;

        std::string programOf(HWND window)
        {
            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);
            std::string name;
            if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
            {
                char path[MAX_PATH]{};
                DWORD size = MAX_PATH;
                if (QueryFullProcessImageNameA(process, 0, path, &size))
                {
                    name = path;
                    name = name.substr(name.find_last_of("\\/") + 1);
                }
                CloseHandle(process);
            }
            return name;
        }

        std::string frontProgram()
        {
            HWND front = GetForegroundWindow();
            std::string name = programOf(front);
            if (name.empty())
                name = "an unknown program";
            char title[128]{};
            GetWindowTextA(front, title, sizeof(title));
            return title[0] ? name + " (\"" + title + "\")" : name;
        }

        // Windows' own picture and video takers: Snipping Tool (its overlay, opened by Print Screen or Win+Shift+S),
        // the older screen clipper and Game Bar (Win+G). They come to the front to capture the screen, so the game
        // stays fullscreen under them: minimised, they would capture the window behind it.
        bool isCaptureTool(HWND window)
        {
            const std::string name = programOf(window);
            for (const char *tool : {"SnippingTool.exe", "ScreenClippingHost.exe", "GameBar.exe"})
                if (_stricmp(name.c_str(), tool) == 0)
                    return true;
            return false;
        }

        // Over the next 2 seconds, from a helper thread: the game's window back in front whenever another program
        // still has it and the player hasn't done anything (the other program's window may settle, or come back, a
        // moment later). Windows lets a program bring itself forward when its input is attached to the front window's
        // thread.
        void takeBackSoon(HWND game)
        {
            std::thread([game]() {
                bool tried = false, done = false;
                for (int check = 0; check < 8; ++check)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(250));
                    HWND front = GetForegroundWindow();
                    if (front == game || playerSwitchedAway() || isCaptureTool(front))
                        continue;
                    const DWORD frontThread = GetWindowThreadProcessId(front, nullptr);
                    const DWORD self = GetCurrentThreadId();
                    const bool attached = frontThread != 0 && AttachThreadInput(self, frontThread, TRUE);
                    done = SetForegroundWindow(game) != 0;
                    BringWindowToTop(game);
                    if (attached)
                        AttachThreadInput(self, frontThread, FALSE);
                    tried = true;
                }
                if (tried)
                    std::cerr << "[window] " << (done ? "the game took the front back" : "Windows didn't let the game take the front back")
                              << std::endl;
                else
                    std::cerr << "[window] the game is in front again" << std::endl;
            }).detach();
        }
#endif

        void onFocus(GLFWwindow *window, int focused)
        {
            if (g_previous)
                g_previous(window, focused);
#if defined(_WIN32)
            if (focused && glfwGetWindowMonitor(window) && glfwGetWindowAttrib(window, GLFW_ICONIFIED) == GLFW_FALSE &&
                std::chrono::steady_clock::now() - g_armedAt > kTakeBackWindow)
            {
                g_armedAt = std::chrono::steady_clock::now(); // back in front: the screen's mode may switch again
                g_takeBacks = 0;
            }
#endif
            if (focused || !glfwGetWindowMonitor(window))
                return; // only a fullscreen window losing the front
#if defined(_WIN32)
            if (isCaptureTool(GetForegroundWindow()))
            {
                std::cerr << "[window] " << frontProgram() << " is capturing the screen: the game stays fullscreen" << std::endl;
                return;
            }
#endif
            if (playerSwitchedAway())
            {
                glfwIconifyWindow(window); // the screen gets its own mode back; clicking it or Alt-Tab restores both
                return;
            }
#if defined(_WIN32)
            const std::string who = frontProgram();
            if (std::chrono::steady_clock::now() - g_armedAt < kTakeBackWindow && g_takeBacks < kTakeBacks)
            {
                ++g_takeBacks;
                std::cerr << "[window] " << who << " took the front by itself as the game started: taking it back" << std::endl;
                takeBackSoon(glfwGetWin32Window(window));
                return;
            }
            std::cerr << "[window] " << who << " took the front by itself: the game stays fullscreen (a click or "
                         "Alt-Tab brings it back)"
                      << std::endl;
#else
            std::cerr << "[window] another program took the front by itself: the game stays fullscreen (a click or "
                         "Alt-Tab brings it back)"
                      << std::endl;
#endif
        }
    }

    void minimiseOnlyWhenThePlayerSwitchesAway(GLFWwindow *window)
    {
        if (!window)
            return;
        glfwSetWindowAttrib(window, GLFW_AUTO_ICONIFY, GLFW_FALSE);
#if defined(_WIN32)
        g_armedAt = std::chrono::steady_clock::now();
        g_takeBacks = 0;
#endif
        GLFWwindowfocusfun previous = glfwSetWindowFocusCallback(window, onFocus);
        if (previous != onFocus)
            g_previous = previous;
    }
}
#endif

#include <cstdio>

#if defined(_WIN32) && !defined(PS2X_HAS_GLFW)
extern "C" __declspec(dllimport) void __stdcall DisableProcessWindowsGhosting(void);
#endif

namespace ps2_host_window
{
    void keepTheWindowDuringLongStarts()
    {
#if defined(_WIN32)
        DisableProcessWindowsGhosting();
        std::fprintf(stderr, "[window] Windows' \"Not responding\" box is off for the game (the first start of a new "
                             "version can be busy ~25 s while the graphics driver builds shaders)\n");
#endif
    }
}
