// Visitor squads: the towns' lists, their save and load, spawning. See
// Visitors.h. The window and the button are in VisitorsUi.cpp.
#include "Visitors.h"

#include "Ai.h"

#include "Hook.h"
#include "Lock.h"
#include "Log.h"
#include "Merchant.h"
#include "Squads.h"

#include <kenshi/Faction.h>
#include <kenshi/GameData.h>
#include <kenshi/GameWorld.h>
#include <kenshi/Globals.h>
#include <kenshi/RootObjectFactory.h>
#include <kenshi/Town.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>
#include <kenshi/util/TimeOfDay.h>
#include <kenshi/util/UtilityT.h>

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <sstream>
#include <intrin.h>
#include <string>
#include <vector>

namespace
{
    // in the town's GAMESTATE_TOWN: "squad,count,chance,faction,id|id,package;..."
    // (package added 2026-12-09; older values end after the IDs)
    const char* const SAVE_KEY = "PON visitor squads";
    const double TOP_UP_HOURS = 24.0;
    const DWORD TOP_UP_CHECK_MS = 2000;

    struct Record
    {
        TownBase* town;
        hand h;            // to notice the town is gone (a load, a new game)
        bool handSet;
        std::vector<visitors::Entry> entries;
        double lastTopUp;  // in-game hours; < 0 until first seen in a frame
        // loaded by Kenshi's Import, which drops the town's squads: spawn
        // them again (no roll) once the town is loaded
        bool refillImported;
    };
    // the save may run off the main thread: the list is locked
    Mutex s_mutex;
    std::vector<Record> s_records;
    int s_nextId = 1;   // entry ids, under the lock
    bool s_importing = false;   // inside SaveManager::importGame
    DWORD s_lastCheck = 0;

    typedef Ogre::vector<GameDataReference>::type Refs;

    const Refs* refs(GameData* d, const char* key)
    {
        return d ? d->getReferenceListIfExists(key) : NULL;
    }

    GameData* data(const std::string& sid, itemType type)
    {
        return ou && !sid.empty() ? ou->gamedata.getData(sid, type) : NULL;
    }

    double gameHours()
    {
        return ou ? ou->getTimeStamp_inGameHours().getTotalHours() : 0.0;
    }

    bool isPlayerTown(TownBase* t)
    {
        Faction* f = t ? t->getFaction() : NULL;
        return f && f->isPlayer;
    }

    // ---- records (callers hold s_mutex)

    Record* find(TownBase* t)
    {
        for (size_t i = 0; i < s_records.size(); ++i)
            if (s_records[i].town == t)
                return &s_records[i];
        return NULL;
    }

    Record& findOrMake(TownBase* t)
    {
        Record* r = find(t);
        if (r)
            return *r;
        Record made;
        made.town = t;
        made.handSet = false;
        made.refillImported = false;
        made.lastTopUp = -1.0;
        s_records.push_back(made);
        return s_records.back();
    }

    void erase(TownBase* t)
    {
        for (size_t i = 0; i < s_records.size(); ++i)
            if (s_records[i].town == t)
            {
                s_records.erase(s_records.begin() + i);
                return;
            }
    }

    std::string encode(const std::vector<visitors::Entry>& entries)
    {
        std::ostringstream out;
        for (size_t i = 0; i < entries.size(); ++i)
        {
            const visitors::Entry& e = entries[i];
            if (i)
                out << ';';
            out << e.squad << ',' << e.count << ',' << e.chance << ',' << e.faction << ',';
            for (size_t k = 0; k < e.platoons.size(); ++k)
                out << (k ? "|" : "") << e.platoons[k];
            out << ',' << e.package;
        }
        return out.str();
    }

    void decode(const std::string& text, std::vector<visitors::Entry>& out)
    {
        std::stringstream all(text);
        std::string item;
        while (std::getline(all, item, ';'))
        {
            std::stringstream fields(item);
            std::string squad, count, chance, faction, ids, package;
            std::getline(fields, squad, ',');
            std::getline(fields, count, ',');
            std::getline(fields, chance, ',');
            std::getline(fields, faction, ',');
            std::getline(fields, ids, ',');
            std::getline(fields, package);
            if (squad.empty())
                continue;
            visitors::Entry e;
            e.squad = squad;
            e.id = s_nextId++;
            e.count = std::max(0, std::atoi(count.c_str()));
            e.chance = std::min(100, std::max(0, std::atoi(chance.c_str())));
            e.faction = faction;
            e.package = package;
            std::stringstream idList(ids);
            std::string id;
            while (std::getline(idList, id, '|'))
                if (!id.empty())
                    e.platoons.push_back(id);
            out.push_back(e);
        }
    }

