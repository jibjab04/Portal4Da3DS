#pragma once
#include <3ds.h>
#include <stdbool.h>

typedef struct {
    float moveFwd;      // -1..+1
    float moveRight;    // -1..+1
    float lookYaw;      // degrees delta this frame
    float lookPitch;    // degrees delta this frame
    bool jumpPressed;
    bool crouchHeld;
    bool usePressed;
    bool throwPressed;
    bool fireBlue;
    bool fireOrange;
    bool resetPortals;
    bool pausePressed;
    bool recenterGyro;
    bool cheatComboPressed;

    // Raw touch state for UI
    bool touchDown;
    bool touchJustPressed;
    int touchX, touchY;
    int prevTouchX, prevTouchY;
    bool touchDragActive;
    bool touchStartedInLookPad;

    // Bottom screen virtual buttons (set by ui_process_touch)
    bool btnJumpPressed;
    bool btnCrouchHeld;
    bool btnUsePressed;
    bool btnThrowPressed;
    bool btnFireBlue;
    bool btnFireOrange;
    bool btnResetView;
    bool crouchToggle;
} InputState;

extern InputState g_input;

void input_init(void);
void input_shutdown(void);
void input_poll(float dt, bool inMenu);
