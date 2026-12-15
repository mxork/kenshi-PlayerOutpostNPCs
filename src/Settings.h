// What the player can change, kept in settings.ini beside the DLL.
// Changed only on the main thread.
#pragma once

struct Settings
{
    bool showButtons;   // the "Add resident" / "Evict" line in a building's panel
    bool showAiButton;  // the "Resident AI" line under Evict (off by default)
    bool outdoorWork;   // residents work the player town's outdoor mines, farms and wells (off by default)
    bool showVisitorButton;  // the "Town squads" button over a town's panel (off by default)
    bool showTransferButton; // "Transfer ownership" / "Return ownership" in a building's panel (off by default)
    bool debugLog;      // log to RE_Kenshi_log.txt
};

extern Settings g_settings;

void loadSettings();
void saveSettings();
