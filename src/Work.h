// Residents work the player town's machines (mines, wells, farms,
// refineries). Notes 267, 276, 277, 279.
#pragma once

class Building;
class Character;
class TownBase;

namespace work
{
    // hooks AI::findMineToWorkAt and Ownerships::canIUseThisBuilding (the
    // '-pretend' goal's finder is left to the game)
    void install();

    // for tests: runs the work search for c as the hook would (*ours) and
    // the game's original (*original); each the building found or NULL.
    // Returns whether c qualifies (non-player, home town a player town it
    // stands in, or no town); false also on a fault.
    bool findCheck(Character* c, Building** ours, Building** original);
    // for tests: the real goal's finder through the game's entry point (and
    // so the hook, which follows the setting); false on a fault
    bool entryFind(Character* c, Building** found);
    // for tests: the '-pretend' goal's finder (the game's entry point, not
    // hooked) for c; false on a fault
    bool pretendFind(Character* c, Building** found);
    // for tests: the town the character's AI says it stands in, and its home town
    void towns(Character* c, TownBase** current, TownBase** home);
}
