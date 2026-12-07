// A button on the last tab (MODS) of Kenshi's options screen opens our settings
// window, as sparring-redux and RE_Kenshi do: whether the Add resident / Evict
// line shows in a building's panel, and debug logging.
#include "Hook.h"
#include "Log.h"
#include "Settings.h"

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
#include <string>

namespace
{
    const char* const OPEN_BUTTON = "PlayerOutpostNPCsOpen";

    MyGUI::Window* s_window = NULL;

    void onChanged()
    {
        saveSettings();
        ponlog::always(LogLine("settings").b("show_buttons", g_settings.showButtons)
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
    void shrinkText(MyGUI::TextBox* label)
    {
        label->setFontHeight(
            MyGUI::RenderManager::getInstance().getViewSize().height * 17 / 1000);
    }

    void addTick(MyGUI::Widget* parent, float y, const char* caption, bool value,
        void (*handler)(MyGUI::Widget*), const char* name)
    {
        MyGUI::TextBox* label = parent->createWidgetReal<MyGUI::TextBox>(
            "Kenshi_GenericTextBoxFlat", 0.04f, y, 0.84f, 0.40f, MyGUI::Align::Default,
            std::string(name) + "Label");
        label->setCaption(caption);
        shrinkText(label);
        MyGUI::Button* box = parent->createWidgetReal<MyGUI::Button>("Kenshi_TickBoxSkin",
            0.905f, y + 0.035f, 0.055f, 0.33f, MyGUI::Align::Default, name);
        box->setStateSelected(value);
        box->eventMouseButtonClick += MyGUI::newDelegate(handler);
    }

    void onWindowButton(MyGUI::Window* sender, const std::string& name)
    {
        if (name == "close")
            sender->setVisible(false);
    }

    void createSettingsWindow()
    {
        s_window = MyGUI::Gui::getInstance().createWidgetReal<MyGUI::Window>("Kenshi_WindowCX",
            0.36f, 0.40f, 0.28f, 0.17f, MyGUI::Align::Center, "Window",
            "PlayerOutpostNPCsWindow");
        s_window->setCaption("Player Outpost NPCs");
        s_window->eventWindowButtonPressed += MyGUI::newDelegate(onWindowButton);
        MyGUI::Widget* client = s_window->getClientWidget();
        addTick(client, 0.06f, "Show add resident/evict buttons", g_settings.showButtons,
            onTick<&Settings::showButtons>, "PlayerOutpostNPCsShowButtons");
        addTick(client, 0.52f, "Debug logging", g_settings.debugLog,
            onTick<&Settings::debugLog>, "PlayerOutpostNPCsDebug");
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

    void (*create_orig)(OptionsWindow*);
    void create_hook(OptionsWindow* self)
    {
        create_orig(self);
        MyGUI::TabControl* tabs = self->tabs;
        if (!tabs || tabs->getItemCount() == 0)
            return;
        MyGUI::TabItem* modsTab = tabs->getItemAt(tabs->getItemCount() - 1);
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
