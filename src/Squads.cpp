#include "Squads.h"

#include "Hook.h"
#include "Log.h"
#include "Merchant.h"

#include <kenshi/Character.h>
#include <kenshi/Faction.h>
#include <kenshi/GameData.h>
#include <intrin.h>
#include <cstdio>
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

// ---- home towns

namespace
{
    typedef void (*SetHomeTown)(Ownerships*, TownBase*, SquadType);
    SetHomeTown setHomeTown_orig = NULL;

    // a player town allowed as a non-player squad's home town for now
    // (squads::AllowHomeTown): a spawn for the town or a squad made live
    TownBase* s_allowed = NULL;

    // return address in Ownerships::load 0x623bb0 of its setHomeTown call
    // (the saved "hometown"): a player town there was given by this hook
    const uintptr_t RVA_LOAD_SET_HOME_TOWN = 0x623cf9;

    // why a call is forced (for the log)
    enum Why { NOT_FORCED, RESIDENT, ALLOWED, LOADED };

    // the town's faction if this call is one to force (see Squads.h)
    Faction* sehForceAs(Ownerships* self, TownBase* t, uintptr_t callerRva, Why* why)
    {
        __try
        {
            Faction* mine = self->faction;
            if (!t || !mine || mine->isPlayer)
                return NULL;
            if (t == s_allowed || callerRva == RVA_LOAD_SET_HOME_TOWN)
            {
                *why = t == s_allowed ? ALLOWED : LOADED;
                return merchant::playerTownFaction(t);
            }
            const hand& h = self->_homeBuilding;
            Building* b = h.isValid() ? h.getBuilding() : NULL;
            *why = RESIDENT;
            return b ? merchant::residentHomeTownFaction(b, t) : NULL;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    // setHomeTown with the squad's faction shown as the town's for the
    // call: its only use there is the player / non-player check
    bool sehSetAs(Ownerships* self, TownBase* t, SquadType st, Faction* as)
    {
        Faction* mine = self->faction;
        __try
        {
            self->faction = as;
            setHomeTown_orig(self, t, st);
            self->faction = mine;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            self->faction = mine;
            return false;
        }
    }

    bool sehPlatoonId(Ownerships* self, char* out, size_t size)
    {
        __try
        {
            Platoon* p = self->me;
            if (!p)
                return false;
            const char* id = p->stringID.c_str();
            size_t n = std::strlen(id);
            if (n >= size)
                n = size - 1;
            std::memcpy(out, id, n);
            out[n] = 0;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    void setHomeTown_hook(Ownerships* self, TownBase* t, SquadType st)
    {
        uintptr_t rva = reinterpret_cast<uintptr_t>(_ReturnAddress())
            - reinterpret_cast<uintptr_t>(GetModuleHandleA(NULL));
        Why why = NOT_FORCED;
        Faction* as = self ? sehForceAs(self, t, rva, &why) : NULL;
        if (!as)
        {
            setHomeTown_orig(self, t, st);
            return;
        }
        bool ok = sehSetAs(self, t, st, as);
        char id[128] = { 0 };
        sehPlatoonId(self, id, sizeof(id));
        char caller[32];
        std::sprintf(caller, "0x%llx", static_cast<unsigned long long>(rva));
        static const char* WHY[] = { "", "resident", "allowed", "loaded" };
        ponlog::event(LogLine("home_town_forced").s("platoon", id).i("squad_type", st)
            .s("why", WHY[why]).s("caller_rva", caller).b("ok", ok).b("set", ok && self->_homeTown == t));
    }

    TownBase* sehHomeTown(Platoon* p)
    {
        __try { return p->ownerships._homeTown; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    typedef void (*ReCheckPersistence)(Platoon*);

    bool sehReCheck(Platoon* p, bool* was, bool* after)
    {
        __try
        {
            *was = p->_persistentSquad;
            void** vtable = *reinterpret_cast<void***>(p);
            reinterpret_cast<ReCheckPersistence>(vtable[0xE8 / sizeof(void*)])(p);
            *after = p->_persistentSquad;
            if (*was && !*after)
                p->setPersistentSquad(true);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
}

namespace squads
{
    void installHomeTown()
    {
        installHook("Ownerships::setHomeTown", &Ownerships::setHomeTown, setHomeTown_hook,
            &setHomeTown_orig);
    }

    AllowHomeTown::AllowHomeTown(TownBase* t) : previous(s_allowed)
    {
        if (t && merchant::playerTownFaction(t))
            s_allowed = t;
    }

    AllowHomeTown::~AllowHomeTown()
    {
        s_allowed = previous;
    }

    TownBase* homeTown(Platoon* p)
    {
        return p ? sehHomeTown(p) : NULL;
    }

    bool keptOnUnload(Platoon* p, bool* wasPersistent)
    {
        bool was = false, after = false;
        bool ran = p && sehReCheck(p, &was, &after);
        if (wasPersistent)
            *wasPersistent = was;
        return ran && after;
    }
}

// ---- intruders in a player town
//
// SensoryData::isIntruder_Base 0x851370 (only caller SensoryData::
// assessNeutral 0x8587b0, on characters of the player's faction): true when
// X stands in the observer's home town (observer = SensoryData+0x148), the
// town is not "Open to public" (Town vt+0x298), X is not a slave; the
// observer then calls out an intruder and remembers X (no crime). Since 0.6
// residents and visitors have the player town as home town, so unticking
// "Open to public" would turn them on the player's own characters. The hook
// returns false when the observer's home town is a player town and X is of
// the player's faction or has a player town as home town. The building
// check (isIntruder_Building, trespass in the home building) is untouched.

namespace
{
    const uintptr_t RVA_IS_INTRUDER_BASE = 0x851370;
    typedef bool (*IsIntruderBase)(void* sensory, Character* x);
    IsIntruderBase isIntruderBase_orig = NULL;

    // Character::getOwnerships 0x794b00 for a non-player character:
    // platoon (Character+0x658) -> Platoon (+0x78) -> ownerships
    TownBase* homeTownOf(Character* c)
    {
        ActivePlatoon* a = c ? c->platoon : NULL;
        Platoon* p = a ? a->me : NULL;
        return p ? p->ownerships._homeTown : NULL;
    }

    bool sehExempt(void* sensory, Character* x, bool* exempt)
    {
        __try
        {
            *exempt = false;
            Character* observer = *reinterpret_cast<Character**>(
                static_cast<char*>(sensory) + 0x148);
            TownBase* home = homeTownOf(observer);
            if (!home || !merchant::playerTownFaction(home) || !x)
                return true;
            Faction* f = x->getFaction();
            *exempt = (f && f->isPlayer) || merchant::playerTownFaction(homeTownOf(x)) != NULL;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool sehIntruderOriginal(void* sensory, Character* x)
    {
        __try { return isIntruderBase_orig && isIntruderBase_orig(sensory, x); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool sehIntruderEntry(void* sensory, Character* x)
    {
        __try
        {
            return reinterpret_cast<IsIntruderBase>(reinterpret_cast<char*>(
                GetModuleHandleA(NULL)) + RVA_IS_INTRUDER_BASE)(sensory, x);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool isIntruderBase_hook(void* sensory, Character* x)
    {
        bool exempt = false;
        if (sensory && sehExempt(sensory, x, &exempt) && exempt)
            return false;
        return isIntruderBase_orig(sensory, x);
    }
}

namespace squads
{
    TownBase* homeTownOf(Character* c)
    {
        return ::homeTownOf(c);
    }

    void installIntruder()
    {
        void* target = reinterpret_cast<char*>(GetModuleHandleA(NULL)) + RVA_IS_INTRUDER_BASE;
        bool ok = KenshiLib::SUCCESS == KenshiLib::AddHook(target, isIntruderBase_hook,
            &isIntruderBase_orig);
        ponlog::always(LogLine("hook").s("name", "SensoryData::isIntruder_Base").b("ok", ok));
    }

    int intruderCheck(Character* observer, Character* x, bool* original, bool* hooked)
    {
        // a SensoryData as far as isIntruder_Base reads it: the observer at +0x148
        void* fake[0x150 / sizeof(void*)] = { 0 };
        fake[0x148 / sizeof(void*)] = observer;
        bool exempt = false;
        if (!sehExempt(fake, x, &exempt))
            return -1;
        if (original)
            *original = sehIntruderOriginal(fake, x);
        // the game's entry point, which runs through the hook
        if (hooked)
            *hooked = sehIntruderEntry(fake, x);
        return exempt ? 0 : 1;
    }
}
