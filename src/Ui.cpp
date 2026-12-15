#include <windows.h>
// "Add resident", "Evict" and "Resident AI": lines in the selected building's
// info panel; the picker and the Resident AI window; and the main loop.
#include "Ai.h"
#include "Hook.h"
#include "Merchant.h"
#include "Settings.h"
#include "Squads.h"
#include "Test.h"
#include "Visitors.h"
#include "Trace.h"
#include "UiShared.h"

#include <kenshi/Building/Building.h>
#include <kenshi/gui/DatapanelGUI.h>
#include <kenshi/gui/DataPanelLine.h>
#include <kenshi/GameData.h>
#include <kenshi/GameWorld.h>
#include <kenshi/Globals.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>

#include <mygui/MyGUI_Button.h>
#include <mygui/MyGUI_FontManager.h>
#include <mygui/MyGUI_IFont.h>
#include <mygui/MyGUI_ComboBox.h>
#include <mygui/MyGUI_ListBox.h>
#include <mygui/MyGUI_ScrollBar.h>
#include <mygui/MyGUI_TextBox.h>
#include <mygui/MyGUI_Window.h>
#include <mygui/MyGUI_Delegate.h>
#include <mygui/MyGUI_Gui.h>
#include <mygui/MyGUI_LayerManager.h>
#include <mygui/MyGUI_RenderManager.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace
{
    hand s_target; // the building the buttons act on

    // Tries three sources and logs which found it (first run: selectedObject
    // did not).
    Building* selectedBuilding()
    {
        if (!ou || !ou->player)
            return NULL;
        PlayerInterface* player = ou->player;
        Building* found = NULL;
        const char* source = "none";

        lektor<RootObject*> selected;
        player->getAllSelectedObjects(selected, BUILDING);
        if (selected.size() > 0 && selected[0])
        {
            found = static_cast<Building*>(selected[0]);
            source = "all_selected";
        }
        const hand& h = player->selectedObject;
        if (!found && h.isValid() && h.type == BUILDING)
        {
            found = h.getBuilding();
            source = "selected_object";
        }
        if (!found)
        {
            // the panel is refilled every few hundred ms while it shows
            Building* gui = lastGuiBuilding(1000);
            if (gui && player->isObjectSelected(gui))
            {
                found = gui;
                source = "gui_panel_selected";
            }
            else if (gui)
            {
                found = gui;
                source = "gui_panel";
            }
        }

        // Clicking a house selects its door (third run: the selected "Old
        // Storm House" had imADoor set, which Building::isFurnitureOrDoor
        // reads). DoorStuff::doorParentBuilding is the house; other
        // buildings return NULL.
        Building* door = NULL;
        if (found)
        {
            Building* parent = found->doorParentBuilding();
            if (parent)
            {
                door = found;
                found = parent;
            }
        }

        static std::string s_last;
        char key[160];
        std::sprintf(key, "%s/%p/%p/%u/%d/%u", source, static_cast<void*>(found),
            static_cast<void*>(door), h.index, static_cast<int>(h.type), selected.size());
        if (s_last != key)
        {
            s_last = key;
            ponlog::event(LogLine("selection").s("source", source)
                .s("building", found ? found->getName() : "").b("via_door", door != NULL)
                .i("all_selected", selected.size())
                .b("object_valid", h.isValid()).i("object_type", h.type)
                .b("panel", lastGuiBuilding(1000) != NULL));
        }
        return found;
    }

    Building* target()
    {
        return s_target.isValid() ? s_target.getBuilding() : NULL;
    }

    // ---- the picker: merchant type and interior preset

    struct Picker
    {
        MyGUI::Window* window;
        MyGUI::ComboBox* factionChoice;
        MyGUI::Button* showAllied;
        MyGUI::Button* showNeutral;
        MyGUI::Button* showHostile;
        MyGUI::Button* showUnlisted;  // factions the game's factions screen leaves out
        MyGUI::ComboBox* role;
        MyGUI::ComboBox* squad;
        MyGUI::ComboBox* preset;
        MyGUI::ComboBox* aiChoice;   // the resident squad's AI package
        MyGUI::Button* showAllAi;    // SHOW ALL AI PACKAGES: no filter
        MyGUI::Widget* composition;  // leader line and a slider per slot
        MyGUI::TextBox* leaderBox;
        std::string leader;          // "" when the squad has no leader
        MyGUI::Button* ok;
        MyGUI::Button* cancel;
        hand building;
        std::vector<merchant::Option> factions;
        std::vector<merchant::Option> roles;
        std::vector<merchant::Option> squads;
        std::vector<merchant::Option> presets;
        std::vector<merchant::Option> aiPackages;
        std::vector<merchant::Slot> slots;
        std::vector<MyGUI::ScrollBar*> sliders;
        std::vector<MyGUI::TextBox*> counts;
        // layout: column 1 (labels / roles) is labelW wide; every control
        // after it starts at fieldX, as the composition's column 2 does
        int row, pad, labelW, fieldW, top;
        int fieldX;
        int baseCw;  // the client width the window opens with (the minimum)
    };
    Picker s_picker;

    // Widgets are destroyed on the next frame, not inside their own events.
    std::vector<MyGUI::Widget*> s_toDestroy;

    void closePicker()
    {
        if (s_picker.window)
        {
            s_picker.window->setVisible(false);
            s_toDestroy.push_back(s_picker.window);
        }
        s_picker.window = NULL;
        s_picker.factionChoice = s_picker.role = s_picker.squad = s_picker.preset = NULL;
        s_picker.aiChoice = NULL;
        s_picker.showAllAi = NULL;
        s_picker.showAllied = s_picker.showNeutral = s_picker.showHostile = s_picker.ok = s_picker.cancel = NULL;
        s_picker.showUnlisted = NULL;
        s_picker.composition = NULL;
        s_picker.leaderBox = NULL;
        s_picker.sliders.clear();
        s_picker.counts.clear();
    }

    void destroyClosed()
    {
        for (size_t i = 0; i < s_toDestroy.size(); ++i)
            MyGUI::Gui::getInstance().destroyWidget(s_toDestroy[i]);
        s_toDestroy.clear();
    }

    size_t selected(MyGUI::ComboBox* c)
    {
        return c ? c->getIndexSelected() : MyGUI::ITEM_NONE;
    }

    std::string chosenFaction()
    {
        size_t f = selected(s_picker.factionChoice);
        return f < s_picker.factions.size() ? s_picker.factions[f].id : "";
    }

    int chosenRole()
    {
        size_t r = selected(s_picker.role);
        return r < s_picker.roles.size() ? std::atoi(s_picker.roles[r].id.c_str()) : 1;
    }

    void fill(MyGUI::ComboBox* c, const std::vector<merchant::Option>& options, int chosen)
    {
        if (!c)
            return;
        c->removeAllItems();
        for (size_t i = 0; i < options.size(); ++i)
            c->addItem(options[i].label);
        if (chosen >= 0 && static_cast<size_t>(chosen) < options.size())
            c->setIndexSelected(chosen);
    }

    MyGUI::TextBox* label(MyGUI::Widget* parent, int x, int y, int w, int h, const std::string& text);
    MyGUI::TextBox* boxed(MyGUI::Widget* parent, int x, int y, int w, int h,
        const std::string& text);

    // The width a widget of this skin needs to show the text whole: the
    // text's own size plus the skin's margins around its text area (a framed
    // box leaves 13 px each side). Measured on a throwaway widget.
    int fitWidth(MyGUI::Widget* parent, const char* skin, const std::string& text)
    {
        // (the Resident AI window measures with no picker open: row 0)
        MyGUI::TextBox* probe = parent->createWidget<MyGUI::TextBox>(skin, 0, 0, 2000,
            std::max(s_picker.row * 2, 60), MyGUI::Align::Default);
        probe->setVisible(false);
        probe->setCaption(text);
        int textW = probe->getTextSize().width;
        int margin = probe->getWidth() - probe->getTextRegion().width;
        MyGUI::Gui::getInstance().destroyWidget(probe);
        return textW + std::max(0, margin) + 4;
    }

    // the window at this client width; the controls above the composition
    // span from fieldX to the right edge, like its column 2 onwards
    void setClientSize(int cw, int clientH)
    {
        MyGUI::Widget* client = s_picker.window->getClientWidget();
        const MyGUI::IntCoord& win = s_picker.window->getCoord();
        int frameW = win.width - client->getWidth();
        int frameH = win.height - client->getHeight();
        const MyGUI::IntSize& screen = MyGUI::RenderManager::getInstance().getViewSize();
        int w = std::min(cw + frameW, screen.width);
        int h = clientH + frameH;
        s_picker.window->setCoord(std::max(0, (screen.width - w) / 2),
            std::max(0, (screen.height - h) / 2), w, h);
        cw = w - frameW;
        s_picker.fieldW = cw - s_picker.fieldX - s_picker.pad;
        MyGUI::Widget* fields[] = { s_picker.factionChoice, s_picker.showAllied,
            s_picker.showNeutral, s_picker.showHostile, s_picker.showUnlisted, s_picker.role,
            s_picker.squad,
            s_picker.preset, s_picker.aiChoice, s_picker.showAllAi };
        for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i)
            if (fields[i])
                fields[i]->setSize(s_picker.fieldW, s_picker.row);
    }

    std::string chosenFaction();

    // interiors labelled with how many towns of the faction place this squad
    // in a building with that interior
    void relabelPresets(const std::string& squadId)
    {
        if (!s_picker.preset)
            return;
        std::string faction = chosenFaction();
        // MyGUI's ComboBox::setItemNameAt clears the selection (and leaves the
        // shown text): read it first, select it again after (the Interior box
        // kept showing an old count, and OK found no interior chosen)
        size_t sel = s_picker.preset->getIndexSelected();
        for (size_t i = 0; i < s_picker.presets.size() && i < s_picker.preset->getItemCount();
            ++i)
        {
            const merchant::Option& o = s_picker.presets[i];
            if (o.id.empty())
                continue;  // NONE
            char n[24];
            std::sprintf(n, " (%d)", merchant::combinationCount(faction, squadId, o.id));
            s_picker.preset->setItemNameAt(i, o.label + n);
        }
        if (sel == MyGUI::ITEM_NONE || sel >= s_picker.preset->getItemCount())
            sel = 0;  // NONE
        s_picker.preset->setIndexSelected(sel);  // also refreshes the shown text
    }

    // slider position 0 = as the template decides, k = k - 1 characters
    int countAt(size_t slot)
    {
        if (slot >= s_picker.sliders.size() || !s_picker.sliders[slot])
            return -1;
        return static_cast<int>(s_picker.sliders[slot]->getScrollPosition()) - 1;
    }

    // the chosen count; "default" while the template decides
    void showCount(size_t slot)
    {
        if (slot >= s_picker.counts.size())
            return;
        int n = countAt(slot);
        char text[16] = "default";
        if (n >= 0)
            std::sprintf(text, "%d", n);
        s_picker.counts[slot]->setCaption(text);
    }

    bool fontDraws(MyGUI::TextBox* box, const std::string& utf8);

    const char* const REGENERATES_NOTE =
        "This squad regenerates: the sizes set here will not be preserved.";

    // A squad without a leader needs a member: some member slot set above 0,
    // or left to a template that can make one.
    bool someoneToMake()
    {
        if (!s_picker.leader.empty())
            return true;
        for (size_t i = 0; i < s_picker.slots.size(); ++i)
        {
            if (!s_picker.slots[i].member)
                continue;
            int n = countAt(i);
            if (n > 0 || (n < 0 && s_picker.slots[i].high > 0))
                return true;
        }
        return false;
    }

    // the leader line (squads with a leader only), and Add only while
    // someone would be made
    void showLeader()
    {
        if (s_picker.ok)
            s_picker.ok->setEnabled(someoneToMake());
        if (!s_picker.leaderBox)
            return;
        s_picker.leaderBox->setCaption(s_picker.leader);
        if (!fontDraws(s_picker.leaderBox, s_picker.leader))
            s_picker.leaderBox->setCaption("(name not in the font)");
    }

    void onCountMoved(MyGUI::ScrollBar* sender, size_t)
    {
        for (size_t i = 0; i < s_picker.sliders.size(); ++i)
            if (s_picker.sliders[i] == sender)
                showCount(i);
        showLeader();
    }

    // the leader line and a row per slot, then the buttons; resizes the window
    // A name the box's font cannot draw shows nothing (run 18: Adventurer
    // Mechanical Shop's squad member was named in Chinese by an installed
    // mod; the game's fonts have no such glyphs). The font gives its
    // substitute glyph for a code point it lacks.
    bool fontDraws(MyGUI::TextBox* box, const std::string& utf8)
    {
        MyGUI::IFont* font = MyGUI::FontManager::getInstance().getByName(box->getFontName());
        if (!font)
            return true;
        MyGUI::GlyphInfo* missing = font->getGlyphInfo(MyGUI::FontCodeType::NotDefined);
        const MyGUI::UString::utf32string& text = MyGUI::UString(utf8).asUTF32();
        for (size_t i = 0; i < text.size(); ++i)
            if (text[i] > 127 && font->getGlyphInfo(text[i]) == missing)
                return false;
        return true;
    }

    void buildComposition(const std::string& squadId)
    {
        if (!s_picker.window)
            return;
        if (s_picker.composition)
        {
            s_picker.composition->setVisible(false);
            s_toDestroy.push_back(s_picker.composition);
        }
        s_picker.leaderBox = NULL;
        s_picker.sliders.clear();
        s_picker.counts.clear();
        std::string& leader = s_picker.leader;
        merchant::squadSlots(squadId, leader, s_picker.slots);

        MyGUI::Widget* client = s_picker.window->getClientWidget();
        int row = s_picker.row, pad = s_picker.pad, labelW = s_picker.labelW;
        // rows as tall as the framed box's skin (41 px; its text area leaves
        // 7 px above and 8 below, so shorter rows clip the text away)
        int line = std::max(row + row / 2, 41);
        int sliderH = std::min(line, 34);
        // no leader row for a squad without one (a member leads)
        // and a note under the sliders for a squad that regenerates
        bool regenerates = merchant::squadRegenerates(squadId);
        int rows = (leader.empty() ? 0 : 1) + static_cast<int>(s_picker.slots.size())
            + (regenerates ? 1 : 0);
        int height = rows * (line + pad / 2);
        // columns: role (labelW, as the labels above), character type, slider,
        // count; widths from the texts, the window widened to fit them (a
        // framed box too narrow for its text shows nothing)
        const char* box = "Kenshi_GenericTextBoxFlat";
        int countW = fitWidth(client, box, "default");
        int typeW = fitWidth(client, box, "(none)");
        for (size_t i = 0; i < s_picker.slots.size(); ++i)
            typeW = std::max(typeW, fitWidth(client, box, s_picker.slots[i].label));
        int leaderW = leader.empty() ? 0 : fitWidth(client, box, leader);
        int sliderW = s_picker.baseCw / 3;
        int typeX = s_picker.fieldX;
        int need = std::max(typeX + typeW + pad + sliderW + pad + countW + pad,
            typeX + leaderW + pad);
        if (regenerates)
            need = std::max(need, pad + fitWidth(client, "Kenshi_TextboxStandardText",
                REGENERATES_NOTE) + pad);
        int buttonsY = s_picker.top + height + pad;
        setClientSize(std::max(s_picker.baseCw, need), buttonsY + row + pad);
        int cw = client->getWidth();
        int sliderX = cw - pad - countW - pad - sliderW;
        typeW = sliderX - pad - typeX;  // any extra width goes to the type
        MyGUI::Widget* panel = client->createWidget<MyGUI::Widget>("", 0, s_picker.top,
            cw, height, MyGUI::Align::Default);
        s_picker.composition = panel;
        int y = 0;
        if (!leader.empty())
        {
            label(panel, pad, y, labelW, line, "Leader");
            s_picker.leaderBox = boxed(panel, typeX, y, cw - typeX - pad, line, "");
            y += line + pad / 2;
        }
        for (size_t i = 0; i < s_picker.slots.size(); ++i)
        {
            const merchant::Slot& s = s_picker.slots[i];
            label(panel, pad, y, labelW, line, s.role);
            MyGUI::TextBox* type = boxed(panel, typeX, y, typeW, line, s.label);
            bool drawn = fontDraws(type, s.label);
            if (!drawn)
                type->setCaption(s.id.empty() ? "(name not in the font)" : s.id);
            // run 18: a type showed empty; what the box holds and how big
            ponlog::event(LogLine("composition_row").s("squad", squadId).s("role", s.role)
                .s("label", s.label).i("box_w", type->getWidth()).i("box_h", type->getHeight())
                .i("text_w", type->getTextSize().width).i("text_h", type->getTextSize().height)
                .i("region_w", type->getTextRegion().width)
                .i("region_h", type->getTextRegion().height)
                .b("visible", type->getInheritedVisible()).b("font_draws", drawn));
            // the game's horizontal slider (Kenshi_BehaviorSlider is drawn
            // vertically whatever the alignment); position 0 = the template
            MyGUI::ScrollBar* bar = panel->createWidget<MyGUI::ScrollBar>("Kenshi_SliderHBig",
                sliderX, y + (line - sliderH) / 2, sliderW, sliderH, MyGUI::Align::Default);
            bar->setScrollRange(static_cast<size_t>(s.high) + 2);
            bar->setScrollPage(1);
            bar->setTrackSize(std::max(10, row));
            bar->setScrollPosition(0);
            bar->eventScrollChangePosition += MyGUI::newDelegate(onCountMoved);
            s_picker.sliders.push_back(bar);
            s_picker.counts.push_back(boxed(panel, sliderX + sliderW + pad, y, countW, line, ""));
            showCount(i);
            y += line + pad / 2;
        }
        if (regenerates)
        {
            label(panel, pad, y, cw - 2 * pad, line, REGENERATES_NOTE);
            y += line + pad / 2;
        }

        showLeader();
        int bw = cw / 3;
        if (s_picker.ok)
            s_picker.ok->setPosition(cw / 2 - bw - pad / 2, buttonsY);
        if (s_picker.cancel)
            s_picker.cancel->setPosition(cw / 2 + pad / 2, buttonsY);
    }

    std::string chosenAi()
    {
        size_t a = selected(s_picker.aiChoice);
        return a < s_picker.aiPackages.size() ? s_picker.aiPackages[a].id : "";
    }

    // the AI packages (the default's label names the squad's own), keeping
    // the chosen one
    void refillAi()
    {
        if (!s_picker.aiChoice)
            return;
        size_t s = selected(s_picker.squad);
        std::string squad = s < s_picker.squads.size() ? s_picker.squads[s].id : "";
        bool all = s_picker.showAllAi && s_picker.showAllAi->getStateSelected();
        int chosen = 0;
        ai::packageOptions(all, squad, chosenAi(), s_picker.aiPackages, chosen);
        fill(s_picker.aiChoice, s_picker.aiPackages, chosen);
    }

    void onAiToggled(MyGUI::Widget* sender)
    {
        MyGUI::Button* b = sender ? sender->castType<MyGUI::Button>(false) : NULL;
        if (!b)
            return;
        b->setStateSelected(!b->getStateSelected());
        refillAi();
    }

    // a new merchant: its composition, and its own preset if the house has it
    void squadChanged()
    {
        size_t i = selected(s_picker.squad);
        if (i >= s_picker.squads.size())
            return;
        refillAi();
        buildComposition(s_picker.squads[i].id);
        relabelPresets(s_picker.squads[i].id);
        int preset = merchant::compatiblePreset(s_picker.squads[i].id, s_picker.presets);
        if (preset >= 0 && s_picker.preset)
            s_picker.preset->setIndexSelected(preset);
    }

    void onSquadChosen(MyGUI::ComboBox*, size_t)
    {
        squadChanged();
    }

    int indexOf(const std::vector<merchant::Option>& options, const std::string& id)
    {
        for (size_t i = 0; i < options.size(); ++i)
            if (options[i].id == id)
                return static_cast<int>(i);
        return -1;
    }

    // the merchants for the chosen faction, keeping the current one if listed
    void refillSquads()
    {
        size_t s = selected(s_picker.squad);
        std::string keep = s < s_picker.squads.size() ? s_picker.squads[s].id : "";
        int chosen = -1;
        merchant::squadOptions(chosenFaction(), chosenRole(), s_picker.squads, chosen);
        int kept = keep.empty() ? -1 : indexOf(s_picker.squads, keep);
        fill(s_picker.squad, s_picker.squads, kept >= 0 ? kept : chosen);
        squadChanged();
    }

    // the roles the chosen faction has squads for, keeping the current one
    void refillRoles()
    {
        size_t r = selected(s_picker.role);
        std::string keep = r < s_picker.roles.size() ? s_picker.roles[r].id : "";
        int chosen = -1;
        merchant::designationOptions(chosenFaction(), s_picker.roles, chosen);
        int kept = keep.empty() ? -1 : indexOf(s_picker.roles, keep);
        fill(s_picker.role, s_picker.roles, kept >= 0 ? kept : chosen);
        refillSquads();
    }

    void onRoleChosen(MyGUI::ComboBox*, size_t)
    {
        refillSquads();
    }

    bool ticked(MyGUI::Button* b)
    {
        return b && b->getStateSelected();
    }

    void refillFactions()
    {
        std::string keep = chosenFaction();
        int chosen = -1;
        merchant::FactionFilter filter;
        filter.allied = ticked(s_picker.showAllied);
        filter.neutral = ticked(s_picker.showNeutral);
        filter.hostile = ticked(s_picker.showHostile);
        filter.unlisted = ticked(s_picker.showUnlisted);
        merchant::factionOptions(filter, s_picker.factions, chosen);
        int kept = keep.empty() ? -1 : indexOf(s_picker.factions, keep);
        fill(s_picker.factionChoice, s_picker.factions, kept >= 0 ? kept : chosen);
        refillRoles();
    }

    void onFactionChosen(MyGUI::ComboBox*, size_t)
    {
        refillRoles();
    }

    void onToggled(MyGUI::Widget* sender)
    {
        MyGUI::Button* b = sender ? sender->castType<MyGUI::Button>(false) : NULL;
        if (!b)
            return;
        b->setStateSelected(!b->getStateSelected());
        refillFactions();
    }

    void onPickerOk(MyGUI::Widget*)
    {
        size_t s = selected(s_picker.squad);
        size_t p = selected(s_picker.preset);
        std::vector<int> counts;
        std::string countsText;
        for (size_t i = 0; i < s_picker.sliders.size(); ++i)
        {
            counts.push_back(countAt(i));
            char n[16];
            std::sprintf(n, "%s%d", i ? "," : "", counts.back());
            countsText += n;
        }
        Building* b = s_picker.building.isValid() ? s_picker.building.getBuilding() : NULL;
        bool ok = b && merchant::offerAdd(b) && s < s_picker.squads.size()
            && p < s_picker.presets.size() && someoneToMake();
        ponlog::event(LogLine("picker_ok").b("ok", ok)
            .s("squad", s < s_picker.squads.size() ? s_picker.squads[s].id : "")
            .s("preset", p < s_picker.presets.size() ? s_picker.presets[p].id : "")
            .s("counts", countsText).s("faction", chosenFaction()).i("designation", chosenRole())
            .s("ai", chosenAi()));
        if (ok)
        {
            std::string squad = s_picker.squads[s].id;
            std::string faction = chosenFaction();
            std::string preset = s_picker.presets[p].id;
            std::string aiPackage = chosenAi();
            int role = chosenRole();
            closePicker();
            merchant::add(b, squad, preset, counts, faction, role, aiPackage);
        }
        else
            closePicker();
    }

    void onPickerCancel(MyGUI::Widget*)
    {
        closePicker();
    }

    void onPickerWindowButton(MyGUI::Window*, const std::string& name)
    {
        if (name == "close")
            closePicker();
    }

    // text in the game's framed box (as sparring-xp-limit's options window)
    MyGUI::TextBox* boxed(MyGUI::Widget* parent, int x, int y, int w, int h,
        const std::string& text)
    {
        MyGUI::TextBox* l = parent->createWidget<MyGUI::TextBox>("Kenshi_GenericTextBoxFlat",
            x, y, w, h, MyGUI::Align::Default);
        l->setCaption(text);
        return l;
    }

    MyGUI::TextBox* label(MyGUI::Widget* parent, int x, int y, int w, int h, const std::string& text)
    {
        MyGUI::TextBox* l = parent->createWidget<MyGUI::TextBox>("Kenshi_TextboxStandardText",
            x, y, w, h, MyGUI::Align::Default);
        l->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
        l->setCaption(text);
        return l;
    }

    MyGUI::ComboBox* combo(MyGUI::Widget* parent, int x, int y, int w, int h,
        const std::vector<merchant::Option>& options, int chosen)
    {
        MyGUI::ComboBox* c = parent->createWidget<MyGUI::ComboBox>("Kenshi_ComboBox",
            x, y, w, h, MyGUI::Align::Default);
        c->setComboModeDrop(true);
        c->setEditReadOnly(true);
        c->setMaxListLength(h * 14);
        for (size_t i = 0; i < options.size(); ++i)
            c->addItem(options[i].label);
        if (chosen >= 0 && static_cast<size_t>(chosen) < options.size())
            c->setIndexSelected(chosen);
        return c;
    }

    MyGUI::Button* tick(MyGUI::Widget* parent, int x, int y, int w, int h,
        const std::string& text, bool on)
    {
        MyGUI::Button* b = parent->createWidget<MyGUI::Button>("Kenshi_TickButton1",
            x, y, w, h, MyGUI::Align::Default);
        b->setCaption(text);
        b->setStateSelected(on);
        b->eventMouseButtonClick += MyGUI::newDelegate(onToggled);
        return b;
    }

    void closeAiWindow();
    void closeTransfer();

    // factions the game's own factions screen does not list: "not real"
    // ones, the generation template, and (in the picker) those with no
    // squads placed or of their own
    const char* const UNLISTED_CAPTION = "Unlisted factions";

    void openPicker(Building* b)
    {
        closePicker();
        closeAiWindow();
        closeTransfer();
        MyGUI::Gui* gui = MyGUI::Gui::getInstancePtr();
        if (!gui || !b)
            return;
        int presetChosen = 0;
        s_picker.factions.clear();
        s_picker.squads.clear();
        merchant::presetOptions(b, s_picker.presets, presetChosen);
        s_picker.building = hand(b);

        const MyGUI::IntSize& screen = MyGUI::RenderManager::getInstance().getViewSize();
        int w = pickerWindowWidth();
        int row = std::max(26, screen.height * 28 / 1000);
        int h = row * 10;
        MyGUI::Window* win = gui->createWidget<MyGUI::Window>("Kenshi_WindowCX",
            (screen.width - w) / 2, (screen.height - h) / 2, w, h, MyGUI::Align::Default,
            "Window", "PlayerOutpostNPCsPicker");
        win->setCaption("Add resident: " + b->getName());
        win->eventWindowButtonPressed += MyGUI::newDelegate(onPickerWindowButton);
        s_picker.window = win;

        MyGUI::Widget* client = win->getClientWidget();
        int cw = client->getWidth();
        int pad = row / 3;
        s_picker.row = row;
        s_picker.pad = pad;
        int labelW = pickerLabelWidth(client);
        int fieldW = cw - labelW - 3 * pad;
        s_picker.labelW = labelW;
        s_picker.fieldW = fieldW;
        s_picker.fieldX = 2 * pad + labelW;
        s_picker.baseCw = cw;
        int y = pad;
        label(client, pad, y, labelW, row, "Faction");
        s_picker.factionChoice = combo(client, 2 * pad + labelW, y, fieldW, row,
            s_picker.factions, -1);
        s_picker.factionChoice->eventComboAccept += MyGUI::newDelegate(onFactionChosen);
        y += row + pad;
        s_picker.showAllied = tick(client, 2 * pad + labelW, y, fieldW, row,
            "Allied factions", true);
        y += row + pad;
        s_picker.showNeutral = tick(client, 2 * pad + labelW, y, fieldW, row,
            "Neutral factions", true);
        y += row + pad;
        s_picker.showHostile = tick(client, 2 * pad + labelW, y, fieldW, row,
            "Hostile factions", false);
        y += row + pad;
        s_picker.showUnlisted = tick(client, 2 * pad + labelW, y, fieldW, row,
            UNLISTED_CAPTION, false);
        y += row + pad;
        label(client, pad, y, labelW, row, "Building");
        s_picker.role = combo(client, 2 * pad + labelW, y, fieldW, row, s_picker.roles, -1);
        s_picker.role->eventComboAccept += MyGUI::newDelegate(onRoleChosen);
        y += row + pad;
        label(client, pad, y, labelW, row, "Squad");
        s_picker.squad = combo(client, 2 * pad + labelW, y, fieldW, row, s_picker.squads, -1);
        s_picker.squad->eventComboAccept += MyGUI::newDelegate(onSquadChosen);
        y += row + pad;
        label(client, pad, y, labelW, row, "Interior");
        s_picker.preset = combo(client, 2 * pad + labelW, y, fieldW, row, s_picker.presets,
            presetChosen);
        y += row + pad;
        label(client, pad, y, labelW, row, "AI package");
        s_picker.aiChoice = combo(client, 2 * pad + labelW, y, fieldW, row, s_picker.aiPackages,
            -1);
        y += row + pad;
        s_picker.showAllAi = tick(client, 2 * pad + labelW, y, fieldW, row,
            "SHOW ALL AI PACKAGES", false);
        s_picker.showAllAi->eventMouseButtonClick -= MyGUI::newDelegate(onToggled);
        s_picker.showAllAi->eventMouseButtonClick += MyGUI::newDelegate(onAiToggled);
        y += row + 2 * pad;
        s_picker.top = y;
        int bw = cw / 3;
        s_picker.ok = client->createWidget<MyGUI::Button>("Kenshi_Button1",
            cw / 2 - bw - pad / 2, y, bw, row, MyGUI::Align::Default);
        s_picker.ok->setCaption("Add");
        s_picker.ok->eventMouseButtonClick += MyGUI::newDelegate(onPickerOk);
        s_picker.cancel = client->createWidget<MyGUI::Button>("Kenshi_Button1",
            cw / 2 + pad / 2, y, bw, row, MyGUI::Align::Default);
        s_picker.cancel->setCaption("Cancel");
        s_picker.cancel->eventMouseButtonClick += MyGUI::newDelegate(onPickerCancel);
        refillFactions();
        MyGUI::LayerManager::getInstance().upLayerItem(win);
        ponlog::event(LogLine("picker_open").s("building", b->getName())
            .i("factions", static_cast<long>(s_picker.factions.size()))
            .i("squads", static_cast<long>(s_picker.squads.size()))
            .i("presets", static_cast<long>(s_picker.presets.size() - 1)));
    }

    // ---- the Resident AI window: the resident squad's package, chosen from
    // the same list as the picker's, with what each package does

    struct AiWindow
    {
        MyGUI::Window* window;
        MyGUI::TextBox* squadBox;
        MyGUI::TextBox* runningBox;
        MyGUI::ComboBox* choice;
        MyGUI::Button* showAll;
        MyGUI::ListBox* goals;
        MyGUI::Button* apply;
        MyGUI::Button* close;
        hand building;
        std::string squadId;  // the resident squad's template
        std::vector<merchant::Option> packages;
    };
    AiWindow s_ai;

    void closeAiWindow()
    {
        if (s_ai.window)
        {
            s_ai.window->setVisible(false);
            s_toDestroy.push_back(s_ai.window);
        }
        s_ai.window = NULL;
        s_ai.squadBox = s_ai.runningBox = NULL;
        s_ai.choice = NULL;
        s_ai.showAll = s_ai.apply = s_ai.close = NULL;
        s_ai.goals = NULL;
    }

    Platoon* aiSquad()
    {
        Building* b = s_ai.building.isValid() ? s_ai.building.getBuilding() : NULL;
        return b && merchant::offerAiEdit(b) ? ai::residentSquad(b) : NULL;
    }

    std::string aiChosen()
    {
        size_t i = selected(s_ai.choice);
        return i < s_ai.packages.size() ? s_ai.packages[i].id : "";
    }

    // what the squad has now: its chosen package (or its template's) and the
    // one running
    void showAiState()
    {
        Platoon* p = aiSquad();
        if (!s_ai.runningBox)
            return;
        if (!p)
        {
            s_ai.runningBox->setCaption("(no resident squad)");
            if (s_ai.apply)
                s_ai.apply->setEnabled(false);
            return;
        }
        std::string chosen = squads::replacementAI(p);
        std::string running = squads::currentPackage(p);
        std::string text = ai::packageName(chosen);
        if (!running.empty() && running != chosen)
            text += ", running " + ai::packageName(running);
        s_ai.runningBox->setCaption(text);
    }

    void showGoals()
    {
        if (!s_ai.goals)
            return;
        std::vector<ai::Line> lines;
        ai::goalLines(aiChosen(), s_ai.squadId, lines);
        s_ai.goals->removeAllItems();
        for (size_t i = 0; i < lines.size(); ++i)
        {
            std::string text = lines[i].text;
            if (lines[i].kind == ai::Line::ROLE)
            {
                if (i)
                    s_ai.goals->addItem("");
                for (size_t c = 0; c < text.size(); ++c)
                    text[c] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[c])));
            }
            s_ai.goals->addItem(text);
        }
        s_ai.goals->beginToItemFirst();
    }

    void refillAiWindow(const std::string& keep)
    {
        bool all = s_ai.showAll && s_ai.showAll->getStateSelected();
        int chosen = 0;
        ai::packageOptions(all, s_ai.squadId, keep, s_ai.packages, chosen);
        fill(s_ai.choice, s_ai.packages, chosen);
        showGoals();
    }

    void onAiWindowChosen(MyGUI::ComboBox*, size_t)
    {
        showGoals();
    }

    void onAiWindowToggled(MyGUI::Widget* sender)
    {
        MyGUI::Button* b = sender ? sender->castType<MyGUI::Button>(false) : NULL;
        if (!b)
            return;
        b->setStateSelected(!b->getStateSelected());
        refillAiWindow(aiChosen());
    }

    void onAiApply(MyGUI::Widget*)
    {
        Platoon* p = aiSquad();
        std::string id = aiChosen();
        ponlog::event(LogLine("ai_window_apply").b("squad", p != NULL).s("package", id)
            .s("before", p ? squads::replacementAI(p) : ""));
        if (p)
            ai::apply(p, id);
        showAiState();
    }

    void onAiClose(MyGUI::Widget*)
    {
        closeAiWindow();
    }

    void onAiWindowButton(MyGUI::Window*, const std::string& name)
    {
        if (name == "close")
            closeAiWindow();
    }

    void openAiWindow(Building* b)
    {
        closeAiWindow();
        closePicker();
        closeTransfer();
        MyGUI::Gui* gui = MyGUI::Gui::getInstancePtr();
        Platoon* p = b ? ai::residentSquad(b) : NULL;
        if (!gui || !p)
            return;
        s_ai.building = hand(b);
        s_ai.squadId = ai::residentTemplate(b);

        const MyGUI::IntSize& screen = MyGUI::RenderManager::getInstance().getViewSize();
        int row = std::max(26, screen.height * 28 / 1000);
        int pad = row / 3;
        int w = std::max(560, screen.width * 40 / 100);
        int listH = row * 16;
        int clientH = pad + 4 * (row + pad) + pad + listH + pad + row + pad;
        int h = clientH + row * 2;  // the frame, corrected below
        MyGUI::Window* win = gui->createWidget<MyGUI::Window>("Kenshi_WindowCX",
            (screen.width - w) / 2, (screen.height - h) / 2, w, h, MyGUI::Align::Default,
            "Window", "PlayerOutpostNPCsResidentAI");
        win->setCaption("Resident AI: " + b->getName());
        win->eventWindowButtonPressed += MyGUI::newDelegate(onAiWindowButton);
        s_ai.window = win;
        MyGUI::Widget* client = win->getClientWidget();
        // the frame around the client, then the window sized to the content
        int frameH = win->getHeight() - client->getHeight();
        win->setCoord((screen.width - w) / 2, std::max(0, (screen.height - clientH - frameH) / 2),
            w, std::min(screen.height, clientH + frameH));
        int cw = client->getWidth();

        const char* firsts[] = { "Squad", "Package", "AI package" };
        int labelW = 0;
        for (size_t i = 0; i < sizeof(firsts) / sizeof(firsts[0]); ++i)
            labelW = std::max(labelW, fitWidth(client, "Kenshi_TextboxStandardText", firsts[i]));
        int fieldX = 2 * pad + labelW;
        int fieldW = cw - fieldX - pad;
        int y = pad;
        label(client, pad, y, labelW, row, "Squad");
        GameData* tpl = squads::aiTemplate(p);
        std::string squadName = tpl ? tpl->name : s_ai.squadId;
        s_ai.squadBox = label(client, fieldX, y, fieldW, row, squadName);
        y += row + pad;
        label(client, pad, y, labelW, row, "Package");
        s_ai.runningBox = label(client, fieldX, y, fieldW, row, "");
        y += row + pad;
        label(client, pad, y, labelW, row, "AI package");
        std::vector<merchant::Option> none;
        s_ai.choice = combo(client, fieldX, y, fieldW, row, none, -1);
        s_ai.choice->eventComboAccept += MyGUI::newDelegate(onAiWindowChosen);
        y += row + pad;
        s_ai.showAll = client->createWidget<MyGUI::Button>("Kenshi_TickButton1",
            fieldX, y, fieldW, row, MyGUI::Align::Default);
        s_ai.showAll->setCaption("SHOW ALL AI PACKAGES");
        s_ai.showAll->setStateSelected(false);
        s_ai.showAll->eventMouseButtonClick += MyGUI::newDelegate(onAiWindowToggled);
        y += row + 2 * pad;
        s_ai.goals = client->createWidget<MyGUI::ListBox>("Kenshi_ListBox",
            pad, y, cw - 2 * pad, listH, MyGUI::Align::Default);
        y += listH + pad;
        int bw = cw / 3;
        s_ai.apply = client->createWidget<MyGUI::Button>("Kenshi_Button1",
            cw / 2 - bw - pad / 2, y, bw, row, MyGUI::Align::Default);
        s_ai.apply->setCaption("Apply");
        s_ai.apply->eventMouseButtonClick += MyGUI::newDelegate(onAiApply);
        s_ai.close = client->createWidget<MyGUI::Button>("Kenshi_Button1",
            cw / 2 + pad / 2, y, bw, row, MyGUI::Align::Default);
        s_ai.close->setCaption("Close");
        s_ai.close->eventMouseButtonClick += MyGUI::newDelegate(onAiClose);

        refillAiWindow(squads::replacementAI(p));
        showAiState();
        MyGUI::LayerManager::getInstance().upLayerItem(win);
        ponlog::event(LogLine("ai_window_open").s("building", b->getName())
            .s("squad", s_ai.squadId).s("replacement", squads::replacementAI(p))
            .s("current", squads::currentPackage(p))
            .i("packages", static_cast<long>(s_ai.packages.size())));
    }

    // ---- the Transfer ownership window: a faction for the building, with
    // the picker's relation toggles (no squads needed)

    struct TransferWindow
    {
        MyGUI::Window* window;
        MyGUI::ComboBox* faction;
        MyGUI::Button* showAllied;
        MyGUI::Button* showNeutral;
        MyGUI::Button* showHostile;
        MyGUI::Button* showUnlisted;
        MyGUI::Button* ok;
        MyGUI::Button* cancel;
        hand building;
        std::vector<merchant::Option> factions;
    };
    TransferWindow s_transfer;

    void closeTransfer()
    {
        if (s_transfer.window)
        {
            s_transfer.window->setVisible(false);
            s_toDestroy.push_back(s_transfer.window);
        }
        s_transfer.window = NULL;
        s_transfer.faction = NULL;
        s_transfer.showAllied = s_transfer.showNeutral = s_transfer.showHostile = NULL;
        s_transfer.showUnlisted = s_transfer.ok = s_transfer.cancel = NULL;
    }

    std::string transferChosen()
    {
        size_t i = selected(s_transfer.faction);
        return i < s_transfer.factions.size() ? s_transfer.factions[i].id : "";
    }

    void refillTransfer()
    {
        std::string keep = transferChosen();
        merchant::FactionFilter filter;
        filter.allied = ticked(s_transfer.showAllied);
        filter.neutral = ticked(s_transfer.showNeutral);
        filter.hostile = ticked(s_transfer.showHostile);
        filter.unlisted = ticked(s_transfer.showUnlisted);
        filter.needSquads = false;
        int chosen = -1;
        merchant::factionOptions(filter, s_transfer.factions, chosen);
        int kept = keep.empty() ? -1 : indexOf(s_transfer.factions, keep);
        fill(s_transfer.faction, s_transfer.factions, kept >= 0 ? kept : chosen);
        if (s_transfer.ok)
            s_transfer.ok->setEnabled(!s_transfer.factions.empty());
    }

    void onTransferToggled(MyGUI::Widget* sender)
    {
        MyGUI::Button* b = sender ? sender->castType<MyGUI::Button>(false) : NULL;
        if (!b)
            return;
        b->setStateSelected(!b->getStateSelected());
        refillTransfer();
    }

    // acted on in the next frame (the panel that opened the window changes)
    std::string s_transferTo;
    hand s_transferBuilding;

    void onTransferOk(MyGUI::Widget*)
    {
        s_transferTo = transferChosen();
        s_transferBuilding = s_transfer.building;
        closeTransfer();
    }

    void onTransferCancel(MyGUI::Widget*)
    {
        closeTransfer();
    }

    void onTransferWindowButton(MyGUI::Window*, const std::string& name)
    {
        if (name == "close")
            closeTransfer();
    }

    void openTransfer(Building* b)
    {
        closeTransfer();
        closePicker();
        closeAiWindow();
        MyGUI::Gui* gui = MyGUI::Gui::getInstancePtr();
        if (!gui || !b)
            return;
        s_transfer.building = hand(b);
        const MyGUI::IntSize& screen = MyGUI::RenderManager::getInstance().getViewSize();
        int w = std::max(480, screen.width * 30 / 100);
        int row = std::max(26, screen.height * 28 / 1000);
        int pad = row / 3;
        int clientH = pad + 6 * (row + pad) + pad + row + pad;
        int h = clientH + row * 2;  // the frame, corrected below
        MyGUI::Window* win = gui->createWidget<MyGUI::Window>("Kenshi_WindowCX",
            (screen.width - w) / 2, (screen.height - h) / 2, w, h, MyGUI::Align::Default,
            "Window", "PlayerOutpostNPCsTransfer");
        win->setCaption("Transfer ownership: " + b->getName());
        win->eventWindowButtonPressed += MyGUI::newDelegate(onTransferWindowButton);
        s_transfer.window = win;
        MyGUI::Widget* client = win->getClientWidget();
        int frameH = win->getHeight() - client->getHeight();
        win->setCoord((screen.width - w) / 2, std::max(0, (screen.height - clientH - frameH) / 2),
            w, std::min(screen.height, clientH + frameH));
        int cw = client->getWidth();

        const char* firsts[] = { "Owner", "Faction" };
        int labelW = 0;
        for (size_t i = 0; i < sizeof(firsts) / sizeof(firsts[0]); ++i)
            labelW = std::max(labelW, fitWidth(client, "Kenshi_TextboxStandardText", firsts[i]));
        int fieldX = 2 * pad + labelW;
        int fieldW = cw - fieldX - pad;
        int y = pad;
        label(client, pad, y, labelW, row, "Owner");
        boxed(client, fieldX, y, fieldW, row, merchant::ownerName(b));
        y += row + pad;
        label(client, pad, y, labelW, row, "Faction");
        std::vector<merchant::Option> none;
        s_transfer.faction = combo(client, fieldX, y, fieldW, row, none, -1);
        y += row + pad;
        MyGUI::Button** ticks[] = { &s_transfer.showAllied, &s_transfer.showNeutral,
            &s_transfer.showHostile, &s_transfer.showUnlisted };
        const char* captions[] = { "Allied factions", "Neutral factions", "Hostile factions",
            UNLISTED_CAPTION };
        bool on[] = { true, true, false, false };
        for (size_t i = 0; i < 4; ++i)
        {
            *ticks[i] = tick(client, fieldX, y, fieldW, row, captions[i], on[i]);
            (*ticks[i])->eventMouseButtonClick -= MyGUI::newDelegate(onToggled);
            (*ticks[i])->eventMouseButtonClick += MyGUI::newDelegate(onTransferToggled);
            y += row + pad;
        }
        y += pad;
        int bw = cw / 3;
        s_transfer.ok = client->createWidget<MyGUI::Button>("Kenshi_Button1",
            cw / 2 - bw - pad / 2, y, bw, row, MyGUI::Align::Default);
        s_transfer.ok->setCaption("Transfer");
        s_transfer.ok->eventMouseButtonClick += MyGUI::newDelegate(onTransferOk);
        s_transfer.cancel = client->createWidget<MyGUI::Button>("Kenshi_Button1",
            cw / 2 + pad / 2, y, bw, row, MyGUI::Align::Default);
        s_transfer.cancel->setCaption("Cancel");
        s_transfer.cancel->eventMouseButtonClick += MyGUI::newDelegate(onTransferCancel);
        refillTransfer();
        MyGUI::LayerManager::getInstance().upLayerItem(win);
        ponlog::event(LogLine("transfer_open").s("building", b->getName())
            .s("owner", merchant::ownerName(b))
            .i("factions", static_cast<long>(s_transfer.factions.size())));
    }

    // The buttons are a line in the selected building's own panel, made the
    // way the door's "Open/Close" line is (DatapanelGUI::setLineTextButton,
    // category 6, width 1.0, skin Kenshi_Button2): the game sizes, places and
    // styles it. Its click is acted on in the next frame: Evict changes the
    // panel that owns the button.
    const char* const PANEL_KEY = "Residents:";
    const int PANEL_CATEGORY = 3;
    const char* const ADD_CAPTION = "Add resident";
    const char* const EVICT_CAPTION = "Evict";
    const char* const TRANSFER_CAPTION = "Transfer ownership";
    const char* const RETURN_CAPTION = "Return ownership";

    // the panel line's action for this building, or NULL
    const char* mainAction(Building* b)
    {
        // Add / Evict under "Show resident buttons"; Transfer / Return
        // under "Show transfer ownership button" (Experimental)
        if (g_settings.showButtons && merchant::offerAdd(b))
            return ADD_CAPTION;
        if (g_settings.showButtons && merchant::offerEvict(b))
            return EVICT_CAPTION;
        if (g_settings.showTransferButton && merchant::offerTransfer(b))
            return TRANSFER_CAPTION;
        if (g_settings.showTransferButton && merchant::offerReturn(b))
            return RETURN_CAPTION;
        return NULL;
    }
    hand s_panelBuilding;  // the building whose panel last got the line
    bool s_panelClicked = false;
    bool s_aiClicked = false;

    void onPanelClick(MyGUI::Widget*)
    {
        s_panelClicked = true;
    }

    void onAiPanelClick(MyGUI::Widget*)
    {
        s_aiClicked = true;
    }

    void actOnOwnerClick()
    {
        if (!s_transferTo.empty())
        {
            Building* b = s_transferBuilding.isValid() ? s_transferBuilding.getBuilding() : NULL;
            if (b && merchant::offerTransfer(b))
                merchant::transfer(b, s_transferTo);
            s_transferTo.clear();
            s_transferBuilding = hand();
        }
    }

    void actOnPanelClick()
    {
        actOnOwnerClick();
        if (s_aiClicked)
        {
            s_aiClicked = false;
            Building* b = s_panelBuilding.isValid() ? s_panelBuilding.getBuilding() : NULL;
            ponlog::event(LogLine("panel_ai_click").s("building", b ? b->getName() : ""));
            if (b && merchant::offerAiEdit(b))
                openAiWindow(b);
        }
        if (!s_panelClicked)
            return;
        s_panelClicked = false;
        Building* b = s_panelBuilding.isValid() ? s_panelBuilding.getBuilding() : NULL;
        ponlog::event(LogLine("panel_click").s("building", b ? b->getName() : ""));
        if (!b)
            return;
        // what the line offers (its caption)
        const char* action = mainAction(b);
        if (action == ADD_CAPTION)
            openPicker(b);
        else if (action == EVICT_CAPTION)
            merchant::evict(b);
        else if (action == TRANSFER_CAPTION)
            openTransfer(b);
        else if (action == RETURN_CAPTION)
            merchant::returnToPlayer(b);
    }

    void updateButtons()
    {
        Building* b = selectedBuilding();
        merchant::selected(b);
        s_target = b ? hand(b) : hand();
        actOnPanelClick();
    }

    void (*mainLoop_orig)(GameWorld*, float);
    void mainLoop_hook(GameWorld* self, float time)
    {
        mainLoop_orig(self, time);
        ponlog::flush();
        destroyClosed();
        updateButtons();
        merchant::frame();
        visitors::frame();
        test::frame();
    }
}

