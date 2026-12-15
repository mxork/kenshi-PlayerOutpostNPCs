#include "Settings.h"

#include <Debug.h>

#include <cstdlib>
#include <fstream>
#include <string>

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

// showButtons, showAiButton, outdoorWork, showVisitorButton,
// showTransferButton, debugLog (in the struct's order)
Settings g_settings = { true, false, false, false, false, false };

namespace
{
    // settings.ini lives next to this DLL, i.e. in the mod folder
    std::string settingsPath()
    {
        HMODULE module = NULL;
        char path[MAX_PATH] = { 0 };
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                    | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(&g_settings), &module)
            || !GetModuleFileNameA(module, path, MAX_PATH))
            return "";
        std::string result(path);
        size_t slash = result.find_last_of("\\/");
        if (slash == std::string::npos)
            return "";
        return result.substr(0, slash + 1) + "settings.ini";
    }

    std::string trim(const std::string& s)
    {
        size_t a = s.find_first_not_of(" \t\r");
        size_t b = s.find_last_not_of(" \t\r");
        return a == std::string::npos ? "" : s.substr(a, b - a + 1);
    }
}

void loadSettings()
{
    std::ifstream file(settingsPath().c_str());
    std::string line;
    while (std::getline(file, line)) // a missing file keeps the defaults
    {
        size_t equals = line.find('=');
        if (equals == std::string::npos)
            continue;
        std::string key = trim(line.substr(0, equals));
        int value = std::atoi(line.c_str() + equals + 1);
        if (key == "showButtons")
            g_settings.showButtons = value != 0;
        else if (key == "showAiButton")
            g_settings.showAiButton = value != 0;
        else if (key == "outdoorWork")
            g_settings.outdoorWork = value != 0;
        else if (key == "showVisitorButton")
            g_settings.showVisitorButton = value != 0;
        else if (key == "showTransferButton")
            g_settings.showTransferButton = value != 0;
        else if (key == "debugLog")
            g_settings.debugLog = value != 0;
    }
}

void saveSettings()
{
    std::ofstream file(settingsPath().c_str());
    file << "showButtons=" << (g_settings.showButtons ? 1 : 0) << "\n"
         << "showAiButton=" << (g_settings.showAiButton ? 1 : 0) << "\n"
         << "outdoorWork=" << (g_settings.outdoorWork ? 1 : 0) << "\n"
         << "showVisitorButton=" << (g_settings.showVisitorButton ? 1 : 0) << "\n"
         << "showTransferButton=" << (g_settings.showTransferButton ? 1 : 0) << "\n"
         << "debugLog=" << (g_settings.debugLog ? 1 : 0) << "\n";
    if (!file)
        ErrorLog("PlayerOutpostNPCs: could not save settings.ini");
}
