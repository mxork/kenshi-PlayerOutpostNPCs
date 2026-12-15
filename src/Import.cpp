// Kenshi's Import (a new game carrying the player's things over from a save)
// drops resident houses and their squads (notes rows 255, 256):
// SaveManager::importPlayerBuildings (0x3775d0) carries a zone file's building
// instance only if it has no refID or getInstanceOwner (0x387c90) gives the
// player faction's string ID, and a resident house saves the residents'
// faction as "owner faction ID" (its furniture too). Platoons of non-player
// factions are never carried.
//
// (a) getInstanceOwner is hooked to answer "the player" for a resident house
//     whose saved town is a player town, and for every piece whose saved
//     "isInsideBuilding" handle is such a house. The state records move
//     unchanged, so the loaded house still has its NPC owner, which the
//     createBuilding hook (Merchant.cpp, restoreSavedOwner) gives back.
//     The houses of a zone file are found in one pass over its building
//     collection, on the first owner call of each importPlayerBuildings.
//     Also every building without residents owned by another faction in a
//     player town (Transfer ownership), and furniture of another faction
//     inside a building of a player town.
// (b) importGame is hooked to mark the session as imported (cleared by a
//     normal load); restoreSavedOwner then queues the house and
//     merchant::frame refills it the way Add does (merchant::setImported),
//     after removing the furniture the game doubled: it furnishes the house
//     again from its saved layout name, on top of the carried pieces.
#include "Hook.h"
#include "Log.h"
#include "Merchant.h"
#include "Visitors.h"

#include <kenshi/Faction.h>
#include <kenshi/GameData.h>
#include <kenshi/GameDataManager.h>
#include <kenshi/GameWorld.h>
#include <kenshi/Globals.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Town.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>

#include <core/Functions.h>

#include <windows.h>

#include <map>
#include <set>
#include <vector>
#include <string>

namespace
{
    // RVAs in Kenshi_x64.exe 1.0.65 (re/labels.txt; KenshiLib's header RVAs
    // for these are not this exe's)
    const uintptr_t RVA_GET_INSTANCE_OWNER = 0x387c90;
    const uintptr_t RVA_GET_BUILDING_COLLECTION = 0x385760;
    const uintptr_t RVA_IMPORT_PLAYER_BUILDINGS = 0x3775d0;
    const uintptr_t RVA_IMPORT_GAME = 0x3788f0;
    const uintptr_t RVA_LOAD_GAME = 0x373dc0;

    const itemType TOWN_HANDLE_TYPE = static_cast<itemType>(13);

    void* gameAddress(uintptr_t rva)
    {
        return reinterpret_cast<char*>(GetModuleHandleA(NULL)) + rva;
    }

    std::string sval(GameData* d, const char* key)
    {
        std::string k(key);
        auto it = d->sdata.find(k);
        return it == d->sdata.end() ? std::string() : it->second;
    }

    int ival(GameData* d, const char* key)
    {
        std::string k(key);
        auto it = d->idata.find(k);
        return it == d->idata.end() ? 0 : it->second;
    }

    bool bval(GameData* d, const char* key)
    {
        std::string k(key);
        auto it = d->bdata.find(k);
        return it != d->bdata.end() && it->second;
    }

    // a saved handle: <prefix>TYPE / I / S / C / CS
    struct SavedHandle
    {
        int type, index, serial, container, containerSerial;
        bool operator<(const SavedHandle& o) const
        {
            if (index != o.index) return index < o.index;
            if (serial != o.serial) return serial < o.serial;
            if (container != o.container) return container < o.container;
            return containerSerial < o.containerSerial;
        }
    };

    SavedHandle savedHandle(GameData* d, const std::string& prefix)
    {
        SavedHandle h;
        h.type = ival(d, (prefix + "TYPE").c_str());
        h.index = ival(d, (prefix + "I").c_str());
        h.serial = ival(d, (prefix + "S").c_str());
        h.container = ival(d, (prefix + "C").c_str());
        h.containerSerial = ival(d, (prefix + "CS").c_str());
        return h;
    }