namespace
{
    // Esc: the game's Esc menu first asks whether other windows were open
    // (and closes them); true means "closed something", so no menu opens.
    // Steam 1.0.65 RVA 0x916250 (from SquadAutonomy, which hooks it for its
    // own panels; a function start in this exe).
    bool (*escClose_orig)(void*);
    bool escClose_hook(void* self)
    {
        bool out = escClose_orig(self);
        if (s_picker.window)
        {
            ponlog::event(LogLine("picker_esc"));
            closePicker();
            out = true;
        }
        if (s_ai.window)
        {
            ponlog::event(LogLine("ai_window_esc"));
            closeAiWindow();
            out = true;
        }
        if (s_transfer.window)
        {
            ponlog::event(LogLine("transfer_esc"));
            closeTransfer();
            out = true;
        }
        if (visitors::closeWindow())
        {
            ponlog::event(LogLine("visitor_window_esc"));
            out = true;
        }
        return out;
    }
}

void installUi()
{
    installHook("GameWorld::mainLoop", &GameWorld::_NV_mainLoop_GPUSensitiveStuff,
        mainLoop_hook, &mainLoop_orig);
    void* esc = reinterpret_cast<char*>(GetModuleHandleA(NULL)) + 0x916250;
    bool ok = KenshiLib::SUCCESS == KenshiLib::AddHook(esc, escClose_hook, &escClose_orig);
    ponlog::always(LogLine("hook").s("name", "EscMenu::openedOtherWindows").b("ok", ok));
}