    // ---- save and load

    void (*townSave_orig)(Town*, GameData*);
    void townSave_hook(Town* self, GameData* state)
    {
        townSave_orig(self, state);
        if (!state)
            return;
        std::string text;
        size_t count = 0;
        {
            Lock lock(s_mutex);
            Record* r = find(self);
            if (!r || r->entries.empty())
                return;
            text = encode(r->entries);
            count = r->entries.size();
        }
        state->sdata[SAVE_KEY] = text;
        ponlog::event(LogLine("visitor_save").s("town", self->getName())
            .i("entries", static_cast<long>(count)).s("value", text));
    }

    void (*townLoad_orig)(Town*, GameData*);
    void townLoad_hook(Town* self, GameData* state)
    {
        // the game's call site (to find what loads a town's state again
        // during play, 2026-12-14)
        char caller[24];
        std::sprintf(caller, "0x%llx", static_cast<unsigned long long>(
            reinterpret_cast<uintptr_t>(_ReturnAddress())
            - reinterpret_cast<uintptr_t>(GetModuleHandleA(NULL))));
        townLoad_orig(self, state);
        std::string text;
        bool has = false;
        if (state)
        {
            std::string key(SAVE_KEY);
            if (state->sdata.find(key) != state->sdata.end())
            {
                has = true;
                text = state->sdata[key];
            }
        }
        Lock lock(s_mutex);
        // a town at the address of one from an earlier game: not its list
        // (clearAll also empties every list when a load or import starts)
        erase(self);
        if (!has)
            return;
        Record& r = findOrMake(self);
        decode(text, r.entries);
        r.refillImported = s_importing;
        ponlog::always(LogLine("visitor_load").s("town", self->getName()).s("caller_rva", caller)
            .s("state", state ? state->stringID : std::string())
            .i("entries", static_cast<long>(r.entries.size())).s("value", text));
    }

    // ---- spawning

    // Town::spawnTheBarFlies' spawn point: 0x38aec0(mgr, town, the null
    // hand) picks a random node registered for the town (NULL if none);
    // mgr = *(0x142133568), the null hand at 0x141e395f8.
    const uintptr_t RVA_SPAWN_NODE = 0x38aec0;
    const uintptr_t RVA_NODE_MANAGER = 0x2133568;
    const uintptr_t RVA_NULL_HAND = 0x1e395f8;
    typedef RootObjectBase* (*SpawnNodeFn)(void* mgr, TownBase* town, const void* filter);

    char* exeBase()
    {
        return reinterpret_cast<char*>(GetModuleHandleA(NULL));
    }

