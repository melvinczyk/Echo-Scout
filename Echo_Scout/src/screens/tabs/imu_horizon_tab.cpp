// Artificial horizon tab — pitch/roll attitude indicator
// Shows a 3D sphere split by a horizon line that tilts with the device.
#include "tabs/imu_tabs.h"

namespace {
    constexpr int CX    = 120;
    constexpr int CY    = 148;
    constexpr int R     = 90;       // sphere clip radius
    constexpr int INFO_Y = 248;

    float prevRoll  = -9999;
    float prevPitch = -9999;
}

// Clamp to the circle region
static bool inCircle(int x, int y) {
    int dx = x - CX, dy = y - CY;
    return dx*dx + dy*dy <= R*R;
}

// Draw filled sky/ground inside the circle, then pitch/roll lines and markings
static void drawHorizon(float rollDeg, float pitchDeg) {
    // --- background fill (clip to circle) ---
    // We'll draw horizontal scanlines; for each row determine sky vs ground
    // using the tilted horizon equation.
    float rRad  = rollDeg  * PI / 180.0f;
    // pitch shifts horizon up/down in pixels (positive pitch → horizon moves down)
    float pitchPx = pitchDeg * (R / 70.0f);  // scale: 70° = full radius

    float sinR = sinf(rRad), cosR = cosf(rRad);

    for (int dy = -R; dy <= R; dy++) {
        int y = CY + dy;
        // half-width of the circle at this row
        float hw = sqrtf((float)(R*R - dy*dy));
        int x0 = (int)(CX - hw), x1 = (int)(CX + hw);
        for (int x = x0; x <= x1; x++) {
            // perpendicular signed distance from tilted horizon
            int dx = x - CX;
            float d = (float)dx * sinR - (float)dy * cosR + pitchPx;
            uint16_t col = (d >= 0) ? 0x0010 : 0x6000;  // dark blue sky / dark red earth
            Display::tft.drawPixel(x, y, col);
        }
    }

    // --- horizon line (across the circle) ---
    // Line equation: dx*sinR - dy*cosR + pitchPx = 0 → dy = (dx*sinR + pitchPx)/cosR
    float step = cosR != 0 ? sinR / cosR : 99999.f;
    float base = pitchPx / (fabsf(cosR) > 0.001f ? cosR : 0.001f);
    for (int dx = -R; dx <= R; dx++) {
        int x = CX + dx;
        int dyH = (int)(dx * step - base);
        for (int t = -1; t <= 1; t++) {
            int y = CY + dyH + t;
            if (inCircle(x, y))
                Display::tft.drawPixel(x, y, Display::Colors::GREEN);
        }
    }

    // --- circle border ---
    Display::tft.drawCircle(CX, CY, R, Display::Colors::GREEN_DIM);
    Display::tft.drawCircle(CX, CY, R+1, Display::Colors::GREEN_FAINT);

    // --- roll tick marks (fixed to screen, around top of circle) ---
    uint16_t tickCol = Display::Colors::GREEN_DIM;
    const int tickAngles[] = {-30, -20, -10, 0, 10, 20, 30};
    for (int a : tickAngles) {
        float ar = (a - 90) * PI / 180.0f;  // 0° at top
        int ix = CX + (int)(R * cosf(ar));
        int iy = CY + (int)(R * sinf(ar));
        int len = (a == 0) ? 14 : 7;
        float nr = ar + PI;
        int ox = ix + (int)(len * cosf(nr));
        int oy = iy + (int)(len * sinf(nr));
        if (inCircle(ox, oy))
            Display::tft.drawLine(ix, iy, ox, oy, tickCol);
    }

    // --- centre crosshair (fixed) ---
    Display::tft.drawFastHLine(CX - 20, CY, 14, Display::Colors::AMBER);
    Display::tft.drawFastHLine(CX + 6,  CY, 14, Display::Colors::AMBER);
    Display::tft.drawFastVLine(CX, CY - 5, 10,  Display::Colors::AMBER);
    Display::tft.drawPixel(CX, CY, Display::Colors::GREEN);
}

static void drawInfo(float roll, float pitch) {
    Display::tft.fillRect(0, INFO_Y, Display::SCREEN_W, 30, Display::Colors::BG);
    Display::tft.drawFastHLine(8, INFO_Y, Display::SCREEN_W-16, Display::Colors::SEP);
    char buf[12];
    Display::tft.setTextColor(Display::Colors::GREEN, Display::Colors::BG);
    sprintf(buf, "R %+.1f", roll);
    Display::tft.drawCentreString(buf, 60, INFO_Y + 4, 1);
    Display::tft.setTextColor(Display::Colors::AMBER, Display::Colors::BG);
    sprintf(buf, "P %+.1f", pitch);
    Display::tft.drawCentreString(buf, 180, INFO_Y + 4, 1);
    Display::tft.setTextColor(Display::Colors::GREEN_DIM, Display::Colors::BG);
    Display::tft.drawCentreString("ROLL         PITCH", 120, INFO_Y + 16, 1);
}

namespace HorizonTab {

void drawTab() {
    Display::tft.fillRect(0, ImuTabs::CONTENT_Y, Display::SCREEN_W, ImuTabs::CONTENT_H, Display::Colors::BG);
    prevRoll = prevPitch = -9999;
    float roll, pitch, yaw;
    ImuTabs::toEuler(roll, pitch, yaw);
    drawHorizon(roll, pitch);
    drawInfo(roll, pitch);
}

void tick() {
    if (!imuUpdate()) return;
    float roll, pitch, yaw;
    ImuTabs::toEuler(roll, pitch, yaw);
    if (fabsf(roll - prevRoll) < 0.4f && fabsf(pitch - prevPitch) < 0.4f) return;
    prevRoll = roll; prevPitch = pitch;
    drawHorizon(roll, pitch);
    drawInfo(roll, pitch);
}

} // namespace HorizonTab
