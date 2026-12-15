// Platoon and Ownerships calls, kept apart: KenshiLib's Platoon.h and
// Building/Building.h both define BuildingDesignation, so no file includes both.
#pragma once

#include <string>
#include <vector>

class Building;
class GameData;
class Character;
class Faction;
class Ownerships;
class Platoon;
class TownBase;
class hand;

namespace squads
{
    struct Info
    {
        bool active;   // loaded, with characters
        int size;
        bool trader;   // ActivePlatoon::getIsTrader
        bool vendor;   // has a vendor list
    };

    Info info(Platoon* p);
    // the active squad's characters, in the order they were made
    void characters(Platoon* p, std::vector<Character*>& out);
    // its characters that are not dead (0 for a squad not loaded)
    int living(Platoon* p);
    Character* leader(Platoon* p);
    // a faction's platoons (active and unloaded) whose home is this building
    // (compared as objects: two hands to one building need not compare equal)
    void homedAt(Faction* f, Building* home, std::vector<Platoon*>& out);
    // Faction::destroyPlatoon; false on a fault
    bool destroyPlatoon(Faction* f, Platoon* p);
    bool isActive(Platoon* p);

    // ---- home towns. The game refuses a player town as the home town of a
    // non-player squad (Ownerships::setHomeTown 0x7ebd30); a resident squad
    // without one is destroyed when it unloads (reCheckPersistenceOnUnload).
    // The hook lets residents of a resident building in a player town have
    // that town (merchant::residentHomeTownFaction). Residents saved without
    // one get it through the same hook when the game makes them live
    // (createRandomSquad 0x583917, processSysMessages 0x7b5e65).
    // Also forced: while an AllowHomeTown for the town is alive (a spawn
    // spawns; squads made live with it as home town, createRandomSquad from
    // ActivePlatoon::setupCheck), and the saved home town at load
    // (Ownerships::load), which only this hook can have given.
    void installHomeTown();
    struct AllowHomeTown
    {
        explicit AllowHomeTown(TownBase* t);  // ignored unless a player town
        ~AllowHomeTown();
    private:
        TownBase* previous;
    };
    TownBase* homeTown(Platoon* p);
    // a character's squad's home town (NULL without a squad); no SEH
    TownBase* homeTownOf(Character* c);

    // runs the game's unload persistence check (Platoon vtable +0xE8,
    // Platoon::reCheckPersistenceOnUnload 0x9a6860) on an active squad and
    // reports whether it stayed persistent; puts the flag back if it did not
    bool keptOnUnload(Platoon* p, bool* wasPersistent);

    // ---- town visitors (bar squads)

    struct Found
    {
        Faction* faction;  // the faction list it is in
        Platoon* platoon;
    };
    // every faction's platoons (active and unloaded) with these stringIDs
    void byIds(const std::vector<std::string>& ids, std::vector<Found>& out);
    // gone: an active squad's characters destroyed (the game then drops the
    // empty squad), an unloaded one Faction::destroyPlatoon'd. False on a fault
    bool removeSquad(const Found& f);
    // a platoon's home and template, for the log
    struct VisitorView
    {
        bool read;
        TownBase* homeTown;
        bool homeBuilding;
        void* homeObject;  // the home building's RootObject (Building*), if any
        std::string platoonId;
        std::string templateId;
        GameData* templateData;
        int squadType;
    };
    VisitorView viewVisitor(Platoon* p);
    // every faction's platoons made from this template (diagnostics)
    void withTemplate(const std::string& templateId, std::vector<Found>& out);
    // adds or removes an object from what the owner owns; false on a fault
    bool own(Ownerships* owner, const hand& what, bool add);

    // ---- the squad's AI (its Blackboard, Platoon+0xF8; called by RVA, our
    // KenshiLib has no Blackboard header). The save keeps one package per
    // squad: "replacementAI" (Blackboard+0x58); empty = the template's.

    // the chosen package's string ID, "" when the squad runs its template's
    std::string replacementAI(Platoon* p);
    // the package running now (string ID), "" if none
    std::string currentPackage(Platoon* p);
    // Blackboard::replaceAIPackage: only this package, kept by the save
    bool replaceAI(Platoon* p, GameData* package);
    // back to the template's packages, as a load with no replacementAI does
    // (clear replacementAI, clearAllPackages, addPackages(template)); then
    // activates the package with this string ID, if the squad has it
    bool resetAI(Platoon* p, const std::string& activate);
    // the template addPackages reads (Blackboard+0x100 if set, else the
    // platoon's own, Platoon+0x108; as createRandomSquad does)
    GameData* aiTemplate(Platoon* p);

    // ---- intruders. Hook on SensoryData::isIntruder_Base 0x851370: false
    // when the observer's home town is a player town and the character is of
    // the player's faction or has a player town as home town, so residents
    // and visitors never call the player's people intruders in the player's
    // town (with "Open to public" unticked). Trespass in the observer's home
    // building (isIntruder_Building) still counts.
    void installIntruder();
    // for tests: 1 if the hook leaves the observer's verdict on x to the game,
    // 0 if it suppresses it, -1 on a fault; *original = the game's own
    // verdict, *hooked = the game's entry point's (through the hook)
    int intruderCheck(Character* observer, Character* x, bool* original, bool* hooked = NULL);
}
