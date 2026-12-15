// A button on the MODS tab of Kenshi's options screen opens our settings
// window, as sparring-redux and RE_Kenshi do: whether the Add resident / Evict
// line shows in a building's panel, debug logging, and under "Experimental" the
// Resident AI line, residents working the player town's outdoor machines and
// the Town squads line (a town's panel).
#include "Hook.h"
#include "Log.h"
#include "Settings.h"

#include <kenshi/gui/DatapanelGUI.h>
#include <kenshi/gui/OptionsWindow.h>

#include <mygui/MyGUI_Button.h>
#include <mygui/MyGUI_Delegate.h>
#include <mygui/MyGUI_Gui.h>
#include <mygui/MyGUI_LayerManager.h>
#include <mygui/MyGUI_RenderManager.h>
#include <mygui/MyGUI_TabControl.h>
#include <mygui/MyGUI_TabItem.h>
#include <mygui/MyGUI_TextBox.h>
#include <mygui/MyGUI_Window.h>

#include <cstdio>
#include <cstring>
#include <string>

#include <excpt.h>

namespace
{
    const char* const OPEN_BUTTON = "PlayerOutpostNPCsOpen";

    MyGUI::Window* s_window = NULL;

    void onChanged()
    {
        saveSettings();
        ponlog::always(LogLine("settings").b("show_buttons", g_settings.showButtons)
            .b("show_ai_button", g_settings.showAiButton)
            .b("outdoor_work", g_settings.outdoorWork)
            .b("show_visitor_button", g_settings.showVisitorButton)
            .b("show_transfer_button", g_settings.showTransferButton)
            .b("debug", g_settings.debugLog));
    }

    // one handler per tick box
    template <bool Settings::*Field>
    void onTick(MyGUI::Widget* sender)
    {
        g_settings.*Field = !(g_settings.*Field);
        sender->castType<MyGUI::Button>()->setStateSelected(g_settings.*Field);
        onChanged();
    }

    // smaller than the skin's own text, in step with the screen
    int fontHeight()
    {
        return MyGUI::RenderManager::getInstance().getViewSize().height * 17 / 1000;
    }

    // Rows are laid out in pixels, in the proportions of sparring-redux's
    // settings window (measured there as multiples of the font height): a
    // label and a square tick box centred on it, rows 2.1 fonts apart.
    int rowPitch() { return fontHeight() * 21 / 10; }
    int topPad() { return fontHeight() * 11 / 20; }
    int sidePad() { return fontHeight() * 23 / 20; }

    void addTick(MyGUI::Widget* parent, int row, const char* caption, bool value,
        void (*handler)(MyGUI::Widget*), const char* name)
    {
        const int labelH = fontHeight() * 17 / 10, box = fontHeight() * 16 / 10;
        const int top = topPad() + row * rowPitch();
        const int boxLeft = parent->getWidth() - sidePad() - box;
        MyGUI::TextBox* label = parent->createWidget<MyGUI::TextBox>(
            "Kenshi_GenericTextBoxFlat",
            MyGUI::IntCoord(sidePad(), top, boxLeft - 2 * sidePad(), labelH),
            MyGUI::Align::Default, std::string(name) + "Label");
        label->setCaption(caption);
        label->setFontHeight(fontHeight());
        label->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
        MyGUI::Button* tick = parent->createWidget<MyGUI::Button>("Kenshi_TickBoxSkin",
            MyGUI::IntCoord(boxLeft, top + (labelH - box) / 2, box, box),
            MyGUI::Align::Default, name);
        tick->setStateSelected(value);
        tick->eventMouseButtonClick += MyGUI::newDelegate(handler);
    }

    // a section title on its own row, left-aligned
    void addHeader(MyGUI::Widget* parent, int row, const char* caption, const char* name)
    {
        const int labelH = fontHeight() * 17 / 10;
        const int top = topPad() + row * rowPitch();
        MyGUI::TextBox* label = parent->createWidget<MyGUI::TextBox>(
            "Kenshi_GenericTextBoxFlat",
            MyGUI::IntCoord(sidePad(), top, parent->getWidth() - 2 * sidePad(), labelH),
            MyGUI::Align::Default, name);
        label->setCaption(caption);
        label->setFontHeight(fontHeight() * 6 / 5);
        label->setTextAlign(MyGUI::Align::Left | MyGUI::Align::Bottom);
    }

    void onWindowButton(MyGUI::Window* sender, const std::string& name)
    {
        if (name == "close")
            sender->setVisible(false);
    }

