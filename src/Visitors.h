// Visitor squads: bar squads a player town draws, as an NPC town's TOWN
// record lists them ("bar squads"). Per town: squad template, count, chance
// and the faction they come as. Kept in the town's own GAMESTATE_TOWN under
// our key (Town::saveState / loadState hooks); a game without the mod drops
// the key at its first save (tested 2026-12-09).
//
// Squads are made the way Town::spawnTheBarFlies (0x9fbe50) makes them:
// createRandomSquad(faction, a random spawn node of the town (else the
// town's position), town, 99, no home building, template, ..., permanent,
// SQ_RESIDENT). The game refuses them the player town as home town; the
// home-town hook gives it (squads::AllowHomeTown), so they survive unloading.
// The entry keeps the IDs of the platoons it spawned. Adding an entry spawns its squads at once; once a
// game day, while the town is loaded, missing squads come back, each on a
// chance roll as the game's spawner does.
//
// The "Visitor squads" button over the game's town panel (the small window
// with the town's name, "Open to public", research, power and battery) opens
// the window; player towns only, with the "Show visitor squads button" setting.
#pragma once

#include <string>
#include <vector>

class Town;
class TownBase;

namespace visitors
{
    struct Entry
    {
        std::string squad;    // SQUAD_TEMPLATE string ID
        int count;            // squads wanted
        int chance;           // % per squad, for the daily top-up
        std::string faction;  // FACTION string ID they come as
        std::string package;  // AI_PACKAGE string ID, "" = the template's packages
        // the platoons spawned for it (Platoon::stringID, e.g. "Anti-Slavers_0"),
        // to tell rows apart (all have the town as home town)
        std::vector<std::string> platoons;
        int id;               // this game session's row number, not saved
        Entry() : count(0), chance(0), id(0) {}
    };

    void install();  // the save / load hooks
    void frame();    // from the main loop: button, window, daily top-up

    // ---- the town's list (main thread)
    std::vector<Entry> entries(TownBase* t);
    // adds the entry as a new row (the same squad may have several, each
    // with its own AI package) and spawns its squads now, chance not rolled;
    // the number spawned
    int add(TownBase* t, const Entry& e);
    // changes row id's count, chance and AI package (its squads about get a
    // new package) and spawns its missing squads, chance not rolled; the
    // number spawned, -1 if no such row
    int update(TownBase* t, int id, const Entry& e);
    // drops the row and removes its squads from the town; the number removed
    int remove(TownBase* t, int id);
    // the row's squads still about (unloaded, or with someone alive)
    int present(TownBase* t, int id);
    // tests: every town with a list, "town:entries:present;..." (present
    // summed over its entries), and the number of entries in all
    std::string describeRecords(int* entries);
    // around Kenshi's Import: towns loaded meanwhile get their squads again
    // at once (Import drops every non-player squad)
    void setImporting(bool importing);
    // a load or import starts: the lists of the game before are gone
    void clearAll();
    // every entry's missing squads; roll: each on its chance. The number spawned
    int topUp(TownBase* t, bool roll);
    // tests: move the town's last top-up this many game hours back
    void ageTopUp(TownBase* t, double hours);
    // diagnostics: log every spawn node the game's picker returns for the town
    int nodeCensus(TownBase* t);

    // ---- choices for the window
    // VISITOR: in an NPC town's "bar squads", no unique character.
    // RECRUIT: in a "bar squads" list, with a unique character (CHARACTER
    // "unique"): the bars' recruitable named characters. OTHER: any other
    // squad template that makes someone and has a faction.
    enum Kind { VISITOR, RECRUIT, OTHER };
    struct Choice
    {
        std::string squad;
        std::string label;     // "Name - Faction (Town, Town, +n towns)"
        std::string faction;   // the squad's own, else a placing town's
        int count, chance;     // the first placing town's values (else 1, 100)
        Kind kind;
    };
    // the kinds asked for, by label
    // unlisted: also squads of factions the game calls "not real"
    void choices(bool visitors, bool recruits, bool others, std::vector<Choice>& out,
        bool unlisted = false);
    std::string squadName(const std::string& squad);
    std::string factionName(const std::string& faction);
    // the entry's AI: the package's name, or "Squad default (a, b)"
    std::string aiLabel(const std::string& squad, const std::string& package);

    // ---- UI (VisitorsUi.cpp)
    Town* panelTown();     // NULL when the panel is hidden
    bool buttonShown();
    void openWindow(TownBase* t);
    bool windowOpen();
    // rows in the window's list (-1 if closed), for the tests
    int windowRows();
    bool closeWindow();    // true if one was open (Esc)
    void uiFrame();
}