    TownBase* sehTown(const hand* h)
    {
        __try { return h->getTown(); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    Faction* sehTownFaction(TownBase* t)
    {
        __try { return t->getFaction(); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    // the town a saved "town" handle names, in the world being made
    TownBase* savedTown(const SavedHandle& s)
    {
        hand h;
        h.type = TOWN_HANDLE_TYPE;
        h.index = static_cast<unsigned int>(s.index);
        h.serial = static_cast<unsigned int>(s.serial);
        h.container = static_cast<unsigned int>(s.container);
        h.containerSerial = static_cast<unsigned int>(s.containerSerial);
        return sehTown(&h);
    }

    // the instance's first state record (getInstanceOwner reads the first
    // one with an owner; ours have one state each)
    GameData* stateOf(GameDataContainer* zone, GameData::ObjectInstance* inst)
    {
        for (uint32_t i = 0; i < inst->stateIDs.size(); ++i)
        {
            GameData* d = zone->getData(inst->stateIDs[i]);
            if (d)
                return d;
        }
        return NULL;
    }

    typedef std::map<std::string, GameData::ObjectInstance, std::less<std::string>,
        Ogre::STLAllocator<std::pair<const std::string, GameData::ObjectInstance>,
            Ogre::GeneralAllocPolicy> > Instances;

    // ---- per zone file

    typedef GameData* (*GetBuildingCollection)(GameDataContainer*);
    typedef const std::string* (*GetInstanceOwner)(GameDataContainer*, GameData::ObjectInstance*);
    typedef int (*ImportPlayerBuildings)(void*, const std::string&, const std::string&);
    typedef int (*ImportGame)(void*, const std::string&, const std::string&, int);
    typedef int (*LoadGame)(void*, const std::string&, const std::string&);

    GetInstanceOwner getInstanceOwner_orig = NULL;
    ImportPlayerBuildings importPlayerBuildings_orig = NULL;
    ImportGame importGame_orig = NULL;
    LoadGame loadGame_orig = NULL;

    bool s_inZoneFile = false;     // inside importPlayerBuildings
    bool s_scanned = false;        // this zone file's houses found
    std::string s_zoneFile;
    std::set<const GameData::ObjectInstance*> s_carry;
    int s_carriedHouses = 0, s_carriedPieces = 0, s_carriedTransferred = 0;

    GameData* sehCollection(GameDataContainer* zone)
    {
        __try
        {
            return reinterpret_cast<GetBuildingCollection>(
                gameAddress(RVA_GET_BUILDING_COLLECTION))(zone);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    std::string s_saveDir;  // the imported save's folder, with a trailing slash

    // each member's character template, from the squad's platoon file
    // (written once the squad has been activated: its INSTANCE_COLLECTION
    // holds one instance per character, refID = the character's template)
    void platoonMembers(const std::string& platoonId, std::vector<std::string>& out)
    {
        std::string path = s_saveDir + "platoon/" + platoonId + ".platoon";
        if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES)
            return;
        GameDataContainer* c = new GameDataContainer();
        if (c->load(path, "", 0, NULL, false))
        {
            lektor<GameData*> all;
            c->getDataOfType(all, INSTANCE_COLLECTION);
            for (uint32_t i = 0; i < all.size(); ++i)
                for (Instances::iterator it = all[i]->instances.begin();
                     it != all[i]->instances.end(); ++it)
                    if (!it->second.refID.empty())
                        out.push_back(it->second.refID);
        }
        c->clearAndDestroy();
        delete c;
    }

    // The old save's squads homed in the house with that handle: importGame
    // has loaded its quick.save into ou->savedata, and drops the PLATOON
    // records of other factions only after the zone files (row 255)
    void oldSquads(const SavedHandle& house, std::vector<merchant::CarriedSquad>& out)
    {
        lektor<GameData*> all;
        ou->savedata.getDataOfType(all, PLATOON);
        for (uint32_t i = 0; i < all.size(); ++i)
        {
            GameData* p = all[i];
            SavedHandle h = savedHandle(p, "homebuilding");
            if (h.index != house.index || h.serial != house.serial
                || h.container != house.container || h.containerSerial != house.containerSerial
                || bval(p, "dead"))
                continue;
            merchant::CarriedSquad c;
            c.squad = sval(p, "squad template");
            c.aiPackage = sval(p, "replacementAI");
            c.charCount = ival(p, "char count");
            platoonMembers(sval(p, "platoon stringID"), c.members);
            ponlog::event(LogLine("import_old_squad").s("platoon", sval(p, "platoon stringID"))
                .s("squad", c.squad).s("ai_package", c.aiPackage).i("char_count", c.charCount)
                .i("members_in_file", static_cast<long>(c.members.size())));
            out.push_back(c);
        }
    }

    bool sehOldSquads(const SavedHandle& house, std::vector<merchant::CarriedSquad>& out)
    {
        __try { oldSquads(house, out); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // the resident houses of this zone file whose town is a player town, and
    // every piece saved inside one of them
    void scan(GameDataContainer* zone)
    {
        s_scanned = true;
        s_carry.clear();
        GameData* col = sehCollection(zone);
        if (!col)
        {
            ponlog::always(LogLine("import_scan").s("zone", s_zoneFile).b("collection", false));
            return;
        }
        Faction* player = ou && ou->player ? ou->player->getFaction() : NULL;
        std::map<SavedHandle, int> houses;  // pieces carried
        int residentHouses = 0;
        for (Instances::iterator it = col->instances.begin(); it != col->instances.end(); ++it)
        {
            GameData* s = stateOf(zone, &it->second);
            if (!s || sval(s, "residents template").empty() || it->second.refID.empty())
                continue;
            std::string owner = sval(s, "owner faction ID");
            if (player && player->data && owner == player->data->stringID)
                continue;  // the game carries it anyway
            ++residentHouses;
            SavedHandle th = savedHandle(s, "town");
            TownBase* t = th.type == TOWN_HANDLE_TYPE ? savedTown(th) : NULL;
            Faction* tf = t ? sehTownFaction(t) : NULL;
            bool playerTown = tf && tf->isPlayer;
            LogLine l("import_house");
            l.s("zone", s_zoneFile).s("name", sval(s, "name")).s("owner", owner)
                .s("template", sval(s, "residents template"))
                .s("layout", sval(s, "interior layout name"))
                .i("town_type", th.type).i("town_c", th.container).b("town_found", t != NULL)
                .s("town", t ? t->getName() : std::string())
                .b("player_town", playerTown);
            if (!playerTown)
            {
                ponlog::event(l);  // an NPC town's: carried by the world, not the import
                continue;
            }
            ponlog::event(l);
            SavedHandle hh = savedHandle(s, "handle");
            houses[hh] = 0;
            std::vector<merchant::CarriedSquad> squads;
            if (!sehOldSquads(hh, squads))
                ponlog::always(LogLine("import_old_squads_failed").s("name", sval(s, "name")));
            const Ogre::Vector3& pos = it->second.pos;
            merchant::rememberCarried(pos.x, pos.y, pos.z, squads);
            s_carry.insert(&it->second);
            ++s_carriedHouses;
        }
        int pieces = 0;
        for (Instances::iterator it = col->instances.begin();
             !houses.empty() && it != col->instances.end(); ++it)
        {
            GameData* s = stateOf(zone, &it->second);
            if (!s || !bval(s, "is inside building"))
                continue;
            std::map<SavedHandle, int>::iterator h = houses.find(savedHandle(s, "isInsideBuilding"));
            if (h == houses.end())
                continue;
            // every piece: the preset store (to tell the preset's pieces from
            // the player's) is still empty here; the refill clears the
            // preset's before populateBuilding furnishes the house again
            // (Merchant.cpp, clearCarriedPreset)
            s_carry.insert(&it->second);
            ++h->second;
            ++pieces;
        }
        s_carriedPieces += pieces;
        // Transfer ownership (Merchant.cpp): a building without residents
        // that the player gave to another faction, in a player town (its own
        // saved town; for a piece of furniture, its house's)
        std::map<SavedHandle, bool> inPlayerTown;  // building handle -> its town is the player's
        for (Instances::iterator it = col->instances.begin(); it != col->instances.end(); ++it)
        {
            GameData* s = stateOf(zone, &it->second);
            if (!s)
                continue;
            SavedHandle th = savedHandle(s, "town");
            TownBase* t = th.type == TOWN_HANDLE_TYPE ? savedTown(th) : NULL;
            Faction* tf = t ? sehTownFaction(t) : NULL;
            inPlayerTown[savedHandle(s, "handle")] = tf && tf->isPlayer;
        }
        int transferred = 0;
        for (Instances::iterator it = col->instances.begin(); it != col->instances.end(); ++it)
        {
            if (s_carry.count(&it->second) || it->second.refID.empty())
                continue;
            GameData* s = stateOf(zone, &it->second);
            if (!s || !sval(s, "residents template").empty())
                continue;
            std::string owner = sval(s, "owner faction ID");
            if (owner.empty() || (player && player->data && owner == player->data->stringID))
                continue;
            SavedHandle where = bval(s, "is inside building") ? savedHandle(s, "isInsideBuilding")
                : savedHandle(s, "handle");
            std::map<SavedHandle, bool>::const_iterator w = inPlayerTown.find(where);
            if (w == inPlayerTown.end() || !w->second)
                continue;
            s_carry.insert(&it->second);
            ++transferred;
            ponlog::event(LogLine("import_transferred").s("zone", s_zoneFile)
                .s("name", sval(s, "name")).s("owner", owner)
                .b("inside", bval(s, "is inside building")));
        }
        s_carriedTransferred += transferred;
        ponlog::event(LogLine("import_scan").s("zone", s_zoneFile)
            .i("instances", static_cast<long>(col->instances.size()))
            .i("resident_houses", residentHouses)
            .i("carried_houses", static_cast<long>(houses.size())).i("carried_pieces", pieces)
            .i("transferred", transferred));
    }

    bool sehScan(GameDataContainer* zone)
    {
        __try { scan(zone); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    const std::string* getInstanceOwner_hook(GameDataContainer* zone,
        GameData::ObjectInstance* inst)
    {
        const std::string* owner = getInstanceOwner_orig(zone, inst);
        if (!s_inZoneFile || !zone || !inst)
            return owner;
        if (!s_scanned && !sehScan(zone))
            ponlog::always(LogLine("import_scan_failed").s("zone", s_zoneFile));
        if (!s_carry.count(inst))
            return owner;
        Faction* player = ou && ou->player ? ou->player->getFaction() : NULL;
        return player && player->data ? &player->data->stringID : owner;
    }

    int importPlayerBuildings_hook(void* self, const std::string& path, const std::string& file)
    {
        s_inZoneFile = true;
        s_scanned = false;
        s_zoneFile = file;
        int r = importPlayerBuildings_orig(self, path, file);
        s_inZoneFile = false;
        s_carry.clear();
        return r;
    }

    int importGame_hook(void* self, const std::string& location, const std::string& name,
        int flags)
    {
        s_carriedHouses = s_carriedPieces = s_carriedTransferred = 0;
        s_saveDir = location + name + "/";
        ponlog::always(LogLine("import_start").s("name", name).i("flags", flags));
        merchant::setImported(true);
        visitors::clearAll();
        visitors::setImporting(true);
        int r = importGame_orig(self, location, name, flags);
        visitors::setImporting(false);
        ponlog::always(LogLine("import_end").i("result", r).i("carried_houses", s_carriedHouses)
            .i("carried_pieces", s_carriedPieces).i("carried_transferred", s_carriedTransferred));
        ponlog::flush();
        return r;
    }

    int loadGame_hook(void* self, const std::string& location, const std::string& name)
    {
        merchant::setImported(false);
        visitors::clearAll();
        return loadGame_orig(self, location, name);
    }

    template <typename Detour>
    void hookAt(const char* name, uintptr_t rva, Detour detour, Detour* original)
    {
        bool ok = KenshiLib::SUCCESS == KenshiLib::AddHook(gameAddress(rva), detour, original);
        ponlog::always(LogLine("hook").s("name", name).b("ok", ok));
    }
}

void installImport()
{
    hookAt("getInstanceOwner", RVA_GET_INSTANCE_OWNER, getInstanceOwner_hook,
        &getInstanceOwner_orig);
    hookAt("SaveManager::importPlayerBuildings", RVA_IMPORT_PLAYER_BUILDINGS,
        importPlayerBuildings_hook, &importPlayerBuildings_orig);
    hookAt("SaveManager::importGame", RVA_IMPORT_GAME, importGame_hook, &importGame_orig);
    hookAt("SaveManager::loadGame", RVA_LOAD_GAME, loadGame_hook, &loadGame_orig);
}
