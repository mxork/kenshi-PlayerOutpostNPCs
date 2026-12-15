// Residents work the player town's machines.
//
// The auto-worker goal (AUTO_LABOURING_MINES 189 'Auto worker mining
// machines'; e.g. rebirth's 'working mines and farms') finds its machine
// with AI::findMineToWorkAt 0x8c9d90. It gives up when the current town's faction is the player's and the
// character's is not (note 267), and the query's test (0x8cdd10) needs
// Ownerships::canIUseThisBuilding, which refuses another faction's building
// with an inventory (farms have one) before its 'outdoors in my home town'
// rule (note 276).
//
// For a non-player character whose home town is a player town and who
// stands in it or in no town (residents, since the 0.6 home-town hook; a
// resident house can stand outside the town's borders), the finder hook runs the
// game's own search without the faction early-out and with only mines
// (wells and farms are BF_MINE too) and refineries; research and crafting
// benches stay the player's; with nothing found there it falls back to the
// game's search. While that search runs, canIUseThisBuilding
// also accepts a player-owned building standing outdoors in the character's
// home town. Machines in the residents' own house pass already (their
// faction); machines inside the player's buildings never do. Everyone
// else, and every other caller of canIUseThisBuilding, is untouched.
// Output stays in the machine (no hauling). Only with the setting "Allow
// NPCs to work outdoor mines, farms, and wells" (Experimental, default off).
// Without it, any non-player character in a player town runs the same
// search limited to its own faction's buildings (Transfer ownership).
//
// Only the real goal: the '-pretend' one (AUTO_LABOURING_MINES_PRETEND 190,
// AI::findMineToWorkAt_pretend 0x8c9ee0) only animates, and the game's
// 'Shop' package (62 squad templates) and rebirth's 'building resident,
// workers2 and guards1' give it to their squad members; they keep the
// game's rule (no player machines). User, 2026-12-10.
#include "Work.h"

#include "Log.h"
#include "Settings.h"
#include "Merchant.h"
#include "Squads.h"

#include <kenshi/Building/Building.h>
#include <kenshi/Character.h>
#include <kenshi/Faction.h>
#include <kenshi/util/hand.h>

#include <core/Functions.h>

#include <windows.h>

#include <cstring>

namespace
{
    const uintptr_t RVA_FIND_MINE = 0x8c9d90;
    const uintptr_t RVA_FIND_MINE_PRETEND = 0x8c9ee0;
    const uintptr_t RVA_CAN_USE = 0x6207a0;          // Ownerships::canIUseThisBuilding
    const uintptr_t RVA_FIND_BUILDING = 0x9fb580;    // ZoneManager::findBuilding
    const uintptr_t RVA_HAND_ASSIGN = 0x791a70;      // hand::operator=(RootObjectBase*)
    const uintptr_t RVA_MINE_QUERY_VT = 0x16be858;   // the finders' query vtable
    const uintptr_t RVA_ZONE_MANAGER = 0x2133960;    // ZoneManager* global
    const uintptr_t RVA_RESULT_COUNT = 0x2037e50;    // the query's result count
    const uintptr_t RVA_FOUND_SCORE = 0x167b308;     // float the finders return on a find

    // BuildingFunction bits: BF_MINE (1) | BF_REFINERY (4). The game's: 0x41a
    // (also BF_RESEARCH 3, BF_CRAFTING 10).
    const unsigned WORK_MASK = (1u << 1) | (1u << 4);

    typedef float (*Finder)(void* ai, const hand* a, hand* out, bool b);
    typedef bool (*CanUse)(void* own, Building* b, Character* c);
    typedef void (*FindBuilding)(void* zm, TownBase* t, Faction* f, void* query);
    typedef void* (*HandAssign)(hand* self, void* obj);
    typedef float* (*AiPosition)(void* ai, float* out);
    typedef void* (*QueryPick)(void* query);

    Finder findMine_orig = NULL;
    CanUse canUse_orig = NULL;

    // the character whose work search runs on this thread (TlsAlloc: a
    // __declspec(thread) variable is not set up in a DLL loaded late)
    DWORD s_tls = TLS_OUT_OF_INDEXES;
    // the character whose own-buildings-only search runs on this thread
    DWORD s_tlsOwn = TLS_OUT_OF_INDEXES;

    char* base()
    {
        return reinterpret_cast<char*>(GetModuleHandleA(NULL));
    }

    // the query on findMineToWorkAt's stack (0x40 bytes)
    struct Query
    {
        void* vt;            // +0x00
        float x, y, z;       // +0x08
        unsigned char one;   // +0x14 = 1
        unsigned mask1;      // +0x18
        unsigned long long zero;  // +0x20
        Character* me;       // +0x28
        unsigned mask2;      // +0x30
        TownBase* town;      // +0x38
    };