    bool sehSpawnNode(TownBase* t, Ogre::Vector3* out)
    {
        __try
        {
            char* base = exeBase();
            void* mgr = *reinterpret_cast<void**>(base + RVA_NODE_MANAGER);
            if (!mgr)
                return false;
            RootObjectBase* node = reinterpret_cast<SpawnNodeFn>(base + RVA_SPAWN_NODE)(
                mgr, t, base + RVA_NULL_HAND);
            if (!node)
                return false;
            *out = node->getPosition();
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool sehTownPosition(TownBase* t, Ogre::Vector3* out)
    {
        __try
        {
            *out = t->getPosition();
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // the home-town hook gives them t (squads::AllowHomeTown in spawnOne)
    Platoon* sehCreate(Faction* f, const Ogre::Vector3* pos, TownBase* t, GameData* squad)
    {
        __try
        {
            const hand* none = reinterpret_cast<const hand*>(exeBase() + RVA_NULL_HAND);
            return ou->theFactory->createRandomSquad(f, *pos, t, 99, NULL, squad, NULL, NULL,
                NULL, true, *none, NULL, 1.0f, SQ_RESIDENT, false);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    Faction* factionFor(const visitors::Entry& e, TownBase* t)
    {
        if (!ou || !ou->factionMgr)
            return NULL;
        Faction* f = e.faction.empty() ? NULL : ou->factionMgr->getFactionByStringID(e.faction);
        // never the player's (a player town's own faction): they would join
        return f && !f->isPlayer ? f : NULL;
    }

    struct NodeSeen
    {
        RootObjectBase* node;
        std::string name;
        std::string data;
        int nodeType;
        bool hasType;
        Ogre::Vector3 pos;
        float ground;
        bool read;
    };

    RootObjectBase* sehPickNode(TownBase* t)
    {
        __try
        {
            char* base = exeBase();
            void* mgr = *reinterpret_cast<void**>(base + RVA_NODE_MANAGER);
            if (!mgr)
                return NULL;
            return reinterpret_cast<SpawnNodeFn>(base + RVA_SPAWN_NODE)(mgr, t, base + RVA_NULL_HAND);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    bool sehNodePos(RootObjectBase* n, Ogre::Vector3* pos, float* ground, GameData** d)
    {
        __try
        {
            *pos = n->getPosition();
            *d = n->data;
            *ground = UtilityT::getTerrainHeight(pos->x, pos->z);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // the new platoon's stringID ("" if none was made)
    std::string spawnOne(TownBase* t, const visitors::Entry& e)
    {
        GameData* squad = data(e.squad, SQUAD_TEMPLATE);
        Faction* f = factionFor(e, t);
        Ogre::Vector3 pos(0, 0, 0);
        bool node = sehSpawnNode(t, &pos);
        bool where = node || sehTownPosition(t, &pos);
        Platoon* p = NULL;
        if (squad && f && where && ou->theFactory)
        {
            squads::AllowHomeTown allow(t);
            p = sehCreate(f, &pos, t, squad);
        }
        // createRandomSquad gave it the template's packages
        bool aiSet = p && !e.package.empty() && ai::apply(p, e.package);
        squads::VisitorView v = squads::viewVisitor(p);
        ponlog::event(LogLine("visitor_spawn").s("town", t->getName()).s("squad", e.squad)
            .b("template", squad != NULL).s("faction", f ? f->getName() : e.faction)
            .b("node", node).f("x", pos.x).f("y", pos.y).f("z", pos.z).b("ok", p != NULL)
            .b("read", v.read).b("home_town_ours", v.homeTown == t)
            .s("home_town", v.homeTown ? v.homeTown->getName() : "")
            .b("home_building", v.homeBuilding)
            .s("home", v.homeObject ? static_cast<Building*>(v.homeObject)->getName() : "")
            .s("platoon", v.platoonId).s("made_template", v.templateId)
            .b("template_is_gamedata", v.templateData == squad).i("squad_type", v.squadType)
            .s("package", e.package).b("package_set", aiSet));
        return p ? v.platoonId : "";
    }

    bool storable(const std::string& id)
    {
        return !id.empty() && id.find_first_of(",;|") == std::string::npos;
    }

    // the entry's platoons that are still about
    void aboutNow(const std::vector<std::string>& ids, std::vector<squads::Found>& out)
    {
        std::vector<squads::Found> found;
        squads::byIds(ids, found);
        for (size_t i = 0; i < found.size(); ++i)
        {
            // a loaded squad counts while someone in it lives (its dead stay
            // in getSquadSize); one not loaded counts as it is unknown
            squads::Info info = squads::info(found[i].platoon);
            if (!info.active || squads::living(found[i].platoon) > 0)
                out.push_back(found[i]);
        }
    }

    // the record's entry for this squad, under the lock: a copy, false if none
    bool entryOf(TownBase* t, int id, visitors::Entry& out)
    {
        Lock lock(s_mutex);
        Record* r = find(t);
        for (size_t i = 0; r && i < r->entries.size(); ++i)
            if (r->entries[i].id == id)
            {
                out = r->entries[i];
                return true;
            }
        return false;
    }

    // keep only these platoon IDs for the entry
    void setPlatoons(TownBase* t, int id, const std::vector<std::string>& ids)
    {
        Lock lock(s_mutex);
        Record* r = find(t);
        for (size_t i = 0; r && i < r->entries.size(); ++i)
            if (r->entries[i].id == id)
                r->entries[i].platoons = ids;
    }

    // drops IDs of squads that are gone, spawns up to the count; the number made
    int spawnMissing(TownBase* t, int entryId, bool roll)
    {
        visitors::Entry e;
        if (!entryOf(t, entryId, e))
            return 0;
        std::vector<squads::Found> about;
        aboutNow(e.platoons, about);
        std::vector<std::string> ids;
        for (size_t i = 0; i < about.size(); ++i)
        {
            squads::VisitorView v = squads::viewVisitor(about[i].platoon);
            if (std::find(ids.begin(), ids.end(), v.platoonId) == ids.end())
                ids.push_back(v.platoonId);
        }
        int made = 0;
        for (int i = static_cast<int>(ids.size()); i < e.count; ++i)
        {
            // the game's roll: randomInt(0, 100) <= chance
            if (roll && std::rand() % 101 > e.chance)
                continue;
            std::string id = spawnOne(t, e);
            if (id.empty())
                continue;
            ++made;
            if (storable(id))
                ids.push_back(id);
            else
                ponlog::always(LogLine("visitor_id_unstorable").s("platoon", id));
        }
        setPlatoons(t, entryId, ids);
        return made;
    }

    bool sehTownActive(TownBase* t)
    {
        __try { return t->isActive(); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // once a game day, for loaded player towns with a list
    void dailyTopUp()
    {
        DWORD now = GetTickCount();
        if (now - s_lastCheck < TOP_UP_CHECK_MS)
            return;
        s_lastCheck = now;
        double hours = gameHours();
        std::vector<TownBase*> due, imported;
        {
            Lock lock(s_mutex);
            for (size_t i = 0; i < s_records.size(); )
            {
                Record& r = s_records[i];
                if (!r.handSet)
                {
                    // first frame after its load or first entry: the town is alive
                    r.h = hand(r.town);
                    r.handSet = true;
                }
                if (!r.h.isValid() || r.h.getTown() != r.town)
                {
                    ponlog::event(LogLine("visitor_town_gone")
                        .i("entries", static_cast<long>(r.entries.size())));
                    s_records.erase(s_records.begin() + i);
                    continue;
                }
                if (r.refillImported && !r.entries.empty() && sehTownActive(r.town)
                    && isPlayerTown(r.town))
                {
                    r.refillImported = false;
                    imported.push_back(r.town);
                }
                if (r.lastTopUp < 0 || hours < r.lastTopUp)
                    r.lastTopUp = hours;
                else if (hours - r.lastTopUp >= TOP_UP_HOURS && !r.entries.empty()
                    && sehTownActive(r.town) && isPlayerTown(r.town))
                {
                    r.lastTopUp = hours;
                    due.push_back(r.town);
                }
                ++i;
            }
        }
        for (size_t i = 0; i < imported.size(); ++i)
        {
            int made = visitors::topUp(imported[i], false);
            ponlog::event(LogLine("visitor_import_refill").s("town", imported[i]->getName())
                .i("spawned", made));
        }
        for (size_t i = 0; i < due.size(); ++i)
        {
            int made = visitors::topUp(due[i], true);
            ponlog::event(LogLine("visitor_daily").s("town", due[i]->getName())
                .f("hours", hours).i("spawned", made));
        }
    }

    // ---- choices

    struct Placing
    {
        // base names of the towns whose "bar squads" have it ("Bark" for
        // "Bark (override) half destroyed"), in data order
        std::vector<std::string> towns;
        bool plainTown;       // some placing record is not an override
        std::string faction;  // the first placing town's
        int count, chance;
        bool bar;
    };

    // TOWN records named "<town> (override) <state>" are the world states
    // (destroyed, malnourished, ...) that replace a town's record
    std::string baseTownName(const std::string& name, bool& isOverride)
    {
        size_t at = name.find(" (override)");
        isOverride = at != std::string::npos;
        return isOverride ? name.substr(0, at) : name;
    }

    // a unique character among the leader and members (CHARACTER "unique")
    bool hasUnique(GameData* squad)
    {
        const char* keys[] = { "leader", "squad", "squad2", "choosefrom list" };
        for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); ++k)
        {
            const Refs* list = refs(squad, keys[k]);
            for (size_t j = 0; list && j < list->size(); ++j)
            {
                GameData* c = data((*list)[j].sid, CHARACTER);
                if (!c)
                    continue;
                std::string key("unique");
                if (c->bdata.find(key) != c->bdata.end() && c->bdata[key])
                    return true;
            }
        }
        return false;
    }

    std::string firstRef(GameData* d, const char* key)
    {
        const Refs* list = refs(d, key);
        return list && !list->empty() ? (*list)[0].sid : "";
    }

    // which NPC towns place each squad, from their bar squads (and, for
    // factions only, their residents and roaming squads)
    void placings(std::map<std::string, Placing>& out)
    {
        lektor<GameData*> towns;
        ou->gamedata.getDataOfType(towns, TOWN);
        const char* keys[] = { "bar squads", "residents", "roaming squads" };
        for (uint32_t i = 0; i < towns.size(); ++i)
        {
            GameData* town = towns[i];
            if (!town)
                continue;
            std::string townFaction = firstRef(town, "faction");
            for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); ++k)
            {
                const Refs* list = refs(town, keys[k]);
                for (size_t j = 0; list && j < list->size(); ++j)
                {
                    const GameDataReference& r = (*list)[j];
                    std::map<std::string, Placing>::iterator it = out.find(r.sid);
                    if (it == out.end())
                    {
                        Placing p;
                        p.plainTown = false;
                        p.count = 1;
                        p.chance = 100;
                        p.bar = false;
                        it = out.insert(std::make_pair(r.sid, p)).first;
                    }
                    Placing& p = it->second;
                    if (k == 0)
                    {
                        if (!p.bar)
                        {
                            p.count = std::max(1, r.values.value[0]);
                            p.chance = std::min(100, std::max(1, r.values.value[1]));
                        }
                        p.bar = true;
                        bool isOverride = false;
                        std::string base = baseTownName(town->name, isOverride);
                        if (!isOverride)
                            p.plainTown = true;
                        if (std::find(p.towns.begin(), p.towns.end(), base) == p.towns.end())
                            p.towns.push_back(base);
                    }
                    if (p.faction.empty())
                        p.faction = townFaction;
                }
            }
        }
    }

    bool notReal(Faction* f)
    {
        GameData* d = f ? f->data : NULL;
        if (!d)
            return false;
        boost::unordered_map<std::string, bool>::const_iterator i = d->bdata.find("not real");
        return i != d->bdata.end() && i->second;
    }

    bool byLabel(const visitors::Choice& a, const visitors::Choice& b)
    {
        return a.label < b.label;
    }
}

namespace visitors
{
    void install()
    {
        installHook("Town::saveState", &Town::_NV_saveState, townSave_hook, &townSave_orig);
        installHook("Town::loadState", &Town::_NV_loadState, townLoad_hook, &townLoad_orig);
    }

    std::vector<Entry> entries(TownBase* t)
    {
        Lock lock(s_mutex);
        Record* r = find(t);
        return r ? r->entries : std::vector<Entry>();
    }

    int add(TownBase* t, const Entry& e)
    {
        if (!t || e.squad.empty())
            return 0;
        int id;
        {
            Lock lock(s_mutex);
            Record& r = findOrMake(t);
            Entry made = e;
            made.platoons.clear();
            made.id = id = s_nextId++;
            r.entries.push_back(made);
        }
        int made = spawnMissing(t, id, false);
        ponlog::event(LogLine("visitor_add").s("town", t->getName()).s("squad", e.squad)
            .i("id", id).i("count", e.count).i("chance", e.chance).s("faction", e.faction)
            .s("package", e.package).i("spawned", made).i("present", present(t, id)));
        return made;
    }

    int update(TownBase* t, int id, const Entry& e)
    {
        if (!t)
            return -1;
        std::vector<std::string> ids;
        bool found = false, aiChanged = false;
        {
            Lock lock(s_mutex);
            Record* r = find(t);
            for (size_t i = 0; r && i < r->entries.size(); ++i)
                if (r->entries[i].id == id)
                {
                    Entry& x = r->entries[i];
                    aiChanged = x.package != e.package;
                    x.count = e.count;
                    x.chance = e.chance;
                    x.package = e.package;
                    ids = x.platoons;
                    found = true;
                }
        }
        if (!found)
            return -1;
        int retuned = 0;
        if (aiChanged)
        {
            std::vector<squads::Found> about;
            aboutNow(ids, about);
            for (size_t i = 0; i < about.size(); ++i)
                if (ai::apply(about[i].platoon, e.package))
                    ++retuned;
        }
        int made = spawnMissing(t, id, false);
        ponlog::event(LogLine("visitor_update").s("town", t->getName()).i("id", id)
            .i("count", e.count).i("chance", e.chance).s("package", e.package)
            .b("ai_changed", aiChanged).i("ai_reapplied", retuned).i("spawned", made));
        return made;
    }

    int remove(TownBase* t, int id)
    {
        if (!t)
            return 0;
        std::vector<std::string> ids;
        std::string squad;
        {
            Lock lock(s_mutex);
            Record* r = find(t);
            for (size_t i = 0; r && i < r->entries.size(); )
                if (r->entries[i].id == id)
                {
                    squad = r->entries[i].squad;
                    ids.insert(ids.end(), r->entries[i].platoons.begin(),
                        r->entries[i].platoons.end());
                    r->entries.erase(r->entries.begin() + i);
                }
                else
                    ++i;
        }
        std::vector<squads::Found> found;
        aboutNow(ids, found);
        int removed = 0;
        for (size_t i = 0; i < found.size(); ++i)
            if (squads::removeSquad(found[i]))
                ++removed;
        ponlog::event(LogLine("visitor_remove").s("town", t->getName()).s("squad", squad)
            .i("id", id).i("found", static_cast<long>(found.size())).i("removed", removed));
        return removed;
    }

    int present(TownBase* t, int id)
    {
        visitors::Entry e;
        if (!entryOf(t, id, e))
            return 0;
        std::vector<squads::Found> found;
        aboutNow(e.platoons, found);
        return static_cast<int>(found.size());
    }

    void clearAll()
    {
        Lock lock(s_mutex);
        if (!s_records.empty())
            ponlog::event(LogLine("visitor_clear").i("towns", static_cast<long>(s_records.size())));
        s_records.clear();
    }

    void setImporting(bool importing)
    {
        Lock lock(s_mutex);
        s_importing = importing;
    }

    std::string describeRecords(int* entries)
    {
        std::vector<std::pair<TownBase*, std::vector<Entry> > > copy;
        {
            Lock lock(s_mutex);
            for (size_t i = 0; i < s_records.size(); ++i)
                copy.push_back(std::make_pair(s_records[i].town, s_records[i].entries));
        }
        std::ostringstream out;
        int all = 0;
        for (size_t i = 0; i < copy.size(); ++i)
        {
            int here = 0;
            for (size_t k = 0; k < copy[i].second.size(); ++k)
                here += present(copy[i].first, copy[i].second[k].id);
            all += static_cast<int>(copy[i].second.size());
            out << (i ? ";" : "") << (copy[i].first ? copy[i].first->getName() : std::string("?"))
                << ':' << copy[i].second.size() << ':' << here;
        }
        if (entries)
            *entries = all;
        return out.str();
    }

    int topUp(TownBase* t, bool roll)
    {
        std::vector<Entry> list = entries(t);
        int made = 0;
        for (size_t i = 0; i < list.size(); ++i)
            made += spawnMissing(t, list[i].id, roll);
        return made;
    }

    void ageTopUp(TownBase* t, double hours)
    {
        Lock lock(s_mutex);
        Record* r = find(t);
        if (r && r->lastTopUp >= 0)
            r->lastTopUp -= hours;
    }

    void choices(bool visitors, bool recruits, bool others, std::vector<Choice>& out,
        bool unlisted)
    {
        out.clear();
        if (!ou)
            return;
        std::map<std::string, Placing> placed;
        placings(placed);
        // bar squads first (their kind from the data), then every other
        // template that makes someone
        std::vector<std::pair<GameData*, Kind> > squads;
        std::set<std::string> barIds;
        int counts[3] = { 0, 0, 0 };
        for (std::map<std::string, Placing>::iterator it = placed.begin(); it != placed.end(); ++it)
            if (it->second.bar)
                if (GameData* d = data(it->first, SQUAD_TEMPLATE))
                {
                    if (!merchant::makesPerson(d))   // animal squads are not visitors
                        continue;
                    barIds.insert(d->stringID);
                    Kind k = hasUnique(d) ? RECRUIT : VISITOR;
                    ++counts[k];
                    if (k == VISITOR ? visitors : recruits)
                        squads.push_back(std::make_pair(d, k));
                }
        if (others)
        {
            lektor<GameData*> every;
            ou->gamedata.getDataOfType(every, SQUAD_TEMPLATE);
            for (uint32_t i = 0; i < every.size(); ++i)
                if (every[i] && !barIds.count(every[i]->stringID)
                    && merchant::makesPerson(every[i]))
                {
                    ++counts[OTHER];
                    squads.push_back(std::make_pair(every[i], OTHER));
                }
        }
        for (size_t i = 0; i < squads.size(); ++i)
        {
            GameData* d = squads[i].first;
            std::map<std::string, Placing>::iterator it = placed.find(d->stringID);
            Choice c;
            c.squad = d->stringID;
            c.kind = squads[i].second;
            c.faction = firstRef(d, "faction");
            c.count = 1;
            c.chance = 100;
            if (it != placed.end())
            {
                if (c.faction.empty())
                    c.faction = it->second.faction;
                if (it->second.bar)
                {
                    c.count = it->second.count;
                    c.chance = it->second.chance;
                }
            }
            Faction* f = c.faction.empty() || !ou->factionMgr ? NULL
                : ou->factionMgr->getFactionByStringID(c.faction);
            // a squad of no faction: only with unlisted ones (as the
            // resident picker, it takes the faction chosen; faction "")
            if (!f && !(unlisted && c.faction.empty()))
                continue;
            if (f && f->isPlayer)
                continue;
            // nor factions the game's factions screen leaves out ("not
            // real": no wanderer goes to their towns either; the
            // generation template), unless unlisted ones are asked for
            if (f && !unlisted && (notReal(f) || f->notARealFaction
                || c.faction == "GENERATION_TEMPLATE_FACTION"))
                continue;
            // the squad's name only (user, 2026-12-14): the faction box
            // chooses the faction; towns and faction were once appended
            c.label = d->name.empty() ? d->stringID : d->name;
            out.push_back(c);
        }
        std::sort(out.begin(), out.end(), byLabel);
        ponlog::event(LogLine("visitor_choices").b("visitors", visitors).b("recruits", recruits)
            .b("others", others).i("visitor_squads", counts[VISITOR])
            .i("unique_recruits", counts[RECRUIT]).i("other_squads", counts[OTHER])
            .i("offered", static_cast<long>(out.size())));
    }

    std::string aiLabel(const std::string& squad, const std::string& package)
    {
        return package.empty() ? ai::squadDefaultLabel(squad) : ai::packageName(package);
    }

    std::string squadName(const std::string& squad)
    {
        GameData* d = data(squad, SQUAD_TEMPLATE);
        return d && !d->name.empty() ? d->name : squad;
    }

    std::string factionName(const std::string& faction)
    {
        Faction* f = ou && ou->factionMgr && !faction.empty()
            ? ou->factionMgr->getFactionByStringID(faction) : NULL;
        return f ? f->getName() : faction;
    }

    void frame()
    {
        uiFrame();
        dailyTopUp();
    }

    int nodeCensus(TownBase* t)
    {
        if (!t)
            return 0;
        Ogre::Vector3 tp(0, 0, 0);
        sehTownPosition(t, &tp);
        std::vector<NodeSeen> seen;
        int nulls = 0;
        for (int i = 0; i < 400; ++i)
        {
            RootObjectBase* n = sehPickNode(t);
            if (!n)
            {
                ++nulls;
                continue;
            }
            bool known = false;
            for (size_t j = 0; j < seen.size() && !known; ++j)
                known = seen[j].node == n;
            if (known)
                continue;
            NodeSeen v;
            v.node = n;
            GameData* d = NULL;
            v.read = sehNodePos(n, &v.pos, &v.ground, &d);
            v.data = d ? d->stringID : "";
            v.name = d ? d->name : "";
            v.hasType = d && d->idata.find("node type") != d->idata.end();
            v.nodeType = v.hasType ? d->idata["node type"] : -1;
            seen.push_back(v);
        }
        for (size_t j = 0; j < seen.size(); ++j)
        {
            const NodeSeen& v = seen[j];
            ponlog::event(LogLine("visitor_node").s("town", t->getName()).i("n", static_cast<long>(j))
                .b("read", v.read).s("data", v.data).s("name", v.name).i("node_type", v.nodeType)
                .f("x", v.pos.x).f("y", v.pos.y).f("z", v.pos.z).f("ground", v.ground)
                .f("above_ground", v.pos.y - v.ground).f("from_town", v.pos.distance(tp))
                .f("town_y", tp.y));
        }
        ponlog::event(LogLine("visitor_nodes").s("town", t->getName()).i("distinct", static_cast<long>(seen.size()))
            .i("null_picks", nulls));
        return static_cast<int>(seen.size());
    }

}
