#include "Config.h"
#include "Hook.h"
#include "Merchant.h"
#include "Log.h"
#include "Settings.h"
#include "Test.h"
#include "Visitors.h"

__declspec(dllexport) void startPlugin()
{
    ponlog::init();
    loadSettings();
    ponlog::always(LogLine("load").s("version", PON_VERSION).i("trace", PON_TRACE)
        .b("debug", g_settings.debugLog).b("show_buttons", g_settings.showButtons)
       .s("squad", g_settings.squad)
        .s("faction", g_settings.faction).s("preset", g_settings.preset));
    installUi();
    installOptionsUi();
    installTrace();
    installWipeLog();
    installImport();
    merchant::install();
    visitors::install();
    test::install();
    ponlog::always(LogLine("loaded"));
    ponlog::flush();
}
