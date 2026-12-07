#include "Squads.h"

#include <kenshi/Character.h>
#include <kenshi/Faction.h>
#include <kenshi/Platoon.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>

#include <windows.h>

namespace
{
    bool sehOwn(Ownerships* own, const hand* h, bool add)
    {
        __try
        {
            if (add)
                own->addOwnedObject(*h);
            else
                own->removeOwnedObject(*h);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
}

namespace
{
    bool sehDestroyPlatoon(Faction* f, Platoon* p)
    {
        __try
        {
            f->destroyPlatoon(p);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    Building* sehHome(Platoon* p)
    {
        __try
        {
            const hand& h = p->ownerships._homeBuilding;
            return h.isValid() ? h.getBuilding() : NULL;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    void addHomed(const lektor<Platoon*>& list, Building* home, std::vector<Platoon*>& out)
    {
        for (uint32_t i = 0; i < list.size(); ++i)
            if (list[i] && sehHome(list[i]) == home)
                out.push_back(list[i]);
    }
}

namespace squads
{
    Info info(Platoon* p)
    {
        Info out = { false, 0, false, false };
        ActivePlatoon* active = p ? p->getActivePlatoon() : NULL;
        if (!active)
            return out;
        out.active = true;
        out.size = active->getSquadSize();
        out.trader = active->getIsTrader();
        out.vendor = active->getHasVendorList();
        return out;
    }

    void characters(Platoon* p, std::vector<Character*>& out)
    {
        ActivePlatoon* active = p ? p->getActivePlatoon() : NULL;
        if (!active)
            return;
        for (uint32_t i = 0; i < active->things.size(); ++i)
        {
            RootObject* o = active->things[i];
            if (o && o->getDataType() == CHARACTER)
                out.push_back(static_cast<Character*>(o));
        }
    }

    Character* leader(Platoon* p)
    {
        ActivePlatoon* active = p ? p->getActivePlatoon() : NULL;
        return active ? active->getSquadLeader() : NULL;
    }

    void homedAt(Faction* f, Building* home, std::vector<Platoon*>& out)
    {
        if (!f)
            return;
        addHomed(f->activePlatoons, home, out);
        addHomed(f->unloadedPlatoons, home, out);
    }

    bool destroyPlatoon(Faction* f, Platoon* p)
    {
        return f && p && sehDestroyPlatoon(f, p);
    }

    bool isActive(Platoon* p)
    {
        return p && p->getActivePlatoon() != NULL;
    }

    bool own(Ownerships* owner, const hand& what, bool add)
    {
        return owner && sehOwn(owner, &what, add);
    }
}
