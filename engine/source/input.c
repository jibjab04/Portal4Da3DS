#include "input.h"
#include "config.h"
#include "entity.h"
#include "math3d.h"
#include <string.h>
#include <math.h>

InputState g_input;
static bool s_gyroEnabled = false;
static bool s_cheatWasHeld = false;
static float s_abxyYawHold = 0.0f;
static int   s_abxyYawDir = 0;
static float s_abxyPitchHold = 0.0f;
static int   s_abxyPitchDir = 0;

void input_init(void) {
    memset(&g_input, 0, sizeof(g_input));
    s_abxyYawHold = 0.0f;
    s_abxyYawDir = 0;
    s_abxyPitchHold = 0.0f;
    s_abxyPitchDir = 0;
    if (R_SUCCEEDED(HIDUSER_EnableGyroscope())) {
        s_gyroEnabled = true;
    }
}

void input_shutdown(void) {
    if (s_gyroEnabled) {
        HIDUSER_DisableGyroscope();
        s_gyroEnabled = false;
    }
}

static float apply_deadzone(int16_t raw, float maxVal, float dz) {
    float v = (float)raw / maxVal;
    if (fabsf(v) < dz) return 0.0f;
    float s = (fabsf(v) - dz) / (1.0f - dz);
    if (s > 1.0f) s = 1.0f;
    return v < 0 ? -s : s;
}

static float abxy_accel_mult(float holdSec, float maxBoost) {
    // Crisp 1:1 fine aiming for short taps (<= 0.14s), then a very gentle smoothstep ramp
    if (holdSec <= 0.14f) return 1.0f;
    float u = (holdSec - 0.14f) / 0.41f;
    if (u > 1.0f) u = 1.0f;
    float s = u * u * (3.0f - 2.0f * u);
    return 1.0f + maxBoost * s;
}