// After the game filled a category of a selected building's panel: the Add
// resident / Evict line. Lines stand in the order they were made. Clicking a
// house selects its door, whose panel is filled by DoorStuff::getGUIData
// (0x3040e0), which adds the door's lines after the base Building one: so
// for a door the line is added from the DoorStuff hook (after the door's
// lines), and the Building hook skips doors. When the line does not apply
// it is hidden, not removed: removeLine (0x6fc890) deletes a line without
// updating the category's last line, which the next line is placed below.
namespace
{
    const char* const AI_KEY = "AI:";
    const char* const AI_CAPTION = "Resident AI";

    DataPanelLine* findLine(DatapanelGUI* panel, const char* key)
    {
        auto cat = panel->content.find(PANEL_CATEGORY);
        if (cat == panel->content.end())
            return NULL;
        auto line = cat->second.find(key);
        return line == cat->second.end() ? NULL : line->second;
    }

    // The key text ("Residents:", "AI:") only names the line: it is never
    // shown, since it overlaps the full-width button.
    void showLine(DataPanelLine* line, bool on)
    {
        if (!line)
            return;
        if (line->w1)
            line->w1->setVisible(false);
        if (line->w2)
            line->w2->setVisible(on);
    }
}

namespace
{
    // a full-width button line, shown and subscribed (once) to the handler
    DataPanelLine_Button* buttonLine(DatapanelGUI* panel, const char* key, const char* caption,
        void (*handler)(MyGUI::Widget*))
    {
        DataPanelLine_Button* line = panel->setLineTextButton(key, caption, PANEL_CATEGORY, 1.0f,
            "Kenshi_Button2");
        showLine(line, true);
        if (!line || !line->button)
            return line;
        line->button->setVisible(true);
        if (line->button->getCaption() != caption)
            line->button->setCaption(caption);
        // once per button: a delegate already there is removed first
        line->button->eventMouseButtonClick -= MyGUI::newDelegate(handler);
        line->button->eventMouseButtonClick += MyGUI::newDelegate(handler);
        return line;
    }

