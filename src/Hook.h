// Installs one hook and logs whether it took.
#pragma once

#include "Log.h"

#include <Debug.h>
#include <core/Functions.h>

template <typename Target, typename Detour>
bool installHook(const char* name, Target target, Detour detour, Detour* original)
{
    bool ok = KenshiLib::SUCCESS == KenshiLib::AddHook(
        KenshiLib::GetRealAddress(target), detour, original);
    ponlog::always(LogLine("hook").s("name", name).b("ok", ok));
    if (!ok)
        ErrorLog(std::string("PlayerOutpostNPCs: could not hook ") + name);
    return ok;
}

class Building;
class DatapanelGUI;
void panelButtons(Building* self, DatapanelGUI* panel, int category, bool fromDoor);  // Ui.cpp
void installUi();       // Ui.cpp: the buttons and the main loop
void installOptionsUi(); // OptionsUi.cpp: the settings window
void installTrace();    // Trace.cpp: hooks that only log
void installWipeLog();  // Wipe.cpp: log what clears a resident house's interior
void installImport();   // Import.cpp: keep resident houses through Import
