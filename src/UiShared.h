// Sizes the resident picker (Ui.cpp) and the Town squads window
// (VisitorsUi.cpp) share, so the two windows line up.
#pragma once

namespace MyGUI { class Widget; }

// the windows' starting width: 35% of the screen's width, at least 480 px
int pickerWindowWidth();
// the label column: wide enough for the picker's longest label, its own or
// its composition's ("Housemates 9")
int pickerLabelWidth(MyGUI::Widget* parent);
