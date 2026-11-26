#include "base/screen_manager.h"
#include "base/app_state.h"
#include "base/display.h"
#include "devices/touch.h"
#include "devices/radar.h"
#include "base/settings.h"
#include "devices/device_state.h"
#include "screens/menu_screen.h"
#include "screens/radar_screen.h"
#include "screens/settings_screen.h"
#include "screens/imu_screen.h"
#include "screens/battery_screen.h"
#include "screens/power_screen.h"
#include "screens/calibrate_screen.h"
#include "screens/tof_screen.h"
#include "screens/map3d_screen.h"
#include "screens/surveyor_screen.h"
#include "screens/tracker_screen.h"
#include <esp_sleep.h>


static void menuOnTouch(int tx, int ty) {
    if (inRect(tx, ty, MenuScreen::LAUNCH_X, MenuScreen::LAUNCH_Y,
                        MenuScreen::LAUNCH_W, MenuScreen::LAUNCH_H)) {
        radarResetState();
        ScreenManager::switchScreen(Display::Screen::RADAR);
    } else if (inRect(tx, ty, MenuScreen::MAP_X, MenuScreen::MAP_Y,
                               MenuScreen::MAP_W, MenuScreen::MAP_H)) {
        ScreenManager::switchScreen(Display::Screen::MAP3D);
    } else if (inRect(tx, ty, MenuScreen::SURV_X, MenuScreen::SURV_Y,
                               MenuScreen::SURV_W, MenuScreen::SURV_H)) {
        ScreenManager::switchScreen(Display::Screen::SURVEYOR);
    } else if (inRect(tx, ty, MenuScreen::TRACK_X, MenuScreen::TRACK_Y,
                               MenuScreen::TRACK_W, MenuScreen::TRACK_H)) {
        ScreenManager::switchScreen(Display::Screen::TRACKER);
    } else if (inRect(tx, ty, MenuScreen::SCANNER_X, MenuScreen::SCANNER_Y,
                               MenuScreen::SCANNER_W, MenuScreen::SCANNER_H)) {
        ScreenManager::switchScreen(Display::Screen::TOF);
    } else if (inRect(tx, ty, MenuScreen::ATTITUDE_X, MenuScreen::ATTITUDE_Y,
                               MenuScreen::ATTITUDE_W, MenuScreen::ATTITUDE_H)) {
        ScreenManager::switchScreen(Display::Screen::IMU);
    } else if (inRect(tx, ty, MenuScreen::SETTINGS_X, MenuScreen::SETTINGS_Y,
                               MenuScreen::SETTINGS_W, MenuScreen::SETTINGS_BH)) {
        SettingsScreen::settingsScrollY = 0;
        ScreenManager::switchScreen(Display::Screen::SETTINGS);
    } else if (inRect(tx, ty, MenuScreen::BATTERY_X, MenuScreen::BATTERY_Y,
                               MenuScreen::BATTERY_W, MenuScreen::BATTERY_H)) {
        ScreenManager::switchScreen(Display::Screen::BATTERY);
    } else if (inRect(tx, ty, MenuScreen::POWER_X, MenuScreen::POWER_Y,
                               MenuScreen::POWER_W, MenuScreen::POWER_H)) {
        ScreenManager::switchScreen(Display::Screen::POWER_CONFIRM);
    }
}

static void powerOnTouch(int tx, int ty) {
    if (inRect(tx, ty, 20, 148, 200, 44))
        executeRestart();
    else if (inRect(tx, ty, 20, 204, 200, 44))
        executePowerOff();
    else if (inRect(tx, ty, 20, 260, 200, 44))
        ScreenManager::switchScreen(Display::Screen::MENU);
}

static void spiritOnTouch(int tx, int ty) {
    handleSpiritTouch(tx, ty);
}


namespace {

struct ScreenEntry {
    void (*enter)();
    void (*tick)();
    void (*onTouch)(int tx, int ty);
};

static const ScreenEntry screenTable[] = {
    { startMenu,          tickMenu,    menuOnTouch        },
    { drawRadarBase,      tickRadar,   nullptr            },
    { drawSettingsScreen, nullptr,     nullptr            },
    { drawImuBase,        tickIMU,     handleImuTouch     },
    { drawBatteryBase,    tickBattery, nullptr            },
    { drawPowerConfirm,   nullptr,     powerOnTouch       },
    { drawSpiritBase,     tickSpirit,  spiritOnTouch      },
    { drawTofBase,        tickTof,     handleTofTouch     },
    { drawMap3dBase,      tickMap3d,   handleMap3dTouch   },
    { drawSurveyorBase,   tickSurveyor,  handleSurveyorTouch  },
    { drawTrackerBase,    tickTracker,   handleTrackerTouch   },
};

}

