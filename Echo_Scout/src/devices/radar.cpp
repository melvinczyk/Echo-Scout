#include <math.h>
#include "devices/radar.h"
#include "base/settings.h"
#include "devices/device_state.h"

// ── Device-frame smoothing (EMA per slot) ────────────────────────────────────
static float smoothedX[3] = {0, 0, 0};
static float smoothedY[3] = {0, 0, 0};
static float lastBlipX[3] = {0, 0, 0};
static float lastBlipY[3] = {0, 0, 0};
static uint8_t hitCount[3]  = {0, 0, 0};
static uint8_t dropCount[3] = {0, 0, 0};

// ── World-frame smoothing (angle + dist in world space) ──────────────────────
static float  s_wAngle[3] = {0, 0, 0};   // smoothed world-frame angle (deg)
static float  s_wDist[3]  = {0, 0, 0};   // smoothed world-frame distance (mm)
static bool   s_wInit[3]  = {false, false, false};

// ── Ghost filter: angle spread ring buffer ───────────────────────────────────
// Tracks the last N angle readings per slot. For a "stationary" target (speed≈0),
// a real object has a stable angle. A ghost oscillates — its spread gives it away
// even when individual per-frame deltas sneak under a threshold.
constexpr int  SPREAD_WIN  = 6;      // frames in window
static float   s_angHist[3][SPREAD_WIN] = {};
static uint8_t s_angIdx[3]   = {0, 0, 0};
static uint8_t s_angCount[3] = {0, 0, 0};
static float   s_prevAngle[3] = {0, 0, 0};

// ── IMU motion tracking ───────────────────────────────────────────────────────
static float   s_prevQR  = 1.0f, s_prevQI = 0.0f;
static float   s_prevQJ  = 0.0f, s_prevQK = 0.0f;
static float   s_devicePitch = 0.0f;   // world elevation of radar boresight (deg)
static uint8_t s_cooldown    = 0;      // post-motion settling frames

// Rotate vector (vx,vy,vz) by unit quaternion (qr,qi,qj,qk)
static void qRotate(float qr, float qi, float qj, float qk,
                    float vx, float vy, float vz,
                    float& rx, float& ry, float& rz) {
    float tx = 2.0f * (qj * vz - qk * vy);
    float ty = 2.0f * (qk * vx - qi * vz);
    float tz = 2.0f * (qi * vy - qj * vx);
    rx = vx + qr * tx + qj * tz - qk * ty;
    ry = vy + qr * ty + qk * tx - qi * tz;
    rz = vz + qr * tz + qi * ty - qj * tx;
}

// Called once per radar frame. Computes angular rate from Δq, sets
// deviceMoving / confidence, and extracts device pitch for world-frame tracking.
static void updateIMUMotion() {
    if (!ImuState::ready) {
        RadarState::deviceMoving = false;
        RadarState::confidence   = 1.0f;
        return;
    }

    float qr = ImuState::qR, qi = ImuState::qI;
    float qj = ImuState::qJ, qk = ImuState::qK;

    // Angular displacement this frame:
    //   cos(half_angle) = |q_prev · q_now|
    float dot = fabsf(s_prevQR*qr + s_prevQI*qi + s_prevQJ*qj + s_prevQK*qk);
    if (dot > 1.0f) dot = 1.0f;
    float angDisp = 2.0f * acosf(dot) * 180.0f / PI;   // degrees/frame

    // >1.2°/frame at 50 Hz ≈ >60°/s — clearly intentional hand motion
    constexpr float MOVE_THRESH    = 1.2f;
    constexpr uint8_t COOLDOWN_MAX = 10;   // frames of post-motion settling (~200ms)

    if (angDisp > MOVE_THRESH) {
        RadarState::deviceMoving = true;
        s_cooldown = COOLDOWN_MAX;
    } else if (s_cooldown > 0) {
        s_cooldown--;
        RadarState::deviceMoving = true;   // still settling
    } else {
        RadarState::deviceMoving = false;
    }

    // Confidence: 1.0 when still, reaches 0 at 4°/frame
    RadarState::confidence = 1.0f - constrain(angDisp / 4.0f, 0.0f, 1.0f);

    s_prevQR = qr; s_prevQI = qi; s_prevQJ = qj; s_prevQK = qk;

    // Device pitch: rotate the radar boresight (0,0,1) in sensor frame to world.
    // World Y is "up"; elevation = asin(world_y of rotated vector).
    float wx, wy, wz;
    qRotate(qr, qi, qj, qk, 0.0f, 0.0f, 1.0f, wx, wy, wz);
    s_devicePitch = asinf(constrain(wy, -1.0f, 1.0f)) * 180.0f / PI;
}


