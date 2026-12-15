// Test build: "Add merchant" hands a player building to a merchant faction the
// way the world editor sets up a town shop, and logs what the game does next.
//
// What is known (decompiled from the 1.0.65 binary, see CLAUDE.md):
// - Building::setupLevelData(faction, squad, interior, exterior) calls
//   setFaction, sets residentSquadTemplate and the interior and exterior
//   layout names, and renames the building after the interior.
// - RootObjectFactory::populateBuilding(b) spawns residentSquadTemplate (and
//   its "housemates") as unloaded squads homed on b. It does nothing if b's
//   faction is the player's, if b has no town, or no resident squad template.
// Town::_setMainResident furnishes town buildings the same way (a preset
// name to setupLevelData); whether it works on a player's house is tested.
#include "Merchant.h"

#include "Ai.h"

#include "Hook.h"
#include "Log.h"
#include "Settings.h"
#include "Squads.h"
#include "Work.h"

#include <kenshi/Building/Building.h>
#include <kenshi/Character.h>
#include <kenshi/Faction.h>
#include <kenshi/FactionRelations.h>
#include <kenshi/GameData.h>
#include <kenshi/GameDataManager.h>
#include <kenshi/GameSaveState.h>
#include <kenshi/GameWorld.h>
#include <kenshi/Inventory.h>
#include <kenshi/Item.h>
#include <kenshi/Globals.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/RootObjectFactory.h>
#include <kenshi/Town.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>

#include <core/Functions.h>

#include <windows.h>
#include <intrin.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace merchant
{
    int squadDesignation(GameData* squad);  // below: the role the picker gives a squad
}

namespace
{
    // ---- engine calls behind SEH: no C++ objects with destructors in these

