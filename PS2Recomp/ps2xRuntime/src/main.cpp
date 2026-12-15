#include "ps2_runtime.h"
#include "runtime/tek_restart.h"
#include "runtime/ps2_host_settings.h"
#include "runtime/ps2_host_update.h"
#if defined(_WIN32)
#include "runtime/tek_vk_output.h"
#include "runtime/tek_pc_check.h"
#include "runtime/tek_live_settings.h"
#endif
#include "games_database.h"
#if defined(PS2X_ENABLE_DEBUG_UI) && !defined(PLATFORM_VITA)
#include "ps2_debug_panel.h"
#include "lib/tek_settings_menu.h"
#endif

#ifdef _DEBUG
#include "ps2_log.h"
#endif

#include <iostream>
#include <string>
#include <filesystem>
#include <exception>
#include <algorithm>
#include <cstdlib>
#include <cstdio>

#if defined(__ANDROID__)
#include <android/log.h>
#include <unistd.h>
#include <thread>
#include <cstdio>
#include <cstring>
#endif

namespace
{
#if defined(__ANDROID__)
    int g_logcatPipeFds[2]{-1, -1};
    std::thread g_logcatThread;

    void stopLogcatRedirect()
    {
        std::fflush(stdout);
        std::fflush(stderr);
        close(STDOUT_FILENO);
        close(STDERR_FILENO);
        if (g_logcatPipeFds[1] >= 0)
        {
            close(g_logcatPipeFds[1]);
            g_logcatPipeFds[1] = -1;
        }
        if (g_logcatThread.joinable())
        {
            g_logcatThread.join();
        }
    }

    void redirectStdioToLogcat()
    {
        if (pipe(g_logcatPipeFds) != 0)
        {
            return;
        }

        setvbuf(stdout, nullptr, _IOLBF, 0);
        setvbuf(stderr, nullptr, _IONBF, 0);
        dup2(g_logcatPipeFds[1], STDOUT_FILENO);
        dup2(g_logcatPipeFds[1], STDERR_FILENO);

        g_logcatThread = std::thread([]()
                                     {
                                         FILE *reader = fdopen(g_logcatPipeFds[0], "r");
                                         if (!reader)
                                         {
                                             return;
                                         }
                                         char line[1024];
                                         while (fgets(line, sizeof(line), reader))
                                         {
                                             size_t len = std::strlen(line);
                                             if (len > 0 && line[len - 1] == '\n')
                                             {
                                                 line[len - 1] = '\0';
                                             }
                                             __android_log_write(ANDROID_LOG_INFO, "ps2x", line);
                                         }
                                         fclose(reader);
                                         g_logcatPipeFds[0] = -1;
                                     });
        if (std::atexit(stopLogcatRedirect) != 0)
        {
            close(STDOUT_FILENO);
            close(STDERR_FILENO);
            close(g_logcatPipeFds[1]);
            g_logcatPipeFds[1] = -1;
            if (g_logcatThread.joinable())
            {
                g_logcatThread.join();
            }
        }
    }
#endif

    void setupTerminateLogger() // to help on release build crashs
    {
        std::set_terminate([]()
                           {
                               std::cerr << "[terminate] unhandled exception" << std::endl;
                               const std::exception_ptr ep = std::current_exception();
                               if (ep)
                               {
                                   try
                                   {
                                       std::rethrow_exception(ep);
                                   }
                                   catch (const std::system_error &e)
                                   {
                                       std::cerr << "[terminate] std::system_error code=" << e.code().value()
                                                 << " category=" << e.code().category().name()
                                                 << " message=" << e.what() << std::endl;
                                   }
                                   catch (const std::exception &e)
                                   {
                                       std::cerr << "[terminate] std::exception: " << e.what() << std::endl;
                                   }
                                   catch (...)
                                   {
                                       std::cerr << "[terminate] non-std exception" << std::endl;
                                   }
                               }
                               std::abort(); });
    }

    std::string normalizeGameId(const std::string &folderName)
    {
        std::string result = folderName;

        size_t underscore = result.find('_');
        if (underscore != std::string::npos)
            result[underscore] = '-';

        size_t dot = result.find('.');
        if (dot != std::string::npos)
            result.erase(dot, 1);

        std::ranges::transform(result, result.begin(), [](unsigned char character)
                               { return static_cast<char>(std::toupper(character)); });

        return result;
    }