    // AI layout: +0x18 StateBroadcastData* (+0x88 currentTownLocation),
    // +0x2f8 Character* me
    Character* aiMe(void* ai)
    {
        return *reinterpret_cast<Character**>(static_cast<char*>(ai) + 0x2f8);
    }

    TownBase* aiTown(void* ai)
    {
        char* sbd = *reinterpret_cast<char**>(static_cast<char*>(ai) + 0x18);
        return sbd ? *reinterpret_cast<TownBase**>(sbd + 0x88) : NULL;
    }

    // the character's home town if it is a player town and the character
    // stands in it or in no town (a house at the outpost's edge can be
    // outside the town's borders), else NULL
    TownBase* sehQualifies(void* ai)
    {
        __try
        {
            Character* me = aiMe(ai);
            if (!me)
                return NULL;
            Faction* f = me->getFaction();
            if (!f || f->isPlayer)
                return NULL;
            TownBase* home = squads::homeTownOf(me);
            if (!home || !merchant::playerTownFaction(home))
                return NULL;
            TownBase* t = aiTown(ai);
            return !t || t == home ? home : NULL;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    // Without the setting (user, 2026-12-14): a non-player character in a
    // player town (or in no town, with a player town as its home) works the
    // buildings its own faction owns there, e.g. a farm given to it with
    // Transfer ownership. The town, else NULL.
    TownBase* sehQualifiesOwn(void* ai)
    {
        __try
        {
            Character* me = aiMe(ai);
            if (!me)
                return NULL;
            Faction* f = me->getFaction();
            if (!f || f->isPlayer)
                return NULL;
            TownBase* t = aiTown(ai);
            if (t)
                return merchant::playerTownFaction(t) ? t : NULL;
            TownBase* home = squads::homeTownOf(me);
            return home && merchant::playerTownFaction(home) ? home : NULL;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    // findMineToWorkAt's search, without its faction early-out and with our
    // mask; 'out' set as the game sets it. Returns the score (0: none);
    // -1 on a fault.
    float sehSearch(void* ai, TownBase* t, hand* out)
    {
        __try
        {
            char* b = base();
            float pos[4] = { 0 };
            void** vt = *reinterpret_cast<void***>(ai);
            float* p = reinterpret_cast<AiPosition>(vt[0x38 / 8])(ai, pos);
            Query q;
            std::memset(&q, 0, sizeof q);
            q.vt = b + RVA_MINE_QUERY_VT;
            q.x = p[0];
            q.y = p[1];
            q.z = p[2];
            q.one = 1;
            q.mask1 = WORK_MASK;
            q.mask2 = WORK_MASK;
            q.me = aiMe(ai);
            q.town = t;
            *reinterpret_cast<unsigned*>(b + RVA_RESULT_COUNT) = 0;
            void* zm = *reinterpret_cast<void**>(b + RVA_ZONE_MANAGER);
            reinterpret_cast<FindBuilding>(b + RVA_FIND_BUILDING)(zm, t, NULL, &q);
            void* found = reinterpret_cast<QueryPick>((*reinterpret_cast<void***>(&q))[2])(&q);
            reinterpret_cast<HandAssign>(b + RVA_HAND_ASSIGN)(out, found);
            if (*reinterpret_cast<int*>(reinterpret_cast<char*>(out) + 8) == 0xb)
                return 0.0f;
            return *reinterpret_cast<float*>(b + RVA_FOUND_SCORE);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1.0f; }
    }

    // our search with the canIUse widening on for this thread
    float ourSearch(void* ai, TownBase* t, hand* out)
    {
        void* previous = TlsGetValue(s_tls);
        TlsSetValue(s_tls, aiMe(ai));
        float r = sehSearch(ai, t, out);
        TlsSetValue(s_tls, previous);
        return r;
    }

    // the search, with canIUse limited to the character's own faction's
    // buildings for this thread
    float ownSearch(void* ai, TownBase* t, hand* out)
    {
        void* previous = TlsGetValue(s_tlsOwn);
        TlsSetValue(s_tlsOwn, aiMe(ai));
        float r = sehSearch(ai, t, out);
        TlsSetValue(s_tlsOwn, previous);
        return r;
    }

    float findWork(Finder orig, void* ai, const hand* a, hand* out, bool flag)
    {
        if (ai && out)
        {
            // the setting "Allow NPCs to work outdoor mines, farms, and
            // wells": residents, the player's machines too; else everyone
            // in a player town, their own faction's machines only
            TownBase* t = g_settings.outdoorWork ? sehQualifies(ai) : NULL;
            float r = 0.0f;
            if (t)
                r = ourSearch(ai, t, out);
            else if ((t = sehQualifiesOwn(ai)) != NULL && s_tlsOwn != TLS_OUT_OF_INDEXES)
                r = ownSearch(ai, t, out);
            if (r > 0.0f)
                return r;
            if (r < 0.0f)
                ponlog::trace("work_search_fault", LogLine("work_search_fault"));
            // nothing found: the game's own search (none in the player
            // town; around the character when it stands in no town)
        }
        return orig(ai, a, out, flag);
    }

    float findMine_hook(void* ai, const hand* a, hand* out, bool flag)
    {
        return findWork(findMine_orig, ai, a, out, flag);
    }

    // the building it stands in, as canIUseThisBuilding reads it: vtable
    // +0x1d8 returns a hand, type 0xb (none) outdoors. (KenshiLib's
    // Building::isIndoors member, +0xD8, is not that in this exe.)
    bool outdoors(Building* b)
    {
        typedef const char* (*IndoorsOf)(Building*);
        void** vt = *reinterpret_cast<void***>(b);
        const char* h = reinterpret_cast<IndoorsOf>(vt[0x1d8 / 8])(b);
        return h && *reinterpret_cast<const int*>(h + 8) == 0xb;
    }

    // a player-owned building outdoors in the home town of own's character
    bool sehWidened(void* own, Building* b)
    {
        __try
        {
            if (!b || !outdoors(b))
                return false;
            Faction* f = b->getFaction();
            if (!f || !f->isPlayer)
                return false;
            TownBase* home = *reinterpret_cast<TownBase**>(static_cast<char*>(own) + 0x30);
            return home && b->getTown() == home;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool sehSameFaction(Building* b, Character* c)
    {
        __try { return b && c && b->getFaction() == c->getFaction(); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool canUse_hook(void* own, Building* b, Character* c)
    {
        bool r = canUse_orig(own, b, c);
        if (c && s_tlsOwn != TLS_OUT_OF_INDEXES && TlsGetValue(s_tlsOwn) == c)
            return r && sehSameFaction(b, c);
        if (r || !c || s_tls == TLS_OUT_OF_INDEXES || TlsGetValue(s_tls) != c)
            return r;
        return sehWidened(own, b);
    }

    bool hookAt(const char* name, uintptr_t rva, void* detour, void* original)
    {
        bool ok = KenshiLib::SUCCESS == KenshiLib::AddHook(base() + rva, detour,
            reinterpret_cast<void**>(original));
        ponlog::always(LogLine("hook").s("name", name).b("ok", ok));
        return ok;
    }

    Building* buildingOf(const hand& h)
    {
        return h.isValid() ? h.getBuilding() : NULL;
    }

    bool sehBuildingOf(const hand* h, Building** out)
    {
        __try
        {
            *out = buildingOf(*h);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    void* sehAiOf(Character* c)
    {
        __try { return c ? c->ai : NULL; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    bool sehOriginal(Finder orig, void* ai, const hand* current, hand* out)
    {
        __try
        {
            orig(ai, current, out, false);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
}

namespace work
{
    void install()
    {
        s_tls = TlsAlloc();
        if (s_tls == TLS_OUT_OF_INDEXES)
        {
            ponlog::always(LogLine("hook").s("name", "work").b("ok", false).s("why", "TlsAlloc"));
            return;
        }
        s_tlsOwn = TlsAlloc();
        hookAt("Ownerships::canIUseThisBuilding", RVA_CAN_USE, canUse_hook, &canUse_orig);
        hookAt("AI::findMineToWorkAt", RVA_FIND_MINE, findMine_hook, &findMine_orig);
    }

    bool findCheck(Character* c, Building** ours, Building** original)
    {
        *ours = NULL;
        *original = NULL;
        void* ai = sehAiOf(c);
        if (!ai)
            return false;
        Finder orig = findMine_orig;
        if (!orig)
            return false;
        hand current, h;
        bool okOrig = sehOriginal(orig, ai, &current, &h) && sehBuildingOf(&h, original);
        TownBase* t = sehQualifies(ai);
        if (!t)
            return false;
        hand mine;
        if (ourSearch(ai, t, &mine) < 0.0f || !sehBuildingOf(&mine, ours))
            return false;
        return okOrig;
    }

    bool entryFind(Character* c, Building** found)
    {
        *found = NULL;
        void* ai = sehAiOf(c);
        if (!ai)
            return false;
        hand current, h;
        return sehOriginal(reinterpret_cast<Finder>(base() + RVA_FIND_MINE), ai,
            &current, &h) && sehBuildingOf(&h, found);
    }

    bool pretendFind(Character* c, Building** found)
    {
        *found = NULL;
        void* ai = sehAiOf(c);
        if (!ai)
            return false;
        hand current, h;
        return sehOriginal(reinterpret_cast<Finder>(base() + RVA_FIND_MINE_PRETEND), ai,
            &current, &h) && sehBuildingOf(&h, found);
    }

    void towns(Character* c, TownBase** current, TownBase** home)
    {
        *current = NULL;
        *home = NULL;
        __try
        {
            if (c && c->ai)
                *current = aiTown(c->ai);
            *home = squads::homeTownOf(c);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
}
