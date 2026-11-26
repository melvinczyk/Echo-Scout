// Gravity vector / inclinometer tab
// Shows a 3D arrow pointing toward gravitational down from the device frame.
// Gives tilt angle in any direction with compass-style bearing readout.
// Useful for slope measurement, leveling, and incline sensing.
#include "tabs/imu_tabs.h"

namespace {
    constexpr int  CX     = 120;
    constexpr int  CY     = 145;
    constexpr float GLEN  = 80.0f;   // arrow length px
    constexpr float PDIST = 260.0f;
    constexpr int  INFO_Y = 240;

    float prevGx = -9999, prevGy = -9999, prevGz = -9999;
    bool  gravDrawn = false;
}

static void proj3(float x, float y, float z, int& sx, int& sy) {
    float s = PDIST / (PDIST + z);
    sx = CX + (int)(x * s);
    sy = CY - (int)(y * s);
}

// Get gravity vector in device frame (unit vector pointing down in world = (0,-1,0)
// rotated by conjugate quaternion)
static void getGravDevice(float& gx, float& gy, float& gz) {
    // Rotate world-down (0,-1,0) by conjugate quaternion (q*)
    float r = ImuState::qR, qi = -ImuState::qI, qj = -ImuState::qJ, qk = -ImuState::qK;
    float ix = 0, iy = -1, iz = 0;
    float tx = 2.0f*(qj*iz - qk*iy);
    float ty = 2.0f*(qk*ix - qi*iz);
    float tz = 2.0f*(qi*iy - qj*ix);
    gx = ix + r*tx + (qj*tz - qk*ty);
    gy = iy + r*ty + (qk*tx - qi*tz);
    gz = iz + r*tz + (qi*ty - qj*tx);
}

static void drawArrow(float gx, float gy, float gz, uint16_t col) {
    // Arrow from origin to gravity tip
    int ox, oy; proj3(0, 0, 0, ox, oy);
    float tx = gx * GLEN, ty = gy * GLEN, tz = gz * GLEN;
    int ex, ey; proj3(tx, ty, tz, ex, ey);

    // Thick arrow shaft
    Display::tft.drawLine(ox, oy, ex, ey, col);
    Display::tft.drawLine(ox-1, oy, ex-1, ey, col);
    Display::tft.drawLine(ox+1, oy, ex+1, ey, col);

    // Arrowhead: 4 perpendicular lines
    float len = sqrtf((ex-ox)*(ex-ox) + (ey-oy)*(ey-oy));
    if (len > 2.0f) {
        float ux = (ex - ox) / len, uy = (ey - oy) / len;
        float px = -uy, py = ux;  // perpendicular
        int tipLen = 10;
        Display::tft.drawLine(ex, ey,
            ex - (int)(ux*tipLen) + (int)(px*5),
            ey - (int)(uy*tipLen) + (int)(py*5), col);
        Display::tft.drawLine(ex, ey,
            ex - (int)(ux*tipLen) - (int)(px*5),
            ey - (int)(uy*tipLen) - (int)(py*5), col);
    }
    Display::tft.fillCircle(ox, oy, 4, Display::Colors::GREEN_DIM);
}

// Draw circular tilt compass dial (fixed)
static void drawDial() {
    Display::tft.drawCircle(CX, CY, (int)GLEN + 4, Display::Colors::GREEN_FAINT);
    // Cardinal ticks
    const int ticks = 12;
    for (int i = 0; i < ticks; i++) {
        float a = i * 2 * PI / ticks;
        float r1 = GLEN + 4, r2 = GLEN + (i % 3 == 0 ? 14 : 8);
        int x1 = CX + (int)(r1 * sinf(a));
        int y1 = CY - (int)(r1 * cosf(a));
        int x2 = CX + (int)(r2 * sinf(a));
        int y2 = CY - (int)(r2 * cosf(a));
        Display::tft.drawLine(x1, y1, x2, y2, Display::Colors::GREEN_DIM);
    }
    // Centre dot
    Display::tft.fillCircle(CX, CY, 3, Display::Colors::GREEN_FAINT);
}

static void drawGravityInfo(float gx, float gy, float gz) {
    // Tilt = angle from vertical (0 = level, 90 = on its side)
    float tiltRad = acosf(constrain(-gy, -1.0f, 1.0f));  // -gy = up component
    float tiltDeg = tiltRad * 180.0f / PI;
    // Azimuth of tilt in the horizontal plane
    float azimuth = atan2f(gx, gz) * 180.0f / PI;

    Display::tft.fillRect(0, INFO_Y, Display::SCREEN_W, 38, Display::Colors::BG);
    Display::tft.drawFastHLine(8, INFO_Y, Display::SCREEN_W - 16, Display::Colors::SEP);

    char buf[20];
    Display::tft.setTextColor(Display::Colors::GREEN, Display::Colors::BG);
    sprintf(buf, "TILT %.1f deg", tiltDeg);
    Display::tft.drawCentreString(buf, 120, INFO_Y + 4, 1);

    Display::tft.setTextColor(Display::Colors::GREEN_DIM, Display::Colors::BG);
    sprintf(buf, "AZ %.0f deg", azimuth < 0 ? azimuth + 360 : azimuth);
    Display::tft.drawCentreString(buf, 80, INFO_Y + 18, 1);

    // Slope %
    float slope = tanf(tiltRad) * 100.0f;
    sprintf(buf, "%.0f%%", fabsf(slope) > 999 ? 999.0f : slope);
    Display::tft.setTextColor(Display::Colors::AMBER, Display::Colors::BG);
    Display::tft.drawCentreString(buf, 190, INFO_Y + 18, 2);
    Display::tft.setTextColor(Display::Colors::GREEN_FAINT, Display::Colors::BG);
    Display::tft.drawCentreString("slope", 190, INFO_Y + 30, 1);
}

namespace GravityTab {

void drawTab() {
    Display::tft.fillRect(0, ImuTabs::CONTENT_Y, Display::SCREEN_W, ImuTabs::CONTENT_H, Display::Colors::BG);
    gravDrawn = false;
    prevGx = prevGy = prevGz = -9999;

    // Title hint
    Display::tft.setTextColor(Display::Colors::GREEN_FAINT, Display::Colors::BG);
    Display::tft.drawCentreString("GRAVITY VECTOR", 120, ImuTabs::CONTENT_Y + 4, 1);

    drawDial();

    float gx, gy, gz;
    getGravDevice(gx, gy, gz);
    drawArrow(gx, gy, gz, Display::Colors::GREEN);
    gravDrawn = true;
    drawGravityInfo(gx, gy, gz);
}

void tick() {
    if (!imuUpdate()) return;
    float gx, gy, gz;
    getGravDevice(gx, gy, gz);
    if (fabsf(gx - prevGx) < 0.005f &&
        fabsf(gy - prevGy) < 0.005f &&
        fabsf(gz - prevGz) < 0.005f) return;

    // Erase previous arrow area
    if (gravDrawn) {
        Display::tft.fillRect(CX - (int)GLEN - 16, ImuTabs::CONTENT_Y + 12,
                              ((int)GLEN + 16) * 2, INFO_Y - ImuTabs::CONTENT_Y - 12,
                              Display::Colors::BG);
    }
    drawDial();
    drawArrow(gx, gy, gz, Display::Colors::GREEN);
    gravDrawn = true;
    prevGx = gx; prevGy = gy; prevGz = gz;
    drawGravityInfo(gx, gy, gz);
}

} // namespace GravityTab
