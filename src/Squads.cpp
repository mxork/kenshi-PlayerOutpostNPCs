#include "Squads.h"

#include "Hook.h"
#include "Log.h"
#include "Merchant.h"

#include <kenshi/Character.h>
#include <kenshi/Faction.h>
#include <kenshi/GameData.h>
#include <intrin.h>
#include <cstdio>
#include <kenshi/GameWorld.h>
#include <kenshi/Globals.h>
#include <kenshi/Platoon.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>

#include <windows.h>

#include <algorithm>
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

    bool sehView(Platoon* p, TownBase** town, bool* building, GameData** tpl, int* type)
    {
        __try
        {
            *town = p->ownerships._homeTown;
            *building = p->ownerships._homeBuilding.isValid();
            *tpl = p->squadTemplate;
            *type = static_cast<int>(p->squadType);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    void addById(Faction* f, const lektor<Platoon*>& list, const std::vector<std::string>& ids,
        std::vector<squads::Found>& out)
    {
        for (uint32_t i = 0; i < list.size(); ++i)
        {
            Platoon* p = list[i];
            if (p && std::find(ids.begin(), ids.end(), p->stringID) != ids.end())
            {
                squads::Found found = { f, p };
                out.push_back(found);
            }
        }
    }

    bool sehDestroyObject(RootObject* o)
    {
        __try
        {
            return ou->destroy(o, false, "PlayerOutpostNPCs");
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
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

    // Character::isDead (re/labels.txt 0x620b20; KenshiLib's header says
    // 0x620e30, another function in this exe): the byte at +0x5bc
    const uintptr_t RVA_CHARACTER_IS_DEAD = 0x620b20;
    typedef bool (*IsDeadFn)(const Character*);

    bool sehIsDead(const Character* c)
    {
        __try
        {
            return gameFunction<IsDeadFn>(RVA_CHARACTER_IS_DEAD)(c);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // the active squad's characters that are not dead (bodies stay in the
    // squad, and in getSquadSize, until they are cleared away)
    int living(Platoon* p)
    {
        std::vector<Character*> all;
        characters(p, all);
        int n = 0;
        for (size_t i = 0; i < all.size(); ++i)
            if (!sehIsDead(all[i]))
                ++n;
        return n;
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

    void byIds(const std::vector<std::string>& ids, std::vector<Found>& out)
    {
        if (!ou || !ou->factionMgr || ids.empty())
            return;
        const lektor<Faction*>* all = ou->factionMgr->getAllFactions();
        for (uint32_t i = 0; all && i < all->size(); ++i)
        {
            Faction* f = (*all)[i];
            if (!f)
                continue;
            addById(f, f->activePlatoons, ids, out);
            addById(f, f->unloadedPlatoons, ids, out);
        }
    }

    bool removeSquad(const Found& found)
    {
        if (!found.platoon)
            return false;
        std::vector<Character*> chars;
        characters(found.platoon, chars);
        if (chars.empty())
            return destroyPlatoon(found.faction, found.platoon);
        bool ok = true;
        for (size_t i = 0; i < chars.size(); ++i)
            ok = sehDestroyObject(chars[i]) && ok;
        return ok;
    }

    VisitorView viewVisitor(Platoon* p)
    {
        VisitorView v = { false, NULL, false, NULL, "", "", NULL, -1 };
        if (!p)
            return v;
        v.read = sehView(p, &v.homeTown, &v.homeBuilding, &v.templateData, &v.squadType);
        if (v.homeBuilding)
            v.homeObject = sehHome(p);
        v.platoonId = p->stringID;
        if (v.templateData)
            v.templateId = v.templateData->stringID;
        return v;
    }

    void withTemplate(const std::string& templateId, std::vector<Found>& out)
    {
        if (!ou || !ou->factionMgr)
            return;
        const lektor<Faction*>* all = ou->factionMgr->getAllFactions();
        for (uint32_t i = 0; all && i < all->size(); ++i)
        {
            Faction* f = (*all)[i];
            const lektor<Platoon*>* lists[] = { f ? &f->activePlatoons : NULL,
                f ? &f->unloadedPlatoons : NULL };
            for (int l = 0; l < 2; ++l)
                for (uint32_t j = 0; lists[l] && j < lists[l]->size(); ++j)
                {
                    Platoon* p = (*lists[l])[j];
                    GameData* t = p ? p->squadTemplate : NULL;
                    if (t && t->stringID == templateId)
                    {
                        Found found = { f, p };
                        out.push_back(found);
                    }
                }
        }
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