    bool sehSetupLevelData(Building* b, Faction* f, GameData* squad,
        const std::string* interior, const std::string* exterior)
    {
        __try
        {
            b->setupLevelData(f, squad, *interior, *exterior);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool sehPopulate(Building* b)
    {
        __try
        {
            ou->theFactory->populateBuilding(b);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool sehSetFaction(Building* b, Faction* f)
    {
        __try
        {
            b->setFaction(f, NULL);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // Building::setDesignation (0x569920) only writes while the designation
    // is BD_NONE, so the field is written directly. isPublic (0x547cc0) reads
    // publicDaytime (+0xC8).
    bool sehDesignate(Building* b, BuildingDesignation d, bool isPublic)
    {
        __try
        {
            b->designation = d;
            b->publicDaytime = isPublic;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool sehIsGate(Building* b)
    {
        __try { return b->isGate() != NULL; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return true; }
    }

    // finished building (no construction state: a prebuilt one)
    bool sehComplete(Building* b)
    {
        __try
        {
            Building::ConstructionState* c = b->getBuildState();
            return !c || c->isComplete;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool sehNotify(Building* b)
    {
        __try
        {
            b->notifyChange();
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool sehClearInventory(Inventory* inv)
    {
        __try
        {
            inv->clearAll(true, false);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool sehRename(Building* b, const std::string* name)
    {
        __try
        {
            b->setName(*name);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool sehClearResident(Building* b)
    {
        __try
        {
            b->residentSquad.setNull();
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool sehDestroy(RootObject* o)
    {
        __try
        {
            return ou->destroy(o, false, "PlayerOutpostNPCs");
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // ---- reading

    std::string lower(std::string s)
    {
        for (size_t i = 0; i < s.size(); ++i)
            s[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
        return s;
    }

    std::string sval(GameData* d, const char* key)
    {
        if (!d)
            return "";
        std::string k(key);
        if (d->sdata.find(k) == d->sdata.end())
            return "";
        return d->sdata[k];
    }

    int ival(GameData* d, const char* key)
    {
        if (!d)
            return 0;
        std::string k(key);
        if (d->idata.find(k) == d->idata.end())
            return 0;
        return d->idata[k];
    }

    std::string factionName(Faction* f)
    {
        return f ? f->getName() : "";
    }

    Faction* playerFaction()
    {
        return ou && ou->player ? ou->player->getFaction() : NULL;
    }

    int furnitureCount(Building* b, BuildingFunction fn)
    {
        lektor<Building*> found;
        b->findAllFurnitureWithFunction(found, fn);
        return static_cast<int>(found.size());
    }

    // Destroys all furniture in b (the user's choice: a clean house on add and
    // on evict). A destroyed container drops its contents on the floor
    // (run 8); with destroyContents (evict: the shop's stock) they are
    // destroyed first.
    int clearFurniture(Building* b, int& found, bool destroyContents, int& emptied)
    {
        emptied = 0;
        lektor<Building*> all;
        b->findAllFurnitureWithFunction(all, BF_ANY);
        std::vector<hand> hands;
        for (uint32_t i = 0; i < all.size(); ++i)
            if (all[i])
                hands.push_back(hand(all[i]));
        found = static_cast<int>(hands.size());
        int destroyed = 0;
        for (size_t i = 0; i < hands.size(); ++i)
        {
            Building* f = hands[i].isValid() ? hands[i].getBuilding() : NULL;
            Inventory* inv = f && destroyContents ? f->getInventory() : NULL;
            if (inv && inv->getAllItems().size() > 0 && sehClearInventory(inv))
                ++emptied;
            if (f && sehDestroy(f))
                ++destroyed;
        }
        return destroyed;
    }

    // ---- the interior's loose items (a preset's materials, food, ...)
    //
    // Item::findProperOwner (0x791b70) gives items in a building the
    // building's resident squad (Building+0xD0) as owner, but a preset's items
    // are spawned before there are residents and stay unowned, so the
    // player's characters take them (user, run 9). Found with
    // GameWorld::getObjectsWithinSphere: items not in an inventory, indoors in
    // b, in a building item group (Item::itemGroup).

    // The sphere around a building that holds its interior: from its
    // bounding box (Building::getAABB, world or local: a centre far from the
    // building's position is taken as local), plus a margin. Run 16: a Storm
    // House's preset items lay up to 85 from its origin, past a fixed 60.
    const float ITEM_MARGIN = 20.0f;
    const float ITEM_MIN_RADIUS = 60.0f;

    struct Sphere
    {
        Ogre::Vector3 centre;
        float radius;
        bool local;
    };

    bool sehAabb(Building* b, Ogre::Aabb& out)
    {
        __try
        {
            out = b->getAABB();
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    Sphere itemSphere(Building* b)
    {
        Sphere s;
        Ogre::Vector3 at = b->getPosition();
        s.centre = at;
        s.radius = ITEM_MIN_RADIUS;
        s.local = false;
        Ogre::Aabb box;
        if (!sehAabb(b, box))
            return s;
        float half = box.mHalfSize.length();
        if (!(half > 0.0f) || half > 5000.0f)
            return s;
        s.local = box.mCenter.distance(at) > half * 2.0f + ITEM_MARGIN;
        s.centre = s.local ? at + box.mCenter : box.mCenter;
        s.radius = std::max(ITEM_MIN_RADIUS, half + ITEM_MARGIN);
        if (s.local)  // rotation unknown: cover the box around the origin too
            s.radius = std::max(s.radius, box.mCenter.length() + half + ITEM_MARGIN);
        return s;
    }

    void layoutItems(Building* b, std::vector<hand>& out, int& seen)
    {
        out.clear();
        seen = 0;
        lektor<RootObject*> found;
        Sphere s = itemSphere(b);
        ou->getObjectsWithinSphere(found, s.centre, s.radius, ITEM, 2000, NULL);
        for (uint32_t i = 0; i < found.size(); ++i)
        {
            RootObject* o = found[i];
            if (!o || o->getDataType() != ITEM)
                continue;
            Item* item = static_cast<Item*>(o);
            // as objects (hand == fails for the same building); also items
            // indoors in a piece of the house's furniture
            const hand& in = o->isIndoors();
            Building* inside = in.isValid() ? in.getBuilding() : NULL;
            if (item->isInInventory || !inside
                || (inside != b && inside->furnitureParentBuilding() != b))
                continue;
            ++seen;
            if (item->itemGroup)
                out.push_back(hand(o));
        }
    }

    bool sehSetOwner(Item* item, const hand* owner)
    {
        __try
        {
            item->setProperOwner(*owner);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // Furniture gets the house's faction from Building::setFaction (0x556ec0
    // passes it to the interior's objects), but a preset's furniture is spawned
    // after setupLevelData's setFaction (run 6: 3 pieces at add_setup, 60 at
    // add_populated) and comes out with the town's faction: in a player
    // outpost the player's (user, 2026-12-07). Each piece whose faction is not
    // f is given f, and the player's ownerships drop it (or, for the player,
    // take it). every: all pieces (evict: setFaction has already passed the
    // player's faction on, but the ownerships have not taken them back).
    int claimFurniture(Building* b, Faction* f, const char* when, bool every = false)
    {
        if (!b || !f)
            return 0;
        Faction* player = playerFaction();
        lektor<Building*> all;
        b->findAllFurnitureWithFunction(all, BF_ANY);
        int changed = 0, wasPlayer = 0, ownedChanged = 0;
        for (uint32_t i = 0; i < all.size(); ++i)
        {
            Building* piece = all[i];
            if (!piece || (!every && piece->getFaction() == f))
                continue;
            if (piece->isThePlayer())
                ++wasPlayer;
            if (sehSetFaction(piece, f))
                ++changed;
            if (player && squads::own(player->factionOwnerships, hand(piece), f == player))
                ++ownedChanged;
        }
        ponlog::event(LogLine("furniture_owner").s("when", when).s("building", b->getName())
            .s("faction", factionName(f)).i("furniture", static_cast<long>(all.size()))
            .i("were_player", wasPlayer).i("changed", changed).i("ownerships", ownedChanged));
        return changed;
    }

    void ownLayoutItems(Building* b, const char* when)
    {
        std::vector<hand> items;
        int seen = 0;
        layoutItems(b, items, seen);
        hand owner = Item::findProperOwner(b);
        int set = 0;
        for (size_t i = 0; i < items.size(); ++i)
        {
            Item* item = items[i].isValid() ? static_cast<Item*>(items[i].getRootObject()) : NULL;
            if (item && owner.isValid() && sehSetOwner(item, &owner))
                ++set;
        }
        ponlog::event(LogLine("items_owned").s("when", when).s("building", b->getName())
            .i("indoors", seen).i("in_groups", static_cast<long>(items.size()))
            .i("owned", set).b("owner_valid", owner.isValid()));
    }

    Platoon* residents(Building* b)
    {
        return b->residentSquad.isValid() ? b->residentSquad.getPlatoon() : NULL;
    }

    // everything about a building that this test wants to see
    LogLine describe(const char* event, Building* b)
    {
        LogLine line(event);
        line.s("building", b->getName());
        GameData* data = b->data;
        line.s("data", data ? data->stringID : "").s("data_name", data ? data->name : "");
        line.s("faction", factionName(b->getFaction()))
            .b("player", b->isThePlayer())
            .b("door", b->imADoor).b("interior_object", b->isAnInteriorObject)
            .b("furniture", b->isFurniture()).b("has_interior", b->hasInterior())
            .i("designation", b->getBuildingDesignation())
            .b("public", b->isPublic()).b("shop", b->isAShop())
            .i("internal", b->getNumInternalBuildings())
            .i("furniture_all", furnitureCount(b, BF_ANY))
            .i("shop_counters", furnitureCount(b, BF_SHOP))
            .s("squad_template", b->residentSquadTemplate ? b->residentSquadTemplate->name : "");
        TownBase* town = b->getTown();
        line.b("town", town != NULL);
        if (town)
            line.s("town_name", town->getName())
                .s("town_faction", factionName(town->getFaction()));
        Platoon* p = residents(b);
        line.b("residents", p != NULL);
        if (p)
        {
            squads::Info info = squads::info(p);
            line.b("residents_active", info.active);
            if (info.active)
                line.i("resident_count", info.size).b("residents_trader", info.trader)
                    .b("residents_vendor_list", info.vendor);
        }
        Character* leader = b->getResidentSquadLeader();
        if (leader)
        {
            Ogre::Vector3 at = leader->getPosition();
            Ogre::Vector3 home = b->getPosition();
            line.s("leader", leader->getName())
                .s("leader_faction", factionName(leader->getFaction()))
                .b("leader_trader", leader->isATrader())
                .f("leader_distance", at.distance(home));
        }
        return line;
    }

    // ---- interior presets
    //
    // The game keeps them in a GameDataContainer of its own (static, 0x212ec50
    // in 1.0.65), not in ou->gamedata or ou->leveldata (run 4 found 2 there).
    // The interior editor (InteriorModeButtonWindow::refresh, 0x774a40) lists,
    // for the building's type and each type in its "shares interiors with"
    // list, the INSTANCE_COLLECTION records whose "associated building" is that
    // type, without "is exterior", and with ID "<type ID>-<name>" (0x55c600).
    // Town::_setMainResident passes such a name to Building::setupLevelData,
    // as this mod does. The store's address is taken from the only
    // "lea rcx, [rip+X]" in Town::_setMainResident.

    bool bval(GameData* d, const char* key)
    {
        if (!d)
            return false;
        std::string k(key);
        if (d->bdata.find(k) == d->bdata.end())
            return false;
        return d->bdata[k];
    }

    uintptr_t sehFindLea(const unsigned char* code, size_t length)
    {
        __try
        {
            for (size_t i = 0; i + 7 <= length; ++i)
                if (code[i] == 0x48 && code[i + 1] == 0x8D && code[i + 2] == 0x0D)
                {
                    int disp = *reinterpret_cast<const int*>(code + i + 3);
                    return reinterpret_cast<uintptr_t>(code + i + 7) + disp;
                }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        return 0;
    }

    GameDataContainer* layoutStore()
    {
        static bool s_tried = false;
        static GameDataContainer* s_store = NULL;
        if (s_tried)
            return s_store;
        s_tried = true;
        uintptr_t fn = static_cast<uintptr_t>(KenshiLib::GetRealAddress(&Town::_setMainResident));
        uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleA(NULL));
        uintptr_t target = fn ? sehFindLea(reinterpret_cast<const unsigned char*>(fn), 0x400) : 0;
        // must point into the game's image (its data section)
        IMAGE_DOS_HEADER* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
        IMAGE_NT_HEADERS* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        uintptr_t end = base + nt->OptionalHeader.SizeOfImage;
        bool ok = target > fn && target < end;
        if (ok)
            s_store = reinterpret_cast<GameDataContainer*>(target);
        char rva[32];
        std::sprintf(rva, "0x%llx", static_cast<unsigned long long>(target ? target - base : 0));
        ponlog::event(LogLine("layout_store").b("ok", ok).s("rva", rva)
            .s("expected_1_0_65", "0x212ec50"));
        return s_store;
    }

    struct Preset
    {
        std::string name;
        std::string id;
        std::string type; // the building type it was made for
        bool shop;
        int objects;
    };

    void findPresets(lektor<GameData*>& all, const std::string& type, std::vector<Preset>& out)
    {
        std::string prefix = type + "-";
        for (uint32_t i = 0; i < all.size(); ++i)
        {
            GameData* d = all[i];
            if (!d || sval(d, "associated building") != type || bval(d, "is exterior")
                || d->stringID != prefix + d->name)
                continue;
            bool seen = false;
            for (size_t j = 0; j < out.size() && !seen; ++j)
                seen = out[j].name == d->name;
            if (seen)
                continue;
            Preset p;
            p.name = d->name;
            p.id = d->stringID;
            p.type = type;
            p.shop = ival(d, "is shop") != 0;
            p.objects = static_cast<int>(d->instances.size());
            out.push_back(p);
        }
    }

    void listPresets(Building* b, std::vector<Preset>& presets)
    {
        GameDataContainer* store = layoutStore();
        if (!store || !b->data)
            return;
        lektor<GameData*> all;
        store->getDataOfType(all, INSTANCE_COLLECTION);
        std::vector<std::string> types(1, b->data->stringID);
        const Ogre::vector<GameDataReference>::type* shares =
            b->data->getReferenceListIfExists("shares interiors with");
        if (shares)
            for (size_t i = 0; i < shares->size(); ++i)
                types.push_back((*shares)[i].sid);
        for (size_t i = 0; i < types.size(); ++i)
            findPresets(all, types[i], presets);
        ponlog::event(LogLine("presets").s("building", b->data->stringID)
            .i("types", static_cast<long>(types.size()))
            .i("collections", static_cast<long>(all.size()))
            .i("found", static_cast<long>(presets.size())));
    }

    // The default preset: the settings' if this building has it; else a shop
    // preset (flagged "is shop", or named like one), most objects first; -1 if
    // none.
    int defaultPreset(const std::vector<Preset>& presets)
    {
        int best = -1;
        for (size_t i = 0; i < presets.size(); ++i)
        {
            const Preset& p = presets[i];
            if (!g_settings.preset.empty())
            {
                if (p.name == g_settings.preset)
                    return static_cast<int>(i);
                continue;
            }
            std::string n = lower(p.name);
            bool shopLike = p.shop || n.find("shop") != std::string::npos
                || n.find("trade") != std::string::npos;
            if (!shopLike || n.find("sign") != std::string::npos)
                continue;
            if (best < 0 || p.objects > presets[best].objects)
                best = static_cast<int>(i);
        }
        return best;
    }

    // The interior layout the building has now (BuildingInterior+0x98, the
    // name InteriorModeButtonWindow::setInteriorLayout compares, 0x76f6e0);
    // empty if none or unreadable.
    bool sehLayoutName(Building* b, char* out, size_t size)
    {
        __try
        {
            out[0] = 0;
            if (!b->myInterior)
                return true;
            const std::string* name = reinterpret_cast<const std::string*>(
                reinterpret_cast<const char*>(b->myInterior) + 0x98);
            size_t n = name->size();
            if (n >= size)
                n = size - 1;
            std::memcpy(out, name->c_str(), n);
            out[n] = 0;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return false; }
    }

    // Clears the interior's layout name. Loading an interior (0x561750, via
    // Building::loadInteriorPhysical 0x57b3b0) calls the layout's
    // vtable[0x58] with this name, which builds the preset's item groups,
    // and they place its items; unloading destroys them again. With the name
    // left after evict, the preset's items came back every time the interior
    // loaded (user, 2026-12-07). The save keeps the name ("interior layout
    // name"). clear() only sets the size and the terminator, without
    // freeing, so it is safe on the game's string.
    bool sehClearLayoutName(Building* b)
    {
        __try
        {
            if (!b->myInterior)
                return false;
            std::string* name = reinterpret_cast<std::string*>(
                reinterpret_cast<char*>(b->myInterior) + 0x98);
            name->clear();
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    std::string layoutName(Building* b)
    {
        char buffer[256];
        sehLayoutName(b, buffer, sizeof(buffer));
        return buffer;
    }

    // A squad template's own faction: the first entry of its "faction" list
    // (populateBuilding gives the building that one); NULL if it has none
    // (192 of 310 vendor squads: they take the building's faction).
    Faction* ownFaction(GameData* squad)
    {
        if (!ou || !ou->factionMgr || !squad)
            return NULL;
        const Ogre::vector<GameDataReference>::type* list =
            squad->getReferenceListIfExists("faction");
        if (!list || list->empty())
            return NULL;
        return ou->factionMgr->getFactionByStringID((*list)[0].sid);
    }

    // The faction the building goes to: the squad's own, else the chosen one,
    // else the settings'.
    Faction* buildingFaction(GameData* squad, const std::string& chosenId)
    {
        Faction* own = ownFaction(squad);
        if (own)
            return own;
        if (!ou || !ou->factionMgr)
            return NULL;
        Faction* chosen = chosenId.empty() ? NULL
            : ou->factionMgr->getFactionByStringID(chosenId);
        return chosen ? chosen : ou->factionMgr->getFactionByStringID(g_settings.faction);
    }

    std::string factionId(Faction* f)
    {
        return f && f->data ? f->data->stringID : "";
    }

    // ---- squad composition
    //
    // RootObjectFactory::createRandomSquad (0x582f80, re/out_gen_s.c) makes
    // the characters when a squad becomes active (populateBuilding only makes
    // an unloaded platoon). Order: one leader from "leader" (squad leader),
    // then "num random chars" (random up to "num random chars max") from
    // "choosefrom list", then each "squad", "squad2", "animals", "animals2"
    // entry: val0, or random val0..val1 if val1 > 0 and != 100, times a size
    // multiplier unless "dont multiply"; then "slaves" and "prisoners".
    // The picker has a slider per slot (random characters and each entry).
    // For a building given counts this session, the hook sets each chosen
    // slot to exactly that count (val0 = n, val1 = 0; random min = max = n)
    // and "dont multiply" for the call, then restores the template: nothing
    // is spawned and removed, and the save keeps the original template.

    struct SlotRef
    {
        Ogre::vector<GameDataReference>::type* list;  // NULL: random characters
        size_t index;
    };

    const char* const kSlotLists[] = { "squad", "squad2", "animals", "animals2" };

    void slotRefs(GameData* squad, std::vector<SlotRef>& out)
    {
        out.clear();
        if (!squad)
            return;
        if (ival(squad, "num random chars") > 0 || ival(squad, "num random chars max") > 0)
        {
            SlotRef r = { NULL, 0 };
            out.push_back(r);
        }
        for (int l = 0; l < 4; ++l)
        {
            if (!squad->getReferenceListIfExists(kSlotLists[l]))
                continue;
            Ogre::vector<GameDataReference>::type* list =
                squad->_getReferenceList_nonConst(kSlotLists[l]);
            for (size_t i = 0; list && i < list->size(); ++i)
            {
                SlotRef r = { list, i };
                out.push_back(r);
            }
        }
    }

    void slotRange(GameData* squad, const SlotRef& r, int& low, int& high)
    {
        if (!r.list)
        {
            low = ival(squad, "num random chars");
            high = std::max(low, ival(squad, "num random chars max"));
            return;
        }
        const TripleInt& v = (*r.list)[r.index].values;
        low = high = v.value[0];
        if (v.value[1] > 0 && v.value[1] != 100)
            high = std::max(low, v.value[1]);
    }

    // Someone to make: a leader, or a slot that can spawn a character.
    // createRandomSquad (0x582f80) makes the leader only when the "leader" list
    // is not empty, then the members; without a leader, one of them leads.
    // Templates that make nobody (ruins, loot, generators) are not offered.
    bool spawnsSomeone(GameData* squad)
    {
        if (!squad)
            return false;
        const Ogre::vector<GameDataReference>::type* leader =
            squad->getReferenceListIfExists("leader");
        if (leader && !leader->empty())
            return true;
        std::vector<SlotRef> refs;
        slotRefs(squad, refs);
        for (size_t i = 0; i < refs.size(); ++i)
        {
            int low = 0, high = 0;
            slotRange(squad, refs[i], low, high);
            if (high > 0)
                return true;
        }
        return false;
    }

    std::string dataName(const std::string& sid)
    {
        GameData* d = ou ? ou->gamedata.getData(sid) : NULL;
        return d && !d->name.empty() ? d->name : sid;
    }

    bool isSet(int n)
    {
        return n >= 0;
    }

    struct Forced
    {
        hand building;
        GameData* squad;
        std::vector<int> counts;  // per slot; -1 = as the template decides
    };
    std::vector<Forced> s_forced;

    // By template ID: ActivePlatoon::setupCheck (0x4ff040, re/out_setup_s.c)
    // makes the characters when the squad activates, passing the platoon's
    // own template (Platoon+0x108), which need not be the gamedata pointer.
    // A same-ID call for another or no home is logged (force_skip).
    const Forced* forcedFor(Building* b, GameData* squad)
    {
        if (!squad)
            return NULL;
        bool sameId = false;
        for (size_t i = 0; i < s_forced.size(); ++i)
        {
            if (!s_forced[i].squad || s_forced[i].squad->stringID != squad->stringID)
                continue;
            // as objects: run 12 logged a miss with hand == for the same house
            if (b && s_forced[i].building.isValid() && s_forced[i].building.getBuilding() == b)
                return &s_forced[i];
            sameId = true;
        }
        if (sameId)
            ponlog::event(LogLine("force_skip").s("squad", squad->name).b("home", b != NULL)
                .s("home_name", b ? b->getName() : ""));
        return NULL;
    }

    void setForced(Building* b, GameData* squad, const std::vector<int>& counts)
    {
        hand h(b);
        for (size_t i = 0; i < s_forced.size(); ++i)
            if (s_forced[i].building.isValid() && s_forced[i].building.getBuilding() == b)
            {
                s_forced.erase(s_forced.begin() + i);
                break;
            }
        bool any = false;
        for (size_t i = 0; i < counts.size(); ++i)
            any = any || counts[i] >= 0;
        if (any && squad)
        {
            Forced f;
            f.building = h;
            f.squad = squad;
            f.counts = counts;
            s_forced.push_back(f);
        }
    }

    // the template as it was before applyCounts
    struct SavedTemplate
    {
        std::vector<std::pair<SlotRef, TripleInt> > entries;
        bool hadRandom, hadRandomMax, hadDontMultiply;
        int random, randomMax;
        bool dontMultiply;
    };

    void applyCounts(GameData* squad, const std::vector<int>& counts, SavedTemplate& saved)
    {
        std::string kr("num random chars"), krm("num random chars max"), kdm("dont multiply");
        saved.hadRandom = squad->idata.find(kr) != squad->idata.end();
        saved.hadRandomMax = squad->idata.find(krm) != squad->idata.end();
        saved.hadDontMultiply = squad->bdata.find(kdm) != squad->bdata.end();
        saved.random = saved.hadRandom ? squad->idata[kr] : 0;
        saved.randomMax = saved.hadRandomMax ? squad->idata[krm] : 0;
        saved.dontMultiply = saved.hadDontMultiply ? squad->bdata[kdm] : false;
        std::vector<SlotRef> refs;
        slotRefs(squad, refs);
        for (size_t i = 0; i < refs.size() && i < counts.size(); ++i)
        {
            if (counts[i] < 0)
                continue;
            if (!refs[i].list)
            {
                squad->idata[kr] = counts[i];
                squad->idata[krm] = counts[i];
                continue;
            }
            TripleInt& v = (*refs[i].list)[refs[i].index].values;
            saved.entries.push_back(std::make_pair(refs[i], v));
            v.value[0] = counts[i];
            v.value[1] = 0;
        }
        // only when a count is chosen: the multiplier would change the counts
        if (std::count_if(counts.begin(), counts.end(), isSet) > 0)
            squad->bdata[kdm] = true;
    }

    void restoreCounts(GameData* squad, const SavedTemplate& saved)
    {
        for (size_t i = 0; i < saved.entries.size(); ++i)
            (*saved.entries[i].first.list)[saved.entries[i].first.index].values =
                saved.entries[i].second;
        std::string kr("num random chars"), krm("num random chars max"), kdm("dont multiply");
        if (saved.hadRandom) squad->idata[kr] = saved.random; else squad->idata.erase(kr);
        if (saved.hadRandomMax) squad->idata[krm] = saved.randomMax; else squad->idata.erase(krm);
        if (saved.hadDontMultiply) squad->bdata[kdm] = saved.dontMultiply;
        else squad->bdata.erase(kdm);
    }

    bool residentBuildingFwd(Building* b);

    // createRandomSquad (the squad's characters made when it first loads)
    // calls Blackboard::addPackages(template), which adds the template's
    // packages to a package chosen earlier (add, or the Resident AI window
    // while the squad was unloaded); the save would restore the choice only
    // at the next load. So a resident squad with a chosen package gets it
    // again, alone.
    void reapplyAI(Building* home, Platoon* p)
    {
        if (!home || !p || !residentBuildingFwd(home))
            return;
        std::string chosen = squads::replacementAI(p);
        if (chosen.empty())
            return;
        ponlog::event(LogLine("ai_reapply").s("building", home->getName()).s("package", chosen)
            .s("current_before", squads::currentPackage(p)));
        ai::apply(p, chosen);
    }

    typedef Platoon* (*CreateRandomSquad)(RootObjectFactory*, Faction*, Ogre::Vector3, TownBase*,
        int, Building*, GameData*, RootObjectContainer*, AreaBiomeGroup*, Platoon*, bool,
        const hand&, TownBase*, float, SquadType, bool);
    CreateRandomSquad createRandomSquad_orig;
    // return address of setupCheck's createRandomSquad call
    const uintptr_t RVA_SETUPCHECK_CREATE = 0x4ff66c;

    Platoon* createRandomSquad_hook(RootObjectFactory* self, Faction* faction,
        Ogre::Vector3 position, TownBase* homeTown, int maxnum, Building* home, GameData* squad,
        RootObjectContainer* owner, AreaBiomeGroup* area, Platoon* active, bool permanent,
        const hand& target, TownBase* targetTown, float sizeMultiplier, SquadType type,
        bool refresh)
    {
        // a squad made live (ActivePlatoon::setupCheck 0x4ff040) keeps its
        // home town: a player town there was given by the home-town hook
        uintptr_t rva = reinterpret_cast<uintptr_t>(_ReturnAddress())
            - reinterpret_cast<uintptr_t>(GetModuleHandleA(NULL));
        squads::AllowHomeTown allow(rva == RVA_SETUPCHECK_CREATE ? homeTown : NULL);
        const Forced* forced = forcedFor(home, squad);
        if (!forced)
        {
            Platoon* made = createRandomSquad_orig(self, faction, position, homeTown, maxnum,
                home, squad, owner, area, active, permanent, target, targetTown, sizeMultiplier,
                type, refresh);
            reapplyAI(home, made);
            return made;
        }
        SavedTemplate saved;
        applyCounts(squad, forced->counts, saved);
        Platoon* p = createRandomSquad_orig(self, faction, position, homeTown, maxnum, home, squad,
            owner, area, active, permanent, target, targetTown, sizeMultiplier, type, refresh);
        // The platoon's own copy of the template (not the gamedata record):
        // the package swap stays, in case the AI reads its packages again
        // later (run 13: trespassing with the swap undone after the call).
        restoreCounts(squad, saved);
        reapplyAI(home, p);
        std::vector<Character*> people;
        squads::characters(p, people);
        std::string counts;
        for (size_t i = 0; i < forced->counts.size(); ++i)
        {
            char n[16];
            std::sprintf(n, "%s%d", i ? "," : "", forced->counts[i]);
            counts += n;
        }
        ponlog::event(LogLine("force_counts").s("squad", squad->name).s("counts", counts)
            .b("refresh", refresh).f("multiplier", sizeMultiplier)
            .i("made", static_cast<long>(people.size())));
        return p;
    }

    // ---- which factions place a squad
    //
    // Squads without a faction of their own (192 of 310 vendor squads in
    // vanilla, e.g. "Shop trade adv", "UC big bar") take their town's. A TOWN
    // record places squads in its "residents" and "bar squads" lists and has
    // its owner first in "faction"; override (world state) towns count too.
    // Read from ou->gamedata (all active mods), rebuilt each time the picker
    // lists merchants (squadOptions), so it follows the loaded data.

    typedef std::map<std::string, std::set<std::string> > Placements;
    Placements s_placed;
    // (squad, faction) -> how many town entries of that faction place it
    std::map<std::pair<std::string, std::string>, int> s_placeCount;

    void buildPlacements()
    {
        s_placed.clear();
        s_placeCount.clear();
        if (!ou)
            return;
        lektor<GameData*> towns;
        ou->gamedata.getDataOfType(towns, TOWN);
        // "default resident" fills a town's ordinary houses (the citizens,
        // e.g. "Swamper resident solo"); a faction record has one too
        const char* lists[] = { "residents", "bar squads", "default resident" };
        for (uint32_t i = 0; i < towns.size(); ++i)
        {
            GameData* town = towns[i];
            const Ogre::vector<GameDataReference>::type* owner =
                town ? town->getReferenceListIfExists("faction") : NULL;
            if (!owner || owner->empty())
                continue;
            const std::string& faction = (*owner)[0].sid;
            for (int l = 0; l < 3; ++l)
            {
                const Ogre::vector<GameDataReference>::type* list =
                    town->getReferenceListIfExists(lists[l]);
                for (size_t j = 0; list && j < list->size(); ++j)
                {
                    s_placed[(*list)[j].sid].insert(faction);
                    ++s_placeCount[std::make_pair((*list)[j].sid, faction)];
                }
            }
        }
        lektor<GameData*> factions;
        ou->gamedata.getDataOfType(factions, FACTION);
        for (uint32_t i = 0; i < factions.size(); ++i)
        {
            GameData* f = factions[i];
            const Ogre::vector<GameDataReference>::type* list =
                f ? f->getReferenceListIfExists("default resident") : NULL;
            for (size_t j = 0; list && j < list->size(); ++j)
            {
                s_placed[(*list)[j].sid].insert(f->stringID);
                ++s_placeCount[std::make_pair((*list)[j].sid, f->stringID)];
            }
        }
        ponlog::event(LogLine("placements").i("towns", towns.size())
            .i("factions", factions.size())
            .i("squads", static_cast<long>(s_placed.size())));
    }

    bool placedBy(const std::string& squad, const std::string& faction)
    {
        Placements::const_iterator i = s_placed.find(squad);
        return i != s_placed.end() && i->second.count(faction) > 0;
    }

    bool hasVendors(GameData* squad)
    {
        const Ogre::vector<GameDataReference>::type* list =
            squad->getReferenceListIfExists("vendors");
        return list && !list->empty();
    }

    bool byLabel(const merchant::Option& a, const merchant::Option& b)
    {
        return lower(a.label) < lower(b.label);
    }


    // ---- follow-up snapshots

    struct Watch
    {
        hand building;
        DWORD start;
        int next;
        std::string why;
    };

    const DWORD WATCH_MS[] = { 0, 500, 3000, 10000, 30000, 60000, 120000 };
    const int WATCHES = sizeof(WATCH_MS) / sizeof(WATCH_MS[0]);

    std::vector<Watch> s_watches;
    // buildings given to a merchant this session, so Evict is offered for them
    std::vector<hand> s_ours;
    Building* s_lastSelected = NULL;

    void watch(Building* b, const char* why)
    {
        Watch w;
        w.building = hand(b);
        w.start = GetTickCount();
        w.next = 1;
        w.why = why;
        s_watches.push_back(w);
    }

    // ---- which buildings are resident buildings: inferred from the game,
    // nothing of ours is saved (user, 2026-12-07)

    bool inPlayerTown(Building* b)
    {
        Faction* player = playerFaction();
        TownBase* town = b ? b->getTown() : NULL;
        return player && town && town->getFaction() == player;
    }

    // a building given to NPC residents: owned by an NPC faction, a house
    // (not furniture or a door) with a residents template, in a player town
    bool residentBuilding(Building* b)
    {
        return b && !b->isThePlayer() && !b->isFurnitureOrDoor() && b->residentSquadTemplate
            && inPlayerTown(b);
    }

    // s_ours: the resident buildings seen this session, filled from the
    // predicate (kept as a list in case it is ever saved)
    bool residentBuildingFwd(Building* b)
    {
        return residentBuilding(b);
    }

    bool isOurs(Building* b)
    {
        for (size_t i = 0; i < s_ours.size(); ++i)
            if (s_ours[i].isValid() && s_ours[i].getBuilding() == b)
                return true;
        if (!residentBuilding(b))
            return false;
        s_ours.push_back(hand(b));
        return true;
    }

    // as objects: hand == calls the wrong virtual (REVIEW.md #5)
    struct SameBuilding
    {
        Building* b;
        bool operator()(const hand& h) const { return h.isValid() && h.getBuilding() == b; }
    };
}

namespace merchant
{
    // evict's (below)
    int clearPresetFurniture(Building* b, const std::string& layout, int& found, int& emptied,
        int& kept);
    struct GroupCounts
    {
        int found, groupsDestroyed, itemsDestroyed, kept;
    };
    GroupCounts destroyInteriorGroups(Building* b);
}

namespace
{
    // ---- after an import (Import.cpp): resident houses come back without
    // their squads; each is refilled once it has loaded and the factory is
    // idle, as Add does, with the old squads' sizes and AI package as far as
    // the imported save tells them

    bool s_imported = false;

    // populateBuilding with the chosen counts: the squad's slots through the
    // createRandomSquad hook (setForced), the housemates' (further squads)
    // set on the template for the call only and restored
    bool populateCounted(Building* b, GameData* squad, const std::vector<int>& counts)
    {
        setForced(b, squad, counts);
        // housemates: their slots follow the composition slots; set for the
        // populate call only (it spawns them) and restored
        std::vector<SlotRef> refs;
        slotRefs(squad, refs);
        std::vector<std::pair<size_t, TripleInt> > matesSaved;
        Ogre::vector<GameDataReference>::type* mates = NULL;
        if (squad->getReferenceListIfExists("housemates"))
            mates = squad->_getReferenceList_nonConst("housemates");
        for (size_t k = 0; mates && k < mates->size(); ++k)
        {
            size_t slot = refs.size() + k;
            if (slot >= counts.size() || counts[slot] < 0)
                continue;
            matesSaved.push_back(std::make_pair(k, (*mates)[k].values));
            (*mates)[k].values.value[0] = counts[slot];
            (*mates)[k].values.value[1] = 0;
        }
        bool populated = sehPopulate(b);
        for (size_t k = 0; k < matesSaved.size(); ++k)
            (*mates)[matesSaved[k].first].values = matesSaved[k].second;
        return populated;
    }

    struct Refill
    {
        hand building;
        DWORD queued;
    };
    std::vector<Refill> s_refills;
    const DWORD REFILL_DELAY_MS = 3000;

    // what the old save said about each carried house's squads (Import.cpp),
    // by the house's position
    struct Carried
    {
        Ogre::Vector3 pos;
        std::vector<merchant::CarriedSquad> squads;
    };
    std::vector<Carried> s_carried;

    // horizontally: the saved instance's height need not be the building's
    // (its state keeps a "world Y pos")
    const std::vector<merchant::CarriedSquad>* carriedFor(Building* b, float& nearest)
    {
        Ogre::Vector3 p = b->getPosition();
        nearest = -1.0f;
        const std::vector<merchant::CarriedSquad>* found = NULL;
        for (size_t i = 0; i < s_carried.size(); ++i)
        {
            float dx = s_carried[i].pos.x - p.x, dz = s_carried[i].pos.z - p.z;
            float d = std::sqrt(dx * dx + dz * dz);
            if (nearest < 0.0f || d < nearest)
                nearest = d;
            if (d < 2.0f && !found)
                found = &s_carried[i].squads;
        }
        return found;
    }

    // Per-slot counts (the picker's order: slotRefs, then housemates) from
    // the old squads: with a platoon file, each member's character template
    // (the leader taken out first); unloaded squads (no file) only have a
    // total, used when the squad has a single slot. Housemate slots: how
    // many old squads of that template. -1: as the template decides.
    std::vector<int> carriedCounts(GameData* squad, const std::vector<merchant::CarriedSquad>& old,
        const merchant::CarriedSquad*& main, LogLine& log)
    {
        std::vector<int> counts;
        main = NULL;
        for (size_t i = 0; i < old.size() && !main; ++i)
            if (old[i].squad == squad->stringID)
                main = &old[i];
        std::vector<SlotRef> refs;
        slotRefs(squad, refs);
        counts.assign(refs.size(), -1);
        if (main)
        {
            std::vector<std::string> pool = main->members;
            bool known = !pool.empty();
            const Ogre::vector<GameDataReference>::type* leaders =
                squad->getReferenceListIfExists("leader");
            bool hasLeader = leaders && !leaders->empty();
            if (known && hasLeader)
            {
                for (size_t k = 0; k < pool.size(); ++k)
                {
                    bool isLeader = false;
                    for (size_t l = 0; l < leaders->size() && !isLeader; ++l)
                        isLeader = (*leaders)[l].sid == pool[k];
                    if (isLeader)
                    {
                        pool.erase(pool.begin() + k);
                        break;
                    }
                }
            }
            if (known)
            {
                int random = -1;
                for (size_t r = 0; r < refs.size(); ++r)
                {
                    if (!refs[r].list)
                    {
                        random = static_cast<int>(r);
                        continue;
                    }
                    const std::string& id = (*refs[r].list)[refs[r].index].sid;
                    int low = 0, high = 0;
                    slotRange(squad, refs[r], low, high);
                    int n = 0;
                    for (size_t k = 0; k < pool.size();)
                    {
                        if (pool[k] == id && (n < high || high <= 0))
                        {
                            ++n;
                            pool.erase(pool.begin() + k);
                        }
                        else
                            ++k;
                    }
                    counts[r] = n;
                }
                if (random >= 0)
                    counts[random] = static_cast<int>(pool.size());
                log.i("unmatched", random >= 0 ? 0 : static_cast<long>(pool.size()));
            }
            else if (refs.size() == 1)
                counts[0] = std::max(0, main->charCount - (hasLeader ? 1 : 0));
            log.b("members_known", known).i("char_count", main->charCount);
        }
        const Ogre::vector<GameDataReference>::type* mates =
            squad->getReferenceListIfExists("housemates");
        for (size_t k = 0; mates && k < mates->size(); ++k)
        {
            int n = 0;
            for (size_t i = 0; i < old.size(); ++i)
                if (old[i].squad == (*mates)[k].sid)
                    ++n;
            counts.push_back(n);
        }
        std::string text;
        for (size_t i = 0; i < counts.size(); ++i)
        {
            char buf[16];
            std::sprintf(buf, "%s%d", i ? "," : "", counts[i]);
            text += buf;
        }
        log.b("main_found", main != NULL).s("counts", text)
            .s("ai_package", main ? main->aiPackage : std::string());
        return counts;
    }

    void queueRefill(Building* b)
    {
        Refill r;
        r.building = hand(b);
        r.queued = GetTickCount();
        s_refills.push_back(r);
        ponlog::event(LogLine("import_refill_queued").s("building", b->getName()));
    }

    // anyone of the house's faction homed there (the house's saved
    // "residents" handle is stale after an import)
    bool anyoneHomed(Building* b)
    {
        if (residents(b))
            return true;
        std::vector<Platoon*> homed;
        squads::homedAt(b->getFaction(), b, homed);
        return !homed.empty();
    }

    int itemCount(Building* piece)
    {
        Inventory* inv = piece->getInventory();
        return inv ? static_cast<int>(inv->getAllItems().size()) : 0;
    }

    // A safety net after populate (see clearCarriedPreset): every second
    // piece of a type at the same spot goes (the one with fewer items).
    // Test 2026-12-10 before clearCarriedPreset: 26 pieces doubled in
    // testpon1's Clothes Shop.
    int removeDoubledFurniture(Building* b)
    {
        lektor<Building*> all;
        b->findAllFurnitureWithFunction(all, BF_ANY);
        std::vector<Building*> pieces;
        for (uint32_t i = 0; i < all.size(); ++i)
            if (all[i])
                pieces.push_back(all[i]);
        std::vector<bool> gone(pieces.size(), false);
        std::vector<hand> victims;
        for (size_t i = 0; i < pieces.size(); ++i)
        {
            for (size_t j = i + 1; j < pieces.size() && !gone[i]; ++j)
            {
                if (gone[j] || pieces[i]->data != pieces[j]->data
                    || pieces[i]->getPosition().distance(pieces[j]->getPosition()) > 0.5f)
                    continue;
                size_t v = itemCount(pieces[j]) <= itemCount(pieces[i]) ? j : i;
                gone[v] = true;
                victims.push_back(hand(pieces[v]));
            }
        }
        int destroyed = 0, emptied = 0;
        for (size_t i = 0; i < victims.size(); ++i)
        {
            Building* f = victims[i].isValid() ? victims[i].getBuilding() : NULL;
            Inventory* inv = f ? f->getInventory() : NULL;
            if (inv && inv->getAllItems().size() > 0 && sehClearInventory(inv))
                ++emptied;
            if (f && sehDestroy(f))
                ++destroyed;
        }
        ponlog::event(LogLine("import_doubled_furniture").s("building", b->getName())
            .i("pieces", static_cast<long>(pieces.size()))
            .i("doubled", static_cast<long>(victims.size())).i("destroyed", destroyed)
            .i("emptied", emptied));
        return destroyed;
    }

    // populateBuilding furnishes the house again from its layout name (test
    // 2026-12-10: Clothes Shop 33 pieces before, 72 after), so the carried
    // preset pieces and the interior's item groups go first, as on evict;
    // the player's own pieces stay
    void clearCarriedPreset(Building* b)
    {
        std::string layout = layoutName(b);
        if (layout.empty())
            return;
        int found = 0, emptied = 0, kept = 0;
        int destroyed = merchant::clearPresetFurniture(b, layout, found, emptied, kept);
        merchant::GroupCounts g = merchant::destroyInteriorGroups(b);
        ponlog::event(LogLine("import_preset_cleared").s("building", b->getName())
            .s("layout", layout).i("found", found).i("destroyed", destroyed).i("kept", kept)
            .i("emptied", emptied).i("groups", g.groupsDestroyed).i("items", g.itemsDestroyed));
    }

    void refill(Building* b)
    {
        BuildingDesignation role = b->designation;
        bool isPublic = b->publicDaytime;
        clearCarriedPreset(b);
        GameData* squad = b->residentSquadTemplate;
        float nearest = -1.0f;
        const std::vector<merchant::CarriedSquad>* old = carriedFor(b, nearest);
        const merchant::CarriedSquad* main = NULL;
        LogLine carried("import_carried_squads");
        carried.s("building", b->getName()).b("found", old != NULL).f("nearest", nearest)
            .i("remembered", static_cast<long>(s_carried.size()))
            .i("old_squads", old ? static_cast<long>(old->size()) : 0);
        std::vector<int> counts;
        if (old && squad)
            counts = carriedCounts(squad, *old, main, carried);
        ponlog::event(carried);
        bool populated = squad ? populateCounted(b, squad, counts) : sehPopulate(b);
        removeDoubledFurniture(b);
        // the old squad's AI package (its replacementAI), as Add applies one
        if (main && !main->aiPackage.empty())
        {
            Platoon* rp = residents(b);
            bool applied = rp && ai::apply(rp, main->aiPackage);
            ponlog::always(LogLine("import_ai").s("building", b->getName())
                .s("package", main->aiPackage).b("residents", rp != NULL).b("applied", applied));
        }
        sehDesignate(b, role, isPublic);
        sehNotify(b);
        claimFurniture(b, b->getFaction(), "import");
        ponlog::always(describe("import_refill", b).b("populate_ok", populated)
            .b("homed_after", anyoneHomed(b)));
        watch(b, "import");
    }

    void refillImported()
    {
        using merchant::factoryIdle;
        if (s_refills.empty() || !factoryIdle())
            return;
        DWORD now = GetTickCount();
        for (size_t i = 0; i < s_refills.size();)
        {
            Refill& r = s_refills[i];
            DWORD waited = now - r.queued;
            if (waited < REFILL_DELAY_MS)
            {
                ++i;
                continue;
            }
            Building* b = r.building.isValid() ? r.building.getBuilding() : NULL;
            if (!b)
                ponlog::event(LogLine("import_refill_gone").i("ms", static_cast<long>(waited)));
            else if (!residentBuilding(b))
                ponlog::event(describe("import_refill_skipped", b).s("why", "not resident"));
            else if (anyoneHomed(b))
                ponlog::event(describe("import_refill_skipped", b).s("why", "residents"));
            else
                refill(b);
            s_refills.erase(s_refills.begin() + i);
        }
    }
}

namespace
{
    // ---- after a load
    //
    // A saved house keeps "owner faction ID" = the merchant's faction, but in a
    // player outpost RootObjectFactory::createBuilding (0x57c1e0) builds it
    // with the player's faction (the constructor gets it; no setFaction call)
    // and adds it to the player's ownerships (run 8). Which branch does it,
    // and whether because the town is the player's or the house player-built,
    // is not settled (CLAUDE.md). The hook corrects the result before the
    // loader goes on: a building made from a saved state with a residents
    // template and a saved non-player owner, that came out as the player's,
    // is given back to its saved owner. Also any other building made from a
    // saved state in a player town (Transfer ownership, which gives no
    // residents template): the save keeps its owner as well.

    GameData* sehBuildingState(GameSaveState* s)
    {
        __try
        {
            return s && s->hasState(GAMESTATE_BUILDING) ? s->getState(GAMESTATE_BUILDING) : NULL;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    typedef Building* (*CreateBuilding)(RootObjectFactory*, GameData*, Ogre::Vector3, TownBase*,
        Faction*, Ogre::Quaternion, FactoryCallbackInterface*, Layout*, Building*,
        GameSaveState*, Building*, bool, bool, bool, int, bool);
    CreateBuilding createBuilding_orig;

    void restoreSavedOwner(Building* b, GameSaveState* saveState, TownBase* town)
    {
        GameData* state = sehBuildingState(saveState);
        if (!state || !b->isThePlayer())
            return;
        bool resident = !sval(state, "residents template").empty();
        if (!resident && !inPlayerTown(b) && !merchant::playerTownFaction(town))
            return;
        std::string ownerId = sval(state, "owner faction ID");
        Faction* owner = ownerId.empty() || !ou || !ou->factionMgr ? NULL
            : ou->factionMgr->getFactionByStringID(ownerId);
        if (!owner || owner->isThePlayer())
            return;
        Faction* player = playerFaction();
        hand h(b);
        bool disowned = player && squads::own(player->factionOwnerships, h, false);
        bool set = sehSetFaction(b, owner);
        ponlog::event(LogLine("load_owner").s("building", b->getName()).b("resident", resident)
            .s("saved_owner", factionName(owner)).b("disowned", disowned).b("set_ok", set)
            .b("player_after", b->isThePlayer()));
        // a piece of furniture (transferred alone) is done; a house is
        // remembered for its furniture loaded after it
        if (b->isFurnitureOrDoor())
            return;
        if (!isOurs(b))
            s_ours.push_back(h);
        // furniture loaded before the house got its owner back
        claimFurniture(b, owner, "load");
        if (s_imported && resident)
            queueRefill(b);
    }

    Building* sehFurnitureParent(Building* piece)
    {
        __try { return piece->furnitureParentBuilding(); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    // Furniture of one of our houses, created after the house (a reload loads
    // the house first: run of 2026-12-07, 0 pieces at load_owner) and given
    // the player's faction: the house's. The house is isIndoorsOf if passed,
    // else furnitureParentBuilding (whichever the loader sets: logged).
    void createdFurniture(Building* piece, Layout* furnitureOf, Building* isIndoorsOf,
        GameSaveState* saveState)
    {
        if (!piece->isThePlayer() || s_ours.empty())
            return;
        Building* parent = sehFurnitureParent(piece);
        Building* inside = NULL;
        if (!isIndoorsOf && !parent)
        {
            const hand& in = piece->isIndoors();
            inside = in.isValid() ? in.getBuilding() : NULL;
        }
        Building* house = isIndoorsOf ? isIndoorsOf : parent ? parent : inside;
        if (!house || house == piece || !isOurs(house) || house->isThePlayer())
            return;
        Faction* f = house->getFaction();
        Faction* player = playerFaction();
        bool set = sehSetFaction(piece, f);
        bool disowned = player && squads::own(player->factionOwnerships, hand(piece), false);
        ponlog::event(LogLine("load_furniture").s("building", house->getName())
            .s("piece", piece->getName()).s("faction", factionName(f))
            .b("furniture_of", furnitureOf != NULL).b("indoors_of", isIndoorsOf != NULL)
            .b("parent", parent != NULL).b("parent_is_house", parent == house)
            .b("via_indoors", inside != NULL)
            .b("save_state", saveState != NULL).b("is_furniture", piece->isFurniture())
            .b("set_ok", set).b("disowned", disowned).b("player_after", piece->isThePlayer()));
    }

    Building* createBuilding_hook(RootObjectFactory* self, GameData* data, Ogre::Vector3 position,
        TownBase* town, Faction* owner, Ogre::Quaternion rotation,
        FactoryCallbackInterface* callback, Layout* furnitureOf, Building* isDoorOf,
        GameSaveState* saveState, Building* isIndoorsOf, bool invisible, bool completed,
        bool isFoliage, int floor, bool outsideFurniture)
    {
        Building* b = createBuilding_orig(self, data, position, town, owner, rotation, callback,
            furnitureOf, isDoorOf, saveState, isIndoorsOf, invisible, completed, isFoliage,
            floor, outsideFurniture);
        if (!b)
            return b;
        // A loaded piece of furniture comes with a save state and no
        // isIndoorsOf: createBuilding finds its house from the saved
        // "isInsideBuilding" itself (0x57c1e0). restoreSavedOwner skips it (no
        // residents template); createdFurniture takes it.
        if (saveState && !furnitureOf && !isDoorOf && !isIndoorsOf)
        {
            restoreSavedOwner(b, saveState, town);
        }
        // furniture made after its house (reload, a preset): the house's faction
        createdFurniture(b, furnitureOf, isIndoorsOf, saveState);
        return b;
    }
}

namespace merchant
{
    // Game functions only: in the second run a player's house was refused
    // when the imADoor and isAnInteriorObject members were also checked.
    // A finished house of the player's in a player town, with nobody living
    // in it. Not walls, turrets, farms (no interior: populate would return
    // and the building would just be lost). Gates are allowed (temporary
    // workaround, user 2026-12-08): populate takes them without an interior.
    // Houses bought in NPC towns are out: after a reload they keep
    // their new owner and would not count as resident buildings (not in a
    // player town).
    bool offerAdd(Building* b)
    {
        return b && b->isThePlayer() && !b->isFurnitureOrDoor() && inPlayerTown(b)
            && (b->myInterior || sehIsGate(b)) && sehComplete(b) && !b->residentSquadTemplate
            && !residents(b);
    }

    // Evict waits for the factory to build everything queued: right after an
    // add with the interior loaded, the preset's item groups wait there and
    // are made one per frame, after an evict that could not yet see them.
    // (The resident squad need not be loaded: evict destroys unloaded
    // platoons, and the interior's groups are found whether loaded or not.)
    bool makesSomeone(GameData* squad)
    {
        return spawnsSomeone(squad);
    }

    // someone who is not an animal: a leader, random characters, or a
    // "squad"/"squad2" slot that can spawn (animal squads such as "Beak
    // Squad" fill only "animals"/"animals2")
    bool makesPerson(GameData* squad)
    {
        if (!squad)
            return false;
        const Ogre::vector<GameDataReference>::type* leader =
            squad->getReferenceListIfExists("leader");
        if (leader && !leader->empty())
            return true;
        const Ogre::vector<GameDataReference>::type* animals =
            squad->getReferenceListIfExists("animals");
        const Ogre::vector<GameDataReference>::type* animals2 =
            squad->getReferenceListIfExists("animals2");
        std::vector<SlotRef> refs;
        slotRefs(squad, refs);
        for (size_t i = 0; i < refs.size(); ++i)
        {
            if (refs[i].list && (refs[i].list == animals || refs[i].list == animals2))
                continue;
            int low = 0, high = 0;
            slotRange(squad, refs[i], low, high);
            if (high > 0)
                return true;
        }
        return false;
    }

    bool factoryIdle()
    {
        return ou && ou->theFactory && ou->theFactory->todoList.empty();
    }

    // Whether the house's interior is loaded: BuildingInterior+0x10 is set
    // while it is (0x561750 compares it with the load it is asked for).
    // A visited interior is saved ("serialised interior"): its items and
    // item groups are saved objects inside the house (testevict: 19 ITEM,
    // 19 ITEM_PLACEMENT_GROUP) that exist only while the interior is
    // loaded. Evicting before that left them to appear on entering (user,
    // 2026-12-07), so Evict waits for it.
    bool sehInteriorLoaded(Building* b)
    {
        __try
        {
            return b->myInterior && *reinterpret_cast<void* const*>(
                reinterpret_cast<const char*>(b->myInterior) + 0x10) != NULL;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // residentBuilding without the furniture/door test (user, 2026-12-08):
    // anything given residents can be evicted, whatever Add accepts
    bool evictable(Building* b)
    {
        return b && !b->isThePlayer() && b->residentSquadTemplate && inPlayerTown(b);
    }

    bool offerEvict(Building* b)
    {
        return evictable(b) && factoryIdle();
    }

    bool offerAiEdit(Building* b)
    {
        return evictable(b) && residents(b) != NULL;
    }

    // ---- Transfer / Return ownership (user, 2026-12-14). Transfer: a
    // building of the player's in a player town. Return: one an NPC faction
    // owns there that Evict does not apply to (no residents template), so a
    // transfer can be undone. Furniture of a resident house belongs to the
    // house's faction and goes back with Evict.
    bool transferable(Building* b)
    {
        return b && !b->imADoor && !b->residentSquadTemplate && inPlayerTown(b);
    }

    // houses and gates take residents instead (user, 2026-12-14): the
    // buildings Add resident is for, finished or not
    bool offerTransfer(Building* b)
    {
        return transferable(b) && b->isThePlayer() && !b->myInterior && !sehIsGate(b);
    }

    bool offerReturn(Building* b)
    {
        if (!transferable(b) || b->isThePlayer())
            return false;
        Building* house = sehFurnitureParent(b);
        return !(house && house != b && house->residentSquadTemplate);
    }

    bool returnToPlayer(Building* b)
    {
        Faction* player = playerFaction();
        return player && player->data && transfer(b, player->data->stringID);
    }

    bool transfer(Building* b, const std::string& factionId)
    {
        Faction* f = ou && ou->factionMgr && !factionId.empty()
            ? ou->factionMgr->getFactionByStringID(factionId) : NULL;
        Faction* player = playerFaction();
        if (!b || !f || !player || (f == player ? !offerReturn(b) : !offerTransfer(b)))
        {
            ponlog::always(LogLine("transfer_failed").s("building", b ? b->getName() : "")
                .s("faction", factionId).b("found", f != NULL));
            return false;
        }
        Faction* before = b->getFaction();
        bool toPlayer = f == player;
        hand h(b);
        // as evict: the player's faction first, then the ownerships take it;
        // to an NPC faction the ownerships drop it first, as add does
        bool owned = false, set = false;
        if (toPlayer)
        {
            set = sehSetFaction(b, f);
            owned = squads::own(player->factionOwnerships, h, true);
        }
        else
        {
            owned = squads::own(player->factionOwnerships, h, false);
            set = sehSetFaction(b, f);
        }
        // a house's furniture goes with it (setFaction passes the faction
        // on; the player's ownerships are kept in step here)
        int furniture = claimFurniture(b, f, "transfer", true);
        sehNotify(b);
        // s_ours: its furniture gets the house's faction again after a load
        SameBuilding same = { b };
        s_ours.erase(std::remove_if(s_ours.begin(), s_ours.end(), same), s_ours.end());
        if (!toPlayer && !b->isFurnitureOrDoor())
            s_ours.push_back(h);
        ponlog::always(LogLine("transfer").s("building", b->getName())
            .s("from", factionName(before)).s("to", factionName(f)).b("ownerships", owned)
            .b("set_ok", set).i("furniture_changed", furniture)
            .b("player_after", b->isThePlayer()));
        return set;
    }

    std::string ownerName(Building* b)
    {
        return b ? factionName(b->getFaction()) : "";
    }

    void selected(Building* b)
    {
        // compared by pointer: comparing hands let this log every frame
        if (b == s_lastSelected)
            return;
        s_lastSelected = b;
        if (!b)
            return;
        bool add = offerAdd(b), evict = offerEvict(b);
        // always the flags the offers depend on
        ponlog::event(LogLine("selected_flags").s("building", b->getName())
            .b("player", b->isThePlayer()).b("furniture_or_door", b->isFurnitureOrDoor())
            .b("furniture", b->isFurniture()).b("door_member", b->imADoor)
            .b("interior_object_member", b->isAnInteriorObject)
            .b("template", b->residentSquadTemplate != NULL)
            .b("offer_add", add).b("offer_evict", evict).b("evictable", evictable(b))
            .b("offer_transfer", offerTransfer(b)).b("offer_return", offerReturn(b))
            .b("in_player_town", inPlayerTown(b)).b("has_interior", b->myInterior != NULL)
            .s("town", b->getTown() ? b->getTown()->getName() : "")
            .b("factory_idle", factoryIdle()).b("interior_loaded", sehInteriorLoaded(b)));
        // the full description only for buildings the buttons are for:
        // describe() calls virtuals other kinds of building may not be ready for
        if (add || evict)
            ponlog::event(describe("selected", b).b("offer_add", add)
                .b("offer_evict", evict));
    }

    bool converted(Building* b)
    {
        return b && isOurs(b);
    }

    // ---- which squads are offered
    //
    // Any squad template that makes someone (a leader or members) that a town of the faction places
    // ("residents", "bar squads", "default resident"; a faction's own
    // "default resident" too), or whose own faction is the faction and
    // that has a building role (a designation, or a vendor list). Its role:
    // its "building designation", else Shop if it has a vendor list, else
    // None. The picker lists roles, then the squads of the chosen role.

    int squadDesignation(GameData* squad)
    {
        int d = ival(squad, "building designation");
        if (d > 0)
            return d;
        return hasVendors(squad) ? BD_SHOP : BD_NONE;
    }

    bool eligible(GameData* d, const std::string& faction)
    {
        if (!spawnsSomeone(d))
            return false;
        if (placedBy(d->stringID, faction))
            return true;
        Faction* own = ownFaction(d);
        return own && factionId(own) == faction && squadDesignation(d) != BD_NONE;
    }

    std::set<std::string> factionsWithSquads();

    // For a faction no town places squads for and with no squad of its own
    // with a role (one shown by "Show unlisted factions"): its own squads of
    // any role, and every squad without a faction (they take the chosen one).
    bool eligibleWide(GameData* d, const std::string& faction)
    {
        if (!spawnsSomeone(d))
            return false;
        Faction* own = ownFaction(d);
        return !own || factionId(own) == faction;
    }

    // eligible, or eligibleWide when the faction has nothing eligible
    struct Eligibility
    {
        bool wide;
        explicit Eligibility(const std::string& faction)
            : wide(!faction.empty() && !factionsWithSquads().count(faction)) {}
        bool operator()(GameData* d, const std::string& faction) const
        {
            return wide ? eligibleWide(d, faction) : eligible(d, faction);
        }
    };

    // the factions with something to offer
    std::set<std::string> factionsWithSquads()
    {
        std::set<std::string> out;
        if (!ou)
            return out;
        buildPlacements();
        lektor<GameData*> all;
        ou->gamedata.getDataOfType(all, SQUAD_TEMPLATE);
        for (uint32_t i = 0; i < all.size(); ++i)
        {
            GameData* d = all[i];
            if (!spawnsSomeone(d))
                continue;
            Faction* own = ownFaction(d);
            if (own && squadDesignation(d) != BD_NONE)
                out.insert(factionId(own));
            Placements::const_iterator p = s_placed.find(d->stringID);
            if (p != s_placed.end())
                out.insert(p->second.begin(), p->second.end());
        }
        return out;
    }

    const char* designationName(int d)
    {
        static const char* names[] = { "None", "Shop", "Barracks", "Bar", "Hospital",
            "Armoury", "Storage", "Prison", "HQ", "Residential", "Slave storage",
            "Residential (small)" };
        return d >= 0 && d < 12 ? names[d] : "?";
    }

    int relationToPlayer(const std::string& factionId)
    {
        Faction* player = playerFaction();
        Faction* f = ou && ou->factionMgr && !factionId.empty()
            ? ou->factionMgr->getFactionByStringID(factionId) : NULL;
        if (!player || !f || !f->relations)
            return 0;
        if (f->relations->isEnemy(player))
            return -1;
        return f->relations->isAlly(player) ? 1 : 0;
    }

    // As the game's factions screen (FactionsScreen::update, 0x498ed0), less
    // its "known to the player" test: not "not real", not the generation
    // template; and not the player's; and with a squad to offer.
    void factionOptions(const FactionFilter& filter, std::vector<Option>& out, int& chosen)
    {
        bool showAllied = filter.allied, showNeutral = filter.neutral,
            showHostile = filter.hostile;
        out.clear();
        chosen = -1;
        if (!ou || !ou->factionMgr)
            return;
        Faction* player = playerFaction();
        const lektor<Faction*>* all = ou->factionMgr->getAllFactions();
        std::set<std::string> merchants;
        if (filter.needSquads && !filter.unlisted)
            merchants = factionsWithSquads();
        int hostileHidden = 0, neutralHidden = 0, alliedHidden = 0, unreal = 0, noMerchants = 0;
        std::string odd;
        for (uint32_t i = 0; all && i < all->size(); ++i)
        {
            Faction* f = (*all)[i];
            if (!f || !f->data || f->isThePlayer())
                continue;
            if (!filter.unlisted && (f->notARealFaction
                || f->data->stringID == "GENERATION_TEMPLATE_FACTION"))
            {
                ++unreal;
                continue;
            }
            if (filter.needSquads && !filter.unlisted && !merchants.count(f->data->stringID))
            {
                ++noMerchants;
                continue;
            }
            // names that look like placeholders, to find where they come from
            if (f->getName().empty() || f->getName() == "FACTION")
                odd += f->data->stringID + "=" + f->getName() + "/" + f->data->name + " ";
            // hostile: at war with the player; allied: allies; neutral: the rest
            bool hostile = player && f->relations && f->relations->isEnemy(player);
            bool allied = player && f->relations && f->relations->isAlly(player);
            if (hostile && !showHostile)
            {
                ++hostileHidden;
                continue;
            }
            if (allied && !hostile && !showAllied)
            {
                ++alliedHidden;
                continue;
            }
            if (!hostile && !allied && !showNeutral)
            {
                ++neutralHidden;
                continue;
            }
            Option o;
            o.id = f->data->stringID;
            o.label = f->getName();
            out.push_back(o);
        }
        std::sort(out.begin(), out.end(), byLabel);
        // the player's faction first, when asked for (Transfer ownership)
        if (filter.player && player && player->data)
        {
            Option o;
            o.id = player->data->stringID;
            o.label = player->getName() + " (you)";
            out.insert(out.begin(), o);
        }
        for (size_t i = 0; i < out.size(); ++i)
            if (out[i].id == g_settings.faction)
                chosen = static_cast<int>(i);
        if (chosen < 0 && !out.empty())
            chosen = 0;
        ponlog::event(LogLine("faction_options").b("unlisted", filter.unlisted)
            .b("need_squads", filter.needSquads).i("count", static_cast<long>(out.size()))
            .i("not_real", unreal).i("no_merchants", noMerchants).i("hostile_hidden", hostileHidden)
            .i("neutral_hidden", neutralHidden).i("allied_hidden", alliedHidden)
            .b("show_allied", showAllied).b("show_neutral", showNeutral)
            .b("show_hostile", showHostile).s("placeholder_names", odd));
    }

    void designationOptions(const std::string& faction, std::vector<Option>& out, int& chosen)
    {
        out.clear();
        chosen = -1;
        if (!ou)
            return;
        buildPlacements();
        Eligibility ok(faction);
        int count[12] = { 0 };
        lektor<GameData*> all;
        ou->gamedata.getDataOfType(all, SQUAD_TEMPLATE);
        for (uint32_t i = 0; i < all.size(); ++i)
        {
            GameData* d = all[i];
            if (!ok(d, faction))
                continue;
            int r = squadDesignation(d);
            if (r >= 0 && r < 12)
                ++count[r];
        }
        // Shop first (the default), then the rest in the game's order
        int order[12] = { 1, 3, 2, 4, 5, 6, 7, 8, 9, 10, 11, 0 };
        for (int k = 0; k < 12; ++k)
        {
            int r = order[k];
            if (!count[r])
                continue;
            Option o;
            char id[8], label[64];
            std::sprintf(id, "%d", r);
            std::sprintf(label, "%s (%d)", designationName(r), count[r]);
            o.id = id;
            o.label = label;
            out.push_back(o);
        }
        if (!out.empty())
            chosen = 0;
    }

    void squadOptions(const std::string& faction, int designation, std::vector<Option>& out,
        int& chosen)
    {
        out.clear();
        chosen = -1;
        if (!ou)
            return;
        buildPlacements();
        Eligibility ok(faction);
        lektor<GameData*> all;
        ou->gamedata.getDataOfType(all, SQUAD_TEMPLATE);
        for (uint32_t i = 0; i < all.size(); ++i)
        {
            GameData* d = all[i];
            if (!ok(d, faction) || squadDesignation(d) != designation)
                continue;
            Option o;
            o.id = d->stringID;
            o.label = d->name;
            out.push_back(o);
        }
        std::sort(out.begin(), out.end(), byLabel);
        for (size_t i = 0; i < out.size(); ++i)
            if (out[i].id == g_settings.squad)
                chosen = static_cast<int>(i);
        if (chosen < 0 && !out.empty())
            chosen = 0;
        ponlog::event(LogLine("squad_options").s("faction", faction).b("wide", ok.wide)
            .i("designation", designation)
            .i("count", static_cast<long>(out.size())).i("chosen", chosen));
    }

    bool publicByDefault(const std::string& squadId)
    {
        GameData* squad = ou ? ou->gamedata.getData(squadId, SQUAD_TEMPLATE) : NULL;
        if (!squad)
            return true;
        std::string k("public day");
        boost::unordered_map<std::string, bool>::const_iterator i = squad->bdata.find(k);
        return i == squad->bdata.end() ? true : i->second;
    }

    int compatiblePreset(const std::string& squadId, const std::vector<Option>& presets)
    {
        GameData* squad = ou ? ou->gamedata.getData(squadId, SQUAD_TEMPLATE) : NULL;
        std::string want = sval(squad, "layout interior");
        if (want.empty())
            return -1;
        for (size_t i = 1; i < presets.size(); ++i)
            if (presets[i].id == want)
                return static_cast<int>(i);
        return -1;
    }

    // A town spawns a squad's building with the squad's own "layout interior"
    // (Town::_setMainResident), so a faction / squad / interior combination
    // occurs once per town entry of that faction placing the squad, and only
    // for that interior.
    int combinationCount(const std::string& faction, const std::string& squadId,
        const std::string& preset)
    {
        GameData* squad = ou && !preset.empty() ? ou->gamedata.getData(squadId, SQUAD_TEMPLATE)
            : NULL;
        if (!squad || sval(squad, "layout interior") != preset)
            return 0;
        std::map<std::pair<std::string, std::string>, int>::const_iterator i =
            s_placeCount.find(std::make_pair(squadId, faction));
        return i == s_placeCount.end() ? 0 : i->second;
    }

    void squadSlots(const std::string& squadId, std::string& leader, std::vector<Slot>& out)
    {
        out.clear();
        leader.clear();
        GameData* squad = ou ? ou->gamedata.getData(squadId, SQUAD_TEMPLATE) : NULL;
        if (!squad)
            return;
        const Ogre::vector<GameDataReference>::type* leaders =
            squad->getReferenceListIfExists("leader");
        for (size_t i = 0; leaders && i < leaders->size(); ++i)
        {
            if (i == 3)
            {
                leader += ", ...";
                break;
            }
            leader += (i ? ", " : "") + dataName((*leaders)[i].sid);
        }
        if (leaders && leaders->size() > 1)
            leader = "one of " + leader;
        std::vector<SlotRef> refs;
        slotRefs(squad, refs);
        const Ogre::vector<GameDataReference>::type* pool =
            squad->getReferenceListIfExists("choosefrom list");
        const Ogre::vector<GameDataReference>::type* animals =
            squad->getReferenceListIfExists("animals");
        const Ogre::vector<GameDataReference>::type* animals2 =
            squad->getReferenceListIfExists("animals2");
        int squads = 0, beasts = 0;
        for (size_t i = 0; i < refs.size(); ++i)
        {
            Slot s;
            s.member = true;
            slotRange(squad, refs[i], s.low, s.high);
            char role[32];
            if (!refs[i].list)
            {
                s.role = "Random";
                std::sprintf(role, "%d types", pool ? static_cast<int>(pool->size()) : 0);
                s.label = role;
            }
            else
            {
                bool animal = refs[i].list == animals || refs[i].list == animals2;
                std::sprintf(role, animal ? "Animal %d" : "Squad %d", animal ? ++beasts : ++squads);
                s.role = role;
                s.id = (*refs[i].list)[refs[i].index].sid;
                s.label = dataName(s.id);
            }
            out.push_back(s);
        }
        // then each "housemates" entry: further squads with this home
        // (populateBuilding: val0, or random val0..val1 if val1 > 0)
        const Ogre::vector<GameDataReference>::type* mates =
            squad->getReferenceListIfExists("housemates");
        for (size_t k = 0; mates && k < mates->size(); ++k)
        {
            Slot s;
            s.member = false;
            const TripleInt& v = (*mates)[k].values;
            s.low = s.high = v.value[0];
            if (v.value[1] > 0)
                s.high = std::max(s.low, v.value[1]);
            char role[32];
            std::sprintf(role, "Housemates %d", static_cast<int>(k + 1));
            s.role = role;
            s.label = dataName((*mates)[k].sid) + " (squads)";
            out.push_back(s);
        }
    }

    bool squadRegenerates(const std::string& squadId)
    {
        GameData* squad = ou ? ou->gamedata.getData(squadId, SQUAD_TEMPLATE) : NULL;
        return bval(squad, "regenerates");
    }

    void presetOptions(Building* b, std::vector<Option>& out, int& chosen)
    {
        out.clear();
        Option none;
        none.label = "NONE (keep the furniture)";
        out.push_back(none);
        std::vector<Preset> presets;
        if (b)
            listPresets(b, presets);
        int best = defaultPreset(presets);
        for (size_t i = 0; i < presets.size(); ++i)
        {
            Option o;
            o.id = presets[i].name;
            o.label = presets[i].name;
            out.push_back(o);
        }
        chosen = best < 0 ? 0 : best + 1;
    }

    void add(Building* b, const std::string& squadId, const std::string& preset,
        const std::vector<int>& counts, const std::string& chosenFaction, int designation,
        const std::string& aiPackage)
    {
        ponlog::event(describe("add_before", b));
        GameData* squad = ou->gamedata.getData(squadId, SQUAD_TEMPLATE);
        bool isPublic = publicByDefault(squadId);  // the squad's "public day"
        Faction* faction = buildingFaction(squad, chosenFaction);
        bool havePreset = !preset.empty();
        ponlog::event(LogLine("add").s("squad_id", squadId)
            .s("squad", squad ? squad->name : "").s("faction", factionName(faction))
            .s("preset_name", preset).i("designation", designation).b("public", isPublic)
            .i("slots_set", static_cast<long>(std::count_if(counts.begin(), counts.end(), isSet))));
        if (!faction || !squad)
        {
            ponlog::always(LogLine("add_failed").s("why", !faction ? "no faction" : "no squad"));
            return;
        }

        // the player stops owning it
        Faction* player = playerFaction();
        hand h(b);
        bool disowned = player && squads::own(player->factionOwnerships, h, false);

        // a preset replaces the furniture (the player's things in it fall on
        // the floor); NONE keeps what the player built
        if (havePreset)
        {
            int furnitureFound = 0, emptied = 0;
            int furnitureDestroyed = clearFurniture(b, furnitureFound, false, emptied);
            ponlog::event(LogLine("add_cleared").i("furniture_found", furnitureFound)
                .i("furniture_destroyed", furnitureDestroyed));
        }

        // setupLevelData resets the interior whatever layout it is given
        // (run 17: NONE took the player's 6 pieces of furniture), so with NONE
        // only its other parts: the faction, the resident template, and the
        // squad's "building name"
        bool setup;
        if (havePreset)
        {
            std::string interior = preset;
            std::string exterior;
            setup = sehSetupLevelData(b, faction, squad, &interior, &exterior);
        }
        else
        {
            setup = sehSetFaction(b, faction);
            b->residentSquadTemplate = squad;
            std::string name = sval(squad, "building name");
            if (!name.empty())
                b->setName(name);
        }
        BuildingDesignation role = static_cast<BuildingDesignation>(designation);
        bool designated = sehDesignate(b, role, isPublic);
        ponlog::event(describe("add_setup", b).b("disowned", disowned).b("setup_ok", setup)
            .b("designate_ok", designated));

        bool populated = populateCounted(b, squad, counts);
        // populating may set its own (from the squad); the choice wins
        sehDesignate(b, role, isPublic);
        sehNotify(b);
        ponlog::event(describe("add_populated", b).b("populate_ok", populated));
        // the chosen AI package, on the (unloaded) resident squad; kept by
        // the save, and given again when its characters are made (reapplyAI)
        if (!aiPackage.empty())
        {
            Platoon* rp = residents(b);
            if (rp)
                ai::apply(rp, aiPackage);
            else
                ponlog::always(LogLine("add_ai_failed").s("why", "no resident squad")
                    .s("package", aiPackage));
        }
        if (havePreset)
            ownLayoutItems(b, "add");
        claimFurniture(b, b->getFaction(), "add");

        if (!isOurs(b))
            s_ours.push_back(h);
        watch(b, "add");
    }

    // ---- a preset's furniture, told from the player's own
    //
    // The interior's layout name stays after an evict (nothing clears it, and
    // the save keeps it), so it does not tell whether the furniture is the
    // preset's: a preset add, evict, NONE add, evict took the player's own
    // furniture (REVIEW.md #3). A piece is the preset's if the preset (its
    // INSTANCE_COLLECTION, instances relative to the building) has that type
    // within PRESET_TOLERANCE of the piece's position in the building's frame.

    const float PRESET_TOLERANCE = 1.0f;

    GameData* presetData(Building* b, const std::string& name)
    {
        GameDataContainer* store = layoutStore();
        if (!store || name.empty())
            return NULL;
        std::vector<Preset> presets;
        listPresets(b, presets);
        for (size_t i = 0; i < presets.size(); ++i)
            if (presets[i].name == name)
                return store->getData(presets[i].id);
        return NULL;
    }

    // distance to the nearest instance of the piece's type (-1: none)
    float presetDistance(GameData* preset, Building* b, RootObject* piece)
    {
        if (!preset || !piece->data)
            return -1.0f;
        Ogre::Vector3 local = b->getOrientation().Inverse()
            * (piece->getPosition() - b->getPosition());
        float nearest = -1.0f;
        typedef std::map<std::string, GameData::ObjectInstance, std::less<std::string>,
            Ogre::STLAllocator<std::pair<const std::string, GameData::ObjectInstance>,
            Ogre::GeneralAllocPolicy> > Instances;
        const Instances& all = preset->instances;
        for (Instances::const_iterator it = all.begin(); it != all.end(); ++it)
        {
            if (it->second.refID != piece->data->stringID)
                continue;
            float d = it->second.pos.distance(local);
            if (nearest < 0.0f || d < nearest)
                nearest = d;
        }
        return nearest;
    }

    // destroys the preset's pieces (and what is in them); the rest stays
    int clearPresetFurniture(Building* b, const std::string& layout, int& found, int& emptied,
        int& kept)
    {
        found = emptied = kept = 0;
        GameData* preset = presetData(b, layout);
        lektor<Building*> all;
        b->findAllFurnitureWithFunction(all, BF_ANY);
        std::vector<hand> matched;
        float worstMatch = 0.0f, nearestMiss = -1.0f;
        for (uint32_t i = 0; i < all.size(); ++i)
        {
            if (!all[i])
                continue;
            ++found;
            float d = presetDistance(preset, b, all[i]);
            if (d >= 0.0f && d <= PRESET_TOLERANCE)
            {
                matched.push_back(hand(all[i]));
                worstMatch = std::max(worstMatch, d);
            }
            else
            {
                ++kept;
                if (d >= 0.0f && (nearestMiss < 0.0f || d < nearestMiss))
                    nearestMiss = d;
            }
        }
        int destroyed = 0;
        for (size_t i = 0; i < matched.size(); ++i)
        {
            Building* f = matched[i].isValid() ? matched[i].getBuilding() : NULL;
            Inventory* inv = f ? f->getInventory() : NULL;
            if (inv && inv->getAllItems().size() > 0 && sehClearInventory(inv))
                ++emptied;
            if (f && sehDestroy(f))
                ++destroyed;
        }
        // worst_match near the tolerance, or nearest_miss just above it: the
        // tolerance (or the frame) is off
        ponlog::event(LogLine("evict_furniture").s("building", b->getName()).s("layout", layout)
            .b("preset_found", preset != NULL)
            .i("preset_objects", preset ? static_cast<long>(preset->instances.size()) : 0)
            .i("found", found).i("matched", static_cast<long>(matched.size())).i("kept", kept)
            .f("worst_match", worstMatch).f("nearest_miss", nearestMiss));
        return destroyed;
    }

    GroupCounts destroyInteriorGroups(Building* b);  // below

    void evict(Building* b)
    {
        ponlog::event(describe("evict_before", b));
        std::string layout = layoutName(b);
        // Every squad homed here (the resident squad and its housemates), of
        // any faction but the player's. One with characters loses them, and
        // the game removes the emptied squad itself (emptySquadCheck ->
        // declareDead -> Faction::updateActivePlatoons). One without (unloaded:
        // populate makes the squads unloaded, and they load later; or not yet
        // made) is destroyed: before, an unloaded resident squad survived
        // evict and would later move into the player's house (log 15:56,
        // evicted 3.5 s after add).
        int squadsFound = 0, destroyed = 0, platoonsDestroyed = 0, peopleFound = 0;
        bool mainFound = false;
        {
            Platoon* main = residents(b);
            Faction* player = playerFaction();
            std::vector<Platoon*> homed;
            const lektor<Faction*>* all =
                ou && ou->factionMgr ? ou->factionMgr->getAllFactions() : NULL;
            for (uint32_t f = 0; all && f < all->size(); ++f)
            {
                Faction* faction = (*all)[f];
                if (!faction || faction == player)
                    continue;
                homed.clear();
                squads::homedAt(faction, b, homed);
                for (size_t i = 0; i < homed.size(); ++i)
                {
                    ++squadsFound;
                    if (homed[i] == main)
                        mainFound = true;
                    std::vector<Character*> people;
                    squads::characters(homed[i], people);
                    peopleFound += static_cast<int>(people.size());
                    for (size_t c = 0; c < people.size(); ++c)
                        if (sehDestroy(people[c]))
                            ++destroyed;
                    if (people.empty() && squads::destroyPlatoon(faction, homed[i]))
                        ++platoonsDestroyed;
                }
            }
        }
        // setResidentSquad(NULL) does nothing (0x552780: if (p) {...})
        bool cleared = sehClearResident(b);
        b->residentSquadTemplate = NULL;

        Faction* player = playerFaction();
        bool given = player && sehSetFaction(b, player);
        hand h(b);
        bool owned = player && squads::own(player->factionOwnerships, h, true);
        sehDesignate(b, BD_NONE, false);
        // Only a preset's furniture is removed (with the merchant's stock): with
        // NONE the furniture is the player's.
        // the preset's furniture goes (with its contents), the player's stays
        int furnitureFound = 0, emptied = 0, furnitureDestroyed = 0, furnitureKept = 0;
        GroupCounts groups = destroyInteriorGroups(b);
        bool layoutCleared = false;
        bool interiorLoaded = sehInteriorLoaded(b);
        if (!layout.empty())
        {
            furnitureDestroyed = clearPresetFurniture(b, layout, furnitureFound, emptied,
                furnitureKept);
            // or the next interior load makes the preset's items again
            layoutCleared = sehClearLayoutName(b);
        }
        // what stays is the player's again
        claimFurniture(b, player, "evict", true);
        // the stock in the player's own counters is the merchant's
        {
            lektor<Building*> counters;
            b->findAllFurnitureWithFunction(counters, BF_SHOP);
            for (uint32_t i = 0; i < counters.size(); ++i)
            {
                Inventory* inv = counters[i] ? counters[i]->getInventory() : NULL;
                if (inv && inv->getAllItems().size() > 0 && sehClearInventory(inv))
                    ++emptied;
            }
        }
        // setupLevelData named it after the preset
        std::string name = b->data ? b->data->name : "";
        if (!name.empty())
            sehRename(b, &name);
        sehNotify(b);
        ponlog::event(describe("evict", b).i("squads_found", squadsFound)
            .b("resident_squad_found", mainFound).i("characters_found", peopleFound)
            .i("destroyed", destroyed).i("platoons_destroyed", platoonsDestroyed)
            .b("cleared", cleared).b("given", given)
            .b("owned", owned).i("furniture_found", furnitureFound)
            .i("furniture_kept", furnitureKept).i("item_groups", groups.found)
            .i("item_groups_destroyed", groups.groupsDestroyed)
            .i("items_destroyed", groups.itemsDestroyed).i("items_kept", groups.kept)
            .b("interior_loaded", interiorLoaded).b("layout_cleared", layoutCleared)
            .s("layout_after", layoutName(b))
            .i("furniture_destroyed", furnitureDestroyed).i("containers_emptied", emptied)
            .s("layout", layout));
        SameBuilding same = { b };
        s_ours.erase(std::remove_if(s_ours.begin(), s_ours.end(), same), s_ours.end());
        watch(b, "evict");
    }

    // The interior's item groups: Building::addAnInternalItem (0x54f880)
    // stamps the group with the house's handle (0x54e9c0) and inserts the
    // group pointer into a boost unordered_set at BuildingInterior+0x128
    // (removeAnInternalItem erases it there). Read as the same type with a
    // pointer element. Copied into a plain array under SEH.
    typedef ogre_unordered_set<RootObject*>::type GroupSet;

    int sehInteriorGroups(Building* b, RootObject** out, int cap, int* size)
    {
        *size = -1;
        __try
        {
            if (!b->myInterior)
                return 0;
            const GroupSet* set = reinterpret_cast<const GroupSet*>(
                reinterpret_cast<const char*>(b->myInterior) + 0x128);
            *size = static_cast<int>(set->size());
            int n = 0;
            for (GroupSet::const_iterator it = set->begin(); it != set->end() && n < cap; ++it)
                out[n++] = *it;
            return n;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
    }

    struct GroupInfo
    {
        int type;
        bool itemValid, itemInInventory;
    };

    bool sehGroupInfo(RootObject* g, GroupInfo* info)
    {
        __try
        {
            info->type = static_cast<int>(g->getDataType());
            const hand* item = reinterpret_cast<const hand*>(
                reinterpret_cast<const char*>(g) + 0x140);
            Item* it = item->isValid() ? item->getItem() : NULL;
            info->itemValid = it != NULL;
            info->itemInInventory = it && it->isInInventory;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // Evict: every item group of the house and its item, whether or not the
    // interior is loaded. A visited interior's groups and items are saved
    // objects that join the world only when the interior loads (the
    // nearby-object search misses them), but the groups are in the interior's
    // set from zone load (run 18:03, interior not loaded: 19 of 19, items
    // valid). Item groups come only from layouts, so in a resident house they
    // are the preset's: the player's own items have none. An item in an
    // inventory (taken) stays, and its group with it (destroying a group may
    // take its item).
    GroupCounts destroyInteriorGroups(Building* b)
    {
        GroupCounts c = { 0, 0, 0, 0 };
        RootObject* found[512];
        int size = -1;
        int n = sehInteriorGroups(b, found, 512, &size);
        // hands first: destroying a group takes it out of the set
        std::vector<hand> groups;
        for (int i = 0; i < n; ++i)
            if (found[i])
                groups.push_back(hand(found[i]));
        c.found = static_cast<int>(groups.size());
        for (size_t i = 0; i < groups.size(); ++i)
        {
            RootObject* g = groups[i].isValid() ? groups[i].getRootObject() : NULL;
            GroupInfo info;
            if (!g || !sehGroupInfo(g, &info) || info.type != ITEM_PLACEMENT_GROUP)
                continue;
            if (info.itemInInventory)
            {
                ++c.kept;
                continue;
            }
            if (info.itemValid)
            {
                const hand* itemHand = reinterpret_cast<const hand*>(
                    reinterpret_cast<const char*>(g) + 0x140);
                Item* item = itemHand->isValid() ? itemHand->getItem() : NULL;
                if (item && sehDestroy(item))
                    ++c.itemsDestroyed;
            }
            g = groups[i].isValid() ? groups[i].getRootObject() : NULL;
            if (g && sehDestroy(g))
                ++c.groupsDestroyed;
        }
        return c;
    }

    void install()
    {
        installHook("RootObjectFactory::createBuilding", &RootObjectFactory::createBuilding,
            createBuilding_hook, &createBuilding_orig);
        installHook("RootObjectFactory::createRandomSquad",
            &RootObjectFactory::createRandomSquad, createRandomSquad_hook,
            &createRandomSquad_orig);
        squads::installHomeTown();
        squads::installIntruder();
        work::install();
    }

    Faction* residentHomeTownFaction(Building* home, TownBase* t)
    {
        if (!home || !t || home->getTown() != t || !home->residentSquadTemplate)
            return NULL;
        return playerTownFaction(t);
    }

    Faction* playerTownFaction(TownBase* t)
    {
        Faction* f = t ? t->getFaction() : NULL;
        return f && f->isPlayer ? f : NULL;
    }

    void rememberCarried(float x, float y, float z, const std::vector<CarriedSquad>& squads)
    {
        Carried c;
        c.pos = Ogre::Vector3(x, y, z);
        c.squads = squads;
        s_carried.push_back(c);
    }

    void setImported(bool imported)
    {
        if (imported != s_imported)
            ponlog::always(LogLine("imported").b("on", imported));
        s_imported = imported;
        s_refills.clear();
        s_carried.clear();
    }

    void frame()
    {
        refillImported();
        DWORD now = GetTickCount();
        for (size_t i = 0; i < s_watches.size();)
        {
            Watch& w = s_watches[i];
            if (w.next >= WATCHES)
            {
                s_watches.erase(s_watches.begin() + i);
                continue;
            }
            if (now - w.start >= WATCH_MS[w.next])
            {
                Building* b = w.building.isValid() ? w.building.getBuilding() : NULL;
                if (b)
                {
                    ponlog::event(describe("watch", b).s("after", w.why)
                        .i("ms", WATCH_MS[w.next]));
                    if (w.why == "add" && WATCH_MS[w.next] == 10000 && b->isThePlayer() == false)
                    {
                        ownLayoutItems(b, "add_10s");
                        claimFurniture(b, b->getFaction(), "add_10s");
                    }
                }
                else
                    ponlog::event(LogLine("watch").s("after", w.why)
                        .i("ms", WATCH_MS[w.next]).b("gone", true));
                ++w.next;
            }
            ++i;
        }
    }

    // ---- for the test mode

    Probe probe(Building* b)
    {
        Probe r = Probe();
        if (!b)
            return r;
        r.valid = true;
        r.name = b->getName();
        r.dataId = b->data ? b->data->stringID : "";
        r.faction = factionName(b->getFaction());
        r.residentsTemplate = b->residentSquadTemplate ? b->residentSquadTemplate->stringID : "";
        r.layout = layoutName(b);
        r.playerOwned = b->isThePlayer();
        r.gate = sehIsGate(b);
        r.residentBuilding = residentBuilding(b);
        r.inPlayerTown = inPlayerTown(b);
        r.offerAdd = offerAdd(b);
        r.offerEvict = offerEvict(b);
        r.offerAiEdit = offerAiEdit(b);
        Platoon* p = residents(b);
        r.residents = p != NULL;
        if (p)
        {
            squads::Info info = squads::info(p);
            r.residentsActive = info.active;
            r.residentCount = info.active ? info.size : 0;
            r.replacementAI = squads::replacementAI(p);
            r.currentPackage = squads::currentPackage(p);
            TownBase* home = squads::homeTown(p);
            r.homeTownSet = home != NULL;
            r.homeTownIsTown = home != NULL && home == b->getTown();
        }
        r.furniture = furnitureCount(b, BF_ANY);
        {
            lektor<Building*> all;
            b->findAllFurnitureWithFunction(all, BF_ANY);
            for (uint32_t i = 0; i < all.size(); ++i)
            {
                if (!all[i] || all[i]->getFaction() == b->getFaction())
                    continue;
                ++r.furnitureForeign;
                if (all[i]->isThePlayer())
                    ++r.furniturePlayer;
            }
        }
        r.shopCounters = furnitureCount(b, BF_SHOP);
        RootObject* found[512];
        int size = -1;
        int n = sehInteriorGroups(b, found, 512, &size);
        for (int i = 0; i < n; ++i)
        {
            GroupInfo info;
            if (found[i] && sehGroupInfo(found[i], &info) && info.type == ITEM_PLACEMENT_GROUP)
                ++r.itemGroups;
        }
        r.designation = b->getBuildingDesignation();
        return r;
    }

    Building* findBuilding(const std::string& dataId, float x, float y, float z, float radius)
    {
        if (!ou)
            return NULL;
        lektor<RootObject*> found;
        Ogre::Vector3 at(x, y, z);
        ou->getObjectsWithinSphere(found, at, radius, BUILDING, 2000, NULL);
        Building* best = NULL;
        float bestDistance = 0.0f;
        for (uint32_t i = 0; i < found.size(); ++i)
        {
            if (!found[i])
                continue;
            hand h(found[i]);
            Building* b = h.isValid() ? h.getBuilding() : NULL;
            if (!b || b->isFurnitureOrDoor() || !b->data || b->data->stringID != dataId)
                continue;
            Ogre::Vector3 p = b->getPosition();
            float dx = p.x - x, dz = p.z - z;
            float d = dx * dx + dz * dz;
            if (!best || d < bestDistance)
            {
                best = b;
                bestDistance = d;
            }
        }
        return best;
    }

    int designationFor(const std::string& squadId)
    {
        GameData* d = ou ? ou->gamedata.getData(squadId, SQUAD_TEMPLATE) : NULL;
        return d ? squadDesignation(d) : BD_NONE;
    }
}
