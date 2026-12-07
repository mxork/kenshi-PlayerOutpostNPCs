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

#include "Hook.h"
#include "Log.h"
#include "Settings.h"
#include "Squads.h"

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

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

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

    bool sehSetResident(Building* b, Platoon* p)
    {
        __try
        {
            b->setResidentSquad(p);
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

    // every loose item near a building: where it is and why it is (not) one
    // of the house's preset items (run 14: some stayed after evict)
    void logNearbyItems(Building* b, const char* when)
    {
        lektor<RootObject*> found;
        Sphere s = itemSphere(b);
        Ogre::Aabb box;
        bool haveBox = sehAabb(b, box);
        ponlog::event(LogLine("item_sphere").s("when", when).s("building", b->getName())
            .f("radius", s.radius).b("local", s.local).b("box", haveBox)
            .f("box_half", haveBox ? box.mHalfSize.length() : 0.0f)
            .f("box_offset", haveBox ? box.mCenter.distance(b->getPosition()) : 0.0f));
        // twice the radius: what the search would miss shows up here
        ou->getObjectsWithinSphere(found, s.centre, s.radius * 2, ITEM, 2000, NULL);
        Ogre::Vector3 at = s.centre;
        int logged = 0;
        for (uint32_t i = 0; i < found.size() && logged < 60; ++i)
        {
            RootObject* o = found[i];
            if (!o || o->getDataType() != ITEM)
                continue;
            Item* item = static_cast<Item*>(o);
            if (item->isInInventory)
                continue;
            const hand& in = o->isIndoors();
            Building* inside = in.isValid() ? in.getBuilding() : NULL;
            ++logged;
            ponlog::event(LogLine("loose_item").s("when", when).s("item", o->getName())
                .f("distance", o->getPosition().distance(at))
                .s("indoors", inside ? inside->getName() : "")
                .b("in_house", inside == b)
                .b("in_house_furniture", inside && inside->furnitureParentBuilding() == b)
                .b("group", item->itemGroup != NULL)
                .b("owner", item->properOwner.isValid()));
        }
    }

    // the preset items owned by the house's resident squad (strict: an item
    // the player dropped, or one with no owner, stays). Taken before the
    // residents go, while the owner can still be compared.
    void shopItems(Building* b, std::vector<hand>& out, int& seen, int& unowned)
    {
        std::vector<hand> items;
        layoutItems(b, items, seen);
        out.clear();
        unowned = 0;
        const hand& owner = Item::findProperOwner(b);
        RootObjectBase* ownerObj = owner.isValid() ? owner.getRootObjectBase() : NULL;
        for (size_t i = 0; i < items.size(); ++i)
        {
            Item* item = items[i].isValid() ? static_cast<Item*>(items[i].getRootObject()) : NULL;
            if (!item)
                continue;
            RootObjectBase* by = item->properOwner.isValid()
                ? item->properOwner.getRootObjectBase() : NULL;
            if (ownerObj && by == ownerObj)
                out.push_back(items[i]);
            else
                ++unowned;
        }
    }

    int destroyItems(const std::vector<hand>& items)
    {
        int destroyed = 0;
        for (size_t i = 0; i < items.size(); ++i)
        {
            RootObject* o = items[i].isValid() ? items[i].getRootObject() : NULL;
            if (o && sehDestroy(o))
                ++destroyed;
        }
        return destroyed;
    }

    Platoon* residents(Building* b)
    {
        return b->residentSquad.isValid() ? b->residentSquad.getPlatoon() : NULL;
    }

    std::vector<Character*> residentCharacters(Building* b)
    {
        std::vector<Character*> out;
        squads::characters(residents(b), out);
        return out;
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

    typedef Platoon* (*CreateRandomSquad)(RootObjectFactory*, Faction*, Ogre::Vector3, TownBase*,
        int, Building*, GameData*, RootObjectContainer*, AreaBiomeGroup*, Platoon*, bool,
        const hand&, TownBase*, float, SquadType, bool);
    CreateRandomSquad createRandomSquad_orig;

    Platoon* createRandomSquad_hook(RootObjectFactory* self, Faction* faction,
        Ogre::Vector3 position, TownBase* homeTown, int maxnum, Building* home, GameData* squad,
        RootObjectContainer* owner, AreaBiomeGroup* area, Platoon* active, bool permanent,
        const hand& target, TownBase* targetTown, float sizeMultiplier, SquadType type,
        bool refresh)
    {
        const Forced* forced = forcedFor(home, squad);
        if (!forced)
            return createRandomSquad_orig(self, faction, position, homeTown, maxnum, home, squad,
                owner, area, active, permanent, target, targetTown, sizeMultiplier, type, refresh);
        SavedTemplate saved;
        applyCounts(squad, forced->counts, saved);
        Platoon* p = createRandomSquad_orig(self, faction, position, homeTown, maxnum, home, squad,
            owner, area, active, permanent, target, targetTown, sizeMultiplier, type, refresh);
        // The platoon's own copy of the template (not the gamedata record):
        // the package swap stays, in case the AI reads its packages again
        // later (run 13: trespassing with the swap undone after the call).
        restoreCounts(squad, saved);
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
        const char* lists[] = { "residents", "bar squads" };
        for (uint32_t i = 0; i < towns.size(); ++i)
        {
            GameData* town = towns[i];
            const Ogre::vector<GameDataReference>::type* owner =
                town ? town->getReferenceListIfExists("faction") : NULL;
            if (!owner || owner->empty())
                continue;
            const std::string& faction = (*owner)[0].sid;
            for (int l = 0; l < 2; ++l)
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
        ponlog::event(LogLine("placements").i("towns", towns.size())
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

    bool isOurs(Building* b)
    {
        for (size_t i = 0; i < s_ours.size(); ++i)
            if (s_ours[i].isValid() && s_ours[i].getBuilding() == b)
                return true;
        return false;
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
    // is given back to its saved owner.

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

    void restoreSavedOwner(Building* b, GameSaveState* saveState)
    {
        GameData* state = sehBuildingState(saveState);
        if (!state || sval(state, "residents template").empty() || !b->isThePlayer())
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
        ponlog::event(LogLine("load_owner").s("building", b->getName())
            .s("saved_owner", factionName(owner)).b("disowned", disowned).b("set_ok", set)
            .b("player_after", b->isThePlayer()));
        if (!isOurs(b))
            s_ours.push_back(h);
        // furniture loaded before the house got its owner back
        claimFurniture(b, owner, "load");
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
            restoreSavedOwner(b, saveState);
        // furniture made after its house (reload, a preset): the house's faction
        createdFurniture(b, furnitureOf, isIndoorsOf, saveState);
        return b;
    }
}

namespace merchant
{
    // Game functions only: in the second run a player's house was refused
    // when the imADoor and isAnInteriorObject members were also checked.
    bool offerAdd(Building* b)
    {
        return b && b->isThePlayer() && !b->isFurnitureOrDoor();
    }

    bool offerEvict(Building* b)
    {
        if (!b || b->isThePlayer() || b->isFurnitureOrDoor())
            return false;
        if (isOurs(b))
            return true;
        // after a reload: a resident building in a town the player owns
        TownBase* town = b->getTown();
        return b->residentSquadTemplate && town && town->getFaction() == playerFaction();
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
            .b("offer_add", add).b("offer_evict", evict));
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
    // Any squad template with a leader that a town of the faction places
    // ("residents", "bar squads"), or whose own faction is the faction and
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
        const Ogre::vector<GameDataReference>::type* leader =
            d ? d->getReferenceListIfExists("leader") : NULL;
        if (!leader || leader->empty())
            return false;
        if (placedBy(d->stringID, faction))
            return true;
        Faction* own = ownFaction(d);
        return own && factionId(own) == faction && squadDesignation(d) != BD_NONE;
    }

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
            const Ogre::vector<GameDataReference>::type* leader =
                d ? d->getReferenceListIfExists("leader") : NULL;
            if (!leader || leader->empty())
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

    // As the game's factions screen (FactionsScreen::update, 0x498ed0), less
    // its "known to the player" test: not "not real", not the generation
    // template; and not the player's; and with a squad to offer.
    void factionOptions(bool showAllied, bool showNeutral, bool showHostile,
        std::vector<Option>& out, int& chosen)
    {
        out.clear();
        chosen = -1;
        if (!ou || !ou->factionMgr)
            return;
        Faction* player = playerFaction();
        const lektor<Faction*>* all = ou->factionMgr->getAllFactions();
        std::set<std::string> merchants = factionsWithSquads();
        int hostileHidden = 0, neutralHidden = 0, alliedHidden = 0, unreal = 0, noMerchants = 0;
        std::string odd;
        for (uint32_t i = 0; all && i < all->size(); ++i)
        {
            Faction* f = (*all)[i];
            if (!f || !f->data || f->isThePlayer())
                continue;
            if (f->notARealFaction || f->data->stringID == "GENERATION_TEMPLATE_FACTION")
            {
                ++unreal;
                continue;
            }
            if (!merchants.count(f->data->stringID))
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
        for (size_t i = 0; i < out.size(); ++i)
            if (out[i].id == g_settings.faction)
                chosen = static_cast<int>(i);
        if (chosen < 0 && !out.empty())
            chosen = 0;
        ponlog::event(LogLine("faction_options").i("count", static_cast<long>(out.size()))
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
        int count[12] = { 0 };
        lektor<GameData*> all;
        ou->gamedata.getDataOfType(all, SQUAD_TEMPLATE);
        for (uint32_t i = 0; i < all.size(); ++i)
        {
            GameData* d = all[i];
            if (!eligible(d, faction))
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
        lektor<GameData*> all;
        ou->gamedata.getDataOfType(all, SQUAD_TEMPLATE);
        for (uint32_t i = 0; i < all.size(); ++i)
        {
            GameData* d = all[i];
            if (!eligible(d, faction) || squadDesignation(d) != designation)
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
        ponlog::event(LogLine("squad_options").s("faction", faction).i("designation", designation)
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
        const std::vector<int>& counts, const std::string& chosenFaction, int designation)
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
        // populating may set its own (from the squad); the choice wins
        sehDesignate(b, role, isPublic);
        sehNotify(b);
        ponlog::event(describe("add_populated", b).b("populate_ok", populated));
        if (havePreset)
            ownLayoutItems(b, "add");
        claimFurniture(b, b->getFaction(), "add");

        if (!isOurs(b))
            s_ours.push_back(h);
        watch(b, "add");
    }

    void evict(Building* b)
    {
        ponlog::event(describe("evict_before", b));
        // a preset's items owned by the shop squad, found while it exists
        std::string layout = layoutName(b);
        std::vector<hand> items;
        int itemsSeen = 0, itemsNotShops = 0;
        if (!layout.empty())
        {
            logNearbyItems(b, "evict_before");
            shopItems(b, items, itemsSeen, itemsNotShops);
        }
        std::vector<Character*> people = residentCharacters(b);
        int destroyed = 0;
        for (size_t i = 0; i < people.size(); ++i)
            if (sehDestroy(people[i]))
                ++destroyed;
        // housemates: other squads with this home (any faction)
        int matesFound = 0, matesDestroyed = 0;
        {
            Platoon* main = residents(b);
            std::vector<Platoon*> homed;
            const lektor<Faction*>* all =
                ou && ou->factionMgr ? ou->factionMgr->getAllFactions() : NULL;
            for (uint32_t f = 0; all && f < all->size(); ++f)
            {
                homed.clear();
                squads::homedAt((*all)[f], b, homed);
                for (size_t i = 0; i < homed.size(); ++i)
                {
                    if (homed[i] == main)
                        continue;
                    ++matesFound;
                    std::vector<Character*> mates;
                    squads::characters(homed[i], mates);
                    for (size_t c = 0; c < mates.size(); ++c)
                        if (sehDestroy(mates[c]))
                            ++destroyed;
                    // an unloaded one has no characters: the platoon goes
                    if (!squads::isActive(homed[i])
                        && squads::destroyPlatoon((*all)[f], homed[i]))
                        ++matesDestroyed;
                }
            }
        }
        bool cleared = sehSetResident(b, NULL);
        b->residentSquadTemplate = NULL;

        Faction* player = playerFaction();
        bool given = player && sehSetFaction(b, player);
        hand h(b);
        bool owned = player && squads::own(player->factionOwnerships, h, true);
        sehDesignate(b, BD_NONE, false);
        // Only a preset's furniture is removed (with the merchant's stock): with
        // NONE the furniture is the player's.
        int furnitureFound = 0, emptied = 0, furnitureDestroyed = 0;
        int itemsDestroyed = 0;
        if (!layout.empty())
        {
            itemsDestroyed = destroyItems(items);
            furnitureDestroyed = clearFurniture(b, furnitureFound, true, emptied);
        }
        else
        {
            // the player's furniture is the player's again
            claimFurniture(b, player, "evict", true);
            // the stock in the player's own counters is the merchant's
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
        ponlog::event(describe("evict", b).i("residents_found", static_cast<long>(people.size()))
            .i("destroyed", destroyed).i("housemate_squads", matesFound).i("housemate_platoons_destroyed", matesDestroyed).b("cleared", cleared).b("given", given)
            .b("owned", owned).i("furniture_found", furnitureFound)
            .i("furniture_destroyed", furnitureDestroyed).i("containers_emptied", emptied)
            .s("layout", layout).i("items_indoors", itemsSeen)
            .i("items_destroyed", itemsDestroyed).i("items_not_shops", itemsNotShops));
        s_ours.erase(std::remove(s_ours.begin(), s_ours.end(), h), s_ours.end());
        watch(b, "evict");
    }

    void install()
    {
        installHook("RootObjectFactory::createBuilding", &RootObjectFactory::createBuilding,
            createBuilding_hook, &createBuilding_orig);
        installHook("RootObjectFactory::createRandomSquad",
            &RootObjectFactory::createRandomSquad, createRandomSquad_hook,
            &createRandomSquad_orig);
    }

    void frame()
    {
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
}
