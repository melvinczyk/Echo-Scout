#ifndef TRACKER_SCREEN_H
#define TRACKER_SCREEN_H

#include "base/display.h"

namespace TrackerScreen {
    constexpr int HDR_H   = Display::HEADER_H;
    constexpr int STAT_H  = 20;                         // live stats bar
    constexpr int VIZ_Y   = HDR_H + STAT_H;
    constexpr int BTN_H   = 44;
    constexpr int VIZ_H   = Display::SCREEN_H - VIZ_Y - BTN_H;
    constexpr int VIZ_CX  = Display::SCREEN_W / 2;
    constexpr int VIZ_CY  = VIZ_Y + VIZ_H / 2;
    constexpr int BTN_Y   = Display::SCREEN_H - BTN_H;
}

void drawTrackerBase();
void tickTracker();
void handleTrackerTouch(int tx, int ty);
void handleTrackerDragBegin(int tx, int ty);
void handleTrackerDrag(int tx, int ty);

namespace TrackerScreen {
    bool dragWasInViz();
}

#endif
