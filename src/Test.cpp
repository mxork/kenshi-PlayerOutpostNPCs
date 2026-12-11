// Test mode (see Test.h). The cases run one at a time from the main loop, each
// a small state machine: act, wait for a condition or a time, check, log.
// Fixtures (the reference save's buildings) come from pon_test.ini as
// "fixture.A=<building data ID>,x,y,z" and are found by type and position.
#include "Test.h"

#include "Ai.h"
#include "Hook.h"
#include "Log.h"
#include "Merchant.h"
#include "Settings.h"
#include "Squads.h"
#include "Work.h"

#include <kenshi/Building/Building.h>
#include <kenshi/Character.h>
#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Town.h>
#include <kenshi/Faction.h>
#include <kenshi/Globals.h>
#include <kenshi/SaveManager.h>
#include <kenshi/gui/TitleScreen.h>
#include <kenshi/util/hand.h>

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace
{
    const char* const HOLY_NATION = "1083-gamedata.base";
    const char* const SHOP_CLOTHES_HOLY = "43400-Dialogue.mod";
    const char* const HOLY_GATE_GUARDS_SMALL = "97858-rebirth.mod";
    const char* const SHOP_24HR = "3108-gamedata.base";

    const DWORD MENU_WAIT_MS = 5000;     // title screen up this long before loading
    const DWORD LOAD_TIMEOUT_MS = 300000;
    const DWORD SETTLE_MS = 5000;        // after the world is in, before the cases
    const DWORD RUN_TIMEOUT_MS = 900000; // the whole run
    const DWORD RESIDENTS_TIMEOUT_MS = 90000;

    bool s_on = false;
    std::map<std::string, std::string> s_ini;
    std::string s_modDir;  // ends with a backslash

    enum Phase { MENU, LOADING, SETTLE, CASES, DONE };
    Phase s_phase = MENU;
    DWORD s_phaseStart = 0;
    DWORD s_runStart = 0;
    DWORD s_titleFirst = 0;
    int s_passed = 0, s_failed = 0;

    std::string modDir()
    {
        HMODULE module = NULL;
        char path[MAX_PATH] = { 0 };
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                    | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(&s_on), &module)
            || !GetModuleFileNameA(module, path, MAX_PATH))
            return "";
        std::string result(path);
        size_t slash = result.find_last_of("\\/");
        return slash == std::string::npos ? "" : result.substr(0, slash + 1);
    }

    std::string trim(const std::string& s)
    {
        size_t a = s.find_first_not_of(" \t\r\n");
        size_t b = s.find_last_not_of(" \t\r\n");
        return a == std::string::npos ? "" : s.substr(a, b - a + 1);
    }

    std::string ini(const std::string& key, const std::string& fallback = "")
    {
        std::map<std::string, std::string>::const_iterator it = s_ini.find(key);
        return it == s_ini.end() ? fallback : it->second;
    }

    void enter(Phase p)
    {
        s_phase = p;
        s_phaseStart = GetTickCount();
    }

    DWORD inPhase()
    {
        return GetTickCount() - s_phaseStart;
    }

    void finish(const char* why)
    {
        if (s_phase == DONE)
            return;
        enter(DONE);
        ponlog::always(LogLine("test_done").s("why", why).i("passed", s_passed)
            .i("failed", s_failed).i("ms", static_cast<long>(GetTickCount() - s_runStart)));
        ponlog::flush();
        if (ini("quit", "1") == "1")
            TerminateProcess(GetCurrentProcess(), s_failed == 0 ? 0 : 1);
    }

    // ---- fixtures

    struct Fixture
    {
        std::string dataId;
        float x, y, z;
    };
    std::map<std::string, Fixture> s_fixtures;

    void readFixtures()
    {
        for (std::map<std::string, std::string>::const_iterator it = s_ini.begin();
             it != s_ini.end(); ++it)
        {
            if (it->first.compare(0, 8, "fixture.") != 0)
                continue;
            Fixture f;
            char id[128] = { 0 };
            if (std::sscanf(it->second.c_str(), "%127[^,],%f,%f,%f", id, &f.x, &f.y, &f.z) != 4)
            {
                ponlog::always(LogLine("test_bad_fixture").s("line", it->second));
                continue;
            }
            f.dataId = id;
            s_fixtures[it->first.substr(8)] = f;
        }
    }

    Building* fixture(const std::string& name)
    {
        std::map<std::string, Fixture>::iterator it = s_fixtures.find(name);
        if (it == s_fixtures.end())
            return NULL;
        // looked up each time: no pointers or hands kept across frames
        Fixture& f = it->second;
        return merchant::findBuilding(f.dataId, f.x, f.y, f.z, 60.0f);
    }

    LogLine describe(const char* event, const std::string& name, Building* b)
    {
        merchant::Probe p = merchant::probe(b);
        LogLine line(event);
        line.s("fixture", name).b("found", p.valid);
        if (!p.valid)
            return line;
        line.s("name", p.name).s("data", p.dataId).s("faction", p.faction)
            .b("player", p.playerOwned).b("gate", p.gate)
            .b("resident_building", p.residentBuilding).b("player_town", p.inPlayerTown)
            .b("offer_add", p.offerAdd).b("offer_evict", p.offerEvict)
            .b("offer_ai", p.offerAiEdit).s("template", p.residentsTemplate)
            .b("residents", p.residents).b("residents_active", p.residentsActive)
            .i("resident_count", p.residentCount).s("layout", p.layout)
            .i("furniture", p.furniture).i("shop_counters", p.shopCounters)
            .i("item_groups", p.itemGroups).i("designation", p.designation)
            .i("furniture_foreign", p.furnitureForeign).i("furniture_player", p.furniturePlayer)
            .s("replacement_ai", p.replacementAI).s("current_ai", p.currentPackage)
            .b("home_town_set", p.homeTownSet).b("home_town_is_town", p.homeTownIsTown);
        return line;
    }

    // ---- cases

    struct Case;
    typedef bool (*Step)(Case&);  // true when the case is over

    struct Case
    {
        const char* name;
        Step run;
        int step;
        DWORD stepStart;
        int failures;
    };

    Case* s_current = NULL;

    void check(Case& c, const char* what, bool ok, const LogLine& detail)
    {
        LogLine line("test_check");
        line.s("case", c.name).s("check", what).b("ok", ok);
        ponlog::always(line);
        if (!ok)
        {
            ++c.failures;
            ponlog::always(detail);
        }
    }

    void check(Case& c, const char* what, bool ok)
    {
        check(c, what, ok, LogLine("test_detail").s("case", c.name).s("check", what));
    }

    void next(Case& c)
    {
        ++c.step;
        c.stepStart = GetTickCount();
    }

    DWORD inStep(const Case& c)
    {
        return GetTickCount() - c.stepStart;
    }

    bool residentsUp(Building* b)
    {
        merchant::Probe p = merchant::probe(b);
        return p.residentsActive && merchant::factoryIdle();
    }

    // wait until b's residents are loaded; false (and a failed check) on timeout
    enum Wait { WAITING, READY, TIMED_OUT };
    const DWORD HOME_TOWN_TIMEOUT_MS = 10000;

    Wait waitResidents(Case& c, const char* fixtureName)
    {
        Building* b = fixture(fixtureName);
        if (b && residentsUp(b))
            return READY;
        if (inStep(c) < RESIDENTS_TIMEOUT_MS)
            return WAITING;
        check(c, "residents_loaded", false, describe("test_detail", fixtureName, b));
        return TIMED_OUT;
    }

    bool add(const char* fixtureName, const char* squad, const char* preset,
        const char* aiPackage)
    {
        Building* b = fixture(fixtureName);
        if (!b)
            return false;
        std::vector<int> counts;
        merchant::add(b, squad, preset, counts, HOLY_NATION, merchant::designationFor(squad),
            aiPackage);
        return true;
    }

    // after an evict: the player's again, nobody homed, no preset left
    void checkEvicted(Case& c, const char* fixtureName, int furnitureLeft)
    {
        Building* b = fixture(fixtureName);
        merchant::Probe p = merchant::probe(b);
        LogLine d = describe("test_detail", fixtureName, b);
        check(c, "player_owned", p.valid && p.playerOwned, d);
        check(c, "no_template", p.valid && p.residentsTemplate.empty(), d);
        check(c, "no_residents", p.valid && !p.residents, d);
        check(c, "no_item_groups", p.valid && p.itemGroups == 0, d);
        check(c, "no_layout", p.valid && p.layout.empty(), d);
        check(c, "furniture_left", p.valid && p.furniture == furnitureLeft, d);
    }

    // 1. the reference save is what the cases expect
    bool caseFixtures(Case& c)
    {
        const char* names[] = { "A", "B", "C", "D", "E" };
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
        {
            Building* b = fixture(names[i]);
            ponlog::always(describe("test_fixture", names[i], b));
            std::map<std::string, Fixture>::iterator it = s_fixtures.find(names[i]);
            if (!b && it != s_fixtures.end())
            {
                // where the nearest building of that type is instead
                Fixture& f = it->second;
                Building* nearest = merchant::findBuilding(f.dataId, f.x, f.y, f.z, 2000.0f);
                LogLine l("test_fixture_nearest");
                l.s("fixture", names[i]).s("data", f.dataId).b("found", nearest != NULL);
                if (nearest)
                {
                    Ogre::Vector3 p = nearest->getPosition();
                    l.f("x", p.x).f("y", p.y).f("z", p.z).s("name", nearest->getName());
                }
                ponlog::always(l);
            }
        }
        merchant::Probe a = merchant::probe(fixture("A"));
        merchant::Probe b = merchant::probe(fixture("B"));
        merchant::Probe cc = merchant::probe(fixture("C"));
        merchant::Probe d = merchant::probe(fixture("D"));
        merchant::Probe e = merchant::probe(fixture("E"));
        check(c, "A_found_player_empty", a.valid && a.playerOwned && a.furniture == 0);
        check(c, "A_offer_add", a.offerAdd);
        check(c, "B_found_player_3_pieces", b.valid && b.playerOwned && b.furniture == 3);
        check(c, "B_offer_add", b.offerAdd);
        check(c, "C_resident_clothes_mechanical",
            cc.residentBuilding && cc.residentsTemplate == SHOP_CLOTHES_HOLY
                && cc.layout == "Mechanical Shop");
        check(c, "C_19_item_groups", cc.itemGroups == 19);
        check(c, "D_resident_shop24", d.residentBuilding && d.replacementAI == SHOP_24HR);
        check(c, "E_gate_player", e.valid && e.gate && e.playerOwned);
        check(c, "E_offer_add", e.offerAdd);
        return true;
    }

    // 2. the resident squads of C and D load; Evict and Resident AI offered
    bool caseResidentsLoad(Case& c)
    {
        Wait w = waitResidents(c, "C");
        if (w == WAITING)
            return false;
        if (w == READY)
        {
            Wait wd = waitResidents(c, "D");
            if (wd == WAITING)
                return false;
        }
        merchant::Probe cc = merchant::probe(fixture("C"));
        merchant::Probe d = merchant::probe(fixture("D"));
        // the game sets the home town (through the hook) a little after the
        // squads load
        if ((!cc.homeTownIsTown || !d.homeTownIsTown) && inStep(c) < HOME_TOWN_TIMEOUT_MS)
            return false;
        check(c, "C_offer_evict", cc.offerEvict, describe("test_detail", "C", fixture("C")));
        check(c, "D_offer_evict", d.offerEvict, describe("test_detail", "D", fixture("D")));
        check(c, "D_offer_ai", d.offerAiEdit, describe("test_detail", "D", fixture("D")));
        check(c, "D_running_shop24", d.currentPackage == SHOP_24HR,
            describe("test_detail", "D", fixture("D")));
        // saved without a home town (before the hook): given the outpost
        check(c, "C_home_town", cc.homeTownIsTown, describe("test_detail", "C", fixture("C")));
        check(c, "D_home_town", d.homeTownIsTown, describe("test_detail", "D", fixture("D")));
        return true;
    }

    // the game's unload check keeps the resident squad (it destroys a
    // non-player squad with no home town and freshly made characters)
    void checkKeptOnUnload(Case& c, const char* fixtureName)
    {
        Building* b = fixture(fixtureName);
        Platoon* p = b ? ai::residentSquad(b) : NULL;
        bool was = false;
        bool kept = p && squads::keptOnUnload(p, &was);
        LogLine d = describe("test_detail", fixtureName, b);
        d.b("was_persistent", was).b("kept", kept);
        check(c, "persistent", was, d);
        check(c, "kept_on_unload", kept, d);
    }

    // 3. D: back to the squad default, then Shop-24hr again
    bool caseAiD(Case& c)
    {
        Building* b = fixture("D");
        Platoon* p = b ? ai::residentSquad(b) : NULL;
        switch (c.step)
        {
        case 0:
            check(c, "D_squad", p != NULL);
            if (!p)
                return true;
            check(c, "apply_default", ai::apply(p, ""));
            next(c);
            return false;
        case 1:
            if (inStep(c) < 2000)
                return false;
            check(c, "default_no_replacement", p && squads::replacementAI(p).empty(),
                describe("test_detail", "D", b));
            check(c, "apply_shop24", p && ai::apply(p, SHOP_24HR));
            next(c);
            return false;
        default:
            if (inStep(c) < 2000)
                return false;
            check(c, "shop24_replacement", p && squads::replacementAI(p) == SHOP_24HR,
                describe("test_detail", "D", b));
            check(c, "shop24_running", p && squads::currentPackage(p) == SHOP_24HR,
                describe("test_detail", "D", b));
            return true;
        }
    }

    // 3b. residents never call the player's characters intruders in the
    // player town, even with "Open to public" unticked (Town::openToPublic,
    // Town+0x380, read by Town::isPublic); the game's own check would
    bool sehSetPublic(TownBase* t, bool open, bool* was)
    {
        __try
        {
            bool* flag = reinterpret_cast<bool*>(reinterpret_cast<char*>(t) + 0x380);
            *was = *flag;
            *flag = open;
            return t->isPublic() == open;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // the town isIntruder_Base takes for X: X vt+0x70 (its
    // StateBroadcastData) -> currentTownLocation +0x88
    typedef char* (*StateOf)(Character*);
    TownBase* sehStateTown(Character* c)
    {
        __try
        {
            void** vt = *reinterpret_cast<void***>(c);
            char* state = reinterpret_cast<StateOf>(vt[0x70 / sizeof(void*)])(c);
            return state ? *reinterpret_cast<TownBase**>(state + 0x88) : NULL;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return NULL; }
    }

    Character* playerCharacterIn(TownBase* t)
    {
        if (!ou || !ou->player)
            return NULL;
        const lektor<Character*>& all = ou->player->playerCharacters;
        for (uint32_t i = 0; i < all.size(); ++i)
        {
            Character* ch = all[i];
            if (!ch)
                continue;
            TownBase* at = sehStateTown(ch);
            if (at != t)
                ponlog::event(LogLine("test_player_character").s("name", ch->getName())
                .s("town", at ? at->getName() : std::string())
                .f("from_town", ch->getPosition().distance(t->getPosition())));
            if (at == t)
                return ch;
        }
        return NULL;
    }

    // isIntruder_Base's other conditions on X, for the log
    typedef int (*IntOf)(Character*);
    void sehIntruderConditions(Character* x, LogLine& line)
    {
        __try
        {
            char* base = reinterpret_cast<char*>(GetModuleHandleA(NULL));
            void** vt = *reinterpret_cast<void***>(x);
            char* raw = reinterpret_cast<char*>(x);
            line.b("grace_set", *reinterpret_cast<void**>(raw + 0x138) != NULL)
                .i("inside_walls", reinterpret_cast<IntOf>(vt[0x118 / sizeof(void*)])(x))
                .i("slave", reinterpret_cast<IntOf>(base + 0x5c8010)(x))
                .i("in_something", *reinterpret_cast<int*>(raw + 0x2f8));
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { line.b("conditions_fault", true); }
    }

    bool caseIntruder(Case& c)
    {
        Platoon* pc = fixture("C") ? ai::residentSquad(fixture("C")) : NULL;
        Platoon* pd = fixture("D") ? ai::residentSquad(fixture("D")) : NULL;
        Character* observer = pc ? squads::leader(pc) : NULL;
        Character* other = pd ? squads::leader(pd) : NULL;
        TownBase* town = pc ? squads::homeTown(pc) : NULL;
        Character* mine = town ? playerCharacterIn(town) : NULL;
        LogLine d("test_detail");
        d.s("case", c.name).b("observer", observer != NULL).b("other", other != NULL)
            .s("town", town ? town->getName() : std::string())
            .s("player_character", mine ? mine->getName() : std::string());
        // the game updates where characters are a little after load
        if (observer && town && !mine && inStep(c) < 20000)
            return false;
        check(c, "observer_home_town", observer && town && merchant::playerTownFaction(town), d);
        check(c, "player_character_in_town", mine != NULL, d);
        if (!observer || !town || !mine)
            return true;
        bool was = true;
        bool closed = sehSetPublic(town, false, &was);
        check(c, "town_closed", closed, d);
        bool originalMine = false, originalOther = false;  // logged only
        int verdictMine = squads::intruderCheck(observer, mine, &originalMine);
        int verdictOther = other ? squads::intruderCheck(observer, other, &originalOther) : -2;
        bool restored = false;
        sehSetPublic(town, was, &restored);
        d.b("was_public", was).i("verdict_player", verdictMine).b("game_player", originalMine)
            .i("verdict_resident", verdictOther).b("game_resident", originalOther);
        LogLine cond("test_intruder_conditions");
        sehIntruderConditions(mine, cond);
        ponlog::always(cond);
        ponlog::always(LogLine("test_intruder").s("town", town->getName())
            .s("observer", observer->getName()).s("player_character", mine->getName())
            .b("was_public", was).i("verdict_player", verdictMine).b("game_player", originalMine)
            .i("verdict_resident", verdictOther).b("game_resident", originalOther));
        // the game's own check also needs X inside the town's walls
        // (Character vt+0x118 amInsideTownWalls); testpon1's outpost has
        // none, so its verdict is only logged. The hook's decision:
        check(c, "suppressed_player", verdictMine == 0, d);
        check(c, "suppressed_resident", verdictOther == 0, d);
        check(c, "public_restored", town->isPublic() == was, d);
        return true;
    }

    // testpon2intruder (testpon1 with walls, gate E with Holy Gate Guards,
    // the town closed): the game's own check calls the player's character an
    // intruder for some gate guard, and the game's entry point (through the
    // hook) says no for every one
    bool caseIntruderWalled(Case& c)
    {
        Wait w = waitResidents(c, "E");
        if (w == WAITING)
            return false;
        Platoon* pe = fixture("E") ? ai::residentSquad(fixture("E")) : NULL;
        TownBase* town = pe ? squads::homeTown(pe) : NULL;
        Character* mine = town ? playerCharacterIn(town) : NULL;
        if (w == READY && town && !mine && inStep(c) < 20000)
            return false;
        std::vector<Character*> guards;
        if (pe)
            squads::characters(pe, guards);
        LogLine d("test_detail");
        d.s("case", c.name).i("guards", static_cast<long>(guards.size()))
            .s("town", town ? town->getName() : std::string())
            .b("town_public", town && town->isPublic())
            .s("player_character", mine ? mine->getName() : std::string());
        check(c, "E_home_town", town && merchant::playerTownFaction(town), d);
        check(c, "town_closed", town && !town->isPublic(), d);
        check(c, "player_character_in_town", mine != NULL, d);
        if (!mine)
            return true;
        int gameSays = 0, entrySays = 0, notExempt = 0;
        for (size_t i = 0; i < guards.size(); ++i)
        {
            bool original = false, hooked = true;
            int verdict = squads::intruderCheck(guards[i], mine, &original, &hooked);
            ponlog::always(LogLine("test_intruder").s("observer", guards[i]->getName())
                .s("player_character", mine->getName()).i("verdict", verdict)
                .b("game", original).b("entry", hooked));
            if (original)
                ++gameSays;
            if (hooked)
                ++entrySays;
            if (verdict != 0)
                ++notExempt;
        }
        d.i("game_says", gameSays).i("entry_says", entrySays).i("not_exempt", notExempt);
        check(c, "game_says_intruder", gameSays > 0, d);
        check(c, "entry_says_no", entrySays == 0, d);
        check(c, "all_exempt", !guards.empty() && notExempt == 0, d);
        return true;
    }

    // 4. evict C from a distance: its visited interior's saved items go too
    bool caseEvictC(Case& c)
    {
        switch (c.step)
        {
        case 0:
        {
            Building* b = fixture("C");
            check(c, "C_found", b != NULL);
            if (!b)
                return true;
            merchant::evict(b);
            next(c);
            return false;
        }
        default:
            if (inStep(c) < 3000)
                return false;
            checkEvicted(c, "C", 0);
            return true;
        }
    }

    // add with a preset, wait for the residents, check, evict, check
    bool addEvictCase(Case& c, const char* fixtureName, const char* squad, const char* preset,
        const char* aiPackage, int furnitureAfterEvict)
    {
        switch (c.step)
        {
        case 0:
            check(c, "found", add(fixtureName, squad, preset, aiPackage));
            next(c);
            return c.failures > 0;
        case 1:
        {
            Wait w = waitResidents(c, fixtureName);
            if (w == WAITING)
                return false;
            if (w == TIMED_OUT)
                return true;
            Building* b = fixture(fixtureName);
            merchant::Probe p = merchant::probe(b);
            LogLine d = describe("test_detail", fixtureName, b);
            ponlog::always(describe("test_added", fixtureName, b));
            check(c, "holy_nation", p.faction == "The Holy Nation", d);
            check(c, "resident_building", p.residentBuilding, d);
            check(c, "template", p.residentsTemplate == squad, d);
            check(c, "layout", p.layout == preset, d);
            check(c, "offer_evict", p.offerEvict, d);
            check(c, "home_town", p.homeTownIsTown, d);
            checkKeptOnUnload(c, fixtureName);
            if (*aiPackage)
                check(c, "ai_package", p.replacementAI == aiPackage, d);
            if (*preset)
                check(c, "preset_furniture", p.furniture > 0, d);
            else
                check(c, "furniture_kept", p.furniture == furnitureAfterEvict, d);
            merchant::evict(b);
            next(c);
            return false;
        }
        default:
            if (inStep(c) < 3000)
                return false;
            checkEvicted(c, fixtureName, furnitureAfterEvict);
            return true;
        }
    }

    bool caseAddA(Case& c)
    {
        return addEvictCase(c, "A", SHOP_CLOTHES_HOLY, "Residential Small", "", 0);
    }

    bool caseAddBNone(Case& c)
    {
        return addEvictCase(c, "B", SHOP_CLOTHES_HOLY, "", "", 3);
    }

    bool caseGateE(Case& c)
    {
        return addEvictCase(c, "E", HOLY_GATE_GUARDS_SMALL, "", "", 0);
    }

    bool caseAddAWithAi(Case& c)
    {
        return addEvictCase(c, "A", SHOP_CLOTHES_HOLY, "Residential Small", SHOP_24HR, 0);
    }

    // after Kenshi's Import of the reference save (import=1): the resident
    // houses C and D are carried over with their faction, template and
    // furniture, and get residents again; the player's A and B as before
    const DWORD IMPORT_ZONE_TIMEOUT_MS = 180000;
    bool caseImport(Case& c)
    {
        if (c.step == 0)
        {
            // the outpost's zone loaded: the player's own house A is there
            if (!fixture("A") && inStep(c) < IMPORT_ZONE_TIMEOUT_MS)
                return false;
            check(c, "outpost_loaded", fixture("A") != NULL);
            next(c);
            return false;
        }
        if (c.step == 1)
        {
            if (inStep(c) < SETTLE_MS)
                return false;
            merchant::Probe cc = merchant::probe(fixture("C"));
            merchant::Probe d = merchant::probe(fixture("D"));
            ponlog::always(describe("test_detail", "C", fixture("C")));
            ponlog::always(describe("test_detail", "D", fixture("D")));
            check(c, "C_carried_resident", cc.residentBuilding
                && cc.residentsTemplate == SHOP_CLOTHES_HOLY && cc.faction == "The Holy Nation");
            check(c, "D_carried_resident", d.residentBuilding);
            // the preset once, not twice. A normal load of testpon1 has 43 and
            // 49 pieces; the preset the game builds again after the import
            // (populateBuilding) has no carpets and plain torch posts
            // instead of electrical ones (test 2026-12-10): 39 and 45
            check(c, "C_preset_once", cc.furniture >= 39 && cc.furniture <= 43
                && cc.itemGroups == 19);
            check(c, "D_preset_once", d.furniture >= 45 && d.furniture <= 49
                && d.shopCounters == 1 && d.itemGroups == 24);
            merchant::Probe a = merchant::probe(fixture("A"));
            merchant::Probe b = merchant::probe(fixture("B"));
            check(c, "A_player", a.valid && a.playerOwned);
            check(c, "B_player_3_pieces", b.valid && b.playerOwned && b.furniture == 3);
            next(c);
            return false;
        }
        // the refilled squads load, then their characters are made
        merchant::Probe wc = merchant::probe(fixture("C"));
        merchant::Probe wd = merchant::probe(fixture("D"));
        bool up = wc.residentsActive && wc.residentCount > 0 && wd.residentsActive
            && wd.residentCount > 0 && merchant::factoryIdle();
        if (!up && inStep(c) < RESIDENTS_TIMEOUT_MS)
            return false;
        merchant::Probe cc = merchant::probe(fixture("C"));
        merchant::Probe d = merchant::probe(fixture("D"));
        ponlog::always(describe("test_detail", "C", fixture("C")));
        ponlog::always(describe("test_detail", "D", fixture("D")));
        check(c, "C_residents", cc.residentsActive && cc.residentCount > 0);
        check(c, "D_residents", d.residentsActive && d.residentCount > 0);
        check(c, "C_offer_evict", cc.offerEvict);
        // carried from the old squads: D's package, C's 3 characters (a
        // trader and 2 guards in its platoon file)
        check(c, "D_ai_shop24", d.replacementAI == SHOP_24HR && d.currentPackage == SHOP_24HR,
            describe("test_detail", "D", fixture("D")));
        check(c, "C_3_residents", cc.residentCount == 3, describe("test_detail", "C", fixture("C")));
        // every piece the house's: carried ones and those the preset rebuilt
        check(c, "C_furniture_house_faction", cc.furniture > 0 && cc.furnitureForeign == 0);
        check(c, "D_furniture_house_faction", d.furniture > 0 && d.furnitureForeign == 0);
        merchant::Probe b = merchant::probe(fixture("B"));
        check(c, "B_furniture_player", b.furniture == 3 && b.furnitureForeign == 0);
        return true;
    }


    // testpon3workbuildings (a Holy farm village barracks squad, 'working
    // mines and farms', resident in H; player machines outdoors: well W,
    // stone mine M, ore drill O, vegetable farms F1 F2): for each resident
    // the game's own work search finds no player machine and ours
    // finds one of the player's outdoor machines (the game's may find a
    // machine of a neighbouring town when the resident stands in no town); the '-pretend'
    // goal's finder still never finds a player machine
    bool caseWorkMachines(Case& c)
    {
        Wait w = waitResidents(c, "H");
        if (w == WAITING)
            return false;
        // every squad homed at H (the building's residentSquad hand may name
        // a squad with no characters)
        Building* h = fixture("H");
        std::vector<Platoon*> homed;
        if (h && h->getFaction())
            squads::homedAt(h->getFaction(), h, homed);
        std::vector<Character*> members;
        for (size_t i = 0; i < homed.size(); ++i)
        {
            std::vector<Character*> some;
            squads::characters(homed[i], some);
            squads::Info info = squads::info(homed[i]);
            ponlog::always(LogLine("test_homed").i("index", static_cast<long>(i))
                .b("active", info.active).i("size", info.size)
                .i("characters", static_cast<long>(some.size())));
            members.insert(members.end(), some.begin(), some.end());
        }
        if (members.empty() && inStep(c) < 20000)
            return false;
        const char* machineNames[] = { "W", "M", "O", "F1", "F2" };
        std::vector<Building*> machines;
        for (size_t i = 0; i < sizeof(machineNames) / sizeof(machineNames[0]); ++i)
        {
            Building* m = fixture(machineNames[i]);
            ponlog::always(describe("test_machine", machineNames[i], m));
            if (m)
                machines.push_back(m);
        }
        int qualified = 0, gameFinds = 0, oursFinds = 0, oursMachine = 0, oursBad = 0;
        int pretendPlayer = 0, pretendFaults = 0;
        for (size_t i = 0; i < members.size(); ++i)
        {
            // the '-pretend' goal keeps the game's rule: never a player machine
            Building* pf = NULL;
            if (!work::pretendFind(members[i], &pf))
                ++pretendFaults;
            else if (pf && merchant::probe(pf).playerOwned)
                ++pretendPlayer;
            ponlog::always(LogLine("test_work_pretend").s("member", members[i]->getName())
                .s("found", pf ? merchant::probe(pf).name : std::string())
                .b("player", pf && merchant::probe(pf).playerOwned));
            {
                Building* ours = NULL;
                Building* original = NULL;
                bool q = work::findCheck(members[i], &ours, &original);
                merchant::Probe po = merchant::probe(ours);
                TownBase* cur = NULL;
                TownBase* home = NULL;
                work::towns(members[i], &cur, &home);
                ponlog::always(LogLine("test_work").s("member", members[i]->getName())
                    .s("current_town", cur ? cur->getName() : std::string())
                    .s("home_town", home ? home->getName() : std::string())
                    .b("current_is_home", cur && cur == home)
                    .b("qualifies", q)
                    .s("game", original ? merchant::probe(original).name : std::string())
                    .s("game_faction", original ? merchant::probe(original).faction : std::string())
                    .b("game_player_town", original && merchant::probe(original).inPlayerTown)
                    .s("ours", po.valid ? po.name : std::string())
                    .b("ours_player", po.playerOwned));
                if (!q)
                    continue;
                ++qualified;
                // the game's own search may find a building of another
                // town (around a resident standing in no town), never one
                // of the player's
                if (original && merchant::probe(original).playerOwned)
                    ++gameFinds;
                if (ours)
                {
                    ++oursFinds;
                    bool known = false;
                    for (size_t k = 0; k < machines.size(); ++k)
                        known = known || machines[k] == ours;
                    if (known)
                        ++oursMachine;
                    else
                        ++oursBad;
                }
            }
        }
        LogLine d("test_detail");
        d.s("case", c.name).i("members", static_cast<long>(members.size()))
            .i("machines", static_cast<long>(machines.size())).i("qualified", qualified)
            .i("game_finds", gameFinds).i("ours_finds", oursFinds)
            .i("ours_machine", oursMachine).i("ours_other", oursBad)
            .i("pretend_player", pretendPlayer).i("pretend_faults", pretendFaults);
        check(c, "machines_found", machines.size() >= 3, d);
        check(c, "residents_qualify", !members.empty() && qualified == static_cast<int>(members.size()), d);
        check(c, "game_finds_no_player_machine", gameFinds == 0, d);
        check(c, "ours_finds_machines", oursFinds > 0 && oursBad == 0, d);
        check(c, "pretend_no_player_machine", pretendFaults == 0 && pretendPlayer == 0, d);
        // the setting: through the game's entry point, a player machine
        // only with "Allow NPCs to work outdoor mines, farms, and wells" on
        bool was = g_settings.outdoorWork;
        int onPlayer = 0, offPlayer = 0, entryFaults = 0;
        for (size_t i = 0; i < members.size(); ++i)
        {
            Building* on = NULL;
            Building* off = NULL;
            g_settings.outdoorWork = true;
            bool okOn = work::entryFind(members[i], &on);
            g_settings.outdoorWork = false;
            bool okOff = work::entryFind(members[i], &off);
            if (!okOn || !okOff)
                ++entryFaults;
            if (on && merchant::probe(on).playerOwned)
                ++onPlayer;
            if (off && merchant::probe(off).playerOwned)
                ++offPlayer;
        }
        g_settings.outdoorWork = was;
        d.i("entry_on_player", onPlayer).i("entry_off_player", offPlayer)
            .i("entry_faults", entryFaults);
        check(c, "setting_on_finds_player_machine", entryFaults == 0 && onPlayer > 0, d);
        check(c, "setting_off_no_player_machine", entryFaults == 0 && offPlayer == 0, d);
        return true;
    }

    Case s_cases[] = {
        { "fixtures", caseFixtures, 0, 0, 0 },
        { "residents_load", caseResidentsLoad, 0, 0, 0 },
        { "ai_D", caseAiD, 0, 0, 0 },
        { "intruder", caseIntruder, 0, 0, 0 },
        { "intruder_walled", caseIntruderWalled, 0, 0, 0 },
        { "work_machines", caseWorkMachines, 0, 0, 0 },
        { "evict_C_far", caseEvictC, 0, 0, 0 },
        { "add_A_preset", caseAddA, 0, 0, 0 },
        { "add_B_none", caseAddBNone, 0, 0, 0 },
        { "gate_E", caseGateE, 0, 0, 0 },
        { "add_A_ai", caseAddAWithAi, 0, 0, 0 },
        { "import", caseImport, 0, 0, 0 },
    };
    const size_t CASE_COUNT = sizeof(s_cases) / sizeof(s_cases[0]);
    size_t s_caseIndex = 0;

    bool wanted(const char* name)
    {
        std::string list = "," + ini("cases", "all") + ",";
        // the import case needs an imported world, the others a loaded one
        if (std::string(name) == "import")
            return ini("import") == "1";
        // needs testpon2intruder (REF=test/testpon2intruder.ini): only when named
        if (std::string(name) == "intruder_walled")
            return list.find(",intruder_walled,") != std::string::npos;
        // needs testpon3workbuildings: only when named
        if (std::string(name) == "work_machines")
            return list.find(",work_machines,") != std::string::npos;
        if (ini("import") == "1")
            return list.find(std::string(",") + name + ",") != std::string::npos;
        return list == ",all," || list.find(std::string(",") + name + ",") != std::string::npos;
    }

    void runCases()
    {
        while (s_caseIndex < CASE_COUNT && !wanted(s_cases[s_caseIndex].name))
            ++s_caseIndex;
        if (s_caseIndex >= CASE_COUNT)
        {
            finish("all_cases");
            return;
        }
        Case& c = s_cases[s_caseIndex];
        if (s_current != &c)
        {
            s_current = &c;
            c.stepStart = GetTickCount();
            ponlog::always(LogLine("test_case_start").s("case", c.name));
        }
        bool over = c.run(c);
        if (!over)
            return;
        if (c.failures == 0)
            ++s_passed;
        else
            ++s_failed;
        ponlog::always(LogLine("test_case").s("case", c.name).b("ok", c.failures == 0)
            .i("failures", c.failures).i("ms", static_cast<long>(GetTickCount() - c.stepStart)));
        ++s_caseIndex;
    }

    // ---- loading the reference save from the mod folder

    std::string slashLike(const std::string& path, const std::string& like)
    {
        std::string out = path;
        bool trailing = !like.empty() && (like[like.size() - 1] == '\\'
            || like[like.size() - 1] == '/');
        if (!trailing && !out.empty() && out[out.size() - 1] == '\\')
            out.erase(out.size() - 1);
        return out;
    }

    void startLoad()
    {
        SaveManager* sm = SaveManager::getSingleton();
        if (!sm)
        {
            finish("no_save_manager");
            return;
        }
        std::string name = ini("save");
        std::string location = s_modDir + ini("location", "test") + "\\";
        ponlog::always(LogLine("test_load").s("save", name).s("location", location)
            .s("user_save_path", sm->userSavePath).s("local_save_path", sm->localSavePath)
            .b("exists", sm->saveExists(location, name))
            .b("exists_no_slash", sm->saveExists(slashLike(location, ""), name)));
        sm->load(name);
        std::string theirs = sm->location;
        sm->location = slashLike(location, theirs);
        ponlog::always(LogLine("test_load_set").s("their_location", theirs)
            .s("location", sm->location).s("name", sm->name).i("signal", sm->signal));
        if (ini("import") == "1")
        {
            // what SaveManager::import (0x47aa80) sets for SaveManager::execute
            // to call importGame. Flags: the import menu's tick boxes
            // (ImportGameMenu constructor 0x4808c0) | 2 (importPress):
            // 0x1 reset squad positions, 0x4 buildings, 0x8 research,
            // 0x10 dead NPCs, 0x20 relations. Default: every import option
            // on, positions kept
            sm->signal = 3;
            sm->flags = static_cast<int>(std::strtoul(ini("import_flags", "0x3e").c_str(), NULL, 0));
            ponlog::always(LogLine("test_import").s("name", sm->name)
                .s("location", sm->location).i("flags", sm->flags));
        }
        ponlog::flush();
        enter(LOADING);
    }

    void (*titleUpdate_orig)(TitleScreen*);
    void titleUpdate_hook(TitleScreen* self)
    {
        titleUpdate_orig(self);
        if (!s_on || s_phase != MENU)
            return;
        if (!s_titleFirst)
        {
            s_titleFirst = GetTickCount();
            ponlog::always(LogLine("test_title"));
        }
        if (GetTickCount() - s_titleFirst >= MENU_WAIT_MS)
            startLoad();
    }

    // never let test mode write a save of its own
    void holdAutosave()
    {
        SaveManager* sm = SaveManager::getSingleton();
        if (sm)
        {
            sm->pauseAutoSaveTimer = true;
            sm->autoSaveTimer = 0.0f;
        }
    }
}

namespace test
{
    bool active()
    {
        return s_on;
    }

    void install()
    {
        s_modDir = modDir();
        std::ifstream file((s_modDir + "pon_test.ini").c_str());
        // always logged: where the trigger file was looked for
        ponlog::always(LogLine("test_probe").s("dir", s_modDir).b("trigger", !!file));
        if (!file)
            return;
        std::string line;
        while (std::getline(file, line))
        {
            line = trim(line);
            if (line.empty() || line[0] == '#')
                continue;
            size_t eq = line.find('=');
            if (eq != std::string::npos)
                s_ini[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
        }
        s_on = true;
        s_runStart = GetTickCount();
        g_settings.debugLog = true;  // this run only: not saved
        readFixtures();
        ponlog::always(LogLine("test_mode").s("save", ini("save"))
            .s("location", ini("location", "test")).s("cases", ini("cases", "all"))
            .i("fixtures", static_cast<long>(s_fixtures.size())));
        installHook("TitleScreen::update", &TitleScreen::_NV_update, titleUpdate_hook,
            &titleUpdate_orig);
    }

    void frame()
    {
        if (!s_on || s_phase == DONE)
            return;
        holdAutosave();
        if (GetTickCount() - s_runStart > RUN_TIMEOUT_MS)
        {
            finish("run_timeout");
            return;
        }
        switch (s_phase)
        {
        case MENU:
            return;  // the title screen hook starts the load
        case LOADING:
        {
            SaveManager* sm = SaveManager::getSingleton();
            bool loaded = ou && ou->player && merchant::factoryIdle() && sm && sm->signal == 0;
            if (loaded)
            {
                ponlog::always(LogLine("test_loaded").i("ms", static_cast<long>(inPhase())));
                enter(SETTLE);
            }
            else if (inPhase() > LOAD_TIMEOUT_MS)
                finish("load_timeout");
            return;
        }
        case SETTLE:
            if (inPhase() >= SETTLE_MS)
                enter(CASES);
            return;
        case CASES:
            runCases();
            return;
        default:
            return;
        }
    }
}
