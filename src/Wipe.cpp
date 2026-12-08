// Log-only hooks (2026-12-08): a resident house lost its preset furniture,
// preset items and layout name between two autosaves, with owner, residents
// template and squad unchanged (not our evict). Every game path found that
// clears an interior (0x54ea40) is hooked here and logged when it touches a
// resident house, with the game's callers: Building::setDestroyed (wrecked
// buildings), Building::confirmDismantle, Town::_setMainResident (and
// Town::chooseResidents, its only caller, at zone load). Nothing is changed.
// Not reproduced (walkway raised above Y 1000, many quicksave/loads):
// probably an engine bug; kept to catch it if it happens again.
#include "Hook.h"
#include "Merchant.h"

#include <kenshi/Building/Building.h>
#include <kenshi/Town.h>
#include <kenshi/GameData.h>
#include <kenshi/util/lektor.h>

#include <windows.h>

#include <cstdio>
#include <string>

namespace
{
    // return addresses inside Kenshi_x64.exe, as RVAs, nearest first
    std::string gameCallers()
    {
        void* frames[16];
        USHORT n = RtlCaptureStackBackTrace(1, 16, frames, NULL);
        uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleA(NULL));
        const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const IMAGE_NT_HEADERS* nt =
            reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        uintptr_t end = base + nt->OptionalHeader.SizeOfImage;
        std::string out;
        int kept = 0;
        for (USHORT i = 0; i < n && kept < 6; ++i)
        {
            uintptr_t a = reinterpret_cast<uintptr_t>(frames[i]);
            if (a < base || a >= end)
                continue;
            char buf[24];
            std::sprintf(buf, "%s0x%llx", out.empty() ? "" : ",",
                static_cast<unsigned long long>(a - base));
            out += buf;
            ++kept;
        }
        return out;
    }

    // cheap fields first: chooseResidents passes every building of the
    // zones being loaded
    bool resident(Building* b)
    {
        return b && b->residentSquadTemplate && merchant::converted(b);
    }

    std::string townName(TownBase* t)
    {
        return t ? t->getName() : std::string();
    }

    void (*setDestroyed_orig)(Building*, bool);
    void setDestroyed_hook(Building* self, bool d)
    {
        bool ours = resident(self);
        bool was = ours && self->isDestroyed();
        setDestroyed_orig(self, d);
        if (!ours)
            return;
        ponlog::event(LogLine("wipe_set_destroyed").s("building", self->getName())
            .b("destroyed", d).b("was_destroyed", was).s("callers", gameCallers()));
    }

    void (*confirmDismantle_orig)(Building*, int);
    void confirmDismantle_hook(Building* self, int r)
    {
        if (resident(self))
            ponlog::event(LogLine("wipe_dismantle").s("building", self->getName())
                .i("r", r).s("callers", gameCallers()));
        confirmDismantle_orig(self, r);
    }

    bool (*setMainResident_orig)(Town*, Building*, GameData*, bool);
    bool setMainResident_hook(Town* self, Building* b, GameData* residents, bool force)
    {
        bool ours = resident(b);
        std::string before = ours && b->residentSquadTemplate ? b->residentSquadTemplate->name : "";
        bool r = setMainResident_orig(self, b, residents, force);
        if (ours)
            ponlog::event(LogLine("wipe_set_main_resident").s("building", b->getName())
                .s("town", townName(self)).s("residents", residents ? residents->name : "")
                .s("template_before", before)
                .s("template_after", b->residentSquadTemplate ? b->residentSquadTemplate->name : "")
                .b("force", force).b("result", r).s("callers", gameCallers()));
        return r;
    }

    void (*chooseResidents_orig)(Town*, const lektor<Building*>&);
    void chooseResidents_hook(Town* self, const lektor<Building*>& buildings)
    {
        int ours = 0;
        for (uint32_t i = 0; i < buildings.size(); ++i)
            if (resident(buildings[i]))
                ++ours;
        if (ours)
            ponlog::event(LogLine("wipe_choose_residents").s("town", townName(self))
                .i("buildings", static_cast<long>(buildings.size())).i("resident_houses", ours));
        chooseResidents_orig(self, buildings);
    }
}

void installWipeLog()
{
    installHook("Building::setDestroyed", &Building::_NV_setDestroyed, setDestroyed_hook,
        &setDestroyed_orig);
    installHook("Building::confirmDismantle", &Building::_NV_confirmDismantle,
        confirmDismantle_hook, &confirmDismantle_orig);
    installHook("Town::_setMainResident", &Town::_setMainResident, setMainResident_hook,
        &setMainResident_orig);
    installHook("Town::chooseResidents", &Town::chooseResidents, chooseResidents_hook,
        &chooseResidents_orig);
}