    std::filesystem::path getExecutablePath(int argc, char *argv[])
    {
        if (argc >= 2 && argv[1] && argv[1][0] != '\0')
        {
            std::cout << "Using argv boot path" << std::endl;
            return std::filesystem::path(argv[1]);
        }
#if defined(PS2X_DEFAULT_BOOT_ELF)
        std::cout << "Using default boot file" << std::endl;
        const std::filesystem::path configuredPath = std::filesystem::path(PS2X_DEFAULT_BOOT_ELF);
#if defined(PLATFORM_VITA)
        return configuredPath;
#endif
        if (configuredPath.is_absolute())
        {
            return configuredPath;
        }
        // relative: from the current folder, else from the program's own folder (started from a shortcut elsewhere)
        const std::filesystem::path fromCurrent = (std::filesystem::current_path() / configuredPath).lexically_normal();
        std::error_code error;
        if (!std::filesystem::exists(fromCurrent, error) && argc > 0 && argv[0] && argv[0][0] != '\0')
        {
            const std::filesystem::path fromProgram =
                (std::filesystem::absolute(argv[0], error).parent_path() / configuredPath).lexically_normal();
            if (std::filesystem::exists(fromProgram, error))
                return fromProgram;
        }
        return fromCurrent;
#else
        throw std::runtime_error("Unable to determine executable path. Pass the guest ELF as argv[1] or define PS2X_DEFAULT_BOOT_ELF.");
#endif
    }
}

#if defined(_WIN32)
#include <ctime>
#include <cwchar>
#include <cstdlib>
namespace
{
    // A windowed build (PS2X_SHOW_WINDOWS_CONSOLE=OFF) started from a shortcut has nowhere to print: then its output
    // goes to logs\game.log and logs\game.log.err beside the program, as when a launcher redirects it there.
    void sendUnseenOutputToLogs(const char *argv0)
    {
        if (_fileno(stderr) >= 0)
            return; // a console, or a launcher's redirection
        std::error_code error;
        // the program's full path in any language (argv[0] is in the ANSI code page)
        // (no windows.h here: it clashes with raylib's names)
        wchar_t *selfPtr = nullptr;
        const std::wstring self = (_get_wpgmptr(&selfPtr) == 0 && selfPtr) ? std::wstring(selfPtr) : std::wstring();
        const std::filesystem::path dir = self.empty() ? std::filesystem::path(argv0 ? argv0 : "").parent_path()
                                                       : std::filesystem::path(self).parent_path();
        // Dec 9 (v1.0.3): in an install (recompdata\game beside recompdata\setup), one log per run in recompdata\logs
        // (where the launcher puts its game logs and the README points); else logs\ beside the program as before
        if (std::filesystem::exists(dir.parent_path() / "setup", error) && std::filesystem::exists(dir.parent_path() / "logs", error))
        {
            const std::time_t now = std::time(nullptr);
            std::tm t{};
            localtime_s(&t, &now);
            wchar_t name[64];
            std::wcsftime(name, 64, L"game-%Y-%m-%d-%H%M%S.log", &t);
            // both streams in the one file (append mode: each write lands at the end, so they interleave cleanly)
            const std::filesystem::path file = dir.parent_path() / "logs" / name;
            FILE *out = nullptr;
            FILE *err = nullptr;
            _wfreopen_s(&out, file.c_str(), L"a", stdout);
            _wfreopen_s(&err, file.c_str(), L"a", stderr);
            if (out && err)
            {
                std::setvbuf(stdout, nullptr, _IOLBF, 4096);
                std::setvbuf(stderr, nullptr, _IONBF, 0);
                return;
            }
        }
        std::filesystem::path logs = dir / "logs";
        std::filesystem::create_directories(logs, error);
        FILE *out = nullptr;
        _wfreopen_s(&out, (logs / L"game.log").c_str(), L"w", stdout);
        _wfreopen_s(&out, (logs / L"game.log.err").c_str(), L"w", stderr);
    }
}
#endif