    void hideButtonLine(DatapanelGUI* panel, const char* key)
    {
        DataPanelLine_Button* line = static_cast<DataPanelLine_Button*>(findLine(panel, key));
        showLine(line, false);
        if (line && line->button)
            line->button->setVisible(false);
    }
}

// fromDoor: called by the DoorStuff::getGUIData hook (self is a door). The
// lines stand in category 3, with the building's owner and "Town:" lines
// (Building::getGUIData 0x301800): the upper box, which has room on every
// kind of building (category 6, below, is full on work buildings; user
// 2026-12-14). One line for whichever of Add resident / Evict / Transfer /
// Return ownership applies (never two at once), then Resident AI: a line
// hidden for one building still takes its row.
void panelButtons(Building* self, DatapanelGUI* panel, int category, bool fromDoor)
{
    if (!self || !panel)
        return;
    if (category != PANEL_CATEGORY)
        return;
    if (self->imADoor != fromDoor)
        return;  // a door's line comes from its own hook, after its lines
    Building* b = self->imADoor ? self->doorParentBuilding() : self;
    if (!b)
        return;
    const char* caption = mainAction(b);
    // under Evict (made after it, so placed below it): with Evict only
    bool aiEdit = caption == EVICT_CAPTION && g_settings.showAiButton
        && merchant::offerAiEdit(b);
    if (!caption)
        hideButtonLine(panel, PANEL_KEY);
    if (!aiEdit)
        hideButtonLine(panel, AI_KEY);
    if (!caption)
        return;
    s_panelBuilding = hand(b);
    buttonLine(panel, PANEL_KEY, caption, onPanelClick);
    if (aiEdit)
        buttonLine(panel, AI_KEY, AI_CAPTION, onAiPanelClick);
}

int pickerWindowWidth()
{
    const MyGUI::IntSize& screen = MyGUI::RenderManager::getInstance().getViewSize();
    return std::max(480, screen.width * 35 / 100);
}

int pickerLabelWidth(MyGUI::Widget* parent)
{
    // column 1: wide enough for its longest text, in the picker or in its
    // composition
    const char* firsts[] = { "Faction", "Building", "Squad", "Interior", "AI package", "Leader",
        "Random", "Squad 9", "Animal 9", "Housemates 9" };
    int labelW = 0;
    for (size_t i = 0; i < sizeof(firsts) / sizeof(firsts[0]); ++i)
        labelW = std::max(labelW, fitWidth(parent, "Kenshi_TextboxStandardText", firsts[i]));
    return labelW;
}
