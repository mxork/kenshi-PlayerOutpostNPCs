// Test mode: dormant unless pon_test.ini is beside the DLL (written by
// tools/test.sh). Then it loads the reference save from the mod folder, runs
// the test cases against it, logs tagged lines (PON {"e":"test_check"...},
// {"e":"test_case"...}, {"e":"test_done"...}) and ends the game.
#pragma once

namespace test
{
    // from startPlugin: reads the trigger file; hooks the title screen
    void install();
    // from the main loop
    void frame();
    // test mode is on (the trigger file was found)
    bool active();
}
