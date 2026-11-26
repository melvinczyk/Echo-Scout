#include <math.h>
#include "screens/tracker_screen.h"
#include "devices/device_state.h"
#include "devices/imu.h"
#include "base/display.h"
#include "devices/touch.h"
#include "base/screen_manager.h"

using namespace TrackerScreen;

// ── Waypoint storage ──────────────────────────────────────────────────────────
struct Waypoint { float x, y, z; };   // metres from start, world frame

static constexpr int MAX_WP    = 1500;
static Waypoint  s_path[MAX_WP];
static int       s_nPts        = 0;
static bool      s_recording   = false;

// ── Path stats ────────────────────────────────────────────────────────────────
static float s_posX = 0, s_posY = 0, s_posZ = 0;  // current position (m)
static float s_totalDist = 0.0f;
static int   s_stepCount = 0;

// ── Stride length setting (metres) ───────────────────────────────────────────
// Typical adult stride ≈ 0.72 m.  User can adjust via +/- in the UI.
static float s_strideLenM = 0.72f;
static constexpr float STRIDE_MIN = 0.30f;
static constexpr float STRIDE_MAX = 1.20f;
static constexpr float STRIDE_STEP = 0.02f;

// ── Step detection ────────────────────────────────────────────────────────────
// Detect footstep impacts as peaks in total linear-acceleration magnitude.
// Walking produces periodic peaks of 1.5–4 m/s² at 1–3 Hz cadence.
// This is event-based (not integration), so there is NO drift accumulation.
static constexpr float    STEP_PEAK_THRESH = 1.2f;   // m/s² — minimum peak
static constexpr uint32_t STEP_MIN_MS      = 280;    // ≈ 214 steps/min max
static constexpr float    LPF_ALPHA        = 0.25f;  // smoothing for peak tracking

static float    s_lpfMag    = 0.0f;   // low-pass filtered |linAcc|
static float    s_peakMag   = 0.0f;   // running peak tracker
static bool     s_inPeak    = false;  // currently above threshold
static uint32_t s_lastStepMs = 0;

// Extract world-frame forward heading and elevation pitch from IMU quaternion.
// Rotates the device's +Z boresight vector into world space.
static void getHeadingPitch(float& headingRad, float& pitchRad) {
    float qr = ImuState::qR, qi = ImuState::qI;
    float qj = ImuState::qJ, qk = ImuState::qK;
    // Rotate (0, 0, 1) by quaternion
    float tx = 2.0f * (qj - 0.0f);
    float ty = 2.0f * (qk * 0.0f - qi);
    float tz = 2.0f * (qi * 0.0f - qj * 0.0f);
    float wx =  0.0f + qr * (2.0f*(qj*1.0f - qk*0.0f))
                     + qj  * (2.0f*(qi*0.0f - qj*0.0f))
                     - qk  * (2.0f*(qk*0.0f - qi*1.0f));
    float wy =  0.0f + qr * (2.0f*(qk*0.0f - qi*1.0f))
                     + qk  * (2.0f*(qj*1.0f - qk*0.0f))
                     - qi  * (2.0f*(qi*0.0f - qj*0.0f));
    float wz =  1.0f + qr * (2.0f*(qi*0.0f - qj*0.0f))
                     + qi  * (2.0f*(qk*0.0f - qi*1.0f))
                     - qj  * (2.0f*(qj*1.0f - qk*0.0f));
    // Use direct quaternion rotation formula
    // v' = q*v*q^-1 using the cross product form:
    // t = 2 * cross(q.xyz, v)
    // v' = v + q.w * t + cross(q.xyz, t)
    float vx = 0.0f, vy = 0.0f, vz = 1.0f;
    float tcx = 2.0f*(qj*vz - qk*vy);
    float tcy = 2.0f*(qk*vx - qi*vz);
    float tcz = 2.0f*(qi*vy - qj*vx);
    wx = vx + qr*tcx + (qj*tcz - qk*tcy);
    wy = vy + qr*tcy + (qk*tcx - qi*tcz);
    wz = vz + qr*tcz + (qi*tcy - qj*tcx);

    headingRad = atan2f(wx, wz);                          // horizontal heading
    pitchRad   = asinf(constrain(wy, -1.0f, 1.0f));       // elevation angle
}