void radarInit() {
    unsigned long start = millis();
    while (millis() - start < 500) {
        if (Serial1.available()) {
            RadarState::found = true;
            return;
        }
    }
    RadarState::found = false;
    Serial.println("Radar not found");
}

int radarGetZone(float angleDeg) {
    if (angleDeg < -20.0f) return 0;
    if (angleDeg <   0.0f) return 1;
    if (angleDeg <  20.0f) return 2;
    return 3;
}

RawTarget parseTarget(const uint8_t* b) {
    RawTarget t;
    uint16_t rx = b[0] | (b[1] << 8);
    uint16_t ry = b[2] | (b[3] << 8);
    uint16_t rs = b[4] | (b[5] << 8);
    t.pixelDist = b[6] | (b[7] << 8);
    t.present = !(rx == 0 && ry == 0 && rs == 0);
    t.x = (rx & 0x7FFF);
    if (!(rx & 0x8000)) t.x = -t.x;
    t.y = (ry & 0x7FFF);
    if (!(ry & 0x8000)) t.y = -t.y;
    t.speed = (rs & 0x7FFF);
    if (!(rs & 0x8000)) t.speed = -t.speed;
    t.x = -t.x;
    if (t.present && t.y <= 0)             t.present = false;
    if (t.present && t.y < cfgMinRange())  t.present = false;
    if (t.present && t.y > 8000.0f)        t.present = false;
    if (t.present) {
        float a = fabsf(atan2f((float)t.x, (float)t.y) * 180.0f / PI);
        if (a > cfgMaxAngle()) t.present = false;
    }
    if (t.present && cfgSpeedGate() > 0 && abs(t.speed) > cfgSpeedGate())
        t.present = false;
    return t;
}

// blockNew: when true, hitCount is frozen so ghost targets born during device
// motion can never accumulate enough hits to be confirmed.
// Existing confirmed targets continue ageing out normally via dropCount.
void applyPersistence(RawTarget targets[3], bool blockNew) {
    for (int i = 0; i < 3; i++) {
        if (targets[i].present) {
            dropCount[i] = 0;
            if (!blockNew && hitCount[i] < cfgHits()) hitCount[i]++;
            if (hitCount[i] < cfgHits()) targets[i].present = false;
        } else {
            hitCount[i] = 0;
            if (dropCount[i] < cfgDrops()) dropCount[i]++;
            if (dropCount[i] < cfgDrops()) targets[i].present = true;
        }
    }
}

bool smoothTarget(int slot, bool wasTracked, float rawX, float rawY,
                  float& outX, float& outY) {
    if (cfgSmoothing() && wasTracked) {
        smoothedX[slot] = SMOOTH_ALPHA * rawX + (1.0f - SMOOTH_ALPHA) * smoothedX[slot];
        smoothedY[slot] = SMOOTH_ALPHA * rawY + (1.0f - SMOOTH_ALPHA) * smoothedY[slot];
    } else {
        smoothedX[slot] = rawX;
        smoothedY[slot] = rawY;
    }
    float dx = smoothedX[slot] - lastBlipX[slot];
    float dy = smoothedY[slot] - lastBlipY[slot];
    float moved = sqrtf(dx * dx + dy * dy);
    if (moved >= 180.0f && wasTracked) return false;
    if (moved > cfgMoveThresh() || !wasTracked) {
        lastBlipX[slot] = smoothedX[slot];
        lastBlipY[slot] = smoothedY[slot];
        outX = smoothedX[slot];
        outY = smoothedY[slot];
        return true;
    }
    return false;
}

