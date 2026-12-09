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
    Character* leader(Platoon* p);
    // a faction's platoons (active and unloaded) whose home is this building
    // (compared as objects: two hands to one building need not compare equal)
    void homedAt(Faction* f, Building* home, std::vector<Platoon*>& out);
    // Faction::destroyPlatoon; false on a fault
    bool destroyPlatoon(Faction* f, Platoon* p);
    bool isActive(Platoon* p);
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
}