// Called each IMU tick. Returns true if a step was detected this frame.
static bool detectStep() {
    float mag = sqrtf(ImuState::linAccX * ImuState::linAccX +
                      ImuState::linAccY * ImuState::linAccY +
                      ImuState::linAccZ * ImuState::linAccZ);

    s_lpfMag = LPF_ALPHA * mag + (1.0f - LPF_ALPHA) * s_lpfMag;

    bool stepDetected = false;

    if (s_lpfMag > STEP_PEAK_THRESH) {
        s_inPeak = true;
        if (s_lpfMag > s_peakMag) s_peakMag = s_lpfMag;
    } else if (s_inPeak) {
        // Falling edge of peak — step event
        uint32_t now = millis();
        if (s_peakMag >= STEP_PEAK_THRESH && now - s_lastStepMs >= STEP_MIN_MS) {
            s_lastStepMs = now;
            stepDetected = true;
        }
        s_inPeak   = false;
        s_peakMag  = 0.0f;
    }

    return stepDetected;
}

// ── View rotation (finger drag) ───────────────────────────────────────────────
static float s_viewYaw    =  0.4f;
static float s_viewPitch  = -0.35f;
static int   s_dragStartX = 0, s_dragStartY = 0;
static float s_dragBaseYaw = 0, s_dragBasePitch = 0;
static bool  s_dragInViz  = false;

// ── Projection ────────────────────────────────────────────────────────────────
static constexpr float PROJ_DIST  = 260.0f;
static constexpr float PROJ_SCALE = 85.0f;

static void applyViewRot(float x, float y, float z,
                         float& rx, float& ry, float& rz) {
    float cy = cosf(s_viewYaw),   sy = sinf(s_viewYaw);
    float x1 = x*cy + z*sy,       z1 = -x*sy + z*cy;
    float cp = cosf(s_viewPitch), sp = sinf(s_viewPitch);
    rx = x1;
    ry = y*cp - z1*sp;
    rz = y*sp + z1*cp;
}

static bool project(float wx, float wy, float wz, float sc,
                    int& sx, int& sy) {
    float rx, ry, rz;
    applyViewRot(wx*sc, wy*sc, wz*sc, rx, ry, rz);
    float s = PROJ_DIST / (PROJ_DIST + rz * PROJ_SCALE);
    sx = VIZ_CX + (int)(rx * PROJ_SCALE * s);
    sy = VIZ_CY - (int)(ry * PROJ_SCALE * s);
    return sx >= 0 && sx < Display::SCREEN_W &&
           sy >= VIZ_Y && sy < VIZ_Y + VIZ_H;
}

// ── Colour by elevation ───────────────────────────────────────────────────────
static uint16_t elevColor(float t) {
    t = constrain(t, 0.0f, 1.0f);
    uint8_t r, g, b;
    if (t < 0.5f) {
        float f = t * 2.0f;
        r = 0; g = (uint8_t)(f * 200); b = (uint8_t)((1.0f-f)*255);
    } else {
        float f = (t - 0.5f) * 2.0f;
        r = (uint8_t)(f*255); g = (uint8_t)((1.0f-f)*200); b = 0;
    }
    return (uint16_t)(((r>>3)<<11)|((g>>2)<<5)|(b>>3));
}

// ── Drawing ───────────────────────────────────────────────────────────────────
static void drawStatsBar() {
    Display::tft.fillRect(0, HDR_H, Display::SCREEN_W, STAT_H, Display::Colors::BG);
    Display::tft.drawFastHLine(0, HDR_H+STAT_H-1, Display::SCREEN_W, Display::Colors::SEP);
    char buf[48];
    if (!s_recording && s_nPts == 0) {
        Display::tft.setTextColor(Display::Colors::GREEN_FAINT, Display::Colors::BG);
        Display::tft.drawCentreString("PRESS REC THEN WALK", 120, HDR_H+4, 1);
    } else {
        sprintf(buf, "%d steps  %.1fm  elev%+.1fm",
                s_stepCount, s_totalDist, s_posY);
        Display::tft.setTextColor(Display::Colors::GREEN, Display::Colors::BG);
        Display::tft.drawString(buf, 4, HDR_H+4, 1);
    }
}