void clearTargetSmoothing(int slot) {
    smoothedX[slot] = smoothedY[slot] = 0;
    lastBlipX[slot] = lastBlipY[slot] = 0;
    s_wInit[slot]    = false;
    s_angCount[slot] = 0;
    s_angIdx[slot]   = 0;
    s_prevAngle[slot] = 0;
}

void radarResetState() {
    for (int i = 0; i < 3; i++) {
        smoothedX[i] = smoothedY[i] = 0;
        lastBlipX[i] = lastBlipY[i] = 0;
        hitCount[i] = dropCount[i] = 0;
        s_wInit[i]    = false;
        s_angCount[i] = 0;
        s_angIdx[i]   = 0;
        s_prevAngle[i] = 0;
        RadarState::slotActive[i] = false;
        RadarState::slotX[i] = 0;
        RadarState::slotY[i] = 0;
    }
    for (int i = 0; i < 4; i++) RadarState::farZone[i] = false;
    RadarState::present      = false;
    RadarState::newFrame     = false;
    RadarState::deviceMoving = false;
    RadarState::confidence   = 1.0f;
    s_prevQR = ImuState::qR; s_prevQI = ImuState::qI;
    s_prevQJ = ImuState::qJ; s_prevQK = ImuState::qK;
    s_cooldown = 0;
}

static uint8_t frameBuf[30];
static size_t  frameIdx   = 0;
static uint8_t frameState = 0;

