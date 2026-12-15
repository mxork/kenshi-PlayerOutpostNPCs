// The "Town squads" button (once "Visitor squads") over the game's town panel, and its window.
//
// The game's town panel is a TownPanel object (not in KenshiLib) held by
// MainBarGUI::townPanel (+0x128). From its constructor (0x7242e0, which looks
// up "OutpostNameEditBox", "OpenToPublicCheckBox", ...) and its handlers
// (0x721320 flips Town+0x380 "public"; 0x722230 calls the town's setName):
//   +0x00 Town* (the town shown), +0x10 the "TownPanel" widget,
//   +0x18 the name edit box, +0x20 the public tick box, then the bars.
// Our button is a sibling of that widget, just above it (nothing of the main
// bar's layout is there), so the game's own panel is left as it is.
#include "Visitors.h"

#include "Ai.h"
#include "Log.h"
#include "Settings.h"
#include "UiShared.h"

#include <kenshi/Faction.h>
#include <kenshi/Globals.h>
#include <kenshi/Town.h>
#include <kenshi/util/hand.h>
#include <kenshi/gui/ForgottenGUI.h>
#include <kenshi/gui/MainBarGUI.h>

#include <mygui/MyGUI_Button.h>
#include <mygui/MyGUI_ComboBox.h>
#include <mygui/MyGUI_Delegate.h>
#include <mygui/MyGUI_Gui.h>
#include <mygui/MyGUI_LayerManager.h>
#include <mygui/MyGUI_ListBox.h>
#include <mygui/MyGUI_ScrollView.h>
#include <mygui/MyGUI_TabControl.h>
#include <mygui/MyGUI_TabItem.h>
#include <mygui/MyGUI_RenderManager.h>
#include <mygui/MyGUI_TextBox.h>
#include <mygui/MyGUI_Widget.h>
#include <mygui/MyGUI_WidgetManager.h>
#include <mygui/MyGUI_Window.h>

#include <windows.h>

#include <algorithm>
#include <sstream>
#include <cstdio>
#include <string>
#include <vector>

namespace
{
    // ---- the button

    const char* const BUTTON_NAME = "PlayerOutpostNPCsVisitorButton";

    MyGUI::Button* s_button = NULL;
    MyGUI::Widget* s_panel = NULL;   // the panel widget the button was made for
    bool s_shown = false;
    bool s_loggedLayout = false;
    bool s_clicked = false;          // acted on in the next frame

    struct PanelView
    {
        Town* town;
        MyGUI::Widget* widget;
    };

