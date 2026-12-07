// Platoon and Ownerships calls, kept apart: KenshiLib's Platoon.h and
// Building/Building.h both define BuildingDesignation, so no file includes both.
#pragma once

#include <vector>

class Building;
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
}