void ScreenManager::switchScreen(Display::Screen s) {
    AppState::currentScreen = s;
    if (screenTable[s].enter)
        screenTable[s].enter();
}

void ScreenManager::tick() {
    uint32_t sleepMs = cfgSleepTimeoutMs();
    if (sleepMs > 0 && ImuState::ready && !RadarState::present &&
        (millis() - ImuState::lastMotionMs) > sleepMs) {
        esp_deep_sleep_start();
    }

    auto fn = screenTable[AppState::currentScreen].tick;
    if (fn) fn();
}

void ScreenManager::handleTouch() {
    static bool wasTouched = false;
    static int startX = 0;
    static int startY = 0;
    static int lastTx = 0, lastTy = 0;
    static int startScroll = 0;
    static bool dragMoved = false;

    int tx, ty;
    bool touched = touchRead(tx, ty);
    if (touched) { lastTx = tx; lastTy = ty; }
    else         { tx = lastTx; ty = lastTy; }
    if (touched) ImuState::lastMotionMs = millis();
    bool pressed = touched && !wasTouched;
    bool held = touched && wasTouched;
    bool released = !touched && wasTouched;

    if (AppState::currentScreen == Display::Screen::SETTINGS) {
        if (pressed) {
            startY = ty;
            startScroll = SettingsScreen::settingsScrollY;
            dragMoved = false;
        } else if (held) {
            int drag = startY - ty;
            if (abs(drag) > 8) {
                dragMoved = true;
                int maxScroll = max(0, settingsTotalH() -
                                       (Display::SCREEN_H - Display::HEADER_H - SettingsScreen::SET_RESET_H));
                SettingsScreen::settingsScrollY = constrain(startScroll + drag, 0, maxScroll);
                Display::tft.fillRect(0, Display::HEADER_H, Display::SCREEN_W,
                                      Display::SCREEN_H - SettingsScreen::SET_RESET_H - Display::HEADER_H,
                                      Display::Colors::BG);
                for (int i = 0; i < SettingsScreen::NUM_SETTING_ROWS; i++)
                    drawSettingRowAt(i, settingRowY(i));
            }
        } else if (released && !dragMoved) {
            handleSettingsTouch(tx, ty);
        }
    } else if (AppState::currentScreen == Display::Screen::SURVEYOR) {
        if (pressed) {
            // Back button always works
            if (inRect(tx, ty, 3, 3, 64, Display::HEADER_H - 6)) {
                switchScreen(Display::Screen::MENU);
            } else {
                handleSurveyorDragBegin(tx, ty);
                startX = tx; startY = ty;
                dragMoved = false;
            }
        } else if (held) {
            int dx = abs(tx - startX), dy = abs(ty - startY);
            if (dx > 10 || dy > 10) dragMoved = true;
            if (dragMoved) handleSurveyorDrag(tx, ty);
        } else if (released) {
            // Only suppress tap if the drag was in the viz area
            if (!dragMoved || !SurveyorScreen::dragWasInViz())
                handleSurveyorTouch(tx, ty);
        }
    } else if (AppState::currentScreen == Display::Screen::TRACKER) {
        if (pressed) {
            if (inRect(tx, ty, 3, 3, 64, Display::HEADER_H - 6)) {
                switchScreen(Display::Screen::MENU);
            } else {
                handleTrackerDragBegin(tx, ty);
                startX = tx; startY = ty;
                dragMoved = false;
            }
        } else if (held) {
            int dx = abs(tx - startX), dy = abs(ty - startY);
            if (dx > 10 || dy > 10) dragMoved = true;
            if (dragMoved) handleTrackerDrag(tx, ty);
        } else if (released) {
            if (!dragMoved || !TrackerScreen::dragWasInViz())
                handleTrackerTouch(tx, ty);
        }
    } else if (pressed) {
        if (AppState::currentScreen != Display::Screen::MENU &&
            AppState::currentScreen != Display::Screen::POWER_CONFIRM &&
            inRect(tx, ty, 3, 3, 64, Display::HEADER_H - 6)) {
            switchScreen(Display::Screen::MENU);
        } else if (AppState::currentScreen != Display::Screen::MENU &&
                   AppState::currentScreen != Display::Screen::POWER_CONFIRM &&
                   AppState::currentScreen != Display::Screen::SPIRIT &&
                   inRect(tx, ty, Display::CAL_BTN_X, Display::CAL_BTN_Y, Display::CAL_BTN_W, Display::CAL_BTN_H)) {
            switchScreen(Display::Screen::SPIRIT);
        }
        else {
            auto fn = screenTable[AppState::currentScreen].onTouch;
            if (fn) fn(tx, ty);
        }
    }

    wasTouched = touched;
}