static void drawButtons() {
    Display::tft.fillRect(0, BTN_Y, Display::SCREEN_W, BTN_H, Display::Colors::BG);
    Display::tft.drawFastHLine(0, BTN_Y, Display::SCREEN_W, Display::Colors::SEP);

    // REC / STOP
    uint16_t recCol  = s_recording ? Display::Colors::RED : Display::Colors::GREEN;
    Display::tft.drawRect(4, BTN_Y+6, 74, 30, recCol);
    Display::tft.setTextColor(recCol, Display::Colors::BG);
    Display::tft.drawCentreString(s_recording ? "STOP" : "REC", 41, BTN_Y+13, 2);

    // Stride length adjustment
    Display::tft.setTextColor(Display::Colors::AMBER, Display::Colors::BG);
    Display::tft.drawRect(82, BTN_Y+6, 18, 30, Display::Colors::AMBER);
    Display::tft.drawCentreString("-", 91, BTN_Y+13, 2);
    char sbuf[8]; sprintf(sbuf,"%.2fm", s_strideLenM);
    Display::tft.drawCentreString(sbuf, 130, BTN_Y+13, 2);
    Display::tft.drawRect(154, BTN_Y+6, 18, 30, Display::Colors::AMBER);
    Display::tft.drawCentreString("+", 163, BTN_Y+13, 2);

    // CLEAR
    Display::tft.drawRect(176, BTN_Y+6, 60, 30, Display::Colors::GREEN_DIM);
    Display::tft.setTextColor(Display::Colors::GREEN_DIM, Display::Colors::BG);
    Display::tft.drawCentreString("CLR", 206, BTN_Y+13, 2);
}

static void drawPath() {
    Display::tft.fillRect(0, VIZ_Y, Display::SCREEN_W, VIZ_H, Display::Colors::BG);

    if (s_nPts < 2) {
        Display::tft.setTextColor(Display::Colors::GREEN_FAINT, Display::Colors::BG);
        Display::tft.drawCentreString("WALK TO RECORD PATH", VIZ_CX, VIZ_CY-6, 1);
        Display::tft.drawCentreString("STRIDE LENGTH CALIBRATED IN BUTTONS", VIZ_CX, VIZ_CY+8, 1);
        return;
    }

    // Bounding box
    float minX=s_path[0].x, maxX=s_path[0].x;
    float minY=s_path[0].y, maxY=s_path[0].y;
    float minZ=s_path[0].z, maxZ=s_path[0].z;
    for (int i=1;i<s_nPts;i++) {
        if (s_path[i].x<minX) minX=s_path[i].x;
        if (s_path[i].x>maxX) maxX=s_path[i].x;
        if (s_path[i].y<minY) minY=s_path[i].y;
        if (s_path[i].y>maxY) maxY=s_path[i].y;
        if (s_path[i].z<minZ) minZ=s_path[i].z;
        if (s_path[i].z>maxZ) maxZ=s_path[i].z;
    }
    float span = maxX-minX;
    if (maxY-minY > span) span = maxY-minY;
    if (maxZ-minZ > span) span = maxZ-minZ;
    if (span < 0.5f) span = 0.5f;
    float sc = 1.0f / span;
    float cx=(minX+maxX)*0.5f, cy=(minY+maxY)*0.5f, cz=(minZ+maxZ)*0.5f;
    float elevRange = maxY - minY;

    // Ground plane
    float gy = minY - cy;
    float gx[4] = {minX-cx, maxX-cx, maxX-cx, minX-cx};
    float gz[4] = {minZ-cz, minZ-cz, maxZ-cz, maxZ-cz};
    for (int i=0;i<4;i++) {
        int j=(i+1)%4, ax,ay,bx,by;
        project(gx[i],gy,gz[i],sc,ax,ay);
        project(gx[j],gy,gz[j],sc,bx,by);
        Display::tft.drawLine(ax,ay,bx,by,Display::Colors::GREEN_FAINT);
    }

    // Path segments
    int prevSx=-1, prevSy=-1;
    for (int i=0;i<s_nPts;i++) {
        int sx,sy;
        if (!project(s_path[i].x-cx, s_path[i].y-cy, s_path[i].z-cz, sc, sx, sy)) {
            prevSx=-1; continue;
        }
        float t = (elevRange>0.01f) ? (s_path[i].y-minY)/elevRange : 0.5f;
        uint16_t col = elevColor(t);
        if (prevSx>=0) Display::tft.drawLine(prevSx,prevSy,sx,sy,col);
        if (i==0 || i==s_nPts-1) Display::tft.fillCircle(sx,sy,3,col);
        else                      Display::tft.drawPixel(sx,sy,col);
        prevSx=sx; prevSy=sy;
    }

    // Start marker
    int ox,oy;
    if (project(s_path[0].x-cx, s_path[0].y-cy, s_path[0].z-cz, sc, ox, oy))
        Display::tft.drawCircle(ox,oy,5,Display::Colors::GREEN);

    // Elevation legend
    for (int i=0;i<50;i++) {
        float t=i/49.0f;
        Display::tft.drawPixel(Display::SCREEN_W-6, VIZ_Y+4+(49-i), elevColor(t));
    }
    Display::tft.setTextColor(Display::Colors::GREEN_FAINT, Display::Colors::BG);
    char ebuf[10]; sprintf(ebuf,"+%.1fm",elevRange);
    Display::tft.drawRightString(ebuf, Display::SCREEN_W-8, VIZ_Y+2, 1);
    Display::tft.drawRightString("0", Display::SCREEN_W-8, VIZ_Y+48, 1);
}

