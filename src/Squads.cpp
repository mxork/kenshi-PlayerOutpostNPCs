#include "Squads.h"

#include <kenshi/Character.h>
#include <kenshi/Faction.h>
#include <kenshi/GameData.h>
#include <kenshi/Platoon.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>

#include <windows.h>

#include <cstring>
#include <string>

namespace
{
    bool sehOwn(Ownerships* own, const hand* h, bool add)
    {
        __try
        {
            if (add)
                own->addOwnedObject(*h);
            else
                own->removeOwnedObject(*h);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
}

namespace
{
    bool sehDestroyPlatoon(Faction* f, Platoon* p)
    {
        __try
        {
            f->destroyPlatoon(p);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    Building* sehHome(Platoon* p)
    {
        __try
        {
            const hand& h = p->ownerships._homeBuilding;
            return h.isValid() ? h.getBuilding() : NULL;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    void addHomed(const lektor<Platoon*>& list, Building* home, std::vector<Platoon*>& out)
    {
        for (uint32_t i = 0; i < list.size(); ++i)
            if (list[i] && sehHome(list[i]) == home)
                out.push_back(list[i]);
    }
}

namespace
{
    // ---- Blackboard (1.0.65 RVAs; layouts from the decompiles in
    // NPC_AI_EDITOR.md): +0x48 current AIPackage*, +0x58 replacementAI
    // (std::string), +0xA0 the Platoon, +0x100 a template override
    const uintptr_t RVA_CLEAR_ALL_PACKAGES = 0x26bba0;
    const uintptr_t RVA_ADD_PACKAGES = 0x2715e0;
    const uintptr_t RVA_REPLACE_AI_PACKAGE = 0x2723f0;
    const uintptr_t RVA_GET_PACKAGE = 0x27ed20;
    const uintptr_t RVA_ACTIVATE_CURRENT_PACKAGE = 0x272160;

    typedef void (*BbClear)(char*);
    typedef void (*BbWithData)(char*, GameData*);
    typedef void* (*BbGetPackage)(char*, const std::string*);
    typedef void (*BbActivate)(char*, void*);

    template <typename F>
    F gameFunction(uintptr_t rva)
    {
        return reinterpret_cast<F>(reinterpret_cast<char*>(GetModuleHandleA(NULL)) + rva);
    }

    char* sehBlackboard(Platoon* p)
    {
        __try { return reinterpret_cast<char*>(p->blackboard); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    std::string* replacementField(char* bb)
    {
        return reinterpret_cast<std::string*>(bb + 0x58);
    }

    bool sehCopyString(const std::string* s, char* out, size_t size)
    {
        __try
        {
            std::strncpy(out, s->c_str(), size - 1);
            out[size - 1] = 0;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return false; }
    }

    // AIPackage+0x68 packageData, GameData::stringID
    const std::string* sehCurrentId(char* bb)
    {
        __try
        {
            char* package = *reinterpret_cast<char**>(bb + 0x48);
            if (!package)
                return NULL;
            GameData* data = *reinterpret_cast<GameData**>(package + 0x68);
            return data ? &data->stringID : NULL;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    bool sehReplace(char* bb, GameData* package)
    {
        __try
        {
            gameFunction<BbWithData>(RVA_REPLACE_AI_PACKAGE)(bb, package);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    GameData* sehTemplate(Platoon* p, char* bb)
    {
        __try
        {
            GameData* t = *reinterpret_cast<GameData**>(bb + 0x100);
            return t ? t : p->squadTemplate;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    bool sehReset(char* bb, GameData* tpl, const std::string* activate)
    {
        __try
        {
            replacementField(bb)->clear();  // writes the terminator, frees nothing
            gameFunction<BbClear>(RVA_CLEAR_ALL_PACKAGES)(bb);
            gameFunction<BbWithData>(RVA_ADD_PACKAGES)(bb, tpl);
            void* package = activate->empty() ? NULL
                : gameFunction<BbGetPackage>(RVA_GET_PACKAGE)(bb, activate);
            if (package)
                gameFunction<BbActivate>(RVA_ACTIVATE_CURRENT_PACKAGE)(bb, package);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
}

namespace squads
{
    Info info(Platoon* p)
    {
        Info out = { false, 0, false, false };
        ActivePlatoon* active = p ? p->getActivePlatoon() : NULL;
        if (!active)
            return out;
        out.active = true;
        out.size = active->getSquadSize();
        out.trader = active->getIsTrader();
        out.vendor = active->getHasVendorList();
        return out;
    }

    void characters(Platoon* p, std::vector<Character*>& out)
    {
        ActivePlatoon* active = p ? p->getActivePlatoon() : NULL;
        if (!active)
            return;
        for (uint32_t i = 0; i < active->things.size(); ++i)
        {
            RootObject* o = active->things[i];
            if (o && o->getDataType() == CHARACTER)
                out.push_back(static_cast<Character*>(o));
        }
    }

    Character* leader(Platoon* p)
    {
        ActivePlatoon* active = p ? p->getActivePlatoon() : NULL;
        return active ? active->getSquadLeader() : NULL;
    }

    void homedAt(Faction* f, Building* home, std::vector<Platoon*>& out)
    {
        if (!f)
            return;
        addHomed(f->activePlatoons, home, out);
        addHomed(f->unloadedPlatoons, home, out);
    }

    bool destroyPlatoon(Faction* f, Platoon* p)
    {
        return f && p && sehDestroyPlatoon(f, p);
    }

    bool isActive(Platoon* p)
    {
        return p && p->getActivePlatoon() != NULL;
    }

    bool own(Ownerships* owner, const hand& what, bool add)
    {
        return owner && sehOwn(owner, &what, add);
    }

    std::string replacementAI(Platoon* p)
    {
        char* bb = p ? sehBlackboard(p) : NULL;
        char out[256];
        if (!bb || !sehCopyString(replacementField(bb), out, sizeof(out)))
            return "";
        return out;
    }

    std::string currentPackage(Platoon* p)
    {
        char* bb = p ? sehBlackboard(p) : NULL;
        const std::string* id = bb ? sehCurrentId(bb) : NULL;
        char out[256];
        if (!id || !sehCopyString(id, out, sizeof(out)))
            return "";
        return out;
    }

    bool replaceAI(Platoon* p, GameData* package)
    {
        char* bb = p ? sehBlackboard(p) : NULL;
        return bb && package && sehReplace(bb, package);
    }

    GameData* aiTemplate(Platoon* p)
    {
        char* bb = p ? sehBlackboard(p) : NULL;
        return bb ? sehTemplate(p, bb) : NULL;
    }

    bool resetAI(Platoon* p, const std::string& activate)
    {
        char* bb = p ? sehBlackboard(p) : NULL;
        GameData* tpl = bb ? sehTemplate(p, bb) : NULL;
        return tpl && sehReset(bb, tpl, &activate);
    }
}