    // read under SEH: the TownPanel layout comes from the decompile, not a header
    bool readPanel(PanelView& out)
    {
        out.town = NULL;
        out.widget = NULL;
        __try
        {
            if (!gui || !gui->mainbar)
                return false;
            char* panel = reinterpret_cast<char*>(gui->mainbar->townPanel);
            if (!panel)
                return false;
            out.town = *reinterpret_cast<Town**>(panel + 0x00);
            out.widget = *reinterpret_cast<MyGUI::Widget**>(panel + 0x10);
            return out.widget != NULL;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool isPlayerTown(TownBase* t)
    {
        Faction* f = t ? t->getFaction() : NULL;
        return f && f->isPlayer;
    }

    void onClick(MyGUI::Widget*)
    {
        s_clicked = true;
    }

    void hide()
    {
        if (s_button && s_shown)
            s_button->setVisible(false);
        s_shown = false;
    }

    void place(MyGUI::Widget* panel)
    {
        MyGUI::Widget* parent = panel->getParent();
        if (!parent)
            return;
        if (s_button && s_panel != panel)
        {
            // the main bar was rebuilt (new game, load): start again
            MyGUI::WidgetManager::getInstance().destroyWidget(s_button);
            s_button = NULL;
        }
        const MyGUI::IntCoord p = panel->getCoord();
        // a little smaller than first made (user, 2026-12-14): 16% of the
        // panel's height (was 21%), 80% of its width, centred
        const int height = p.height * 16 / 100;
        const int width = p.width * 80 / 100;
        const MyGUI::IntCoord at(p.left + (p.width - width) / 2,
            p.top - height - p.height * 2 / 100, width, height);
        if (!s_button)
        {
            s_button = parent->createWidget<MyGUI::Button>("Kenshi_Button1", at,
                MyGUI::Align::Default, BUTTON_NAME);
            s_button->setCaption("Town squads");
            s_button->eventMouseButtonClick += MyGUI::newDelegate(onClick);
            s_panel = panel;
        }
        else if (s_button->getCoord() != at)
            s_button->setCoord(at);
        if (!s_loggedLayout)
        {
            s_loggedLayout = true;
            ponlog::event(LogLine("visitor_button").s("panel", panel->getName())
                .i("panel_x", p.left).i("panel_y", p.top).i("panel_w", p.width)
                .i("panel_h", p.height).i("y", at.top).i("h", at.height));
        }
        if (!s_shown)
            s_button->setVisible(true);
        s_shown = true;
    }

    // ---- the window

    const int CHANCE_STEP = 10;      // 10%..100%
    const DWORD REFRESH_MS = 1000;   // the list (entries change on load)

    struct Window
    {
        MyGUI::Window* window;
        // one framed box per squad, with its own Remove on the right
        MyGUI::ScrollView* rows;
        std::vector<MyGUI::TextBox*> rowText;
        std::vector<MyGUI::Button*> rowRemove;
        int rowH, rowGap, removeW;
        MyGUI::ComboBox* faction;
        MyGUI::ComboBox* squad;
        MyGUI::ComboBox* ai;
        MyGUI::ComboBox* chance;  // the daily chance to replace a missing squad
        MyGUI::Button* add;
        MyGUI::Button* cancel;
        int buttonX[2], buttonW;   // Add and Close, as the picker places them
        MyGUI::Button* showAllied;
        MyGUI::Button* showNeutral;
        MyGUI::Button* showHostile;
        MyGUI::Button* showUnlisted;
        MyGUI::Button* showVisitors;
        MyGUI::Button* showRecruits;
        MyGUI::Button* showOthers;
        MyGUI::Button* showAllAi;
        // the chosen squad's composition, as the resident picker shows it
        MyGUI::ScrollView* composition;
        MyGUI::Widget* compositionRows;   // its content, rebuilt per squad
        int labelW, fieldX, row, pad, boxH;
        // for resizing the window to the composition
        MyGUI::TabControl* tabs;
        MyGUI::TabItem* listTab;   // its caption counts the entries
        int compTop;    // the composition's top in the Add tab
        int tabHeadH;   // the tab control's height above its sheets
        int frameH;     // the window's height around its client
        hand town;
        std::vector<visitors::Entry> shown;     // the list's rows
        std::vector<visitors::Choice> all;      // every choice the toggles allow
        std::vector<visitors::Choice> choices;  // the squad box's items (faction filter)
        std::vector<std::string> factions;      // the faction box's items ("" = any, first)
        std::vector<merchant::Option> aiOptions;  // the AI box's items ("" first)
        DWORD lastRefresh;
        bool addClicked, toggled;
        int removeRow;   // the row whose Remove was clicked, -1 for none
    };
    Window s_win;
    // the filters, kept while the game runs
    bool s_wantVisitors = true, s_wantRecruits = false, s_wantOthers = false;
    bool s_wantAllAi = false;
    // the faction toggles, as the resident picker's
    bool s_wantAllied = true, s_wantNeutral = true, s_wantHostile = false, s_wantUnlisted = false;
    std::string s_wantFaction;   // "" = any faction

    // destroyed in the next frame, not inside their own events
    std::vector<MyGUI::Widget*> s_toDestroy;

    TownBase* windowTown()
    {
        return s_win.window && s_win.town.isValid() ? s_win.town.getTown() : NULL;
    }

    void resetWindow()
    {
        s_win.window = NULL;
        s_win.rows = NULL;
        s_win.rowText.clear();
        s_win.rowRemove.clear();
        s_win.add = s_win.cancel = NULL;
        s_win.showVisitors = s_win.showRecruits = s_win.showOthers = s_win.showAllAi = NULL;
        s_win.showAllied = s_win.showNeutral = s_win.showHostile = s_win.showUnlisted = NULL;
        s_win.faction = s_win.squad = s_win.ai = s_win.chance = NULL;
        s_win.composition = NULL;
        s_win.compositionRows = NULL;
        s_win.tabs = NULL;
        s_win.listTab = NULL;
        s_win.town = hand();
        s_win.shown.clear();
        s_win.all.clear();
        s_win.choices.clear();
        s_win.factions.clear();
        s_win.aiOptions.clear();
        s_win.addClicked = s_win.toggled = false;
        s_win.removeRow = -1;
    }

    void closeNow()
    {
        if (!s_win.window)
            return;
        s_win.window->setVisible(false);
        s_toDestroy.push_back(s_win.window);
        resetWindow();
    }

    std::string rowText(TownBase* t, const visitors::Entry& e)
    {
        char tail[64];
        std::sprintf(tail, ": %d%% a day; AI: ", e.chance);
        return visitors::squadName(e.squad) + " - " + visitors::factionName(e.faction) + tail
            + visitors::aiLabel(e.squad, e.package);
    }

    void onRemoveRow(MyGUI::Widget* w);
    void showChance();
    MyGUI::TextBox* boxed(MyGUI::Widget* parent, int x, int y, int w, int h,
        const std::string& text);
    MyGUI::Button* button(MyGUI::Widget* parent, int x, int y, int w, int h,
        const std::string& caption, void (*handler)(MyGUI::Widget*));

    // the rows again when their number changed (destroyed next frame),
    // else only their text (an entry's AI or chance may change)
    void refreshList()
    {
        TownBase* t = windowTown();
        if (!s_win.rows || !t)
            return;
        s_win.shown = visitors::entries(t);
        size_t wanted = s_win.shown.size();
        if (s_win.listTab)
        {
            char caption[48];
            std::sprintf(caption, "Current squads (%d)", static_cast<int>(wanted));
            if (s_win.listTab->getCaption() != caption)
                s_win.listTab->setCaption(caption);
        }
        bool rebuild = s_win.rowText.size() != wanted;
        if (rebuild)
        {
            for (size_t i = 0; i < s_win.rowText.size(); ++i)
            {
                s_win.rowText[i]->setVisible(false);
                s_toDestroy.push_back(s_win.rowText[i]);
            }
            for (size_t i = 0; i < s_win.rowRemove.size(); ++i)
            {
                s_win.rowRemove[i]->setVisible(false);
                s_toDestroy.push_back(s_win.rowRemove[i]);
            }
            s_win.rowText.clear();
            s_win.rowRemove.clear();
            int cw = s_win.rows->getViewCoord().width;
            int pitch = s_win.rowH + s_win.rowGap;
            for (size_t i = 0; i < wanted; ++i)
            {
                int y = static_cast<int>(i) * pitch;
                int textW = cw - s_win.removeW - s_win.rowGap;
                s_win.rowText.push_back(boxed(s_win.rows, 0, y, textW, s_win.rowH, ""));
                int bh = s_win.rowH * 2 / 3;
                s_win.rowRemove.push_back(button(s_win.rows, cw - s_win.removeW,
                    y + (s_win.rowH - bh) / 2, s_win.removeW, bh, "Remove", onRemoveRow));
            }
            s_win.rows->setCanvasSize(cw, std::max(static_cast<int>(wanted) * pitch,
                s_win.rows->getViewCoord().height));
            // a list seen empty on a first load (user, 2026-12-14): what was built
            ponlog::event(LogLine("visitor_rows").i("rows", static_cast<long>(wanted))
                .i("view_w", cw).i("view_h", s_win.rows->getViewCoord().height)
                .b("tab_visible", s_win.rows->getInheritedVisible()));
        }
        for (size_t i = 0; i < s_win.shown.size() && i < s_win.rowText.size(); ++i)
        {
            std::string text = rowText(t, s_win.shown[i]);
            if (s_win.rowText[i]->getCaption() != text)
                s_win.rowText[i]->setCaption(text);
        }
        s_win.lastRefresh = GetTickCount();
    }

    MyGUI::TextBox* label(MyGUI::Widget* parent, int x, int y, int w, int h,
        const std::string& text);

    // the chosen squad's leader and a row per slot (role, character type,
    // the template's range), read only: the game's bar-squad call makes them
    void showComposition()
    {
        if (!s_win.composition)
            return;
        if (s_win.compositionRows)
        {
            s_win.compositionRows->setVisible(false);
            s_toDestroy.push_back(s_win.compositionRows);
            s_win.compositionRows = NULL;
        }
        size_t i = s_win.squad ? s_win.squad->getIndexSelected() : MyGUI::ITEM_NONE;
        std::string leader;
        std::vector<merchant::Slot> slots;
        if (i < s_win.choices.size())
            merchant::squadSlots(s_win.choices[i].squad, leader, slots);
        int line = s_win.boxH, gap = s_win.pad / 2, pad = s_win.pad;
        int rows = (leader.empty() ? 0 : 1) + static_cast<int>(slots.size());
        int height = std::max(1, rows) * (line + gap) - gap;
        // the window grows or shrinks to the composition; past the screen's
        // height the composition scrolls
        const MyGUI::IntSize& screen = MyGUI::RenderManager::getInstance().getViewSize();
        // below the composition: Add and Close
        int buttonsH = pad + s_win.row + pad;
        int roomH = screen.height - s_win.frameH - s_win.tabHeadH - s_win.compTop - buttonsH;
        int viewH = std::max(line, std::min(height, roomH));
        // never shorter than room for 5 rows of the Current squads tab
        int minSheetH = pad + 5 * (line + pad);
        int sheetH = std::max(minSheetH, s_win.compTop + viewH + buttonsH);
        MyGUI::IntCoord wc = s_win.window->getCoord();
        int winH = s_win.frameH + s_win.tabHeadH + sheetH;
        int top = std::max(0, std::min(wc.top, screen.height - winH));
        s_win.window->setCoord(wc.left, top, wc.width, winH);
        s_win.tabs->setSize(s_win.tabs->getWidth(), s_win.tabHeadH + sheetH);
        s_win.composition->setSize(s_win.composition->getWidth(), viewH);
        int buttonsY = sheetH - pad - s_win.row;
        if (s_win.add)
            s_win.add->setPosition(s_win.buttonX[0], buttonsY);
        if (s_win.cancel)
            s_win.cancel->setPosition(s_win.buttonX[1], buttonsY);
        if (s_win.rows)
            s_win.rows->setSize(s_win.rows->getWidth(), std::max(line, sheetH - 2 * pad));
        int cw = s_win.composition->getViewCoord().width;
        s_win.composition->setCanvasSize(cw, height);
        MyGUI::Widget* panel = s_win.composition->createWidget<MyGUI::Widget>("", 0, 0, cw,
            height, MyGUI::Align::Default);
        s_win.compositionRows = panel;
        int typeX = s_win.fieldX - pad;   // the field column (the view starts at pad)
        int rangeW = std::max(s_win.row * 3, cw / 8);
        int y = 0;
        if (!leader.empty())
        {
            label(panel, 0, y, s_win.labelW, line, "Leader");
            boxed(panel, typeX, y, cw - typeX, line, leader);
            y += line + gap;
        }
        for (size_t k = 0; k < slots.size(); ++k)
        {
            const merchant::Slot& sl = slots[k];
            label(panel, 0, y, s_win.labelW, line, sl.role);
            boxed(panel, typeX, y, cw - typeX - rangeW - pad, line, sl.label);
            char range[32];
            if (sl.low == sl.high)
                std::sprintf(range, "%d", sl.low);
            else
                std::sprintf(range, "%d-%d", sl.low, sl.high);
            boxed(panel, cw - rangeW, y, rangeW, line, range);
            y += line + gap;
        }
        if (rows == 0)
            boxed(panel, typeX, 0, cw - typeX, line,
                i < s_win.choices.size() ? "(nobody listed)" : "(no squad chosen)");
    }

    // the chosen squad's AI choices: "Squad default (its packages)" first
    void fillAi()
    {
        size_t i = s_win.squad ? s_win.squad->getIndexSelected() : MyGUI::ITEM_NONE;
        std::string squad = i < s_win.choices.size() ? s_win.choices[i].squad : "";
        int chosen = 0;
        ai::packageOptions(s_wantAllAi, squad, "", s_win.aiOptions, chosen);
        s_win.ai->removeAllItems();
        for (size_t k = 0; k < s_win.aiOptions.size(); ++k)
            s_win.ai->addItem(s_win.aiOptions[k].label);
        if (!s_win.aiOptions.empty())
            s_win.ai->setIndexSelected(0);
        s_win.ai->setEnabled(!squad.empty());
    }

    bool byFactionName(const std::string& a, const std::string& b)
    {
        return visitors::factionName(a) < visitors::factionName(b);
    }

    // the squad box: the choices of the chosen faction
    void fillSquads()
    {
        s_win.choices.clear();
        // a chosen faction's squads and the squads of no faction (those
        // only under a chosen faction: they take it)
        for (size_t i = 0; i < s_win.all.size(); ++i)
            if (s_win.all[i].faction.empty() ? !s_wantFaction.empty()
                : s_wantFaction.empty() || s_win.all[i].faction == s_wantFaction)
                s_win.choices.push_back(s_win.all[i]);
        s_win.squad->removeAllItems();
        for (size_t i = 0; i < s_win.choices.size(); ++i)
            s_win.squad->addItem(s_win.choices[i].label);
        if (!s_win.choices.empty())
            s_win.squad->setIndexSelected(0);
        s_win.add->setEnabled(!s_win.choices.empty());
        showChance();
        showComposition();
        fillAi();
    }

    // the faction box: "Any faction", then the factions of the choices the
    // toggles allow; keeps the chosen faction if it still has squads
    void fillChoices()
    {
        std::vector<visitors::Choice> kinds;
        visitors::choices(s_wantVisitors, s_wantRecruits, s_wantOthers, kinds, s_wantUnlisted);
        // the factions the relation toggles allow; squads of no faction
        // (only with unlisted) stay for whichever faction is chosen
        s_win.all.clear();
        for (size_t i = 0; i < kinds.size(); ++i)
        {
            int r = merchant::relationToPlayer(kinds[i].faction);
            if (kinds[i].faction.empty()
                || (r < 0 ? s_wantHostile : r > 0 ? s_wantAllied : s_wantNeutral))
                s_win.all.push_back(kinds[i]);
        }
        s_win.factions.clear();
        for (size_t i = 0; i < s_win.all.size(); ++i)
            if (!s_win.all[i].faction.empty()
                && std::find(s_win.factions.begin(), s_win.factions.end(), s_win.all[i].faction)
                    == s_win.factions.end())
                s_win.factions.push_back(s_win.all[i].faction);
        if (s_wantUnlisted)
        {
            // as the picker: every faction the relation toggles allow, also
            // those with no squads of their own (they get the factionless ones)
            merchant::FactionFilter ff;
            ff.allied = s_wantAllied;
            ff.neutral = s_wantNeutral;
            ff.hostile = s_wantHostile;
            ff.unlisted = true;
            std::vector<merchant::Option> every;
            int none = -1;
            merchant::factionOptions(ff, every, none);
            for (size_t i = 0; i < every.size(); ++i)
                if (std::find(s_win.factions.begin(), s_win.factions.end(), every[i].id)
                    == s_win.factions.end())
                    s_win.factions.push_back(every[i].id);
        }
        std::sort(s_win.factions.begin(), s_win.factions.end(), byFactionName);
        s_win.factions.insert(s_win.factions.begin(), std::string());
        if (std::find(s_win.factions.begin(), s_win.factions.end(), s_wantFaction)
            == s_win.factions.end())
            s_wantFaction.clear();
        s_win.faction->removeAllItems();
        size_t chosen = 0;
        for (size_t i = 0; i < s_win.factions.size(); ++i)
        {
            s_win.faction->addItem(i == 0 ? std::string("Any faction")
                : visitors::factionName(s_win.factions[i]));
            if (s_win.factions[i] == s_wantFaction)
                chosen = i;
        }
        s_win.faction->setIndexSelected(chosen);
        fillSquads();
    }

    void doAdd()
    {
        TownBase* t = windowTown();
        size_t i = s_win.squad->getIndexSelected();
        if (!t || i >= s_win.choices.size())
            return;
        const visitors::Choice& c = s_win.choices[i];
        visitors::Entry e;
        e.squad = c.squad;
        // a squad of no faction takes the chosen one
        e.faction = c.faction.empty() ? s_wantFaction : c.faction;
        // one squad per entry: entries keep their own squads, so the same
        // squad may be added again for more of it
        e.count = 1;
        size_t pi = s_win.chance ? s_win.chance->getIndexSelected() : MyGUI::ITEM_NONE;
        e.chance = pi == MyGUI::ITEM_NONE ? 100 : (static_cast<int>(pi) + 1) * CHANCE_STEP;
        size_t ai = s_win.ai->getIndexSelected();
        e.package = ai < s_win.aiOptions.size() ? s_win.aiOptions[ai].id : "";
        int made = visitors::add(t, e);
        ponlog::event(LogLine("visitor_add_ui").s("squad", e.squad).i("count", e.count)
            .i("chance", e.chance).i("made", made));
        refreshList();
    }

    void doRemove(size_t i)
    {
        TownBase* t = windowTown();
        if (!t || i >= s_win.shown.size())
            return;
        int removed = visitors::remove(t, s_win.shown[i].id);
        ponlog::event(LogLine("visitor_remove_ui").i("removed", removed));
        refreshList();
    }

    void onAdd(MyGUI::Widget*) { s_win.addClicked = true; }
    void onCancel(MyGUI::Widget*) { closeNow(); }
    void onRemoveRow(MyGUI::Widget* w)
    {
        for (size_t i = 0; i < s_win.rowRemove.size(); ++i)
            if (s_win.rowRemove[i] == w)
                s_win.removeRow = static_cast<int>(i);
    }
    void onWindowButton(MyGUI::Window*, const std::string& name)
    {
        if (name == "close")
            closeNow();
    }
    void onFactionChosen(MyGUI::ComboBox*, size_t i)
    {
        s_wantFaction = i < s_win.factions.size() ? s_win.factions[i] : std::string();
        fillSquads();
    }
    // the chance box at the chosen squad's bar chance (100% for squads in
    // no bar)
    void showChance()
    {
        size_t i = s_win.squad ? s_win.squad->getIndexSelected() : MyGUI::ITEM_NONE;
        if (!s_win.chance || i >= s_win.choices.size())
            return;
        int step = (std::min(100, std::max(CHANCE_STEP, s_win.choices[i].chance))
            + CHANCE_STEP / 2) / CHANCE_STEP;
        s_win.chance->setIndexSelected(std::max(1, step) - 1);
    }

    void onSquadChosen(MyGUI::ComboBox*, size_t)
    {
        showChance();
        showComposition();
        fillAi();
    }
    void onFilter(MyGUI::Widget* w)
    {
        MyGUI::Button* b = w->castType<MyGUI::Button>(false);
        if (!b)
            return;
        bool on = !b->getStateSelected();
        b->setStateSelected(on);
        if (b == s_win.showVisitors) s_wantVisitors = on;
        if (b == s_win.showRecruits) s_wantRecruits = on;
        if (b == s_win.showOthers) s_wantOthers = on;
        if (b == s_win.showAllied) s_wantAllied = on;
        if (b == s_win.showNeutral) s_wantNeutral = on;
        if (b == s_win.showHostile) s_wantHostile = on;
        if (b == s_win.showUnlisted) s_wantUnlisted = on;
        if (b == s_win.showAllAi)
        {
            s_wantAllAi = on;
            fillAi();
            return;
        }
        s_win.toggled = true;
    }

    MyGUI::TextBox* label(MyGUI::Widget* parent, int x, int y, int w, int h,
        const std::string& text)
    {
        MyGUI::TextBox* l = parent->createWidget<MyGUI::TextBox>("Kenshi_TextboxStandardText",
            x, y, w, h, MyGUI::Align::Default);
        l->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
        l->setCaption(text);
        return l;
    }

    // text that is not a label: in the game's framed box (its skin is 41 px
    // tall; its text area leaves 7 px above and 8 below)
    MyGUI::TextBox* boxed(MyGUI::Widget* parent, int x, int y, int w, int h,
        const std::string& text)
    {
        MyGUI::TextBox* l = parent->createWidget<MyGUI::TextBox>("Kenshi_GenericTextBoxFlat",
            x, y, w, h, MyGUI::Align::Default);
        l->setCaption(text);
        return l;
    }

    MyGUI::Button* tick(MyGUI::Widget* parent, int x, int y, int w, int h,
        const std::string& caption, bool on)
    {
        MyGUI::Button* b = parent->createWidget<MyGUI::Button>("Kenshi_TickButton1",
            x, y, w, h, MyGUI::Align::Default);
        b->setCaption(caption);
        b->setStateSelected(on);
        b->eventMouseButtonClick += MyGUI::newDelegate(onFilter);
        return b;
    }

    MyGUI::ComboBox* combo(MyGUI::Widget* parent, int x, int y, int w, int h)
    {
        MyGUI::ComboBox* c = parent->createWidget<MyGUI::ComboBox>("Kenshi_ComboBox",
            x, y, w, h, MyGUI::Align::Default);
        c->setComboModeDrop(true);
        c->setEditReadOnly(true);
        c->setMaxListLength(h * 14);
        return c;
    }

    MyGUI::Button* button(MyGUI::Widget* parent, int x, int y, int w, int h,
        const std::string& caption, void (*handler)(MyGUI::Widget*))
    {
        MyGUI::Button* b = parent->createWidget<MyGUI::Button>("Kenshi_Button1",
            x, y, w, h, MyGUI::Align::Default);
        b->setCaption(caption);
        b->eventMouseButtonClick += MyGUI::newDelegate(handler);
        return b;
    }

    // the width a label needs for its text (measured on a hidden probe)
    int textWidth(MyGUI::Widget* parent, const std::string& text, int row)
    {
        MyGUI::TextBox* probe = parent->createWidget<MyGUI::TextBox>(
            "Kenshi_TextboxStandardText", 0, 0, 2000, row, MyGUI::Align::Default);
        probe->setVisible(false);
        probe->setCaption(text);
        int w = probe->getTextSize().width
            + std::max(0, probe->getWidth() - probe->getTextRegion().width) + 4;
        MyGUI::Gui::getInstance().destroyWidget(probe);
        return w;
    }

    void open(TownBase* t)
    {
        closeNow();
        // the first window too: s_win starts zeroed, and removeRow 0 would
        // remove the first entry in the first frame (user, 2026-12-14: the
        // list emptied on first opening the window after a load)
        resetWindow();
        MyGUI::Gui* g = MyGUI::Gui::getInstancePtr();
        if (!g || !t)
            return;
        const MyGUI::IntSize& screen = MyGUI::RenderManager::getInstance().getViewSize();
        int row = std::max(26, screen.height * 28 / 1000);
        int pad = row / 3;
        int boxH = std::max(row + row / 2, 41);   // the framed box's height
        int w = pickerWindowWidth();
        // the Add tab sets the height: its rows and a composition with room
        // for a leader and 3 slots (more scroll); the tab buttons about 1.5
        // rows; the Current squads tab gets the same height
        int compH = 4 * (boxH + pad / 2) - pad / 2;
        int addH = pad
            + 2 * (row + pad)    // faction, squad
            + 4 * (row + pad)    // the four faction toggles
            + 3 * (row + pad)    // the three toggles
            + 2 * (row + pad)    // AI package, show all
            + row + 2 * pad      // chance
            + compH + pad        // composition (resized to the squad)
            + row + pad;         // add, cancel
        int tabsH = row * 3 / 2 + addH;
        int clientH = tabsH;
        MyGUI::Window* win = g->createWidget<MyGUI::Window>("Kenshi_WindowCX",
            0, 0, w, clientH + row * 2, MyGUI::Align::Default, "Window",
            "PlayerOutpostNPCsVisitors");
        win->setCaption("Town squads: " + t->getName());
        win->eventWindowButtonPressed += MyGUI::newDelegate(onWindowButton);
        s_win.window = win;
        s_win.town = hand(t);
        MyGUI::Widget* client = win->getClientWidget();
        int frameH = win->getHeight() - client->getHeight();
        int h = std::min(screen.height, clientH + frameH);
        win->setCoord((screen.width - w) / 2, std::max(0, (screen.height - h) / 2), w, h);
        int cw = client->getWidth();

        MyGUI::TabControl* tabs = client->createWidget<MyGUI::TabControl>("Kenshi_TabControl",
            0, 0, cw, tabsH, MyGUI::Align::Default);
        MyGUI::TabItem* addTab = tabs->addItem("Add squad");
        MyGUI::TabItem* listTab = tabs->addItem("Current squads");
        tabs->setIndexSelected(0);
        // the tab sheets' own size (the buttons above them come from the skin)
        int tw = addTab->getWidth();
        int th = addTab->getHeight();
        s_win.tabs = tabs;
        s_win.listTab = listTab;
        s_win.tabHeadH = tabsH - th;
        s_win.frameH = frameH;
        int fullW = tw - 2 * pad;

        // ---- Add squad: as the resident picker, a label column and the
        // fields right of it, toggles one per row in the field column
        MyGUI::Widget* at = addTab;
        int y = pad;
        int labelW = pickerLabelWidth(at);
        int fieldX = 2 * pad + labelW;
        int fieldW = tw - labelW - 3 * pad;
        label(at, pad, y, labelW, row, "Faction");
        s_win.faction = combo(at, fieldX, y, fieldW, row);
        s_win.faction->eventComboAccept += MyGUI::newDelegate(onFactionChosen);
        y += row + pad;
        s_win.showAllied = tick(at, fieldX, y, fieldW, row, "Allied factions", s_wantAllied);
        y += row + pad;
        s_win.showNeutral = tick(at, fieldX, y, fieldW, row, "Neutral factions", s_wantNeutral);
        y += row + pad;
        s_win.showHostile = tick(at, fieldX, y, fieldW, row, "Hostile factions", s_wantHostile);
        y += row + pad;
        s_win.showUnlisted = tick(at, fieldX, y, fieldW, row, "Unlisted factions",
            s_wantUnlisted);
        y += row + pad;
        label(at, pad, y, labelW, row, "Squad");
        s_win.squad = combo(at, fieldX, y, fieldW, row);
        s_win.squad->eventComboAccept += MyGUI::newDelegate(onSquadChosen);
        y += row + pad;
        s_win.showVisitors = tick(at, fieldX, y, fieldW, row, "Town squads", s_wantVisitors);
        y += row + pad;
        s_win.showRecruits = tick(at, fieldX, y, fieldW, row, "Unique recruits",
            s_wantRecruits);
        y += row + pad;
        s_win.showOthers = tick(at, fieldX, y, fieldW, row, "Other squads", s_wantOthers);
        y += row + pad;
        label(at, pad, y, labelW, row, "AI package");
        s_win.ai = combo(at, fieldX, y, fieldW, row);
        y += row + pad;
        s_win.showAllAi = tick(at, fieldX, y, fieldW, row, "SHOW ALL AI PACKAGES",
            s_wantAllAi);
        y += row + pad;

        // the daily chance to replace the squad once it is gone (set to the
        // squad's bar chance when a squad is chosen)
        // the label on one line; the box at the right end of the line
        const char* chanceText = "Chance to replenish per day";
        label(at, pad, y, textWidth(at, chanceText, row), row, chanceText);
        int chanceW = std::max(row * 3, fullW / 6);
        s_win.chance = combo(at, tw - pad - chanceW, y, chanceW, row);
        for (int p = CHANCE_STEP; p <= 100; p += CHANCE_STEP)
        {
            char text[16];
            std::sprintf(text, "%d%%", p);
            s_win.chance->addItem(text);
        }
        y += row + 2 * pad;

        // Add and Close where the picker has its buttons: a third of the
        // client's width each, either side of its middle (moved below the
        // composition as it resizes)
        int sheetLeft = addTab->getAbsoluteLeft() - client->getAbsoluteLeft();
        s_win.buttonW = cw / 3;
        s_win.buttonX[0] = cw / 2 - s_win.buttonW - pad / 2 - sheetLeft;
        s_win.buttonX[1] = cw / 2 + pad / 2 - sheetLeft;
        s_win.add = button(at, s_win.buttonX[0], y, s_win.buttonW, row, "Add", onAdd);
        s_win.cancel = button(at, s_win.buttonX[1], y, s_win.buttonW, row, "Close", onCancel);

        s_win.labelW = labelW;
        s_win.fieldX = fieldX;
        s_win.row = row;
        s_win.pad = pad;
        s_win.boxH = boxH;
        s_win.compTop = y;
        int restH = std::max(boxH, th - y - (pad + row + pad));
        s_win.composition = at->createWidget<MyGUI::ScrollView>("Kenshi_ScrollViewEmpty",
            pad, y, fullW, restH, MyGUI::Align::Default);
        s_win.composition->setVisibleHScroll(false);
        s_win.composition->setCanvasAlign(MyGUI::Align::Left | MyGUI::Align::Top);
        s_win.composition->setCanvasSize(fullW, restH);

        // ---- Current squads: one framed row each, Remove on the right
        int listH = std::max(boxH, th - 2 * pad);
        s_win.rows = listTab->createWidget<MyGUI::ScrollView>("Kenshi_ScrollViewEmpty",
            pad, pad, fullW, listH, MyGUI::Align::Default);
        s_win.rows->setVisibleHScroll(false);
        // a canvas shorter than the view is centred by default
        s_win.rows->setCanvasAlign(MyGUI::Align::Left | MyGUI::Align::Top);
        s_win.rows->setCanvasSize(fullW, listH);
        s_win.rowH = boxH;
        s_win.rowGap = pad;
        s_win.removeW = std::max(row * 4, textWidth(at, "Remove", row) + 2 * pad);

        ponlog::event(LogLine("visitor_window_layout").i("w", w).i("cw", cw).i("row", row)
            .i("box_h", boxH).i("tab_w", tw).i("tab_h", th).i("add_bottom", y)
            .i("client_h", client->getHeight()));

        fillChoices();
        refreshList();
        MyGUI::LayerManager::getInstance().upLayerItem(win);
        ponlog::event(LogLine("visitor_window_open").s("town", t->getName())
            .i("entries", static_cast<long>(s_win.shown.size()))
            .i("choices", static_cast<long>(s_win.choices.size())));
    }

    void windowFrame()
    {
        for (size_t i = 0; i < s_toDestroy.size(); ++i)
            MyGUI::Gui::getInstance().destroyWidget(s_toDestroy[i]);
        s_toDestroy.clear();
        if (!s_win.window)
            return;
        TownBase* t = windowTown();
        if (!t || !isPlayerTown(t))
        {
            // the town went (a load) or is no longer the player's
            closeNow();
            return;
        }
        if (s_win.toggled)
        {
            s_win.toggled = false;
            fillChoices();
        }
        if (s_win.addClicked)
        {
            s_win.addClicked = false;
            doAdd();
        }
        if (s_win.removeRow >= 0)
        {
            size_t i = static_cast<size_t>(s_win.removeRow);
            s_win.removeRow = -1;
            doRemove(i);
        }
        if (GetTickCount() - s_win.lastRefresh >= REFRESH_MS)
            refreshList();
    }
}

namespace visitors
{
    Town* panelTown()
    {
        PanelView v;
        if (!readPanel(v) || !v.widget->getVisible())
            return NULL;
        return v.town;
    }

    bool buttonShown()
    {
        return s_button && s_shown && s_button->getVisible();
    }

    void openWindow(TownBase* t)
    {
        open(t);
    }

    bool windowOpen()
    {
        return s_win.window != NULL;
    }

    int windowRows()
    {
        return s_win.window ? static_cast<int>(s_win.shown.size()) : -1;
    }

    bool closeWindow()
    {
        bool was = s_win.window != NULL;
        closeNow();
        return was;
    }

    void uiFrame()
    {
        PanelView v;
        bool on = g_settings.showVisitorButton && readPanel(v) && v.widget->getVisible()
            && isPlayerTown(v.town);
        if (s_clicked)
        {
            s_clicked = false;
            ponlog::event(LogLine("visitor_click").s("town", on ? v.town->getName() : ""));
            if (on)
                open(v.town);
        }
        if (on)
            place(v.widget);
        else
            hide();
        windowFrame();
    }
}
