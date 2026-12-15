// AI packages: the list the picker and the Resident AI window offer, what a
// package's goals are, and setting a resident squad's package. Main thread.
//
// A squad keeps one chosen package through a save (Blackboard
// "replacementAI"); with none it runs its template's ("AI packages", plus the
// template's own "Leader AI Goals" / "AI Goals"). See NPC_AI_EDITOR.md.
#pragma once

#include "Merchant.h"

#include <string>
#include <vector>

class Building;
class Platoon;

namespace ai
{
    // id "" = the squad's default (its template's packages). Without showAll:
    // no placeholder names ("AI_PACKAGE", "A", ...), no mixins ("addon-",
    // "base-", "-base": made to be inherited) and none no squad template
    // uses. keep (a package ID) is listed whatever the filter. Sorted by name,
    // case ignored, numbers by value. chosen = keep's index (0 for "").
    void packageOptions(bool showAll, const std::string& squadId, const std::string& keep,
        std::vector<merchant::Option>& out, int& chosen);

    // what a package does, for a list box: per role (Leader, Squad, Squad2,
    // Slave) a heading, then a block per package (the package, then each
    // package it inherits from) with its goals: task, hours, priority.
    // packageId "" = the squad template's packages.
    struct Line
    {
        enum Kind { ROLE, PACKAGE, GOAL, NOTE } kind;
        std::string text;
    };
    void goalLines(const std::string& packageId, const std::string& squadId,
        std::vector<Line>& out);

    // "Squad default (package, package)": the template's packages
    std::string squadDefaultLabel(const std::string& squadId);

    // the package's name ("" -> "Squad default")
    std::string packageName(const std::string& packageId);

    // the squad: "" = back to its template's packages; else only that
    // package (kept by the save). False if nothing was done.
    bool apply(Platoon* p, const std::string& packageId);

    // the building's resident squad (NULL if none) and its template's ID
    Platoon* residentSquad(Building* b);
    std::string residentTemplate(Building* b);
}
