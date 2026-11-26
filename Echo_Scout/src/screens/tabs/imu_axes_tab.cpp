// 3D world axes + device frame tab
// Draws fixed world XYZ axes and the device's local axes rotating in real-time.
// Useful for understanding exact 3D orientation relative to world frame.
#include "tabs/imu_tabs.h"

namespace {
    constexpr int  CX     = 120;
    constexpr int  CY     = 148;
    constexpr float AXLEN = 70.0f;   // world axis half-length in px
    constexpr float DEVLEN= 80.0f;   // device axis length in px
    constexpr float PDIST = 250.0f;  // perspective distance
    constexpr int  INFO_Y = 248;

    // Previous device axis tips for erase
    int prevDX[3][2], prevDY[3][2];
    bool axesDrawn = false;
    float prevQR = -9999;
}

// Perspective project a 3D point to screen
static void proj(float x, float y, float z, int& sx, int& sy) {
    float s = PDIST / (PDIST + z);
    sx = CX + (int)(x * s);
    sy = CY - (int)(y * s);
}

// Rotate a vector by the IMU quaternion (device orientation)
static void rotByQuat(float ix, float iy, float iz, float& ox, float& oy, float& oz) {
    float r = ImuState::qR, qi = ImuState::qI, qj = ImuState::qJ, qk = ImuState::qK;
    float tx = 2.0f*(qj*iz - qk*iy);
    float ty = 2.0f*(qk*ix - qi*iz);
    float tz = 2.0f*(qi*iy - qj*ix);
    ox = ix + r*tx + (qj*tz - qk*ty);
    oy = iy + r*ty + (qk*tx - qi*tz);
    oz = iz + r*tz + (qi*ty - qj*tx);
}

// Draw world axes (static, thin, dimmer)
static void drawWorldAxes() {
    // World X → right (red-dim), Y → up (green-dim), Z → into screen (blue-dim)
    struct { float ex,ey,ez; uint16_t col; const char* lbl; } axes[] = {
        { 1, 0, 0, 0xA000, "X" },
        { 0, 1, 0, 0x0280, "Y" },
        { 0, 0,-1, 0x0010, "Z" },
    };
    int cx0, cy0; proj(0,0,0, cx0, cy0);
    for (auto& a : axes) {
        int ex, ey;
        proj(a.ex * AXLEN, a.ey * AXLEN, a.ez * AXLEN, ex, ey);
        Display::tft.drawLine(cx0, cy0, ex, ey, a.col);
        Display::tft.setTextColor(a.col, Display::Colors::BG);
        Display::tft.drawString(a.lbl, ex+2, ey-4, 1);
    }
    Display::tft.fillCircle(cx0, cy0, 3, Display::Colors::GREEN_FAINT);
}

// Draw device local axes, rotated by quaternion
static void drawDeviceAxes(bool erase) {
    // Device axes: local X, Y, Z
    struct { float ex,ey,ez; uint16_t col; const char* lbl; } axes[] = {
        { 1, 0, 0, Display::Colors::RED,   "x" },
        { 0, 1, 0, Display::Colors::GREEN, "y" },
        { 0, 0,-1, 0x001F,                 "z" },
    };
    int cx0, cy0; proj(0,0,0, cx0, cy0);

    for (int i = 0; i < 3; i++) {
        float rx, ry, rz;
        rotByQuat(axes[i].ex, axes[i].ey, axes[i].ez, rx, ry, rz);
        int ex = CX + (int)(rx * DEVLEN * PDIST / (PDIST + rz * DEVLEN));
        int ey = CY - (int)(ry * DEVLEN * PDIST / (PDIST + rz * DEVLEN));
        ex = constrain(ex, 4, Display::SCREEN_W - 4);
        ey = constrain(ey, ImuTabs::CONTENT_Y + 4, INFO_Y - 4);

        if (erase && axesDrawn) {
            Display::tft.drawLine(cx0, cy0, prevDX[i][0], prevDY[i][0], Display::Colors::BG);
            Display::tft.fillRect(prevDX[i][0]-2, prevDY[i][0]-5, 8, 8, Display::Colors::BG);
        }
        if (!erase) {
            // thick line for device axes
            Display::tft.drawLine(cx0, cy0, ex, ey, axes[i].col);
            Display::tft.drawLine(cx0-1, cy0, ex-1, ey, axes[i].col);
            Display::tft.setTextColor(axes[i].col, Display::Colors::BG);
            Display::tft.drawString(axes[i].lbl, ex + 2, ey - 4, 1);
            prevDX[i][0] = ex; prevDY[i][0] = ey;
        }
    }
}

static void drawInfo() {
    float roll, pitch, yaw;
    ImuTabs::toEuler(roll, pitch, yaw);
    Display::tft.fillRect(0, INFO_Y, Display::SCREEN_W, 30, Display::Colors::BG);
    Display::tft.drawFastHLine(8, INFO_Y, Display::SCREEN_W - 16, Display::Colors::SEP);
    char buf[12];
    Display::tft.setTextColor(Display::Colors::GREEN_DIM, Display::Colors::BG);
    sprintf(buf, "R%+.0f", roll);
    Display::tft.drawCentreString(buf, 40, INFO_Y + 4, 1);
    sprintf(buf, "P%+.0f", pitch);
    Display::tft.drawCentreString(buf, 120, INFO_Y + 4, 1);
    sprintf(buf, "Y%+.0f", yaw);
    Display::tft.drawCentreString(buf, 200, INFO_Y + 4, 1);
    Display::tft.setTextColor(Display::Colors::GREEN_FAINT, Display::Colors::BG);
    Display::tft.drawCentreString("ROLL        PITCH        YAW", 120, INFO_Y + 16, 1);
}

namespace AxesTab {

void drawTab() {
    Display::tft.fillRect(0, ImuTabs::CONTENT_Y, Display::SCREEN_W, ImuTabs::CONTENT_H, Display::Colors::BG);
    axesDrawn = false;
    prevQR = -9999;
    // Legend
    Display::tft.setTextColor(0xA000, Display::Colors::BG);
    Display::tft.drawString("X", 4, ImuTabs::CONTENT_Y + 4, 1);
    Display::tft.setTextColor(0x0280, Display::Colors::BG);
    Display::tft.drawString("Y", 4, ImuTabs::CONTENT_Y + 14, 1);
    Display::tft.setTextColor(0x0010, Display::Colors::BG);
    Display::tft.drawString("Z", 4, ImuTabs::CONTENT_Y + 24, 1);
    Display::tft.setTextColor(Display::Colors::GREEN_FAINT, Display::Colors::BG);
    Display::tft.drawString("world", 12, ImuTabs::CONTENT_Y + 4, 1);
    Display::tft.setTextColor(Display::Colors::GREEN_DIM, Display::Colors::BG);
    Display::tft.drawString("device xyz (thick)", 12, ImuTabs::CONTENT_Y + 14, 1);

    drawWorldAxes();
    drawDeviceAxes(false);
    axesDrawn = true;
    drawInfo();
}

void tick() {
    if (!imuUpdate()) return;
    if (fabsf(ImuState::qR - prevQR) < 0.003f) return;
    prevQR = ImuState::qR;
    drawDeviceAxes(true);   // erase old
    drawWorldAxes();        // redraw world (static, but may have been overwritten)
    drawDeviceAxes(false);  // draw new
    axesDrawn = true;
    drawInfo();
}

} // namespace AxesTab
