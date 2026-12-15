#include "Ai.h"

#include "Log.h"
#include "Squads.h"

#include <kenshi/Building/Building.h>
#include <kenshi/GameData.h>
#include <kenshi/GameDataManager.h>
#include <kenshi/GameWorld.h>
#include <kenshi/Globals.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace
{
    typedef Ogre::vector<GameDataReference>::type Refs;

    const Refs* refs(GameData* d, const char* key)
    {
        return d ? d->getReferenceListIfExists(key) : NULL;
    }

    GameData* data(const std::string& sid, itemType type)
    {
        return ou && !sid.empty() ? ou->gamedata.getData(sid, type) : NULL;
    }

    std::string lower(std::string s)
    {
        for (size_t i = 0; i < s.size(); ++i)
            s[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
        return s;
    }

    // ---- the filter

    // names no one would pick: "AI_PACKAGE..." (unnamed), "A", "_attack all",
    // "nthnthnth" (no vowel)
    bool placeholderName(const std::string& n)
    {
        if (n.size() < 3 || n.compare(0, 10, "AI_PACKAGE") == 0 || n[0] == '_')
            return true;
        return lower(n).find_first_of("aeiouy") == std::string::npos;
    }

    // made to be inherited: "addon- ...", "base- ...", "... -base"
    bool mixinName(const std::string& n)
    {
        std::string l = lower(n);
        if (l.compare(0, 5, "addon") == 0 || l.compare(0, 5, "base-") == 0)
            return true;
        std::string squeezed;
        for (size_t i = 0; i < l.size(); ++i)
            if (l[i] != ' ')
                squeezed += l[i];
        return squeezed.size() >= 5 && squeezed.compare(squeezed.size() - 5, 5, "-base") == 0;
    }

    // packages some squad template lists in "AI packages"
    void usedPackages(std::set<std::string>& out)
    {
        lektor<GameData*> squads;
        ou->gamedata.getDataOfType(squads, SQUAD_TEMPLATE);
        for (uint32_t i = 0; i < squads.size(); ++i)
        {
            const Refs* list = refs(squads[i], "AI packages");
            for (size_t j = 0; list && j < list->size(); ++j)
                out.insert((*list)[j].sid);
        }
    }

    // ---- natural order: case ignored, digit runs by value

    bool naturalLess(const merchant::Option& a, const merchant::Option& b)
    {
        const std::string& x = a.label;
        const std::string& y = b.label;
        size_t i = 0, j = 0;
        while (i < x.size() && j < y.size())
        {
            unsigned char cx = static_cast<unsigned char>(x[i]);
            unsigned char cy = static_cast<unsigned char>(y[j]);
            if (std::isdigit(cx) && std::isdigit(cy))
            {
                size_t ei = i, ej = j;
                while (ei < x.size() && std::isdigit(static_cast<unsigned char>(x[ei])))
                    ++ei;
                while (ej < y.size() && std::isdigit(static_cast<unsigned char>(y[ej])))
                    ++ej;
                std::string nx = x.substr(i, ei - i), ny = y.substr(j, ej - j);
                nx.erase(0, std::min(nx.find_first_not_of('0'), nx.size()));
                ny.erase(0, std::min(ny.find_first_not_of('0'), ny.size()));
                if (nx.size() != ny.size())
                    return nx.size() < ny.size();
                if (nx != ny)
                    return nx < ny;
                i = ei;
                j = ej;
                continue;
            }
            int lx = std::tolower(cx), ly = std::tolower(cy);
            if (lx != ly)
                return lx < ly;
            ++i;
            ++j;
        }
        if (x.size() - i != y.size() - j)
            return x.size() - i < y.size() - j;
        return a.id < b.id;
    }

    // ---- goals

    struct Role
    {
        const char* title;
        const char* key;      // this role's list
        bool everyone;        // also gets "AI Goals" (squad templates have it)
    };
    const Role ROLES[] = {
        { "Leader", "Leader AI Goals", true },
        { "Squad", "Squad AI Goals", true },
        { "Squad2", "Squad2 AI Goals", true },
        { "Slave", "Slave AI Goals", false },
    };

    // A goal entry's values (Blackboard::_addFromData 0x270810): value 0 and
    // 1 the hours it runs (start, end), value 2 its priority (0: the default)
    std::string goalText(const GameDataReference& r)
    {
        GameData* task = data(r.sid, AI_TASK);
        std::string name = task && !task->name.empty() ? task->name : r.sid;
        int start = r.values.value[0], end = r.values.value[1], priority = r.values.value[2];
        char hours[32];
        if (start == 0 && end >= 24)
            std::sprintf(hours, "all day");
        else
            std::sprintf(hours, "%d-%dh", start, end);
        char tail[64];
        if (priority)
            std::sprintf(tail, "   %s, priority %d", hours, priority);
        else
            std::sprintf(tail, "   %s", hours);
        return "      " + name + tail;
    }

    void addGoals(GameData* d, const char* key, std::vector<std::string>& out)
    {
        const Refs* list = refs(d, key);
        for (size_t i = 0; list && i < list->size(); ++i)
            out.push_back(goalText((*list)[i]));
    }

    // the package, then each it inherits from (depth first, once each)
    void chain(GameData* d, const std::string& from, std::set<GameData*>& seen,
        std::vector<std::pair<GameData*, std::string> >& out)
    {
        if (!d || !seen.insert(d).second)
            return;
        out.push_back(std::make_pair(d, from));
        const Refs* parents = refs(d, "inherits from");
        for (size_t i = 0; parents && i < parents->size(); ++i)
            chain(data((*parents)[i].sid, AI_PACKAGE), d->name, seen, out);
    }

    // what addPackages(template) adds: the template itself (its own goals),
    // then its "AI packages"
    void templatePackages(GameData* squad, std::vector<GameData*>& out)
    {
        if (!squad)
            return;
        if (refs(squad, "Leader AI Goals") || refs(squad, "AI Goals"))
            out.push_back(squad);
        const Refs* list = refs(squad, "AI packages");
        for (size_t i = 0; list && i < list->size(); ++i)
        {
            GameData* p = data((*list)[i].sid, AI_PACKAGE);
            if (p)
                out.push_back(p);
        }
    }

    std::string firstTemplatePackage(GameData* squad)
    {
        const Refs* list = refs(squad, "AI packages");
        if (list && !list->empty())
            return (*list)[0].sid;
        return squad ? squad->stringID : "";
    }

    std::string defaultLabel(GameData* squad)
    {
        std::vector<GameData*> packages;
        templatePackages(squad, packages);
        std::string names;
        for (size_t i = 0; i < packages.size(); ++i)
        {
            if (packages[i] == squad)
                continue;
            if (!names.empty())
                names += ", ";
            names += packages[i]->name;
        }
        return names.empty() ? "Squad default" : "Squad default (" + names + ")";
    }
}

namespace ai
{
    void packageOptions(bool showAll, const std::string& squadId, const std::string& keep,
        std::vector<merchant::Option>& out, int& chosen)
    {
        out.clear();
        chosen = 0;
        if (!ou)
            return;
        merchant::Option def;
        def.label = defaultLabel(data(squadId, SQUAD_TEMPLATE));
        out.push_back(def);

        std::set<std::string> used;
        if (!showAll)
            usedPackages(used);
        lektor<GameData*> all;
        ou->gamedata.getDataOfType(all, AI_PACKAGE);
        std::vector<merchant::Option> listed;
        std::map<std::string, int> names;
        int hidden = 0;
        for (uint32_t i = 0; i < all.size(); ++i)
        {
            GameData* d = all[i];
            if (!d)
                continue;
            bool shown = showAll || d->stringID == keep
                || (!placeholderName(d->name) && !mixinName(d->name)
                    && used.count(d->stringID));
            if (!shown)
            {
                ++hidden;
                continue;
            }
            merchant::Option o;
            o.id = d->stringID;
            o.label = d->name.empty() ? d->stringID : d->name;
            ++names[o.label];
            listed.push_back(o);
        }
        // two packages of one name (mods): told apart by their IDs
        for (size_t i = 0; i < listed.size(); ++i)
            if (names[listed[i].label] > 1)
                listed[i].label += " [" + listed[i].id + "]";
        std::sort(listed.begin(), listed.end(), naturalLess);
        for (size_t i = 0; i < listed.size(); ++i)
        {
            if (listed[i].id == keep && !keep.empty())
                chosen = static_cast<int>(out.size());
            out.push_back(listed[i]);
        }
        ponlog::event(LogLine("ai_options").b("show_all", showAll)
            .i("listed", static_cast<long>(listed.size())).i("hidden", hidden)
            .s("keep", keep).i("chosen", chosen));
    }

    std::string squadDefaultLabel(const std::string& squadId)
    {
        return defaultLabel(data(squadId, SQUAD_TEMPLATE));
    }

    std::string packageName(const std::string& packageId)
    {
        if (packageId.empty())
            return "Squad default";
        GameData* d = data(packageId, AI_PACKAGE);
        return d && !d->name.empty() ? d->name : packageId;
    }

    void goalLines(const std::string& packageId, const std::string& squadId,
        std::vector<Line>& out)
    {
        out.clear();
        if (!ou)
            return;
        GameData* squad = data(squadId, SQUAD_TEMPLATE);
        std::vector<GameData*> top;
        if (packageId.empty())
            templatePackages(squad, top);
        else if (GameData* p = data(packageId, AI_PACKAGE))
            top.push_back(p);

        // each top package with its inherited ones
        std::vector<std::pair<GameData*, std::string> > blocks;
        for (size_t i = 0; i < top.size(); ++i)
        {
            std::set<GameData*> seen;
            chain(top[i], "", seen, blocks);
        }
        for (size_t r = 0; r < sizeof(ROLES) / sizeof(ROLES[0]); ++r)
        {
            bool heading = false;
            for (size_t b = 0; b < blocks.size(); ++b)
            {
                GameData* d = blocks[b].first;
                std::vector<std::string> goals;
                addGoals(d, ROLES[r].key, goals);
                if (ROLES[r].everyone)
                    addGoals(d, "AI Goals", goals);
                if (goals.empty())
                    continue;
                if (!heading)
                {
                    Line h = { Line::ROLE, ROLES[r].title };
                    out.push_back(h);
                    heading = true;
                }
                std::string title = d == squad ? d->name + " (squad template)" : d->name;
                if (!blocks[b].second.empty())
                    title += "  (inherited by " + blocks[b].second + ")";
                Line p = { Line::PACKAGE, "   " + title };
                out.push_back(p);
                for (size_t g = 0; g < goals.size(); ++g)
                {
                    Line l = { Line::GOAL, goals[g] };
                    out.push_back(l);
                }
            }
        }
        if (out.empty())
        {
            Line n = { Line::NOTE, "(no goals)" };
            out.push_back(n);
        }
    }

    bool apply(Platoon* p, const std::string& packageId)
    {
        if (!p)
            return false;
        bool ok;
        if (packageId.empty())
        {
            GameData* tpl = squads::aiTemplate(p);
            ok = squads::resetAI(p, firstTemplatePackage(tpl));
        }
        else
            ok = squads::replaceAI(p, data(packageId, AI_PACKAGE));
        ponlog::event(LogLine("ai_apply").s("package", packageId)
            .s("name", packageName(packageId)).b("ok", ok)
            .s("replacement_after", squads::replacementAI(p))
            .s("current_after", squads::currentPackage(p)));
        return ok;
    }

    Platoon* residentSquad(Building* b)
    {
        return b && b->residentSquad.isValid() ? b->residentSquad.getPlatoon() : NULL;
    }

    std::string residentTemplate(Building* b)
    {
        Platoon* p = residentSquad(b);
        GameData* tpl = p ? squads::aiTemplate(p) : NULL;
        if (!tpl && b)
            tpl = b->residentSquadTemplate;
        return tpl ? tpl->stringID : "";
    }
}