    void createSettingsWindow()
    {
        s_window = MyGUI::Gui::getInstance().createWidgetReal<MyGUI::Window>("Kenshi_WindowCX",
            0.33f, 0.38f, 0.34f, 0.24f, MyGUI::Align::Center, "Window",
            "PlayerOutpostNPCsWindow");
        s_window->setCaption("Player Outpost NPCs");
        s_window->eventWindowButtonPressed += MyGUI::newDelegate(onWindowButton);
        MyGUI::Widget* client = s_window->getClientWidget();
        addTick(client, 0, "Show resident buttons", g_settings.showButtons,
            onTick<&Settings::showButtons>, "PlayerOutpostNPCsShowButtons");
        addTick(client, 1, "Debug logging", g_settings.debugLog,
            onTick<&Settings::debugLog>, "PlayerOutpostNPCsDebug");
        addHeader(client, 2, "Experimental", "PlayerOutpostNPCsExperimental");
        // the buttons first, the outdoor work last
        addTick(client, 3, "Show resident AI button", g_settings.showAiButton,
            onTick<&Settings::showAiButton>, "PlayerOutpostNPCsShowAiButton");
        addTick(client, 4, "Show town squads button", g_settings.showVisitorButton,
            onTick<&Settings::showVisitorButton>, "PlayerOutpostNPCsShowVisitorButton");
        addTick(client, 5, "Show transfer ownership button", g_settings.showTransferButton,
            onTick<&Settings::showTransferButton>, "PlayerOutpostNPCsShowTransferButton");
        addTick(client, 6, "Allow NPCs to work outdoor mines, farms, and wells",
            g_settings.outdoorWork, onTick<&Settings::outdoorWork>,
            "PlayerOutpostNPCsOutdoorWork");
        const int rows = 7;
        // shrink the window to its rows, keeping it centred
        const int frame = s_window->getHeight() - client->getHeight();
        const int height = frame + 2 * topPad() + rows * rowPitch();
        const int viewH = MyGUI::RenderManager::getInstance().getViewSize().height;
        s_window->setCoord(s_window->getLeft(), (viewH - height) / 2, s_window->getWidth(),
            height);
    }

    void onOpen(MyGUI::Widget*)
    {
        if (!s_window)
            createSettingsWindow();
        s_window->setVisible(true);
        // showing it again does not raise it above the options window
        MyGUI::LayerManager::getInstance().upLayerItem(s_window);
    }

    // Other mods put buttons on this tab too, in no particular order, so take
    // the highest place in the same column that no other button covers.
    void placeOpenButton(MyGUI::Widget* button)
    {
        MyGUI::Widget* tab = button->getParent();
        if (!tab)
            return;
        MyGUI::IntCoord at = button->getCoord();
        const int pitch = tab->getHeight() * 6 / 100;
        for (int slot = 0; slot < 15; ++slot)
        {
            at.top = tab->getHeight() * 2 / 100 + slot * pitch;
            bool free = true;
            for (size_t i = 0; free && i < tab->getChildCount(); ++i)
            {
                MyGUI::Widget* other = tab->getChildAt(i);
                if (other == button || !other->getVisible()
                    || !other->castType<MyGUI::Button>(false))
                    continue;
                MyGUI::IntCoord o = other->getCoord();
                free = at.left + at.width <= o.left || o.left + o.width <= at.left
                    || at.top + at.height <= o.top || o.top + o.height <= at.top;
            }
            if (free)
            {
                button->setPosition(at.left, at.top);
                ponlog::event(LogLine("options_button").i("slot", slot)
                    .i("x", at.left).i("y", at.top));
                return;
            }
        }
    }

    // mods whose hooks run after ours add their buttons later: look again on
    // the next frame
    bool s_placeAgain = false;

    void onFrame(float)
    {
        if (!s_placeAgain)
            return;
        s_placeAgain = false;
        if (MyGUI::Widget* button = MyGUI::Gui::getInstance().findWidgetT(OPEN_BUTTON, false))
            placeOpenButton(button);
    }

    // whether a tab's panel is the game's mod list (its name is not translated)
    bool sehIsModsPanel(DatapanelGUI* panel)
    {
        __try { return panel && std::strcmp(panel->panelName.c_str(), "Active_Mods") == 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
}

// Other mods may add tabs after MODS, so it is found by its panel. -1 if none.
int modsTabIndex(MyGUI::TabControl* tabs)
{
    for (size_t i = 0; i < tabs->getItemCount(); ++i)
    {
        DatapanelGUI** panel = tabs->getItemDataAt<DatapanelGUI*>(i, false);
        if (panel && sehIsModsPanel(*panel))
            return static_cast<int>(i);
    }
    return -1;
}

namespace
{
    void (*create_orig)(OptionsWindow*);
    void create_hook(OptionsWindow* self)
    {
        create_orig(self);
        MyGUI::TabControl* tabs = self->tabs;
        const int count = tabs ? static_cast<int>(tabs->getItemCount()) : 0;
        const int mods = count ? modsTabIndex(tabs) : -1;
        ponlog::always(LogLine("options_tab").i("index", mods).i("count", count));
        if (count == 0)
            return;
        // the last tab if the MODS panel is not found
        MyGUI::TabItem* modsTab = tabs->getItemAt(mods >= 0 ? mods : count - 1);
        if (modsTab->findWidget(OPEN_BUTTON))
            return;
        MyGUI::Button* button = modsTab->createWidgetReal<MyGUI::Button>("Kenshi_Button1",
            0.7f, 0.14f, 0.25f, 0.05f, MyGUI::Align::Top | MyGUI::Align::Left, OPEN_BUTTON);
        button->setCaption("Outpost NPCs settings");
        button->eventMouseButtonClick += MyGUI::newDelegate(onOpen);
        placeOpenButton(button);

        static bool listening = false;
        if (!listening)
        {
            MyGUI::Gui::getInstance().eventFrameStart += MyGUI::newDelegate(onFrame);
            listening = true;
        }
        s_placeAgain = true;
    }
}

void installOptionsUi()
{
    installHook("OptionsWindow::create", &OptionsWindow::create, create_hook, &create_orig);
}
