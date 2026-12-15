// What the player can change, kept in settings.ini beside the DLL.
// Changed only on the main thread.
#pragma once

#include <string>

struct Settings
{
    bool showButtons;   // the "Add resident" / "Evict" line in a building's panel
    bool showAiButton;  // the "Resident AI" line under Evict (off by default)
    bool outdoorWork;   // residents work the player town's outdoor mines, farms and wells (off by default)
    bool showVisitorButton;
    bool showTransferButton; // "Transfer ownership" / "Return ownership" in a building's panel (off by default) // the "Town squads" button over a town's panel (off by default)
    // test build: what "Add resident" puts in the building (string IDs)
    std::string squad;
    std::string faction;
    std::string preset; // interior preset name; empty: the building's first shop preset
    bool debugLog;      // log to RE_Kenshi_log.txt
};

extern Settings g_settings;

void loadSettings();
void saveSettings();