void radarProcessSerial() {
    while (Serial1.available()) {
        uint8_t b = Serial1.read();
        switch (frameState) {
        case 0: if (b == 0xAA) frameState = 1; break;
        case 1: frameState = (b == 0xFF) ? 2 : 0; break;
        case 2: frameState = (b == 0x03) ? 3 : 0; break;
        case 3:
            if (b == 0x00) { frameIdx = 0; frameState = 4; }
            else              frameState = 0;
            break;
        case 4:
            frameBuf[frameIdx++] = b;
            if (frameIdx >= 26) {
                if (frameBuf[24] == 0x55 && frameBuf[25] == 0xCC) {
                    RadarState::ready = true;

                    // ── Step 1: Update IMU motion state ───────────────────
                    updateIMUMotion();

                    // Motion gate: while device is moving, block new target
                    // confirmations by zeroing hitCount. Confirmed targets keep
                    // their dropCount so they persist briefly rather than flashing.
                    if (RadarState::deviceMoving) {
                        for (int i = 0; i < 3; i++) hitCount[i] = 0;
                        // Still process the frame so existing targets age out
                        // naturally — do NOT wipe slotActive or dropCount.
                    }

                    // ── Step 2: Parse + persistence ───────────────────────
                    RawTarget t[3];
                    t[0] = parseTarget(frameBuf + 0);
                    t[1] = parseTarget(frameBuf + 8);
                    t[2] = parseTarget(frameBuf + 16);
                    applyPersistence(t, false);

                    RadarState::present = false;
                    float bestDist = cfgAccRange() + 1;
                    for (int i = 0; i < 4; i++) RadarState::farZone[i] = false;

                    for (int i = 0; i < 3; i++) {
                        if (t[i].present) {
                            float dist  = sqrtf((float)t[i].x * t[i].x +
                                                (float)t[i].y * t[i].y);
                            float angle = atan2f((float)t[i].x, (float)t[i].y)
                                          * 180.0f / PI;

                            // ── Ghost filter ──────────────────────────────
                            // Layer A — per-frame delta: instant kill if angle
                            // jumps while speed is near zero.
                            float angleDelta = fabsf(angle - s_prevAngle[i]);
                            s_prevAngle[i]   = angle;
                            constexpr float STAT_SPEED  = 10.0f;  // cm/s — "stationary"
                            constexpr float DELTA_LIMIT = 8.0f;   // deg/frame hard cap
                            constexpr float SPREAD_LIMIT= 14.0f;  // deg over SPREAD_WIN
                            bool isStationary = fabsf(t[i].speed) < STAT_SPEED;
                            bool killed = false;

                            if (isStationary && angleDelta > DELTA_LIMIT) {
                                t[i].present = false;
                                hitCount[i]  = 0;
                                s_angCount[i]= 0;
                                killed = true;
                            }

                            // Layer B — spread gate: accumulate angle history and
                            // reject if the spread over SPREAD_WIN frames is too
                            // large for a supposedly stationary target.
                            if (!killed) {
                                s_angHist[i][s_angIdx[i]] = angle;
                                s_angIdx[i] = (s_angIdx[i] + 1) % SPREAD_WIN;
                                if (s_angCount[i] < SPREAD_WIN) s_angCount[i]++;

                                if (isStationary && s_angCount[i] >= 3) {
                                    float lo = s_angHist[i][0], hi = s_angHist[i][0];
                                    for (int k = 1; k < s_angCount[i]; k++) {
                                        if (s_angHist[i][k] < lo) lo = s_angHist[i][k];
                                        if (s_angHist[i][k] > hi) hi = s_angHist[i][k];
                                    }
                                    if (hi - lo > SPREAD_LIMIT) {
                                        t[i].present = false;
                                        hitCount[i]  = 0;
                                        s_angCount[i]= 0;
                                    }
                                }
                            }

                            if (dist <= cfgAccRange()) {
                                float outX, outY;
                                bool wasActive = RadarState::slotActive[i];

                                if (smoothTarget(i, wasActive,
                                                 t[i].x, t[i].y, outX, outY)) {

                                    // ── Step 3: World-frame smoothing ─────
                                    // Smooth angle in world space so blips stay
                                    // stable as device tilts (rotation corrected).
                                    float rawWorldAngle = angle + s_devicePitch;

                                    if (!s_wInit[i] || !wasActive) {
                                        s_wAngle[i] = rawWorldAngle;
                                        s_wDist[i]  = dist;
                                        s_wInit[i]  = true;
                                    } else {
                                        s_wAngle[i] = SMOOTH_ALPHA * rawWorldAngle
                                                    + (1.0f - SMOOTH_ALPHA) * s_wAngle[i];
                                        s_wDist[i]  = SMOOTH_ALPHA * dist
                                                    + (1.0f - SMOOTH_ALPHA) * s_wDist[i];
                                    }

                                    // Project back to device frame for display
                                    float devRad = (s_wAngle[i] - s_devicePitch)
                                                   * PI / 180.0f;
                                    RadarState::slotX[i] = s_wDist[i] * sinf(devRad);
                                    RadarState::slotY[i] = s_wDist[i] * cosf(devRad);
                                    RadarState::slotActive[i] = true;
                                }
                            } else {
                                RadarState::slotActive[i] = false;
                                clearTargetSmoothing(i);
                                RadarState::farZone[radarGetZone(angle)] = true;
                            }

                            if (dist < bestDist) {
                                bestDist = dist;
                                RadarState::distance = dist;
                                RadarState::azimuth  = angle;
                                RadarState::speed    = t[i].speed;
                                RadarState::present  = true;
                            }
                        } else {
                            RadarState::slotActive[i] = false;
                            clearTargetSmoothing(i);
                        }
                    }

                    RadarState::newFrame = true;
                }
                frameState = 0;
                frameIdx   = 0;
            }
            break;
        }
    }
}
