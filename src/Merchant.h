// Putting a merchant into a player building and taking them out again.
// Main thread only.
#pragma once

#include <string>
#include <vector>

class Building;
class Faction;
class TownBase;
class GameData;

namespace merchant
{
    // The home-town hook (Squads.cpp): t's faction when a non-player squad
    // homed in this building may have t, a player town, as its home town
    // (the building is in t and has residents); NULL otherwise.
    Faction* residentHomeTownFaction(Building* home, TownBase* t);
    // t's faction if it is the player's, else NULL
    Faction* playerTownFaction(TownBase* t);

    // what the buttons offer for this building
    bool offerAdd(Building* b);
    bool offerEvict(Building* b);
    // the Resident AI line: a resident building with its resident squad
    bool offerAiEdit(Building* b);

    // the "Transfer ownership" line: the player's building in a player town
    bool offerTransfer(Building* b);
    // the "Return ownership" line: an NPC faction's building in a player
    // town that Evict does not apply to (no residents template)
    bool offerReturn(Building* b);
    // gives the building (and its furniture) to the faction (an NPC one for
    // an offerTransfer building, the player's for an offerReturn one)
    bool transfer(Building* b, const std::string& factionId);
    bool returnToPlayer(Building* b);
    // its owner's name
    std::string ownerName(Building* b);

    // given to a merchant this session
    bool converted(Building* b);

    // a choice in the picker: id (squad template ID or preset name; "" for
    // NONE) and what is shown
    struct Option
    {
        std::string id;
        std::string label;
    };
    // which factions factionOptions lists
    struct FactionFilter
    {
        bool allied, neutral, hostile;  // by relation to the player
        // also those the game's factions screen leaves out ("not real", the
        // generation template) and, with needSquads, those with no squads
        bool unlisted;
        bool needSquads;  // only factions with a squad to offer
        bool player;      // the player's faction first ("<name> (you)")
        FactionFilter() : allied(true), neutral(true), hostile(false), unlisted(false),
            needSquads(true), player(false) {}
    };
    // the faction's relation to the player as the picker's toggles sort it:
    // -1 hostile (at war), 1 allied, 0 neutral (also for an unknown ID)
    int relationToPlayer(const std::string& factionId);
    // factions by name, never the player's unless filter.player
    void factionOptions(const FactionFilter& filter, std::vector<Option>& out, int& chosen);
    // building roles (BuildingDesignation, id = the number) with squads for
    // this faction, Shop first; label "Shop (12)". A faction with no squads
    // (an unlisted one) gets its own squads of any role and every squad
    // without a faction.
    void designationOptions(const std::string& faction, std::vector<Option>& out, int& chosen);
    // squad templates of that role for the faction: placed by its towns, or
    // its own with a role; by name; chosen = the default
    void squadOptions(const std::string& faction, int designation, std::vector<Option>& out,
        int& chosen);
    // the squad's "public day" (true if it has none)
    bool publicByDefault(const std::string& squadId);
    // "NONE" first, then the building's interior presets; chosen = default
    void presetOptions(Building* b, std::vector<Option>& out, int& chosen);

    // how many towns of the faction place the squad in a building with this
    // interior (the squad's own "layout interior"; 0 for any other)
    int combinationCount(const std::string& faction, const std::string& squadId,
        const std::string& preset);
    // the squad's own "layout interior" among presets (index), or -1
    int compatiblePreset(const std::string& squadId, const std::vector<Option>& presets);
    // what a squad is made of: the leader (text, "" if none: then one of the
    // members leads), then one slot per random
    // characters / "squad" / "squad2" / "animals" entry, with the template's
    // range (slots in the order createRandomSquad uses)
    struct Slot
    {
        std::string role;   // "Random", "Squad 1", "Animal 1", ...
        std::string label;  // the character type
        std::string id;     // its record's string ID ("" for random characters)
        int low;
        int high;
        bool member;        // one of the squad's own characters (not housemates)
    };
    void squadSlots(const std::string& squadId, std::string& leader, std::vector<Slot>& out);
    // the template's "regenerates": dead members are remade later, from the
    // template's own counts, so the sizes chosen in the picker do not last
    bool squadRegenerates(const std::string& squadId);

    // preset "" keeps the furniture; counts: per slot, -1 = as the template
    // decides; faction: the chosen one, for squads without their own;
    // designation: a BuildingDesignation; public as the squad's "public day";
    // aiPackage: an AI_PACKAGE ID for the resident squad ("" = its template's)
    void add(Building* b, const std::string& squadId, const std::string& preset,
        const std::vector<int>& counts, const std::string& faction, int designation,
        const std::string& aiPackage);
    void evict(Building* b);

    // logs the selected building once each time the selection changes
    void selected(Building* b);

    // hooks RootObjectFactory::createBuilding (keeps merchant owners on load)
    // and createRandomSquad (applies the chosen counts)
    void install();

    // follow-up snapshots of buildings acted on; refills resident houses
    // after an import
    void frame();

    // the world was made by Kenshi's Import (Import.cpp; a normal load
    // clears it): resident houses loaded from then on get new residents
    // if none live there (Import never carries their squads). Either way
    // forgets the last import's squads.
    void setImported(bool imported);

    // an old resident squad of a carried house, from the imported save
    struct CarriedSquad
    {
        std::string squad;      // its template's string ID
        std::string aiPackage;  // its replacementAI ("" = the template's)
        int charCount;
        // each member's character template, from its platoon file (empty
        // if the squad was never activated: then only charCount is known)
        std::vector<std::string> members;
        CarriedSquad() : charCount(0) {}
    };
    // the squads homed in the carried house at that position (world)
    void rememberCarried(float x, float y, float z, const std::vector<CarriedSquad>& squads);

    // ---- for the test mode (src/Test.cpp)
    struct Probe
    {
        bool valid;
        std::string name, dataId, faction, residentsTemplate, layout;
        std::string replacementAI, currentPackage;
        bool playerOwned, gate, residentBuilding, inPlayerTown;
        bool offerAdd, offerEvict, offerAiEdit;
        bool residents, residentsActive;
        bool homeTownIsTown;   // the resident squad's home town is the building's town
        bool homeTownSet;      // the resident squad has a home town
        int residentCount, furniture, shopCounters, itemGroups, designation;
        // furniture pieces not of the building's own faction; of those, the player's
        int furnitureForeign, furniturePlayer;
        // VC++ 2010 leaves these unset for Probe() (non-POD struct)
        Probe() : valid(false), playerOwned(false), gate(false), residentBuilding(false),
            inPlayerTown(false), offerAdd(false), offerEvict(false), offerAiEdit(false),
            residents(false), residentsActive(false), homeTownIsTown(false),
            homeTownSet(false), residentCount(0), furniture(0),
            shopCounters(0), itemGroups(0), designation(0), furnitureForeign(0),
            furniturePlayer(0) {}
    };
    Probe probe(Building* b);
    // a top-level building (not furniture or a door) of this data type within
    // radius of the point, nearest in the horizontal plane
    Building* findBuilding(const std::string& dataId, float x, float y, float z, float radius);
    // the role the picker would give this squad (its BuildingDesignation)
    int designationFor(const std::string& squadId);
    // the object factory has nothing queued
    bool factoryIdle();
    // the template makes someone: a leader, or a member slot that can (picker rule)
    bool makesSomeone(GameData* squad);
    // someone who is not an animal (visitor squads)
    bool makesPerson(GameData* squad);
}