int main(int argc, char *argv[])
{
    tek_restart::remember(); // v1.0.11: the environment the game was given, before settings.toml fills in its switches
#if defined(__ANDROID__)
    redirectStdioToLogcat();
#endif
#if defined(_WIN32)
    sendUnseenOutputToLogs(argc > 0 ? argv[0] : nullptr);
    tek_vkout::installCrashNote(); // Dec 9 (v1.0.3): a crash note in the log with D3D11 too
    tek_pc::installCrashCatcher(); // v1.0.6: + a minidump and crash-<time>.txt in the logs folder
#endif
    setupTerminateLogger();
    // before anything reads a VENDETTA_* switch: the settings fill in the ones the environment doesn't set
    ps2_host_settings::load(argc > 0 ? argv[0] : nullptr);
#if defined(_WIN32)
    tek_pc::logStartupCheck(); // v1.0.6: the start-up system check in the log ([pc] lines)
#endif
    // v1.0.6: the launcher asks for the graphics card screen (TEK_GPU_ASK): the game's first movie waits from the very
    // start until it is closed (tek_settings_menu.cpp shows it; it lets go when there's nothing to show)
    if (const char *gpuAsk = std::getenv("TEK_GPU_ASK"); gpuAsk && *gpuAsk)
        tek_live::choiceOpen().store(true, std::memory_order_relaxed);
#if defined(PS2X_ENABLE_DEBUG_UI) && !defined(PLATFORM_VITA)
    // --settings: the TeKComps settings program (the F1 menu in its own window, PLAY starts the game)
    for (int i = 1; i < argc; ++i)
        if (argv[i] && std::string(argv[i]) == "--settings")
            return tek_settings_menu::runSettingsApp(argv[0]);
#endif
    // a newer release: Update (the launcher takes over, the game ends) or Play; before the window opens
    if (!ps2_host_update::checkAtStart())
    {
        std::cout.flush();
        std::cerr.flush();
        std::_Exit(0);
    }

    try
    {
        std::filesystem::path pathObj = getExecutablePath(argc, argv);

        std::string filePathStr = pathObj.string();
        std::string elfName = pathObj.filename().string();
        std::string normalizedId = normalizeGameId(elfName);

        // TeKComps: the game's name only (no "PS2-Recomp | SLUS_208.64"); the game's overrides set the final title
        std::string windowTitle;
        const char *gameName = getGameName(normalizedId);

#if !defined(PLATFORM_VITA)
        if (gameName)
        {
            windowTitle = std::string("TeKComps: ") + gameName;
        }
        else
#endif
        {
            windowTitle = "TeKComps";
        }

        PS2Runtime runtime;
#if defined(PS2X_ENABLE_DEBUG_UI) && !defined(PLATFORM_VITA)
        // This hook is to prevent leak rlimgui deps to recompiler etc
        PS2DebugPanel debugPanel;
        runtime.setDebugUiCallbacks(
            [](PS2Runtime &rt, void *userData)
            {
                (void)rt;
                static_cast<PS2DebugPanel *>(userData)->initialize();
            },
            [](PS2Runtime &rt, void *userData)
            {
                static_cast<PS2DebugPanel *>(userData)->draw(rt);
            },
            [](PS2Runtime &rt, void *userData)
            {
                (void)rt;
                static_cast<PS2DebugPanel *>(userData)->shutdown();
            },
            &debugPanel);
#endif
        if (!runtime.initialize(windowTitle.c_str()))
        {
            std::cerr << "Failed to initialize PS2 runtime" << std::endl;
            return 1;
        }

        if (!runtime.loadELF(filePathStr))
        {
            std::cerr << "Failed to load ELF file: " << filePathStr << std::endl;
            return 1;
        }

        runtime.run();

#ifdef _DEBUG
        ps2_log::print_saved_location();
#endif
        std::cout.flush();
        std::cerr.flush();
        // v1.0.7: the game's code stopped on an error = a crash for the launcher (Safe mode offer, bug report)
        // v1.0.11: Restart now ends here too (tek_restart::finish starts the game again, or asks the launcher to)
        std::_Exit(tek_pc::gameStopped() ? static_cast<int>(tek_pc::kGameStoppedExitCode) : static_cast<int>(tek_restart::finish()));
    }
    catch (const std::exception &e)
    {
        std::cerr << "[main] fatal exception: " << e.what() << std::endl;
    }
    catch (...)
    {
        std::cerr << "[main] fatal exception: unknown" << std::endl;
    }

    std::cout.flush();
    std::cerr.flush();
    std::_Exit(1);
}