void input_poll(float dt, bool inMenu) {
    hidScanInput();
    u32 kDown = hidKeysDown();
    u32 kHeld = hidKeysHeld();

    circlePosition cpad = {0, 0};
    circlePosition cstick = {0, 0};
    hidCircleRead(&cpad);
    hidCstickRead(&cstick);

    touchPosition tp = {0, 0};
    bool wasDown = g_input.touchDown;
    g_input.touchDown = (kHeld & KEY_TOUCH) != 0;
    g_input.touchJustPressed = g_input.touchDown && !wasDown;
    if (g_input.touchDown) {
        hidTouchRead(&tp);
        if (!wasDown) {
            g_input.prevTouchX = tp.px;
            g_input.prevTouchY = tp.py;
        } else {
            g_input.prevTouchX = g_input.touchX;
            g_input.prevTouchY = g_input.touchY;
        }
        g_input.touchX = tp.px;
        g_input.touchY = tp.py;
    } else {
        g_input.touchStartedInLookPad = false;
    }

    // Reset per-frame outputs
    g_input.moveFwd = 0.0f;
    g_input.moveRight = 0.0f;
    g_input.lookYaw = 0.0f;
    g_input.lookPitch = 0.0f;
    g_input.jumpPressed = g_input.btnJumpPressed;
    g_input.usePressed = g_input.btnUsePressed;
    g_input.throwPressed = g_input.btnThrowPressed;
    g_input.fireBlue = g_input.btnFireBlue;
    g_input.fireOrange = g_input.btnFireOrange;
    g_input.resetPortals = false;
    g_input.pausePressed = false;
    g_input.recenterGyro = g_input.btnResetView;
    g_input.cheatComboPressed = false;

    // Secret developer/cheats combo: START + SELECT + R held simultaneously!
    bool cheatHeld = (kHeld & (KEY_START | KEY_SELECT | KEY_R)) == (KEY_START | KEY_SELECT | KEY_R);
    if (cheatHeld && !s_cheatWasHeld) {
        g_input.cheatComboPressed = true;
    }
    s_cheatWasHeld = cheatHeld;

    if (!cheatHeld) {
        g_input.pausePressed = (kDown & KEY_START) != 0;
    }

    // Clear one-shot virtual buttons (UI sets them again each frame)
    g_input.btnJumpPressed = false;
    g_input.btnUsePressed = false;
    g_input.btnThrowPressed = false;
    g_input.btnFireBlue = false;
    g_input.btnFireOrange = false;
    g_input.btnResetView = false;

    if (inMenu || cheatHeld) {
        s_abxyYawHold = 0.0f;
        s_abxyYawDir = 0;
        s_abxyPitchHold = 0.0f;
        s_abxyPitchDir = 0;
        return;
    }

    float sens = g_cfg.sensitivity;
    float ySign = g_cfg.invert_y ? -1.0f : 1.0f;
    float padX = apply_deadzone(cpad.dx, 150.0f, 0.14f);
    float padY = apply_deadzone(cpad.dy, 150.0f, 0.14f);
    float csX  = apply_deadzone(cstick.dx, 140.0f, 0.15f);
    float csY  = apply_deadzone(cstick.dy, 140.0f, 0.15f);

    float lookRateYaw   = 135.0f * sens * dt;
    float lookRatePitch = 105.0f * sens * dt;

    // Portals on L / R (and ZL / ZR on New 3DS) across all schemes!
    if (kDown & (KEY_L | KEY_ZL)) g_input.fireBlue = true;
    if (kDown & (KEY_R | KEY_ZR)) g_input.fireOrange = true;
    if (kDown & KEY_SELECT) g_input.resetPortals = true;
    // Allow throwing held prop by short-holding Use? Wait: instant throw with Y when holding a prop
    // (or bottom-screen THROW button in all schemes!). Keep Classic Y for look.
    bool holdingProp = (g_player.heldEnt >= 0);

    if (g_cfg.control_scheme != CTRL_CLASSIC) {
        s_abxyYawHold = 0.0f;
        s_abxyYawDir = 0;
        s_abxyPitchHold = 0.0f;
        s_abxyPitchDir = 0;
    }

    switch (g_cfg.control_scheme) {
        case CTRL_CLASSIC:
        default: {
            // Motion on Circle Pad
            g_input.moveFwd = padY;
            g_input.moveRight = padX;
            // Camera on ABXY (A=Right, Y=Left, X=Up, B=Down) with a very slight per-axis accel curve
            int yawDir   = ((kHeld & KEY_Y) ? 1 : 0) - ((kHeld & KEY_A) ? 1 : 0);
            int pitchDir = ((kHeld & KEY_B) ? 1 : 0) - ((kHeld & KEY_X) ? 1 : 0);
            if (yawDir != 0 && yawDir == s_abxyYawDir) {
                s_abxyYawHold = fminf(s_abxyYawHold + dt, 1.0f);
            } else {
                s_abxyYawHold = 0.0f;
                s_abxyYawDir = yawDir;
            }
            if (pitchDir != 0 && pitchDir == s_abxyPitchDir) {
                s_abxyPitchHold = fminf(s_abxyPitchHold + dt, 1.0f);
            } else {
                s_abxyPitchHold = 0.0f;
                s_abxyPitchDir = pitchDir;
            }
            float yawMult   = abxy_accel_mult(s_abxyYawHold,   0.30f); // 1.00x -> 1.30x
            float pitchMult = abxy_accel_mult(s_abxyPitchHold, 0.42f); // 1.00x -> 1.42x
            g_input.lookYaw   += (float)yawDir   * lookRateYaw   * yawMult;
            g_input.lookPitch += (float)pitchDir * lookRatePitch * pitchMult * ySign;
            // Also allow New 3DS C-Stick as bonus camera control if touched
            g_input.lookYaw   -= csX * lookRateYaw * 1.15f;
            g_input.lookPitch -= csY * lookRatePitch * 1.15f * ySign;
            // D-Pad helpers: Up=Jump (hold), Down=Crouch toggle; when holding prop: Left=Drop, Right=Throw
            if (kHeld & KEY_DUP) g_input.jumpPressed = true;
            if (kDown & KEY_DDOWN) g_input.crouchToggle = !g_input.crouchToggle;
            if (holdingProp) {
                if (kDown & KEY_DLEFT)  g_input.usePressed = true;   // DROP
                if (kDown & KEY_DRIGHT) g_input.throwPressed = true; // THROW
            } else {
                if (kDown & (KEY_DLEFT | KEY_DRIGHT)) g_input.usePressed = true; // USE / GRAB
            }
            g_input.crouchHeld = g_input.btnCrouchHeld || g_input.crouchToggle;
            break;
        }
        case CTRL_TOUCH_CAM: {
            // Motion on Circle Pad
            g_input.moveFwd = padY;
            g_input.moveRight = padX;
            // Camera on Bottom Screen Touch Drag (handled when touch starts inside look pad)
            if (g_input.touchDown && !g_input.touchJustPressed && g_input.touchStartedInLookPad) {
                float dx = (float)(g_input.touchX - g_input.prevTouchX);
                float dy = (float)(g_input.touchY - g_input.prevTouchY);
                g_input.lookYaw   -= dx * 0.55f * sens;
                g_input.lookPitch += dy * 0.48f * sens * ySign;
            }
            // Face buttons for actions (hold Jump to keep jumping)
            if (kHeld & KEY_B) g_input.jumpPressed = true;
            if (kDown & KEY_A) g_input.usePressed = true;
            if (kDown & KEY_Y) {
                if (holdingProp) g_input.throwPressed = true;
                else g_input.resetPortals = true;
            }
            g_input.crouchHeld = ((kHeld & KEY_X) != 0) || g_input.btnCrouchHeld || g_input.crouchToggle;
            // D-Pad backup: Up=Jump (hold), Down=Crouch toggle; when holding prop: Left=Drop, Right=Throw
            if (kHeld & KEY_DUP) g_input.jumpPressed = true;
            if (kDown & KEY_DDOWN) g_input.crouchToggle = !g_input.crouchToggle;
            if (holdingProp) {
                if (kDown & KEY_DLEFT)  g_input.usePressed = true;   // DROP
                if (kDown & KEY_DRIGHT) g_input.throwPressed = true; // THROW
            } else {
                if (kDown & (KEY_DLEFT | KEY_DRIGHT)) g_input.usePressed = true; // USE / GRAB
            }
            break;
        }
        case CTRL_GYRO: {
            // Motion on Circle Pad
            g_input.moveFwd = padY;
            g_input.moveRight = padX;
            // Gyroscope camera (independent Gyro-only invert X / Y!)
            if (s_gyroEnabled) {
                angularRate gyro = {0, 0, 0};
                hidGyroRead(&gyro);
                float gx = (float)gyro.x / 14.375f;
                float gy = (float)gyro.y / 14.375f;
                float gz = (float)gyro.z / 14.375f;
                float gxSign = g_cfg.gyro_invert_x ? -1.0f : 1.0f;
                float gySign = g_cfg.gyro_invert_y ? -1.0f : 1.0f;
                if (fabsf(gy) > 2.0f) g_input.lookYaw   += gy * dt * 1.15f * sens * gxSign;
                if (fabsf(gz) > 2.0f) g_input.lookYaw   += gz * dt * 0.65f * sens * gxSign;
                if (fabsf(gx) > 2.0f) g_input.lookPitch -= gx * dt * 1.05f * sens * gySign;
            }
            // ABXY = Actions (A=Jump [hold], B=Crouch, X=Use/Grab/Flush, Y=Reset View)!
            if (kHeld & KEY_A) g_input.jumpPressed = true;
            if (kDown & KEY_X) g_input.usePressed = true;
            if (kDown & KEY_Y) g_input.recenterGyro = true;
            // D-Pad: when holding prop Left=Drop, Right=Throw; otherwise optional yaw trim + Jump/Crouch backup
            if (holdingProp) {
                if (kDown & KEY_DLEFT)  g_input.usePressed = true;   // DROP
                if (kDown & KEY_DRIGHT) g_input.throwPressed = true; // THROW
            } else {
                if (kHeld & KEY_DLEFT)  g_input.lookYaw += lookRateYaw * 0.85f;
                if (kHeld & KEY_DRIGHT) g_input.lookYaw -= lookRateYaw * 0.85f;
            }
            if (kHeld & KEY_DUP)    g_input.jumpPressed = true;
            if (kDown & KEY_DDOWN)  g_input.crouchToggle = !g_input.crouchToggle;
            g_input.crouchHeld = ((kHeld & KEY_B) != 0) || g_input.btnCrouchHeld || g_input.crouchToggle;
            break;
        }
        case CTRL_CSTICK: {
            // Motion on Circle Pad
            g_input.moveFwd = padY;
            g_input.moveRight = padX;
            // Camera on C-Stick
            g_input.lookYaw   -= csX * lookRateYaw * 1.35f;
            g_input.lookPitch -= csY * lookRatePitch * 1.25f * ySign;
            if (kHeld & KEY_B) g_input.jumpPressed = true;
            if (kDown & KEY_A) g_input.usePressed = true;
            if (kDown & KEY_Y) {
                if (holdingProp) g_input.throwPressed = true;
                else g_input.resetPortals = true;
            }
            if (kHeld & KEY_DUP) g_input.jumpPressed = true;
            if (kDown & KEY_DDOWN) g_input.crouchToggle = !g_input.crouchToggle;
            if (holdingProp) {
                if (kDown & KEY_DLEFT)  g_input.usePressed = true;   // DROP
                if (kDown & KEY_DRIGHT) g_input.throwPressed = true; // THROW
            } else {
                if (kDown & (KEY_DLEFT | KEY_DRIGHT)) g_input.usePressed = true; // USE / GRAB
            }
            g_input.crouchHeld = ((kHeld & KEY_X) != 0) || g_input.btnCrouchHeld || g_input.crouchToggle;
            break;
        }
        case CTRL_LEFTY_TOUCH: {
            // Motion on ABXY (X=Fwd, B=Back, Y=Left, A=Right)
            if (kHeld & KEY_X) g_input.moveFwd += 1.0f;
            if (kHeld & KEY_B) g_input.moveFwd -= 1.0f;
            if (kHeld & KEY_A) g_input.moveRight += 1.0f;
            if (kHeld & KEY_Y) g_input.moveRight -= 1.0f;
            // Touch look pad
            if (g_input.touchDown && !g_input.touchJustPressed && g_input.touchStartedInLookPad) {
                float dx = (float)(g_input.touchX - g_input.prevTouchX);
                float dy = (float)(g_input.touchY - g_input.prevTouchY);
                g_input.lookYaw   -= dx * 0.55f * sens;
                g_input.lookPitch += dy * 0.48f * sens * ySign;
            }
            if ((kHeld & KEY_DUP) || padY > 0.6f) g_input.jumpPressed = true;
            if (holdingProp) {
                if (kDown & KEY_DLEFT)  g_input.usePressed = true;   // DROP
                if (kDown & KEY_DRIGHT) g_input.throwPressed = true; // THROW
            } else {
                if (kDown & (KEY_DLEFT | KEY_DRIGHT)) g_input.usePressed = true; // USE / GRAB
            }
            g_input.crouchHeld = ((kHeld & KEY_DDOWN) != 0) || (padY < -0.6f) || g_input.btnCrouchHeld || g_input.crouchToggle;
            break;
        }
    }
}