static void resetPath() {
    s_nPts=0; s_stepCount=0;
    s_posX=s_posY=s_posZ=0.0f;
    s_totalDist=0.0f;
    s_lpfMag=0.0f; s_peakMag=0.0f; s_inPeak=false;
    s_lastStepMs=0;
}

// ── Public API ────────────────────────────────────────────────────────────────
void drawTrackerBase() {
    Display::tft.fillScreen(Display::Colors::BG);
    Display::drawHeader("PATH TRACKER", false);
    drawStatsBar();
    drawButtons();
    drawPath();
}

void tickTracker() {
    if (!imuUpdate()) return;
    if (!ImuState::linAccReady) return;
    if (!s_recording) return;

    if (!detectStep()) return;   // only act on confirmed steps

    // ── Step confirmed — compute displacement from heading + pitch ────────────
    float heading, pitch;
    getHeadingPitch(heading, pitch);

    float hDist = s_strideLenM * cosf(pitch);   // horizontal component
    float vDist = s_strideLenM * sinf(pitch);   // vertical component

    float dx = hDist * sinf(heading);
    float dz = hDist * cosf(heading);
    float dy = vDist;

    s_posX += dx; s_posY += dy; s_posZ += dz;
    s_totalDist += s_strideLenM;
    s_stepCount++;

    if (s_nPts < MAX_WP)
        s_path[s_nPts++] = { s_posX, s_posY, s_posZ };

    drawPath();
    drawStatsBar();
}

void handleTrackerTouch(int tx, int ty) {
    // REC / STOP
    if (inRect(tx, ty, 4, BTN_Y+6, 74, 30)) {
        s_recording = !s_recording;
        if (s_recording && s_nPts == 0) {
            s_path[s_nPts++] = {0, 0, 0};  // origin waypoint
        }
        drawButtons(); drawStatsBar(); return;
    }
    // Stride -
    if (inRect(tx, ty, 82, BTN_Y+6, 18, 30)) {
        if (s_strideLenM > STRIDE_MIN) s_strideLenM -= STRIDE_STEP;
        drawButtons(); return;
    }
    // Stride +
    if (inRect(tx, ty, 154, BTN_Y+6, 18, 30)) {
        if (s_strideLenM < STRIDE_MAX) s_strideLenM += STRIDE_STEP;
        drawButtons(); return;
    }
    // CLEAR
    if (inRect(tx, ty, 176, BTN_Y+6, 60, 30)) {
        s_recording = false;
        resetPath();
        drawButtons(); drawStatsBar(); drawPath(); return;
    }
}

void handleTrackerDragBegin(int tx, int ty) {
    s_dragStartX=tx; s_dragStartY=ty;
    s_dragBaseYaw=s_viewYaw; s_dragBasePitch=s_viewPitch;
    s_dragInViz=(ty>=VIZ_Y && ty<BTN_Y);
}

void handleTrackerDrag(int tx, int ty) {
    if (!s_dragInViz) return;
    constexpr float SENS=0.007f;
    s_viewYaw   = s_dragBaseYaw   + (tx-s_dragStartX)*SENS;
    s_viewPitch = s_dragBasePitch - (ty-s_dragStartY)*SENS;
    s_viewPitch = constrain(s_viewPitch,-1.4f,1.4f);
    drawPath();
}

namespace TrackerScreen { bool dragWasInViz() { return s_dragInViz; } }
