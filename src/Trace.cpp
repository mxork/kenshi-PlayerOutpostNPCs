// Building::getGUIData fills the selected building's info panel. The last
// building it filled is one way to know which building is selected (the
// first run showed PlayerInterface::selectedObject is not it). Its calls are
// also traced: the buttons could become lines in that panel.
#include "Hook.h"
#include "Merchant.h"
#include "Trace.h"

#include <kenshi/util/hand.h>

#include <windows.h>
#include <intrin.h>

#include <kenshi/Building/Building.h>
#include <kenshi/Building/DoorStuff.h>
#include <kenshi/Faction.h>
#include <kenshi/gui/DatapanelGUI.h>

#include <cstdio>

namespace
{
    hand s_lastGui;
    DWORD s_lastGuiTime = 0;

    void (*getGUIData_orig)(Building*, DatapanelGUI*, int);
    void getGUIData_hook(Building* self, DatapanelGUI* panel, int category)
    {
        getGUIData_orig(self, panel, category);
        panelButtons(self, panel, category, false);
        s_lastGui = hand(self);
        s_lastGuiTime = GetTickCount();
        char key[64];
        std::sprintf(key, "gui/%p/%d", static_cast<void*>(panel), category);
        ponlog::trace(key, LogLine("trace").s("fn", "building_gui")
            .s("building", self->getName()).i("category", category)
            .b("player", self->isThePlayer()));
    }

    // a door's panel (a house's, when the house is clicked): the door's lines
    // are added here, after the base Building::getGUIData
    void (*doorGUIData_orig)(DoorStuff*, DatapanelGUI*, int);
    void doorGUIData_hook(DoorStuff* self, DatapanelGUI* panel, int category)
    {
        doorGUIData_orig(self, panel, category);
        panelButtons(self, panel, category, true);
    }

    // Building::getGUIData's overrides do not call it (each dispatches the
    // categories itself; re/out_panelcat.c), so the panel line is added
    // from each: ProductionBuilding (also Farm and Furnace, which call it),
    // CraftingBuilding, UseableStuff, ResearchBuilding, TurretBuilding.
    // RVAs from re/labels.txt (Steam 1.0.65).
    typedef void (*GuiData)(Building*, DatapanelGUI*, int);
    struct Override
    {
        const char* name;
        uintptr_t rva;
        GuiData orig;
    };
    Override s_overrides[] = {
        { "ProductionBuilding::getGUIData", 0x2ffe70, NULL },
        { "CraftingBuilding::getGUIData", 0x2ff030, NULL },
        { "UseableStuff::getGUIData", 0x304e50, NULL },
        { "ResearchBuilding::getGUIData", 0x309640, NULL },
        { "TurretBuilding::getGUIData", 0x30c260, NULL },
    };

    template <int N>
    void overrideGUIData_hook(Building* self, DatapanelGUI* panel, int category)
    {
        s_overrides[N].orig(self, panel, category);
        panelButtons(self, panel, category, false);
    }

    GuiData s_overrideHooks[] = { overrideGUIData_hook<0>, overrideGUIData_hook<1>,
        overrideGUIData_hook<2>, overrideGUIData_hook<3>, overrideGUIData_hook<4> };

    // Run 6: a converted house became the player's again around a save. Logs
    // every faction change of a converted building with the caller's RVA.
    void (*setFaction_orig)(Building*, Faction*, ActivePlatoon*);
    void setFaction_hook(Building* self, Faction* f, ActivePlatoon* a)
    {
        void* caller = _ReturnAddress();
        setFaction_orig(self, f, a);
        // converted ones, and any house with a resident template becoming the
        // player's (to catch what takes them back after a load)
        if (!merchant::converted(self) && !(self->residentSquadTemplate && self->isThePlayer()))
            return;
        uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleA(NULL));
        char rva[32];
        std::sprintf(rva, "0x%llx",
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(caller) - base));
        ponlog::event(LogLine("set_faction").s("building", self->getName())
            .s("faction", f ? f->getName() : "").b("player", self->isThePlayer())
            .s("caller_rva", rva));
    }
}

Building* lastGuiBuilding(unsigned long maxAgeMs)
{
    if (!s_lastGuiTime || GetTickCount() - s_lastGuiTime > maxAgeMs || !s_lastGui.isValid())
        return NULL;
    return s_lastGui.getBuilding();
}

void installTrace()
{
    installHook("Building::getGUIData", &Building::_NV_getGUIData, getGUIData_hook,
        &getGUIData_orig);
    installHook("DoorStuff::getGUIData", &DoorStuff::_NV_getGUIData, doorGUIData_hook,
        &doorGUIData_orig);
    installHook("Building::setFaction", &Building::_NV_setFaction, setFaction_hook,
        &setFaction_orig);
    char* base = reinterpret_cast<char*>(GetModuleHandleA(NULL));
    for (size_t i = 0; i < sizeof(s_overrides) / sizeof(s_overrides[0]); ++i)
    {
        bool ok = KenshiLib::SUCCESS == KenshiLib::AddHook(base + s_overrides[i].rva,
            s_overrideHooks[i], &s_overrides[i].orig);
        ponlog::always(LogLine("hook").s("name", s_overrides[i].name).b("ok", ok));
    }
}
